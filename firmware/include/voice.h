#pragma once

#include <stddef.h>
#include <stdint.h>

#include "sound.h"

// Single loop caller. The audio worker owns the board's shared codec;
// capture and playback must never run concurrently.
namespace voice {
constexpr uint32_t sampleRate = 16000, frameMs = 20, limitMs = 30000;
constexpr size_t frameSamples = sampleRate * frameMs / 1000;
constexpr size_t frameBytes = frameSamples * sizeof(int16_t);
constexpr size_t maxFrames = limitMs / frameMs;
// Covers the entire 10 s ready handshake plus scheduling headroom.
constexpr size_t ringFrames = 12000 / frameMs;
constexpr uint32_t catchUpMs = 12;

// Accept a new capture only when idle. Hardware starts asynchronously; if it
// fails, poll() returns to idle without publishing an empty recording.
bool begin(uint8_t cueVolume = 0, uint16_t seconds = 30);
// Release only after the network queue owns a copy. Short captures retain all frames.
void releaseFrame(size_t index);
bool failedCapture();
bool output(sound::Cue cue, uint8_t volume);
void poll();
void stop();   // Freeze complete 20 ms blocks; an empty recording is discarded.
void clear();  // Invalidate immediately, then wipe and free after Mic.end().

bool recording();
bool ready();
const int16_t* data();  // Short recordings only, valid from ready() until clear().
size_t samples();       // Complete int16_t samples, not bytes.
// Only complete, published frames are readable. Always signed PCM16-LE.
bool readFrame(size_t index, uint8_t (&out)[frameBytes]);
}  // namespace voice
