// Exercise the Waveshare worker with a deterministic DMA source. The M5
// callback path and shared dictation protocol are tested in voice.cpp.
#define VIBERING_WS175C
#define VOICE_HOST_TEST
#include "voice.h"
#include "ws_audio.h"
#include <algorithm>
#include <cassert>
#include <cstring>

namespace {
uint32_t now = UINT32_MAX - 500;
uint32_t millis() { return now; }
constexpr int MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2;
int16_t ram[voice::ringFrames * voice::frameSamples];
bool allocated;
void* heap_caps_malloc(size_t bytes, int flags) {
  assert(!allocated && bytes == sizeof(ram) && flags == 3);
  allocated = true;
  return ram;
}
size_t heap_caps_get_largest_free_block(int) { return sizeof(ram); }
void mbedtls_platform_zeroize(void* p, size_t n) {
  assert(p == ram && n == sizeof(ram));
  std::memset(p, 0, n);
}
void heap_caps_free(void* p) {
  assert(p == ram && allocated);
  for (auto value : ram) assert(!value);
  allocated = false;
}

using TaskHandle_t = void (*)(void*);
constexpr int pdPASS = 1, eSetBits = 0, ARDUINO_RUNNING_CORE = 1;
constexpr uint32_t portMAX_DELAY = UINT32_MAX;
uint32_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
TaskHandle_t task;
uint32_t pending;
struct Parked {};
int xTaskCreatePinnedToCore(TaskHandle_t fn, const char*, int, void*, int, TaskHandle_t* out, int core) {
  assert(core == ARDUINO_RUNNING_CORE);
  task = *out = fn;
  return pdPASS;
}
void xTaskNotify(TaskHandle_t handle, uint32_t bits, int) {
  assert(handle == task);
  pending |= bits;
}
void xTaskNotifyWait(uint32_t, uint32_t, uint32_t* bits, uint32_t) {
  if (!pending) throw Parked{};
  *bits = pending;
  pending = 0;
}
void drain() {
  try { task(nullptr); } catch (Parked&) {}
}
enum Scenario { Normal, ShortRead, Full };
Scenario scenario;
size_t captured;
}

namespace sound {
void beforeMic(uint8_t) {}
void afterMic() {}
bool powered() { return false; }
void shutdown() {}
void output(Cue, uint8_t) { assert(false); }
}

namespace ws { namespace audio {
bool beginMic() { captured = 0; return true; }
bool readFrame(int16_t* target) {
  using namespace voice;
  assert(target == ram + (captured % ringFrames) * frameSamples);
  if (scenario == Normal && captured) releaseFrame(captured - 1);
  now += frameMs;
  if (scenario == ShortRead && captured == 5) {
    target[0] = 123;
    return false;
  }
  std::fill_n(target, frameSamples, int16_t(++captured));
  return true;
}
}}

#include "../src/voice.cpp"

int main() {
  using namespace voice;
  for (auto mode : {Normal, ShortRead, Full}) {
    scenario = mode;
    assert(begin(0, 120));
    drain();
    poll();
    uint8_t frame[frameBytes];
    if (mode == Normal) {
      assert(ready() && !failedCapture() && captured == 6000);
      assert(!readFrame(captured - 2, frame) && readFrame(captured - 1, frame));
      assert(frame[0] == uint8_t(captured) && frame[1] == uint8_t(captured >> 8));
      clear();
    } else {
      assert(captured == (mode == Full ? ringFrames : 5));
      assert(!ready() && failedCapture() && !samples() && !readFrame(0, frame));
    }
    drain();
    assert(!allocated);
  }
}
