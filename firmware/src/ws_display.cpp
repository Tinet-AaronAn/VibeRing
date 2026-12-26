#ifdef VIBERING_WS175C

#include "ws_display.h"

#include <Arduino.h>
#include <lgfx/v1/panel/Panel_CO5300.hpp>

namespace ws {
namespace {

constexpr uint16_t kSize = 466;
constexpr size_t kRowBytes = kSize * sizeof(uint16_t);

// Waveshare 1.75C: examples/arduino/{libraries/board_config,examples/01_HelloWorld}.
class Panel final : public lgfx::Panel_CO5300 {
 public:
  Panel() {
    auto spi = bus_.config();
    spi.spi_host = SPI2_HOST;
    spi.spi_mode = 0;
    spi.freq_write = 40000000;
    spi.pin_sclk = 38;
    spi.pin_io0 = 4;
    spi.pin_io1 = 5;
    spi.pin_io2 = 6;
    spi.pin_io3 = 7;
    spi.spi_3wire = false;
    spi.dma_channel = SPI_DMA_CH_AUTO;
    bus_.config(spi);
    setBus(&bus_);

    _cfg.pin_cs = 12;
    _cfg.pin_rst = 1;  // Touch has a separate reset on GPIO2.
    _cfg.memory_width = _cfg.memory_height = 480;
    _cfg.panel_width = _cfg.panel_height = kSize;
    _cfg.offset_x = 6;
    _cfg.readable = false;
    _cfg.bus_shared = false;
  }

  bool init(bool reset) override {
    init_cs();
    if (!bus_.reserveDMABuffer(kRowBytes) || !bus_.init()) return false;
    if (reset) {
      init_rst();
      delay(10);
      rst_control(false);
      delay(200);
      rst_control(true);
      delay(200);
    }

    // Waveshare Arduino_CO5300, keeping brightness at zero until LGFX clears RAM.
    static constexpr uint8_t commands[] = {
        0x11, CMD_INIT_DELAY, 120,  // Sleep out
        0xFE, 1, 0x00,             // Page 0
        0xC4, 1, 0x80,             // QSPI
        0x3A, 1, 0x55,             // RGB565
        0x53, 1, 0x20,             // Brightness control
        0x63, 1, 0xFF,             // HBM brightness
        0x51, 1, 0x00,
        0x29, 0,                   // Display on
        0x58, 1 | CMD_INIT_DELAY, 0x00, 10,  // Contrast enhancement off
        0xFF, 0xFF,
    };
    command_list(commands);
    setRotation(0);  // Apply the column offset; rotate in software only.
    return true;
  }

  void setSleep(bool sleep) override {
    static constexpr uint8_t off[] = {
        0x28, CMD_INIT_DELAY, 120, 0x10, CMD_INIT_DELAY, 120, 0xFF, 0xFF};
    static constexpr uint8_t on[] = {
        0x29, CMD_INIT_DELAY, 120, 0x11, CMD_INIT_DELAY, 120, 0xFF, 0xFF};
    command_list(sleep ? off : on);
  }

 private:
  lgfx::Bus_SPI bus_;
};

// Keep a readable shadow for odd-coordinate primitives. The M5GFX flusher
// expands dirty rectangles to even boundaries and stages each row for DMA.
class Framebuffer final : public lgfx::Panel_AMOLED_Framebuffer {
 public:
  explicit Framebuffer(Panel& panel) : Panel_AMOLED_Framebuffer(&panel) {
    _cfg.memory_width = _cfg.memory_height = kSize;
    _cfg.panel_width = _cfg.panel_height = kSize;
    _cfg.bus_shared = false;
    setColorDepth(lgfx::color_depth_t::rgb565_2Byte);
    setAutoDisplay(true);
  }

  bool init(bool reset) override {
    if (_frame_buffer) return true;
    if (!_panel->init(reset)) return false;
    if (!Panel_AMOLED_Framebuffer::init(false)) {
      _panel->releaseBus();
      return false;
    }
    // M5GFX 0.3.1 allocates 468 pixels per row but flushes at a stride of
    // 466. Use the same packed stride for drawing (932 bytes, word-aligned).
    for (size_t y = 0; y < kSize; ++y) {
      _lines_buffer[y] = _frame_buffer + y * kRowBytes;
    }
    return true;
  }

  lgfx::color_depth_t setColorDepth(lgfx::color_depth_t) override {
    return Panel_FrameBufferBase::setColorDepth(lgfx::color_depth_t::rgb565_2Byte);
  }

  void setInvert(bool invert) override {
    _invert = invert;
    _panel->startWrite();
    _panel->setInvert(invert);
    _panel->endWrite();
  }

  void setSleep(bool sleep) override {
    if (sleep == asleep_) return;
    _panel->setSleep(sleep);
    asleep_ = sleep;
    if (!sleep) display(0, 0, kSize, kSize);
  }

  void display(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w, uint_fast16_t h) override {
    if (asleep_ || (_range_mod.empty() && (!w || !h))) return;
    _panel->startWrite();
    Panel_AMOLED_Framebuffer::display(x, y, w, h);
    _panel->endWrite();  // Drain the final DMA row and deassert CS.
  }

 private:
  bool asleep_ = false;
};

}  // namespace

lgfx::LGFX_Device& display() {
  static lgfx::LGFX_Device device;
  return device;
}

bool beginDisplay() {
  static Panel panel;
  static Framebuffer framebuffer(panel);
  auto& device = display();
  if (device.getPanel() == &framebuffer) return true;
  device.setPanel(&framebuffer);
  if (device.begin()) return true;
  device.setPanel(nullptr);
  return false;
}

}  // namespace ws

#endif  // VIBERING_WS175C
