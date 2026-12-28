#include "scroll.h"
#include <cassert>

int main() {
  uint32_t now = 1000;
  inertia::Text text;
  // Short content stays centered and can bounce slightly without inertia.
  text.layout(100, 182);
  assert(!text.scrollable() && text.bottom() && !text.moving());
  now += 16;
  text.update(now, true, true, 100, 60, true);
  assert(text.pixel() > 0);
  now += 16;
  text.update(now, false, false, 0, 0, true);
  for (int i = 0; i < 40; ++i) text.update(now += 16, false, false, 0, 0, true);
  assert(text.pixel() == 0 && !text.moving());

  // Long content: drag follows the finger, release carries inertia, edges clamp.
  text.layout(600, 182);
  assert(text.scrollable() && text.maxPixel() == 418 && !text.bottom());
  now += 16;
  text.update(now, true, true, 200, 200, true);  // start tracking
  for (int y = 196; y >= 100; y -= 4) {
    now += 20;
    text.update(now, true, true, 200, y, true);
  }
  assert(text.pixel() == 100);
  now += 20;
  text.update(now, false, false, 0, 0, true);
  const int coast = text.pixel();
  for (int i = 0; i < 80 && text.moving(); ++i) text.update(now += 16, false, false, 0, 0, true);
  assert(text.pixel() > coast && !text.moving());
  // Dragging beyond the bottom is rubber-banded, then springs back on release.
  now += 16;
  text.update(now, true, true, 200, 200, true);
  now += 20;
  text.update(now, true, true, 200, -200, true);
  assert(text.pixel() > text.maxPixel() && text.pixel() < text.maxPixel() + 60);
  now += 20;
  text.update(now, false, false, 0, 0, true);
  for (int i = 0; i < 60 && text.moving(); ++i) text.update(now += 16, false, false, 0, 0, true);
  assert(text.pixel() == text.maxPixel() && text.bottom() && !text.moving());
  text.step(100000);
  assert(text.pixel() == text.maxPixel());
  text.step(-50);
  assert(text.pixel() == text.maxPixel() - 50);
  // Animation off clamps immediately and never coasts.
  text.layout(600, 182);
  now += 16;
  text.update(now, true, true, 200, 200, false);
  now += 20;
  text.update(now, true, true, 200, 140, false);
  assert(text.pixel() == 60);
  now += 20;
  text.update(now, false, false, 0, 0, false);
  assert(text.pixel() == 60 && !text.moving());

  // Wheel: drag snaps to the nearest row; fling projects further, clamped to ends.
  inertia::Wheel wheel;
  wheel.layout(5, 96);
  assert(wheel.index() == 0 && !wheel.moving());
  now += 16;
  wheel.update(now, true, true, 200, 200, true);
  for (int y = 196; y >= 96; y -= 4) {
    now += 20;
    assert(wheel.update(now, true, true, 200, y, true));
  }
  assert(wheel.index() == 1);
  now += 20;
  wheel.update(now, false, false, 0, 0, true);
  const uint32_t snaps = wheel.snaps;
  for (int i = 0; i < 60 && wheel.moving(); ++i) wheel.update(now += 16, false, false, 0, 0, true);
  assert(wheel.pixel() == 96 && wheel.index() == 1 && wheel.snaps == snaps + 1);
  // Flicking upward past several rows lands on a later row, never out of range.
  now += 16;
  wheel.update(now, true, true, 200, 200, true);
  wheel.update(now += 20, true, true, 200, 196, true);
  wheel.update(now += 10, true, true, 200, 150, true);
  wheel.update(now += 10, true, true, 200, 0, true);
  wheel.update(now += 16, false, false, 0, 0, true);
  for (int i = 0; i < 80 && wheel.moving(); ++i) wheel.update(now += 16, false, false, 0, 0, true);
  assert(wheel.index() == 4 && wheel.pixel() == 384);
  // Programmatic selection animates and settles on the requested row.
  wheel.select(2, true);
  assert(wheel.moving() && wheel.index() == 4);
  for (int i = 0; i < 80 && wheel.moving(); ++i) wheel.update(now += 16, false, false, 0, 0, true);
  assert(wheel.pixel() == 192 && wheel.index() == 2 && !wheel.moving());
  wheel.select(0, false);
  assert(wheel.pixel() == 0 && wheel.index() == 0);
  // Edge rubber band and immediate release with animation disabled.
  now += 16;
  wheel.update(now, true, true, 200, 200, true);
  wheel.update(now += 20, true, true, 200, 300, true);
  assert(wheel.pixel() < 0 && wheel.pixel() > -60);
  wheel.update(now += 20, false, false, 0, 0, true);
  for (int i = 0; i < 60 && wheel.moving(); ++i) wheel.update(now += 16, false, false, 0, 0, true);
  assert(wheel.pixel() == 0 && wheel.index() == 0);
  wheel.layout(1, 96);
  assert(!wheel.moving() && !wheel.update(now += 16, true, true, 100, 20, true) && wheel.index() == 0);
}
