#pragma once

#include <stdint.h>

namespace ws {
// CST9217 reports the first point in the first seven bytes of D000.
// Match the two mirrored axes in Waveshare's rotation-0 Arduino example.
enum class Contact { Invalid, Released, Pressed };
inline Contact decode(const uint8_t* packet, int& x, int& y) {
  if (packet[6] != 0xab || (packet[4] & 0xf0)) return Contact::Invalid;
  const int points = packet[5] & 0x7f;
  if (!points) return Contact::Released;
  if (points != 1 || (packet[0] >> 4) >= 2) return Contact::Invalid;
  if ((packet[0] & 15) != 6) return Contact::Released;
  const int rawX = (packet[1] << 4) | (packet[3] >> 4);
  const int rawY = (packet[2] << 4) | (packet[3] & 15);
  if (rawX >= 466 || rawY >= 466) return Contact::Invalid;
  x = 465 - rawX;
  y = 465 - rawY;
  return Contact::Pressed;
}

class BootButton {
  bool last = false, pressed = false, armed = false;
  uint32_t changed = 0;
public:
  bool update(uint32_t now, bool low) {
    if (last != low) {
      changed = now;
      last = low;
    }
    if (now - changed >= 15) {
      if (!low) armed = true;
      pressed = armed && low;
    }
    return pressed;
  }
};

// PWR reaches the ESP32-S3 as SYS_OUT on GPIO3, high while pressed. Same
// 15 ms debounce and release-first arming as BOOT, opposite polarity.
class PowerButton {
  bool last = false, pressed = false, armed = false;
  uint32_t changed = 0;
public:
  bool update(uint32_t now, bool high) {
    if (last != high) {
      changed = now;
      last = high;
    }
    if (now - changed >= 15) {
      if (!high) armed = true;
      pressed = armed && high;
    }
    return pressed;
  }
};
}  // namespace ws
