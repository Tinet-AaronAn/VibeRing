#include "flash_diagnostics.h"

#include <stdio.h>
#include <string.h>

#ifdef VIBERING_WS175C
#include "extended_storage.h"
#ifndef FLASH_DIAGNOSTICS_HOST_TEST
#include <Arduino.h>
#include <esp_system.h>
#endif

namespace flashdiag {
namespace {
// v1: 240 rotating erase sectors, no mutable superblock. The last 64 KiB of
// diagnostics belong to OTA and are excluded even from recovery reads.
constexpr size_t kEnd = 0xf0000, kSector = 4096;
constexpr uint32_t kCommit = 0x31474446;  // FDG1, written last
constexpr size_t kRecent = 16, kQueue = 8;
enum class Kind : uint8_t { Boot = 1, Wifi, Check, Install, AudioWrite };
struct Event {
    uint32_t seq, boot, ms;
    int32_t code, http;
    Kind kind;
    ota::Error error;
    uint8_t progress, retries;
};
struct Record {
    Event event;
    uint32_t crc, commit;
};
static_assert(sizeof(Record) == 32 && kEnd % kSector == 0, "diagnostic format");

uint32_t crc32(const Event& event) {
    const auto* data = reinterpret_cast<const uint8_t*>(&event);
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < sizeof(event); ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return ~crc;
}

bool valid(const Record& r) {
    return r.commit == kCommit && r.event.kind >= Kind::Boot &&
           r.event.kind <= Kind::AudioWrite && r.crc == crc32(r.event);
}

// Only begin/tick access the partition or advance the writer.
const esp_partition_t* part;
size_t nextOffset;
uint32_t sequence, boot;

// Producers and USB share only bounded RAM copies. Never format or do
// partition I/O with this lock held.
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
struct Guard {
    Guard() { portENTER_CRITICAL(&mux); }
    ~Guard() { portEXIT_CRITICAL(&mux); }
};
struct Shared {
    Event recent[kRecent], queue[kQueue], lastFailure;
    size_t count, pending;
    bool available, seenWifi;
    int wifiReason;
    uint32_t wifiMs;
};
Shared state{};

bool restore() {
    Record batch[32];
    static_assert(kEnd % sizeof(batch) == 0, "never scan into OTA metadata");
    size_t found = 0;
    sequence = nextOffset = 0;
    // Scan in batches once at boot; a torn record never hides later records.
    for (size_t pos = 0; pos < kEnd; pos += sizeof(batch)) {
        if (esp_partition_read(part, pos, batch, sizeof(batch)) != ESP_OK) return false;
        for (size_t i = 0; i < sizeof(batch) / sizeof(Record); ++i) {
            const auto& r = batch[i];
            if (!valid(r)) continue;
            if (!found || int32_t(r.event.seq - sequence) > 0) {
                sequence = r.event.seq;
                nextOffset = (pos + (i + 1) * sizeof(Record)) % kEnd;
            }
            ++found;
        }
    }
    size_t pos = nextOffset;
    const size_t count = found < kRecent ? found : kRecent;
    size_t remaining = count;
    for (size_t scanned = 0; remaining && scanned < kEnd; scanned += sizeof(Record)) {
        pos = (pos + kEnd - sizeof(Record)) % kEnd;
        Record r;
        if (esp_partition_read(part, pos, &r, sizeof(r)) != ESP_OK) return false;
        if (valid(r)) state.recent[--remaining] = r.event;
    }
    if (remaining) return false;
    state.count = count;
    return true;
}

bool append(Event e) {
    // A power cut may leave any number of dirty slots after the last commit.
    // Never reprogram one. At a sector boundary erase only the next sector,
    // so an interrupted erase cannot affect the latest committed sector.
    Record check;
    while (nextOffset % kSector) {
        if (esp_partition_read(part, nextOffset, &check, sizeof(check)) != ESP_OK) return false;
        const auto* bytes = reinterpret_cast<const uint8_t*>(&check);
        size_t i = 0;
        while (i < sizeof(check) && bytes[i] == 0xff) ++i;
        if (i == sizeof(check)) break;
        nextOffset = (nextOffset + sizeof(Record)) % kEnd;
    }
    if (!(nextOffset % kSector) && esp_partition_erase_range(part, nextOffset, kSector) != ESP_OK)
        return false;
    e.seq = ++sequence;
    e.boot = boot;
    const Record r{e, crc32(e), kCommit};
    constexpr size_t body = offsetof(Record, commit);
    if (esp_partition_write(part, nextOffset, &r, body) != ESP_OK ||
        esp_partition_write(part, nextOffset + body, &r.commit, sizeof(r.commit)) != ESP_OK ||
        esp_partition_read(part, nextOffset, &check, sizeof(check)) != ESP_OK ||
        memcmp(&check, &r, sizeof(r))) return false;
    nextOffset = (nextOffset + sizeof(Record)) % kEnd;

    Guard lock;
    if (state.count == kRecent) {
        --state.count;
        memmove(state.recent, state.recent + 1, state.count * sizeof(Event));
    }
    state.recent[state.count++] = e;
    return true;
}
}  // namespace

void begin() {
    state = {};
    part = wsstore::partition(wsstore::Region::Diagnostics);
    // The separate four-byte commit requires an unencrypted data partition.
    if (!part || part->size < kEnd + 0x10000 || part->encrypted || !restore()) return;
    boot = sequence + 1;
    Event e{};
    e.ms = millis();
    e.kind = Kind::Boot;
    e.code = esp_reset_reason();
    state.available = append(e);
}

void update(const ota::Status& s) {
    using ota::State;
    const bool failure = s.state == State::Failed || s.state == State::InstallFailed ||
                         s.state == State::Unauthorized;
    Event e{};
    e.ms = millis();
    const bool install = s.state == State::InstallFailed ||
                         (s.state == State::Unauthorized && s.total != 0);
    e.kind = install ? Kind::Install : Kind::Check;
    e.error = s.error;
    e.code = s.code;
    e.http = s.http;
    e.progress = s.progress;
    e.retries = s.retries;
    Guard lock;
    auto& last = state.lastFailure;
    if (!failure) {
        last = {};
    } else if (last.kind == e.kind && last.error == e.error && last.code == e.code &&
               last.http == e.http && last.progress == e.progress && last.retries == e.retries &&
               e.ms - last.ms < 15000) {
        last.ms = e.ms;  // Polling a terminal state must not keep writing it.
    } else if (state.available && state.pending < kQueue) {
        state.queue[state.pending++] = e;
        last = e;
    }
}

void audioWrite(uint32_t elapsed, int error, unsigned queued) {
    Event e{};
    e.ms = millis();
    e.kind = Kind::AudioWrite;
    e.code = error;
    e.http = elapsed > INT32_MAX ? INT32_MAX : int32_t(elapsed);
    e.progress = queued > 255 ? 255 : queued;
    Guard lock;
    if (state.available && state.pending < kQueue - 1) state.queue[state.pending++] = e;
}

void wifi(int reason) {
    Event e{};
    e.ms = millis();
    e.kind = Kind::Wifi;
    e.code = reason;
    Guard lock;
    // Reserve one slot for an OTA failure even during disconnect storms.
    if (!state.available || state.pending >= kQueue - 1) return;
    if (state.seenWifi && state.wifiReason == reason && e.ms - state.wifiMs < 15000) return;
    state.seenWifi = true;
    state.wifiReason = reason;
    state.wifiMs = e.ms;
    state.queue[state.pending++] = e;
}

void tick() {
    Event e;
    {
        Guard lock;
        if (!state.available || !state.pending) return;
        e = state.queue[0];
        memmove(state.queue, state.queue + 1, --state.pending * sizeof(Event));
    }
    if (!append(e)) {
        Guard lock;
        state.available = false;  // Recover ambiguous writes only on next boot.
    }
}

bool encode(char* out, size_t capacity) {
    if (!out || !capacity) return false;
    Event snapshot[kRecent];
    size_t count;
    bool available;
    {
        Guard lock;
        available = state.available;
        count = state.count;
        memcpy(snapshot, state.recent, count * sizeof(Event));
    }
    int n = snprintf(out, capacity, "{\"type\":\"flashDiagnostics\",\"available\":%s,\"events\":[",
                     available ? "true" : "false");
    if (n < 0 || size_t(n) >= capacity) return false;
    size_t used = n;
    for (size_t i = 0; i < count; ++i) {
        const auto& e = snapshot[i];
        n = snprintf(out + used, capacity - used, "%s{\"seq\":%u,\"boot\":%u,\"ms\":%u,",
                     i ? "," : "", unsigned(e.seq), unsigned(e.boot), unsigned(e.ms));
        if (n < 0 || size_t(n) >= capacity - used) return false;
        used += n;
        if (e.kind == Kind::AudioWrite) {
            n = snprintf(out + used, capacity - used,
                         "\"type\":\"audioWrite\",\"writeMs\":%d,\"tlsError\":%d,\"queued\":%u}",
                         int(e.http), int(e.code), unsigned(e.progress));
        } else if (e.kind == Kind::Boot || e.kind == Kind::Wifi) {
            n = snprintf(out + used, capacity - used, "\"type\":\"%s\",\"reason\":%d}",
                         e.kind == Kind::Boot ? "boot" : "wifi", int(e.code));
        } else {
            n = snprintf(out + used, capacity - used,
                         "\"type\":\"ota\",\"stage\":\"%s\",\"error\":\"%s\",\"code\":%d,"
                         "\"http\":%d,\"progress\":%u,\"retries\":%u}",
                         e.kind == Kind::Install ? "install" : "check", ota::errorName(e.error),
                         int(e.code), int(e.http), unsigned(e.progress), unsigned(e.retries));
        }
        if (n < 0 || size_t(n) >= capacity - used) return false;
        used += n;
    }
    return capacity - used >= 3 && snprintf(out + used, capacity - used, "]}") == 2;
}
}  // namespace flashdiag

#else
namespace flashdiag {
void begin() {}
void update(const ota::Status&) {}
void wifi(int) {}
void audioWrite(uint32_t, int, unsigned) {}
void tick() {}
bool encode(char* out, size_t capacity) {
    constexpr char empty[] = "{\"type\":\"flashDiagnostics\",\"available\":false,\"events\":[]}";
    if (!out || capacity < sizeof(empty)) return false;
    memcpy(out, empty, sizeof(empty));
    return true;
}
}  // namespace flashdiag
#endif
