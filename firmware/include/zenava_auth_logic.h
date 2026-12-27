#pragma once

#include <stdint.h>
#include <string.h>

namespace zenava {
namespace auth {
constexpr char kHost[] = "zenava-harness-dev.hs-sh.tinetcloud.com";
constexpr size_t kTokenSize = 44;  // 43 base64url characters + NUL
constexpr size_t kUserSize = 33;
constexpr size_t kDeviceSize = 1025;
constexpr size_t kFormSize = 4097;

// mbedtls_x509_time uses UTC fields. Avoid time_t overflow for CA dates
// beyond 2038; check every certificate, including both validity boundaries.
template<class Date>
int64_t stamp(const Date& t) {
    const int64_t date = int64_t(t.year) * 10000 + t.mon * 100 + t.day;
    return date * 1000000 + t.hour * 10000 + t.min * 100 + t.sec;
}

template<class Certificate, class Date>
bool validChainDates(const Certificate* cert, const Date& utc) {
    if (!cert) return false;
    const int64_t now = stamp(utc);
    for (; cert; cert = cert->next)
        if (now < stamp(cert->valid_from) || now > stamp(cert->valid_to)) return false;
    return true;
}

inline bool sameOrigin(const char* url) {
    if (!url || strncmp(url, "wss://", 6) || strncmp(url + 6, kHost, sizeof(kHost) - 1))
        return false;
    const char* suffix = url + 6 + sizeof(kHost) - 1;
    return !strcmp(suffix, "/v1/device") || !strcmp(suffix, ":443/v1/device");
}

inline bool alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

inline bool validToken(const char* value) {
    if (!value || strlen(value) != kTokenSize - 1) return false;
    for (; *value; ++value)
        if (!alnum(*value) && *value != '-' && *value != '_') return false;
    return true;
}

inline bool validCodes(const char* user, const char* device) {
    if (!user || !*user || strlen(user) >= kUserSize || !device || !*device ||
        strlen(device) >= kDeviceSize || !strcmp(user, device)) return false;
    for (; *user; ++user)
        if (!alnum(*user) && *user != '-') return false;
    return true;
}

enum class Action { None, Device, Poll, Refresh, Revoke };

// Fixed labels only: never expose response bodies, short codes or credentials.
struct Diagnostic {
    Action action = Action::None;
    int http = 0;
    bool restricted = false;

    const char* stage() const {
        switch (action) {
            case Action::Device: return "device";
            case Action::Poll: return "poll";
            case Action::Refresh: return "refresh";
            case Action::Revoke: return "revoke";
            default: return "none";
        }
    }
};

// Encode opaque values bytewise. Even a device_code containing '+', '&' or
// percent escapes must be submitted as one field, never interpreted as a URL.
inline bool form(char (&out)[kFormSize], Action action, const char* secret) {
    if (action == Action::Revoke) {
        out[0] = 0;
        return true;
    }
    if (action == Action::Device) {
        strcpy(out, "client_id=vibering&name=VibeRing&scope=status+preview+prompt+pcm+approval+answer");
        return true;
    }
    if (!secret || !*secret) return false;
    if (action == Action::Poll)
        strcpy(out, "client_id=vibering&grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code&device_code=");
    else if (action == Action::Refresh)
        strcpy(out, "client_id=vibering&grant_type=refresh_token&refresh_token=");
    else return false;
    const char hex[] = "0123456789ABCDEF";
    size_t n = strlen(out);
    while (*secret) {
        const unsigned char c = *secret++;
        if (alnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            if (n + 1 >= sizeof(out)) return false;
            out[n++] = c;
        } else {
            if (n + 3 >= sizeof(out)) return false;
            out[n++] = '%';
            out[n++] = hex[c >> 4];
            out[n++] = hex[c & 15];
        }
    }
    out[n] = 0;
    return true;
}

// All times are monotonic milliseconds; SNTP adjustments cannot extend a
// pairing or make a rotated access token usable again.
struct Flow {
    bool bound = false, revoking = false;
    bool triedRefresh = false, recovering = false;
    int64_t refreshAt = 0, deadline = 0, interval = 0, due = 0;
    unsigned failures = 0;
    Action pairing = Action::None;
    const char* message = "未绑定";
    Diagnostic failure;

    bool idle() const { return !bound && pairing == Action::None; }
    bool mayDisplay() const { return bound && !revoking && !failure.restricted; }
    bool expired(int64_t now) const { return deadline && now >= deadline; }
    bool ready(int64_t now) const { return bound && !revoking && now < refreshAt; }

    Action next(int64_t now) const {
        if (expired(now) || now < due) return Action::None;
        if (!bound) return pairing;
        if (now >= refreshAt) return Action::Refresh;
        return revoking ? Action::Revoke : Action::None;
    }

    void clear(const char* reason) {
        *this = Flow{};
        message = reason;
    }

    void restored() {
        clear("恢复授权");
        bound = true;  // no access token: refresh before opening a session
    }

    bool request(Action action) {
        if (action == Action::Device && idle()) {
            clear("申请配对码");
            pairing = action;
            return true;
        }
        if (action != Action::Revoke || !bound || revoking || due == INT64_MAX) return false;
        revoking = true;
        message = "正在解绑";
        return true;
    }

    void issued(int64_t started, int64_t now, uint32_t ttl, uint32_t seconds) {
        failure = {};
        pairing = Action::Poll;
        deadline = started + 1000LL * ttl;
        interval = 1000LL * seconds;
        due = now + interval;
        failures = 0;
        message = "等待确认";
    }

    void granted(int64_t started, uint32_t ttl, bool saved) {
        failure = {};
        bound = true;
        pairing = Action::None;
        deadline = interval = due = failures = 0;
        recovering = false;
        refreshAt = started + 1000LL * (ttl > 60 ? ttl - 60 : ttl / 2);
        message = revoking ? "正在解绑" : (saved ? "已绑定" : "已绑定·仅本次");
    }

    void unauthorized() {
        if (!bound || recovering) return;
        if (triedRefresh) {
            clear("请重新配对");
            return;
        }
        triedRefresh = recovering = true;
        refreshAt = due = 0;
        message = "刷新授权";
    }

    void welcomed() { triedRefresh = false; }

    // A refusal at the network gateway is not proof of revocation. A new
    // network or explicit reconnect can resume a refused (not lost) refresh.
    bool reconnect() {
        if (!failure.restricted && due != INT64_MAX) return false;
        failure = {};
        due = 0;
        message = bound ? "恢复授权" : "未绑定";
        return true;
    }

    // An indeterminate refresh may have consumed the old token. Never
    // replay it. An explicit network refusal is a different outcome.
    void failed(Action action, int http, const char* error, int64_t now,
                unsigned jitter, bool lostResponse = false) {
        const bool invalid = !strcmp(error, "invalid_grant") || !strcmp(error, "expired_token");
        const bool denied = !strcmp(error, "access_denied");
        bool restricted = false;
        if (action == Action::Refresh && lostResponse) {
            clear("刷新结果未知·请重新配对");
        } else if (action == Action::Refresh && invalid) {
            clear("授权已失效·请重新配对");
        } else if (action == Action::Refresh && (http == 401 || http == 403 || denied)) {
            // Block all sessions. Keep the saved credential, but don't hammer
            // an access policy or loop after a WebSocket 4401.
            restricted = true;
            refreshAt = 0;
            due = INT64_MAX;
            revoking = false;
            message = denied ? "刷新被拒绝·请核对工作台" :
                      http == 403 ? "刷新授权受限 (403)" : "刷新未授权 (401)";
        } else if (action == Action::Refresh && recovering &&
                   (!http || http == 408 || http == 429 || http >= 500)) {
            due = INT64_MAX;
            revoking = false;
            message = "刷新失败·请重连";
        } else if (action == Action::Refresh && recovering) {
            clear("请重新配对");
        } else if (action == Action::Poll &&
                   ((http == 400 && !strcmp(error, "authorization_pending")) ||
                    (http == 429 && !strcmp(error, "slow_down")))) {
            if (http == 429) interval += 5000;
            failures = 0;
            due = now + interval;
            message = "等待确认";
            failure = {};
            return;
        } else if (!http || http == 408 || http == 429 || http >= 500) {
            const int64_t delay = failures < 5 ? 1000LL << failures++ : 30000;
            due = now + (delay > interval ? delay : interval) + jitter % 501;
            message = "连接失败·重试";
        } else if (action == Action::Revoke) {
            if (http == 401 && !triedRefresh) unauthorized();
            else {
                revoking = false;  // only a 204 confirms revocation
                message = "解绑失败";
            }
        } else if (denied) {
            clear(action == Action::Poll ? "工作台已拒绝配对" : "配对申请被拒绝");
        } else if (invalid) {
            clear("配对码已失效");
        } else if (http == 401 || http == 403) {
            restricted = true;
            if (action == Action::Device)
                clear(http == 403 ? "申请短码受限 (403)" : "申请短码未授权 (401)");
            else
                clear(http == 403 ? "配对确认受限 (403)" : "配对确认未授权 (401)");
        } else {
            clear("授权响应错误");
        }
        failure.action = action;
        failure.http = http;
        failure.restricted = restricted;
    }
};
}  // namespace auth
}  // namespace zenava
