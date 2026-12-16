// Host-only: compile this translation unit with -Ifirmware/include.
#include "voice.h"
#include <algorithm>
#include <cassert>
#include <cstring>

namespace {
uint32_t now = UINT32_MAX - 100;
uint32_t millis() { return now; }

constexpr int MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2;
int16_t ram[240000];
bool allocated = false, outOfMemory = false;
void* heap_caps_malloc(size_t bytes, int flags) {
  assert(!allocated && bytes == sizeof ram && flags == 3);
  if (outOfMemory) return nullptr;
  allocated = true;
  return ram;
}
void mbedtls_platform_zeroize(void* ptr, size_t bytes) {
  assert(allocated && ptr == ram && bytes == sizeof ram);
  std::memset(ptr, 0, bytes);
}
void heap_caps_free(void* ptr) {
  assert(allocated && ptr == ram);
  for (int16_t sample : ram) assert(sample == 0);
  allocated = false;
}

// Run the worker deterministically until it parks. During its timed wait
// the test controls the capture task and loop, without wall-clock sleeps.
using TaskHandle_t = void (*)(void*);
TaskHandle_t task = nullptr;
constexpr int pdPASS = 1, eSetBits = 0;
constexpr uint32_t portMAX_DELAY = UINT32_MAX;
uint32_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
uint32_t pending = 0;
void (*duringCapture)() = nullptr;
struct Parked {};
int xTaskCreate(TaskHandle_t fn, const char*, int, void*, int, TaskHandle_t* handle) {
  task = *handle = fn;
  return pdPASS;
}
void xTaskNotify(TaskHandle_t target, uint32_t bits, int) {
  assert(target == task);
  pending |= bits;
}
void xTaskNotifyWait(uint32_t, uint32_t, uint32_t* bits, uint32_t timeout) {
  if (timeout == portMAX_DELAY) {
    if (!pending) throw Parked{};
    *bits = pending;
  } else {
    assert(timeout <= 15000);
    duringCapture();
    if (!pending) now += timeout;
  }
  pending = 0;
}
void drain() {
  try { task(nullptr); } catch (Parked&) {}
}
}  // namespace

namespace m5 {
enum class board_t { board_M5StopWatch };
struct M5IOE1_Class { enum { gpio3 = 2 }; };
}
struct {
  m5::board_t getBoard() { return m5::board_t::board_M5StopWatch; }
  struct {
    int shutdowns = 0;
    void digitalWrite(int pin, bool value) {
      assert(pin == 2 && !value);
      ++shutdowns;
    }
  } rail;
  decltype(rail)& getIOExpander(int) { return rail; }
  struct {
    bool enabled = true, fail = false, running = false;
    int16_t* queued = nullptr;
    void (*callback)(void*, void*, size_t) = nullptr;
    void setBufferReleaseCallback(void*, decltype(callback) fn) {
      assert(!running);
      callback = fn;
    }
    void setSampleRate(uint32_t hz) { assert(hz == 16000); }
    bool isEnabled() { return enabled; }
    bool isRunning() { return running; }
    bool begin() { running = !fail; return running; }
    bool record(int16_t* ptr, size_t n, uint32_t hz, bool stereo) {
      assert(running && !queued && n == 320 && hz == 16000 && !stereo);
      assert(ptr >= ram && ptr + n <= ram + 240000);
      queued = ptr;
      return true;
    }
    void complete() {
      auto ptr = queued;
      assert(ptr);
      queued = nullptr;
      std::fill_n(ptr, 320, 42);
      callback(nullptr, ptr, 320);
    }
    void end() {
      if (queued) queued[0] = 99;  // A partial block, never publish it.
      queued = nullptr;
      running = false;
    }
  } Mic;
} M5;

#define VOICE_HOST_TEST
#include "../src/voice.cpp"

int main() {
  using namespace voice;
  poll(); stop(); clear();
  assert(!task && !allocated && !recording() && !ready() && !data());
  M5.Mic.enabled = false;
  assert(!begin());
  M5.Mic.enabled = true;
  outOfMemory = true;
  assert(!begin() && !task);
  outOfMemory = false;
  assert(begin());
  clear(); drain();
  assert(!allocated && M5.rail.shutdowns == 0);
  assert(begin());
  stop(); drain();
  assert(!allocated && !ready() && M5.rail.shutdowns == 0);
  M5.Mic.fail = true;
  assert(begin());
  drain(); poll(); drain();
  assert(!allocated && !recording() && !ready() && M5.rail.shutdowns == 1);
  M5.Mic.fail = false;

  assert(begin() && !begin());
  duringCapture = [] {
    M5.Mic.complete();
    assert(samples() == 320 && !data());
    stop();
    M5.Mic.complete();  // A late callback must not extend the retained data.
  };
  drain(); poll();
  assert(!M5.Mic.running && ready() && samples() == 320 && data()[319] == 42);
  assert(!begin());
  clear(); clear();
  assert(!data() && !samples() && !ready() && !begin());
  drain();
  assert(!allocated);

  assert(begin());
  duringCapture = [] { M5.Mic.complete(); clear(); };
  drain();
  assert(!allocated && !M5.Mic.running && !samples());

  assert(begin());
  duringCapture = [] { for (int i = 0; i < 750; ++i) M5.Mic.complete(); };
  drain(); poll();
  assert(ready() && !M5.Mic.running && samples() == 240000 && data()[239999] == 42);
  clear(); drain();

  assert(begin());
  duringCapture = [] { M5.Mic.complete(); };  // Stalled I2S, no loop, millis wraps.
  drain();
  assert(!M5.Mic.running);
  poll();
  assert(ready() && samples() == 320);
  clear(); drain();
  assert(!allocated && M5.rail.shutdowns == 5);

  assert(begin());
  now += 15000;  // Don't open the microphone for an expired request.
  drain(); poll(); drain();
  assert(!allocated && M5.rail.shutdowns == 5);
}
