#pragma once

#include <stdint.h>

namespace ota {
enum class State {
    Pending, Checking, Available, InstallPending, Downloading, UpToDate,
    Unauthorized, Failed, InstallFailed, Rebooting
};

struct Status {
    State state = State::Pending;
    uint8_t progress = 0;
    char version[32]{};

    bool installing() const {
        return state == State::InstallPending || state == State::Downloading || state == State::Rebooting;
    }
};

// Confirm the running firmware image on boot so a healthy OTA build cancels
// automatic bootloader rollback. NVS partitions are never modified.
void begin();

// UI-safe. A manual check only offers a version. Installing it requires a
// separate confirmation; neither call performs I/O on the display task.
Status status();
bool requestCheck();
bool requestInstall();

// Network task only. Service queued work once connected and time-synced.
void tick();
void offline();

bool pending();
}  // namespace ota
