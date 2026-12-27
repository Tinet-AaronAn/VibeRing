#include "ota.h"
#include "ota_logic.h"
#include "ota_target.h"
#include "zenava_auth.h"

#include <Arduino.h>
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

void fail(int http) {
    Guard guard;
    flow.onFail(http);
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
    const Manifest& image;
    ImageTarget target;
    uint32_t written = 0;
    int http = 0;
    bool complete = false;
    bool failed = false;
    bool handleOpen = false;

    explicit FirmwareStream(const Manifest& offered) : image(offered), target(offered.version) {
        mbedtls_sha256_init(&sha);
    }
    ~FirmwareStream() {
        mbedtls_sha256_free(&sha);
        if (handleOpen) esp_ota_abort(handle);
    }

    bool downloadAndFlash() {
        const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
        if (!next || image.size == 0 || image.size > next->size) return false;

        if (esp_ota_begin(next, image.size, &handle) != ESP_OK) return false;
        handleOpen = true;
        if (mbedtls_sha256_starts_ret(&sha, 0) != 0) return false;

        const int n = snprintf(chunk, sizeof(chunk),
            "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n"
            "Accept: application/octet-stream\r\nX-VibeRing-Version: %s\r\n\r\n",
            image.path, zenava::host(), VIBERING_VERSION);
        WiFiClientSecure tls;
        if (n <= 0 || size_t(n) >= sizeof(chunk) || !zenava::connectTls(tls)) return false;
        if (tls.write(reinterpret_cast<const uint8_t*>(chunk), n) != size_t(n)) return false;

        http_parser parser{};
        http_parser_init(&parser, HTTP_RESPONSE);
        parser.data = this;
        http_parser_settings settings{};
        settings.on_headers_complete = [](http_parser* p) -> int {
            auto& s = *static_cast<FirmwareStream*>(p->data);
            s.http = p->status_code;
            if (p->status_code != 200) {
                s.failed = true;
                return 1;
            }
            return 0;
        };
        settings.on_body = [](http_parser* p, const char* bytes, size_t len) -> int {
            auto& s = *static_cast<FirmwareStream*>(p->data);
            if (len > s.image.size - s.written || !s.target.feed(bytes, len)) {
                s.failed = true;
                return 1;
            }
            if (esp_ota_write(s.handle, bytes, len) != ESP_OK ||
                mbedtls_sha256_update_ret(&s.sha, reinterpret_cast<const unsigned char*>(bytes), len) != 0) {
                s.failed = true;
                return 1;
            }
            s.written += uint32_t(len);
            Guard guard;
            flow.onProgress(s.written, s.image.size);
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
        if (failed || !complete || parser.status_code != 200 || written != image.size || !target.valid())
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
        if (!equalSha256(actualHex, image.sha256)) return false;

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
    {
        Guard guard;
        if (!flow.pending()) return;
        check = flow.shouldCheck();
        flow.start();
    }
    if (check) {
        std::unique_ptr<ManifestExchange> exchange(new (std::nothrow) ManifestExchange());
        const int http = exchange ? exchange->fetch() : 0;
        if (http != 200 || !parseManifest(exchange->body, exchange->used, manifest))
            return fail(http);
        Guard guard;
        if (!flow.onManifest(VIBERING_VERSION, manifest)) return;
    }

    std::unique_ptr<FirmwareStream> stream(new (std::nothrow) FirmwareStream(manifest));
    if (!stream || !stream->downloadAndFlash()) return fail(stream ? stream->http : 0);

    {
        Guard guard;
        flow.onComplete();
    }
    delay(150);
    ESP.restart();
}

}  // namespace ota
