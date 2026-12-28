#pragma once

#include <stdint.h>
#ifdef ESP_PLATFORM
#include <esp_partition.h>
#endif

namespace wsstore {
enum class Region : uint8_t { Ota, Voice, History, Resources, Diagnostics, Count };

struct Layout {
    const char* label;
    uint32_t address, size;
    uint8_t subtype;
};
constexpr Layout layout[] = {
    {"ota_cache",   0x1000000, 0x600000, 0x40},
    {"voice_cache", 0x1600000, 0x400000, 0x41},
    {"history",     0x1a00000, 0x300000, 0x42},
    {"resources",   0x1d00000, 0x200000, 0x43},
    {"diagnostics", 0x1f00000, 0x100000, 0x44}
};

// IDF 4.4.7 has 4-byte addressing for these two NOR families. Do not
// assume a 32 MiB image header implies a compatible chip or partition map.
inline bool supported(uint32_t id, uint32_t physical, uint32_t configured) {
    return physical == 0x2000000 && configured == physical &&
           (id == 0xc84019 || id == 0xef4019);
}

#ifdef ESP_PLATFORM
void begin();
const esp_partition_t* partition(Region region);
bool available();
#endif
}  // namespace wsstore
