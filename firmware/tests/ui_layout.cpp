#include "ui_layout.h"
#include "settings.h"
#include <cassert>

int main() {
  using namespace dial;
  static_assert(sizeof(connectionControls)/sizeof(Box) == settings::wifiRow+1,
                "Each connection action needs its own touch target");
  assert(connectionControls[settings::pairingRow].contains(0, 0));
  assert(connectionControls[settings::reconnectRow].contains(-79, 68));
  assert(connectionControls[settings::wifiRow].contains(79, 68));
  for (int x = -233; x <= 233; ++x) {
    for (int y = -233; y <= 233; ++y) {
      const int r2 = x*x + y*y;
      int hits = 0;
      for (auto tile : tiles) hits += tile.contains(x, y);
      assert(hits <= 1);
      if (hits) assert(r2 < 192*192);
      if (pending.contains(x, y)) assert(hits == 0);
      if (hubBack.contains(x, y)) assert(r2 < 91*91);
      if (hubDaily.contains(x, y))
        assert(r2 > 91*91 && r2 < 192*192 && !hubVersion.contains(x, y) && !hubBack.contains(x, y));
      if (dailyBack.contains(x, y)) assert(r2 < 206*206 && y > 148);
      if (hubVersion.contains(x, y)) assert(r2 > 91*91 && r2 < 192*192 && y > 125);
      if (menuBack.contains(x, y)) assert(y > 109 && r2 < 192*192);
      if (historyBack.contains(x, y)) assert(y > 109 && r2 < 192*192);
      int approvalHits = approvalBack.contains(x, y);
      for (auto b : approvalOptions) approvalHits += b.contains(x, y);
      if (approvalHits) assert(approvalHits == 1 && r2 < 192*192 && y >= -1);
      int choices = 0;
      for (int i = 0; i < 3; ++i) choices += answerRow(i).contains(x, y);
      for (int i = 0; i < 2; ++i) choices += answerAction(i).contains(x, y);
      if (choices) assert(choices == 1 && r2 < 192*192);
      for (int count = 2; count <= 3; ++count) {
        int reading = answerText.contains(x, y);
        for (int i = 0; i < count; ++i) reading += readerAction(i, count).contains(x, y);
        if (reading) assert(reading == 1 && r2 < 192*192);
      }
      int displayRows = 0;
      for (int i = 0; i < 5; ++i) displayRows += menuRow(5, i).contains(x, y);
      if (displayRows) assert(displayRows == 1 && !menuBack.contains(x, y) && r2 < 192*192);
      int controls = 0;
      for (auto b : connectionControls) controls += b.contains(x, y);
      if (controls) assert(controls == 1 && y > -40 && r2 < 192*192 && !menuBack.contains(x, y));
      for (int count = 0; count <= 3; ++count) {
        if (count == 1) continue;
        int actions = back(count).contains(x, y);
        for (int i = 0; i < count; ++i) actions += option(count, i).contains(x, y);
        assert(actions <= 1);
        if (actions) assert(r2 < 192*192 && y < 180);
      }
    }
  }
  assert(back(0).contains(96, 114) && back(0).contains(0, 80));
  assert(!back(0).contains(100, 80));
  assert(back(2).contains(0, 136) && !back(2).contains(0, 84));
  assert(back(3).contains(-38, 145) && !back(3).contains(72, 145));
  assert(!option(3, 2).contains(0, 115) && !back(3).contains(0, 115));
}
