#pragma once

#include <stdint.h>

namespace ota {
// Confirm the running firmware image on boot so a healthy OTA build cancels
// automatic bootloader rollback. NVS partitions are never modified.
void begin();

// Network task only. Call once Wi-Fi is connected and SNTP clock is synced.
// Checks for a newer VibeRing release once per boot; if found, streams it
// into the inactive OTA partition, verifies SHA-256, and reboots.
void tick();

bool pending();
bool busy();
uint8_t progress();
}  // namespace ota
