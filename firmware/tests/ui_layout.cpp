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

  // Approval cards: left reject, right allow; both clear the hold ring.
  assert(approvalCards[0].x < 0 && approvalCards[1].x > 0 &&
         approvalCards[0].contains(-84, 6) && approvalCards[1].contains(84, 6));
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
      int cards = 0;
      for (auto b : approvalCards) cards += b.contains(x, y);
      if (cards) assert(cards == 1 && r2 < 192*192);
      if (approvalZone.contains(x, y) && (x < -180 || x > 180 || y < -80 || y > 92))
        assert(false);
      if (readPanel.contains(x, y)) assert(r2 < 192*192);
      for (int i = 0; i < 3; ++i) {
        if (answerRow(i).contains(x, y)) assert(r2 < 192*192);
        if (draftAction(i).contains(x, y)) assert(r2 < 192*192);
      }
    }
  }

  // Question wheel: rows never overlap, stay clear of the hold ring, and the
  // hit-test matches the rendered boxes at every scroll offset.
  assert(questionRow(0).w == 308);
  for (int pixel = 0; pixel <= 11 * questionPitch; pixel += 17) {
    int hits = 0;
    for (int i = 0; i < 12; ++i) {
      const int dy = i*questionPitch - pixel;
      if (!questionVisible(dy)) continue;
      const Box b = questionRow(dy);
      assert(b.w > 0 && b.h == questionHeight);
      // Center hit maps back to this row.
      assert(questionHit(12, pixel, 0, dy) == i);
      for (int x = -233; x <= 233; ++x) {
        for (int y = -233; y <= 233; ++y) {
          if (!b.contains(x, y)) continue;
          assert(x*x + y*y < 192*192);
        }
      }
      for (int j = 0; j < 12; ++j) {
        if (j == i) continue;
        const int other = j*questionPitch - pixel;
        if (questionVisible(other)) assert(!questionRow(other).contains(0, dy));
      }
      ++hits;
    }
    assert(hits >= 1 && hits <= 4);
    assert(questionHit(12, pixel, 220, 0) < 0);
  }
  assert(!questionVisible(200) && !questionVisible(-200));

  // Only text wider than its area marquees; it pauses at both ends and loops.
  assert(questionTextAvail(308) == 236);
  assert(marqueeOffset(200, 236, 5000, 40) == 0);
  assert(marqueeOffset(300, 236, 0, 40) == 0);
  assert(marqueeOffset(300, 236, 799, 40) == 0);
  assert(marqueeOffset(300, 236, 800, 40) == 0);
  const int half = marqueeOffset(300, 236, 800 + 800, 40);  // 0.8 s at 40 px/s
  assert(half == 32);
  assert(marqueeOffset(300, 236, 800 + 1000, 40) == 40);
  assert(marqueeOffset(300, 236, 800 + 1600 - 1, 40) == 63);  // distance = 64
  assert(marqueeOffset(300, 236, 800 + 1600, 40) == 64);      // end pause
  assert(marqueeOffset(300, 236, 1600 + 1600, 40) == 0);      // loop restart
}
