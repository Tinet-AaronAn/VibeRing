#include "extended_storage.h"
#ifndef WSSTORE_HOST_TEST
#include <esp_flash.h>
#include <esp_flash_encrypt.h>
#endif
#include <string.h>

namespace wsstore {
namespace {
const esp_partition_t* parts[unsigned(Region::Count)]{};
bool enabled = false;
}

void begin() {
    enabled = false;
#ifdef VIBERING_WS175C
    uint32_t id, physical, configured;
    if (esp_flash_encryption_enabled() ||
        esp_flash_read_id(nullptr, &id) != ESP_OK ||
        esp_flash_get_physical_size(nullptr, &physical) != ESP_OK ||
        esp_flash_get_size(nullptr, &configured) != ESP_OK ||
        !supported(id, physical, configured)) return;
    for (unsigned i = 0; i < unsigned(Region::Count); ++i) {
        const auto& entry = layout[i];
        const auto* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
            esp_partition_subtype_t(entry.subtype), entry.label);
        if (!p || p->encrypted || p->flash_chip != esp_flash_default_chip ||
            p->address != entry.address || p->size != entry.size) return;
        parts[i] = p;
    }
    // A driver silently truncating 4-byte addresses would redirect the first
    // OTA cache erase to the bootloader. Probe read-only before *any* writer
    // runs, using the low partition table as a known non-blank reference.
    uint8_t low[64], high[64];
    if (esp_flash_read(nullptr, low, 0x8000, sizeof(low)) != ESP_OK ||
        low[0] != 0xaa || low[1] != 0x50 ||
        esp_partition_read(parts[unsigned(Region::Ota)], 0x8000, high, sizeof(high)) != ESP_OK ||
        !memcmp(low, high, sizeof(low))) return;
    enabled = true;
#endif
}

const esp_partition_t* partition(Region region) {
    return enabled && region < Region::Count ? parts[unsigned(region)] : nullptr;
}
bool available() { return enabled; }
}  // namespace wsstore
