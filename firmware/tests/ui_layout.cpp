#include "ui_layout.h"
#include "settings.h"
#include <cassert>

int main() {
  using namespace dial;
  assert(menuRow(0).w == 300 && menuRow(1).w == 300 && menuRow(2).w == 262);
  assert(menuHit(3, 0, 0, -48) == settings::pairingRow);
  assert(menuHit(3, 0, 0, 33) == settings::reconnectRow);
  assert(menuHit(3, 0, 0, 114) == settings::wifiRow);
  for (int i = 0; i < 5; ++i) {
    assert(settings::hubSection(tiles[i].x, tiles[i].y) == i);
    assert(settings::hubSection(tiles[i].x/2, tiles[i].y/2) == settings::Yesterday);
  }
  // The old shortcut and version are now ordinary parts of the lower sectors.
  for (int y = 92; y <= 230; ++y) {
    assert(settings::hubSection(-1, y) == settings::Voice);
    assert(settings::hubSection(1, y) == settings::Alerts);
  }
  for (int offset = -30; offset <= 3*menuPitch+30; ++offset) {
    for (int y = menuTop-1; y <= menuBottom; ++y) {
      int hits = 0;
      for (int i = 0; i < 6; ++i) {
        const auto b = menuRow(i, offset);
        assert(b.h == 72);
        if (!b.contains(0, y) || y >= b.y+b.h/2 || y < menuTop || y >= menuBottom) continue;
        ++hits;
        assert(menuHit(6, offset, 0, y) == i);
        int x = b.w/2;
        while (x && !b.contains(x, y)) --x;
        assert(x*x+y*y < 192*192);
      }
      assert(hits <= 1);
      if (!hits) assert(menuHit(6, offset, 0, y) < 0);
    }
  }
  assert(approvalOptions[1].contains(0, 126) && !approvalOptions[1].contains(0, 152));
  assert(answerAction(0).contains(-72, 139) && readerAction(0).contains(-77, 100));
  for (int x = -233; x <= 233; ++x) {
    for (int y = -233; y <= 233; ++y) {
      const int r2 = x*x + y*y;
      int hits = 0;
      for (auto tile : tiles) hits += tile.contains(x, y);
      assert(hits <= 1);
      if (hits) assert(r2 < 192*192);
      if (pending.contains(x, y)) assert(hits == 0);
      const int section = settings::hubSection(x, y);
      assert(section >= 0 && section < settings::Sections);
      assert((section == settings::Yesterday) == (r2 <= hubRadius*hubRadius));
      int approvalHits = 0;
      for (auto b : approvalOptions) approvalHits += b.contains(x, y);
      if (approvalHits) assert(approvalHits == 1 && r2 < 192*192 && y >= -1);
      int choices = 0;
      for (int i = 0; i < 3; ++i) choices += answerRow(i).contains(x, y);
      if (singleAction.contains(x, y)) assert(!choices && r2 < 192*192);
      if (readerNext.contains(x, y)) assert(!answerText.contains(x, y) && r2 < 192*192);
      for (int i = 0; i < 2; ++i) choices += answerAction(i).contains(x, y);
      if (choices) assert(choices == 1 && r2 < 192*192);
      for (int count = 2; count <= 3; ++count) {
        int reading = answerText.contains(x, y);
        for (int i = 0; i < count; ++i) reading += readerAction(i, count).contains(x, y);
        if (reading) assert(reading == 1 && r2 < 192*192);
      }
    }
  }
}
