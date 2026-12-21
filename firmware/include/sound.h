#pragma once

#include <stdint.h>

namespace sound {
enum Mode : uint8_t { Off, AlertsOnly, Full };
// Stored as a level index. Append new levels to preserve existing preferences.
constexpr uint8_t gains[] = {90, 145, 205, 255};
constexpr uint8_t volumeLevels = sizeof(gains) / sizeof(gains[0]);
constexpr uint8_t defaultVolume = volumeLevels - 1;
enum class Cue : uint8_t {
  Silent, Step, Wrap, FocusPending, Enter, Back, Page, Scroll, Bottom, Key, Erase,
  Blocked, Beat1, Beat2, Lock, Cancel, Power, Record, Stop, Preview,
  Boot, Shutdown, Wifi, Online, Daily, NewTask, Reply, Done, Error, Waiting, Draft, Accepted, Failed,
  Count
};

// UI task. Collapse changes in one frame; never play from a render callback.
void configure(Mode mode, uint8_t level);
void play(Cue cue);
void tick(uint32_t now, bool wifi, bool online, bool asleep);
uint8_t recordVolume();
// Start only after the power key is released. Muted or failed playback
// must not delay shutdown indefinitely.
void farewell(uint32_t now);
bool farewellFinished(uint32_t now);

// Only the voice worker may touch the shared codec, clocks and amplifier.
void output(Cue cue, uint8_t volume);
void beforeMic(uint8_t volume);
void afterMic();
bool powered();
void shutdown();
}  // namespace sound
