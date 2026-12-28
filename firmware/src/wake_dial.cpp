#ifdef VIBERING_WS175C
#include "wake_dial.h"
#include "extended_storage.h"
#include <mbedtls/base64.h>
#include <memory>

namespace wake_dial {
namespace {
struct Resource {
    const esp_partition_t* part = wsstore::partition(wsstore::Region::Resources);
    bool erase(uint32_t pos, size_t size) {
        return part && esp_partition_erase_range(part, pos, size) == ESP_OK;
    }
    bool write(uint32_t pos, const void* data, size_t size) {
        return part && esp_partition_write(part, pos, data, size) == ESP_OK;
    }
};
std::unique_ptr<Pack> pack;
}

const Pack* current() {
    Resource flash;
    if (!flash.part || !photo::ready()) return nullptr;
    if (!pack) pack.reset(new (std::nothrow) Pack);
    if (!pack || esp_partition_read(flash.part, offset, pack.get(), sizeof(Pack)) != ESP_OK ||
        !pack->valid()) return nullptr;
    return pack.get();
}

bool set(const char* encoded, size_t n, uint32_t crc) {
    if (!encoded || n != ((bytes + 2) / 3) * 4 || !photo::ready() || photo::uploadActive()) return false;
    if (!pack) pack.reset(new (std::nothrow) Pack);
    size_t written = 0;
    if (!pack || mbedtls_base64_decode(pack->masks, bytes, &written,
        reinterpret_cast<const uint8_t*>(encoded), n) || written != bytes) return false;
    pack->marker = magic;
    pack->crc = crc;
    Resource flash;
    return save(flash, *pack) && current() && pack->crc == crc;
}

bool clear() {
    pack.reset();
    return Resource{}.erase(offset, sector);
}
}  // namespace wake_dial
#endif
