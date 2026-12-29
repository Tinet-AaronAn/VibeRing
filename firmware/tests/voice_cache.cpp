// c++ -std=c++17 -Iinclude -I.pio/libdeps/waveshare-175c/ArduinoJson/src tests/voice_cache.cpp
// Exercise the actual ring, recorder and UI. Only the board, WS and authenticated
// slot API are faked; the flash encryption has its own tests.
#define VIBERING_WS175C
#define VOICE_HOST_TEST
#define VOICE_CACHE_HOST_TEST
#include "voice_cache.h"
#include "private_cache.h"
#include "ws_audio.h"
#include "companion.h"
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <map>

using String = std::string;
namespace {
uint32_t now = UINT32_MAX - 1000;
uint32_t millis() { return now; }
unsigned esp_random() { static unsigned n; return ++n; }
constexpr int MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2;
std::map<void*, size_t> allocations;
bool denyBlocks;
void* heap_caps_malloc(size_t n, int) {
  if (denyBlocks && n < 65536) return nullptr;
  auto* p = malloc(n);
  assert(p);
  allocations[p] = n;
  return p;
}
void mbedtls_platform_zeroize(void* p, size_t n) {
  assert(allocations.at(p) == n);
  memset(p, 0, n);
}
void heap_caps_free(void* p) {
  for (size_t i = 0; i < allocations.at(p); ++i) assert(!static_cast<uint8_t*>(p)[i]);
  allocations.erase(p);
  free(p);
}
size_t heap_caps_get_largest_free_block(int) { return 0; }
using TaskHandle_t = void (*)(void*);
constexpr int pdPASS = 1, eSetBits = 0, ARDUINO_RUNNING_CORE = 1;
constexpr uint32_t portMAX_DELAY = UINT32_MAX;
uint32_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
TaskHandle_t workerFn;
uint32_t pending;
struct Park {};
int xTaskCreatePinnedToCore(TaskHandle_t fn, const char*, int, void*, int, TaskHandle_t* out, int) {
  workerFn = *out = fn;
  return pdPASS;
}
void xTaskNotify(TaskHandle_t, uint32_t bits, int) { pending |= bits; }
void xTaskNotifyWait(uint32_t, uint32_t, uint32_t* bits, uint32_t) {
  if (!pending) throw Park{};
  *bits = pending;
  pending = 0;
}
void drainMic() {
  assert(!voice::recording());
  if (workerFn) try { workerFn(nullptr); } catch (Park&) {}
}

bool enabled = true, clockOk = true, rejectStart, rejectEnd, congested;
int failSlot = -1;
std::vector<uint8_t> flash[64];
std::vector<uint32_t> writes;
std::vector<String> commands;
String stream;
size_t sentFrames;
bool transportSend(const String& text) {
  JsonDocument doc;
  assert(!deserializeJson(doc, text));
  const auto type = doc["type"].as<String>();
  if ((type == "audio.start" && rejectStart) || (type == "audio.end" && rejectEnd)) return false;
  if (type == "audio.start") {
    assert(doc["task"] == "a" && doc["turn"] == "t");
    stream = doc["id"].as<String>();
    sentFrames = 0;
  }
  if (type == "audio.end") assert(doc["frames"] == sentFrames);
  commands.push_back(type);
  return true;
}
bool transportAudio(const uint8_t* bytes, size_t n) {
  assert(n == 640 && commands.back() == "audio.start");
  for (size_t i = 0; i < n; i += 2)
    assert(size_t(bytes[i] + 256 * bytes[i+1]) == sentFrames + 1);
  if (congested) return false;
  ++sentFrames;
  return true;
}
}  // namespace

namespace private_cache {
uint32_t epoch = 0;
uint32_t generation() { return epoch; }
bool ready() { return enabled; }
bool save(Kind k, uint32_t slot, const void* data, size_t len, uint32_t ttl, uint32_t g) {
  if (g != epoch) return false;
  assert(k == Kind::Voice && slot < 64 && len <= 65000 && ttl && ttl <= 900);
  assert(!voice::recording());
  if (!clockOk || int(slot) == failSlot) return false;
  const auto* p = static_cast<const uint8_t*>(data);
  flash[slot].assign(p, p + len);
  writes.push_back(slot);
  return true;
}
size_t load(Kind k, uint32_t slot, void* data, size_t cap) {
  assert(k == Kind::Voice && slot < 64);
  const auto& b = flash[slot];
  if (!clockOk || b.empty() || b.size() > cap) return 0;
  memcpy(data, b.data(), b.size());
  return b.size();
}
bool remove(Kind k, uint32_t slot, uint32_t g) {
  if (g != epoch) return false;
  assert(k == Kind::Voice && slot < 64);
  flash[slot].clear();
  return true;
}
}
namespace sound {
void play(Cue) {}
uint8_t recordVolume() { return 0; }
void beforeMic(uint8_t) {}
void afterMic() {}
bool powered() { return false; }
void shutdown() {}
void output(Cue, uint8_t) { assert(false); }
}
namespace ws { namespace audio {
bool beginMic() { return true; }
bool readFrame(int16_t*) { assert(false); return false; }
}}
namespace lgfx {
struct FontMetrics { int x_advance; };
namespace fonts {
struct {
  bool updateFontMetric(FontMetrics* m, unsigned) { m->x_advance = 12; return true; }
} efontCN_24;
}
}
namespace dial {
enum { white, cyan, muted, red, orange, panel };
struct Face {
  String textSeen;
  void box(Box, int, int) {}
  void text(const char* t, int, int, int, int, int = 24) { textSeen += t; }
  void scrollbar(int, int, int, int) {}
};
}
#include "../src/voice.cpp"
#include "../src/voice_cache.cpp"
#include "../src/dictation.cpp"

namespace {
using namespace dictation;
void tick(unsigned n = 70) {
  while (n--) {
    const auto before = writes.size();
    tickCache();
    assert(writes.size() - before <= 1);
    ++now;
  }
}
void clearAll() {
  cancel();
  clearCache();
  drainMic();
  tick();
  for (const auto& v : flash) assert(v.empty());
  assert(allocations.empty());
  writes.clear();
  commands.clear();
}
companion::Projection snapshot(bool answer = false) {
  companion::Projection s;
  s.synced = s.caps.status = s.caps.prompt = s.caps.pcm = s.caps.answer = true;
  s.tasks.emplace_back();
  auto& t = s.tasks.back();
  t.id = "a";
  t.turn = "t";
  t.state = answer ? "waiting" : "running";
  if (answer) {
    t.card.block = companion::Card::Block::None;
    t.card.request = "r";
    t.card.items.resize(1);
    t.card.items[0].id = "问题一";
  }
  return s;
}
void openMic(uint16_t seconds = 30, bool answer = false) {
  start("a", "t", answer, seconds, true, false, "r", "问题一");
  assert(voice::recording());
  if (!rejectStart) assert(receive(stream, "ready", ""));
}
void record(size_t n, bool stop = true, size_t startAt = 0) {
  for (size_t i = startAt; i < startAt + n; ++i) {
    now += voice::frameMs;
    auto* ptr = voice::reserveFrame(i);
    assert(ptr);
    std::fill_n(ptr, voice::frameSamples, int16_t(i + 1));
    assert(voice::publishFrame((i + 1) * voice::frameSamples));
    poll(!stop || i + 1 < startAt + n);
    tickCache();
  }
}
void disconnect() {
  leaveSession();
  cancel(); // main.cpp's moveTo().
  drainMic();
  assert(!active());
}
void hold(settings::Keys& keys) {
  using settings::Event;
  auto sample = [&](bool b) { return gesture(keys, now += 100, false, b, false, 0, 0); };
  assert(sample(false) == Event::None);
  for (int i = 0; i < 8; ++i) assert(sample(true) == Event::None);
  assert(sample(true) == Event::Confirm);
  retry();
  for (int i = 0; i < 12; ++i) assert(sample(true) == Event::None);
}
void recover(bool answer, bool success = true) {
  assert(syncCache(snapshot(answer)));
  const size_t before = commands.size();
  const auto old = stream;
  start("a", "t", answer, 30, true, true, "r", "问题一");
  assert(retrying() && !voice::recording());
  settings::Keys keys;
  hold(keys);
  dial::Face f;
  draw(f, "恢复");
  assert(f.textSeen.find("确认重新上传") != String::npos && commands.size() == before);
  hold(keys);
  assert(commands.size() == before);
  for (int i = 0; i < 70 && retrying(); ++i) poll(false);
  if (!success) {
    assert(resultMessage() && commands.size() == before);
    return;
  }
  assert(stream != old && commands.size() == before + 1 && commands.back() == "audio.start");
  assert(!receive(old, "draft", "不能采用") && receive(stream, "ready", ""));
}
void replayAll(size_t count, bool answer = false) {
  for (size_t i = 0; i < count; ++i) {
    now += 20;
    poll(false);
    assert(sentFrames == i + 1);
  }
  assert(commands.back() == "audio.end" && receive(stream, "draft", "重新核对"));
  assert(reviewing() && !directPending() && commands.back() == "audio.end");
  assert(bool(answerDraft()) == answer && canSend() != answer);
  assert(flash[0].empty());
}
void interrupted(size_t n = 3, bool answer = false) {
  openMic(30, answer);
  record(n, false);
  disconnect();
  tick();
  assert(!flash[0].empty() && writes.back() == 0);
}
}  // namespace

int main() {
  // Match the field failure: 11 s of backlog, socket lost mid-capture, and
  // another outage after rejoining. Every PCM sample must survive ring wrap.
  openMic(120);
  record(249, false);
  congested = true;
  record(555, false, 249);
  congested = false;
  assert(voice::recording() && suspendUpload() && awaitingLink());
  const auto oldStream = stream;
  const size_t beforeReconnect = commands.size();
  assert(suspendUpload() && !receive(oldStream, "ready", ""));
  record(900, false, 804);
  assert(voice::recording() && writes.empty() && resumeTarget(snapshot()));
  record(100, false, 1704);
  assert(suspendUpload());
  record(100, true, 1804);
  drainMic();
  tick();
  assert(retrying() && awaitingLink() && voice_cache::frames() == 1904);
  retry();
  poll(false);
  assert(commands.size() == beforeReconnect && resumeTarget(snapshot()));
  retry();
  for (int i = 0; i < 70 && retrying(); ++i) poll(false);
  assert(commands.size() == beforeReconnect+1 && stream != oldStream);
  assert(receive(stream, "ready", ""));
  replayAll(1904);
  clearAll();

  // Weak-link warning before fallback, and immediate cancellation while offline.
  openMic(120);
  congested = true;
  record(110, false);
  congested = false;
  dial::Face weak;
  draw(weak, "录音");
  assert(weak.textSeen.find("网络较慢") != String::npos);
  assert(suspendUpload());
  cancel();
  assert(!awaitingLink() && !voice::recording() && writes.empty());
  clearAll();

  // Long mode has a smaller offline cache than its online duration.
  openMic(300);
  assert(suspendUpload());
  record(6250, false);
  assert(retrying() && !voice::recording() && voice_cache::frames() == 6250);
  drainMic();
  tick();
  assert(voice_cache::stored() && resumeTarget(snapshot()));
  clearAll();

  // Loss before audio.ready, while waiting for ASR, or during a replay.
  start("a", "t", false, 30, true, true);
  assert(suspendUpload());
  record(60, false);
  assert(voice::recording() && resumeTarget(snapshot()));
  stopRequested = true;
  poll(false);
  drainMic();
  tick();
  poll(false);
  assert(retrying() && voice_cache::frames() == 60);
  retry();
  poll(false);
  assert(receive(stream, "ready", ""));
  poll(false);
  assert(suspendUpload() && retrying());
  assert(resumeTarget(snapshot()));
  retry();
  poll(false);
  assert(receive(stream, "ready", ""));
  replayAll(60);
  clearAll();

  openMic();
  record(5);
  assert(commands.back() == "audio.end" && suspendUpload());
  assert(!receive(stream, "draft", "late") && !directPending());
  tick();
  assert(resumeTarget(snapshot()));
  clearAll();

  openMic(30, true);
  record(5, false);
  assert(suspendUpload());
  auto wrong = snapshot(true);
  wrong.tasks[0].turn = "different";
  assert(!resumeTarget(wrong));
  wrong = snapshot(true);
  wrong.tasks[0].card.request = "replaced";
  assert(!resumeTarget(wrong));
  wrong = snapshot(true);
  wrong.caps.pcm = false;
  assert(!resumeTarget(wrong));
  assert(awaitingLink() && voice::recording());
  ++private_cache::epoch;
  tick();
  assert(!active() && !voice::recording());
  clearAll();

  openMic(120);
  rejectEnd = true;
  record(6000);
  rejectEnd = false;
  assert(retrying() && writes.size() == 1 && flash[0].empty());
  disconnect();
  tick();
  assert(writes.size() == 61 && writes.back() == 0 && allocations.empty());
  recover(false);
  replayAll(6000);
  clearAll();

  // Healthy uploads do not wear the flash. Losing the link after audio.end
  // but before the draft still preserves the complete recording.
  openMic(120);
  record(1200);
  assert(commands.back() == "audio.end" && writes.empty());
  disconnect();
  tick();
  recover(false);
  replayAll(1200);
  clearAll();

  // Failed initial control frame: keep capturing locally beyond ring wrap.
  rejectStart = true;
  openMic(120);
  record(750);
  rejectStart = false;
  assert(commands.empty() && retrying());
  disconnect();
  tick();
  recover(false);
  replayAll(750);
  clearAll();

  // Backpressure can precede the actual disconnect notification. Once the
  // network ring is almost full the PSRAM copy must keep the mic running.
  congested = true;
  openMic(120);
  record(1100);
  assert(!sentFrames && commands.back() == "audio.cancel" && retrying());
  congested = false;
  disconnect();
  tick();
  recover(false);
  replayAll(1100);
  clearAll();

  congested = true;
  openMic();
  record(20);
  now += 20000;
  poll(false);
  assert(retrying());
  drainMic();
  tick();
  poll(false);
  congested = false;
  retry();
  poll(false);
  assert(receive(stream, "ready", ""));
  replayAll(20);
  clearAll();

  interrupted(3, true);
  recover(true);
  replayAll(3, true);
  clearAll();
  // A second outage cannot consume the original recording or auto-resume.
  interrupted(201);
  recover(false);
  poll(false);
  assert(sentFrames == 1);
  disconnect();
  tick();
  recover(false);
  replayAll(201);
  clearAll();

  openMic();
  record(201, false);
  disconnect();
  tick(1);
  start("a", "t");
  assert(retrying());
  failSlot = 2;
  tick();
  poll(false);
  assert(resultMessage() && flash[0].empty() && allocations.empty());
  failSlot = -1;
  clearAll();

  // No reliable clock means no persistence, even when a subsequent link
  // happens to expose the same task. Local RAM-only retries still work.
  clockOk = false;
  openMic();
  rejectEnd = true;
  record(23);
  rejectEnd = false;
  drainMic();
  tick();
  poll(false);
  assert(retrying() && writes.empty());
  retry();
  poll(false);
  assert(receive(stream, "ready", ""));
  disconnect();
  clockOk = true;
  assert(!syncCache(snapshot()) && allocations.empty());
  clearAll();

  // The old stream cannot authorize a replay after revocation or expiry.
  interrupted();
  start("a", "t");
  retry();
  clockOk = false;
  retry();
  assert(resultMessage() && flash[0].empty());
  clockOk = true;
  clearAll();
  openMic();
  record(3, false);
  assert(receive(stream, "forbidden", ""));
  assert(!retrying() && writes.empty());
  clearAll();
  openMic();
  record(3);
  assert(receive(stream, "asr_unavailable", ""));
  assert(retrying());
  tick();
  cancel();
  assert(flash[0].empty());
  clearAll();

  // A live mismatch must not offer someone else's audio in the new UI.
  interrupted(10, true);
  openMic();
  assert(!retrying() && flash[0].empty());
  clearAll();
  for (int which = 0; which < 6; ++which) {
    interrupted(5, true);
    auto s = snapshot(true);
    if (which == 0) s.tasks.clear();
    if (which == 1) s.tasks[0].turn = "new";
    if (which == 2) s.tasks[0].card.request = "other";
    if (which == 3) s.tasks[0].card.items[0].id = "问题二";
    if (which == 4) s.tasks[0].state = "running";
    if (which == 5) s.caps.pcm = false;
    assert(!syncCache(s) && flash[0].empty() && !syncCache(snapshot(true)));
    clearAll();
  }

  interrupted();
  start("a", "t");
  assert(retrying());
  cancel();
  assert(flash[0].empty());
  clearAll();
  interrupted();
  now += voice_cache::ttlSeconds * 1000;
  tick();
  assert(flash[0].empty());
  clearAll();

  // Every block must pass validation BEFORE any new audio.start.
  interrupted(201);
  flash[3].pop_back();
  recover(false, false);
  clearAll();
  interrupted(201);
  flash[2][0] ^= 1;  // Simulate a valid older block returned by storage.
  recover(false, false);
  clearAll();

  for (bool noClock : {false, true}) {
    openMic();
    record(201, false);
    disconnect();
    clockOk = !noClock;
    failSlot = noClock ? -1 : 2;
    tick();
    assert(flash[0].empty() && allocations.empty());
    failSlot = -1;
    clockOk = true;
    clearAll();
  }
  openMic();
  record(201, false);
  disconnect();
  tick(1);
  clearCache(); // Binding changed before the final slot.
  tick();
  assert(writes.size() == 1 && flash[0].empty());
  clearAll();

  // The auth task may rotate the epoch before the UI notices.
  openMic();
  record(201, false);
  disconnect();
  tick(1);
  ++private_cache::epoch;
  flash[1].clear();
  tick();
  assert(writes.size() == 1 && flash[0].empty() && allocations.empty());
  clearAll();
  interrupted();
  start("a", "t");
  assert(retrying());
  ++private_cache::epoch;
  flash[0].clear();
  flash[1].clear();
  tick();
  assert(!active() && allocations.empty());
  clearAll();

  for (size_t n : {6301, 15000}) {
    openMic(300);
    rejectEnd = true;
    record(n);
    rejectEnd = false;
    assert(sentFrames == n && !retrying() && writes.empty());
    disconnect();
    clearAll();
  }
  openMic(300);
  record(6301, false);
  disconnect();
  tick();
  assert(writes.empty() && !syncCache(snapshot()));
  clearAll();
  denyBlocks = true;
  openMic(120);
  record(800);
  assert(sentFrames == 800 && commands.back() == "audio.end" && writes.empty());
  denyBlocks = false;
  clearAll();
  enabled = false;
  openMic();
  record(2, false);
  disconnect();
  assert(writes.empty());
  clearAll();
}
