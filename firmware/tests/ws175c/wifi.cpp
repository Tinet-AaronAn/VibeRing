// Build with -DVIBERING_WS175C and the same host SDL objects as tests/face.mk.
#include "wifi_panel.h"
#include "transport.h"
#include "sound.h"
#include <cassert>

static WifiView networks{};
static int removed;
void sound::play(Cue) {}
bool transportConfigured() { return true; }
void transportWifiView(WifiView& view) { view = networks; }
uint32_t transportWifiScan() { return 1; }
uint32_t transportWifiJoin(const char*, const char*) { assert(false); return 0; }
bool transportWifiManage(const char* action, uint8_t slot) {
  assert(!strcmp(action, "remove") && slot == 1);
  ++removed;
  return true;
}

int main() {
  using namespace wifi_panel;
  using settings::Event;
  strcpy(networks.names[0], "Home");
  networks.saved = 1;
  settings::Keys keys;
  uint32_t now = 0;
  auto sample = [&](bool boot, const Box* box) {
    now += 50;
    auto event = keys.poll(now, false, boot, box != nullptr, false, confirmingDelete(),
                           box ? box->x : 0, box ? box->y : 0);
    scroll(now, keys, box ? box->y : 0, true);
    if (event != Event::None) input(event, keys.touchX, keys.touchY, now);
  };
  auto tap = [&](Box box) { sample(false, &box); sample(false, nullptr); };
  auto swipeBack = [&] {
    Box start{-60, 0}, end{50, 12};
    sample(false, &start);
    sample(false, &end);
    sample(false, nullptr);
  };
  open();
  sample(false, nullptr);
  tap(tabs[1]);
  tap(dial::menuRow(0));
  tap(dial::menuRow(1));
  tap(keyBox(0,0,10));
  swipeBack();
  tap(keepEditing);
  swipeBack();
  tap(discardPassword);
  Box start{0, 70}, end{0, 70-dial::menuPitch};
  sample(false, &start);
  sample(false, &end);
  sample(false, nullptr);
  assert(!confirmingDelete());
  tap(dial::menuRow(2));
  tap(deletePrompt);
  assert(confirmingDelete() && !removed);
  swipeBack();
  assert(!confirmingDelete());
  tap(dial::menuRow(2));
  sample(true, nullptr);
  sample(false, nullptr);
  sample(true, nullptr);
  sample(true, &deletePrompt);
  for (int i = 0; i < 20; ++i) sample(true, nullptr);
  sample(false, nullptr);
  assert(confirmingDelete() && !removed);
  for (int i = 0; i < 20; ++i) sample(true, nullptr);
  sample(false, nullptr);
  assert(!confirmingDelete() && removed == 1);
  swipeBack();
  swipeBack();
  assert(!active());
}
