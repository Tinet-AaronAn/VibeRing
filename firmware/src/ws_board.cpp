#ifdef VIBERING_WS175C
#include "ws_board.h"
#include "ws_input.h"
#include "ws_touch.h"
#include "ws_display.h"
#include "ws_diagnostics.h"
#include <Arduino.h>
#include <Wire.h>
#include <freertos/semphr.h>

namespace ws {
namespace {
// ESP32-S3-Touch-AMOLED-1.75C, not the 1.75 or 1.8 variants.
constexpr uint8_t sda = 15, scl = 14, touchReset = 2, touchInt = 11;
constexpr uint8_t pmu = 0x34, shortPress = 0x08;
constexpr uint8_t cst = touch::address;
SemaphoreHandle_t bus;
bool powerReady, touchReady, displayReady, busReady;
volatile bool interruptPending;
BootButton button;
PowerButton pwrButton;
uint32_t powerOffMs;
uint32_t touchAttemptAt;
uint8_t touchBadReads;

void IRAM_ATTR onTouch() { interruptPending = true; }

bool send(uint8_t address, const uint8_t* data, size_t size, bool stop = true) {
  Wire.beginTransmission(address);
  const size_t sent = Wire.write(data, size);
  return Wire.endTransmission(stop) == 0 && sent == size;
}

bool readBytes(uint8_t address, const uint8_t* command, size_t commandSize,
               uint8_t* data, size_t size) {
  if (!send(address, command, commandSize, false)) return false;
  const size_t n = Wire.requestFrom(address, size_t(size), true);
  for (size_t i = 0; i < n && i < size; ++i) data[i] = Wire.read();
  return n == size;
}

bool beginBus() {
  if (busReady) return true;
  busReady = Wire.begin(sda, scl, 400000);
  if (busReady) Wire.setTimeOut(25);
  return busReady;
}

bool readRegister(uint8_t reg, uint8_t& value) {
  if (!send(pmu, &reg, 1, false) || Wire.requestFrom(pmu, size_t(1), true) != 1) return false;
  value = Wire.read();
  return true;
}

bool setBits(uint8_t reg, uint8_t mask) {
  uint8_t value;
  if (!readRegister(reg, value)) return false;
  const uint8_t command[] = {reg, uint8_t(value | mask)};
  return send(pmu, command, sizeof(command));
}

bool clearShortPress() {
  // INTSTS2 is write-one-to-clear. Do not acknowledge unrelated events.
  const uint8_t command[] = {0x49, shortPress};
  return send(pmu, command, sizeof(command));
}

Contact readPoint(int& x, int& y, bool& bad) {
  bad = false;
  BusLock lock;
  const uint8_t query[] = {0xd0, 0x00};
  const uint8_t ack[] = {0xd0, 0x00, touch::ack};
  uint8_t data[15];
  if (!send(cst, query, sizeof(query), false)) {
    bad = true;
    return Contact::Invalid;
  }
  const size_t n = Wire.requestFrom(cst, size_t(sizeof(data)), true);
  for (size_t i = 0; i < n && i < sizeof(data); ++i) data[i] = Wire.read();
  if (n != sizeof(data) || !send(cst, ack, sizeof(ack))) {
    bad = true;
    return Contact::Invalid;
  }
  // A wrong/absent report trailer means the controller is not answering as a
  // normal CST9217 (garbage, boot mode, or a truncated transfer). Multi-touch
  // and cover-screen packets still carry 0xab and are only ignored.
  if (!touch::validReport(data, sizeof(data))) {
    bad = true;
    return Contact::Invalid;
  }
  return decode(data, x, y);
}

void resetTouch() {
  digitalWrite(touchReset, LOW);
  delay(10);
  digitalWrite(touchReset, HIGH);
}

// SensorLib setMode(CST92_MODE_NORMAL): enter command mode with two 0xD1 0x1E
// writes, verify the 0x0002 echo, then write 0xD1 0x09 and read it back.
bool enterNormalMode(uint8_t& stage) {
  bool echoed = false;
  for (int i = 0; i < 3 && !echoed; ++i) {
    const uint8_t enter[] = {0xd1, touch::handshake};
    if (!send(cst, enter, sizeof(enter)) || !send(cst, enter, sizeof(enter))) {
      delay(20);
      continue;
    }
    const uint8_t query[] = {0x00, 0x02};
    uint8_t reply[4] = {};
    if (!readBytes(cst, query, sizeof(query), reply, sizeof(reply))) {
      delay(20);
      continue;
    }
    echoed = touch::modeEcho(reply) == touch::handshake;
  }
  if (!echoed) {
    stage = touch::NormalHandshake;
    return false;
  }
  const uint8_t normal[] = {0xd1, touch::normalMode};
  if (!send(cst, normal, sizeof(normal))) {
    stage = touch::NormalMode;
    return false;
  }
  const uint8_t query[] = {0x00, 0x02};
  uint8_t reply[2] = {};
  if (!readBytes(cst, query, sizeof(query), reply, sizeof(reply)) ||
      touch::modeEcho(reply) != touch::normalMode) {
    stage = touch::NormalMode;
    return false;
  }
  delay(10);
  return true;
}

// Full vendor sequence: reset, wait out boot, enter command mode, verify
// checkcode/chip/firmware, then confirm normal reporting mode by readback.
bool initTouchOnce(uint8_t& stage) {
  resetTouch();
  delay(30);
  const uint8_t command[] = {0xd1, touch::commandMode};
  if (!send(cst, command, sizeof(command))) {
    stage = touch::Command;
    return false;
  }
  delay(10);
  uint8_t reply[8] = {};
  const uint8_t check[] = {0xd1, 0xfc};
  if (!readBytes(cst, check, sizeof(check), reply, 4) ||
      !touch::validCheckcode(touch::le32(reply))) {
    stage = touch::Checkcode;
    return false;
  }
  const uint8_t chip[] = {0xd2, 0x04};
  if (!readBytes(cst, chip, sizeof(chip), reply, 4) ||
      !touch::validChip(touch::chipType(reply))) {
    stage = touch::Chip;
    return false;
  }
  const uint8_t fw[] = {0xd2, 0x08};
  if (!readBytes(cst, fw, sizeof(fw), reply, sizeof(reply)) ||
      !touch::validFirmware(touch::le32(reply))) {
    stage = touch::Firmware;
    return false;
  }
  if (!enterNormalMode(stage)) return false;
  stage = 0;
  return true;
}

bool initTouch(uint8_t maxAttempts, uint8_t& stage, uint8_t& used) {
  stage = 0;
  used = 0;
  if (!beginBus()) {
    touchReady = false;
    touchAttemptAt = millis();
    stage = touch::Bus;
    return false;
  }
  if (touchReady) detachInterrupt(digitalPinToInterrupt(touchInt));
  touchReady = false;
  interruptPending = false;
  touchBadReads = 0;
  BusLock lock;
  for (used = 1; used <= maxAttempts; ++used) {
    touchAttemptAt = millis();
    if (initTouchOnce(stage)) {
      touchReady = true;
      interruptPending = false;
      attachInterrupt(digitalPinToInterrupt(touchInt), onTouch, FALLING);
      return true;
    }
    if (used < maxAttempts) delay(40);
  }
  return false;
}
}  // namespace

BusLock::BusLock() { xSemaphoreTakeRecursive(bus, portMAX_DELAY); }
BusLock::~BusLock() { xSemaphoreGiveRecursive(bus); }

bool beginBoard() {
  bus = xSemaphoreCreateRecursiveMutex();
  if (!bus) return false;
  pinMode(0, INPUT_PULLUP);
  pinMode(3, INPUT);  // SYS_OUT: PWR key state, high while pressed.
  pinMode(46, OUTPUT);
  digitalWrite(46, LOW);
  pinMode(touchInt, INPUT_PULLUP);
  pinMode(touchReset, OUTPUT);
  digitalWrite(touchReset, LOW);
  delay(30);
  digitalWrite(touchReset, HIGH);
  const bool ready = beginBus();
  uint8_t chip;
  powerReady = ready && readRegister(0x03, chip) && chip == 0x4a;
  if (powerReady) {
    // Detection and measurement only. Leave charger limits, NTC, voltage
    // rails and the independent hardware long-press shutdown untouched.
    setBits(0x68, 1);
    setBits(0x30, 1);
    setBits(0x41, shortPress);
    clearShortPress();
    // OFFLEVEL (0x27 bits[3:2]) is the PMU's own long-press power-off
    // time. Read-only here: the firmware shutdown window must fit inside
    // it, and the hardware cut-off stays as the last-resort shutdown.
    uint8_t level;
    if (readRegister(0x27, level)) {
      static constexpr uint32_t offMs[] = {4000, 6000, 8000, 10000};
      powerOffMs = offMs[(level >> 2) & 3];
    }
  }
  displayReady = beginDisplay();
  delay(100);
  uint8_t stage = 0, used = 0;
  if (ready) {
    if (initTouch(3, stage, used)) {
      WS_TRACE("touch.init", 1, used);
    } else {
      WS_TRACE("touch.init", 0, used);
      WS_TRACE("touch.fail", stage, used);
    }
  } else {
    touchAttemptAt = millis();
    WS_TRACE("touch.init", 0, 0);
    WS_TRACE("touch.fail", touch::Bus, 0);
  }
  if (powerReady) clearShortPress();
  return displayReady;
}

Input sample(uint32_t now) {
  static Input state;
  static uint32_t lastTouch, lastPoll;
  static wsdiag::RateLimit failLog;
  state.cancel = false;
  state.boot = button.update(now, digitalRead(0) == LOW);
  state.pwr = pwrButton.update(now, digitalRead(3) == HIGH);
  if (!touchReady) {
    if (now - touchAttemptAt >= touch::retryMs) {
      uint8_t stage = 0, used = 0;
      if (initTouch(1, stage, used)) {
        state.touched = false;
        state.cancel = true;
        lastTouch = lastPoll = millis();
        WS_TRACE("touch.recover", 1, 0);
      } else if (failLog.allow(now)) {
        WS_TRACE("touch.fail", stage, 1);
      }
    }
    return state;
  }
  const bool irq = interruptPending;
  const bool low = digitalRead(touchInt) == LOW;
  // INT pulses on reports, but poll periodically too: a missed edge or a
  // controller that stopped asserting INT must not freeze touch forever.
  if (touch::pollDue(now, lastPoll, state.touched, irq, low)) {
    interruptPending = false;
    lastPoll = now;
    const bool expected = touch::reportExpected(irq, low);
    bool bad = false;
    const Contact event = readPoint(state.x, state.y, bad);
    // No INT and no usable report: the controller simply has nothing new.
    // Counting that as a lost controller resets touch about every 0.7 s and
    // keys.block() on each cancel, so a 0.8 s PWR hold can never finish.
    if (!expected && (bad || event == Contact::Invalid)) return state;
    lastTouch = now;
    if (bad && ++touchBadReads >= touch::maxBadReads) {
      WS_TRACE("touch.lost", touchBadReads, 0);
      uint8_t stage = 0, used = 0;
      if (initTouch(1, stage, used)) {
        state.touched = false;
        state.cancel = true;
        lastTouch = lastPoll = millis();
        WS_TRACE("touch.recover", 1, 0);
      } else {
        state.touched = false;
        state.cancel = true;
        if (failLog.allow(now)) WS_TRACE("touch.fail", stage, 1);
      }
      return state;
    }
    if (!bad) touchBadReads = 0;
    state.cancel = bad || event == Contact::Invalid;
    state.touched = !bad && event == Contact::Pressed;
  } else if (state.touched && now - lastTouch > 1200) {
    state.cancel = true;
    state.touched = false;
  }
  return state;
}

int batteryPercent(bool& charging) {
  charging = false;
  if (!powerReady) return -1;
  BusLock lock;
  uint8_t status, mode, percent;
  if (!readRegister(0x00, status) || !readRegister(0x01, mode)) return -1;
  if (!(status & 8)) return (status & 32) && !(mode & 8) ? -2 : -1;
  charging = (mode >> 5) == 1;
  return readRegister(0xa4, percent) && percent <= 100 ? percent : -1;
}

bool powerOff() {
  BusLock lock;
  return powerReady && setBits(0x10, 1);
}
uint32_t powerOffLevelMs() { return powerReady ? powerOffMs : 0; }
bool hasTouch() { return touchReady; }
bool hasPower() { return powerReady; }
bool hasDisplay() { return displayReady; }
}  // namespace ws
#endif
