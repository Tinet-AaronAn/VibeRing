#include "voice_cache.h"
#ifdef VIBERING_VOICE_CACHE
#include "companion.h"
#include "private_cache.h"
#include <cstring>
#ifndef VOICE_HOST_TEST
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <mbedtls/platform_util.h>
#endif

namespace voice_cache {
namespace {
constexpr auto kind = private_cache::Kind::Voice;
constexpr size_t perBlock = 100;
constexpr size_t blockCount = private_cache::slots(kind) - 1;
constexpr uint32_t format = 0x314d4350; // PCM1: mono PCM16-LE, 16 kHz, 20 ms.
struct Manifest {
  uint32_t version, clip[4];
  Target target;
  uint8_t reserved;
  uint16_t seconds, count;
  uint8_t interrupted, padding;
};
struct Block {
  uint32_t clip[4], index;
  uint8_t pcm[perBlock][voice::frameBytes];
};
static_assert(sizeof(Block) <= private_cache::maxPayload && voice::frameBytes == 640,
              "One authenticated slot per two seconds");
static_assert(sizeof(Manifest) == 608, "Fixed-width manifest, including reserved bytes");
static_assert(maxFrames == blockCount * perBlock && maxFrames >= 6000, "Cover 120 s");

// Capture into lazily allocated PSRAM only. Flash erases would block both
// cores during live audio; successful recordings never write a cache slot.
enum State { Empty, Capturing, Saving, Local, Stored, Reading, Loaded };
State state = Empty;
Manifest meta{};
Block* blocks[blockCount]{};
uint32_t sealedAt, generation;
size_t written, loaded, eraseThrough;
bool detached, invalidateHeader;

size_t blockTotal() { return (meta.count + perBlock - 1) / perBlock; }
size_t bytes(size_t index) {
  const size_t n = meta.count - index * perBlock;
  return offsetof(Block, pcm) + (n < perBlock ? n : perBlock) * voice::frameBytes;
}

void wipe() {
  for (auto& block : blocks) {
    if (!block) continue;
    mbedtls_platform_zeroize(block, sizeof(Block));
    heap_caps_free(block);
    block = nullptr;
  }
  loaded = 0;
}

Block* reserve(size_t index) {
  auto& block = blocks[index];
  if (!block) block = static_cast<Block*>(heap_caps_malloc(
      sizeof(Block), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  return block;
}

bool readManifest(Manifest& m) {
  if (private_cache::load(kind, 0, &m, sizeof(m)) != sizeof(m)) return false;
  const auto& t = m.target;
  return m.version == format && m.count && m.count <= maxFrames &&
      (m.seconds == 30 || m.seconds == 120 || m.seconds == 300) &&
      m.count <= m.seconds * 50 && m.interrupted <= 1 && t.answer <= 1 &&
      (!t.answer || (m.seconds == 30 && t.request[0] && t.question[0])) && t.task[0] && t.turn[0] &&
      !t.task[64] && !t.turn[64] && !t.request[64] && !t.question[384];
}

void discover() {
  if (state != Empty || invalidateHeader) return;
  if (!eraseThrough) generation = private_cache::generation();
  Manifest m{};
  if (readManifest(m)) {
    meta = m;
    written = blockTotal();
    sealedAt = millis();
    state = Stored;
  }
}

bool matches(const companion::Projection& session) {
  const auto& t = meta.target;
  const auto& caps = session.caps;
  const int i = session.find(t.task);
  if (i < 0 || !caps.status || !caps.prompt || !caps.pcm) return false;
  const auto& task = session.tasks[i];
  if (task.turn != t.turn) return false;
  if (!t.answer) return task.voice(caps);
  const auto& card = task.card;
  if (!caps.answer || !task.waiting() || !card.valid() || card.approval ||
      card.request != t.request) return false;
  for (const auto& q : card.items) if (q.id == t.question) return true;
  return false;
}

bool expired() {
  return state != Empty && state != Capturing && millis() - sealedAt >= ttlSeconds * 1000;
}
}  // namespace

bool scopeChanged() { return generation != private_cache::generation(); }

Source open(const Target& target, uint16_t seconds) {
  if (scopeChanged()) discard();
  if (!private_cache::ready()) return Source::Disabled;
  discover();
  if ((state == Stored || state == Saving) && !expired() &&
      !memcmp(&target, &meta.target, sizeof(target)) && (state == Saving || valid())) {
    // Opening the UI mid-save must not turn a failed detached save into
    // a RAM-only replay on a different connection.
    return meta.interrupted ? Source::Interrupted : Source::Complete;
  }
  discard();
  // The question's request and item IDs are required in addition to task/turn.
  if (target.answer && (!target.request[0] || !target.question[0])) return Source::Disabled;
  if (!eraseThrough && !invalidateHeader) generation = private_cache::generation();
  meta.version = format;
  for (auto& word : meta.clip) word = esp_random();
  meta.target = target;
  meta.seconds = seconds;
  state = Capturing;
  return Source::Fresh;
}

uint16_t duration() { return meta.seconds; }
size_t frames() { return meta.count; }
bool saving() { return state == Saving; }
bool stored() { return state == Stored || state == Loaded || state == Reading; }

bool append(size_t count) {
  if (state != Capturing || count > maxFrames || count < meta.count) return false;
  while (meta.count < count) {
    const auto index = meta.count / perBlock;
    auto* b = reserve(index);
    if (!b || !voice::readFrame(meta.count, b->pcm[meta.count % perBlock])) return false;
    if (meta.count % perBlock == 0) {
      memcpy(b->clip, meta.clip, sizeof(meta.clip));
      b->index = index;
    }
    ++meta.count;
  }
  return true;
}

bool seal(bool interrupted) {
  if (scopeChanged()) return false;
  if (state != Capturing) return state != Empty;
  const auto n = voice::samples();
  if (!voice::ready() || voice::failedCapture() || !n || n % voice::frameSamples ||
      !append(n / voice::frameSamples)) {
    discard();
    return false;
  }
  meta.interrupted = interrupted;
  sealedAt = millis();
  state = Saving;
  return true;
}

bool valid() {
  if (scopeChanged() || expired() || !private_cache::ready()) return false;
  if (state == Local) return true;  // Same connection only; never survives detach().
  Manifest m{};
  return stored() && readManifest(m) && !memcmp(&m, &meta, sizeof(m));
}

Read prepare() {
  if (scopeChanged()) return Read::Failed;
  if (state == Loaded || state == Local) return Read::Done;
  if (state != Stored && state != Reading) return Read::Failed;
  state = Reading;
  auto* b = reserve(loaded);
  if (!b || private_cache::load(kind, loaded + 1, b, sizeof(Block)) != bytes(loaded) ||
      b->index != loaded || memcmp(b->clip, meta.clip, sizeof(meta.clip))) return Read::Failed;
  if (++loaded < blockTotal()) return Read::More;
  state = Loaded;
  return Read::Done;
}

bool readFrame(size_t index, uint8_t (&out)[voice::frameBytes]) {
  if (scopeChanged() || (state != Loaded && state != Local) || index >= meta.count) return false;
  memcpy(out, blocks[index / perBlock]->pcm[index % perBlock], sizeof(out));
  return true;
}

void discard() {
  // Invalidate the commit record synchronously; reclaim ciphertext headers
  // incrementally. Never erase a slot after it has been reused.
  if (scopeChanged()) {
    // The old epoch is already gone; never touch slots of the new one.
    written = eraseThrough = 0;
    invalidateHeader = false;
    generation = private_cache::generation();
  } else if (stored() || (state == Empty && private_cache::ready()))
    invalidateHeader = !private_cache::remove(kind, 0, generation);
  if (written > eraseThrough) eraseThrough = written;
  written = 0;
  wipe();
  meta = {};
  state = Empty;
  detached = false;
}

void detach() {
  detached = true;
  if (stored()) {
    wipe();
    state = Stored;
  } else if (state != Saving) discard();
}

void tick() {
  if (scopeChanged() || expired()) discard();
  if (state == Capturing || state == Loaded || state == Reading || voice::recording()) return;
  if (invalidateHeader) {
    invalidateHeader = !private_cache::remove(kind, 0, generation);
    return;
  }
  if (state == Saving) {
    // Slot 0 is committed LAST. A power cut or failed save cannot publish
    // a prefix, and a different clip's valid blocks cannot fill a hole.
    const auto age = (millis() - sealedAt) / 1000;
    if (age >= ttlSeconds) return discard();
    const uint32_t ttl = ttlSeconds - age;
    if (written < blockTotal()) {
      if (private_cache::save(kind, written + 1, blocks[written], bytes(written), ttl, generation)) {
        ++written;
        return;
      }
    } else if (private_cache::save(kind, 0, &meta, sizeof(meta), ttl, generation)) {
      wipe();
      state = Stored;
      return;
    }
    if (scopeChanged()) return discard();
    state = Local;
    if (detached) discard();
  } else if (eraseThrough > written) {
    if (private_cache::remove(kind, eraseThrough, generation)) --eraseThrough;
  } else eraseThrough = 0;
}

bool matchesTarget(const companion::Projection& session) {
  return session.synced && state != Empty && state != Local && !scopeChanged() &&
         private_cache::ready() && !expired() && matches(session);
}

bool reconcile(const companion::Projection& session) {
  if (scopeChanged()) discard();
  if (!session.synced || !private_cache::ready()) return false;
  discover();
  if (state == Empty) return false;
  if (!matches(session) || expired()) {
    discard();
    return false;
  }
  return stored() || saving();
}
}  // namespace voice_cache
#endif
