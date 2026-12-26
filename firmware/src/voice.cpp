#include "voice.h"
#include "ws_diagnostics.h"

#include <atomic>
#ifndef VOICE_HOST_TEST
#include <Arduino.h>
#ifdef VIBERING_WS175C
#include "ws_audio.h"
#else
#include <M5Unified.h>
#include <utility/M5IOE1_Class.hpp>
#endif
#include <esp_heap_caps.h>
#include <mbedtls/platform_util.h>
#endif

namespace voice {
namespace {
size_t slots = maxFrames, capacity = 0;
uint32_t durationMs = limitMs;
std::atomic<size_t> firstUnread{0};
static_assert(frameBytes == 640 && maxFrames == 1500, "Companion v1 PCM format");

enum class Phase { Idle, Recording, Ready, Erasing };
std::atomic<Phase> phase{Phase::Idle};
// Publish failure in the same word as the sample count: stop() must never
// pair an old success flag with a failed capture's final frame count.
constexpr size_t invalidCapture = SIZE_MAX;
std::atomic<size_t> filled{0};
std::atomic<uint32_t> lastPublished{0};
std::atomic<bool> closed{false};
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

// Absolute frame numbers survive wraparound. Only reuse a slot after the
// loop has successfully handed off a copy to the network queue.
int16_t* reserveFrame(size_t index) {
  const size_t unread = index - firstUnread.load();
  if (unread < slots) return pcm + (index % slots) * frameSamples;
  filled.store(invalidCapture);
  WS_TRACE("ring.full", index, unread);
  return nullptr;
}

bool stalled() {
  const uint32_t last = lastPublished.load();
  return millis() - last >= 1000;
}

bool publishFrame(size_t next) {
  if (!recording()) return false;
  if (next > frameSamples && stalled()) {
    filled.store(invalidCapture);
    WS_TRACE("mic.stalled", next / frameSamples);
    return false;
  }
  lastPublished.store(millis());
  filled.store(next);
  return true;
}

#ifdef VIBERING_WS175C
void capture() {
  sound::beforeMic(startVolume);
  if (!recording()) return;
  if (!ws::audio::beginMic()) {
    if (recording()) filled.store(invalidCapture);
  } else {
    WS_TRACE("mic.ready", elapsedMs(), slots);
    for (size_t next = 0; next < capacity && recording() && elapsedMs() < durationMs;
         next += frameSamples) {
      auto* target = reserveFrame(next / frameSamples);
      if (!target) break;
      if (!ws::audio::readFrame(target)) {
        if (recording()) filled.store(invalidCapture);
        break;
      }
      if (!publishFrame(next + frameSamples)) break;
    }
  }
  sound::afterMic();
  closed.store(true);
}
#else
// M5Unified 0.3.1 releases a complete block on its capture task. At the
// current rate record() here reuses the free slot without waiting for audio.
void released(void*, void* buffer, size_t length) {
  if (!recording()) return;
  const size_t offset = filled.load();
  const size_t next = offset + frameSamples;
  if (length != frameSamples || offset >= capacity ||
      buffer != pcm + offset % (slots * frameSamples)) {
    filled.store(invalidCapture);
    WS_TRACE("mic.bad_frame", length);
  } else if (publishFrame(next) && next < capacity && recording() && elapsedMs() < durationMs) {
    auto* target = reserveFrame(next / frameSamples);
    if (target && M5.Mic.record(target, frameSamples, sampleRate, false)) return;
    if (target && recording() && elapsedMs() < durationMs) {
      filled.store(invalidCapture);
      WS_TRACE("mic.requeue_failed", next / frameSamples);
    }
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
    WS_TRACE("mic.ready", elapsed, slots);
    if (elapsed < durationMs) {
      // Also stop on time if the loop stalls or I2S stops delivering blocks.
      xTaskNotifyWait(0, UINT32_MAX, nullptr, pdMS_TO_TICKS(durationMs - elapsed));
    }
  } else if (recording()) {
    filled.store(invalidCapture);
    WS_TRACE("mic.start_failed");
  }
  M5.Mic.end();  // Joins the capture task before we detach or free anything.
  M5.Mic.setBufferReleaseCallback(nullptr, nullptr);
  sound::afterMic();
  if (!startVolume) sound::shutdown();
  closed.store(true);
}
#endif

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
#ifdef VIBERING_WS175C
  // Allocate and release the I2S interrupt on the same core.
  return worker || xTaskCreatePinnedToCore(run, "audio", 4096, nullptr, 2, &worker,
                                           ARDUINO_RUNNING_CORE) == pdPASS;
#else
  return worker || xTaskCreate(run, "audio", 4096, nullptr, 2, &worker) == pdPASS;
#endif
}
}  // namespace

#ifdef VIBERING_WS175C
bool cueInterrupted(bool recordingCue) {
  return recordingCue != recording() || playback.load() != 0;
}
#endif

bool output(sound::Cue cue, uint8_t volume) {
  // Never wake the timed microphone wait for a UI sound.
  if (recording() || (cue == sound::Cue::Silent && !worker) || !ensureWorker()) return false;
  playback.store(0x10000u | (uint32_t(volume) << 8) | uint8_t(cue));
  xTaskNotify(worker, outputSignal, eSetBits);
  return true;
}

bool begin(uint8_t cueVolume, uint16_t seconds) {
  if (seconds != 30 && seconds != 120 && seconds != 300) return false;
  if (phase.load() != Phase::Idle) return false;
#ifndef VIBERING_WS175C
  if (M5.getBoard() != m5::board_t::board_M5StopWatch ||
      !M5.Mic.isEnabled() || M5.Mic.isRunning()) return false;
#endif
  slots = seconds == 30 ? maxFrames : ringFrames;
  durationMs = uint32_t(seconds) * 1000;
  capacity = size_t(seconds) * sampleRate;
  firstUnread.store(0);
  pcm = static_cast<int16_t*>(heap_caps_malloc(slots * frameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!pcm) {
    WS_TRACE("mic.no_memory", slots * frameBytes, heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    return false;
  }
  if (!ensureWorker()) {
    WS_TRACE("mic.no_worker");
    heap_caps_free(pcm);
    pcm = nullptr;
    return false;
  }
  filled.store(0);
  closed.store(false);
  playback.store(0);
  startVolume = cueVolume;
  started = millis();
  phase.store(Phase::Recording);
  xTaskNotify(worker, startSignal, eSetBits);
  return true;
}

void poll() {
  if (!recording()) return;
  const size_t count = filled.load();
  if (closed.load() || count >= capacity || elapsedMs() >= durationMs || (count && stalled())) stop();
}

void stop() {
  if (!recording()) return;
  retained = samples();
  // M5Unified can keep waiting for DMA without a final callback. A timeout
  // after a stalled capture is not a successful end of the utterance.
  if (retained && retained < capacity && stalled()) {
    WS_TRACE("mic.stalled", retained / frameSamples);
    filled.store(invalidCapture);
    retained = 0;
  }
  phase.store(retained ? Phase::Ready : Phase::Erasing);
  WS_TRACE("mic.stop", elapsedMs(), retained / frameSamples);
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
size_t samples() {
  if (!recording()) return ready() ? retained : 0;
  const size_t count = filled.load();
  return count == invalidCapture ? 0 : count;
}

bool failedCapture() { return filled.load() == invalidCapture; }
void releaseFrame(size_t index) {
  if (slots == ringFrames && index == firstUnread.load() && index * frameSamples < samples())
    firstUnread.store(index + 1);
}

bool readFrame(size_t index, uint8_t (&out)[frameBytes]) {
  if (index >= capacity / frameSamples || index < firstUnread.load()) return false;
  if (index >= samples() / frameSamples) return false;
  const auto* frame = pcm + (index % slots) * frameSamples;
  for (size_t i = 0; i < frameSamples; ++i) {
    const uint16_t value = uint16_t(frame[i]);
    out[2*i] = uint8_t(value);
    out[2*i+1] = uint8_t(value >> 8);
  }
  return true;
}
}  // namespace voice
