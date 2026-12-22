#pragma once

#include <M5GFX.h>

namespace photo {
// Stored pixels are native little-endian RGB565 (matching the upload protocol).
// M5GFX's uint16_t* image overload assumes byte-swapped RGB565, which scrambles
// the color channels; present the buffer as rgb565_t so it converts correctly.
template <typename Canvas>
inline void pushImage(Canvas& canvas, int32_t x, int32_t y, int32_t w, int32_t h,
                      const uint16_t* pixels) {
  canvas.pushImage(x, y, w, h, reinterpret_cast<const lgfx::rgb565_t*>(pixels));
}
}  // namespace photo
