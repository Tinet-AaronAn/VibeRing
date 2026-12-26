#pragma once

#ifdef VIBERING_WS175C
#include <stddef.h>
#include <stdint.h>

namespace voice {
// Observe the mailbox without consuming the worker's next notification.
bool cueInterrupted(bool recordingCue);
}

namespace ws {
namespace audio {
// Called only by the voice worker. Playback returns after DMA drains or a
// replacement arrives. Capture publishes nothing until a whole frame is read.
bool play(const int16_t* mono, size_t samples, uint8_t gain, bool recordingCue);
bool beginMic();
bool readFrame(int16_t* mono);
void end();
}  // namespace audio
}  // namespace ws
#endif
