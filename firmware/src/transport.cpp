#include "transport.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WebSocketsClient.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/base64.h>
#include <mbedtls/platform_util.h>
#include <atomic>
#include <memory>
#include <new>
#include <time.h>

namespace {
constexpr uint32_t kTimeout = 6000;
constexpr size_t kLineSize = 4096;
constexpr char kKey[] = "pair";
Preferences prefs;
char line[kLineSize];
bool configured = false;
bool ready = false;
bool hasRelay = false;
std::atomic<uint8_t> route{0};
std::atomic<uint32_t> revision{0}, activeRevision{0};
std::atomic<bool> viaRelay{false};

// Only the network task owns the live document (including the borrowed CA).
// An empty document means unpair. Superseded updates never enter a session.
std::atomic<JsonDocument*> pending{nullptr};
std::atomic<uint32_t> session{0}, lastRx{0};
std::atomic<int> disconnectReason{0}, tlsError{0};
std::atomic<uint32_t> attempts{0}, snapshots{0};
std::atomic<const char*> phase{"idle"};
std::atomic<uint32_t> wifiAttempt{0}, wsAttempt{0};
std::atomic<bool> reconnectRequested{false};
uint32_t manualAt = 0;
bool manualActive = false;
uint32_t displayedSession = 0;  // loop task only
constexpr char homeContext[] = "VibeRing/usb-home/v1";
uint8_t homeKey[32], homeNonce[12];
bool homeReady = false, homeRequested = false;
uint32_t homeRequestedAt = 0;

struct Frame {
    uint32_t id;
    bool snapshot;
    String text;
    std::unique_ptr<uint8_t[]> audio;
    size_t length;
    ~Frame() { if (audio) mbedtls_platform_zeroize(audio.get(), length); }
};
QueueHandle_t incoming, outgoing;

bool enqueue(QueueHandle_t queue, uint32_t id, bool snapshot, const char* data, size_t len) {
    Frame* frame = new (std::nothrow) Frame{id, snapshot, String(), nullptr, 0};
    if (!frame || !frame->text.concat(data, len) ||
        xQueueSend(queue, &frame, 0) != pdTRUE) {
        delete frame;
        return false;
    }
    return true;
}

// ArduinoJson stops at the closing brace. Reject a second command or
// trailing garbage on the same physical line before changing NVS.
struct Reader {
    const char* p;
    const char* end;
    int read() { return p == end ? -1 : static_cast<unsigned char>(*p++); }
    size_t readBytes(char* out, size_t n) {
        size_t count = 0;
        while (count < n && p != end) out[count++] = *p++;
        return count;
    }
};

bool parseCommand(JsonDocument& doc, size_t len) {
    Reader input{line, line + len};
    if (deserializeJson(doc, input, DeserializationOption::NestingLimit(1)) ||
        !doc.is<JsonObject>()) return false;
    while (input.p != input.end) {
        const char c = *input.p++;
        if (c != ' ' && c != '\t' && c != '\r') return false;
    }
    for (JsonPairConst item : doc.as<JsonObjectConst>()) {
        if (item.value().is<const char*>()) {
            JsonString s = item.value().as<JsonString>();
            if (s.size() != strlen(s.c_str())) return false;
        }
    }
    return true;
}

// Arduino-ESP32 2.0.17's S3 sdkconfig disables MBEDTLS_HAVE_TIME_DATE.
// Compare UTC calendar fields directly; 32-bit time_t cannot represent many
// CA expiry dates. The TLS stack still verifies the chain and the hostname.
bool validDates(const mbedtls_x509_crt* cert) {
    const time_t now = time(nullptr);
    struct tm utc;
    if (!cert || now < 1704067200 || !gmtime_r(&now, &utc)) return false;
    auto stamp = [](const mbedtls_x509_time& t) -> int64_t {
        return (((((int64_t)t.year * 100 + t.mon) * 100 + t.day) * 100 + t.hour)
                * 100 + t.min) * 100 + t.sec;
    };
    const mbedtls_x509_time current{utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                                    utc.tm_hour, utc.tm_min, utc.tm_sec};
    const int64_t value = stamp(current);
    for (; cert; cert = cert->next) {
        if (value < stamp(cert->valid_from) || value > stamp(cert->valid_to)) return false;
    }
    return true;
}

bool validCA(const char* ca, bool checkDates) {
    mbedtls_x509_crt chain;
    mbedtls_x509_crt_init(&chain);
    bool ok = mbedtls_x509_crt_parse(&chain, (const unsigned char*)ca, strlen(ca) + 1) == 0 &&
              (!checkDates || validDates(&chain));
    mbedtls_x509_crt_free(&chain);
    return ok;
}

bool validHost(const char* host) {
    if (!host || !*host || strlen(host) > 253) return false;
    for (const char* p = host; *p; ++p)
        if (!isalnum((unsigned char)*p) && *p != '.' && *p != '-') return false;
    return true;
}

bool validPair(const JsonDocument& doc) {
    const bool relay = doc["relayHost"].is<const char*>();
    if (relay && (!validHost(doc["relayHost"]) || !doc["relayPort"].is<uint16_t>() ||
                  doc["relayPort"].as<uint16_t>() == 0)) return false;
    if (doc["type"] != "pair" || doc.size() != (relay ? 9 : 7) ||
        !doc["port"].is<uint16_t>() || doc["port"].as<uint16_t>() == 0) return false;
    const char* ssid = doc["ssid"];
    const char* password = doc["password"];
    const char* host = doc["host"];
    const char* token = doc["token"];
    const char* ca = doc["ca"];
    if (!ssid || !*ssid || strlen(ssid) > 32 || !password || strlen(password) > 64 ||
        !validHost(host) || !token || strlen(token) != 64 ||
        !ca || strncmp(ca, "-----BEGIN CERTIFICATE-----", 27) != 0) return false;
    for (const char* p = token; *p; ++p)
        if (!isxdigit((unsigned char)*p)) return false;

    return validCA(ca, false);  // USB provisioning may precede the first SNTP sync.
}

void apply(JsonDocument* doc) {
    manualActive = false;
    reconnectRequested.store(false);
    configured = !doc->isNull();
    homeRequested = false;
    mbedtls_platform_zeroize(homeKey, sizeof(homeKey));
    homeReady = configured && mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
        reinterpret_cast<const uint8_t*>((*doc)["token"].as<const char*>()), 64,
        reinterpret_cast<const uint8_t*>(homeContext), sizeof(homeContext)-1, homeKey) == 0;
    hasRelay = configured && (*doc)["relayHost"].is<const char*>();
    if (!hasRelay && route.load() == 2) {
        route.store(0);
        if (prefs.isKey("route")) prefs.remove("route");
    }
    displayedSession = 0;
    delete pending.exchange(doc);
    revision.fetch_add(1);
}

// First offline installation only. An encrypted bundle is bound to this
// pairing and this single challenge; it can populate labels, never tasks.
bool importHome(const char* encoded) {
    if (!homeRequested) return false;
    homeRequested = false;
    if (!homeReady || !encoded || millis()-homeRequestedAt > 8000 || prefs.isKey("home")) return false;
    uint8_t packet[528];
    size_t size = 0;
    if (mbedtls_base64_decode(packet, sizeof(packet), &size,
          reinterpret_cast<const uint8_t*>(encoded), strlen(encoded)) || size <= 16) return false;
    uint8_t plain[513] = {};
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    const bool valid = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, homeKey, 256) == 0 &&
        mbedtls_gcm_auth_decrypt(&ctx, size-16, homeNonce, sizeof(homeNonce),
            reinterpret_cast<const uint8_t*>(homeContext), sizeof(homeContext)-1,
            packet+size-16, 16, packet, plain) == 0;
    mbedtls_gcm_free(&ctx);
    const bool saved = valid && seedHome(reinterpret_cast<const char*>(plain));
    mbedtls_platform_zeroize(plain, sizeof(plain));
    return saved;
}

bool command(size_t len) {
    std::unique_ptr<JsonDocument> doc(new (std::nothrow) JsonDocument);
    if (!doc || !parseCommand(*doc, len)) return false;
    if ((*doc)["type"] == "status" && doc->size() == 1) {
        const auto display = displayStatus();
        Serial.printf("{\"type\":\"status\",\"version\":\"%s\",\"configured\":%s,\"wifi\":%s,\"online\":%s,"
                      "\"screenOff\":%s,\"screenOffSeconds\":%u,\"powerKeyGuard\":%s,"
                      "\"brightness\":%u,\"vibration\":%s,\"allMessages\":%s,\"vibrationMs\":%u,"
                      "\"messageWakes\":%u,\"messageBuzzes\":%u,"
                      "\"motorErrors\":%u,\"voiceSlots\":%u,\"previewSlots\":%u,"
                      "\"phase\":\"%s\",\"wl\":%d,\"reason\":%d,\"attempts\":%u,"
                      "\"tls\":%d,\"snapshots\":%u,\"uptime\":%u,"
                      "\"cachedSlots\":%u,\"relayCapable\":true,\"relayConfigured\":%s,\"route\":%u,\"link\":\"%s\"}\n",
                      VIBERING_VERSION, configured ? "true" : "false",
                      configured && !pending.load() && WiFi.status() == WL_CONNECTED ? "true" : "false",
                      transportOnline() ? "true" : "false",
                      display.asleep ? "true" : "false", unsigned(display.timeoutSeconds),
                      display.powerKeyGuard ? "true" : "false", unsigned(display.brightness),
                      display.vibration ? "true" : "false", display.allMessages ? "true" : "false",
                      unsigned(display.vibrationMs), unsigned(display.messageWakes),
                      unsigned(display.messageBuzzes), unsigned(display.motorErrors),
                      unsigned(display.voiceSlots), unsigned(display.previewSlots),
                      phase.load(), int(WiFi.status()),
                      disconnectReason.load(), unsigned(attempts.load()), tlsError.load(),
                      unsigned(snapshots.load()), unsigned(millis()/1000),
                      unsigned(display.cachedSlots), hasRelay ? "true" : "false", unsigned(route.load()),
                      !transportOnline() ? "offline" : viaRelay.load() ? "relay" : "lan");
    } else if (!ready) {
        return false;
    } else if ((*doc)["type"] == "homeChallenge" && doc->size() == 1) {
        if (!homeReady || transportOnline() || prefs.isKey("home")) return false;
        esp_fill_random(homeNonce, sizeof(homeNonce));
        homeRequested = true;
        homeRequestedAt = millis();
        Serial.print("{\"type\":\"homeChallenge\",\"nonce\":\"");
        for (uint8_t b : homeNonce) Serial.printf("%02x", b);
        Serial.println("\"}");
    } else if ((*doc)["type"] == "homeSeed" && doc->size() == 2) {
        if (!importHome((*doc)["bundle"].as<const char*>())) return false;
        Serial.printf("{\"type\":\"homeSaved\",\"cachedSlots\":%u}\n", unsigned(displayStatus().cachedSlots));
    } else if ((*doc)["type"] == "unpair" && doc->size() == 1) {
        if (!prefs.clear()) return false;
        forgetHome();
        doc->clear();
        apply(doc.release());
        Serial.println("{\"type\":\"unpaired\"}");
    } else {
        // A single committed blob prevents mixed credentials after a power loss.
        if (!validPair(*doc) || !transportSaveHome("") || prefs.putBytes(kKey, line, len) != len)
            return false;
        forgetHome();
        apply(doc.release());
        Serial.println("{\"type\":\"paired\"}");
    }
    return true;
}

void readSerial() {
    static size_t used = 0;
    static bool overflow = false;
    for (unsigned i = 0; i < 512 && Serial.available(); ++i) {
        int c = Serial.read();
        if (c < 0) break;
        if (c == '\n') {
            if (overflow || (used && !command(used))) Serial.println("{\"type\":\"error\"}");
            memset(line, 0, used);
            used = 0;
            overflow = false;
            break;
        }
        if (used == sizeof(line) || c == 0) overflow = true;
        else if (!overflow) line[used++] = static_cast<char>(c);
    }
}

// WebSocketsClient::loop() creates its own TLS client with a 120 s handshake
// timeout on Arduino-ESP32 2.x and may reconnect inside a poll. Use the 2.6/2.7
// protected handshake and frame handlers, but open exactly one TLS session.
class WatchSocket : public WebSocketsClient {
public:
    bool open(const JsonDocument& config, bool relay) {
        phase.store("ca");
        const char* host = config["host"];
        const char* ca = config["ca"];
        const uint16_t port = config[relay ? "relayPort" : "port"];
        if (!validCA(ca, true)) return false;
        beginSslWithCA(host, port, "/watch", ca, "");
        setExtraHeaders("");
        WiFiClientSecure* tls = new (std::nothrow) WiFiClientSecure;
        if (!tls) return false;
        tls->setCACert(ca);
        tls->setHandshakeTimeout(4);  // seconds; connect timeout below is ms
        // The relay is only a TCP destination. Always authenticate the paired
        // Mac's original name and CA, even when the two addresses differ.
        IPAddress address;
        phase.store("dns");
        if (!WiFi.hostByName(config[relay ? "relayHost" : "host"].as<const char*>(), address)) {
            delete tls;
            return false;
        }
        phase.store("tls");
        tls->setTimeout(3);
        if (!tls->connect(address, port, host, ca, nullptr, nullptr) || pending.load()) {
            char detail[100]{};
            tlsError.store(tls->lastError(detail, sizeof(detail)));
            delete tls;
            return false;
        }
        tlsError.store(0);
        phase.store("certificate");
        if (!validDates(tls->getPeerCertificate())) {
            delete tls;
            return false;
        }
        phase.store("upgrade");
        _client.ssl = tls;
        _client.tcp = tls;
        connectedCb();  // library checks the HTTP 101 and Sec-WebSocket-Accept
        return true;
    }

    bool poll() {
        if (!clientIsConnected(&_client)) return false;
        handleClientData();
        return _client.status != WSC_NOT_CONNECTED;
    }
};

WatchSocket ws;

void runSession(const JsonDocument& config, bool relay, uint32_t version) {
    static uint32_t nextId = 0;
    if (++nextId == 0) ++nextId;
    const uint32_t id = nextId;
    activeRevision.store(version);
    viaRelay.store(relay);
    bool failed = false, snapshot = false;
    uint32_t started = 0;
    String fragments;
    auto expired = [&]() {
        const uint32_t now = millis();
        return reconnectRequested.load() || revision.load() != version ||
               (!snapshot && now - started >= kTimeout)
               || now - lastRx.load() >= kTimeout;
    };
    ws.onEvent([&](WStype_t type, uint8_t* payload, size_t size) {
        if (type == WStype_DISCONNECTED || type == WStype_ERROR || pending.load() || expired()) {
            failed = true;
            session.store(0);
            return;
        }
        if (type == WStype_CONNECTED) {
            phase.store("hello");
            char hello[128];
            snprintf(hello, sizeof(hello), "{\"type\":\"hello\",\"pages\":true,\"token\":\"%s\"}",
                     config["token"].as<const char*>());
            if (!ws.sendTXT(hello)) failed = true;
            else {
                started = millis();
                lastRx.store(started);
                session.store(id);
            }
            return;
        }
        if (type == WStype_FRAGMENT_TEXT_START || type == WStype_FRAGMENT ||
            type == WStype_FRAGMENT_FIN) {
            if (type == WStype_FRAGMENT_TEXT_START) fragments = "";
            if (fragments.length() + size > WEBSOCKETS_MAX_DATA_SIZE ||
                (size && !fragments.concat((const char*)payload, size))) {
                failed = true;
                return;
            }
            if (type != WStype_FRAGMENT_FIN) return;
            payload = (uint8_t*)fragments.c_str();
            size = fragments.length();
        } else if (type != WStype_TEXT) {
            return;
        }
        JsonDocument filter, doc;
        filter["type"] = true;
        if (deserializeJson(doc, payload, size, DeserializationOption::Filter(filter)) ||
            !doc["type"].is<const char*>()) return;
        lastRx.store(millis());
        if (doc["type"] == "ping") {
            if (!ws.sendTXT("{\"type\":\"pong\"}")) failed = true;
            return;
        }
        const bool isSnapshot = doc["type"] == "snapshot";
        if (isSnapshot) {
            snapshot = true;
            phase.store("online");
            snapshots.fetch_add(1);
        }
        // Reconnect for a fresh snapshot rather than silently losing a UI update.
        if (!enqueue(incoming, id, isSnapshot, (const char*)payload, size)) failed = true;
    });

    if (ws.open(config, relay)) {
        started = millis();
        lastRx.store(started);
        while (!pending.load() && WiFi.status() == WL_CONNECTED && !expired() &&
               ws.poll() && !failed && !pending.load() && !expired()) {
            Frame* frame;
            if (xQueueReceive(outgoing, &frame, 0) == pdTRUE) {
                // Consume once, even if the write fails. Never retry a choose.
                if (frame->id == id && snapshot) {
                    failed = frame->audio ? !ws.sendBIN(frame->audio.get(), frame->length)
                                          : !ws.sendTXT(frame->text);
                }
                delete frame;
                if (failed) break;
            }
            vTaskDelay(1);
        }
    }
    session.store(0);
    ws.onEvent(nullptr);
    ws.disconnect();
    Frame* stale;
    while (xQueueReceive(outgoing, &stale, 0) == pdTRUE) delete stale;
}

void networkTask(void*) {
    WiFi.persistent(false);
    WiFi.setHostname(deviceName);
    WiFi.onEvent([](arduino_event_id_t event, arduino_event_info_t info) {
        if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
            disconnectReason.store(info.wifi_sta_disconnected.reason);
        } else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
            disconnectReason.store(0);
        }
    });
    std::unique_ptr<JsonDocument> config;
    bool clockStarted = false, tryRelay = false;
    uint32_t version = 0;
    for (;;) {
        if (version != revision.load()) {
            version = revision.load();
            tryRelay = false;
            wsAttempt.store(millis() - connection::linkInterval);
        }
        if (JsonDocument* update = pending.exchange(nullptr)) {
            if (config) WiFi.disconnect(true, true);
            config.reset(update);
            if (config->isNull()) config.reset();
            phase.store("idle");
            attempts.store(0);
            disconnectReason.store(0);
            tlsError.store(0);
            wifiAttempt.store(millis() - connection::wifiInterval);
            wsAttempt.store(millis() - connection::linkInterval);
            clockStarted = false;
        }
        // Only this task touches the radio and socket. A healthy Wi-Fi link
        // stays up; an offline station gets a fresh attempt without erasing APs.
        if (reconnectRequested.exchange(false) && config) {
            tryRelay = false;
            tlsError.store(0);
            if (WiFi.status() != WL_CONNECTED) {
                WiFi.disconnect(true, false);
                wifiAttempt.store(millis() - connection::wifiInterval);
            }
            if (time(nullptr) < 1704067200) clockStarted = false;
            wsAttempt.store(millis() - connection::linkInterval);
        }
        if (config) {
            if (WiFi.status() != WL_CONNECTED) {
                phase.store("wifi");
                if (millis() - wifiAttempt.load() >= connection::wifiInterval) {
                    wifiAttempt.store(millis());
                    disconnectReason.store(0);
                    attempts.fetch_add(1);
                    WiFi.mode(WIFI_STA);
                    WiFi.setAutoReconnect(false);
                    WiFi.begin((*config)["ssid"].as<const char*>(),
                               (*config)["password"].as<const char*>());
                }
            } else {
                if (time(nullptr) < 1704067200) phase.store("clock");
                if (!clockStarted) {
                    configTime(0, 0, "pool.ntp.org", "time.cloudflare.com", "time.google.com");
                    clockStarted = true;
                }
                // Never bypass certificate validity dates while waiting for SNTP.
                if (time(nullptr) >= 1704067200 &&
                    millis() - wsAttempt.load() >= connection::linkInterval) {
                    const uint8_t mode = route.load();
                    const bool relay = (*config)["relayHost"].is<const char*>() &&
                                       (mode == 2 || (mode == 0 && tryRelay));
                    runSession(*config, relay, version);
                    // Stay on a healthy connection. On loss, try the other
                    // path with a fresh TLS handshake and fresh request IDs.
                    tryRelay = !relay;
                    wsAttempt.store(millis());
                    phase.store("retry");
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
}  // namespace

void transportBegin() {
    Serial.setRxBufferSize(kLineSize + 128);
    Serial.begin(115200);
    incoming = xQueueCreate(6, sizeof(Frame*));
    outgoing = xQueueCreate(4, sizeof(Frame*));
    ready = incoming && outgoing && prefs.begin("watch-net", false) &&
            xTaskCreate(networkTask, "watch-net", 12288, nullptr, 1, nullptr) == pdPASS;
    if (!ready || !prefs.isKey(kKey)) return;
    const uint8_t saved = prefs.getUChar("route", 0);
    route.store(saved <= 2 ? saved : 0);
    size_t len = prefs.getBytesLength(kKey);
    std::unique_ptr<JsonDocument> doc(new (std::nothrow) JsonDocument);
    if (doc && len && len <= sizeof(line) && prefs.getBytes(kKey, line, len) == len &&
        parseCommand(*doc, len) && validPair(*doc)) apply(doc.release());
    memset(line, 0, sizeof(line));
}

void transportLoop() {
    readSerial();
    Frame* frame;
    for (int i = 0; ready && i < 3 && xQueueReceive(incoming, &frame, 0) == pdTRUE; ++i) {
        const uint32_t received = lastRx.load();
        if (!pending.load() && !reconnectRequested.load() && activeRevision.load() == revision.load() &&
            frame->id == session.load() && millis() - received < kTimeout) {
            if (frame->snapshot) displayedSession = frame->id;
            onBridgeMessage(frame->text);
        }
        delete frame;
    }
}

bool transportOnline() {
    const uint32_t received = lastRx.load();
    return displayedSession && !pending.load() && activeRevision.load() == revision.load() &&
           displayedSession == session.load() &&
           millis() - received < kTimeout && WiFi.status() == WL_CONNECTED;
}

bool transportConfigured() {
    return configured;
}

String transportHome() {
    return ready && configured && prefs.isKey("home") ? prefs.getString("home", "") : String();
}

bool transportSaveHome(const String& names) {
    if (!ready) return false;
    if (names.isEmpty()) return !prefs.isKey("home") || prefs.remove("home");
    return configured && names.length() <= 512 && prefs.putString("home", names) == names.length();
}

bool transportHasRelay() { return hasRelay; }
uint8_t transportRoute() { return route.load(); }
bool transportViaRelay() { return transportOnline() && viaRelay.load(); }
bool transportWifi() { return configured && !pending.load() && WiFi.status() == WL_CONNECTED; }
int transportReason() { return disconnectReason.load(); }

bool transportReconnecting() {
    if (reconnectRequested.load()) return true;
    if (manualActive && (transportOnline() || millis() - manualAt >= 2000)) manualActive = false;
    return manualActive;
}

bool transportReconnect() {
    if (!ready || !configured || pending.load() || transportReconnecting()) return false;
    displayedSession = 0;
    manualAt = millis();
    manualActive = true;
    reconnectRequested.store(true);
    return true;
}

connection::Status transportStatus() {
    const bool wifi = transportWifi();
    const uint32_t last = wifi ? wsAttempt.load() : wifiAttempt.load();
    const unsigned seconds = connection::remaining(millis(), last,
        wifi ? connection::linkInterval : connection::wifiInterval);
    return connection::describe(configured, transportReconnecting(), wifi, transportOnline(),
                                viaRelay.load(), phase.load(), transportReason(), seconds);
}

bool transportSetRoute(uint8_t mode) {
    if (!ready || mode > 2 || (mode == 2 && !hasRelay)) return false;
    if (route.load() == mode) return true;
    if (prefs.putUChar("route", mode) != 1) return false;
    displayedSession = 0;
    route.store(mode);
    revision.fetch_add(1);
    return true;
}

bool transportSend(const String& text) {
    return transportOnline() && text.length() && text.length() <= WEBSOCKETS_MAX_DATA_SIZE &&
           enqueue(outgoing, displayedSession, false, text.c_str(), text.length());
}

bool transportAudio(const uint8_t* data, size_t length) {
    if (!transportOnline() || !data || !length || length > 1024 || !uxQueueSpacesAvailable(outgoing))
        return false;
    Frame* frame = new (std::nothrow) Frame{displayedSession, false, String(), nullptr, length};
    if (!frame) return false;
    frame->audio.reset(new (std::nothrow) uint8_t[length]);
    if (frame->audio) {
        memcpy(frame->audio.get(), data, length);
        if (xQueueSend(outgoing, &frame, 0) == pdTRUE) return true;
    }
    delete frame;
    return false;
}
