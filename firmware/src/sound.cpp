#include "sound_pcm.h"
#include "voice.h"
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
#endif

namespace sound {
namespace {
// Loop-owned. Controls replace each other; asynchronous changes share one
// priority slot per category so repeated updates cannot build a backlog.
Mode mode = Off;
uint8_t volume = 0;
Cue action = Cue::Silent, task = Cue::Silent, result = Cue::Silent;
bool boot = false, daily = false, stopOutput = false;
uint32_t started = 0, busyMs = 0;
uint32_t lastTask = 0u - 1500;
Cue previousTask = Cue::Silent;
std::atomic<bool> closingDone{true};
uint32_t closingAt = 0;

struct Link {
  bool up = false, pending = false;
  uint32_t last = 0u - 8000;
  void update(bool connected, uint32_t now) {
    if (!connected) pending = false;
    else if (!up && now-last >= 8000) pending = true;
    up = connected;
  }
  void consume(uint32_t now) { pending = false; last = now; }
};
Link network, cloud;

void discard() {
  action = task = result = Cue::Silent;
  boot = daily = network.pending = cloud.pending = false;
  busyMs = 0;
}

// Worker-owned. The mixer retains the PCM pointer after playRaw returns.
// Cache short cues only. The two scores share one temporary allocation;
// release it after joining the mixer, never while it can still read PCM.
bool rail = false;
int16_t* score = nullptr;
void endPlayback() {
#ifdef VIBERING_WS175C
  ws::audio::end();
  rail = false;
#else
  if (M5.Speaker.isRunning()) M5.Speaker.end();
#endif
  if (score) {
    heap_caps_free(score);
    score = nullptr;
  }
}

bool start(Cue cue, uint8_t gain) {
  if (!gain) return false;
#ifndef VIBERING_WS175C
  if (!M5.Speaker.isEnabled() || M5.getBoard() != m5::board_t::board_M5StopWatch)
    return false;
#endif
  static int16_t* clips[unsigned(Cue::Count)]{};
  if (score) endPlayback();
  auto& data = music(cue) ? score : clips[unsigned(cue)];
  const Phrase p = phrase(cue);
  if (!data) {
    data = static_cast<int16_t*>(heap_caps_malloc(p.samples()*sizeof(int16_t),
                                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!data) return false;
    synthesize(cue, data);
  }
  rail = true;
#ifdef VIBERING_WS175C
  if (ws::audio::play(data, p.samples(), gain, cue == Cue::Record)) return true;
#else
  M5.Speaker.setVolume(gain);
  if (M5.Speaker.playRaw(data, p.samples(), rate, false, 1, 0, true)) return true;
  M5.Speaker.end();  // A failed I2S start may already have enabled the PA.
#endif
  endPlayback();
  return false;
}
}  // namespace

void configure(Mode next, uint8_t level) {
  volume = gains[level < volumeLevels ? level : defaultVolume];
  if (mode != next) {
    discard();
    stopOutput = next == Off;
    mode = next;
  }
}

uint8_t recordVolume() { return mode == Full ? volume : 0; }

void farewell(uint32_t now) {
  discard();
  closingAt = now;
  closingDone.store(mode == Off);
  if (mode != Off && !voice::output(Cue::Shutdown, volume)) closingDone.store(true);
}

bool farewellFinished(uint32_t now) {
  return closingDone.load() || now-closingAt >= musicMs + 500;
}

void play(Cue cue) {
  if (cue == Cue::Silent || mode == Off || (mode == AlertsOnly && cue < Cue::Preview)) return;
  if (cue == Cue::Boot) boot = true;
  else if (cue == Cue::Daily) daily = true;
  else if (cue >= Cue::NewTask && cue <= Cue::Waiting) {
    if (cue > task) task = cue;  // Waiting > error > done > reply > new.
  } else if (cue >= Cue::Draft) result = cue;
  else action = cue;
}

void tick(uint32_t now, bool wifi, bool online, bool asleep) {
  network.update(wifi, now);
  cloud.update(wifi && online, now);
  if (voice::recording() || mode == Off) {
    discard();
    if (stopOutput) voice::output(Cue::Silent, 0);
    stopOutput = false;
    return;
  }
  if (!online || (task == previousTask && now-lastTask < 1500)) task = Cue::Silent;
  Cue next = action;
  action = Cue::Silent;
  if (next == Cue::Silent) {
    if (now-started < busyMs) return;
    if (boot) { next = Cue::Boot; boot = false; }
    else if (result != Cue::Silent) { next = result; result = Cue::Silent; }
    else if (network.pending) { next = Cue::Wifi; network.consume(now); }
    else if (cloud.pending) { next = Cue::Online; cloud.consume(now); }
    else if (task != Cue::Silent) {
      next = previousTask = task;
      lastTask = now;
      task = Cue::Silent;
    }
    else if (daily) { next = Cue::Daily; daily = false; }
    else {
      if (asleep && busyMs) voice::output(Cue::Silent, 0);
      busyMs = 0;
      return;
    }
  }
  started = now;
  busyMs = phrase(next).duration() + 65;
  voice::output(next, volume);
}

bool powered() { return rail; }

void shutdown() {
  if (!rail) return;
  endPlayback();
#ifndef VIBERING_WS175C
  M5.getIOExpander(0).digitalWrite(m5::M5IOE1_Class::gpio3, false);
  rail = false;
#endif
}

void output(Cue cue, uint8_t gain) {
  if (cue == Cue::Silent) return shutdown();
#ifdef VIBERING_WS175C
  start(cue, gain);  // The worker has already drained DMA on return.
  if (cue == Cue::Shutdown) {
#else
  const bool playing = start(cue, gain);
  if (cue == Cue::Shutdown) {
    // Count from the actual enqueue, not the gesture. Only the audio worker
    // waits; the main loop still services the network and checks OTA.
    if (playing) vTaskDelay(pdMS_TO_TICKS(musicMs + 65));
#endif
    shutdown();
    closingDone.store(true);
  }
}

#ifdef VIBERING_WS175C
void beforeMic(uint8_t gain) {
  start(Cue::Record, gain);
  shutdown();  // Release stereo I2S0 before switching to four-slot RX.
}

void afterMic() { ws::audio::end(); }
#else
void beforeMic(uint8_t gain) {
  if (start(Cue::Record, gain)) {
    // The mixer releases its buffer before DMA drains. Wait on the audio
    // worker only; end() then disables the PA and joins the playback task.
    vTaskDelay(pdMS_TO_TICKS(phrase(Cue::Record).duration() + 12));
  }
  endPlayback();
}

// Mic.end() leaves G3 on. Reuse it for the stop cue instead of rapidly
// power-cycling the codec, then release it at the worker's idle timeout.
void afterMic() { rail = true; }
#endif
}  // namespace sound
