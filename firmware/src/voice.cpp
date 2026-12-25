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
constexpr size_t ringFrames = 5000 / frameMs;
size_t slots = maxFrames, capacity = 0;
uint32_t durationMs = limitMs;
std::atomic<size_t> firstUnread{0};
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
constexpr uint32_t startSignal = 1, stopSignal = 2, outputSignal = 4;
// Latest cue only. A stop and a playback request may wake the same timed
// capture wait, so consume the mailbox even if the notification was merged.
std::atomic<uint32_t> playback{0};
uint8_t startVolume = 0;

uint32_t elapsedMs() { return millis() - started; }

// M5Unified 0.3.1 releases a complete block on its capture task. At the
// current rate record() here reuses the free slot without waiting for audio.
void released(void*, void*, size_t length) {
  if (!recording()) return;
  // Absolute counters survive wraparound. The producer never reserves an
  // unread slot, even if the network task stops accepting frames.
  const size_t next = filled.load() + length;
  filled.store(next);
  if (next < capacity) {
    const size_t pos = next % (slots * frameSamples);
    if (next / frameSamples - firstUnread.load() < slots && pos + frameSamples <= slots * frameSamples &&
        M5.Mic.record(pcm + pos, frameSamples, sampleRate, false)) return;
    if (recording()) failed.store(true);  // Never submit a truncated stream.
  }
  xTaskNotify(worker, stopSignal, eSetBits);
}

void capture() {
  // The StopWatch's ES8311 post-start hook sleeps during cold start. Keep
  // that, the I2S shutdown join and the PSRAM wipe off the UI task.
  sound::beforeMic(startVolume);
  if (!recording()) return sound::shutdown();
  M5.Mic.setSampleRate(sampleRate);
  M5.Mic.setBufferReleaseCallback(nullptr, released);
  if (M5.Mic.begin() && recording() && elapsedMs() < durationMs &&
      M5.Mic.record(pcm, frameSamples, sampleRate, false)) {
    const uint32_t elapsed = elapsedMs();
    if (elapsed < durationMs) {
      // Also stop on time if the loop stalls or I2S stops delivering blocks.
      xTaskNotifyWait(0, UINT32_MAX, nullptr, pdMS_TO_TICKS(durationMs - elapsed));
    }
  }
  M5.Mic.end();  // Joins the capture task before we detach or free anything.
  M5.Mic.setBufferReleaseCallback(nullptr, nullptr);
  sound::afterMic();
  if (!startVolume) sound::shutdown();
  closed.store(true);
}

void run(void*) {
  for (;;) {
    uint32_t signals = 0;
    // Allow the three-second opening phrase to drain before powering down.
    xTaskNotifyWait(0, UINT32_MAX, &signals, sound::powered() ? pdMS_TO_TICKS(3200) : portMAX_DELAY);
    if (!signals) sound::shutdown();
    if ((signals & startSignal) && recording() && elapsedMs() < durationMs) capture();
    const auto command = playback.exchange(0);
    if (command && !recording())
      sound::output(sound::Cue(command & 255), uint8_t(command >> 8));
    if (phase.load() == Phase::Erasing) {
      // Include any partially written block, not just the published prefix.
      mbedtls_platform_zeroize(pcm, slots * frameBytes);
      heap_caps_free(pcm);
      pcm = nullptr;
      phase.store(Phase::Idle);
    }
  }
}

bool ensureWorker() {
  return worker || xTaskCreate(run, "audio", 4096, nullptr, 2, &worker) == pdPASS;
}
}  // namespace

bool output(sound::Cue cue, uint8_t volume) {
  // Never wake the timed microphone wait for a UI sound.
  if (recording() || (cue == sound::Cue::Silent && !worker) || !ensureWorker()) return false;
  playback.store(0x10000u | (uint32_t(volume) << 8) | uint8_t(cue));
  xTaskNotify(worker, outputSignal, eSetBits);
  return true;
}

bool begin(uint8_t cueVolume, uint16_t seconds) {
  if (seconds != 30 && seconds != 120 && seconds != 300) return false;
  if (phase.load() != Phase::Idle || M5.getBoard() != m5::board_t::board_M5StopWatch ||
      !M5.Mic.isEnabled() || M5.Mic.isRunning()) return false;
  slots = seconds == 30 ? maxFrames : ringFrames;
  durationMs = uint32_t(seconds) * 1000;
  capacity = size_t(seconds) * sampleRate;
  firstUnread.store(0);
  pcm = static_cast<int16_t*>(heap_caps_malloc(slots * frameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!pcm) return false;
  if (!ensureWorker()) {
    heap_caps_free(pcm);
    pcm = nullptr;
    return false;
  }
  filled.store(0);
  closed.store(false);
  failed.store(false);
  playback.store(0);
  startVolume = cueVolume;
  started = millis();
  phase.store(Phase::Recording);
  xTaskNotify(worker, startSignal, eSetBits);
  return true;
}

void poll() {
  if (recording() && (failed.load() || closed.load() || filled.load() == capacity || elapsedMs() >= durationMs)) stop();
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
const int16_t* data() { return ready() && slots == maxFrames ? pcm : nullptr; }
size_t samples() { return recording() ? filled.load() : ready() ? retained : 0; }

bool failedCapture() { return failed.load(); }
void releaseFrame(size_t index) {
  if (slots == ringFrames && index == firstUnread.load() && index * frameSamples < samples())
    firstUnread.store(index + 1);
}

bool readFrame(size_t index, uint8_t (&out)[frameBytes]) {
  if (index >= capacity / frameSamples || index < firstUnread.load()) return false;
  const size_t start = index * frameSamples, count = samples();
  if (start >= count || (count - start < frameSamples && !ready())) return false;
  for (size_t i = 0; i < frameSamples; ++i) {
    const uint16_t value = start + i < count ? uint16_t(pcm[(index % slots) * frameSamples + i]) : 0;
    out[2*i] = uint8_t(value);
    out[2*i+1] = uint8_t(value >> 8);
  }
  return true;
}
}  // namespace voice
