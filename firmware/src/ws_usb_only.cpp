#ifdef VIBERING_WS175C
#include "ota.h"

// The existing manifest endpoint serves StopWatch images only. Do not link
// either its HTTP client or its OTA writer into the Waveshare firmware.
namespace ota {
void begin() {}
Status status() {
  Status s;
  s.state = State::Failed;
  return s;
}
bool requestCheck() { return false; }
bool requestInstall() { return false; }
bool pending() { return false; }
void tick() {}
void offline() {}
}  // namespace ota
#endif
