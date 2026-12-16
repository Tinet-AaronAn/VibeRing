#include "voice.h"

#include <atomic>
#ifndef VOICE_HOST_TEST
#include <Arduino.h>
#include <M5Unified.h>
#include <utility/M5IOE1_Class.hpp>
#include <esp_heap_caps.h>
#include <mbedtls/platform_util.h>
#endif

namespace voice {
namespace {
constexpr uint32_t rate = 16000, limitMs = 15000;
constexpr size_t block = rate / 50, capacity = rate * limitMs / 1000;
constexpr size_t bytes = capacity * sizeof(int16_t);
static_assert(capacity % block == 0, "Use complete capture blocks");

enum class Phase { Idle, Recording, Ready, Erasing };
std::atomic<Phase> phase{Phase::Idle};
std::atomic<size_t> filled{0};
std::atomic<bool> closed{false};
int16_t* pcm = nullptr;
size_t retained = 0;  // Loop-owned snapshot; a late completion cannot extend it.
uint32_t started = 0;
TaskHandle_t worker = nullptr;
constexpr uint32_t startSignal = 1, stopSignal = 2;

uint32_t elapsedMs() { return millis() - started; }

// M5Unified 0.3.1 releases a complete block on its capture task. At the
// current rate record() here reuses the free slot without waiting for audio.
void released(void*, void* data, size_t length) {
  if (!recording()) return;
  const size_t next = (static_cast<int16_t*>(data) - pcm) + length;
  filled.store(next);
  if (next == capacity || !M5.Mic.record(pcm + next, block, rate, false)) {
    xTaskNotify(worker, stopSignal, eSetBits);
  }
}

void capture() {
  // The StopWatch's ES8311 post-start hook sleeps during cold start. Keep
  // that, the I2S shutdown join and the PSRAM wipe off the UI task.
  M5.Mic.setSampleRate(rate);
  M5.Mic.setBufferReleaseCallback(nullptr, released);
  if (M5.Mic.begin() && recording() && elapsedMs() < limitMs &&
      M5.Mic.record(pcm, block, rate, false)) {
    const uint32_t elapsed = elapsedMs();
    if (elapsed < limitMs) {
      // Also stop on time if the loop stalls or I2S stops delivering blocks.
      xTaskNotifyWait(0, UINT32_MAX, nullptr, pdMS_TO_TICKS(limitMs - elapsed));
    }
  }
  M5.Mic.end();  // Joins the capture task before we detach or free anything.
  M5.Mic.setBufferReleaseCallback(nullptr, nullptr);
  // Mic.end() powers down the analog path but leaves the shared audio rail on.
  M5.getIOExpander(0).digitalWrite(m5::M5IOE1_Class::gpio3, false);
  closed.store(true);
}

void run(void*) {
  for (;;) {
    uint32_t signals = 0;
    xTaskNotifyWait(0, UINT32_MAX, &signals, portMAX_DELAY);
    if ((signals & startSignal) && recording() && elapsedMs() < limitMs) capture();
    if (phase.load() == Phase::Erasing) {
      // Include any partially written block, not just the published prefix.
      mbedtls_platform_zeroize(pcm, bytes);
      heap_caps_free(pcm);
      pcm = nullptr;
      phase.store(Phase::Idle);
    }
  }
}
}  // namespace

bool begin() {
  if (phase.load() != Phase::Idle || M5.getBoard() != m5::board_t::board_M5StopWatch ||
      !M5.Mic.isEnabled() || M5.Mic.isRunning()) return false;
  pcm = static_cast<int16_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!pcm) return false;
  if (!worker && xTaskCreate(run, "voice", 4096, nullptr, 2, &worker) != pdPASS) {
    heap_caps_free(pcm);
    pcm = nullptr;
    return false;
  }
  filled.store(0);
  closed.store(false);
  started = millis();
  phase.store(Phase::Recording);
  xTaskNotify(worker, startSignal, eSetBits);
  return true;
}

void poll() {
  if (recording() && (closed.load() || filled.load() == capacity || elapsedMs() >= limitMs)) stop();
}

void stop() {
  if (!recording()) return;
  retained = filled.load();
  phase.store(retained ? Phase::Ready : Phase::Erasing);
  xTaskNotify(worker, stopSignal, eSetBits);
}

void clear() {
  if (!recording() && !ready()) return;
  phase.store(Phase::Erasing);
  xTaskNotify(worker, stopSignal, eSetBits);
}

bool recording() { return phase.load() == Phase::Recording; }
bool ready() { return phase.load() == Phase::Ready; }
const int16_t* data() { return ready() ? pcm : nullptr; }
size_t samples() { return recording() ? filled.load() : ready() ? retained : 0; }
}  // namespace voice
