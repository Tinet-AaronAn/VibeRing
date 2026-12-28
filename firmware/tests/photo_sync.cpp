#include "companion.h"
#include "companion_wire.h"
#include "photo_sync.h"
#include <algorithm>
#include <cassert>

// Buffered upload stand-in for this wire test. All chunks encode zero bytes.
namespace photo {
static uint32_t expected, received;
static uint32_t cleared;
static bool active, present, cloud;
constexpr uint32_t zeroBitmapCrc = 0xca02d5fcu;  // zlib.crc32(bytes(434312))
bool ready() { return present; }
uint32_t activeCrc() { return present ? zeroBitmapCrc : 0; }
bool uploadActive() { return active; }
bool cloudUploadActive() { return active && cloud; }
uint32_t clearGeneration() { return cleared; }
uint32_t uploadReceived() { return received; }
bool uploadBegin(uint32_t size, uint32_t crc, Source source) {
  assert(!active && size == payloadSize);
  cloud = source == Source::Cloud;
  active = true;
  expected = crc;
  received = 0;
  return true;
}
void uploadAbort() { active = false; }
bool uploadBase64(uint32_t offset, const char* data, size_t size) {
  assert(active && offset == received && size && size <= 22000);
  received += size / 4 * 3 - (data[size - 1] == '=') - (data[size - 2] == '=');
  return true;
}
bool uploadCommit() {
  assert(received == payloadSize && expected == zeroBitmapCrc);
  active = false;
  present = true;
  return true;
}
}  // namespace photo

static void snapshot(companion::Projection& session) {
  JsonDocument doc;
  doc["type"] = "snapshot";
  doc["rev"] = session.rev + 1;
  doc["tasks"].to<JsonArray>();
  companion::Projection next;
  next.caps = session.caps;
  assert(next.snapshot(doc.as<JsonObjectConst>(), nullptr, nullptr));
  session = std::move(next);
}

int main() {
  photo::Sync sync;
  companion::Projection session;
  JsonDocument welcome;
  assert(!deserializeJson(welcome, R"({"type":"welcome","v":1,"caps":["status"]})"));
  welcome["photoRev"] = photo::zeroBitmapCrc;
  assert(session.welcome(welcome.as<JsonObjectConst>()));
  sync.offer(session.photoRev);
  assert(!sync.start(session.synced));
  snapshot(session);
  assert(sync.start(session.synced) && photo::uploadReceived() == 0);
  assert(photo::cloudUploadActive());

  // Harness replies only to the requested offset; another snapshot must
  // neither clear the offered CRC nor restart an in-flight transfer.
  unsigned count = 0;
  for (uint32_t offset = 0; offset < photo::payloadSize; offset += 16384) {
    snapshot(session);
    assert(!sync.start(session.synced) && photo::uploadReceived() == offset);
    const auto n = std::min<uint32_t>(16384, photo::payloadSize - offset);
    std::string encoded((n + 2) / 3 * 4, 'A');
    const size_t pad = (3 - n % 3) % 3;
    encoded.replace(encoded.size() - pad, pad, pad, '=');
    JsonDocument chunk, filter, envelope, parsed;
    chunk["type"] = "photo.chunk";
    chunk["id"] = "photo-" + std::to_string(offset);
    chunk["offset"] = offset;
    chunk["total"] = photo::payloadSize;
    chunk["crc"] = photo::zeroBitmapCrc;
    chunk["data"] = encoded;
    std::string wire;
    serializeJson(chunk, wire);
    companion::Messages messages{};
    assert(messages.accept(0x81, wire.size()));
    filter["type"] = filter["v"] = true;
    assert(!deserializeJson(envelope, wire, DeserializationOption::Filter(filter)));
    assert(!photo::isReply(false, envelope["type"]));
    assert(photo::isReply(true, envelope["type"]));
    assert(!deserializeJson(parsed, wire));
    const auto result = sync.receive(parsed.as<JsonObjectConst>());
    assert(result == (offset + n == photo::payloadSize ? photo::Sync::Saved : photo::Sync::More));
    ++count;
  }
  assert(count == 27 && photo::ready() && !sync.start(true));
  sync.offer(photo::activeCrc());
  assert(!sync.start(true));  // Already installed.
  sync.offer(0);  // A valid CRC, unlike a missing offer.
  assert(sync.start(true));
  JsonDocument reply;
  assert(!deserializeJson(reply, R"({"type":"photo.chunk","id":"photo-0","offset":0,"total":434312,"crc":1,"data":"AA=="})"));
  assert(sync.receive(reply.as<JsonObjectConst>()) == photo::Sync::Stop);
  assert(!photo::uploadActive() && sync.start(true));  // Retry on the next snapshot.
  assert(!deserializeJson(reply, R"({"type":"photo.error","id":"photo-0","code":"missing"})"));
  assert(photo::isReply(true, reply["type"]));
  assert(sync.receive(reply.as<JsonObjectConst>()) == photo::Sync::Stop);
  assert(!photo::uploadActive() && !sync.start(true));
  sync.offer(1);
  assert(sync.start(true));
  sync.reset();
  assert(!photo::uploadActive() && !sync.start(true) && photo::ready());

  sync.offer(1);
  ++photo::cleared;
  assert(!sync.start(true));  // USB clear cancels pending welcome.
  sync.offer(2);
  assert(sync.start(true));
  photo::uploadAbort();
  assert(photo::uploadBegin(photo::payloadSize, 123));  // USB now owns staging.
  assert(!photo::cloudUploadActive());
  assert(sync.receive(reply.as<JsonObjectConst>()) == photo::Sync::Stop);
  assert(photo::uploadActive());
  photo::uploadAbort();
  assert(!sync.start(true));
}
