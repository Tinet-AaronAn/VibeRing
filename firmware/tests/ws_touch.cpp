#include "ws_touch.h"
#include <cassert>

int main() {
  using namespace ws::touch;

  uint8_t chip[4] = {0x34, 0x12, 0x17, 0x92};
  assert(chipType(chip) == 0x9217 && validChip(chipType(chip)));
  uint8_t other[4] = {0, 0, 0x20, 0x92};
  assert(!validChip(chipType(other)));

  uint8_t check[4] = {0x01, 0x02, 0xca, 0xca};
  assert(validCheckcode(le32(check)));
  check[3] = 0xcb;
  assert(!validCheckcode(le32(check)));

  uint8_t fw[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  assert(validFirmware(le32(fw)));
  uint8_t blank[8] = {0xa5, 0xa5, 0xa5, 0xa5, 0, 0, 0, 0};
  assert(!validFirmware(le32(blank)));

  uint8_t echo[2] = {0x00, 0x1e};
  assert(modeEcho(echo) == handshake);
  echo[1] = 0x09;
  assert(modeEcho(echo) == normalMode);

  uint8_t report[7] = {0, 0, 0, 0, 0, 0, 0xab};
  assert(validReport(report, sizeof(report)));
  report[6] = 0;
  assert(!validReport(report, sizeof(report)));
  report[6] = 0xab;
  assert(!validReport(report, 6));

  assert(pollDue(1000, 900, false, true, false));
  assert(pollDue(1000, 900, false, false, true));
  assert(!pollDue(1099, 1000, false, false, false));
  assert(pollDue(1100, 1000, false, false, false));
  assert(!pollDue(1019, 1000, true, false, false));
  assert(pollDue(1020, 1000, true, false, false));
  assert(!pollDue(0x10, 0xfffffff0u, false, false, false));
  assert(pollDue(0x60, 0xfffffff0u, false, false, false));
  assert(reportExpected(true, false) && reportExpected(false, true));
  assert(!reportExpected(false, false));
}
