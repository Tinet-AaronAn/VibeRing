#include "settings.h"
#include "connection.h"
#include <cassert>
#include <initializer_list>

using settings::Event;

namespace {
enum Input { Released = 0, A = 1, B = 2, Both = A | B, Touch = 4 };

struct Watch {
    settings::Keys keys;
    uint32_t now = UINT32_MAX - 400;
    bool awaiting = false, selected = false, canRecord = false, overview = false;

    void sample(uint32_t delta, int buttons, Event expected = Event::None, int x = 0, int y = 0) {
        now += delta;
        const auto event = keys.poll(now, buttons & A, buttons & B, buttons & Touch,
                                     awaiting, selected, x, y, canRecord, overview);
        assert(event == expected);
        if (event == Event::Cancel) selected = false;
    }

    void hold(int buttons, int duration) {
        for (; duration >= 100; duration -= 100) sample(100, buttons);
        if (duration) sample(duration, buttons);
    }
};
}  // namespace

int main() {
    for (auto status : {"done", "error", "idle"}) {
        assert(settings::voiceCopyAllowed(status, true));
        assert(!settings::voiceCopyAllowed(status, false));
    }
    for (auto status : {"active", "waiting", "", "unknown"})
        assert(!settings::voiceCopyAllowed(status, true));
    for (auto status : {"active", "done", "error", "idle"}) {
        assert(settings::voiceDirectAllowed(status, true, false));
        assert(!settings::voiceDirectAllowed(status, true, true));
        assert(!settings::voiceDirectAllowed(status, false, false));
    }
    for (auto status : {"waiting", "unknown", ""})
        assert(!settings::voiceDirectAllowed(status, true, false));
    using settings::VoiceMode;
    for (auto status : {"done", "idle", "error"}) {
        assert(settings::voiceMode(status, false, false, false, true) == VoiceMode::Direct);
        assert(settings::voiceMode(status, true, true, false, false) == VoiceMode::Preview);
        assert(settings::voiceMode(status, true, false, false, true) == VoiceMode::None);
        assert(settings::voiceMode(status, false, true, false, false) == VoiceMode::None);
        assert(settings::voiceMode(status, false, false, true, false) == VoiceMode::Copy);
        Watch ended;
        ended.sample(1, Released);
        ended.sample(1, B);
        ended.sample(40, Released, Event::ClickB);
        ended.keys.changeView(); // No second idle sample between entry and speech.
        ended.canRecord = true;
        ended.sample(240, B);
        ended.hold(B, 200);
        ended.sample(310, B); // A slow redraw neither cancels nor completes the hold.
        assert(ended.keys.recordingHold());
        ended.sample(100, B);
        ended.sample(50, B, Event::Record);
    }
    assert(settings::voiceMode("waiting", false, false, false, true) == VoiceMode::None);
    Watch voice;
    voice.canRecord = true;
    voice.sample(1, Released);
    voice.sample(1, B);
    voice.hold(B, 200);
    voice.sample(1, Released, Event::ClickB);
    voice.sample(1, A);
    voice.sample(50, Released, Event::ClickA);
    voice.sample(1, B);
    voice.hold(B, 449);
    voice.sample(1, B, Event::Record);
    voice.selected = true;  // A card arriving while B is still held cannot be confirmed.
    voice.keys.drain();
    voice.hold(B, 1200);
    voice.sample(1, Released);
    voice.sample(1, B);
    voice.hold(B, 799);
    voice.sample(1, B, Event::Confirm);
    voice.sample(1, Released);
    voice.selected = false;
    voice.sample(1, B);
    voice.hold(B, 449);
    voice.sample(1, Both, Event::Cancel);
    voice.hold(Both, 799);
    voice.sample(1, Both, Event::Toggle);
    assert(settings::scroll(0, 12, Event::Older) == 0);
    assert(settings::scroll(0, 12, Event::Newer) == 1);
    assert(settings::scroll(7, 12, Event::Newer) == 7);
    assert(settings::scroll(7, 12, Event::Older) == 6);
    assert(settings::scroll(8, 4, Event::Newer) == 0);
    for (int count : {0, 4, 5, 6, 12}) {
        int offset = 0;
        assert(!settings::atBottom(offset, count));
        for (int i = 1; i <= count - settings::historyRows; ++i) {
            offset = settings::scroll(offset, count, Event::ClickB);
            assert(offset == i);
            assert(settings::atBottom(offset, count) == (i == count - settings::historyRows));
        }
        assert(settings::scroll(offset, count, Event::ClickB) == offset);
        assert(settings::scroll(offset, count, Event::Newer) == offset);
        assert(!settings::atBottom(settings::scroll(offset, count, Event::Older), count));
    }
    using settings::approvalPick;
    assert(approvalPick(true, 2, "授权", "拒绝") == 0);
    assert(approvalPick(true, 2, "拒绝", "授权") == 1);
    assert(approvalPick(true, 2, "Run", "Skip") == 0);
    assert(approvalPick(true, 2, "Run · 运行一次", "Skip · 跳过") == 0);
    assert(approvalPick(false, 2, "Run", "Skip") == -1);
    assert(approvalPick(false, 2, "授权", "拒绝") == -1);
    assert(approvalPick(true, 2, "CSV 文件", "Excel 文件") == -1);
    assert(approvalPick(true, 2, "永久授权", "拒绝") == -1);
    assert(approvalPick(true, 3, "授权", "拒绝") == -1);

    // Opening with B cannot confirm, even if held longer than holdMs.
    Watch approval;
    approval.sample(1, Released);
    approval.sample(1, B);
    approval.hold(B, 1000);
    approval.sample(1, Released, Event::ClickB);
    approval.keys.drain();
    approval.selected = approvalPick(true, 2, "授权", "拒绝") >= 0;
    approval.sample(1, Released);
    approval.sample(1, B);
    approval.hold(B, 799);
    approval.sample(1, Released);
    approval.sample(1, B);
    approval.hold(B, 799);
    approval.sample(1, B, Event::Confirm);
    approval.hold(B, 1000);
    approval.sample(1, Released);

    using settings::Screen;
    settings::Messages messages;
    assert(!messages.receive(23, true));       // initial sync with old replies
    assert(!messages.receive(23, false));      // page switch or status change
    assert(messages.receive(24, false));
    assert(!messages.receive(24, false));
    assert(!messages.receive(27, true));       // reconnect
    assert(!messages.receive(UINT32_MAX, true));
    assert(messages.receive(0, false));       // wrap
    assert(!messages.receive(3, true, 42));   // different Bridge process
    assert(!messages.receive(3, true, 42));   // reconnect, no missed activity
    assert(messages.receive(4, true, 42));    // message during disconnection
    assert(!messages.receive(4, false, 42));
    assert(!messages.receive(0, true, 43));   // service restart
    assert(messages.receive(0, false, 43, 1)); // all messages enabled by default
    assert(!messages.receive(0, false, 43, 1));
    assert(!messages.receive(0, false, 43, 2, false));
    assert(!messages.receive(0, false, 43, 2, true)); // don't replay filtered events
    assert(messages.receive(1, false, 43, 2, false));
    assert(messages.receive(1, true, 43, 3, true));
    Screen dimmed;
    assert(dimmed.update(16000, 30000, false, true) == Screen::None);
    assert(dimmed.activeAt == 16000 && !dimmed.asleep);
    assert(dimmed.update(30000, 30000, false, false) == Screen::None);
    assert(dimmed.update(46000, 30000, false, false) == Screen::Sleep);
    assert(dimmed.update(48000, 30000, false, true) == Screen::Wake);
    assert(dimmed.activeAt == 48000 && !dimmed.asleep);
    settings::Pulse pulse;
    const uint32_t received = UINT32_MAX - 80;
    pulse.start(received, true);
    for (unsigned elapsed = 0; elapsed < 1000; ++elapsed)
        assert(pulse.running(received + elapsed, true) == (elapsed < 800));
    assert(settings::Pulse::level >= 220);
    for (int i = 0; i < settings::buzzChoices; ++i) {
        settings::Pulse custom;
        const auto ms = settings::buzzTimes[i];
        custom.start(0, true, i);
        custom.start(ms - 1, true, i);
        assert(custom.running(ms - 1, true));
        assert(!custom.running(ms, true));
        custom.start(ms + 20, true, i);
        assert(!custom.running(ms + 20, true));
        custom.start(ms + 150, true, i);
        assert(custom.running(ms + 150, true));
        assert(!custom.running(ms + 151, false));
    }
    pulse.start(1000, false);
    assert(!pulse.running(1001, true));
    pulse.start(1002, true);
    assert(!pulse.running(1003, false));
    assert(!pulse.running(1004, true));
    static_assert(settings::offChoices == 5 && settings::offTimes[settings::defaultOffTime] == 30000,
                  "Default screen timeout should be 30 seconds");
    for (uint32_t timeout : settings::offTimes) {
        Screen screen;
        const uint32_t base = UINT32_MAX - 200;
        screen.update(base, timeout, true, false);
        if (!timeout) {
            assert(screen.update(base+86400000, timeout, false, false) == Screen::None);
            assert(!screen.asleep);
            continue;
        }
        assert(screen.update(base+timeout-1, timeout, false, false) == Screen::None);
        const uint32_t deadline = base+timeout;
        assert(screen.update(deadline, timeout, false, false) == Screen::Sleep);
        assert(screen.update(deadline+5000, timeout, false, false) == Screen::None && screen.asleep);
        assert(screen.update(deadline+5001, timeout, false, true) == Screen::Wake);
        assert(!screen.asleep && screen.activeAt == deadline+5001);
        assert(screen.update(screen.activeAt+timeout, timeout, true, false) == Screen::None);
        assert(screen.update(screen.activeAt+timeout, timeout, false, false) == Screen::Sleep);
        assert(screen.update(screen.activeAt+timeout+1, timeout, true, false) == Screen::Wake);
    }
    for (int input : {Touch, A, B}) {
        Watch wake;
        wake.sample(1, Released);
        wake.selected = true;
        wake.keys.drain();
        wake.hold(input, 1200);
        wake.sample(1, Released);
        wake.sample(1, Touch);
        wake.sample(1, Released, Event::Tap);
    }
    Watch fromSleep;
    fromSleep.sample(1, Released);
    fromSleep.keys.drain();
    fromSleep.sample(10, Both | Touch, Event::Cancel);
    fromSleep.hold(Both, 300);
    fromSleep.keys.drain(); // A replacement snapshot must not interrupt A+B.
    fromSleep.sample(30, A);
    fromSleep.sample(30, Both);
    fromSleep.hold(Both | Touch, 499);
    fromSleep.sample(1, Both, Event::Toggle);
    fromSleep.hold(Both, 1200);
    fromSleep.sample(1, Released);

    Watch home;
    home.overview = true;
    home.sample(1, Released);
    home.sample(1, Touch);
    home.sample(90, Released, Event::Tap);
    home.sample(1, Touch);
    home.hold(Touch, 799);
    home.sample(1, Touch, Event::Toggle);
    home.hold(Touch, 900);
    home.sample(1, Released);
    home.sample(1, Touch);
    home.sample(70, Touch, Event::None, 85, 0);
    home.sample(1, Released, Event::PrevPage);
    home.overview = false;
    home.sample(1, Touch);
    home.hold(Touch, 1000);
    home.sample(1, Released, Event::Tap);

    // Mix different frame times, incidental touches, interrupted presses,
    // background updates and both button orderings. Toggle exactly once.
    for (unsigned cycle = 0; cycle < 1000; ++cycle) {
        Watch mixed;
        mixed.canRecord = true;
        mixed.sample(1, Released);
        mixed.sample(1, cycle % 2 ? A : B);
        mixed.hold(cycle % 2 ? A : B, cycle % 400);
        mixed.sample(8, Both, Event::Cancel);
        mixed.sample(18, cycle % 2 ? B : A);
        mixed.sample(23, Both);
        unsigned toggles = 0;
        for (unsigned i = 0; i < 60; ++i) {
            if (i % 4 == 0) mixed.keys.drain();
            mixed.now += 30 + (cycle + i*31) % 234;
            auto event = mixed.keys.poll(mixed.now, true, true, i % 3 == 0, false, false);
            assert(event == Event::None || event == Event::Toggle);
            if (event == Event::Toggle) ++toggles;
        }
        assert(toggles == 1);
        mixed.sample(1, B);
        mixed.sample(1, Released);
    }

    for (int i = 0; i < 256; ++i) {
        const auto cfg = settings::powerConfig(i);
        assert((cfg & 0x19) == 0x19 && (cfg & 0xe6) == (i & 0xe6));
    }
    for (int duration : {50, 1975, 2000, 3000, 3975, 4000, 4100}) {
        settings::PowerKey power;
        const uint32_t base = UINT32_MAX - 1000;
        assert(!power.poll(base-25, true, false, false));
        for (int t = 0; t <= duration; t += 25)
            assert(!power.poll(base+t, true, true, false));
        const bool expected = duration >= 2000 && duration+25 < 4000;
        assert(power.poll(base+duration+25, true, false, false) == expected);
        assert(!power.poll(base+duration+50, true, false, false));
    }
    // Boot press, wake gesture, invalid sample, another input, or an
    // unobserved gap must all require a fresh press before shutdown.
    for (int mode = 0; mode < 5; ++mode) {
        settings::PowerKey power;
        if (mode != 0) assert(!power.poll(0, true, false, false));
        for (int t = 25; t <= 2500; t += 25) {
            if (mode == 4 && t > 2050 && t < 2400) continue;
            const bool blocked = (mode == 1 && t == 25) || (mode == 3 && t == 2100);
            assert(!power.poll(t, mode != 2 || t != 2100, true, blocked));
        }
        assert(!power.poll(2525, true, false, false));
    }

    Watch w;
    w.hold(Both, 1000);  // Held at boot: require a clean release first.
    w.sample(1, Released);
    w.sample(1, B);
    w.sample(45, Released, Event::ClickB);
    w.sample(1, A);
    w.sample(45, Released, Event::ClickA);
    w.sample(1, A);
    w.hold(A, 599);
    w.sample(1, A, Event::LongA);
    w.sample(5, Released);

    for (int first = Released; first <= B; ++first) {
        Watch chord;
        chord.sample(1, Released);
        chord.sample(5, first);
        chord.sample(50, Both, Event::Cancel);
        chord.hold(Both, 799);  // Includes uint32_t rollover.
        chord.sample(1, Both, Event::Toggle);
        chord.hold(Both, 1200);
        chord.sample(1, B);
        chord.sample(1, Both);
        chord.sample(1, A);
        chord.sample(1, Released);
        chord.sample(1, B);
        chord.sample(10, Released, Event::ClickB);
    }

    // Even at B's confirmation deadline, a chord cancels the choice first.
    w.selected = true;
    w.sample(5, B);
    assert(w.keys.confirming());
    w.hold(B, 799);
    w.sample(1, Both, Event::Cancel);
    assert(w.keys.chording() && !w.keys.confirming() && !w.selected);
    w.hold(Both, 799);
    w.sample(1, B);
    w.sample(80, B, Event::Cancel);
    w.hold(B, 1000);
    w.sample(1, Released);
    w.sample(1, Both, Event::Cancel);
    w.sample(81, A, Event::Cancel);
    w.hold(A, 700);
    w.sample(1, Released);

    w.selected = true;
    w.sample(1, B);
    w.hold(B, 799);
    w.sample(1, Released);  // Not a navigation click or a confirmation.
    w.sample(1, B);
    w.hold(B, 799);
    w.sample(1, B, Event::Confirm);
    w.awaiting = true;
    w.sample(1, Released);
    w.hold(Both, 1200);
    w.awaiting = false;
    w.hold(Both, 1000);
    w.sample(1, Released);

    w.sample(1, B);
    w.sample(1, Touch | B, Event::Cancel);
    w.sample(1, Touch);
    w.sample(1, Released);
    w.sample(1, Touch);
    w.hold(Touch, 200);
    w.sample(1, Released, Event::Tap);
    for (int sign : {-1, 1}) {
        w.sample(1, Touch);
        w.sample(30, Touch, Event::None, sign*90, 12);
        w.sample(5, Released, sign < 0 ? Event::NextPage : Event::PrevPage);
        w.sample(1, Touch);
        w.sample(30, Touch, Event::None, 12, sign*60);
        w.sample(5, Released, sign < 0 ? Event::Newer : Event::Older);
    }
    w.sample(1, Touch);
    w.sample(30, Touch, Event::None, 70, 80);
    w.sample(5, Released);  // Diagonal movement does not tap or change pages.
    w.sample(1, Touch);
    w.sample(30, Touch, Event::None, 80, 0);
    w.sample(30, Touch);
    w.sample(5, Released);  // Returning to the start does not count as a tap.
    w.sample(1, Touch);
    w.keys.drain();  // A replacement snapshot invalidates the held gesture.
    w.sample(5, Touch);
    w.sample(1, Released);
    w.sample(1, Both, Event::Cancel);
    w.sample(900, Both);  // Cap a stalled frame; don't force a release and retry.
    w.hold(Both, 699);
    w.sample(1, Both, Event::Toggle);
    w.sample(1, Released);
    w.selected = true;
    w.sample(1, B);
    w.sample(810, B, Event::Cancel);
    w.sample(1, Released);

    settings::Menu menu;
    menu.open = true;
    for (int i = 0; i < settings::Sections; ++i) {
        assert(menu.section == i);
        menu.enter();
        assert(menu.row == 0 && menu.rows() >= 1 && menu.rows() <= 4);
        if (i == settings::Connection) assert(menu.rows() == settings::reconnectRow + 1);
        if (i == settings::Display) assert(menu.rows() == 4);
        if (i == settings::Alerts) assert(menu.rows() == 4);
        for (int j = 0; j < menu.rows(); ++j) {
            assert(menu.row == j);
            menu.next();
        }
        assert(menu.row == 0);
        menu.back();
        assert(!menu.inside && menu.open);
        menu.next();
    }
    assert(menu.section == settings::Connection);
    menu.back();
    assert(!menu.open);
    assert(settings::routeAllowed(0, false) && settings::routeAllowed(1, false));
    assert(!settings::routeAllowed(2, false) && settings::routeAllowed(2, true));
    assert(!settings::routeAllowed(3, true));

    using namespace connection;
    const uint32_t start = UINT32_MAX - 500;
    assert(remaining(start, start, wifiInterval) == 12);
    assert(remaining(start+11999, start, wifiInterval) == 1);
    assert(remaining(start+12000, start, wifiInterval) == 0);
    assert(remaining(start+1500, start, linkInterval) == 0);
    auto failed = describe(true, false, false, false, false, "wifi", 201, 7);
    assert(!strcmp(failed.title, "未找到热点") && failed.retrySeconds == 7);
    assert(!strcmp(describe(true, false, false, false, false, "wifi", 0, 12).title, "Wi-Fi 连接中"));
    assert(!strcmp(describe(true, true, false, false, false, "wifi", 201, 7).title, "正在重连"));
    assert(!strcmp(describe(false, false, false, false, false, "idle", 0, 0).title, "未配对"));
    assert(!strcmp(describe(true, false, true, false, true, "tls", 0, 0).title, "中继连接中"));
    assert(!strcmp(describe(true, false, true, true, true, "online", 0, 0).title, "中继在线"));
    assert(describe(true, false, true, false, false, "retry", 0, 2).retrySeconds == 2);
}
