#define VIBERING_WS175C
#define VIBERING_VERSION "2.5.0"
#include "ota_cache.h"
#include <cassert>
#include <string>

using namespace ota::logic;
using ota::Error;

struct Storage {
    std::string data = std::string(kMaxFirmwareSize, '\xff');
    std::string meta = std::string(4096, '\xff');
    std::string hashed;
    const std::string& expected;
    int error = 0;
    bool failWrite = false;
    explicit Storage(const std::string& bytes) : expected(bytes) {}
    bool metadata(size_t pos, void* dst, size_t n) {
        assert(pos + n <= meta.size());
        memcpy(dst, meta.data() + pos, n);
        return true;
    }
    bool publish(size_t pos, const void* src, size_t n) {
        assert(pos + n <= meta.size() && meta.substr(pos, n) == std::string(n, '\xff'));
        meta.replace(pos, n, static_cast<const char*>(src), n);
        return true;
    }
    bool reset() { meta.assign(4096, '\xff'); return true; }
    bool read(size_t pos, void* dst, size_t n) {
        assert(pos + n <= data.size());
        memcpy(dst, data.data()+pos, n);
        return true;
    }
    bool erase(size_t pos, size_t n) {
        assert(pos % 4096 == 0 && n == 4096 && pos + n <= data.size());
        data.replace(pos, n, n, '\xff');
        return true;
    }
    bool write(size_t pos, const char* src, size_t n) {
        if (failWrite) { error = 99; return false; }
        assert(data.substr(pos, n) == std::string(n, '\xff'));
        data.replace(pos, n, src, n);
        return true;
    }
    uint32_t checksum(uint32_t crc, const char* bytes, size_t n) {
        while (n--) crc = 31 * crc + uint8_t(*bytes++);
        return crc;
    }
    bool hash(const char* bytes, size_t n) { hashed.append(bytes, n); return true; }
    bool matches(const char*) { return hashed == expected; }
};

struct App {
    Storage& storage;
    std::string data;
    bool switched = false;
    explicit App(Storage& flash) : storage(flash) {}
    Result write(const char* bytes, size_t n) {
        assert(storage.hashed == storage.expected);
        data.append(bytes, n);
        return {};
    }
    Result finish() { assert(data == storage.expected); switched = true; return {}; }
};

using Cache = StagedImage<Storage, App>;
using Stream = Download<Cache>;

static void interrupted(uint32_t size, uint32_t cut) {
    Manifest m{};
    strcpy(m.version, "2.5.1");
    m.size = size;
    std::string bytes(size, 'd');
    const std::string marker = "VIBERING_TARGET:waveshare-175c:2.5.1:END";
    bytes.replace(65530, marker.size(), marker);
    bytes[0] = char(0xe9);
    char buf[2039];
    Storage flash(bytes);
    App app(flash);
    {
        Cache cache(m, flash, app, buf, sizeof(buf));
        Stream tx(m, cache);
        assert(cache.restore(tx.target, tx.written).error == Error::None);
        assert(tx.append(bytes.data(), cut).error == Error::None);
        assert(app.data.empty() && !app.switched);
    }
    {
        Cache cache(m, flash, app, buf, sizeof(buf));
        Stream tx(m, cache);
        assert(cache.restore(tx.target, tx.written).error == Error::None);
        assert(tx.written == ((cut == size ? cut-1 : cut) / 65536)*65536);
        char request[512];
        const int n = tx.request(request, sizeof(request), "example.invalid", "2.5.0");
        assert(n > 0 && size_t(n) < sizeof(request));
        assert(std::string(request).find("Range: bytes=" + std::to_string(tx.written) + "-\r\n")
               != std::string::npos);
        assert(tx.append(bytes.data()+tx.written, size-tx.written).error == Error::None);
        assert(tx.target.valid() && app.data.empty());
        assert(cache.finish().error == Error::None && app.switched);
    }
    // A reset while installing can use the complete verified cache.
    flash.hashed.clear();
    App second(flash);
    Cache restored(m, flash, second, buf, sizeof(buf));
    Stream replay(m, restored);
    assert(restored.restore(replay.target, replay.written).error == Error::None);
    assert(replay.written == size && restored.finish(true).error == Error::None && second.switched);
    flash.data[123] ^= 1;
    Cache damaged(m, flash, second, buf, sizeof(buf));
    Stream restart(m, damaged);
    assert(damaged.restore(restart.target, restart.written).error == Error::None);
    assert(!restart.written && !restart.target.valid());
}

int main() {
    interrupted(2914768, 1572979);
    interrupted(150001, 65536);
    interrupted(kMaxFirmwareSize, kMaxFirmwareSize);
    Manifest m{};
    strcpy(m.version, "2.5.1");
    std::string bytes(140000, 'x');
    const std::string marker = "VIBERING_TARGET:waveshare-175c:2.5.1:END";
    bytes.replace(42, marker.size(), marker);
    m.size = bytes.size();
    Storage flash(bytes);
    App app(flash);
    char buf[1024];
    Cache cache(m, flash, app, buf, sizeof(buf));
    Stream tx(m, cache);
    assert(cache.restore(tx.target, tx.written).error == Error::None);
    assert(tx.append(bytes.data(), 70000).error == Error::None);
    m.sha256[0] = 'a';
    Cache changed(m, flash, app, buf, sizeof(buf));
    Stream next(m, changed);
    assert(changed.restore(next.target, next.written).error == Error::None && !next.written);
    flash.failWrite = true;
    assert(next.append(bytes.data(), 1).error == Error::Cache && !next.written);
    flash.failWrite = false;
    assert(next.append(bytes.data(), bytes.size()).error == Error::None);
    flash.data[m.size - 1] ^= 1;
    assert(changed.finish().error == Error::Digest && app.data.empty() && !app.switched);
    // Torn metadata must never cause an append over a programmed entry.
    Cache clean(m, flash, app, buf, sizeof(buf));
    Stream fresh(m, clean);
    assert(clean.restore(fresh.target, fresh.written).error == Error::None && !fresh.written);
    assert(fresh.append(bytes.data(), 65536).error == Error::None);
    const auto end = flash.meta.find_last_not_of('\xff');
    assert(end != std::string::npos);
    flash.meta[end] = '\xff';
    Cache torn(m, flash, app, buf, sizeof(buf));
    Stream after(m, torn);
    assert(torn.restore(after.target, after.written).error == Error::None && !after.written);
    assert(after.append(bytes.data(), 65536).error == Error::None);
}
