#pragma once

#include <stdint.h>

namespace ws {
// Touch, PMIC and the two codecs share one I2C bus. Keep each register
// transaction (including its repeated start) under the same lock.
class BusLock {
public:
  BusLock();
  ~BusLock();
  BusLock(const BusLock&) = delete;
  BusLock& operator=(const BusLock&) = delete;
};

struct Input {
  int x = 0, y = 0;
  bool touched = false, boot = false, power = false, cancel = false;
};

bool beginBoard();
Input sample(uint32_t now);
int batteryPercent(bool& charging);
bool powerOff();
bool hasTouch();
bool hasPower();
bool hasDisplay();
}  // namespace ws
