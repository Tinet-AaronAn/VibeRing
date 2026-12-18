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
constexpr size_t capacity = frameSamples * maxFrames;
constexpr size_t bytes = capacity * sizeof(int16_t);
static_assert(frameBytes == 640 && maxFrames == 1500, "Companion v1 PCM format");

enum class Phase { Idle, Recording, Ready, Erasing };
std::atomic<Phase> phase{Phase::Idle};
std::atomic<size_t> filled{0};
std::atomic<bool> closed{false};
std::atomic<bool> failed{false};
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
  if (next < capacity) {
    if (M5.Mic.record(pcm + next, frameSamples, sampleRate, false)) return;
    if (recording()) failed.store(true);  // Never submit a truncated stream.
  }
  xTaskNotify(worker, stopSignal, eSetBits);
}

void capture() {
  // The StopWatch's ES8311 post-start hook sleeps during cold start. Keep
  // that, the I2S shutdown join and the PSRAM wipe off the UI task.
  M5.Mic.setSampleRate(sampleRate);
  M5.Mic.setBufferReleaseCallback(nullptr, released);
  if (M5.Mic.begin() && recording() && elapsedMs() < limitMs &&
      M5.Mic.record(pcm, frameSamples, sampleRate, false)) {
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
  failed.store(false);
  started = millis();
  phase.store(Phase::Recording);
  xTaskNotify(worker, startSignal, eSetBits);
  return true;
}

void poll() {
  if (recording() && (failed.load() || closed.load() || filled.load() == capacity || elapsedMs() >= limitMs)) stop();
}

void stop() {
  if (!recording()) return;
  retained = failed.load() ? 0 : filled.load();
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

bool readFrame(size_t index, uint8_t (&out)[frameBytes]) {
  if (index >= maxFrames) return false;
  const size_t start = index * frameSamples, count = samples();
  if (start >= count || (count - start < frameSamples && !ready())) return false;
  for (size_t i = 0; i < frameSamples; ++i) {
    const uint16_t value = start + i < count ? uint16_t(pcm[start + i]) : 0;
    out[2*i] = uint8_t(value);
    out[2*i+1] = uint8_t(value >> 8);
  }
  return true;
}
}  // namespace voice
