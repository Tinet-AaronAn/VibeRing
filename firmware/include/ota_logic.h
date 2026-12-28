#pragma once

#include "board_identity.h"
#include "ota.h"
#include "zenava_auth_logic.h"

#include <ArduinoJson.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace ota {
namespace logic {

constexpr char kManifestPath[] = "/api/companions/firmware/" VIBERING_BOARD_ID "/latest";
constexpr size_t kVersionSize = sizeof(Status::version);
constexpr size_t kPathSize = 256;
constexpr size_t kSha256HexSize = 65;  // 64 hex chars + NUL
// default_16MB.csv gives 6.25 MiB per OTA app slot; keep a safe ceiling.
constexpr uint32_t kMaxFirmwareSize = 6u * 1024u * 1024u;

struct Result {
    Error error;
    int http, code;
    Result(Error e = Error::None, int status = 0, int detail = 0)
        : error(e), http(status), code(detail) {}
    bool transient() const {
        if (error == Error::Http)
            return http == 408 || http == 429 || (http >= 500 && http < 600);
        return error == Error::Offline || error == Error::Tls || error == Error::Request ||
               error == Error::Timeout || error == Error::Disconnected;
    }
};

// The clock and retry budget belong to the whole transaction, not a new
// connection. Give larger images proportionally more time (8 KiB/s minimum).
struct Budget {
    int64_t deadline;
    uint8_t retries;
    explicit Budget(int64_t now, uint8_t used = 0) : deadline(now + 60000), retries(used) {}
    void download(int64_t now, uint32_t size) {
        deadline = now + 90000 + int64_t(size) * 1000 / 8192;
    }
    uint32_t retryDelay(Result failure, int64_t now) {
        if (!failure.transient() || retries >= 3) return 0;
        const uint32_t ms = 1000u << retries;
        if (now + ms >= deadline) return 0;
        ++retries;
        return ms;
    }
};

struct Version {
    uint32_t parts[4] = {0, 0, 0, 0};
    uint8_t count = 0;
};

inline bool parseVersion(const char* text, Version& out) {
    out = {};
    if (!text || !*text) return false;
    const char* p = text;
    while (*p) {
        if (out.count >= 4 || *p < '0' || *p > '9') return false;
        if (*p == '0' && p[1] >= '0' && p[1] <= '9') return false;
        uint32_t value = 0;
        while (*p >= '0' && *p <= '9') {
            const uint32_t digit = static_cast<uint32_t>(*p++ - '0');
            if (value > (UINT32_MAX - digit) / 10u) return false;
            value = value * 10u + digit;
        }
        out.parts[out.count++] = value;
        if (*p == '.') {
            ++p;
            if (!*p) return false;
        } else if (*p) {
            return false;
        }
    }
    return out.count > 0;
}

inline int compareVersion(const Version& a, const Version& b) {
    for (int i = 0; i < 4; ++i) {
        if (a.parts[i] != b.parts[i]) return a.parts[i] < b.parts[i] ? -1 : 1;
    }
    return 0;
}

inline bool isNewer(const char* current, const char* candidate) {
    Version cur{}, next{};
    return parseVersion(current, cur) && parseVersion(candidate, next) &&
           compareVersion(cur, next) < 0;
}

inline bool validSha256(const char* hex) {
    if (!hex || strlen(hex) != kSha256HexSize - 1) return false;
    for (size_t i = 0; i < kSha256HexSize - 1; ++i) {
        const char c = hex[i];
        const bool ok = (c >= '0' && c <= '9') ||
                        (c >= 'a' && c <= 'f') ||
                        (c >= 'A' && c <= 'F');
        if (!ok) return false;
    }
    return true;
}

inline bool equalSha256(const char* a, const char* b) {
    if (!validSha256(a) || !validSha256(b)) return false;
    uint8_t diff = 0;
    for (size_t i = 0; i < kSha256HexSize - 1; ++i) {
        auto lower = [](char c) -> uint8_t {
            return static_cast<uint8_t>((c >= 'A' && c <= 'F') ? (c - 'A' + 'a') : c);
        };
        diff |= static_cast<uint8_t>(lower(a[i]) ^ lower(b[i]));
    }
    return diff == 0;
}

// Accept only the canonical path for this build and release, optionally
// qualified with the same HTTPS origin. Never send a server-supplied path.
inline bool firmwarePath(const char* url, const char* version, char (&out)[kPathSize]) {
    out[0] = 0;
    Version parsed{};
    if (!url || !parseVersion(version, parsed) || parsed.count != 3 ||
        strlen(version) >= kVersionSize) return false;
    const char* path = url;
    if (*url != '/') {
        const size_t hostLen = sizeof(zenava::auth::kHost) - 1;
        if (strncmp(url, "https://", 8) != 0 ||
            strncmp(url + 8, zenava::auth::kHost, hostLen) != 0)
            return false;
        const char* suffix = url + 8 + hostLen;
        if (strncmp(suffix, ":443/", 5) == 0) path = suffix + 4;
        else if (*suffix == '/') path = suffix;
        else return false;
    }
    const int n = snprintf(out, sizeof(out),
        "/firmware/" VIBERING_BOARD_ID "/VibeRing-v%s-" VIBERING_BOARD_ID "-ota.bin", version);
    return n > 0 && size_t(n) < sizeof(out) && strcmp(path, out) == 0;
}

struct Manifest {
    char version[kVersionSize] = {};
    char path[kPathSize] = {};
    char sha256[kSha256HexSize] = {};
    uint32_t size = 0;
};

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

inline bool parseManifest(const char* data, size_t len, Manifest& out) {
    out = {};
    if (!data || !len) return false;
    JsonDocument doc;
    Reader reader{data, data + len};
    if (deserializeJson(doc, reader, DeserializationOption::NestingLimit(4)) ||
        !doc.is<JsonObject>())
        return false;
    while (reader.p < reader.end) {
        const char c = *reader.p++;
        if (c != ' ' && c != '\r' && c != '\n' && c != '\t') return false;
    }
    for (JsonPairConst item : doc.as<JsonObjectConst>()) {
        if (!item.value().is<const char*>()) continue;
        const JsonString s = item.value().as<JsonString>();
        if (s.size() != strlen(s.c_str())) return false;
    }
    if (!doc["boardId"].is<const char*>() ||
        strcmp(doc["boardId"].as<const char*>(), VIBERING_BOARD_ID) != 0 ||
        !doc["version"].is<const char*>() ||
        !doc["url"].is<const char*>() ||
        !doc["sha256"].is<const char*>() ||
        !doc["size"].is<uint32_t>())
        return false;

    const char* ver = doc["version"].as<const char*>();
    const char* url = doc["url"].as<const char*>();
    const char* sha = doc["sha256"].as<const char*>();
    const uint32_t size = doc["size"].as<uint32_t>();

    if (!firmwarePath(url, ver, out.path)) return false;
    if (!validSha256(sha)) return false;
    if (size == 0 || size > kMaxFirmwareSize) return false;

    strcpy(out.version, ver);
    strcpy(out.sha256, sha);
    out.size = size;
    return true;
}

struct Flow : Status {
    bool manual = false;

    bool shouldCheck() const { return state == State::Pending; }
    bool pending() const { return shouldCheck() || state == State::InstallPending; }
    bool busy() const { return state == State::Checking || state == State::Downloading; }

    bool requestCheck() {
        if (pending() || busy() || installing() || state == State::Available) return false;
        static_cast<Status&>(*this) = Status{};
        manual = true;
        return true;
    }

    bool requestInstall() {
        if (state != State::Available) return false;
        state = State::InstallPending;
        return true;
    }

    void start() {
        if (shouldCheck()) state = State::Checking;
        else if (state == State::InstallPending) state = State::Downloading;
    }

    bool onManifest(const char* currentVersion, const Manifest& manifest) {
        if (state != State::Checking) return false;
        if (isNewer(currentVersion, manifest.version)) {
            strcpy(version, manifest.version);
            total = manifest.size;
            state = manual ? State::Available : State::Downloading;
            progress = 0;
            return !manual;
        }
        state = State::UpToDate;
        return false;
    }

    void onProgress(uint32_t written, uint32_t total) {
        if (state != State::Downloading || !total) return;
        bytes = written;
        this->total = total;
        const uint64_t pct = (static_cast<uint64_t>(written) * 100u) / total;
        progress = static_cast<uint8_t>(pct > 100u ? 100u : pct);
    }

    void onComplete() {
        if (state == State::Downloading) {
            progress = 100;
            state = State::Rebooting;
        }
    }

    void report(Result result, uint8_t attempts) {
        error = result.error;
        code = result.code;
        http = result.http;
        retries = attempts;
        if (error != Error::None) bytesPerSecond = 0;
    }

    void onFail(int http = 0, Error reason = Error::Offline, int detail = 0) {
        report(Result(reason, http, detail), retries);
        if (http == 401 || http == 403) state = State::Unauthorized;
        else state = installing() ? State::InstallFailed : State::Failed;
    }

    void offline() {
        // Never carry a manual install across a later reconnect.
        if (manual && pending()) onFail();
    }
};

}  // namespace logic
}  // namespace ota
