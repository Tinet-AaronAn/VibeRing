// Exercise the watch UI with real M5GFX and an inert network task.
#include "dial.h"
#include "transport.h"
#include "wifi_panel.h"
#include <cassert>
#include <fstream>

static WifiView radio{};
static unsigned joins, writes;
static std::string lastName, lastPassword, operation;
static unsigned slot;

bool transportConfigured() { return true; }
void transportWifiView(WifiView& out) { out = radio; }
uint32_t transportWifiScan() {
    radio.state = "scanning";
    return ++radio.job;
}
uint32_t transportWifiJoin(const char* name, const char* password) {
    ++joins;
    lastName = name;
    lastPassword = password ? password : "(stored)";
    radio.state = "joining";
    return ++radio.job;
}
bool transportWifiManage(const char* action, uint8_t index) {
    ++writes;
    operation = action;
    slot = index;
    return true;
}

static std::vector<uint8_t> load(const char* path) {
    std::ifstream input(path, std::ios::binary);
    assert(input.good());
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

int main() {
    using namespace wifi_panel;
    using settings::Event;
    lgfx::LGFX_Sprite frame;
    frame.setColorDepth(16);
    assert(frame.createSprite(466, 466));
    const auto small = load("assets/caption.vlw"), normal = load("assets/body.vlw"),
               heading = load("assets/title.vlw");
    dial::Face face;
    face.init(frame, small.data(), normal.data(), heading.data());
    const auto paint = [&]() {
        frame.fillScreen(0);
        draw(face);
    };
    const auto tap = [&](Box b) {
        input(Event::Tap, b.x, b.y, 1000);
        paint();
    };
    const auto type = [&](int n) {
        for (int i = 0; i < n; ++i) tap(keyBox(0,0,10));
    };
    radio.saved = 2;
    strcpy(radio.names[0], "家");
    strcpy(radio.names[1], "办公室");
    radio.current = radio.preferred = 1;
    radio.nearby[0] = {"开放网络", -37, false, false, 0};
    radio.nearby[1] = {"家", -55, true, true, 1};
    radio.nearby[2] = {"iPhone", -59, true, true, 0};
    radio.nearby[3] = {"小安的 Android", -80, true, true, 0};
    radio.count = 4;

    open();
    paint();
    tap(rows[2]); // scan not complete, no stale selection
    radio.state = "scanned";
    assert(tick(500));
    tap(rows[0]); // cannot join open networks
    tap(back);
    tap(next);
    tap(rows[0]);
    // Use A to step across letters and B to confirm input.
    input(Event::ClickB, 0, 0, 1000); // 'q'
    paint();
    input(Event::ClickA, 0, 0, 1000); // -> 'w'
    input(Event::ClickB, 0, 0, 1000); // 'w'
    paint();
    type(5);
    tap(submit);
    assert(!joins);
    type(1);
    tap(submit);
    assert(joins == 1 && lastName == "小安的 Android" && lastPassword == "qwqqqqqq");
    tap(submit);
    assert(joins == 1);
    radio.state = "failed";
    assert(tick(8000));
    tap(back);
    tap(rows[2]);
    tap(submit); // failed attempt must not prefill the next network's password
    assert(joins == 1);
    type(8);
    close(); // also called by sleep and A+B
    assert(!active());
    open();
    tap(tabs[1]);
    tap(rows[1]);
    tap(actions[0]);
    assert(joins == 2 && lastName == "办公室" && lastPassword == "(stored)");
    radio.state = "joined";
    assert(tick(9000));
    tap(back);
    tap(rows[0]);
    tap(actions[1]);
    tap(submit);
    assert(joins == 2);
    tap(cancel);
    tap(rows[1]);
    tap(actions[2]);
    assert(writes == 1 && slot == 2 && operation == "prefer");
    tap(back);
    tap(rows[0]);
    tap(actions[3]);
    assert(writes == 1);
    tap(back); // cancel deletion
    tap(actions[3]);
    strcpy(radio.names[0], "搬家后");
    tap(actions[2]); // stale selection must not affect a different profile
    assert(writes == 1);
    tap(back);
    tap(rows[1]);
    tap(actions[3]);
    tap(actions[2]);
    assert(writes == 2 && slot == 2 && operation == "remove");
    tap(back);
    input(Event::LongA, 0, 0, 10100);
    assert(!active());
}
