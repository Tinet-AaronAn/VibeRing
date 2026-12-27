#include "zenava_auth_logic.h"

#include <assert.h>
#include <string>

using namespace zenava::auth;

static void dates() {
    struct Date { int year, mon, day, hour, min, sec; };
    struct Cert { Date valid_from, valid_to; const Cert* next; };
    const Cert issuer{{2025, 1, 1, 0, 0, 0}, {2040, 6, 1, 12, 0, 0}, nullptr};
    const Cert leaf{{2039, 12, 31, 23, 59, 59}, {2041, 1, 1, 0, 0, 0}, &issuer};
    assert(!validChainDates(issuer.next, leaf.valid_from));
    assert(!validChainDates(&leaf, Date{2039, 12, 31, 23, 59, 58}));
    assert(validChainDates(&leaf, leaf.valid_from));
    assert(validChainDates(&leaf, issuer.valid_to));
    assert(!validChainDates(&leaf, Date{2040, 6, 1, 12, 0, 1}));
}

static void wire() {
    const std::string origin = std::string("wss://") + kHost;
    assert(sameOrigin((origin + "/v1/device").c_str()));
    assert(sameOrigin((origin + ":443/v1/device").c_str()));
    assert(!sameOrigin(nullptr) && !sameOrigin("wss://"));
    assert(!sameOrigin(("ws://" + std::string(kHost) + "/v1/device").c_str()));
    for (const char* suffix : {".invalid/v1/device", ":444/v1/device", "@example.org/v1/device",
                               "/v1/device/", "/v1/device#x", "/v1/device?x", "//v1/device"})
        assert(!sameOrigin((origin + suffix).c_str()));

    const std::string sample = std::string(41, 'A') + "-_";
    assert(validToken(sample.c_str()));
    assert(!validToken(nullptr) && !validToken("short"));
    assert(!validToken((sample + "x").c_str()));
    assert(!validToken((sample.substr(1) + "+").c_str()));
    assert(validCodes("3BC4-DA99", "secret"));
    assert(!validCodes("3BC4\nDA99", "secret") && !validCodes("secret", "secret"));
    assert(!validCodes(sample.c_str(), "opaque") && !validCodes("CODE", ""));

    char out[kFormSize];
    assert(form(out, Action::Device, nullptr));
    assert(!strcmp(out, "client_id=vibering&name=VibeRing&scope=status+preview+prompt+pcm+approval+answer"));
    assert(form(out, Action::Poll, "+ a&b=%/中文"));
    assert(!strcmp(out, "client_id=vibering&grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code"
                        "&device_code=%2B%20a%26b%3D%25%2F%E4%B8%AD%E6%96%87"));
    assert(!form(out, Action::Poll, std::string(2000, '+').c_str()));
    assert(form(out, Action::Refresh, sample.c_str()));
    assert(out == std::string("client_id=vibering&grant_type=refresh_token&refresh_token=") + sample);
    assert(form(out, Action::Revoke, sample.c_str()) && !*out);
}

static void pairing() {
    Flow f;
    const int64_t start = 4294967040LL;  // cross a 32-bit millisecond wrap
    assert(f.idle() && !f.ready(start) && f.next(start) == Action::None);
    assert(!f.request(Action::Revoke));
    assert(f.request(Action::Device) && !f.request(Action::Device));
    assert(!f.idle() && f.next(start) == Action::Device);
    f.issued(start, start + 100, 300, 5);
    assert(!f.idle() && !f.request(Action::Device));
    assert(f.next(start + 5099) == Action::None);
    assert(f.next(start + 5100) == Action::Poll);
    f.failed(Action::Poll, 400, "authorization_pending", start + 5300, 0);
    assert(f.next(start + 10299) == Action::None);
    assert(f.next(start + 10300) == Action::Poll);
    f.failed(Action::Poll, 429, "slow_down", start + 10400, 0);
    assert(f.next(start + 20399) == Action::None);
    assert(f.next(start + 20400) == Action::Poll);
    f.failed(Action::Poll, 429, "slow_down", start + 20500, 0);
    assert(f.interval == 15000);
    f.failed(Action::Poll, 503, "", start + 36000, 200);
    assert(f.next(start + 51199) == Action::None);
    assert(f.next(start + 51200) == Action::Poll);
    assert(!f.expired(start + 299999) && f.expired(start + 300000));
    assert(f.next(start + 300000) == Action::None);
    for (const char* error : {"access_denied", "expired_token", "invalid_grant", "invalid_request"}) {
        f.issued(start, start, 300, 5);
        f.failed(Action::Poll, 400, error, start + 5000, 0);
        assert(!f.bound && f.next(start + 100000) == Action::None);
        assert(f.request(Action::Device));
    }
}

static void rotation() {
    Flow f;
    f.restored();
    assert(f.bound && !f.idle() && !strcmp(f.message, "恢复授权"));
    assert(!f.ready(0) && f.next(0) == Action::Refresh && !f.request(Action::Device));
    f.granted(100, 900, true);
    assert(!strcmp(f.message, "已绑定"));
    assert(f.ready(840099) && !f.ready(840100));
    assert(f.next(840100) == Action::Refresh);
    int64_t now = 840100;
    for (int wait : {1, 2, 4, 8, 16, 30, 30}) {
        f.failed(Action::Refresh, 503, "", now, 17);
        assert(f.mayDisplay());  // Transient network errors do not revoke an offline preview.
        now += wait * 1000 + 17;
        assert(f.next(now - 1) == Action::None && f.next(now) == Action::Refresh);
    }
    f.failed(Action::Refresh, 0, "", now, 0, true);  // reply lost after send
    assert(!f.bound && f.next(now) == Action::None);
    f.granted(now, 900, false);
    assert(!strcmp(f.message, "已绑定·仅本次"));
    f.unauthorized();
    assert(!f.ready(now) && f.next(now) == Action::Refresh);
    f.granted(now, 900, false);
    assert(f.ready(now));
    f.unauthorized();
    assert(!f.bound && f.next(now) == Action::None);
    f.granted(now, 900, false);
    f.unauthorized();
    f.granted(now, 900, false);
    f.welcomed();
    f.unauthorized();
    assert(f.next(now) == Action::Refresh);
    f.failed(Action::Refresh, 503, "", now, 0);
    assert(f.bound && !f.ready(now) && f.next(now + 50000) == Action::None);
    assert(f.reconnect() && f.next(now + 50000) == Action::Refresh);
    f.granted(now, 900, false);
    f.failed(Action::Refresh, 400, "invalid_grant", now, 0);
    assert(!f.bound && f.request(Action::Device));
}

static void networkPolicy() {
    for (int http : {401, 403}) {
        Flow f;
        assert(f.request(Action::Device));
        f.failed(Action::Device, http, "", 1, 0);
        assert(f.idle() && f.failure.restricted && f.failure.http == http);
        assert(!strcmp(f.failure.stage(), "device"));
        assert(f.reconnect() && !f.failure.restricted && f.next(2) == Action::None);
        assert(f.request(Action::Device));
        f.issued(10, 11, 300, 5);
        f.failed(Action::Poll, http, "", 5011, 0);
        assert(f.idle() && f.failure.restricted && !strcmp(f.failure.stage(), "poll"));
        f.failed(Action::Poll, http, "access_denied", 5012, 0);
        assert(f.idle() && !f.failure.restricted && !strcmp(f.message, "工作台已拒绝配对"));

        for (bool recovering : {false, true}) {
            f.restored();
            if (recovering) f.unauthorized();
            f.failed(Action::Refresh, http, "", 50, 0);
            assert(f.bound && f.failure.restricted && !f.ready(51) && !f.mayDisplay());
            assert(!strcmp(f.failure.stage(), "refresh"));
            assert(f.next(3600000) == Action::None && !f.request(Action::Device));
            assert(f.reconnect() && f.next(3600001) == Action::Refresh);
            f.granted(3600001, 900, true);
            assert(f.bound && f.ready(3600002) && !f.failure.restricted);
        }
        f.failed(Action::Refresh, http, "invalid_grant", 3600100, 0);
        assert(!f.bound && !f.reconnect() && f.next(3600101) == Action::None);
    }
    Flow f;
    f.restored();
    f.failed(Action::Refresh, 0, "", 100, 0, true);
    assert(!f.bound && !f.reconnect() && f.next(101) == Action::None);
}

static void revoke() {
    Flow f;
    f.granted(0, 900, true);
    assert(f.mayDisplay());
    assert(!f.request(Action::Device));
    assert(f.request(Action::Revoke) && !f.request(Action::Revoke));
    assert(!f.mayDisplay());
    assert(!f.ready(10) && f.bound && f.next(10) == Action::Revoke);
    f.failed(Action::Revoke, 500, "", 10, 0);
    assert(!f.ready(900) && f.next(900) == Action::None);
    assert(f.next(1010) == Action::Revoke);
    f.failed(Action::Revoke, 401, "", 1100, 0);
    assert(f.next(1100) == Action::Refresh);
    f.granted(1200, 900, true);
    assert(f.next(1200) == Action::Revoke);
    f.failed(Action::Revoke, 403, "", 1200, 0);
    assert(f.bound && !f.revoking && !f.request(Action::Device));
    assert(f.request(Action::Revoke));
    f.clear("已解绑");
    assert(!f.mayDisplay());
    assert(f.idle() && !f.ready(2000) && f.request(Action::Device));
}

int main() {
    dates();
    wire();
    pairing();
    rotation();
    networkPolicy();
    revoke();
}
