// Standalone host test: use the real journal with a fault-injecting NOR.
#define VIBERING_WS175C
#define FLASH_DIAGNOSTICS_HOST_TEST
#include "extended_storage.h"
#include "flash_diagnostics.h"
#include <ArduinoJson.h>
#include <algorithm>
#include <cassert>
#include <cstring>

namespace {
struct esp_partition_t { size_t size; bool encrypted; };
esp_partition_t partitionInfo{0x100000, false};
bool present = true, readFault, eraseFault, locked;
uint8_t flash[0x100000];
size_t operations, erases[240];
int writeBudget = -1, resetReason = 1;
uint32_t now;
uint32_t millis() { return now; }
int esp_reset_reason() { return resetReason; }
constexpr int ESP_OK = 0, portMUX_INITIALIZER_UNLOCKED = 0;
using portMUX_TYPE = int;
void portENTER_CRITICAL(int*) { assert(!locked); locked = true; }
void portEXIT_CRITICAL(int*) { assert(locked); locked = false; }

void checkRange(const esp_partition_t* p, size_t pos, size_t n) {
    assert(!locked && p == &partitionInfo);
    assert(pos < 0xf0000 && n <= 0xf0000 - pos);  // Includes reads.
    ++operations;
}
int esp_partition_read(const esp_partition_t* p, size_t pos, void* out, size_t n) {
    checkRange(p, pos, n);
    if (readFault) return -1;
    memcpy(out, flash + pos, n);
    return ESP_OK;
}
int esp_partition_write(const esp_partition_t* p, size_t pos, const void* data, size_t n) {
    checkRange(p, pos, n);
    for (size_t i = 0; i < n; ++i) {
        if (!writeBudget) return -1;
        if (writeBudget > 0) --writeBudget;
        assert(flash[pos + i] == 0xff);
        flash[pos + i] = static_cast<const uint8_t*>(data)[i];
    }
    return ESP_OK;
}
int esp_partition_erase_range(const esp_partition_t* p, size_t pos, size_t n) {
    checkRange(p, pos, n);
    assert(pos % 4096 == 0 && n == 4096);
    ++erases[pos / 4096];
    memset(flash + pos, 0xff, eraseFault ? n / 2 : n);
    return eraseFault ? -1 : ESP_OK;
}
void clearFlash() {
    memset(flash, 0xff, 0xf0000);
    memset(flash + 0xf0000, 0xa5, 0x10000);
    memset(erases, 0, sizeof(erases));
    operations = 0;
    now = 0;
}
}  // namespace

namespace wsstore {
const esp_partition_t* partition(Region r) {
    assert(r == Region::Diagnostics);
    return present ? &partitionInfo : nullptr;
}
}
namespace ota {
const char* errorName(Error e) {
    return e == Error::FlashWrite ? "flash-write" : "http";
}
}

#include "../src/flash_diagnostics.cpp"

namespace {
char line[4096];
JsonDocument reply;
JsonArrayConst events(bool available = true) {
    const size_t before = operations;
    assert(flashdiag::encode(line, sizeof(line)));
    assert(operations == before && !locked);
    assert(!deserializeJson(reply, line));
    assert(reply["type"] == "flashDiagnostics" && reply["available"] == available);
    assert(reply["events"].is<JsonArrayConst>());
    return reply["events"].as<JsonArrayConst>();
}

void unavailable() {
    clearFlash();
    present = false;
    flashdiag::begin();
    flashdiag::wifi(1);
    flashdiag::tick();
    assert(events(false).size() == 0);
    present = true;
    partitionInfo.size = 0xfffff;
    flashdiag::begin();
    partitionInfo.size = sizeof(flash);
    partitionInfo.encrypted = true;
    flashdiag::begin();
    partitionInfo.encrypted = false;
    assert(!operations);
    readFault = true;
    flashdiag::begin();
    assert(events(false).size() == 0 && !erases[0]);
    readFault = false;
}

void capture() {
    clearFlash();
    flashdiag::begin();
    auto log = events();
    assert(log.size() == 1 && log[0]["type"] == "boot" && log[0]["reason"] == 1);
    size_t before = operations;
    now = UINT32_MAX - 100;
    flashdiag::wifi(201);
    now = 20;
    flashdiag::wifi(201);  // Suppress duplicate across millis() rollover.
    ota::Status s;
    strcpy(s.version, "never-persist-this");
    s.state = ota::State::Downloading;
    flashdiag::update(s);
    s.state = ota::State::InstallFailed;
    s.progress = 74;
    s.retries = 3;
    s.error = ota::Error::FlashWrite;
    s.http = 206;
    s.code = -1024;
    flashdiag::update(s);
    flashdiag::update(s);
    assert(operations == before && events().size() == 1);
    flashdiag::tick();
    assert(events().size() == 2);
    flashdiag::tick();
    flashdiag::tick();
    now = 15000;
    flashdiag::wifi(201);
    flashdiag::tick();
    resetReason = 8;
    flashdiag::begin();
    log = events();
    assert(log.size() == 5 && log[1]["type"] == "wifi" && log[1]["reason"] == 201);
    assert(log[1]["ms"] == UINT32_MAX - 100 && log[2]["boot"] == 1);
    assert(log[2]["type"] == "ota" && log[2]["stage"] == "install");
    assert(log[2]["error"] == "flash-write" && log[2]["code"] == -1024);
    assert(log[2]["http"] == 206 && log[2]["retries"] == 3 && log[2]["progress"] == 74);
    assert(log[4]["seq"] == 5 && log[4]["boot"] == 5 && log[4]["reason"] == 8);
    assert(!strstr(line, s.version));
    assert(std::search(flash, flash + 0xf0000, s.version, s.version + strlen(s.version)) ==
           flash + 0xf0000);

    // A Wi-Fi burst cannot take the last queue slot from an OTA failure.
    for (int i = 0; i < 20; ++i) flashdiag::wifi(i);
    s.state = ota::State::Unauthorized;
    s.http = 403;
    s.error = ota::Error::Http;
    flashdiag::update(s);
    for (int i = 0; i < 20; ++i) flashdiag::tick();
    log = events();
    assert(log.size() == 13 && log[12]["stage"] == "check" && log[12]["http"] == 403);
    s.total = 1024;
    flashdiag::update(s);  // A 403 after manifest acceptance is an install error.
    s.state = ota::State::Failed;
    s.http = 502;
    flashdiag::update(s);
    flashdiag::tick();
    flashdiag::tick();
    log = events();
    assert(log.size() == 15 && log[13]["stage"] == "install" && log[14]["stage"] == "check");

    // Worst-case signed fields and a full recent window fit the USB line.
    now = UINT32_MAX;
    for (int i = 0; i < 20; ++i) {
        flashdiag::update(ota::Status{});
        s.state = ota::State::InstallFailed;
        s.error = ota::Error::FlashWrite;
        s.http = s.code = INT32_MIN;
        s.progress = s.retries = UINT8_MAX;
        flashdiag::update(s);
        flashdiag::tick();
    }
    log = events();
    assert(log.size() == 16 && log[0]["seq"] == 20 && log[15]["seq"] == 35);
    const size_t n = strlen(line);
    assert(flashdiag::encode(line, n + 1) && !flashdiag::encode(line, n));
    assert(!flashdiag::encode(nullptr, 10) && !flashdiag::encode(line, 0));
}

void powerLoss() {
    for (int cut = 0; cut < 32; ++cut) {
        clearFlash();
        flashdiag::begin();
        writeBudget = cut;
        flashdiag::wifi(99);
        flashdiag::tick();
        assert(events(false).size() == 1);
        writeBudget = -1;
        flashdiag::begin();
        auto log = events();
        assert(log.size() == 2 && log[1]["type"] == "boot" && log[1]["seq"] == 2);
    }
    clearFlash();
    flashdiag::begin();
    flashdiag::wifi(42);
    flashdiag::tick();
    flashdiag::wifi(43);
    flashdiag::tick();
    flash[32 + 12] ^= 1;  // Corrupt a committed reason without changing its CRC.
    flashdiag::begin();
    auto log = events();
    assert(log.size() == 3 && log[1]["reason"] == 43 && log[2]["seq"] == 4);
}

void wrap() {
    clearFlash();
    flashdiag::begin();
    constexpr int slots = 0xf0000 / 32;
    for (int i = 1; i < slots; ++i) {
        flashdiag::wifi(i);
        flashdiag::tick();
    }
    for (size_t count : erases) assert(count == 1);
    eraseFault = true;
    flashdiag::wifi(0);
    flashdiag::tick();
    assert(events(false)[15]["seq"] == slots);
    eraseFault = false;
    flashdiag::begin();
    flashdiag::begin();
    auto log = events();
    assert(log.size() == 16 && log[15]["seq"] == slots + 2);
    for (int i = 0; i < 16; ++i) assert(log[i]["seq"] == slots - 13 + i);
    assert(erases[0] == 3 && erases[1] == 1);
    for (size_t i = 0xf0000; i < sizeof(flash); ++i) assert(flash[i] == 0xa5);
}
}  // namespace

int main() {
    unavailable();
    capture();
    powerLoss();
    wrap();
    flashdiag::audioWrite(4005, -42, 12);
    flashdiag::tick();
    flashdiag::begin();
    auto log = events();
    assert(log[14]["type"] == "audioWrite" && log[14]["writeMs"] == 4005);
    assert(log[14]["tlsError"] == -42 && log[14]["queued"] == 12);
}
