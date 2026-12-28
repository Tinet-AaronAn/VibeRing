#pragma once

#include "photo.h"

namespace wake_dial {
// Fixed alpha masks only: the watch never parses font files or executes
// theme code. 11 digit/colon cells and one icon fit in a single USB line.
constexpr unsigned height = 32, cell = 20, width = 140;
constexpr unsigned bytes = (11 * cell + height) * height / 4;
constexpr unsigned offset = 0x70000, sector = 4096;
constexpr uint32_t magic = 0x31445756;  // VWD1
static_assert(photo::payloadSize <= offset && offset % sector == 0 &&
              offset + sector <= photo::slotSize, "dial overlaps photo resources");

struct Pack {
    uint32_t marker, crc;
    uint8_t masks[bytes];
    bool valid() const { return marker == magic && crc == photo::crc32(masks, bytes); }

    // Same UTC+8 convention as the daily page. A missing clock must not
    // look like midnight. Render into a separate row, never into the photo.
    bool row(uint32_t utc, unsigned y, uint16_t (&out)[width]) const {
        if (utc < 1704067200 || y >= height) return false;
        const unsigned h = (utc / 3600 + 8) % 24, m = utc / 60 % 60;
        const unsigned symbols[] = {h / 10, h % 10, 10, m / 10, m % 10};
        for (unsigned x = 0; x < width; ++x) {
            if (x < height) out[x] = pixel(11 * cell * height + y * height + x);
            else if (x < 40) out[x] = 0;
            else out[x] = pixel((symbols[(x - 40) / cell] * height + y) * cell + (x - 40) % cell);
        }
        return true;
    }
private:
    uint16_t pixel(unsigned i) const {
        constexpr uint16_t gray[] = {0, 0x52aa, 0xad55, 0xffff};
        return gray[(masks[i / 4] >> (2 * (i % 4))) & 3];
    }
};
static_assert(sizeof(Pack) == 8 + bytes && sizeof(Pack) <= sector, "dial format");

template<class Flash>
bool save(Flash& flash, const Pack& pack) {
    if (!pack.valid() || !flash.erase(offset, sector)) return false;
    const auto* data = reinterpret_cast<const uint8_t*>(&pack);
    return flash.write(offset + 4, data + 4, sizeof(pack) - 4) &&
           flash.write(offset, data, 4);
}

#ifdef VIBERING_WS175C
const Pack* current();
bool set(const char* encoded, size_t n, uint32_t crc);
bool clear();
#endif
}  // namespace wake_dial
