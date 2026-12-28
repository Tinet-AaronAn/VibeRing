#ifdef VIBERING_WS175C
#include "ws_board.h"
#include "ws_input.h"
#include "ws_display.h"
#include <Arduino.h>
#include <Wire.h>
#include <freertos/semphr.h>

namespace ws {
namespace {
// ESP32-S3-Touch-AMOLED-1.75C, not the 1.75 or 1.8 variants.
constexpr uint8_t sda = 15, scl = 14, touchReset = 2, touchInt = 11;
constexpr uint8_t pmu = 0x34, cst = 0x5a, shortPress = 0x08;
SemaphoreHandle_t bus;
bool powerReady, touchReady, displayReady;
volatile bool interruptPending;
BootButton button;
PowerButton pwrButton;
uint32_t powerOffMs;

void IRAM_ATTR onTouch() { interruptPending = true; }

bool send(uint8_t address, const uint8_t* data, size_t size, bool stop = true) {
  Wire.beginTransmission(address);
  const size_t sent = Wire.write(data, size);
  return Wire.endTransmission(stop) == 0 && sent == size;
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

Contact readPoint(int& x, int& y) {
  BusLock lock;
  const uint8_t ack[] = {0xd0, 0x00, 0xab};
  uint8_t data[15];
  if (!send(cst, ack, 2, false)) return Contact::Invalid;
  const size_t n = Wire.requestFrom(cst, sizeof(data), true);
  for (size_t i = 0; i < n; ++i) data[i] = Wire.read();
  if (!send(cst, ack, sizeof(ack)) || n != sizeof(data)) return Contact::Invalid;
  return decode(data, x, y);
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
  const bool ready = Wire.begin(sda, scl, 400000);
  Wire.setTimeOut(25);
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
  if (ready) {
    const uint8_t normal[] = {0xd1, 0x09};
    touchReady = send(cst, normal, sizeof(normal));
    if (touchReady) {
      delay(20);
      attachInterrupt(digitalPinToInterrupt(touchInt), onTouch, FALLING);
    }
  }
  if (powerReady) clearShortPress();
  return displayReady;
}

Input sample(uint32_t now) {
  static Input state;
  static uint32_t lastTouch;
  state.cancel = false;
  state.boot = button.update(now, digitalRead(0) == LOW);
  state.pwr = pwrButton.update(now, digitalRead(3) == HIGH);
  // INT pulses on reports; its level alone is not a reliable held state.
  if (touchReady && (interruptPending || digitalRead(touchInt) == LOW)) {
    interruptPending = false;
    const Contact event = readPoint(state.x, state.y);
    state.cancel = event == Contact::Invalid;
    state.touched = event == Contact::Pressed;
    lastTouch = now;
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
