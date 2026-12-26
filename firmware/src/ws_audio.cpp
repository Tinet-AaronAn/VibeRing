#ifdef VIBERING_WS175C
#include "ws_audio.h"
#include "ws_board.h"
#include "ws_diagnostics.h"
#include "sound_pcm.h"
#include "voice.h"
#include <Arduino.h>
#include <Wire.h>
#include <driver/i2s.h>
#include <mbedtls/platform_util.h>

namespace ws {
namespace audio {
namespace {
// Waveshare 1.75C: board_peripherals.yaml and Arduino board_config/pin_config.h.
constexpr i2s_port_t port = I2S_NUM_0;
constexpr int mclk = 16, bclk = 9, wsPin = 45, dout = 8, din = 10, pa = 46;
constexpr uint8_t dac = 0x18, adc = 0x40, pmu = 0x34;  // Wire uses 7-bit addresses.
constexpr size_t block = 80;  // 5 ms, also one DMA descriptor.
constexpr int txBuffers = 4;
static_assert(sound::rate == 16000 && voice::sampleRate == sound::rate &&
              voice::frameSamples % block == 0, "Codec clock tables require 16 kHz");
enum class Mode { Idle, Speaker, Mic };
Mode mode = Mode::Idle;
int16_t scratch[block * 4];  // Keep four-slot reads off the worker's stack.
QueueHandle_t events = nullptr;

struct Register { uint8_t reg, value; };

bool writeReg(uint8_t address, uint8_t reg, uint8_t value) {
  ws::BusLock lock;
  Wire.beginTransmission(address);
  const uint8_t bytes[] = {reg, value};
  const size_t n = Wire.write(bytes, sizeof(bytes));
  return Wire.endTransmission() == 0 && n == sizeof(bytes);
}

template<size_t N>
bool configure(uint8_t address, const Register (&settings)[N]) {
  for (const auto& item : settings)
    if (!writeReg(address, item.reg, item.value)) return false;
  return true;
}

// The 1.75C BSP supplies the microphones from AXP2101 ALDO1 (3.3 V).
// Preserve all other rails and only turn off a supply we turned on ourselves.
bool enabledMicRail = false;
uint8_t previousVoltage = 0;

bool readPower(uint8_t reg, uint8_t& value) {
  ws::BusLock lock;
  Wire.beginTransmission(pmu);
  Wire.write(reg);
  if (Wire.endTransmission(false) || Wire.requestFrom(pmu, size_t(1), true) != 1) return false;
  value = Wire.read();
  return true;
}

bool micPower(bool on) {
  if (!ws::hasPower() || (!on && !enabledMicRail)) return true;
  ws::BusLock lock;
  uint8_t rails;
  if (!readPower(0x90, rails)) return false;
  if (on) {
    if (rails & 1) return true;
    if (!readPower(0x92, previousVoltage) ||
        !writeReg(pmu, 0x92, (previousVoltage & 0xe0) | 28)) return false;
    enabledMicRail = true;
    return writeReg(pmu, 0x90, rails | 1);
  }
  if (!writeReg(pmu, 0x90, rails & ~1) || !writeReg(pmu, 0x92, previousVoltage)) return false;
  enabledMicRail = false;
  return true;
}

// Waveshare 07_ES8311, slave I2S, 4.096 MHz MCLK / 16 kHz. The original
// demo's 85% volume is 0xd8; apply the user's level in PCM, not in dB steps.
constexpr Register speakerOn[] = {
  {0x00,0x1f}, {0x00,0x00}, {0x00,0x80}, {0x01,0x3f},
  {0x02,0x00}, {0x03,0x10}, {0x04,0x10}, {0x05,0x00},
  {0x06,0x03}, {0x07,0x00}, {0x08,0xff},
  {0x09,0x0c}, {0x0a,0x4c},  // 16-bit input, mute the unused ADC output.
  {0x0d,0x01}, {0x0e,0x02}, {0x12,0x00}, {0x13,0x10},
  {0x37,0x08}, {0x32,0xd8}
};
constexpr Register speakerOff[] = {
  {0x32,0x00}, {0x0e,0xff}, {0x12,0x02}, {0x14,0x00}, {0x0d,0xfc}, {0x01,0x00}
};

// Waveshare 06_ES7210 clock coefficients; use Espressif esp_codec_dev's
// ES7210 four-mic startup (0x12=2), not the Arduino VAD demo's split SDOUT.
constexpr Register micOn[] = {
  {0x00,0xff}, {0x00,0x41}, {0x01,0x3f}, {0x09,0x30}, {0x0a,0x30},
  {0x23,0x2a}, {0x22,0x0a}, {0x20,0x0a}, {0x21,0x2a},  // HPF
  {0x40,0xc3}, {0x41,0x70}, {0x42,0x70},
  {0x07,0x20}, {0x02,0xc1}, {0x04,0x01}, {0x05,0x00},  // MCLK = 256 fs
  {0x11,0x60}, {0x12,0x02}, {0x01,0x00}, {0x06,0x00}, {0x40,0x43},
  {0x47,0x08}, {0x48,0x08}, {0x49,0x08}, {0x4a,0x08},
  {0x4b,0x00}, {0x4c,0x00},
  {0x43,0x18}, {0x44,0x18}, {0x45,0x10}, {0x46,0x10},  // MIC1/2: +24 dB
  {0x00,0x71}, {0x00,0x41}
};
constexpr Register micOff[] = {
  {0x47,0xff}, {0x48,0xff}, {0x49,0xff}, {0x4a,0xff}, {0x4b,0xff},
  {0x4c,0xff}, {0x40,0xc0}, {0x01,0x7f}, {0x06,0x07}
};

bool openPort(Mode next) {
  const bool rx = next == Mode::Mic;
  digitalWrite(pa, LOW);  // beginBoard configured the pin as an output.
  i2s_config_t cfg{};
  cfg.mode = i2s_mode_t(I2S_MODE_MASTER | (rx ? I2S_MODE_RX : I2S_MODE_TX));
  cfg.sample_rate = voice::sampleRate;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.bits_per_chan = I2S_BITS_PER_CHAN_16BIT;
  cfg.channel_format = rx ? I2S_CHANNEL_FMT_MULTIPLE : I2S_CHANNEL_FMT_RIGHT_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count = rx ? 8 : txBuffers;
  cfg.dma_buf_len = block;
  cfg.tx_desc_auto_clear = true;
  if (rx) {
    cfg.total_chan = 4;
    cfg.chan_mask = i2s_channel_t(I2S_TDM_ACTIVE_CH0 | I2S_TDM_ACTIVE_CH1 |
                                  I2S_TDM_ACTIVE_CH2 | I2S_TDM_ACTIVE_CH3);
  }
  if (i2s_driver_install(port, &cfg, rx ? 16 : 0, rx ? &events : nullptr) != ESP_OK)
    return false;
  mode = next;
  i2s_pin_config_t pins{};
  pins.mck_io_num = mclk;
  pins.bck_io_num = bclk;
  pins.ws_io_num = wsPin;
  pins.data_out_num = rx ? I2S_PIN_NO_CHANGE : dout;
  pins.data_in_num = rx ? din : I2S_PIN_NO_CHANGE;
  return i2s_set_pin(port, &pins) == ESP_OK && i2s_zero_dma_buffer(port) == ESP_OK;
}

bool readBlock() {
  size_t n = 0;
  const auto error = i2s_read(port, scratch, sizeof(scratch), &n, pdMS_TO_TICKS(25));
  if (error == ESP_OK && n == sizeof(scratch)) return true;
  WS_TRACE("i2s.read", error, n);
  return false;
}
}  // namespace

void end() {
  digitalWrite(pa, LOW);
  if (mode != Mode::Idle) {
    if (mode == Mode::Mic) configure(adc, micOff);
    else configure(dac, speakerOff);
    i2s_stop(port);
    i2s_zero_dma_buffer(port);
    i2s_driver_uninstall(port);
    events = nullptr;
    mode = Mode::Idle;
  }
  micPower(false);
  mbedtls_platform_zeroize(scratch, sizeof(scratch));
}

bool play(const int16_t* mono, size_t samples, uint8_t gain, bool recordingCue) {
  if (mode != Mode::Speaker) {
    if (!openPort(Mode::Speaker) || !configure(dac, speakerOn)) return false;
    digitalWrite(pa, HIGH);
  }
  // Write whole descriptors, including silence through one full DMA turn.
  // Recheck the latest-only mailbox even during a three-second score.
  int drain = txBuffers;
  while (samples || drain > 0) {
    if (voice::cueInterrupted(recordingCue)) return false;
    if (!samples) --drain;
    for (size_t i = 0; i < block; ++i) {
      const int16_t value = samples ? int32_t(*mono++) * gain / 255 : 0;
      scratch[2*i] = scratch[2*i+1] = value;
      if (samples) --samples;
    }
    size_t n = 0;
    constexpr size_t bytes = block * 2 * sizeof(int16_t);
    if (i2s_write(port, scratch, bytes, &n, pdMS_TO_TICKS(25)) != ESP_OK || n != bytes)
      return false;
  }
  return true;
}

bool beginMic() {
  if (!micPower(true)) { WS_TRACE("mic.power"); return false; }
  if (enabledMicRail) vTaskDelay(pdMS_TO_TICKS(5));
  if (!openPort(Mode::Mic)) { WS_TRACE("i2s.open"); return false; }
  if (!configure(adc, micOn)) { WS_TRACE("mic.codec"); return false; }
  // Drop startup transients and any silence queued during codec setup.
  for (int i = 0; i < 8; ++i)
    if (!voice::recording() || !readBlock()) return false;
  xQueueReset(events);
  return true;
}

bool readFrame(int16_t* mono) {
  for (size_t offset = 0; offset < voice::frameSamples; offset += block) {
    if (!voice::recording() || !readBlock()) return false;
    i2s_event_t event;
    while (xQueueReceive(events, &event, 0) == pdTRUE) {
      if (event.type == I2S_EVENT_RX_Q_OVF) { WS_TRACE("i2s.overflow"); return false; }
      if (event.type == I2S_EVENT_DMA_ERROR) { WS_TRACE("i2s.dma"); return false; }
    }
    // ES7210 TDM order is MIC1, MIC3, MIC2, MIC4. Fold only the two
    // microphones (FL/FR); MIC3 is a playback reference, not voice.
    for (size_t i = 0; i < block; ++i)
      mono[offset+i] = (int32_t(scratch[4*i]) + scratch[4*i+2]) / 2;
  }
  return true;
}
}  // namespace audio
}  // namespace ws
#endif
