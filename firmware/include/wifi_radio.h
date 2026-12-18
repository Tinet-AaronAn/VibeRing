#pragma once

#include "transport.h"
#include "wifi_profiles.h"

namespace wifi_radio {
enum class State { idle, scanning, scanned, joining, joined, failed, full, scanError, saveError };

struct Job {
    uint32_t sequence, id;
    State state;
    uint8_t index;

    const char* label() const {
        static const char* const names[] = {
            "idle", "scanning", "scanned", "joining", "joined", "failed", "full", "scanError", "saveError"
        };
        return names[static_cast<unsigned>(state)];
    }

    bool busy() const { return state == State::scanning || state == State::joining; }
    bool accepts(uint32_t value) const { return value && value == id; }

    void reset() {
        id = index = 0;
        state = State::idle;
    }

    uint32_t start(State initial) {
        if (busy()) return 0;
        if (!++sequence) ++sequence;
        state = initial;
        index = 0;
        return id = sequence;
    }
};

// A connection attempt does its own all-channel search. WL_NO_SSID_AVAIL
// may still describe the previous attempt. beginStation clears the reason
// and the disconnect event publishes it again when the new attempt ends.
struct ScanSchedule {
    bool running, cooling, retried;
    uint32_t stopped;

    bool ready(uint32_t now, uint32_t attempt, bool connected, int reason) const {
        if (running) return true;
        if (cooling && now - stopped < 400) return false;
        return connected || reason || now - attempt >= 6500;
    }

    // A busy driver can reject the start (including Arduino's implicit
    // first reconnect). Back off without interrupting association or DHCP.
    // An accepted scan that timed out or returned nothing gets one retry.
    bool retry(uint32_t now, uint32_t attempt, bool connected, bool rejected) {
        running = false;
        if (!rejected || connected || now - attempt >= connection::wifiInterval) {
            if (retried) return false;
            retried = true;
        }
        cooling = true;
        stopped = now;
        return true;
    }
};

// SSIDs are bytes on air. Only expose complete UTF-8 names representable by
// the display and JSON, without truncation, control codes or substitutions.
inline bool validName(const char* name) {
    if (!name || !*name || strlen(name) > 32) return false;
    const auto* p = reinterpret_cast<const uint8_t*>(name);
    while (*p) {
        const uint8_t c = *p++;
        if (c < 0x20 || c == 0x7f) return false;
        if (c < 0x80) continue;
        if (c < 0xc2 || c > 0xf4 || (c == 0xc2 && *p < 0xa0) ||
            (c == 0xe0 && *p < 0xa0) || (c == 0xed && *p >= 0xa0) ||
            (c == 0xf0 && *p < 0x90) || (c == 0xf4 && *p >= 0x90)) return false;
        for (unsigned n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3; n; --n)
            if ((*p++ & 0xc0) != 0x80) return false;
    }
    return true;
}

// ESP-IDF reports a zero-padded field, not an explicit SSID length.
// A binary name containing NUL must not alias a shorter, saved SSID.
inline const char* recordName(const uint8_t (&raw)[33]) {
    if (!raw[0] || raw[32]) return nullptr;
    for (unsigned i = 1; i < 32; ++i)
        if (!raw[i-1] && raw[i]) return nullptr;
    return reinterpret_cast<const char*>(raw);
}

struct Nearby {
    WifiEntry entries[12];
    uint8_t count;

    const WifiEntry* find(const char* ssid) const {
        for (uint8_t i = 0; i < count; ++i)
            if (!strcmp(ssid, entries[i].ssid)) return &entries[i];
        return nullptr;
    }

    // Prefer usable APs for duplicate names and for admission into the
    // bounded list. Display the resulting list in descending signal order.
    static bool better(const WifiEntry& a, const WifiEntry& b) {
        if (a.supported != b.supported) return a.supported;
        return a.rssi > b.rssi;
    }

    void add(const char* ssid, int rssi, bool secure, bool supported) {
        if (!validName(ssid)) return;
        WifiEntry ap{{}, rssi, secure, secure && supported, 0};
        strcpy(ap.ssid, ssid);
        const WifiEntry* match = find(ssid);
        if (match || count == sizeof(entries) / sizeof(entries[0])) {
            unsigned drop = match ? match - entries : 0;
            if (!match) {
                for (unsigned i = 1; i < count; ++i)
                    if (better(entries[drop], entries[i])) drop = i;
            }
            if (!better(ap, entries[drop])) return;
            --count;
            for (unsigned i = drop; i < count; ++i) entries[i] = entries[i+1];
        }
        unsigned pos = count++;
        while (pos && entries[pos-1].rssi < ap.rssi) {
            entries[pos] = entries[pos-1];
            --pos;
        }
        entries[pos] = ap;
    }
};

// A candidate never aliases the live profile list. A saved-only switch
// can use a legacy 64-byte PSK and needs no flash write on success.
struct Trial {
    wifi_profiles::Network target;
    bool useSaved;

    State prepare(const wifi_profiles::Profiles& saved, const Nearby& nearby,
                  const char* ssid, const char* password) {
        if (!validName(ssid)) return State::failed;
        const WifiEntry* ap = nearby.find(ssid);
        if (ap && !ap->supported) return State::failed;
        const uint8_t index = saved.find(ssid);
        useSaved = !password;
        if (useSaved) {
            if (!index) return State::failed;
            password = saved.entries[index-1].password;
        }
        const size_t length = strlen(password);
        if (length < 8 || length > (useSaved ? 64 : 63)) return State::failed;
        if (!index && saved.count == wifi_profiles::capacity) return State::full;
        strcpy(target.ssid, ssid);
        strcpy(target.password, password);
        return State::joining;
    }

    bool verified(const char* actual, bool supported, uint32_t ip, bool fresh) const {
        return fresh && ip && ip != UINT32_MAX && supported && actual && !strcmp(target.ssid, actual);
    }

    uint8_t stage(wifi_profiles::Profiles& copy) const {
        return useSaved ? copy.find(target.ssid) : copy.put(target.ssid, target.password);
    }
};
}  // namespace wifi_radio
