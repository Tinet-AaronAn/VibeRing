#pragma once

#include <stddef.h>
#include <stdint.h>

// Single loop caller, exclusive use of M5.Mic. Set internal_mic=true and
// internal_spk=false before M5.begin(); this configures but does not start it.
namespace voice {
// Accept a new capture only when idle. Hardware starts asynchronously; if it
// fails, poll() returns to idle without publishing an empty recording.
bool begin();
void poll();
void stop();   // Freeze complete 20 ms blocks; an empty recording is discarded.
void clear();  // Invalidate immediately, then wipe and free after Mic.end().

bool recording();
bool ready();
const int16_t* data();  // 16 kHz mono PCM, valid from ready() until clear().
size_t samples();       // Complete int16_t samples, not bytes.
}  // namespace voice
