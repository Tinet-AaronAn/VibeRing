#define VIBERING_WS175C
#include "settings.h"
#include "ws_input.h"
#include "task_reader.h"
#include <cassert>

int main() {
  int x = 0, y = 0;
  uint8_t point[] = {6, 0x01, 0x1c, 0x52, 0, 1, 0xab};
  assert(ws::decode(point, x, y) == ws::Contact::Pressed);
  assert(x == 444 && y == 15);
  point[0] = 0;
  assert(ws::decode(point, x, y) == ws::Contact::Released);
  point[5] = 2;
  assert(ws::decode(point, x, y) == ws::Contact::Invalid);
  point[6] = 0;
  assert(ws::decode(point, x, y) == ws::Contact::Invalid);

  ws::BootButton boot;
  assert(!boot.update(1000, true) && !boot.update(3000, true));
  assert(!boot.update(3100, false) && !boot.update(3120, false));
  assert(!boot.update(3140, true) && boot.update(3160, true));
  boot.update(3200, false);
  assert(!boot.update(3220, false));

  // PWR is the active-high mirror on GPIO3: same debounce and arming.
  ws::PowerButton pwr;
  assert(!pwr.update(1000, true) && !pwr.update(3000, true));
  assert(!pwr.update(3100, false) && !pwr.update(3120, false));
  assert(!pwr.update(3140, true) && pwr.update(3160, true));
  assert(pwr.update(3200, true));
  assert(pwr.update(3220, false));  // Release inside the debounce window.
  assert(!pwr.update(3240, false));

  settings::Keys keys;
  using settings::Event;
  // PWR is the detail page's B input after debounce. Trigger once at 800 ms.
  settings::Keys record;
  record.poll(0, false, false, false, false, false);
  for (int elapsed = 0; elapsed <= 1000; elapsed += 10) {
    const auto event = record.poll(10 + elapsed, false, true, false, false, false,
                                   0, 0, true, false, false, true);
    assert(event == (elapsed == 800 ? Event::Record : Event::None));
  }
  assert(record.poll(1020, false, false, false, false, false) == Event::None);
  keys.poll(0, false, false, false, false, false);
  for (int ms = 10; ms <= 810; ms += 10) {
    const auto event = keys.poll(ms, false, false, true, false, false, 0, 0, false, true);
    assert(event == (ms == 810 ? Event::Toggle : Event::None));
  }
  settings::Menu menu;
  menu.open = menu.inside = true;
  menu.section = settings::Alerts;
  assert(menu.rows() == 3);
  menu.row = 2;
  assert(menu.onPreview());
  menu.section = settings::Diagnostics;
  menu.enter();
  assert(menu.rows() == 6 && menu.onUpdate() && !menu.onShutdown());
  for (int row = 1; row <= settings::shutdownRow; ++row) {
    menu.next();
    assert(!menu.onUpdate() && menu.onShutdown() == (row == settings::shutdownRow));
    assert(dial::menuRow(row, menu.list.pixel()).y <= 114);
  }
  menu.next();
  assert(menu.onUpdate() && menu.list.pixel() == 0);

  uint32_t ms = 820;
  dial::TaskReader reader;
  reader.layout(40);
  auto sample = [&](bool down, int x, int y, bool home = false) {
    const auto event = keys.poll(ms+=20, false, false, down, false, false, x, y, false, home);
    reader.update(ms, keys.touching(), keys.verticalDrag(), keys.touchY, y, true);
    return event;
  };
  sample(false,0,0);
  sample(true,0,50);
  sample(true,1,31);
  assert(reader.pixel() == 19); // Continuous before release; no rounding to a line.
  sample(true,3,-21);
  assert(reader.pixel() == 71);
  assert(sample(false,0,0) == Event::Newer && reader.pixel() == 71);
  sample(false,0,0);
  assert(reader.pixel() > 71);
  int coast = reader.pixel();
  sample(true,0,0);
  sample(false,0,0);
  assert(reader.pixel() == coast && !reader.moving());
  reader.layout(40, 1, 3, true);
  assert(reader.pixel() == coast+60);
  sample(true,-10,0);
  sample(true,88,20);
  assert(keys.backDrag() == 98);
  assert(sample(false,0,0) == Event::LongA && reader.pixel() == coast+60);
  sample(true,-10,0,true);
  sample(true,88,20,true);
  assert(sample(false,0,0,true) == Event::PrevPage);
  reader.layout(8);
  sample(true,0,0);
  sample(true,0,-70);
  sample(true,150,-60);
  assert(sample(false,0,0) == Event::Newer); // Vertical axis stays locked.
  assert(reader.pixel() > 30 && reader.pixel() <= 58);
  for (int i = 0; i < 20; ++i) sample(false,0,0);
  assert(reader.pixel() == 30 && reader.bottom() && !reader.moving());
  sample(true,0,0);
  sample(true,0,130);
  assert(reader.pixel() < 0);
  sample(false,0,0);
  for (int i = 0; i < 20; ++i) sample(false,0,0);
  assert(reader.pixel() == 0 && !reader.moving());
  reader.layout(7);
  reader.step();
  assert(!reader.scrollable() && reader.pixel() == 0);
  for (int count = 1; count <= dial::TaskReader::rows; ++count) {
    reader.layout(count);
    for (int sign = -1; sign <= 1; sign += 2) {
      sample(true,0,0);
      sample(true,0,sign*32);
      const int first = -sign*reader.pixel();
      sample(true,0,sign*145);
      const int pull = -sign*reader.pixel();
      assert(first > 0 && pull > first && pull <= dial::TaskReader::shortPull);
      assert(!reader.scrollable() && !reader.bottom());
      sample(false,0,0);
      for (int i = 0; i < 20; ++i) {
        const int before = -sign*reader.pixel();
        sample(false,0,0);
        assert(-sign*reader.pixel() >= 0 && -sign*reader.pixel() <= before);
      }
      assert(reader.pixel() == 0 && !reader.moving());
    }
  }
  reader.layout(1);
  sample(true,-60,0);
  sample(true,45,10);
  assert(sample(false,0,0) == Event::LongA && !reader.moving());
  reader.update(ms+=20, true, true, 0, 90, false);
  assert(!reader.moving() && reader.pixel() == 0);
  reader.layout(0);
  reader.update(ms+=20, true, true, 0, 90, true);
  assert(!reader.moving() && reader.pixel() == 0);

  // PWR checks on a short click. An offer requires a new uninterrupted hold.
  auto update = [&](bool down, bool offer) {
    return keys.poll(ms+=100, false, down, false, false, menu.onUpdate() && offer);
  };
  update(false, false);
  assert(update(true, false) == Event::None && update(false, false) == Event::ClickB);
  assert(update(true, true) == Event::None && update(false, true) == Event::None);
  for (int i = 0; i < 8; ++i) assert(update(true, true) == Event::None);
  assert(update(true, true) == Event::Confirm);
  assert(update(false, true) == Event::None);
}
