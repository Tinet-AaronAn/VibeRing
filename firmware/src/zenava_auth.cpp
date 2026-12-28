#include "zenava_auth.h"
#include "board_identity.h"
#include "zenava_auth_logic.h"
#include "zenava_ca.h"
#include "zenava_storage.h"
#ifdef VIBERING_WS175C
#include "private_cache.h"
#endif

#include <ArduinoJson.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <esp_mac.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <http_parser.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/x509_crt.h>
#include <memory>
#include <new>
#include <nvs.h>
#include <time.h>

#if CONFIG_NVS_ENCRYPTION
#include <esp_flash_encrypt.h>
#endif

namespace zenava {
namespace {
using namespace auth;

int64_t nowMs() { return esp_timer_get_time() / 1000; }
bool clockReady() { return time(nullptr) >= 1704067200; }

// The network task exclusively owns secrets and the live flow. The UI sees
// only a small snapshot and can queue at most one explicit action.
Flow flow;
char access[kTokenSize]{}, refresh[kTokenSize]{}, device[kDeviceSize]{}, user[kUserSize]{};
struct View {
    Flow state;
    char code[kUserSize]{};
    bool initialized = false;
    Action pending = Action::None;
};
View view;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

View snapshot() {
    portENTER_CRITICAL(&mux);
    const View result = view;
    portEXIT_CRITICAL(&mux);
    return result;
}

bool queue(Action action) {
    portENTER_CRITICAL(&mux);
    const bool ok = view.initialized && view.pending == Action::None && view.state.request(action);
    if (ok) view.pending = action;
    portEXIT_CRITICAL(&mux);
    return ok;
}

// Preserve the existing hardware-encrypted store. Stock builds only ever
// read/write an authenticated blob, in the namespace cleared by USB unpair.
BindingKey bindingKey;
nvs_handle_t storage;
constexpr char kBinding[] = "zenava-v1";

bool restore() {
#if CONFIG_NVS_ENCRYPTION
    if (esp_flash_encryption_enabled()) {
        if (nvs_open("zenava-dev-v1", NVS_READWRITE, &storage) != ESP_OK) return false;
        size_t size = sizeof(refresh);
        const esp_err_t result = nvs_get_str(storage, "refresh", refresh, &size);
        return result == ESP_ERR_NVS_NOT_FOUND ||
               (result == ESP_OK && size == sizeof(refresh) && validToken(refresh));
    }
#endif
    if (nvs_open("watch-net", NVS_READWRITE, &storage) != ESP_OK) return false;
    BindingRecord record{};
    size_t size = sizeof(record);
    const esp_err_t result = nvs_get_blob(storage, kBinding, &record, &size);
    return result == ESP_ERR_NVS_NOT_FOUND ||
           (result == ESP_OK && size == sizeof(record) && bindingKey.open(record, refresh));
}

bool persist(const char* value) {
    esp_err_t result;
#if CONFIG_NVS_ENCRYPTION
    if (esp_flash_encryption_enabled()) {
        result = value ? nvs_set_str(storage, "refresh", value) : nvs_erase_key(storage, "refresh");
    } else
#endif
    if (value) {
        BindingRecord record{};
        esp_fill_random(record.nonce, sizeof(record.nonce));
        if (!bindingKey.seal(value, record)) return false;
        result = nvs_set_blob(storage, kBinding, &record, sizeof(record));
    } else {
        result = nvs_erase_key(storage, kBinding);
    }
    return (result == ESP_OK && nvs_commit(storage) == ESP_OK) ||
           (!value && result == ESP_ERR_NVS_NOT_FOUND);
}

void publish() {
    if (flow.pairing != Action::Poll) {
        mbedtls_platform_zeroize(device, sizeof(device));
        memset(user, 0, sizeof(user));
    }
    if (!flow.bound && refresh[0]) {
#ifdef VIBERING_WS175C
        private_cache::clear();
#endif
        persist(nullptr);
        mbedtls_platform_zeroize(refresh, sizeof(refresh));
        mbedtls_platform_zeroize(access, sizeof(access));
    }
    portENTER_CRITICAL(&mux);
    view.initialized = true;
    view.state = flow;
    memcpy(view.code, user, sizeof(user));
    // A revoke can arrive during a blocking refresh. Preserve it unless the
    // refresh itself invalidated the binding.
    if (view.pending == Action::Revoke && !view.state.request(Action::Revoke))
        view.pending = Action::None;
    portEXIT_CRITICAL(&mux);
}

// Arduino-ESP32 2.0.17 S3 lacks MBEDTLS_HAVE_TIME_DATE.
bool validDates(const mbedtls_x509_crt* cert) {
    const time_t now = time(nullptr);
    struct tm utc;
    if (!cert || now < 1704067200 || !gmtime_r(&now, &utc)) return false;
    const mbedtls_x509_time current{utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                                    utc.tm_hour, utc.tm_min, utc.tm_sec};
    return validChainDates(cert, current);
}

// One heap allocation, usable with PSRAM. Reuse the outgoing form for the
// bounded, dechunked JSON reply. No cookies, redirection or implicit reconnect.
struct Exchange {
    char data[kFormSize];
    char chunk[512];
    size_t used = 0;
    bool sent = false, complete = false;
    ~Exchange() { mbedtls_platform_zeroize(this, sizeof(*this)); }

    int receive(WiFiClientSecure& tls) {
        http_parser parser{};
        http_parser_init(&parser, HTTP_RESPONSE);
        parser.data = this;
        http_parser_settings settings{};
        settings.on_body = [](http_parser* p, const char* bytes, size_t n) -> int {
            Exchange& x = *static_cast<Exchange*>(p->data);
            if (n >= sizeof(x.data) - x.used) return 1;
            memcpy(x.data + x.used, bytes, n);
            x.used += n;
            return 0;
        };
        settings.on_message_complete = [](http_parser* p) -> int {
            static_cast<Exchange*>(p->data)->complete = true;
            http_parser_pause(p, 1);
            return 0;
        };
        const int64_t limit = nowMs() + 6000;
        size_t total = 0;
        while (!complete && nowMs() < limit) {
            int n = tls.read(reinterpret_cast<uint8_t*>(chunk), sizeof(chunk));
            if (n <= 0) {
                if (!tls.connected()) {
                    http_parser_execute(&parser, &settings, nullptr, 0);
                    break;
                }
                delay(2);
                continue;
            }
            total += n;
            if (total > 16384) return 0;
            http_parser_execute(&parser, &settings, chunk, n);
            if (!complete && HTTP_PARSER_ERRNO(&parser) != HPE_OK) return 0;
        }
        data[used] = 0;
        return complete ? parser.status_code : 0;
    }

    int post(Action action) {
        const bool revoke = action == Action::Revoke;
        const char* path = revoke ? "/api/companions/revoke" :
            action == Action::Device ? "/api/companions/oauth/device" : "/api/companions/oauth/token";
        if (!form(data, action, action == Action::Poll ? device : refresh)) return 400;
        const size_t size = strlen(data);
        const int n = snprintf(chunk, sizeof(chunk),
            "POST %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nAccept: application/json\r\n"
            "%s%s%s\r\nContent-Length: %u\r\n\r\n", path, kHost,
            action == Action::Device ? "X-VibeRing-Board: " VIBERING_BOARD_ID "\r\n"
                                       "X-VibeRing-Version: " VIBERING_VERSION "\r\n"
                                       "X-VibeRing-OTA: true\r\n" : "",
            revoke ? "Authorization: Bearer " : "Content-Type: application/x-www-form-urlencoded",
            revoke ? access : "", unsigned(size));
        WiFiClientSecure tls;
        if (n <= 0 || size_t(n) >= sizeof(chunk) || !connectTls(tls) || flow.expired(nowMs()))
            return 0;
        if (tls.write(reinterpret_cast<const uint8_t*>(chunk), n) != size_t(n) ||
            (size && tls.write(reinterpret_cast<const uint8_t*>(data), size) != size)) return 0;
        sent = true;
        return receive(tls);
    }
};

// ArduinoJson 7 copies secrets even from mutable buffers. Wipe its copies,
// including the old allocation when growing or shrinking a string.
// Store the exact requested size in a header instead of using
// heap_caps_get_allocated_size(), which can include heap-poisoning tail bytes.
class SecretAllocator final : public ArduinoJson::Allocator {
    static constexpr size_t kHeader = 16;

public:
    void* allocate(size_t n) override {
        if (n > SIZE_MAX - kHeader) return nullptr;
        auto* raw = static_cast<uint8_t*>(malloc(kHeader + n));
        if (!raw) return nullptr;
        memcpy(raw, &n, sizeof(n));
        return raw + kHeader;
    }
    void deallocate(void* ptr) override {
        if (!ptr) return;
        auto* raw = static_cast<uint8_t*>(ptr) - kHeader;
        size_t n = 0;
        memcpy(&n, raw, sizeof(n));
        mbedtls_platform_zeroize(raw, kHeader + n);
        free(raw);
    }
    void* reallocate(void* ptr, size_t n) override {
        if (!ptr) return allocate(n);
        void* replacement = allocate(n);
        if (!replacement) return nullptr;
        auto* raw = static_cast<uint8_t*>(ptr) - kHeader;
        size_t old = 0;
        memcpy(&old, raw, sizeof(old));
        memcpy(replacement, ptr, old < n ? old : n);
        deallocate(ptr);
        return replacement;
    }
};

// ArduinoJson accepts a valid object followed by arbitrary bytes. Require
// exactly one object and reject embedded NULs before checking URLs or secrets.
struct Reader {
    const char* p;
    const char* end;
    int read() { return p == end ? -1 : static_cast<unsigned char>(*p++); }
    size_t readBytes(char* dest, size_t len) {
        size_t n = 0;
        while (n < len && p < end) dest[n++] = *p++;
        return n;
    }
};

bool parse(JsonDocument& doc, const Exchange& x) {
    Reader r{x.data, x.data + x.used};
    if (!x.used || deserializeJson(doc, r, DeserializationOption::NestingLimit(4)) ||
        !doc.is<JsonObject>()) return false;
    while (r.p < r.end) {
        const char c = *r.p++;
        if (c != ' ' && c != '\r' && c != '\n' && c != '\t') return false;
    }
    for (JsonPairConst item : doc.as<JsonObjectConst>()) {
        if (!item.value().is<const char*>()) continue;
        const JsonString s = item.value().as<JsonString>();
        if (s.size() != strlen(s.c_str())) return false;
    }
    return true;
}

bool accept(Action action, const JsonDocument& doc, int64_t started) {
    if (!doc["expires_in"].is<uint32_t>() || !doc["error"].isUnbound()) return false;
    const uint32_t ttl = doc["expires_in"];
    if (action == Action::Device) {
        const char* shortCode = doc["user_code"];
        const char* privateCode = doc["device_code"];
        if (!validCodes(shortCode, privateCode) || !doc["interval"].is<uint32_t>()) return false;
        const uint32_t interval = doc["interval"];
        if (!interval || interval >= ttl) return false;
        strcpy(user, shortCode);
        strcpy(device, privateCode);
        flow.issued(started, nowMs(), ttl, interval);
        return true;
    }
    const char* nextAccess = doc["access_token"];
    const char* nextRefresh = doc["refresh_token"];
    if (ttl < 2 || ttl > 900 || doc["token_type"] != "Bearer" || !sameOrigin(doc["url"]) ||
        !validToken(nextAccess) || !validToken(nextRefresh) || !strcmp(nextAccess, nextRefresh) ||
        !strcmp(nextRefresh, refresh)) return false;
    // Validate the entire response before replacing either token. No other
    // task can observe intermediate writes. Only the refresh token reaches NVS.
#ifdef VIBERING_WS175C
    // A new binding may be a different account on the same USB identity.
    // Refresh rotations, on the other hand, must keep this binding's cache.
    if (action == Action::Poll) private_cache::clear();
#endif
    const bool saved = persist(nextRefresh);
    if (!saved && refresh[0]) persist(nullptr);
    memcpy(access, nextAccess, sizeof(access));
    memcpy(refresh, nextRefresh, sizeof(refresh));
    flow.granted(started, ttl, saved);
    return true;
}

void exchange(Action action, int64_t started) {
    std::unique_ptr<Exchange> x(new (std::nothrow) Exchange);
    const int http = x ? x->post(action) : 0;
    if (action == Action::Revoke && http == 204) {
        flow.clear("已解绑");
        return;
    }
    SecretAllocator allocator;
    JsonDocument doc(&allocator);
    const bool valid = http && x && parse(doc, *x);
    if (http == 200 && valid && action != Action::Revoke && accept(action, doc, started)) return;
    const char* error = valid ? (doc["error"] | "") : "";
    flow.failed(action, http, error, nowMs(), esp_random(), !http && x && x->sent);
}
}  // namespace

const char* host() { return kHost; }

bool connectTls(WiFiClientSecure& client) {
    if (!clockReady()) return false;
    mbedtls_x509_crt ca;
    mbedtls_x509_crt_init(&ca);
    const bool valid = mbedtls_x509_crt_parse(&ca, reinterpret_cast<const uint8_t*>(kRoot),
                                              sizeof(kRoot)) == 0 && validDates(&ca);
    mbedtls_x509_crt_free(&ca);
    if (!valid) return false;
    client.setHandshakeTimeout(5);
    client.setTimeout(4);
    client.setCACert(kRoot);  // VERIFY_REQUIRED, DNS name for both SNI and hostname verification
    if (!client.connect(kHost, 443, kRoot, nullptr, nullptr) ||
        !validDates(client.getPeerCertificate())) {
        client.stop();
        return false;
    }
    return true;
}

void setUsbIdentity(const char* token) {
    bindingKey.clear();
#ifdef VIBERING_WS175C
    private_cache::identity(token);
#endif
#if CONFIG_NVS_ENCRYPTION
    if (esp_flash_encryption_enabled()) return;
#endif
    uint8_t mac[6];
    if (token && esp_efuse_mac_get_default(mac) == ESP_OK) bindingKey.derive(token, mac);
}

bool canClearUsb() {
    const View v = snapshot();
    return v.initialized && v.pending == Action::None && v.state.idle();
}

void begin() {
    if (!restore()) {
        mbedtls_platform_zeroize(refresh, sizeof(refresh));
        portENTER_CRITICAL(&mux);
        view.state.message = "安全存储错误";
        portEXIT_CRITICAL(&mux);
        return;  // do not overwrite an unreadable binding
    }
    if (refresh[0]) flow.restored();
#ifdef VIBERING_WS175C
    else private_cache::clear();
#endif
    publish();
}

void tick(bool reconnected) {
    if (!clockReady()) return;
    portENTER_CRITICAL(&mux);
    const Action pending = view.pending;
    view.pending = Action::None;
    portEXIT_CRITICAL(&mux);
    const bool resumed = reconnected && flow.reconnect();
    if (pending != Action::None) flow.request(pending);
    const int64_t now = nowMs();
    const Action action = flow.next(now);
    if (action != Action::None) exchange(action, now);
    else if (!resumed && !flow.expired(now) && pending == Action::None) return;
    if (flow.expired(nowMs())) flow.clear("配对码已过期");
    publish();
}

bool ready() { return flow.ready(nowMs()) && snapshot().pending == Action::None && clockReady(); }
const char* token() { return ready() ? access : ""; }
bool interrupt() { return !ready(); }
void unauthorized() {
    flow.unauthorized();
    publish();
}
void welcomed() { flow.welcomed(); }
bool requestPair() { return queue(Action::Device); }
bool requestRevoke() { return queue(Action::Revoke); }
bool bound() { return snapshot().state.bound; }
bool mayDisplay() { return snapshot().state.mayDisplay(); }
auth::Diagnostic diagnostic() { return snapshot().state.failure; }
String code() {
    const View v = snapshot();
    return v.state.expired(nowMs()) ? "" : v.code;
}
String status() {
    const View v = snapshot();
    if (v.state.expired(nowMs())) return "配对码已过期";
    if ((v.state.bound || v.state.pairing != Action::None) && !clockReady()) return "等待校时";
    return v.state.message;
}
}  // namespace zenava
