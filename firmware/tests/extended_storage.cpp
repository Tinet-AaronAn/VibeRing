#define VIBERING_WS175C
#define WSSTORE_HOST_TEST
#include "extended_storage.h"
#include <cassert>
#include <cstring>

constexpr int ESP_OK = 0, ESP_PARTITION_TYPE_DATA = 1;
using esp_partition_subtype_t = unsigned;
int chip;
int* esp_flash_default_chip = &chip;
struct esp_partition_t {
    bool encrypted;
    int* flash_chip;
    uint32_t address, size;
};
static esp_partition_t parts[5];
static unsigned count;
static bool alias, ioError, encrypted;
static uint32_t configured, physical = 0x2000000;
bool esp_flash_encryption_enabled() { return encrypted; }
int esp_flash_read_id(void*, uint32_t* id) { *id = 0xc84019; return ESP_OK; }
int esp_flash_get_physical_size(void*, uint32_t* n) { *n = physical; return ESP_OK; }
int esp_flash_get_size(void*, uint32_t* n) { *n = configured; return ESP_OK; }
const esp_partition_t* esp_partition_find_first(int type, unsigned sub, const char* label) {
    assert(type == ESP_PARTITION_TYPE_DATA && sub >= 0x40 && sub <= 0x44);
    const unsigned i = sub - 0x40;
    assert(!strcmp(label, wsstore::layout[i].label));
    return i < count ? &parts[i] : nullptr;
}
int esp_flash_read(void*, uint8_t* data, unsigned address, size_t n) {
    assert(address == 0x8000 && n >= 2);
    memset(data, 0, n);
    data[0] = 0xaa;
    data[1] = 0x50;
    return ESP_OK;
}
int esp_partition_read(const esp_partition_t* part, unsigned address, uint8_t* data, size_t n) {
    assert(part == parts && address == 0x8000);
    if (ioError) return -1;
    if (alias) return esp_flash_read(nullptr, data, address, n);
    memset(data, 0xff, n);
    return ESP_OK;
}
#include "../src/extended_storage.cpp"

static void check(bool expected) {
    wsstore::begin();
    assert(wsstore::available() == expected);
    for (unsigned i = 0; i < 5; ++i)
        assert(wsstore::partition(wsstore::Region(i)) == (expected ? &parts[i] : nullptr));
}

int main() {
    configured = 0x1000000;
    check(false);
    configured = physical;
    for (; count < 5; ++count) {
        check(false);
        const auto& l = wsstore::layout[count];
        parts[count] = {false, &chip, l.address, l.size};
    }
    check(true);
    alias = true;
    check(false);
    alias = false;
    ioError = true;
    check(false);
    ioError = false;
    encrypted = true;
    check(false);
    encrypted = false;
    parts[3].address -= 4096;
    check(false);
}
