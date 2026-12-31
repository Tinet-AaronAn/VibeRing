#pragma once

#include <stdint.h>
#include <string.h>
#include "ui_layout.h"

namespace settings {
constexpr uint32_t holdMs = 800;
constexpr uint32_t longAMs = 600;
constexpr uint32_t recordMs = 450;
constexpr uint16_t voiceSeconds[] = {30, 120, 300};
constexpr uint32_t draftMs = 60000;
constexpr uint32_t offTimes[] = {15000, 30000, 60000, 300000, 0};
constexpr uint8_t defaultOffTime = 1;
constexpr int offChoices = sizeof(offTimes) / sizeof(offTimes[0]);

constexpr uint16_t buzzTimes[] = {300, 500, 800, 1200, 1500};
constexpr uint8_t defaultBuzzTime = 2;
constexpr int buzzChoices = sizeof(buzzTimes) / sizeof(buzzTimes[0]);
// Keep the two existing NVS fields while presenting one cyclic choice.
inline int nextBuzz(bool enabled, uint8_t time) {
    if (!enabled) return 0;
    return time + 1 < buzzChoices ? time + 1 : -1;
}
struct Pulse {
    static constexpr uint8_t level = 230;
    uint16_t duration = 0;
    uint32_t since = 0;
    bool active = false;
    void start(uint32_t now, bool enabled, uint8_t choice = defaultBuzzTime) {
        // Simultaneous completions must not turn into a continuous buzz.
        if (duration && enabled && now - since < duration + 150u) return;
        duration = buzzTimes[choice < buzzChoices ? choice : defaultBuzzTime];
        since = now;
        active = enabled;
    }
    bool running(uint32_t now, bool enabled) {
        if (!enabled || now - since >= duration) active = false;
        if (!enabled || now - since >= duration + 150u) duration = 0;
        return active;
    }
};

struct Screen {
    enum Change { None, Sleep, Wake };
    uint32_t activeAt = 0;
    bool asleep = false;
    bool manual = false, held = false;

    // Sleep now, even with the timeout set to "never". The key that asked
    // for it is still down: it must be released before input can wake.
    void sleepNow() { manual = held = true; }

    // Only local interaction and a new message extend the timeout. Network
    // traffic, idle dimming and reconnects must not keep the panel awake.
    Change update(uint32_t now, uint32_t timeout, bool interaction, bool request) {
        if (!interaction) held = false;
        const bool input = interaction && !held;
        if (input || request) activeAt = now;
        if (manual) {
            manual = false;
            if (!asleep && !request) {
                asleep = true;
                return Sleep;
            }
        }
        if (asleep) {
            if (!input && !request) return None;
            asleep = false;
            return Wake;
        }
        if (!timeout || now - activeAt < timeout) return None;
        asleep = true;
        return Sleep;
    }
};

// M5PM1 BTN_CFG_1: disable single reset, move download to 4 s. Do not
// lock download mode or touch the independent hardware double-click fallback.
constexpr uint8_t powerConfig(uint8_t config) { return config | 0x19; }

class PowerKey {
    enum State { WaitRelease, Idle, Holding, Armed };
    State state = WaitRelease;
    uint32_t last = 0, since = 0, windowMs = 4000;
public:
    static constexpr uint32_t holdMs = 2000;
    // Release-to-shutdown deadline. M5PM1 cancels at 4 s; the Waveshare
    // PMU cuts power at its OFFLEVEL instead, so its caller widens this.
    void setWindow(uint32_t ms) { windowMs = ms; }
    bool armed() const { return state == Armed; }
    bool holding() const { return state == Holding || armed(); }
    uint32_t duration(uint32_t now) const { return holding() ? now - since : 0; }
    void cancel() { state = WaitRelease; }

    bool poll(uint32_t now, bool valid, bool pressed, bool blocked) {
        if (!valid || blocked || (holding() && now - last > 250)) cancel();
        last = now;
        if (!valid) return false;
        if (!pressed) {
            // A late release sample alone must never arm shutdown.
            const bool shutdown = armed() && duration(now) < windowMs;
            state = Idle;
            return shutdown;
        }
        if (state == Idle) {
            state = Holding;
            since = now;
        } else if (holding() && duration(now) >= windowMs) {
            cancel();
        } else if (state == Holding && duration(now) >= holdMs) {
            state = Armed;
        }
        return false;
    }
};

// Waveshare PWR is also the B key. The 2 s shutdown ring is only for the
// home dial and Settings; task details, prompts, voice and the wake photo
// keep the same hold for their own actions.
inline bool powerHoldAllowed(bool menuOpen, bool detail, bool splash) {
    return !splash && (menuOpen || !detail);
}

enum class Event { None, Tap, NextPage, PrevPage, Older, Newer, ClickA, LongA, ClickB,
                   Record, Confirm, Cancel, Toggle, Voice };

// Dictation review is still line-based; ordinary task text uses TaskReader.
constexpr int historyRows = 5;
inline bool atBottom(int offset, int count) {
    return count > historyRows && offset >= count - historyRows;
}

inline int scroll(int offset, int count, Event event) {
    if (event == Event::Older) --offset;
    if (event == Event::Newer || event == Event::ClickB) ++offset;
    if (offset < 0 || count <= historyRows) return 0;
    return offset > count - historyRows ? count - historyRows : offset;
}

// Sample debounced levels, not independent click callbacks. B navigation only
// fires on release; an overlapping A always wins over an uncommitted choice.
class Keys {
    enum State { Wait, Idle, A, B, Confirming, Chord, Touching };
    State state = Wait;
    uint32_t last = 0, since = 0, held = 0, lastBoth = 0;
    uint32_t recordThreshold = recordMs;
    bool chordArmed = false, recordingKey = false, center = false;
    int dx = 0, dy = 0;
    bool moved = false;
    enum Axis { Undecided, Horizontal, Vertical };
    Axis axis = Undecided;

public:
    int touchX = 0, touchY = 0;
    static constexpr int backThreshold = 60;
    bool touching() const { return state == Touching; }
    bool verticalDrag() const { return touching() && axis == Vertical; }
    int touchDX() const { return touching() ? dx : 0; }
    int touchDY() const { return touching() ? dy : 0; }
    void suppressTap() { if (touching()) moved = true; }
    int backDrag() const {
        return touching() && axis == Horizontal && dx*2 > (dy < 0 ? -dy : dy)*3 ? dx : 0;
    }
    // Raw horizontal travel once the gesture is locked to the horizontal axis.
    int horizontalDrag() const { return touching() && axis == Horizontal ? dx : 0; }
    bool idle() const { return state == Idle; }
    bool confirming() const { return state == Confirming; }
    bool chording() const { return state == Chord; }
    bool centerHold() const { return state == Touching && center && !moved; }
    bool recordingHold() const { return state == B && recordingKey; }
    float progress() const {
        return float(held) / (recordingHold() ? recordThreshold : holdMs);
    }
    // UI changes invalidate single-key actions, never the settings gesture.
    void drain() { if (!chording()) state = Wait; }
    void changeView() { if (state != Idle) drain(); }
    void block() { state = Wait; chordArmed = false; }

    Event poll(uint32_t now, bool a, bool b, bool touch, bool awaiting, bool canConfirm,
               int x = 0, int y = 0, bool canRecord = false, bool overview = false,
               bool preview = false, bool toggleRecord = false, bool tapConfirm = false) {
        const uint32_t delta = now - last;
        const bool gap = delta > 180;
        last = now;
        if (!a && !b) chordArmed = true;
        // Settings has priority even during wake, incidental screen contact,
        // redraws and the release guard after a task change. A long frame
        // slows the progress ring rather than discarding the entire hold.
        if (a && b && chordArmed) {
            if (!chording()) {
                state = Chord;
                held = 0;
                lastBoth = now;
                return Event::Cancel;
            }
            if (now - lastBoth == delta) held += gap ? 100 : delta;
            lastBoth = now;
            if (held >= holdMs) {
                block();
                return Event::Toggle;
            }
            return Event::None;
        }
        if (chording()) {
            if ((a || b) && now - lastBoth <= 80) return Event::None;
            state = (!a && !b && !touch) ? Idle : Wait;
            return Event::Cancel;
        }
        if (awaiting) {
            drain();
            return Event::None;
        }
        if (state == Wait) {
            if (!a && !b && !touch) state = Idle;
            return Event::None;
        }
        // A release can be the first sample past the threshold. Unlike a
        // confirmation, returning never requires the key to still be down.
        if (state == A && !b && !touch && now - since >= longAMs && (!gap || !a)) {
            state = a ? Wait : Idle;
            return Event::LongA;
        }
        // A slow frame on the dial can span an entire short press. Keep
        // navigation only; a gap must still cancel any armed confirmation.
        const bool dialGesture = overview && delta <= 350 &&
            (state == A || (state == B && !recordingKey) || state == Touching);
        if ((gap && !dialGesture && state != Idle && !(recordingHold() && b && canRecord) &&
             !(centerHold() && touch && overview)) ||
            (touch && state != Idle && state != Touching) ||
            ((touch || state == Touching) && (a || b)) ||
            (confirming() && !canConfirm) || (recordingHold() && !canRecord)) {
            drain();
            return Event::Cancel;
        }
        if (touch) {
            if (state == Idle) {
                touchX = x;
                touchY = y;
                moved = false;
                axis = Undecided;
                center = overview && x*x + y*y < 64*64;
                held = 0;
                state = Touching;
            } else if (centerHold() && overview) {
                held += gap ? 100 : delta;
            }
            dx = x - touchX;
            dy = y - touchY;
            // Lock the first clear direction. A sideways tail on a long
            // vertical scroll must not pop a page or activate a button.
            const int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
            if (!overview && axis == Undecided) {
                if (ay >= 12 && ay*2 > ax*3) axis = Vertical;
                else if (ax >= 18 && ax*2 > ay*3) axis = Horizontal;
            }
            moved |= axis != Undecided || dx*dx + dy*dy >= (overview ? 28*28 : 14*14);
            if (centerHold() && overview && held >= holdMs) {
                block();
                return Event::Voice;
            }
            return Event::None;
        }
        if (state == Touching) {
            state = Idle;
            if (!moved) return Event::Tap;
            const int distance = dx < 0 ? -dx : dx;
            const int vertical = dy < 0 ? -dy : dy;
            if (!overview) {
                if (axis == Vertical && vertical >= 32)
                    return dy < 0 ? Event::Newer : Event::Older;
                if (axis == Horizontal && distance >= backThreshold && distance*2 > vertical*3)
                    return dx > 0 ? Event::LongA : Event::NextPage;
                return Event::None;
            }
            if (vertical >= 72 && vertical > 2 * distance)
                return dy > 0 ? Event::Toggle : Event::None;
            if (distance >= 64 && distance > 2 * vertical)
                return dx < 0 ? Event::NextPage : Event::PrevPage;
            return Event::None;
        }
        if ((state == A && b) || ((state == B || confirming()) && a)) {
            drain();
            return Event::Cancel;
        }
        if (state == Idle) {
            since = now;
            held = 0;
            recordingKey = canRecord;
            recordThreshold = toggleRecord ? holdMs : recordMs;
            if (a) state = A;
            if (b) state = canConfirm ? Confirming : B;
        } else if (state == B && !recordingKey && canRecord && b && !a && !touch) {
            // Session or mic permission can arrive after the press started.
            recordingKey = true;
            recordThreshold = toggleRecord ? holdMs : recordMs;
            held = now - since;
        } else if (!a && !b) {
            const State released = state;
            state = Idle;
            if (released == A) return Event::ClickA;
            if (released == Confirming &&
                (preview ? now - since < holdMs : (tapConfirm && now - since < 250)))
                return Event::ClickB;
            if (released == B && now - since < (recordingKey ? recordMs : holdMs))
                return Event::ClickB;
        } else if (recordingHold() || confirming()) {
            held += gap ? 100 : delta;
            if (held >= (recordingHold() ? recordThreshold : holdMs)) {
                const Event action = confirming() ? Event::Confirm : Event::Record;
                drain();
                return action;
            }
        }
        return Event::None;
    }
};

enum Section { Connection, Display, Alerts, Voice, Diagnostics, Yesterday, Sections };
inline int hubSection(int x, int y) {
    return x*x + y*y <= dial::hubRadius*dial::hubRadius ? Yesterday : dial::sector(x, y);
}

// Drag in pixels, then settle to a whole row. A touch that interrupts the
// return animation can start another drag or a back swipe, never a tap.
class ListScroll {
    int position = 0, start = 0, target = 0;
    uint32_t released = 0;
    bool dragging = false;

    static int pull(int distance) { return 30*distance/(90+distance); }
public:
    int pixel() const { return position; }
    int first() const { return target / dial::menuPitch; }
    bool moving() const { return dragging || position != target; }
    void stop() {
        position = target;
        dragging = false;
    }
    void reveal(int row) {
        if (row < first()) target = row*dial::menuPitch;
        else if (row >= first()+dial::menuVisible)
            target = (row-dial::menuVisible+1)*dial::menuPitch;
        stop();
    }
    bool update(uint32_t now, Keys& keys, int y, int rows, int& focus, bool animate) {
        const int before = position, oldTarget = target, oldFocus = focus;
        const int limit = rows > dial::menuVisible ? (rows-dial::menuVisible)*dial::menuPitch : 0;
        if (keys.touching()) {
            if (!dragging && moving()) {
                keys.suppressTap();
                stop();
            }
            if (keys.verticalDrag()) {
                dragging = true;
                const int next = target + keys.touchY - y;
                if (next < 0) position = animate ? -pull(-next) : 0;
                else if (next > limit) position = limit + (animate ? pull(next-limit) : 0);
                else position = next;
            }
        } else if (!keys.idle()) {
            // A cancelled touch must not carry over into a later hold.
            if (moving() && keys.confirming()) keys.drain();
            stop();
        } else if (moving()) {
            if (dragging) {
                dragging = false;
                released = now;
                start = position;
                target = (position + dial::menuPitch/2)/dial::menuPitch * dial::menuPitch;
                if (target > limit) target = limit;
                if (focus < first()) focus = first();
                if (focus >= first()+dial::menuVisible) focus = first()+dial::menuVisible-1;
            }
            constexpr int duration = 160;
            const uint32_t elapsed = now-released;
            if (!animate || elapsed >= duration) stop();
            else {
                const int left = duration - elapsed;
                position = target + (start-target)*left*left/(duration*duration);
            }
        }
        return before != position || oldTarget != target || oldFocus != focus;
    }
};

constexpr int pairingRow = 0;
constexpr int reconnectRow = 1;
constexpr int wifiRow = 2;
constexpr int updateRow = 0;
#ifdef VIBERING_WS175C
constexpr int sleepRow = 4, shutdownRow = 5;
#endif
struct Menu {
    bool open = false, inside = false;
    int section = Connection, row = 0;
    ListScroll list;

    int rows() const {
        if (section == Connection) return wifiRow + 1;
#ifdef VIBERING_WS175C
        if (section == Alerts) return 3;  // Sound, volume, preview.
        if (section == Diagnostics) return shutdownRow+1;
        if (section == Voice) return 2;  // Duration, sending. Recording is toggle-only.
#endif
        if (section == Display) return 5;
        if (section == Voice) return 3;
        return section == Yesterday ? 1 : 4;
    }
    bool onDaily() const { return open && inside && section == Yesterday; }
    bool onPreview() const { return open && inside && section == Alerts && row == rows()-1; }
    bool onSystem() const { return open && inside && section == Diagnostics; }
    bool onUpdate() const { return onSystem() && row == updateRow; }
    bool onShutdown() const {
#ifdef VIBERING_WS175C
        return onSystem() && row == shutdownRow;
#else
        return false;
#endif
    }
    void next() {
        if (inside) {
            row = (row + 1) % rows();
            list.reveal(row);
        } else section = (section + 1) % Sections;
    }
    void enter() { inside = true; row = 0; list = {}; }
    void back() {
        if (inside) inside = false;
        else open = false;
    }
    void navigate(Event event) {
        if (event == Event::ClickA) next();
        else if (event == Event::LongA) back();
    }
};

}  // namespace settings
