#pragma once

#include <stdint.h>
#include <string.h>

namespace settings {
constexpr uint32_t holdMs = 800;
constexpr uint32_t recordMs = 450;
constexpr uint32_t offTimes[] = {15000, 30000, 60000, 300000, 0};
constexpr uint8_t defaultOffTime = 1;
constexpr int offChoices = sizeof(offTimes) / sizeof(offTimes[0]);

inline bool voiceCopyAllowed(const char* status, bool advertised) {
    return advertised && status && (!strcmp(status, "done") || !strcmp(status, "error") ||
                                     !strcmp(status, "idle"));
}

inline bool voiceDirectAllowed(const char* status, bool advertised, bool copy) {
    return advertised && !copy && status &&
        (!strcmp(status, "active") || voiceCopyAllowed(status, true));
}

enum class VoiceMode { None, Follow, Copy, Direct, Preview };
inline VoiceMode voiceMode(const char* status, bool archived, bool preview, bool copy, bool direct) {
    if (archived || preview)
        return archived && !copy && !direct && voiceCopyAllowed(status, preview)
               ? VoiceMode::Preview : VoiceMode::None;
    if (direct) return voiceDirectAllowed(status, true, copy) ? VoiceMode::Direct : VoiceMode::None;
    if (copy) return voiceCopyAllowed(status, true) ? VoiceMode::Copy : VoiceMode::None;
    return status && !strcmp(status, "active") ? VoiceMode::Follow : VoiceMode::None;
}

// Only a known pair on an approval card may start with a selection.
// Never assume the first option means "allow".
inline int approvalPick(bool approval, int count, const char* first, const char* second) {
    if (!approval || count != 2 || !first || !second) return -1;
    static const char* const pairs[][2] = {
        {"授权", "拒绝"}, {"允许", "拒绝"}, {"Run", "Skip"},
        {"Run · 运行一次", "Skip · 跳过"}
    };
    for (const auto& pair : pairs) {
        if (!strcmp(first, pair[0]) && !strcmp(second, pair[1])) return 0;
        if (!strcmp(first, pair[1]) && !strcmp(second, pair[0])) return 1;
    }
    return -1;
}

struct Messages {
    uint32_t last = 0, epoch = 0, lastActivity = 0;
    bool synced = false;

    // An initial snapshot is history, not a burst of unread notifications.
    bool receive(uint32_t seq, bool initial, uint32_t run = 0,
                 uint32_t activity = 0, bool all = true) {
        const bool changed = seq != last || (all && activity != lastActivity);
        const bool fresh = synced && changed && epoch == run && (!initial || run != 0);
        last = seq;
        lastActivity = activity;
        epoch = run;
        synced = true;
        return fresh;
    }
};

constexpr uint16_t buzzTimes[] = {300, 500, 800, 1200, 1500};
constexpr uint8_t defaultBuzzTime = 2;
constexpr int buzzChoices = sizeof(buzzTimes) / sizeof(buzzTimes[0]);
struct Pulse {
    static constexpr uint8_t level = 230;
    uint16_t duration = 0;
    uint32_t since = 0;
    bool active = false;
    void start(uint32_t now, bool enabled, uint8_t choice = defaultBuzzTime) {
        // Never extend an in-flight pulse into a continuous buzz during tool bursts.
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

    // Only local interaction and a new message extend the timeout. Network
    // traffic, idle dimming and reconnects must not keep the panel awake.
    Change update(uint32_t now, uint32_t timeout, bool interaction, bool request) {
        if (interaction || request) activeAt = now;
        if (asleep) {
            if (!interaction && !request) return None;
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
    uint32_t last = 0, since = 0;
public:
    static constexpr uint32_t holdMs = 2000;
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
            const bool shutdown = armed() && duration(now) < 4000;
            state = Idle;
            return shutdown;
        }
        if (state == Idle) {
            state = Holding;
            since = now;
        } else if (holding() && duration(now) >= 4000) {
            cancel();
        } else if (state == Holding && duration(now) >= holdMs) {
            state = Armed;
        }
        return false;
    }
};

enum class Event { None, Tap, NextPage, PrevPage, Older, Newer, ClickA, LongA, ClickB,
                   Record, Confirm, Cancel, Toggle };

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
    bool chordArmed = false, recordingKey = false, center = false;
    int dx = 0, dy = 0;
    bool moved = false;

public:
    int touchX = 0, touchY = 0;
    bool confirming() const { return state == Confirming; }
    bool chording() const { return state == Chord; }
    bool centerHold() const { return state == Touching && center && !moved; }
    bool recordingHold() const { return state == B && recordingKey; }
    float progress() const {
        return float(held) / (recordingHold() ? recordMs : holdMs);
    }
    // UI changes invalidate single-key actions, never the settings gesture.
    void drain() { if (!chording()) state = Wait; }
    void changeView() { if (state != Idle) drain(); }
    void block() { state = Wait; chordArmed = false; }

    Event poll(uint32_t now, bool a, bool b, bool touch, bool awaiting, bool canConfirm,
               int x = 0, int y = 0, bool canRecord = false, bool overview = false) {
        const uint32_t delta = now - last;
        const bool gap = delta > 180;
        last = now;
        if (awaiting) {
            block();
            return Event::None;
        }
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
        if (state == Wait) {
            if (!a && !b && !touch) state = Idle;
            return Event::None;
        }
        if ((gap && state != Idle && !(recordingHold() && b && canRecord) &&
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
                center = overview && x*x + y*y < 64*64;
                held = 0;
                state = Touching;
            } else if (centerHold() && overview) {
                held += gap ? 100 : delta;
            }
            dx = x - touchX;
            dy = y - touchY;
            moved |= dx*dx + dy*dy >= 28*28;
            if (centerHold() && overview && held >= holdMs) {
                block();
                return Event::Toggle;
            }
            return Event::None;
        }
        if (state == Touching) {
            state = Idle;
            if (!moved) return Event::Tap;
            const int distance = dx < 0 ? -dx : dx;
            const int vertical = dy < 0 ? -dy : dy;
            if (vertical >= 36 && vertical > 2 * distance)
                return dy < 0 ? Event::Newer : Event::Older;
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
            if (a) state = A;
            if (b) state = canConfirm ? Confirming : B;
        } else if (!a && !b) {
            const State released = state;
            state = Idle;
            if (released == A) return Event::ClickA;
            if (released == B) return Event::ClickB;
        } else if (state == A && now - since >= 600) {
            drain();
            return Event::LongA;
        } else if (recordingHold() || confirming()) {
            held += gap ? 100 : delta;
            if (held >= (recordingHold() ? recordMs : holdMs)) {
                const Event action = confirming() ? Event::Confirm : Event::Record;
                drain();
                return action;
            }
        }
        return Event::None;
    }
};

enum Section { Connection, Display, Alerts, Privacy, Diagnostics, Sections };
constexpr int reconnectRow = 3;
struct Menu {
    bool open = false, inside = false;
    int section = Connection, row = 0;

    int rows() const {
        if (section == Connection) return reconnectRow + 1;
        if (section == Display || section == Alerts) return 4;
        return section == Privacy ? 1 : 3;
    }
    void next() {
        if (inside) row = (row + 1) % rows();
        else section = (section + 1) % Sections;
    }
    void enter() { inside = true; row = 0; }
    void back() {
        if (inside) inside = false;
        else open = false;
    }
};

inline bool routeAllowed(int mode, bool hasRelay) {
    return mode == 0 || mode == 1 || (mode == 2 && hasRelay);
}
}  // namespace settings
