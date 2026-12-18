#include "ota.h"
#include "ota_logic.h"
#include "zenava_auth.h"

#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>
#include <esp_timer.h>
#include <http_parser.h>
#include <mbedtls/sha256.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

#ifndef VIBERING_VERSION
#define VIBERING_VERSION "0.0"
#endif

namespace ota {
namespace {
using namespace logic;

Flow flow;
std::atomic<bool> checkPending{true};
std::atomic<bool> isBusy{false};
std::atomic<uint8_t> pct{0};

int64_t nowMs() { return esp_timer_get_time() / 1000; }

void publish() {
    checkPending.store(flow.shouldCheck());
    isBusy.store(flow.busy());
    pct.store(flow.progress);
}

struct ManifestExchange {
    char body[2048];
    char chunk[512];
    size_t used = 0;
    bool complete = false;

    int fetch() {
        const int n = snprintf(chunk, sizeof(chunk),
            "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n"
            "Accept: application/json\r\nX-VibeRing-Version: %s\r\n\r\n",
            kManifestPath, zenava::host(), VIBERING_VERSION);
        WiFiClientSecure tls;
        if (n <= 0 || size_t(n) >= sizeof(chunk) || !zenava::connectTls(tls)) return 0;
        if (tls.write(reinterpret_cast<const uint8_t*>(chunk), n) != size_t(n)) return 0;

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

        const int64_t limit = nowMs() + 8000;
        size_t total = 0;
        while (!complete && nowMs() < limit) {
            const int r = tls.read(reinterpret_cast<uint8_t*>(chunk), sizeof(chunk));
            if (r <= 0) {
                if (!tls.connected()) {
                    http_parser_execute(&parser, &settings, nullptr, 0);
                    break;
                }
                delay(2);
                continue;
            }
            total += size_t(r);
            if (total > 8192) return 0;
            http_parser_execute(&parser, &settings, chunk, size_t(r));
            if (!complete && HTTP_PARSER_ERRNO(&parser) != HPE_OK) return 0;
        }
        body[used] = 0;
        return complete ? int(parser.status_code) : 0;
    }
};

struct FirmwareStream {
    char chunk[2048];
    esp_ota_handle_t handle = 0;
    mbedtls_sha256_context sha{};
    uint32_t expectedSize = 0;
    uint32_t written = 0;
    bool complete = false;
    bool failed = false;
    bool handleOpen = false;

    FirmwareStream() { mbedtls_sha256_init(&sha); }
    ~FirmwareStream() {
        mbedtls_sha256_free(&sha);
        if (handleOpen) esp_ota_abort(handle);
    }

    bool downloadAndFlash(const Manifest& manifest) {
        const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
        if (!next || manifest.size == 0 || manifest.size > next->size) return false;

        expectedSize = manifest.size;
        if (esp_ota_begin(next, expectedSize, &handle) != ESP_OK) return false;
        handleOpen = true;
        if (mbedtls_sha256_starts_ret(&sha, 0) != 0) return false;

        const int n = snprintf(chunk, sizeof(chunk),
            "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n"
            "Accept: application/octet-stream\r\nX-VibeRing-Version: %s\r\n\r\n",
            manifest.path, zenava::host(), VIBERING_VERSION);
        WiFiClientSecure tls;
        if (n <= 0 || size_t(n) >= sizeof(chunk) || !zenava::connectTls(tls)) return false;
        if (tls.write(reinterpret_cast<const uint8_t*>(chunk), n) != size_t(n)) return false;

        http_parser parser{};
        http_parser_init(&parser, HTTP_RESPONSE);
        parser.data = this;
        http_parser_settings settings{};
        settings.on_headers_complete = [](http_parser* p) -> int {
            auto& s = *static_cast<FirmwareStream*>(p->data);
            if (p->status_code != 200) {
                s.failed = true;
                return 1;
            }
            return 0;
        };
        settings.on_body = [](http_parser* p, const char* bytes, size_t len) -> int {
            auto& s = *static_cast<FirmwareStream*>(p->data);
            if (len > s.expectedSize - s.written) {
                s.failed = true;
                return 1;
            }
            if (esp_ota_write(s.handle, bytes, len) != ESP_OK ||
                mbedtls_sha256_update_ret(&s.sha, reinterpret_cast<const unsigned char*>(bytes), len) != 0) {
                s.failed = true;
                return 1;
            }
            s.written += uint32_t(len);
            flow.onProgress(s.written, s.expectedSize);
            pct.store(flow.progress);
            return 0;
        };
        settings.on_message_complete = [](http_parser* p) -> int {
            static_cast<FirmwareStream*>(p->data)->complete = true;
            http_parser_pause(p, 1);
            return 0;
        };

        // Allow up to 180s for a full firmware download over 2.4 GHz Wi-Fi,
        // and abort if no bytes arrive for 15s.
        const int64_t deadline = nowMs() + 180000;
        int64_t lastRead = nowMs();
        while (!complete && !failed && nowMs() < deadline) {
            const int r = tls.read(reinterpret_cast<uint8_t*>(chunk), sizeof(chunk));
            if (r <= 0) {
                if (!tls.connected()) {
                    http_parser_execute(&parser, &settings, nullptr, 0);
                    break;
                }
                if (nowMs() - lastRead > 15000) {
                    failed = true;
                    break;
                }
                delay(2);
                continue;
            }
            lastRead = nowMs();
            http_parser_execute(&parser, &settings, chunk, size_t(r));
            if (!complete && HTTP_PARSER_ERRNO(&parser) != HPE_OK) {
                failed = true;
                break;
            }
        }
        if (failed || !complete || parser.status_code != 200 || written != expectedSize)
            return false;

        unsigned char digest[32];
        if (mbedtls_sha256_finish_ret(&sha, digest) != 0) return false;
        char actualHex[kSha256HexSize];
        static constexpr char kHex[] = "0123456789abcdef";
        for (int i = 0; i < 32; ++i) {
            actualHex[i * 2] = kHex[digest[i] >> 4];
            actualHex[i * 2 + 1] = kHex[digest[i] & 0x0f];
        }
        actualHex[64] = 0;
        if (!equalSha256(actualHex, manifest.sha256)) return false;

        handleOpen = false;
        if (esp_ota_end(handle) != ESP_OK) return false;
        return esp_ota_set_boot_partition(next) == ESP_OK;
    }
};

}  // namespace

void begin() {
    // Confirm the newly booted OTA image so bootloader rollback is cancelled.
    // NVS (Wi-Fi profiles, USB key, UI options, encrypted credentials) is untouched.
    esp_ota_mark_app_valid_cancel_rollback();
    flow = Flow{};
    publish();
}

void tick() {
    if (!flow.shouldCheck()) return;
    flow.startCheck();
    publish();

    std::unique_ptr<ManifestExchange> exchange(new (std::nothrow) ManifestExchange());
    std::unique_ptr<Manifest> manifest(new (std::nothrow) Manifest());
    if (!exchange || !manifest || exchange->fetch() != 200 ||
        !parseManifest(exchange->body, exchange->used, *manifest)) {
        flow.onFail();
        publish();
        return;
    }
    exchange.reset();

    if (!flow.onManifest(VIBERING_VERSION, *manifest)) {
        publish();
        return;
    }
    publish();

    std::unique_ptr<FirmwareStream> stream(new (std::nothrow) FirmwareStream());
    if (!stream || !stream->downloadAndFlash(*manifest)) {
        flow.onFail();
        publish();
        return;
    }

    flow.onComplete();
    publish();
    delay(150);
    ESP.restart();
}

bool pending() { return checkPending.load(); }
bool busy() { return isBusy.load(); }
uint8_t progress() { return pct.load(); }

}  // namespace ota
