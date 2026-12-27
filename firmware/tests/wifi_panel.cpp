// Exercise the watch UI with real M5GFX and an inert network task.
#include "dial.h"
#include "transport.h"
#include "wifi_panel.h"
#include "sound.h"
#include <cassert>
#include <fstream>

static WifiView radio{};
static unsigned joins, writes;
static std::string lastName, lastPassword, operation;
static unsigned slot;
static sound::Cue cue;
void sound::play(Cue next) { cue = next; }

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
    const Box rows[] = {dial::menuRow(0), dial::menuRow(1), dial::menuRow(2)};
    const auto swipeUp = [&] {
        settings::Keys keys;
        keys.poll(0, false, false, false, false, false);
        keys.poll(20, false, false, true, false, false, 0, 60);
        scroll(20, keys, 60, true);
        keys.poll(60, false, false, true, false, false, 0, 20);
        assert(scroll(60, keys, 20, true));
        paint();
        assert(frame.readPixel(face.x, face.y+rows[1].y-40-35) != 0);
        keys.poll(100, false, false, true, false, false, 0, -18);
        assert(scroll(100, keys, -18, true));
        assert(keys.poll(110, false, false, false, false, false) == Event::Newer);
        scroll(110, keys, 0, true);
        scroll(310, keys, 0, true);
        paint();
    };
    const auto swipeBack = [&]() {
        settings::Keys keys;
        keys.poll(0, false, false, false, false, false);
        keys.poll(20, false, false, true, false, false, -60, 25);
        keys.poll(60, false, false, true, false, false, 50, 20);
        const auto event = keys.poll(80, false, false, false, false, false);
        assert(event == Event::LongA);
        input(event, keys.touchX, keys.touchY, 1000);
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
    assert(cue == sound::Cue::Blocked);
    swipeBack();
    tap(next);
    tap(prev);
    swipeUp();
    tap(rows[2]);
    // Use A to step across letters and B to confirm input.
    input(Event::ClickB, 0, 0, 1000); // 'q'
    assert(cue == sound::Cue::Key);
    paint();
    input(Event::ClickA, 0, 0, 1000); // -> 'w'
    input(Event::ClickB, 0, 0, 1000); // 'w'
    paint();
    type(5);
    swipeBack();
    assert(editingPassword());
    input(Event::ClickB, 0, 0, 1000); // Keep the partially entered password.
    tap(submit);
    assert(!joins && cue == sound::Cue::Blocked);
    type(1);
    tap(submit);
    assert(joins == 1 && lastName == "小安的 Android" && lastPassword == "qwqqqqqq");
    tap(submit);
    assert(joins == 1);
    radio.state = "failed";
    assert(tick(8000));
    swipeBack();
    tap(rows[2]);
    tap(submit); // failed attempt must not prefill the next network's password
    assert(joins == 1);
    type(8);
    swipeBack();
    swipeBack(); // Back from the prompt must preserve the password.
    assert(editingPassword());
    input(Event::LongA, 0, 0, 8000);
    input(Event::ClickA, 0, 0, 8000);
    input(Event::ClickB, 0, 0, 8000);
    assert(!editingPassword() && active() && joins == 1);
    close();
    assert(!active() && !editingPassword());
    open();
    tap(tabs[1]);
    tap(rows[1]);
    tap(rows[0]);
    assert(joins == 2 && lastName == "办公室" && lastPassword == "(stored)");
    radio.state = "joined";
    assert(tick(9000));
    swipeBack();
    tap(rows[0]);
    tap(rows[1]);
    tap(submit);
    assert(joins == 2);
    swipeBack(); // Password editor returns to this network's actions.
    swipeBack();
    tap(rows[1]);
    tap(rows[2]);
    assert(writes == 1 && slot == 2 && operation == "prefer");
    swipeBack();
    tap(rows[0]);
    swipeUp();
    tap(rows[2]);
    assert(writes == 1);
    swipeBack(); // cancel deletion
    tap(rows[2]);
    strcpy(radio.names[0], "搬家后");
    tap(deletePrompt); // Tapping the confirmation can never delete.
    assert(confirmingDelete() && writes == 1);
    input(Event::Confirm, 0, 0, 9000); // Stale selection must not affect a different profile.
    assert(writes == 1);
    swipeBack();
    tap(rows[1]);
    swipeUp();
    tap(rows[2]);
    tap(deletePrompt);
    assert(confirmingDelete() && writes == 1);
    input(Event::Confirm, 0, 0, 9000);
    assert(writes == 2 && slot == 2 && operation == "remove");
    swipeBack();
    input(Event::LongA, 0, 0, 10100);
    assert(!active());

    // Complete the password page with only the two physical buttons.
    open();
    radio.state = "scanned";
    assert(tick(11000));
    tap(rows[2]);
    const auto advance = [&](int n, Box expected) {
        while (n--) input(Event::ClickA, 0, 0, 11000);
        paint();
        assert(frame.readPixel(face.x+expected.x, face.y+expected.y-expected.h/2+1) == dial::cyan);
    };
    const auto confirm = [&]() { input(Event::ClickB, 0, 0, 11000); };
    for (int i = 0; i < 30; ++i) input(Event::ClickA, 0, 0, 11000);
    paint();  // Physical Back is a focused hint, not a touch target.
    confirm();
    assert(joins == 2);
    tap(rows[2]);
    advance(26, tools[0]);
    confirm(); // uppercase
    advance(1, tools[1]);
    advance(1, tools[2]);
    confirm(); // space
    advance(1, tools[3]);
    confirm(); // erase
    assert(cue == sound::Cue::Erase);
    advance(2, submit);
    confirm(); // still too short
    assert(joins == 2);
    advance(1, keyBox(0,0,10));
    for (int i = 0; i < 7; ++i) confirm();
    advance(27, tools[1]);
    confirm(); // symbols
    advance(1, tools[2]);
    confirm();
    advance(3, submit);
    assert(joins == 2);
    confirm();
    assert(joins == 3 && lastName == "iPhone" && lastPassword == "QQQQQQQ ");
    input(Event::ClickA, 0, 0, 11000); // A does not leave the joining page.
    confirm();
    advance(0, rows[0]);
    assert(joins == 3 && !strcmp(radio.state, "joining"));
    close();

    // The radio can be scanning, empty, or have more rows than fit one page.
    open();
    advance(0, tabs[0]);
    advance(1, tabs[1]);
    confirm();
    advance(0, rows[0]);
    advance(2, tabs[0]);
    confirm();
    advance(0, tabs[0]);
    radio.state = "scanned";
    assert(tick(12000));
    advance(0, rows[0]);
    advance(3, rows[2]); // fourth network scrolls fully into view
    advance(1, tabs[0]);
    advance(1, tabs[1]);
    advance(1, tabs[2]);
    const unsigned beforeScan = radio.job;
    confirm();
    assert(radio.job == beforeScan+1 && !strcmp(radio.state, "scanning"));
    radio.count = 0;
    radio.state = "scanned";
    assert(tick(13000));
    advance(0, tabs[0]);
    advance(1, tabs[1]);
    confirm();
    advance(1, rows[1]);
    confirm();
    advance(3, rows[2]);
    confirm();
    assert(confirmingDelete());
    paint();
    confirm(); // A short B never removes a network or dismisses the prompt.
    assert(confirmingDelete() && writes == 2);
    input(Event::ClickA, 0, 0, 14000);
    paint();
    assert(!confirmingDelete());
    confirm();
    advance(0, rows[2]);
    confirm();
    input(Event::LongA, 0, 0, 14000);
    advance(0, rows[2]);
    assert(!confirmingDelete() && joins == 3 && writes == 2);
    confirm();
    settings::Keys keys;
    uint32_t now = 14000;
    auto holdB = [&](bool down, unsigned delta) {
        now += delta;
        const auto event = keys.poll(now, false, down, false, false, confirmingDelete());
        if (event != Event::None) input(event, 0, 0, now);
    };
    holdB(false, 1);
    holdB(true, 1);
    for (int i = 0; i < 7; ++i) holdB(true, 100);
    holdB(false, 99);
    assert(confirmingDelete() && writes == 2);
    holdB(true, 1);
    for (int i = 0; i < 10; ++i) holdB(true, 100);
    holdB(false, 1);
    assert(!confirmingDelete() && writes == 3 && slot == 2 && operation == "remove");
    assert(joins == 3);
    close();
}
