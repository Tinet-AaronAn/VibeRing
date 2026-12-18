#pragma once

#include <stdint.h>
#include <string.h>

namespace wifi_profiles {
constexpr uint8_t capacity = 6;

struct Network {
    char ssid[33];
    char password[65];  // Legacy pair packets allow a 64-byte PSK.
};

// All public indices are one-based. No sorting: prefer never renumbers a slot.
struct Profiles {
    Network entries[capacity];
    uint8_t count, preferred;

    uint8_t find(const char* name) const {
        for (uint8_t i = 0; i < count; ++i)
            if (!strcmp(entries[i].ssid, name)) return i + 1;
        return 0;
    }

    uint8_t put(const char* name, const char* password, bool legacy = false) {
        if (!name || !*name || strlen(name) > 32 || !password ||
            strlen(password) > 64 || (!legacy && (strlen(password) < 8 || strlen(password) > 63)))
            return 0;
        uint8_t index = find(name);
        if (!index) {
            if (count == capacity) return 0;
            index = ++count;
        }
        Network& entry = entries[index - 1];
        entry = {};
        strcpy(entry.ssid, name);
        strcpy(entry.password, password);
        if (!preferred) preferred = index;
        return index;
    }

    bool remove(uint8_t index) {
        if (!index || index > count) return false;
        if (count == 1) {
            entries[0] = {};
            count = preferred = 0;
            return true;
        }
        for (uint8_t i = index; i < count; ++i) entries[i-1] = entries[i];
        entries[--count] = {};
        if (preferred == index) preferred = 1;
        else if (preferred > index) --preferred;
        return true;
    }

    bool prefer(uint8_t index) {
        if (!index || index > count) return false;
        preferred = index;
        return true;
    }

    uint8_t next(uint8_t previous) const {
        return !previous || previous > count ? preferred : previous % count + 1;
    }
};

// Association and DHCP can succeed on a captive or isolated network. Allow
// time for SNTP and the cloud handshake before trying another saved network.
struct Link {
    uint32_t since;
    bool associated, hadSnapshot;

    void connected(uint32_t now) {
        if (!associated) since = now;
        associated = true;
    }

    void sessionEnded(uint32_t now, bool snapshot) {
        if (snapshot) {
            since = now;
            hadSnapshot = true;
        }
    }

    bool stalled(uint32_t now, uint8_t count) const {
        return count > 1 && associated && now - since >= 45000;
    }
};
}  // namespace wifi_profiles
