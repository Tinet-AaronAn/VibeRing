#include "ota.h"
#include "ota_download.h"
#include "zenava_auth.h"
#ifdef VIBERING_WS175C
#include "ota_cache.h"
#include "extended_storage.h"
#include <esp_rom_crc.h>
#endif

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>
#include <esp_timer.h>
#include <http_parser.h>
#include <mbedtls/sha256.h>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

namespace ota {
const char* errorName(Error error) {
    static const char* const names[] = {
        "none", "offline", "memory", "tls", "request", "http", "protocol", "manifest", "range",
        "timeout", "deadline", "disconnect", "size", "target", "digest", "partition",
        "flash-begin", "flash-write", "flash-end", "boot-slot", "cache"
    };
    static_assert(sizeof(names)/sizeof(*names) == size_t(Error::Cache)+1, "missing OTA error");
    return size_t(error) < sizeof(names)/sizeof(*names) ? names[size_t(error)] : "unknown";
}

namespace {
using namespace logic;

Flow flow;
Manifest manifest;  // network task only; pin the offered image through confirmation
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

// Only short state transitions are locked. Never hold this across TLS or flash I/O.
struct Guard {
    Guard() { portENTER_CRITICAL(&mux); }
    ~Guard() { portEXIT_CRITICAL(&mux); }
};

int64_t nowMs() { return esp_timer_get_time() / 1000; }

void fail(Result result) {
    Guard guard;
    flow.onFail(result.http, result.error, result.code);
}

bool retry(Budget& budget, Result reason) {
    const uint32_t wait = budget.retryDelay(reason, nowMs());
    if (!wait) return false;
    {
        Guard guard;
        flow.report(reason, budget.retries);
    }
    delay(wait);
    // transport disables auto reconnect and this is its network task.
    // Rejoin only the current STA profile, never rotate saved networks here.
    if (WiFi.status() != WL_CONNECTED) {
        WiFi.reconnect();
        const int64_t stop = nowMs() + 10000;
        while (WiFi.status() != WL_CONNECTED && nowMs() < stop && nowMs() < budget.deadline)
            delay(100);
    }
    return true;
}

struct ManifestExchange {
    char body[2048];
    char chunk[512];
    size_t used = 0;
    bool complete = false;

    Result fetch(const Budget& budget) {
        used = 0;
        complete = false;
        if (nowMs() >= budget.deadline) return {Error::Deadline};
        if (WiFi.status() != WL_CONNECTED) return {Error::Offline};
        const int n = snprintf(chunk, sizeof(chunk),
            "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n"
            "Accept: application/json\r\nX-VibeRing-Version: %s\r\n\r\n",
            kManifestPath, zenava::host(), VIBERING_VERSION);
        WiFiClientSecure tls;
        if (!zenava::connectTls(tls)) return {Error::Tls};
        if (n <= 0 || size_t(n) >= sizeof(chunk) ||
            tls.write(reinterpret_cast<const uint8_t*>(chunk), n) != size_t(n)) return {Error::Request};

        http_parser parser{};
        http_parser_init(&parser, HTTP_RESPONSE);
        parser.data = this;
        http_parser_settings settings{};
        settings.on_body = [](http_parser* p, const char* bytes, size_t len) -> int {
            auto& x = *static_cast<ManifestExchange*>(p->data);
            if (len >= sizeof(x.body) - x.used) return 1;
            memcpy(x.body + x.used, bytes, len);
            x.used += len;
            return 0;
        };
        settings.on_message_complete = [](http_parser* p) -> int {
            static_cast<ManifestExchange*>(p->data)->complete = true;
            http_parser_pause(p, 1);
            return 0;
        };

        const int64_t limit = nowMs() + 15000;
        size_t total = 0;
        while (!complete && nowMs() < limit && nowMs() < budget.deadline) {
            const int r = tls.read(reinterpret_cast<uint8_t*>(chunk), sizeof(chunk));
            if (r <= 0) {
                if (!tls.connected()) {
                    http_parser_execute(&parser, &settings, nullptr, 0);
                    if (!complete) return {Error::Disconnected, int(parser.status_code)};
                    break;
                }
                delay(2);
                continue;
            }
            total += size_t(r);
            if (total > 8192) return {Error::Manifest, int(parser.status_code)};
            http_parser_execute(&parser, &settings, chunk, size_t(r));
            if (!complete && HTTP_PARSER_ERRNO(&parser) != HPE_OK)
                return {Error::Protocol, int(parser.status_code), HTTP_PARSER_ERRNO(&parser)};
        }
        body[used] = 0;
        if (!complete) return {nowMs() >= budget.deadline ? Error::Deadline : Error::Timeout};
        if (parser.status_code != 200) return {Error::Http, int(parser.status_code)};
        if (!parseManifest(body, used, manifest)) return {Error::Manifest, 200};
        return {Error::None, 200};
    }
};

struct Digest {
    mbedtls_sha256_context sha{};
    int error = 0;
    Digest() {
        mbedtls_sha256_init(&sha);
        error = mbedtls_sha256_starts_ret(&sha, 0);
    }
    ~Digest() { mbedtls_sha256_free(&sha); }
    bool hash(const char* bytes, size_t len) {
        if (!error)
            error = mbedtls_sha256_update_ret(&sha, reinterpret_cast<const unsigned char*>(bytes), len);
        return !error;
    }
    bool matches(const char* expected) {
        unsigned char digest[32];
        if (error || mbedtls_sha256_finish_ret(&sha, digest)) return false;
        char actualHex[kSha256HexSize];
        static constexpr char hex[] = "0123456789abcdef";
        for (int i = 0; i < 32; ++i) {
            actualHex[i * 2] = hex[digest[i] >> 4];
            actualHex[i * 2 + 1] = hex[digest[i] & 0x0f];
        }
        actualHex[64] = 0;
        return equalSha256(actualHex, expected);
    }
};

struct FlashSink : Digest {
    const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
    esp_ota_handle_t handle = 0;
    const Manifest& image;
    bool handleOpen = false;

    explicit FlashSink(const Manifest& offered) : image(offered) {}
    ~FlashSink() {
        if (handleOpen) esp_ota_abort(handle);
    }

    Result write(const char* bytes, size_t len) {
        if (!handleOpen) {
            if (!next || !image.size || image.size > next->size) return {Error::Partition};
            if (uint8_t(bytes[0]) != 0xe9) return {Error::Target};
            // Delay erase until valid headers and data, and erase only the
            // sectors actually touched. Never reopen this handle on retry.
            const int rc = esp_ota_begin(next, OTA_WITH_SEQUENTIAL_WRITES, &handle);
            if (rc != ESP_OK) return {Error::FlashBegin, 0, rc};
            handleOpen = true;
        }
        const int rc = esp_ota_write(handle, bytes, len);
        if (rc != ESP_OK) return {Error::FlashWrite, 0, rc};
        if (!hash(bytes, len)) return {Error::Digest, 0, error};
        return {};
    }

    Result finish() {
        if (!matches(image.sha256)) return {Error::Digest, 0, error};
        handleOpen = false;
        const int end = esp_ota_end(handle);
        if (end != ESP_OK) return {Error::FlashEnd, 0, end};
        const int rc = esp_ota_set_boot_partition(next);
        if (rc != ESP_OK) return {Error::BootSlot, 0, rc};
        return {};
    }
};

#ifdef VIBERING_WS175C
struct CacheFlash : Digest {
    const esp_partition_t* image = wsstore::partition(wsstore::Region::Ota);
    const esp_partition_t* journal = wsstore::partition(wsstore::Region::Diagnostics);
    static constexpr uint32_t base = 0xf0000; // reserved tail, outside diagnostic ring
    bool success(int rc) {
        if (rc != ESP_OK) error = rc;
        return rc == ESP_OK;
    }
    bool metadata(uint32_t pos, void* data, size_t n) {
        return success(esp_partition_read(journal, base + pos, data, n));
    }
    bool publish(uint32_t pos, const void* data, size_t n) {
        return success(esp_partition_write(journal, base + pos, data, n));
    }
    bool reset() { return success(esp_partition_erase_range(journal, base, 4096)); }
    bool erase(uint32_t pos, size_t n) { return success(esp_partition_erase_range(image, pos, n)); }
    bool read(uint32_t pos, void* data, size_t n) {
        return success(esp_partition_read(image, pos, data, n));
    }
    bool write(uint32_t pos, const void* data, size_t n) {
        return success(esp_partition_write(image, pos, data, n));
    }
    uint32_t checksum(uint32_t crc, const char* bytes, size_t n) {
        return esp_rom_crc32_le(crc, reinterpret_cast<const uint8_t*>(bytes), n);
    }
};
#endif

template<class Transfer>
struct Response {
    Transfer& transfer;
    RangeHeaders headers;
    Result result;
    bool complete = false;
    int64_t started = nowMs();
    uint32_t initial;

    explicit Response(Transfer& t) : transfer(t), initial(t.written) {}

    Result receive(char* chunk, size_t capacity, const Budget& budget) {
        if (nowMs() >= budget.deadline) return {Error::Deadline};
        if (WiFi.status() != WL_CONNECTED) return {Error::Offline};
        const int n = transfer.request(chunk, capacity, zenava::host(), VIBERING_VERSION);
        WiFiClientSecure tls;
        if (!zenava::connectTls(tls)) return {Error::Tls};
        if (n <= 0 || size_t(n) >= capacity ||
            tls.write(reinterpret_cast<const uint8_t*>(chunk), n) != size_t(n)) return {Error::Request};

        http_parser parser{};
        http_parser_init(&parser, HTTP_RESPONSE);
        parser.data = this;
        http_parser_settings settings{};
        settings.on_header_field = [](http_parser* p, const char* b, size_t n) -> int {
            return !static_cast<Response*>(p->data)->headers.field(b, n);
        };
        settings.on_header_value = [](http_parser* p, const char* b, size_t n) -> int {
            return !static_cast<Response*>(p->data)->headers.value(b, n);
        };
        settings.on_headers_complete = [](http_parser* p) -> int {
            auto& s = *static_cast<Response*>(p->data);
            s.result = s.transfer.validate(s.headers, p->status_code);
            if (s.result.error != Error::None) return -1;
            Guard guard;
            flow.report(s.result, flow.retries);
            return 0;
        };
        settings.on_body = [](http_parser* p, const char* bytes, size_t len) -> int {
            auto& s = *static_cast<Response*>(p->data);
            s.result = s.transfer.append(bytes, len);
            s.result.http = p->status_code;
            if (s.result.error != Error::None) return 1;
            const int64_t elapsed = nowMs() - s.started;
            const uint32_t speed = elapsed > 0 ?
                uint64_t(s.transfer.written - s.initial) * 1000 / elapsed : 0;
            Guard guard;
            flow.onProgress(s.transfer.written, s.transfer.image.size);
            flow.bytesPerSecond = speed;
            return 0;
        };
        settings.on_message_complete = [](http_parser* p) -> int {
            static_cast<Response*>(p->data)->complete = true;
            http_parser_pause(p, 1);
            return 0;
        };

        int64_t lastRead = nowMs();
        while (!complete) {
            if (nowMs() >= budget.deadline) return {Error::Deadline, result.http};
            const int r = tls.read(reinterpret_cast<uint8_t*>(chunk), capacity);
            if (r <= 0) {
                if (WiFi.status() != WL_CONNECTED) return {Error::Offline, result.http};
                if (!tls.connected()) {
                    http_parser_execute(&parser, &settings, nullptr, 0);
                    if (!complete) return {Error::Disconnected, result.http};
                    break;
                }
                if (nowMs() - lastRead >= 25000) return {Error::Timeout, result.http};
                delay(2);
                continue;
            }
            lastRead = nowMs();
            http_parser_execute(&parser, &settings, chunk, size_t(r));
            if (result.error != Error::None) return result;
            if (!complete && HTTP_PARSER_ERRNO(&parser) != HPE_OK)
                return {Error::Protocol, int(parser.status_code), HTTP_PARSER_ERRNO(&parser)};
        }
        return result;
    }
};

template<class Sink>
Result receive(Download<Sink>& download, char* chunk, Budget& budget) {
    using Transfer = Download<Sink>;
    return download.run([&](Transfer& t) {
        return Response<Transfer>(t).receive(chunk, 2048, budget);
    }, [&](Result error) { return retry(budget, error); });
}

Result install(char* chunk, Budget& budget) {
    FlashSink sink(manifest);
#ifdef VIBERING_WS175C
    if (wsstore::available()) {
        CacheFlash flash;
        StagedImage<CacheFlash, FlashSink> cache(manifest, flash, sink, chunk, 2048);
        Download<decltype(cache)> download(manifest, cache);
        const Result restored = cache.restore(download.target, download.written);
        if (restored.error != Error::None) return restored;
        {
            Guard guard;
            flow.onProgress(download.written, manifest.size);
        }
        if (download.written == manifest.size) return cache.finish(true);
        return receive(download, chunk, budget);
    }
#endif
    Download<FlashSink> download(manifest, sink);
    return receive(download, chunk, budget);
}

}  // namespace

void begin() {
    // Confirm the newly booted OTA image so bootloader rollback is cancelled.
    // NVS (Wi-Fi profiles, USB key, UI options, encrypted credentials) is untouched.
    esp_ota_mark_app_valid_cancel_rollback();
    flow = Flow{};
}

Status status() {
    Guard guard;
    return flow;
}

bool requestCheck() {
    Guard guard;
    return flow.requestCheck();
}

bool requestInstall() {
    Guard guard;
    return flow.requestInstall();
}

bool pending() {
    Guard guard;
    return flow.pending();
}

void offline() {
    Guard guard;
    flow.offline();
}

void tick() {
    bool check;
    Budget budget(nowMs());
    {
        Guard guard;
        if (!flow.pending()) return;
        check = flow.shouldCheck();
        flow.start();
    }
    if (check) {
        std::unique_ptr<ManifestExchange> exchange(new (std::nothrow) ManifestExchange());
        if (!exchange) return fail({Error::Memory});
        Result result;
        do {
            result = exchange->fetch(budget);
        } while (retry(budget, result));
        if (result.error != Error::None) return fail(result);
        Guard guard;
        flow.report(result, budget.retries);
        if (!flow.onManifest(VIBERING_VERSION, manifest)) return;
    }

    budget.download(nowMs(), manifest.size);
    {
        Guard guard;
        flow.report({}, budget.retries);
    }
    std::unique_ptr<char[]> chunk(new (std::nothrow) char[2048]);
    if (!chunk) return fail({Error::Memory});
    const Result result = install(chunk.get(), budget);
    if (result.error != Error::None) return fail(result);

    {
        Guard guard;
        flow.report(result, budget.retries);
        flow.onComplete();
    }
    delay(150);
    ESP.restart();
}

}  // namespace ota
