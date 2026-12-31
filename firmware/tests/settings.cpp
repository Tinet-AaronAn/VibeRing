#include "settings.h"
#include "task_reader.h"
#include "connection.h"
#include <cassert>
#include <initializer_list>

using settings::Event;

namespace {
enum Input { Released = 0, A = 1, B = 2, Both = A | B, Touch = 4 };

struct Watch {
    settings::Keys keys;
    uint32_t now = UINT32_MAX - 400;
    bool awaiting = false, selected = false, canRecord = false, overview = false, toggle = false;
    bool tapConfirm = false;

    void sample(uint32_t delta, int buttons, Event expected = Event::None, int x = 0, int y = 0) {
        now += delta;
        const auto event = keys.poll(now, buttons & A, buttons & B, buttons & Touch,
                                     awaiting, selected, x, y, canRecord, overview, false, toggle,
                                     tapConfirm);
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
    {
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
    Watch toggle;
    toggle.canRecord = toggle.toggle = true;
    toggle.sample(1, Released);
    toggle.sample(1, B);
    toggle.hold(B, 400);
    assert(toggle.keys.progress() == 0.5f);
    toggle.hold(B, 398);
    toggle.sample(1, Released); // Not a scroll, not a recording.
    toggle.sample(1, B);
    toggle.hold(B, 799);
    toggle.sample(1, B, Event::Record);
    toggle.hold(B, 1200); // Continuing to hold must not start a second recording.
    toggle.sample(1, Released);
    settings::Menu voiceMenu;
    voiceMenu.section = settings::Voice;
    assert(voiceMenu.rows() == 3 && settings::voiceSeconds[0] == 30 &&
           settings::voiceSeconds[1] == 120 && settings::voiceSeconds[2] == 300);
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
    {
        dial::TaskReader reader;
        reader.layout(20);
        reader.layout(20, 3, 8, true);
        assert(reader.pixel() == 0);
        reader.step();
        assert(reader.pixel() == 30);
        reader.update(10, true, false, 60, 60, true);
        reader.update(30, true, true, 60, 11, true);
        assert(reader.pixel() == 79);
        reader.update(40, false, false, 0, 0, true);
        reader.update(60, false, false, 0, 0, true);
        const int coast = reader.pixel();
        assert(coast > 79);
        reader.layout(20, 4, 6, true);
        assert(reader.pixel() == coast+60 && !reader.moving());
        reader.layout(20, 6, 4, true);
        assert(reader.pixel() == coast);
        reader.layout(20, 4, 6, false);
        assert(reader.pixel() == 0);
        reader.update(80, true, true, 30, -18, false);
        reader.update(90, false, false, 0, 0, false);
        assert(reader.pixel() == 48 && !reader.moving());
        reader.layout(8, -1, -1, true);
        assert(reader.pixel() == 30 && reader.bottom());
        reader.layout(7, -1, -1, true);
        assert(!reader.scrollable() && !reader.bottom() && reader.pixel() == 0);
        reader.update(100, true, true, 20, 70, true);
        assert(reader.pixel() < 0);
        reader.update(110, false, false, 0, 0, true);
        for (int i = 1; i <= 20; ++i) reader.update(110+i*20, false, false, 0, 0, true);
        assert(!reader.moving() && reader.pixel() == 0);
    }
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
    // The release sample itself may cross the threshold, including at wrap.
    for (int duration : {599, 600, 610}) {
        Watch key;
        key.sample(1, Released);
        key.sample(1, A);
        key.hold(A, 550);
        key.sample(duration-550, Released, duration < 600 ? Event::ClickA : Event::LongA);
        key.sample(1, Released);
    }
    for (int duration : {799, 800, 1010}) {
        Watch key;
        key.sample(1, Released);
        key.sample(1, B);
        key.hold(B, duration-10);
        key.sample(10, Released, duration < 800 ? Event::ClickB : Event::None);
        key.sample(1, B);
        key.sample(50, Released, Event::ClickB);
    }
    Watch missedRecord;
    missedRecord.canRecord = true;
    missedRecord.sample(1, Released);
    missedRecord.sample(1, B);
    missedRecord.hold(B, 440);
    missedRecord.sample(10, Released); // Too late for a click, no longer down to record.

    // Capability can arrive after PWR/B is already down. The same hold must
    // still become a recording gesture instead of a dead key.
    Watch lateRecord;
    lateRecord.toggle = true;
    lateRecord.sample(1, Released);
    lateRecord.sample(1, B);
    lateRecord.hold(B, 200);
    lateRecord.canRecord = true;
    lateRecord.hold(B, 599);
    lateRecord.sample(1, B, Event::Record);
    lateRecord.sample(1, Released);

    // A long B on a normal row must not open or activate anything on release.
    Watch approval;
    approval.sample(1, Released);
    approval.sample(1, B);
    approval.hold(B, 1000);
    approval.sample(1, Released);
    approval.keys.drain();
    approval.sample(1, Released);
    approval.sample(1, B);
    approval.hold(B, 1000);
    approval.sample(1, Released);
    approval.sample(1, A);
    approval.sample(1, Released, Event::ClickA);
    approval.selected = true;
    approval.sample(1, B);
    approval.hold(B, 799);
    approval.sample(1, Released);
    approval.sample(1, B);
    approval.hold(B, 799);
    approval.sample(1, B, Event::Confirm);
    approval.hold(B, 1000);
    approval.sample(1, Released);
    approval.sample(1, B);
    approval.hold(B, 799);
    approval.keys.changeView();  // New request, disconnect or turn change.
    approval.selected = false;
    approval.hold(B, 1000);
    assert(!approval.keys.confirming());
    approval.sample(1, Released);

    // Choice pages emit ClickB for a quick tap while confirmable, but an
    // aborted long hold never becomes a click.
    {
        Watch quick;
        quick.selected = quick.tapConfirm = true;
        quick.sample(1, Released);
        quick.sample(1, B);
        quick.hold(B, 100);
        quick.sample(1, Released, Event::ClickB);
        quick.sample(1, B);
        quick.hold(B, 400);
        quick.sample(1, Released);
        assert(!quick.keys.confirming());
        Watch plain;
        plain.selected = true;
        plain.sample(1, Released);
        plain.sample(1, B);
        plain.hold(B, 100);
        plain.sample(1, Released);
    }

    using settings::Screen;
    Screen dimmed;
    assert(dimmed.update(16000, 30000, false, true) == Screen::None);
    assert(dimmed.activeAt == 16000 && !dimmed.asleep);
    assert(dimmed.update(30000, 30000, false, false) == Screen::None);
    assert(dimmed.update(46000, 30000, false, false) == Screen::Sleep);
    assert(dimmed.update(48000, 30000, false, true) == Screen::Wake);
    assert(dimmed.activeAt == 48000 && !dimmed.asleep);
    {
        // Long A on the dial: sleep at once, even with the timeout off. The
        // key that asked for it cannot wake the panel until it is released.
        Screen manual;
        manual.update(1000, 0, true, false);
        manual.sleepNow();
        assert(manual.update(1005, 0, true, false) == Screen::Sleep && manual.asleep);
        assert(manual.update(1500, 0, true, false) == Screen::None && manual.asleep);
        assert(manual.activeAt == 1000);
        assert(manual.update(1600, 0, false, false) == Screen::None && manual.asleep);
        assert(manual.update(1700, 0, true, false) == Screen::Wake && !manual.asleep);
        assert(manual.activeAt == 1700);
        // The threshold can be crossed on the release sample.
        manual.update(1800, 30000, false, false);
        manual.sleepNow();
        assert(manual.update(1805, 30000, false, false) == Screen::Sleep);
        assert(manual.update(1900, 30000, true, false) == Screen::Wake);
        // A message arriving with the gesture keeps the panel on, and still
        // wakes a panel whose key has not been released yet.
        manual.sleepNow();
        assert(manual.update(2005, 30000, true, true) == Screen::None && !manual.asleep);
        manual.sleepNow();
        assert(manual.update(2010, 30000, true, false) == Screen::Sleep);
        assert(manual.update(2020, 30000, true, true) == Screen::Wake && !manual.asleep);
        // An ordinary timeout sleep is unchanged: any key wakes immediately.
        assert(manual.update(2020+30000, 30000, false, false) == Screen::Sleep);
        assert(manual.update(2021+30000, 30000, true, false) == Screen::Wake);
    }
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
    // Captured busy-dial intervals: ordinary releases must still navigate.
    for (unsigned gap : {181u, 185u, 225u, 350u}) {
        home.sample(10, A);
        home.sample(gap, Released, Event::ClickA);
        home.sample(10, B);
        home.sample(gap, Released, Event::ClickB);
        for (int x : {0, 140}) {
            home.sample(10, Touch, Event::None, x, -15);
            home.sample(gap, Released, Event::Tap);
        }
        home.sample(10, Touch);
        home.sample(gap, Touch, Event::None, -95, 0);
        home.sample(10, Released, Event::NextPage);
    }
    home.sample(1, B);
    home.sample(351, Released, Event::Cancel);
    home.sample(1, Released);
    home.sample(1, A);
    home.keys.changeView();
    home.sample(225, Released); // Never navigate a replaced view.
    home.selected = true;
    home.sample(1, B);
    home.hold(B, 650);
    home.sample(185, B, Event::Cancel); // A gap cannot complete a hold.
    home.sample(1, Released);
    home.sample(1, Touch);
    home.sample(90, Released, Event::Tap);
    home.sample(1, Touch);
    home.hold(Touch, 799);
    home.sample(1, Touch, Event::Voice); // centre hold opens voice input
    home.hold(Touch, 900);
    home.sample(1, Released);
    home.sample(1, Touch);
    home.sample(70, Touch, Event::None, 85, 0);
    home.sample(1, Released, Event::PrevPage);
    // Down-swipe opens settings with a 72 px threshold; short or upward drags do nothing.
    home.sample(1, Touch);
    home.sample(30, Touch, Event::None, 0, 40);
    home.sample(40, Touch, Event::None, 0, 71);
    home.sample(1, Released, Event::None);
    home.sample(1, Touch);
    home.sample(30, Touch, Event::None, 0, 40);
    home.sample(40, Touch, Event::None, 0, 72);
    home.sample(1, Released, Event::Toggle);
    home.sample(1, Touch);
    home.sample(30, Touch, Event::None, 0, -80);
    home.sample(1, Released, Event::None);
    home.sample(1, Touch, Event::None, 100, 0);
    for (int i = 0; i < 9; ++i) home.sample(100, Touch, Event::None, 100, 0); // outside r=64
    home.sample(1, Released, Event::Tap);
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
    // A widened window (Waveshare PMU OFFLEVEL) delays only the cancel:
    // release inside it still shuts down, holding past it cancels.
    {
        settings::PowerKey power;
        power.setWindow(6000);
        assert(!power.poll(0, true, false, false));
        for (int t = 25; t <= 5000; t += 25)
            assert(!power.poll(t, true, true, false));
        assert(power.poll(5025, true, false, false));
        settings::PowerKey late;
        late.setWindow(6000);
        assert(!late.poll(0, true, false, false));
        for (int t = 25; t <= 6100; t += 25)
            assert(!late.poll(t, true, true, false));
        assert(!late.poll(6125, true, false, false));
    }
    assert(settings::powerHoldAllowed(false, false, false));   // Home dial.
    assert(settings::powerHoldAllowed(true, false, false));    // Settings hub or section.
    assert(settings::powerHoldAllowed(true, true, false));     // Settings opened over a detail.
    assert(!settings::powerHoldAllowed(false, true, false));   // Task detail, prompt or voice.
    assert(!settings::powerHoldAllowed(false, false, true));   // Wake photo.
    assert(!settings::powerHoldAllowed(true, false, true));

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
    w.sample(1, Both, Event::Cancel);
    w.hold(Both, 799);
    w.sample(1, Both, Event::Toggle);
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
        assert(w.keys.backDrag() == (sign > 0 ? 90 : 0));
        w.sample(5, Released, sign < 0 ? Event::NextPage : Event::LongA);
        w.sample(1, Touch);
        w.sample(30, Touch, Event::None, 12, sign*60);
        w.sample(5, Released, sign < 0 ? Event::Newer : Event::Older);
    }
    w.sample(1, Touch);
    w.sample(30, Touch, Event::None, 0, -16);
    w.sample(30, Touch, Event::None, 110, -40);
    assert(w.keys.verticalDrag() && !w.keys.backDrag());
    w.sample(5, Released, Event::Newer);
    w.sample(1, Touch);
    w.sample(30, Touch, Event::None, 59, 0);
    w.sample(5, Released);  // Short horizontal drags do not tap or back out.
    w.sample(1, Touch);
    w.sample(30, Touch, Event::None, 60, 0);
    w.sample(30, Touch, Event::None, 60, 60);
    assert(!w.keys.backDrag());
    w.sample(5, Released);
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

    // Entering System focuses the OTA row. A must still cycle all rows;
    // a held A returns once, without advancing the hub on release.
#ifdef VIBERING_WS175C
    constexpr int systemRows = 6, alertRows = 3;
#else
    constexpr int systemRows = 4, alertRows = 4;
#endif
    settings::Menu systemMenu;
    systemMenu.open = true;
    systemMenu.section = settings::Diagnostics;
    systemMenu.enter();
    {
        settings::Menu display;
        display.open = true;
        display.section = settings::Display;
        display.enter();
        Watch finger;
        const auto sample = [&](int input, int y, Event event = Event::None, int x = 0, bool animate = true) {
            finger.sample(20, input, event, x, y);
            display.list.update(finger.now, finger.keys, y, display.rows(), display.row, animate);
            return display.list.pixel();
        };
        sample(Released, 0);
        sample(Touch, 60);
        assert(sample(Touch, 21) == 39);
        assert(sample(Touch, -65) == 125);
        assert(sample(Touch, -65, Event::None, 130) == 125); // side tail doesn't navigate
        assert(sample(Released, 0, Event::Newer) == 125);
        assert(display.row == 2 && display.list.moving());
        for (int i = 0; i < 9; ++i) sample(Released, 0);
        const int end = 2*dial::menuPitch;
        assert(!display.list.moving() && display.list.pixel() == end);
        assert(dial::menuHit(display.rows(), end, 0, 114) == 4);
        sample(Touch, 70);
        const int pull = sample(Touch, -110);
        assert(pull > end && pull < end+30);
        sample(Released, 0, Event::Newer);
        assert(sample(Released, 0) < pull && display.list.pixel() > end);
        sample(Touch, 114);  // Catching a bounce on a button must not activate it.
        sample(Released, 0);
        assert(display.list.pixel() == end);
        sample(Touch, 0);
        sample(Touch, 0, Event::None, 80);
        sample(Released, 0, Event::LongA);
        assert(display.list.pixel() == end);
        display.enter();
        sample(Touch, 0);
        assert(sample(Touch, 160) < 0);
        sample(Released, 0, Event::Older);
        for (int i = 0; i < 9; ++i) sample(Released, 0);
        assert(!display.list.moving() && display.list.pixel() == 0);
        sample(Touch, 0);
        assert(sample(Touch, -130, Event::None, 0, false) == 130);
        assert(sample(Released, 0, Event::Newer, 0, false) == end);
        display.section = settings::Voice;
        display.enter();
        sample(Touch, 0);
        assert(sample(Touch, -130) > 0);
        sample(Released, 0, Event::Newer);
        for (int i = 0; i < 9; ++i) sample(Released, 0);
        assert(display.list.pixel() == 0 && !display.list.moving());
    }
    settings::Keys systemKeys;
    uint32_t systemTime = 0;
    auto pressA = [&](bool pressed) {
        systemTime += 100;
        systemMenu.navigate(systemKeys.poll(systemTime, pressed, false, false, false, false));
    };
    pressA(false);
    for (int row = 1; row <= systemRows; ++row) {
        pressA(true);
        pressA(false);
        assert(systemMenu.onSystem() && systemMenu.row == row%systemRows);
        assert(systemMenu.onUpdate() == (row%systemRows == settings::updateRow));
    }
    for (int i = 0; i < 7; ++i) pressA(true);
    pressA(false);
    assert(systemMenu.open && !systemMenu.inside && systemMenu.section == settings::Diagnostics);

    settings::Menu menu;
    menu.open = true;
    for (int i = 0; i < settings::Sections; ++i) {
        assert(menu.section == i);
        assert(!menu.onDaily());
        menu.enter();
        assert(menu.onDaily() == (i == settings::Yesterday));
        assert(menu.row == 0 && menu.rows() >= 1 && menu.rows() <= 6);
        if (i == settings::Connection) assert(menu.rows() == settings::wifiRow + 1);
        if (i == settings::Display) assert(menu.rows() == 5);
        if (i == settings::Alerts) assert(menu.rows() == alertRows);
        if (i == settings::Diagnostics) assert(menu.rows() == systemRows && menu.onUpdate());
        for (int j = 0; j < menu.rows(); ++j) {
            assert(menu.row == j);
            assert(menu.onUpdate() == (i == settings::Diagnostics && j == settings::updateRow));
            const auto b = dial::menuRow(j, menu.list.pixel());
            assert(b.y-b.h/2 >= dial::menuTop && b.y+b.h/2 <= dial::menuBottom);
            menu.next();
        }
        assert(menu.row == 0 && menu.list.pixel() == 0);
        menu.back();
        assert(!menu.inside && menu.open && !menu.onUpdate());
        menu.next();
    }
    assert(menu.section == settings::Connection);
    menu.back();
    assert(!menu.open);
    static_assert(settings::pairingRow == 0 && settings::reconnectRow == 1 &&
                  settings::wifiRow == 2, "Only binding, reconnect, and Wi-Fi actions");

    using namespace connection;
    assert(wifiBars(false, -50) == -1 && wifiBars(true, 0) == 0);
    assert(wifiBars(true, -85) == 1 && wifiBars(true, -75) == 2 && wifiBars(true, -60) == 3);
    assert(!strcmp(cloudStatus(true, true, false, false, false, false), "云端待配对"));
    assert(!strcmp(cloudStatus(true, true, true, true, false, false), "工作台访问受限"));
    assert(!strcmp(cloudStatus(true, false, true, true, false, false), "Wi-Fi 未连接"));
    assert(!strcmp(cloudStatus(true, true, true, false, false, true), "云端重连中"));
    assert(!strcmp(describe(true, false, true, false, false, "binding", 0, 0, true).title,
                   "工作台访问受限"));
    const uint32_t start = UINT32_MAX - 500;
    assert(remaining(start, start, wifiInterval) == 12);
    assert(remaining(start+11999, start, wifiInterval) == 1);
    assert(remaining(start+12000, start, wifiInterval) == 0);
    auto failed = describe(true, false, false, false, false, "wifi", 201, 7);
    assert(!strcmp(failed.title, "未找到热点") && failed.retrySeconds == 7);
    assert(!strcmp(describe(true, false, false, false, false, "wifi", 0, 12).title, "Wi-Fi 连接中"));
    assert(!strcmp(describe(true, true, false, false, false, "wifi", 201, 7).title, "正在重连"));
    assert(!strcmp(describe(false, false, false, false, false, "idle", 0, 0).title, "未初始化"));
    assert(!strcmp(describe(true, false, true, false, false, "idle", 0, 0).title, "未绑定"));
    assert(!strcmp(describe(true, false, true, false, true, "sync", 0, 0).title, "同步中"));
    assert(!strcmp(describe(true, false, true, true, true, "online", 0, 0).title, "Zenava 在线"));
    assert(!strcmp(describe(true, false, true, false, true, "ota", 0, 0).title, "检查更新中"));
    assert(!strcmp(describe(true, false, true, false, true, "tls", 0, 0).title, "Zenava 连接中"));
    assert(describe(true, false, true, false, true, "retry", 0, 2).retrySeconds == 2);
}
