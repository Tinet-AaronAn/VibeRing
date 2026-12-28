#ifdef VIBERING_WS175C
#include "cache_record.h"
#include "extended_storage.h"
#include "zenava_auth.h"
#include <esp_heap_caps.h>
#include <esp_mac.h>
#include <esp_system.h>
#include <nvs.h>
#include <atomic>
#include <mutex>
#include <memory>
#include <time.h>

namespace private_cache {
namespace {
std::mutex lock;
// Auth runs on the network task. Invalidate in-flight work without touching
// the loop-owned recorder from that task. Flash mutations recheck under lock.
std::atomic<uint32_t> revision{0};
Key key;
Binding epoch{};
nvs_handle_t nvs;
bool initialized = false, haveEpoch = false, blocked = false;
constexpr char epochName[] = "cache-epoch";

const esp_partition_t* part(Kind kind) {
    return wsstore::partition(kind == Kind::Voice ? wsstore::Region::Voice : wsstore::Region::History);
}

uint32_t clockSeconds() {
    const time_t now = time(nullptr);
    return now >= minClock && uint64_t(now) <= UINT32_MAX ? uint32_t(now) : 0;
}

bool ensureEpoch() {
    if (haveEpoch) return true;
    esp_fill_random(&epoch, sizeof(epoch));
    haveEpoch = nvs_set_blob(nvs, epochName, &epoch, sizeof(epoch)) == ESP_OK && nvs_commit(nvs) == ESP_OK;
    return haveEpoch;
}

// Bound the time spent on erases: invalidate the first sector immediately,
// reuse the remaining ciphertext sectors only when the slot is rewritten.
bool invalidate(Kind kind, uint32_t slot) {
    const auto* p = part(kind);
    uint32_t first;
    const uint32_t offset = slot * slotBytes;
    return p && esp_partition_read(p, offset, &first, sizeof(first)) == ESP_OK &&
        (first == UINT32_MAX || esp_partition_erase_range(p, offset, 4096) == ESP_OK);
}

using Buffer = std::unique_ptr<uint8_t, decltype(&heap_caps_free)>;
Buffer scratch(size_t n) {
    return Buffer(static_cast<uint8_t*>(heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)),
                  heap_caps_free);
}
}  // namespace

uint32_t generation() { return revision.load(); }

void identity(const char* secret) {
    if (!wsstore::available()) return;
    std::lock_guard<std::mutex> guard(lock);
    ++revision;
    if (initialized) nvs_close(nvs);
    initialized = haveEpoch = false;
    mbedtls_platform_zeroize(&epoch, sizeof(epoch));
    key.clear();
    uint8_t mac[6];
    if (!secret || esp_efuse_mac_get_default(mac) != ESP_OK || !key.derive(secret, mac) ||
        nvs_open("watch-net", NVS_READWRITE, &nvs) != ESP_OK) return;
    initialized = true;
    size_t size = sizeof(epoch);
    const auto rc = nvs_get_blob(nvs, epochName, &epoch, &size);
    haveEpoch = rc == ESP_OK && size == sizeof(epoch);
    blocked = !haveEpoch && rc != ESP_ERR_NVS_NOT_FOUND;
}

bool ready() {
    std::lock_guard<std::mutex> guard(lock);
    return initialized && !blocked;
}

void clear() {
    std::lock_guard<std::mutex> guard(lock);
    ++revision;
    if (!initialized) return;
    const auto rc = nvs_erase_key(nvs, epochName);
    blocked = (rc != ESP_OK && rc != ESP_ERR_NVS_NOT_FOUND) || nvs_commit(nvs) != ESP_OK;
    haveEpoch = false;
    mbedtls_platform_zeroize(&epoch, sizeof(epoch));
}

bool remove(Kind kind, uint32_t slot, uint32_t expected) {
    std::lock_guard<std::mutex> guard(lock);
    return expected == generation() && initialized && slot < slots(kind) && invalidate(kind, slot);
}

bool save(Kind kind, uint32_t slot, const void* data, size_t len, uint32_t ttl, uint32_t expected) {
    const uint32_t now = clockSeconds();
    if (!now || !data || !len || len > maxPayload || slot >= slots(kind) || !ttl || ttl > maxTtl) return false;
    std::lock_guard<std::mutex> guard(lock);
    if (expected != generation() || !initialized || blocked || !zenava::mayDisplay() || !ensureEpoch())
        return false;
    auto buffer = scratch(len);
    Header h{magic, uint32_t(kind), slot, uint32_t(len), now, ttl, epoch.id, {}, {}};
    esp_fill_random(h.nonce, sizeof(h.nonce));
    if (!buffer || !key.crypt(true, epoch, h, data, buffer.get())) return false;
    const auto* p = part(kind);
    const uint32_t offset = slot * slotBytes;
    const size_t erase = (sizeof(h) + len + 4095) & ~size_t(4095);
    return esp_partition_erase_range(p, offset, erase) == ESP_OK &&
           esp_partition_write(p, offset + sizeof(h), buffer.get(), len) == ESP_OK &&
           esp_partition_write(p, offset, &h, sizeof(h)) == ESP_OK;
}

size_t load(Kind kind, uint32_t slot, void* data, size_t capacity) {
    std::lock_guard<std::mutex> guard(lock);
    if (!initialized || blocked || !haveEpoch || !data || slot >= slots(kind) || !zenava::mayDisplay())
        return 0;
    const auto* p = part(kind);
    const uint32_t offset = slot * slotBytes;
    Header h{};
    if (esp_partition_read(p, offset, &h, sizeof(h)) != ESP_OK ||
        !readable(h, kind, slot, epoch.id, clockSeconds()) || h.length > capacity) return 0;
    auto buffer = scratch(h.length);
    if (!buffer || esp_partition_read(p, offset + sizeof(h), buffer.get(), h.length) != ESP_OK ||
        !key.crypt(false, epoch, h, buffer.get(), data)) return 0;
    return h.length;
}

void tick() {
    static uint32_t last;
    static unsigned index;
    if (!wsstore::available() || millis() - last < 1000) return;
    last = millis();
    std::lock_guard<std::mutex> guard(lock);
    if (!initialized) return;
    const auto kind = index < slots(Kind::History) ? Kind::History : Kind::Voice;
    const uint32_t slot = kind == Kind::History ? index : index - slots(Kind::History);
    index = (index + 1) % (slots(Kind::History) + slots(Kind::Voice));
    Header h{};
    if (esp_partition_read(part(kind), slot * slotBytes, &h, sizeof(h)) != ESP_OK || h.magic != magic)
        return;
    const uint32_t now = clockSeconds();
    if (!haveEpoch || (now && !readable(h, kind, slot, epoch.id, now))) invalidate(kind, slot);
}
}  // namespace private_cache
#endif
