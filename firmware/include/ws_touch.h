#pragma once

#include <stddef.h>
#include <stdint.h>

// CST9217 protocol constants and health policy shared by the board driver and
// host tests. Mirrors Waveshare's SensorLib TouchDrvCST92xx sequence.
namespace ws {
namespace touch {
constexpr uint8_t address = 0x5a;
constexpr uint8_t ack = 0xab;
constexpr uint16_t chipId = 0x9217;
constexpr uint8_t commandMode = 0x01;
constexpr uint8_t handshake = 0x1e;
constexpr uint8_t normalMode = 0x09;

// Sample without an interrupt as a fallback, so a missed edge or a controller
// that stopped asserting INT cannot freeze touch for the rest of the boot.
constexpr uint32_t activePollMs = 20;
constexpr uint32_t idlePollMs = 100;
constexpr uint32_t retryMs = 2000;
constexpr uint8_t maxBadReads = 6;

// Failure stage reported by wsdiag::record("touch.fail", stage, attempts).
enum Stage : uint8_t {
  Bus = 1,
  Command,
  Checkcode,
  Chip,
  Firmware,
  NormalHandshake,
  NormalMode,
};

inline uint32_t le32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
         (uint32_t(p[3]) << 24);
}

inline uint16_t chipType(const uint8_t* p) {
  return uint16_t(p[2]) | (uint16_t(p[3]) << 8);
}

inline bool validCheckcode(uint32_t code) { return (code & 0xffff0000u) == 0xcaca0000u; }
inline bool validChip(uint16_t chip) { return chip == chipId; }
inline bool validFirmware(uint32_t version) { return version != 0xa5a5a5a5u; }

// Register 0x0002 echoes the last command-mode byte in its second byte.
inline uint8_t modeEcho(const uint8_t* p) { return p[1]; }

// A CST9217 report always terminates its first seven bytes with 0xab.
inline bool validReport(const uint8_t* p, size_t n) { return n >= 7 && p[6] == ack; }

inline bool pollDue(uint32_t now, uint32_t last, bool touched, bool irq, bool intLow) {
  if (irq || intLow) return true;
  return now - last >= (touched ? activePollMs : idlePollMs);
}

// CST9217 only guarantees a point report while INT is asserted. A periodic
// read with no interrupt is a missed-edge fallback: a failed or empty read
// must leave the previous contact alone and must not cancel PWR.
inline bool reportExpected(bool irq, bool intLow) { return irq || intLow; }
}  // namespace touch
}  // namespace ws
