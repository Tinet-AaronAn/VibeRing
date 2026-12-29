#include "transport.h"
#include "board_identity.h"
#include "voice.h"
#include "ws_diagnostics.h"
#ifdef VIBERING_WS175C
#include "ws_board.h"
#include "extended_storage.h"
#include "flash_diagnostics.h"
#include "wake_dial.h"
#include <esp_ota_ops.h>
#endif
#include "wifi_radio.h"
#include "wifi_storage.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFi.h>
#include "ota.h"
#include "photo.h"
#include "photo_sync.h"
#include "zenava_auth.h"
#include "zenava_socket.h"
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/base64.h>
#include <mbedtls/platform_util.h>
#include <atomic>
#include <memory>
#include <new>
#include <time.h>

namespace {
constexpr size_t kLineSize = 4096;
constexpr char kKey[] = "pair";
Preferences prefs;
// The USB limit stays unchanged. Only internal NVS records may carry extras.
char line[kLineSize + 2048];
size_t serialUsed = 0;
using wifi_profiles::Profiles;
Profiles networks{};
portMUX_TYPE wifiMux = portMUX_INITIALIZER_UNLOCKED;
std::atomic<uint8_t> radioIndex{0}, wifiCount{0};
// Only the loop publishes job IDs/states and writes NVS. The atomic handoff
// gives the radio exclusive access to nearby during Scan and a read-only
// trial during Join/Testing. Neither task waits for the other to take a lock.
using wifi_radio::State;
wifi_radio::Job job{};
wifi_radio::Nearby nearby{};
wifi_radio::Trial trial{};
enum class Work { None, Scan, Scanned, ScanError, Join, Testing, Verified, Rollback, Failed, SaveError };
std::atomic<Work> work{Work::None};
std::atomic<uint32_t> ipEvents{0};
bool configured = false;
// A computer installed the management key. A key the watch created itself
// leaves USB initialization open; see createLocal().
bool managed = false;
bool ready = false;
std::atomic<bool> pending{false};
std::atomic<uint32_t> rejectedSession{0}, retryDelay{0};
std::atomic<uint32_t> session{0}, lastRx{0};
std::atomic<int> disconnectReason{0};
std::atomic<int> upgradeRefusal{0};
std::atomic<uint32_t> attempts{0}, snapshots{0};
std::atomic<const char*> phase{"idle"};
std::atomic<uint32_t> wifiAttempt{0}, wsAttempt{0};
std::atomic<bool> reconnectRequested{false};
std::atomic<bool> scopeReset{false};
uint32_t manualAt = 0;
bool manualActive = false;
uint32_t displayedSession = 0;  // loop task only
uint8_t requestKey[32], replyKey[32], challenge[12];
bool wifiReady = false, challenged = false;
uint32_t challengedAt = 0;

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

bool parseCommand(JsonDocument& doc, size_t len, uint8_t depth = 1) {
    Reader input{line, line + len};
    if (deserializeJson(doc, input, DeserializationOption::NestingLimit(depth)) ||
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

bool validToken(const char* token) {
    if (!token || strlen(token) != 64) return false;
    for (const char* p = token; *p; ++p)
        if (!isxdigit((unsigned char)*p)) return false;
    return true;
}

// A stored record may still carry networks added on the watch. A new USB
// pair packet is only the management token: no SSID and no password.
bool validIdentity(const JsonDocument& doc) {
    return doc["type"] == "pair" && validToken(doc["token"]);
}

bool validPair(const JsonDocument& doc) {
    return doc.size() == 2 && validIdentity(doc);
}

bool photoEdit(const JsonDocument& doc) {
    const char* type = doc["type"] | "";
    return !strncmp(type, "photo", 5) && strcmp(type, "photoInfo");
}

// The original pair blob is a one-entry list. Write the whole updated list
// atomically with the identity, never a second key that might outlive a pair.
bool readSaved(JsonDocument& doc) {
    const size_t len = prefs.getBytes(kKey, line, sizeof(line));
    return len && len <= sizeof(line) && parseCommand(doc, len, 3);
}

bool writeSaved(JsonDocument& doc, const Profiles& saved) {
    if (!wifi_profiles::pack(doc, saved)) return false;
    const size_t len = measureJson(doc);
    return len && len <= sizeof(line) &&
           serializeJson(doc, line, sizeof(line)) == len && prefs.putBytes(kKey, line, len) == len;
}

// The loop task is the sole writer. The network task copies one slot under
// the same short lock. No flash writes, allocations or driver calls inside.
void publish(const Profiles& saved, bool reset) {
    portENTER_CRITICAL(&wifiMux);
    const uint8_t current = radioIndex.load();
    radioIndex.store(reset || !current ? 0 : saved.find(networks.entries[current-1].ssid));
    networks = saved;
    wifiCount.store(saved.count);
    portEXIT_CRITICAL(&wifiMux);
    if (!saved.count) pending.store(true);
}

// The display can edit profiles and trials can complete halfway through a
// serial line. Preserve just that prefix instead of a second 6 KiB buffer.
bool saveProfiles(const Profiles& saved, bool reset) {
    std::unique_ptr<char[]> prefix;
    if (serialUsed) {
        prefix.reset(new (std::nothrow) char[serialUsed]);
        if (!prefix) return false;
        memcpy(prefix.get(), line, serialUsed);
    }
    JsonDocument config;
    const bool ok = readSaved(config) && writeSaved(config, saved);
    mbedtls_platform_zeroize(line, sizeof(line));
    if (prefix) {
        memcpy(line, prefix.get(), serialUsed);
        mbedtls_platform_zeroize(prefix.get(), serialUsed);
    }
    if (ok) publish(saved, reset);
    return ok;
}

bool wifiAvailable() {
    return ready && configured && !pending.load() && !reconnectRequested.load() && !job.busy();
}

void finishRadioWork() {
    switch (work.load()) {
    case Work::Scanned: job.state = State::scanned; break;
    case Work::ScanError: job.state = State::scanError; break;
    case Work::Failed: job.state = State::failed; break;
    case Work::SaveError: job.state = State::saveError; break;
    case Work::Verified: {
        Profiles saved = networks;
        const uint8_t index = trial.stage(saved);
        const bool ok = index && (trial.useSaved || saveProfiles(saved, false));
        mbedtls_platform_zeroize(&saved, sizeof(saved));
        if (!ok) {
            work.store(Work::Rollback);
            return;
        }
        radioIndex.store(index);
        job.index = index;
        job.state = State::joined;
        break;
    }
    default: return;
    }
    mbedtls_platform_zeroize(&trial, sizeof(trial));
    work.store(Work::None);
}

bool derive(const char* token, const char* context, uint8_t* key) {
    return token && mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
        reinterpret_cast<const uint8_t*>(token), 64,
        reinterpret_cast<const uint8_t*>(context), strlen(context), key) == 0;
}

void apply(const JsonDocument& doc, const Profiles& saved) {
    job.reset();
    nearby = {};
    manualActive = false;
    reconnectRequested.store(false);
    configured = !doc.isNull();
    managed = configured && !wifi_profiles::localIdentity(doc);
    challenged = false;
    mbedtls_platform_zeroize(requestKey, sizeof(requestKey));
    mbedtls_platform_zeroize(replyKey, sizeof(replyKey));
    const char* token = configured ? doc["token"].as<const char*>() : nullptr;
    zenava::setUsbIdentity(token);
    wifiReady = derive(token, "VibeRing/usb-wifi/request/v1", requestKey) &&
                derive(token, "VibeRing/usb-wifi/reply/v1", replyKey);
    displayedSession = 0;
    publish(saved, true);
    pending.store(true);
}

// Boot only, before the network task owns the radio. A watch that was never
// initialized over USB gets a private management key, so Wi-Fi and binding
// work on the watch alone. It is stored like a USB pair record: the binding
// key derivation and older firmware are unaffected. Leave the watch
// uninitialized on any failure; USB initialization still works.
void createLocal() {
    WiFi.persistent(false);
    WiFi.setHostname(deviceName);
    if (!WiFi.mode(WIFI_STA)) return;  // the hardware RNG is only guaranteed with RF on
    uint8_t raw[32];
    esp_fill_random(raw, sizeof(raw));
    WiFi.mode(WIFI_OFF);
    char token[65];
    for (size_t i = 0; i < sizeof(raw); ++i) snprintf(token + 2*i, 3, "%02x", raw[i]);
    mbedtls_platform_zeroize(raw, sizeof(raw));
    JsonDocument doc;
    doc["type"] = "pair";
    doc["token"] = token;
    doc["local"] = true;
    mbedtls_platform_zeroize(token, sizeof(token));
    Profiles saved{};
    if (writeSaved(doc, saved)) apply(doc, saved);
}

// Request = client IV || ciphertext || tag, bound to the one-use device
// challenge. The reply swaps IV/AAD and uses an independent key. Neither
// direction relies on the other endpoint to supply a unique encryption IV.
bool openWifi(JsonDocument& doc, uint8_t* client) {
    if (!challenged) return false;
    challenged = false;
    const char* encoded = doc["bundle"];
    if (!wifiReady || millis() - challengedAt >= 8000 || !encoded || doc.size() != 2)
        return false;
    uint8_t packet[512];
    size_t size = 0;
    if (mbedtls_base64_decode(packet, sizeof(packet), &size,
            reinterpret_cast<const uint8_t*>(encoded), strlen(encoded)) || size <= 28) return false;
    memcpy(client, packet, 12);
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    const bool valid = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, requestKey, 256) == 0 &&
        mbedtls_gcm_auth_decrypt(&ctx, size-28, client, 12, challenge, 12, packet+size-16,
                                 16, packet+12, reinterpret_cast<uint8_t*>(line)) == 0;
    mbedtls_gcm_free(&ctx);
    return valid && parseCommand(doc, size-28);
}

bool sendWifi(const JsonDocument& result, const uint8_t* client) {
    const size_t len = measureJson(result);
    if (!len || result.overflowed() || len > 1536 || serializeJson(result, line, sizeof(line)) != len)
        return false;
    // Reuse the serial scratch space for the encrypted result and base64.
    auto* plain = reinterpret_cast<uint8_t*>(line);
    auto* packet = plain + 1536;
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    const bool valid = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, replyKey, 256) == 0 &&
        mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, len, challenge, 12,
                                  client, 12, plain, packet, 16, packet+len) == 0;
    mbedtls_gcm_free(&ctx);
    size_t size;
    auto* encoded = packet + len + 16;
    if (!valid || mbedtls_base64_encode(encoded, sizeof(line)-(encoded-plain), &size,
                                         packet, len+16)) return false;
    Serial.printf("{\"type\":\"wifiResult\",\"bundle\":\"%s\"}\n",
                  reinterpret_cast<const char*>(encoded));
    return true;
}

bool sendPlainWifi(const JsonDocument& result) {
    JsonDocument wrapper;
    wrapper["type"] = "wifiLocalResult";
    wrapper["result"].set(result);
    const size_t len = measureJson(wrapper);
    if (!len || wrapper.overflowed() || len >= kLineSize || serializeJson(wrapper, line, sizeof(line)) != len)
        return false;
    Serial.println(line);
    return true;
}

bool wifiJobCommand(const JsonDocument& doc, JsonDocument& result) {
    if (doc["action"] == "scan") {
        if (doc.size() != 1 || !transportWifiScan()) return false;
    } else if (doc["action"] == "join") {
        // Without a password USB only retries a saved network; with one it
        // adds or updates the profile through the same trial as the watch UI.
        const JsonDocument& request = doc;
        if ((request.size() != 2 && request.size() != 3) || !request["ssid"].is<const char*>()) return false;
        const char* password = nullptr;
        if (request.size() == 3) {
            if (!request["password"].is<const char*>()) return false;
            password = request["password"].as<const char*>();
        }
        if (!transportWifiJoin(request["ssid"].as<const char*>(), password)) return false;
    } else if (doc.size() != 2 || !doc["job"].is<uint32_t>() || !job.accepts(doc["job"])) {
        return false;
    }
    result["job"] = job.id;
    result["state"] = job.label();
    if (job.state == State::scanned) {
        JsonArray list = result["networks"].to<JsonArray>();
        for (uint8_t i = 0; i < nearby.count; ++i) {
            const auto& ap = nearby.entries[i];
            JsonArray row = list.add<JsonArray>();
            row.add(ap.ssid);
            row.add(ap.rssi);
            row.add(ap.secure);
            row.add(ap.supported);
        }
    } else if (job.state == State::joined) {
        result["index"] = job.index;
    }
    return !result.overflowed();
}

bool wifiManage(JsonDocument& request, JsonDocument& result) {
    const char* action = request["action"];
    if (!action) return false;
    result["action"] = action;
    if (!strcmp(action, "scan") || !strcmp(action, "join") || !strcmp(action, "poll"))
        return wifiJobCommand(request, result);
    if (!strcmp(action, "list") && request.size() == 1) {
        JsonArray names = result["names"].to<JsonArray>();
        for (uint8_t i = 0; i < networks.count; ++i) names.add(networks.entries[i].ssid);
    } else if ((request.size() == 2 || request.size() == 3) && request["index"].is<uint8_t>()) {
        const uint8_t index = request["index"];
        // A watch-side edit can renumber profiles between the PC's
        // confirmation dialog and this request. Check both fields atomically.
        // Legacy console commands intentionally address a slot only.
        if (request.size() == 3 && (!index || !request["ssid"].is<const char*>() ||
            networks.find(request["ssid"].as<const char*>()) != index)) return false;
        if (!transportWifiManage(action, index)) return false;
        result["index"] = index;
    } else {
        return false;
    }
    result["count"] = networks.count;
    result["preferred"] = networks.preferred;
    result["current"] = transportWifiIndex();
    return true;
}

bool clearUsbIdentity() {
    // A failed album erase must leave the management key available for retry.
    return !job.busy() && zenava::canClearUsb() && photo::clear() && prefs.clear();
}

bool wifiCommand(std::unique_ptr<JsonDocument>& doc) {
    uint8_t client[12];
    if (!openWifi(*doc, client)) return false;
    JsonDocument result;
    const char* action = (*doc)["action"];
    if (!action) return false;
    if (!strcmp(action, "unpair") && doc->size() == 1) {
        result["action"] = action;
        if (!clearUsbIdentity()) return false;
        result["photosCleared"] = true;
        const bool sent = sendWifi(result, client);
        doc->clear();
        apply(*doc, {});
        return sent;
    }
    return wifiManage(*doc, result) && sendWifi(result, client);
}

// The watch-created identity has no key shared with a computer, so keep USB
// management convenient by accepting plaintext commands only for that identity.
// Watches initialized over USB keep the authenticated wifiChallenge channel.
bool localWifiCommand(std::unique_ptr<JsonDocument>& doc) {
    if (!configured || managed) return false;
    doc->as<JsonObject>().remove("type");
    JsonDocument result;
    return wifiManage(*doc, result) && sendPlainWifi(result);
}

const char* otaStateName(ota::State state) {
    using ota::State;
    switch (state) {
        case State::Pending: return "pending";
        case State::Checking: return "checking";
        case State::Available: return "available";
        case State::InstallPending: return "install-pending";
        case State::Downloading: return "downloading";
        case State::UpToDate: return "up-to-date";
        case State::Unauthorized: return "unauthorized";
        case State::Failed: return "failed";
        case State::InstallFailed: return "install-failed";
        case State::Rebooting: return "rebooting";
    }
    return "unknown";
}

bool command(size_t len) {
    std::unique_ptr<JsonDocument> doc(new (std::nothrow) JsonDocument);
    if (!doc || !parseCommand(*doc, len)) return false;
    if ((*doc)["type"] == "status" && doc->size() == 1) {
        const auto display = displayStatus();
        const auto auth = zenava::diagnostic();
        const auto update = ota::status();
        const int refused = upgradeRefusal.load();
#ifdef VIBERING_WS175C
        const auto* running = esp_ota_get_running_partition();
#endif
        // "configured" keeps its USB meaning: a computer holds the management key.
        const int n = snprintf(line, kLineSize,
                      "{\"type\":\"status\",\"version\":\"%s\",\"configured\":%s,\"local\":%s,\"wifi\":%s,\"online\":%s,"
                      "\"boardId\":\"" VIBERING_BOARD_ID "\",\"ota\":true,"
                      "\"otaState\":\"%s\",\"otaProgress\":%u,\"otaBytes\":%u,\"otaTotal\":%u,"
                      "\"otaBytesPerSecond\":%u,\"otaRetries\":%u,\"otaError\":\"%s\",\"otaHttp\":%d,\"otaCode\":%d,"
#ifdef VIBERING_WS175C
                      "\"display\":%s,\"touch\":%s,\"pmu\":%s,\"extendedStorage\":%s,\"runningOffset\":%u,"
#endif
                      "\"screenOff\":%s,\"screenOffSeconds\":%u,\"powerKeyGuard\":%s,"
                      "\"brightness\":%u,\"vibration\":%s,\"allMessages\":%s,\"vibrationMs\":%u,"
                      "\"messageWakes\":%u,\"messageBuzzes\":%u,"
                      "\"motorErrors\":%u,\"voiceSlots\":%u,\"previewSlots\":%u,"
                      "\"phase\":\"%s\",\"wl\":%d,\"reason\":%d,\"attempts\":%u,"
                      "\"snapshots\":%u,\"uptime\":%u,\"cachedSlots\":%u,"
                      "\"rssi\":%d,\"authStage\":\"%s\",\"authHttp\":%d,\"accessRestricted\":%s,"
                      "\"photo\":%s,\"wakePhoto\":%s,\"wifiCapable\":true,\"wifiUi\":true,\"bound\":%s,\"link\":\"%s\"}\n",
                      VIBERING_VERSION, managed ? "true" : "false",
                      configured && !managed ? "true" : "false",
                      transportWifi() ? "true" : "false",
                      transportOnline() ? "true" : "false",
                      otaStateName(update.state), unsigned(update.progress), unsigned(update.bytes), unsigned(update.total),
                      unsigned(update.bytesPerSecond), unsigned(update.retries), ota::errorName(update.error),
                      update.http, update.code,
#ifdef VIBERING_WS175C
                      ws::hasDisplay() ? "true" : "false", ws::hasTouch() ? "true" : "false",
                      ws::hasPower() ? "true" : "false", wsstore::available() ? "true" : "false",
                      running ? unsigned(running->address) : 0u,
#endif
                      display.asleep ? "true" : "false", unsigned(display.timeoutSeconds),
                      display.powerKeyGuard ? "true" : "false", unsigned(display.brightness),
                      display.vibration ? "true" : "false", display.allMessages ? "true" : "false",
                      unsigned(display.vibrationMs), unsigned(display.messageWakes),
                      unsigned(display.messageBuzzes), unsigned(display.motorErrors),
                      unsigned(display.voiceSlots), unsigned(display.previewSlots),
                      phase.load(), int(WiFi.status()),
                      disconnectReason.load(), unsigned(attempts.load()),
                      unsigned(snapshots.load()), unsigned(millis()/1000),
                      unsigned(display.cachedSlots), transportRssi(), refused ? "handshake" : auth.stage(),
                      refused ? refused : auth.http, (refused || auth.restricted) ? "true" : "false",
                      display.photoReady ? "true" : "false", display.wakePhoto ? "true" : "false",
                      zenava::bound() ? "true" : "false",
                      transportOnline() ? "zenava" : "offline");
        if (n <= 0 || size_t(n) >= kLineSize) return false;
        Serial.write(reinterpret_cast<const uint8_t*>(line), size_t(n));
#ifdef VIBERING_WS175C
    } else if ((*doc)["type"] == "flashDiagnostics" && doc->size() == 1) {
        if (!flashdiag::encode(line, kLineSize)) return false;
        Serial.println(line);
#endif
    } else if ((*doc)["type"] == "diagnostics" && doc->size() == 1) {
        if (!wsdiag::encode(line, kLineSize)) return false;
        Serial.println(line);
    } else if (!ready) {
        return false;
    } else if ((*doc)["type"] == "photoInfo" && doc->size() == 1) {
        Serial.printf("{\"type\":\"photoInfo\",\"present\":%s,\"width\":%u,\"height\":%u,"
                      "\"bytes\":%u,\"format\":%u,\"crc32\":%u,\"count\":%u,\"capacity\":%u}\n",
                      photo::ready() ? "true" : "false", unsigned(photo::width),
                      unsigned(photo::height), unsigned(photo::payloadSize),
                      unsigned(photo::formatRgb565), unsigned(photo::activeCrc()),
                      photo::count(), photo::capacity());
    } else if (!configured && photoEdit(*doc)) {
        return false;  // USB photo edits need a management identity, USB or watch-created
    } else if (photo::cloudUploadActive() && photoEdit(*doc) && (*doc)["type"] != "photoClear") {
        return false;  // USB must not append to, commit, or abort the cloud upload.
#ifdef VIBERING_WS175C
    } else if ((*doc)["type"] == "photoDial" && doc->size() == 3 &&
               (*doc)["crc32"].is<uint32_t>() && (*doc)["data"].is<const char*>()) {
        const JsonString data = (*doc)["data"].as<JsonString>();
        const uint32_t crc = (*doc)["crc32"].as<uint32_t>();
        if (!wake_dial::set(data.c_str(), data.size(), crc)) return false;
        Serial.printf("{\"type\":\"photoDialSaved\",\"crc32\":%u}\n", unsigned(crc));
    } else if ((*doc)["type"] == "photoDialClear" && doc->size() == 1) {
        if (!wake_dial::clear()) return false;
        Serial.println("{\"type\":\"photoDialCleared\"}");
#endif
    } else if ((*doc)["type"] == "photoBegin" && doc->size() == 3 &&
               (*doc)["length"].is<uint32_t>() && (*doc)["crc32"].is<uint32_t>()) {
        const uint32_t length = (*doc)["length"].as<uint32_t>();
        const uint32_t crc = (*doc)["crc32"].as<uint32_t>();
        if (!photo::uploadBegin(length, crc)) return false;
        Serial.printf("{\"type\":\"photoReady\",\"chunk\":2304,\"bytes\":%u}\n",
                      unsigned(photo::payloadSize));
    } else if ((*doc)["type"] == "photoChunk" && doc->size() == 3 &&
               (*doc)["offset"].is<uint32_t>() && (*doc)["data"].is<const char*>()) {
        const char* encoded = (*doc)["data"].as<const char*>();
        const size_t encodedLength = strlen(encoded);
        if (encodedLength == 0 || encodedLength > 3200) return false;
        uint8_t decoded[2400];
        size_t decodedLength = 0;
        if (mbedtls_base64_decode(decoded, sizeof(decoded), &decodedLength,
                                  reinterpret_cast<const uint8_t*>(encoded), encodedLength) != 0 ||
            !decodedLength || !photo::uploadChunk((*doc)["offset"].as<uint32_t>(), decoded, decodedLength))
            return false;
        Serial.printf("{\"type\":\"photoChunk\",\"received\":%u}\n",
                      unsigned(photo::uploadReceived()));
    } else if ((*doc)["type"] == "photoCommit" && doc->size() == 1) {
        if (!photo::uploadCommit()) return false;
        Serial.printf("{\"type\":\"photoSaved\",\"bytes\":%u,\"crc32\":%u}\n",
                      unsigned(photo::payloadSize), unsigned(photo::activeCrc()));
    } else if ((*doc)["type"] == "photoAbort" && doc->size() == 1) {
        photo::uploadAbort();
        Serial.println("{\"type\":\"photoAborted\"}");
    } else if ((*doc)["type"] == "photoClear" && doc->size() == 1) {
        if (!photo::clear()) return false;
        Serial.println("{\"type\":\"photoCleared\"}");
    } else if ((*doc)["type"] == "wifiChallenge" && doc->size() == 1) {
        if (!wifiReady) return false;
        esp_fill_random(challenge, sizeof(challenge));
        challenged = true;
        challengedAt = millis();
        Serial.print("{\"type\":\"wifiChallenge\",\"nonce\":\"");
        for (uint8_t b : challenge) Serial.printf("%02x", b);
        Serial.println("\"}");
    } else if ((*doc)["type"] == "wifi") {
        return wifiCommand(doc);
    } else if ((*doc)["type"] == "wifiLocal") {
        return localWifiCommand(doc);
    } else if (!configured && (*doc)["type"] == "unpair" && doc->size() == 1) {
        if (!clearUsbIdentity()) return false;
        doc->clear();
        apply(*doc, {});
        Serial.println("{\"type\":\"unpaired\"}");
    } else {
        // USB initialization installs the management key only. Wi-Fi names and
        // passwords are entered later on the watch and are never accepted here.
        // It may replace a key the watch created itself, but only while the
        // watch is unbound: the binding record is sealed under the old key.
        // Networks added on the watch stay; their passwords never leave it.
        if (managed || job.busy() || !zenava::canClearUsb() || !validPair(*doc)) return false;
        Profiles saved = networks;
        const bool stored = writeSaved(*doc, saved);
        if (stored) apply(*doc, saved);
        mbedtls_platform_zeroize(&saved, sizeof(saved));
        if (!stored) return false;
        Serial.println("{\"type\":\"paired\"}");
    }
    return true;
}

void readSerial() {
    static bool overflow = false;
    for (unsigned i = 0; i < 512 && Serial.available(); ++i) {
        int c = Serial.read();
        if (c < 0) break;
        if (c == '\n') {
            const size_t used = serialUsed;
            serialUsed = 0;
            if (overflow || (used && !command(used))) Serial.println("{\"type\":\"error\"}");
            mbedtls_platform_zeroize(line, sizeof(line));
            overflow = false;
            break;
        }
        if (serialUsed == kLineSize || c == 0) overflow = true;
        else if (!overflow) line[serialUsed++] = static_cast<char>(c);
    }
}

bool personal(wifi_auth_mode_t mode) {
    return mode == WIFI_AUTH_WPA2_PSK || mode == WIFI_AUTH_WPA_WPA2_PSK ||
           mode == WIFI_AUTH_WPA2_WPA3_PSK;
}

// Called by the network task both inside and outside the socket poll loop.
// The scan can outlive a session; never restart it just because a socket closed.
void scanStep() {
    static wifi_radio::ScanSchedule scan{};
    const uint32_t attempt = wifiAttempt.load();
    const bool connected = WiFi.status() == WL_CONNECTED;
    if (!scan.ready(millis(), attempt, connected, disconnectReason.load())) return;

    // Work::Scan holds off the next reconnect. Let the current one finish;
    // disconnecting and immediately rescanning can stall the radio instead.
    const int count = scan.running ? WiFi.scanComplete()
                                   : WiFi.scanNetworks(true, false, false, 300);
    if (count == WIFI_SCAN_RUNNING) {
        scan.running = true;
        return;
    }
    const bool rejected = !scan.running && count < 0;
    if (scan.running && count < 0) esp_wifi_scan_stop();
    for (int i = 0; i < count; ++i) {
        const auto* ap = static_cast<const wifi_ap_record_t*>(WiFi.getScanInfoByIndex(i));
        if (!ap) continue;
        nearby.add(wifi_radio::recordName(ap->ssid), ap->rssi,
                   ap->authmode != WIFI_AUTH_OPEN, personal(ap->authmode));
    }
    WiFi.scanDelete();
    if (!nearby.count && scan.retry(millis(), attempt, connected, rejected)) return;
    scan = {};
    work.store(count < 0 ? Work::ScanError : Work::Scanned);
}

bool runSession(bool& incompatible) {
    static uint32_t nextId = 0;
    if (++nextId == 0) ++nextId;
    const uint32_t id = nextId;
    phase.store("tls");
    WS_TRACE("ws.open", id, WiFi.RSSI());
    companion::Socket ws;
    const bool opened = ws.open();
    upgradeRefusal.store(ws.refusedHttp);
    if (!opened || pending.load() || ota::pending() || zenava::interrupt()) {
        WS_TRACE("ws.handshake", opened, ws.refusedHttp);
        return false;
    }
    phase.store("hello");
    char hello[320];
    const bool sent = companion::hello(hello, zenava::token(), VIBERING_BOARD_ID, VIBERING_VERSION)
                      && ws.send(hello);
    mbedtls_platform_zeroize(hello, sizeof(hello));
    if (!sent) { WS_TRACE("ws.hello_failed"); return false; }

    const uint32_t start = millis();
    uint32_t lastPing = start;
    uint32_t lastPcm = start - voice::catchUpMs;
    wsdiag::RateLimit slowWrites;
    bool welcomed = false, snapshot = false;
    lastRx.store(start);
    session.store(id);
    auto valid = [&]() {
        return !pending.load() && !ota::pending() && !reconnectRequested.load() && radioIndex.load() &&
               work.load() != Work::Join && WiFi.status() == WL_CONNECTED &&
               !zenava::interrupt() && rejectedSession.load() != id;
    };
    while (valid()) {
        const uint32_t now = millis();
        if ((!welcomed && now - start > 10000) || (!snapshot && now - start > 30000) ||
            now - lastRx.load() >= companion::timeout) {
            WS_TRACE("ws.timeout", now-start, now-lastRx.load());
            break;
        }
        if (now - lastPing >= companion::heartbeat) {
            if (!ws.send(R"({"type":"ping"})")) { WS_TRACE("ws.ping_failed"); break; }
            lastPing = now;
        }
        if (work.load() == Work::Scan) scanStep();
        String message;
        if (!ws.poll(message)) {
            WS_TRACE("ws.read_end", ws.closeCode, millis()-lastRx.load());
            break;
        }
        if (!valid()) break;
        if (!message.isEmpty()) {
            JsonDocument filter, envelope;
            filter["type"] = true;
            filter["v"] = true;
            if (deserializeJson(envelope, message, DeserializationOption::Filter(filter)) ||
                !envelope["type"].is<const char*>()) {
                WS_TRACE("ws.invalid_json", message.length());
                break;
            }
            lastRx.store(millis());
            const bool first = envelope["type"] == "welcome";
            const bool update = envelope["type"] == "snapshot";
            if (first) {
                if (welcomed || !envelope["v"].is<int>() || envelope["v"].as<int>() != 1) {
                    WS_TRACE("ws.bad_welcome");
                    break;
                }
                welcomed = true;
                zenava::welcomed();
                phase.store("sync");
            } else if (update) {
                if (!welcomed) { WS_TRACE("ws.early_snapshot"); break; }
                if (!snapshot) WS_TRACE("ws.online", id, WiFi.RSSI());
                snapshot = true;
                snapshots.fetch_add(1);
                phase.store("online");
            }
            if (first || update || (snapshot && envelope["type"] == "ack") ||
                photo::isReply(snapshot, envelope["type"])) {
                Frame* frame = new (std::nothrow) Frame{id, update, std::move(message), nullptr, 0};
                if (!frame || xQueueSend(incoming, &frame, 0) != pdTRUE) {
                    WS_TRACE("ws.incoming_failed", !frame, uxQueueMessagesWaiting(incoming));
                    delete frame;
                    break;
                }
            }
        }
        Frame* next;
        // A delayed TLS write can leave a whole queue of PCM. Pace the
        // drain without sleeping through incoming messages or reordering
        // audio.end ahead of its last frame. Only this task dequeues.
        if (xQueuePeek(outgoing, &next, 0) == pdTRUE && next->id == id && next->audio &&
            millis()-lastPcm < voice::catchUpMs) {
            vTaskDelay(1);
            continue;
        }
        if (xQueueReceive(outgoing, &next, 0) == pdTRUE) {
            std::unique_ptr<Frame> frame(next);
            if (frame->id == id) {
                // Never drop a current-session PCM frame and then send its
                // audio.end if Wi-Fi recovers before the next loop check.
                if (!snapshot || !valid()) break;
                const uint32_t writing = millis();
                if (frame->audio) lastPcm = writing;
                if (frame->audio ? !ws.send(2, frame->audio.get(), frame->length)
                                 : !ws.send(frame->text.c_str())) {
                    const uint32_t elapsed = millis()-writing;
                    WS_TRACE("ws.write_failed", bool(frame->audio), elapsed);
                    if (frame->audio) {
                        const int error = ws.writeError();
                        const auto queued = uxQueueMessagesWaiting(outgoing);
                        WS_TRACE("pcm.write_error", error, queued);
#ifdef VIBERING_WS175C
                        flashdiag::audioWrite(elapsed, error, queued);
#endif
                    }
                    break;
                }
                const uint32_t done = millis();
                if (done-writing >= 200 && slowWrites.allow(done))
                    WS_TRACE("ws.slow_write", done-writing, uxQueueMessagesWaiting(outgoing));
            }
        }
        vTaskDelay(1);
    }
    session.store(0);
    WS_TRACE("ws.end", id, uxQueueMessagesWaiting(outgoing));
    WS_TRACE("ws.link", WiFi.status(), disconnectReason.load());
    Frame* stale;
    while (xQueueReceive(outgoing, &stale, 0) == pdTRUE) delete stale;
    // A network loss can keep a read-only preview; an authorization failure cannot.
    if (ws.closeCode == 4410 || ws.closeCode == 4401 || ws.closeCode == 4403)
        scopeReset.store(true);
    if (ws.closeCode == 4401) zenava::unauthorized();
    if (ws.closeCode == 4406) incompatible = true;
    return snapshot;
}

void beginStation(const wifi_profiles::Network& target) {
    phase.store("wifi");
    wifiAttempt.store(millis());
    disconnectReason.store(0);
    attempts.fetch_add(1);
    // Arduino silently uses OPEN when the password is empty, even with
    // setMinSecurity(). Never do that for a legacy pair record.
    if (strlen(target.password) < 8) return;
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);
    WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
    WiFi.setMinSecurity(WIFI_AUTH_WPA2_PSK);
    WiFi.begin(target.ssid, target.password);
}

void joinWifi(bool preferred, uint8_t restore = 0) {
    wifi_profiles::Network target{};
    portENTER_CRITICAL(&wifiMux);
    const uint8_t next = restore ? restore : networks.next(preferred ? 0 : radioIndex.load());
    if (next) target = networks.entries[next - 1];
    radioIndex.store(next);
    portEXIT_CRITICAL(&wifiMux);
    if (next) beginStation(target);
    mbedtls_platform_zeroize(&target, sizeof(target));
}

void trialStep(Work step) {
    static uint8_t previous;
    static uint32_t before;
    if (step == Work::Join) {
        previous = radioIndex.exchange(0);
        // Discard the driver's volatile config too. In particular, an old
        // lease on the same SSID cannot validate a changed password.
        if (WiFi.mode(WIFI_OFF)) {
            before = ipEvents.load();
            beginStation(trial.target);
            work.store(Work::Testing);
            return;
        }
    } else if (step == Work::Testing) {
        wifi_ap_record_t ap{};
        if (WiFi.status() == WL_CONNECTED && esp_wifi_sta_get_ap_info(&ap) == ESP_OK &&
            trial.verified(wifi_radio::recordName(ap.ssid), personal(ap.authmode),
                           uint32_t(WiFi.localIP()), ipEvents.load() != before)) {
            work.store(Work::Verified);
            return;
        }
        if (millis() - wifiAttempt.load() < connection::wifiInterval) return;
    }
    // Both a failed trial and an NVS failure restore the original slot,
    // which may differ from the preferred network. Resume rotation normally.
    WiFi.mode(WIFI_OFF);
    joinWifi(true, previous);
    work.store(step == Work::Rollback ? Work::SaveError : Work::Failed);
}

void networkTask(void*) {
    WiFi.persistent(false);
    WiFi.setHostname(deviceName);
    WiFi.onEvent([](arduino_event_id_t event, arduino_event_info_t info) {
        if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
            disconnectReason.store(info.wifi_sta_disconnected.reason);
#ifdef VIBERING_WS175C
            flashdiag::wifi(info.wifi_sta_disconnected.reason);
#endif
            WS_TRACE("wifi.down", info.wifi_sta_disconnected.reason);
        } else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
            disconnectReason.store(0);
            ipEvents.fetch_add(1);
            WS_TRACE("wifi.up", attempts.load());
        }
    });
    bool clockStarted = false, incompatible = false;
    uint32_t authNetwork = 0;
    wifi_profiles::Link link{};
    companion::Backoff backoff{};
    auto resetLink = [&]() {
        retryDelay.store(0);
        upgradeRefusal.store(0);
        backoff = {};
        link = {};
    };
    for (;;) {
        if (pending.exchange(false)) {
            if (WiFi.getMode() & WIFI_MODE_STA) WiFi.disconnect(true, true);
            radioIndex.store(0);
            resetLink();
            phase.store("idle");
            attempts.store(0);
            disconnectReason.store(0);
            clockStarted = false;
        }
        if (ota::pending() && (!wifiCount.load() || WiFi.status() != WL_CONNECTED)) ota::offline();
        const Work step = work.load();
        if (step != Work::None) {
            if (step == Work::Scan) {
                scanStep();
            } else if (step == Work::Join || step == Work::Testing || step == Work::Rollback) {
                if (step == Work::Join) resetLink();
                trialStep(step);
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        // Only this task touches the radio and socket. A healthy Wi-Fi link
        // stays up; an offline station gets a fresh attempt without erasing APs.
        const bool manual = reconnectRequested.exchange(false);
        if (manual) {
            retryDelay.store(0);
            backoff = {};
            incompatible = false;
            if (time(nullptr) < 1704067200) clockStarted = false;
        }
        if (wifiCount.load()) {
            const bool connected = WiFi.status() == WL_CONNECTED;
            const bool lost = !connected && link.associated;
            const bool needsCloud = time(nullptr) < 1704067200 || ota::pending() || zenava::ready();
            if (!radioIndex.load() ||
                (connected && needsCloud && !incompatible && link.stalled(millis(), wifiCount.load())) ||
                (!connected && (manual || lost || millis() - wifiAttempt.load() >= connection::wifiInterval))) {
                if (WiFi.getMode() & WIFI_MODE_STA) WiFi.disconnect(false, false);
                joinWifi(manual || (lost && link.hadSnapshot));
                resetLink();
            } else if (!connected) {
                phase.store("wifi");
            } else {
                link.connected(millis());
                if (!clockStarted) {
                    configTime(0, 0, "pool.ntp.org", "time.cloudflare.com", "time.google.com");
                    clockStarted = true;
                }
                if (time(nullptr) < 1704067200) phase.store("clock");
                else {
                    if (ota::pending()) {
                        phase.store("ota");
                        ota::tick();
                    }
                    const uint32_t network = ipEvents.load();
                    zenava::tick(manual || authNetwork != network);
                    authNetwork = network;
                    if (!zenava::ready()) {
                        phase.store("binding");
                        resetLink();
                    } else if (incompatible) {
                        phase.store("version");
                    } else if (!pending.load() && !ota::pending() && work.load() == Work::None &&
                               millis() - wsAttempt.load() >= retryDelay.load()) {
                        const bool snapshot = runSession(incompatible);
                        // An explicit update check releases the socket for HTTPS.
                        // Resume immediately after the check, without failure backoff.
                        if (ota::pending()) {
                            resetLink();
                            continue;
                        }
                        link.sessionEnded(millis(), snapshot);
                        if (snapshot) backoff = {};
                        wsAttempt.store(millis());
                        retryDelay.store(backoff.delayMs(esp_random()));
                        phase.store("retry");
                    }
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
    outgoing = xQueueCreate(12, sizeof(Frame*));
    if (!incoming || !outgoing || !prefs.begin("watch-net", false)) return;
    ota::begin();
    // Retire persisted screen labels and obsolete routing before displaying
    // anything. Only network profiles and the USB management key may migrate.
    for (const char* key : {"home", "route"}) if (prefs.isKey(key)) prefs.remove(key);
    Profiles saved{};
    JsonDocument doc;
    if (prefs.isKey(kKey) && readSaved(doc) && wifi_profiles::unpack(doc, saved)) {
        const bool legacy = wifi_profiles::stripEndpoint(doc);
        if (validIdentity(doc) && (!legacy || writeSaved(doc, saved))) apply(doc, saved);
    }
    // Never replace a record that exists but cannot be read: the binding
    // is sealed under its key.
    if (!configured && !prefs.isKey(kKey)) createLocal();
    zenava::begin();  // restore only after apply() has loaded the USB identity
    ready = xTaskCreate(networkTask, "watch-net", 24576, nullptr, 1, nullptr) == pdPASS;
    mbedtls_platform_zeroize(line, sizeof(line));
}

void transportLoop() {
    finishRadioWork();
    readSerial();
    if (scopeReset.exchange(false)) onCompanionScopeReset();
    Frame* frame;
    for (int i = 0; ready && i < 3 && xQueueReceive(incoming, &frame, 0) == pdTRUE; ++i) {
        const uint32_t received = lastRx.load();
        if (job.state != State::joining && radioIndex.load() && !pending.load() &&
            !reconnectRequested.load() && rejectedSession.load() != frame->id &&
            frame->id == session.load() && millis() - received < companion::timeout) {
            if (frame->snapshot) displayedSession = frame->id;
            if (!onCompanionMessage(frame->text)) {
                WS_TRACE("ws.rejected", frame->snapshot, frame->text.length());
                displayedSession = 0;
                rejectedSession.store(frame->id);
            }
        }
        delete frame;
    }
}

bool transportOnline() {
    const uint32_t received = lastRx.load();
    return displayedSession && radioIndex.load() && !pending.load() && !reconnectRequested.load() &&
           rejectedSession.load() != displayedSession &&
           displayedSession == session.load() &&
           millis() - received < companion::timeout && WiFi.status() == WL_CONNECTED;
}

bool transportConfigured() {
    return configured;
}

bool transportWifi() { return configured && !pending.load() && radioIndex.load() && WiFi.status() == WL_CONNECTED; }
int transportRssi() { return transportWifi() ? WiFi.RSSI() : 0; }
bool transportRestricted() { return upgradeRefusal.load() || zenava::diagnostic().restricted; }
uint8_t transportWifiCount() { return wifiCount.load(); }
uint8_t transportWifiIndex() { return transportWifi() ? radioIndex.load() : 0; }
int transportReason() { return disconnectReason.load(); }

void transportWifiView(WifiView& out) {
    out = {};
    out.state = job.label();
    out.job = job.id;
    out.saved = networks.count;
    out.preferred = networks.preferred;
    out.current = transportWifiIndex();
    for (uint8_t i = 0; i < out.saved; ++i) {
        const char* name = networks.entries[i].ssid;
        if (wifi_radio::validName(name)) {
            strcpy(out.names[i], name);
            strcpy(out.secrets[i], networks.entries[i].password);
        }
    }
    if (job.state == State::scanning) return;  // radio owns the list
    out.count = nearby.count;
    for (uint8_t i = 0; i < out.count; ++i) {
        out.nearby[i] = nearby.entries[i];
        out.nearby[i].saved = networks.find(out.nearby[i].ssid);
    }
}

uint32_t transportWifiScan() {
    if (!wifiAvailable()) return 0;
    nearby = {};
    job.start(State::scanning);
    work.store(Work::Scan);
    return job.id;
}

uint32_t transportWifiJoin(const char* ssid, const char* password) {
    if (!wifiAvailable()) return 0;
    job.start(trial.prepare(networks, nearby, ssid, password));
    if (job.state == State::joining) {
        displayedSession = 0;
        work.store(Work::Join);
    }
    return job.id;
}

bool transportWifiManage(const char* action, uint8_t index) {
    if (!action || !wifiAvailable()) return false;
    Profiles saved = networks;
    const bool prefer = !strcmp(action, "prefer");
    const bool edited = prefer ? saved.prefer(index) : !strcmp(action, "remove") && saved.remove(index);
    // Change the retry order immediately when offline, but don't tear down
    // a healthy connection solely because its priority changed.
    const bool ok = edited && saveProfiles(saved, prefer && !transportWifi());
    mbedtls_platform_zeroize(&saved, sizeof(saved));
    if (ok) job.reset();  // a previous joined index may no longer be valid
    return ok;
}

bool transportReconnecting() {
    if (reconnectRequested.load()) return true;
    if (manualActive && (transportOnline() || millis() - manualAt >= 2000)) manualActive = false;
    return manualActive;
}

bool transportReconnect() {
    if (!wifiAvailable() || transportReconnecting()) return false;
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
        wifi ? retryDelay.load() : connection::wifiInterval);
    return connection::describe(configured, transportReconnecting(), wifi, transportOnline(),
                                zenava::bound(), phase.load(), transportReason(), seconds,
                                transportRestricted());
}

bool transportSend(const String& text) {
    return transportOnline() && text.length() && text.length() <= companion::maxUp &&
           enqueue(outgoing, displayedSession, false, text.c_str(), text.length());
}

bool transportAudio(const uint8_t* data, size_t length) {
    if (!transportOnline() || !data || length != companion::pcmBytes ||
        !companion::canQueuePcm(uxQueueSpacesAvailable(outgoing)))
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
