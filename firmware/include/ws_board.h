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
  // boot: debounced GPIO0 level. pwr: debounced GPIO3 (SYS_OUT) level,
  // high while the PMU power key is held.
  bool touched = false, boot = false, pwr = false, cancel = false;
};

bool beginBoard();
Input sample(uint32_t now);
int batteryPercent(bool& charging);
bool powerOff();
// PMU hardware long-press power-off time (register 0x27 OFFLEVEL), or 0
// when the PMU was not read. Firmware only reads it; the value is kept.
uint32_t powerOffLevelMs();
bool hasTouch();
bool hasPower();
bool hasDisplay();
}  // namespace ws
