#include "wake_dial.h"
#include <cassert>

using namespace wake_dial;

struct Flash {
    Pack saved{};
    bool torn = false;
    bool erase(unsigned pos, unsigned n) {
        assert(pos == offset && n == sector);
        memset(&saved, 0xff, sizeof(saved));
        return true;
    }
    bool write(unsigned pos, const void* src, size_t n) {
        assert(pos >= offset && pos - offset + n <= sizeof(saved));
        if (torn && pos == offset) return false;
        memcpy(reinterpret_cast<uint8_t*>(&saved) + pos - offset, src, n);
        return true;
    }
};

int main() {
    static_assert(bytes == 2016, "USB mask size");
    Flash flash;
    Pack p{};
    p.marker = magic;
    // 2024-01-01 00:00 UTC -> 08:00; light up 8, colon, and icon.
    memset(p.masks + 8 * 160, 0xff, 160);
    memset(p.masks + 10 * 160, 0xff, 160 + 256);
    p.crc = photo::crc32(p.masks, bytes);
    assert(save(flash, p) && flash.saved.valid());
    uint16_t line[width];
    assert(!p.row(0, 0, line) && !p.row(1704067200, 32, line));
    for (unsigned y = 0; y < height; ++y) {
        assert(p.row(1704067200, y, line));
        for (unsigned x = 0; x < width; ++x)
            assert(line[x] == (x < 32 || (x >= 60 && x < 100) ? 0xffff : 0));
    }
    flash.torn = true;
    assert(!save(flash, p) && !flash.saved.valid());
    p.masks[0] ^= 1;
    assert(!p.valid() && !save(flash, p));
}
