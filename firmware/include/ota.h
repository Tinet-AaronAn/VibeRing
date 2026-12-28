#pragma once

#include <stdint.h>

namespace ota {
enum class State {
    Pending, Checking, Available, InstallPending, Downloading, UpToDate,
    Unauthorized, Failed, InstallFailed, Rebooting
};

enum class Error : uint8_t {
    None, Offline, Memory, Tls, Request, Http, Protocol, Manifest, Range,
    Timeout, Deadline, Disconnected, Size, Target, Digest, Partition,
    FlashBegin, FlashWrite, FlashEnd, BootSlot, Cache
};
const char* errorName(Error error);

struct Status {
    State state = State::Pending;
    uint8_t progress = 0;
    char version[32]{};
    uint32_t bytes = 0, total = 0, bytesPerSecond = 0;
    uint8_t retries = 0;
    int http = 0, code = 0;
    Error error = Error::None;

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
