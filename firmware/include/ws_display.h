#pragma once

#ifdef VIBERING_WS175C
#include <M5GFX.h>

namespace ws {
// Safe for global references. Only beginDisplay() touches the hardware.
lgfx::LGFX_Device& display();

// Call after powering the display and enabling PSRAM, before drawing.
bool beginDisplay();
}  // namespace ws
#endif
