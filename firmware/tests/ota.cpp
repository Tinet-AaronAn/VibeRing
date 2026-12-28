#include "ota_logic.h"

#ifndef VIBERING_VERSION
#define VIBERING_VERSION "2.0.0"
#endif
#include "ota_download.h"

#include <assert.h>
#include <string>

using namespace ota::logic;
using ota::State;

#ifdef VIBERING_WS175C
static const std::string board = "waveshare-175c", other = "m5stack-stopwatch";
#else
static const std::string board = "m5stack-stopwatch", other = "waveshare-175c";
#endif
static const std::string origin = std::string("https://") + zenava::auth::kHost;

static std::string releasePath(const std::string& id, const std::string& version) {
    return "/firmware/" + id + "/VibeRing-v" + version + "-" + id + "-ota.bin";
}

static void versions() {
    Version v{};
    assert(parseVersion("2.0", v) && v.count == 2 && v.parts[0] == 2 && v.parts[1] == 0);
    assert(parseVersion("2.10.3.1", v) && v.count == 4 && v.parts[1] == 10 && v.parts[3] == 1);
    for (const char* bad : {"", ".", "2.", ".2", "2..0", "v2.0", "2.0-beta", "1.2.3.4.5", "99999999999"})
        assert(!parseVersion(bad, v));

    assert(!isNewer("2.0", "2.0"));
    assert(!isNewer("2.0", "2.0.0"));
    assert(!isNewer("2.1", "2.0.9"));
    assert(isNewer("2.0", "2.0.1"));
    assert(isNewer("2.0", "2.1"));
    assert(isNewer("2.9", "2.10"));
    assert(isNewer("2.9.9", "3.0"));
    assert(!isNewer("bad", "2.1"));
    assert(!isNewer("2.0", "bad"));
}

static void urls() {
    assert(board == VIBERING_BOARD_ID);
    assert(kManifestPath == "/api/companions/firmware/" + board + "/latest");
    const std::string expected = releasePath(board, "2.1.0");
    char path[kPathSize];
    for (const auto& url : {expected, origin + expected, origin + ":443" + expected}) {
        assert(firmwarePath(url.c_str(), "2.1.0", path) && expected == path);
    }
    const std::string bad[] = {
        "", "/", "//evil.example" + expected, "http://" + origin.substr(8) + expected,
        "https://evil.example" + expected, origin + ".evil.example" + expected,
        origin + ":444" + expected, origin + "@evil.example" + expected,
        expected + "#frag", expected + "?v=2.1.0", expected + " HTTP/1.1\r\n",
        "/.." + expected, "/%2e%2e" + expected, "/api/companions/firmware/download/2.1.bin",
        "/firmware/VibeRing-v2.1.0-ota.bin", releasePath(other, "2.1.0"),
        "/firmware/" + board + "/VibeRing-v2.1.0-" + other + "-ota.bin",
        "/firmware/" + other + "/VibeRing-v2.1.0-" + board + "-ota.bin",
        releasePath(board, "2.1.1")
    };
    for (const auto& url : bad) assert(!firmwarePath(url.c_str(), "2.1.0", path));
    for (const char* version : {"2", "2.1", "2.1.0.0", "2.01.0", "v2.1.0", "2.1.0-beta", "2.1.0/.."})
        assert(!firmwarePath(releasePath(board, version).c_str(), version, path));
}

static void hashes() {
    const std::string lower(64, 'a');
    const std::string upper(64, 'A');
    const std::string other = std::string(63, 'a') + "b";
    assert(validSha256(lower.c_str()));
    assert(validSha256(upper.c_str()));
    assert(equalSha256(lower.c_str(), upper.c_str()));
    assert(!equalSha256(lower.c_str(), other.c_str()));
    assert(!validSha256("short"));
    assert(!validSha256((std::string(63, 'a') + "g").c_str()));
}

static void manifests() {
    const std::string sha(64, 'f');
    const std::string path = releasePath(board, "2.1.0");
    const std::string id = "\"boardId\":\"" + board + "\",";
    const std::string fields = "\"version\":\"2.1.0\",\"url\":\"" + origin + path +
        "\",\"sha256\":\"" + sha + "\",\"size\":1048576}";
    const std::string good = "{" + id + fields;
    Manifest m{};
    assert(parseManifest(good.data(), good.size(), m));
    assert(std::string(m.version) == "2.1.0");
    assert(m.path == path);
    assert(std::string(m.sha256) == sha);
    assert(m.size == 1048576u);

    auto replace = [&](const std::string& from, const std::string& to) {
        return std::string(good).replace(good.find(from), from.size(), to);
    };
    for (const auto& bad : {
        good + " extra", "{" + fields, "{\"boardId\":42," + fields,
        replace(board, other), replace(board, board + "\\u0000other"),
        replace(origin, "https://evil.example"), replace(path, releasePath(other, "2.1.0")),
        replace(path, path + "\\u0000evil"), replace("2.1.0", "2.1.1"),
        replace(sha, "bad"), replace("1048576", "0"), replace("1048576", "9999999")
    }) assert(!parseManifest(bad.data(), bad.size(), m));
}

static void targets() {
    const std::string prefix = "VIBERING_TARGET:";
    const std::string marker = prefix + board + ":2.1.0:END";
    const std::string wrong = prefix + other + ":2.1.0:END";
    assert(kRunningTarget == prefix + board + ":" VIBERING_VERSION ":END");
    auto check = [](const std::string& bytes, bool want) {
        // Every possible two-chunk split, including within the reserved prefix.
        for (size_t cut = 0; cut <= bytes.size(); ++cut) {
            ImageTarget scan("2.1.0");
            bool ok = scan.feed(bytes.data(), cut);
            ok = scan.feed(bytes.data() + cut, bytes.size() - cut) && ok;
            assert(scan.valid() == want && (!want || ok));
        }
        ImageTarget scan("2.1.0");
        for (char c : bytes) scan.feed(&c, 1);
        assert(scan.valid() == want);
    };
    check(marker, true);
    check(std::string("\xff\0VIBER", 7) + marker + std::string("\0\x80", 2), true);
    check("", false);
    check("no target", false);
    check(wrong, false);
    check(prefix + board + ":2.1.00:END", false);
    check(prefix + board + ":2.1.1:END", false);
    check(marker.substr(0, marker.size() - 1), false);
    check(marker + marker, false);
    check(marker + wrong, false);
    check(wrong + marker, false);
    check(marker + prefix, false);
    check(prefix + std::string(1, '\0') + marker, false);
    for (size_t i = 1; i < marker.size(); ++i) {
        const std::string bytes = std::string(2048 - i, '\0') + marker;
        ImageTarget scan("2.1.0");
        assert(scan.feed(bytes.data(), 2048) && !scan.valid());
        assert(scan.feed(bytes.data() + 2048, bytes.size() - 2048) && scan.valid());
    }
}

static void stateMachine() {
    Manifest m{};
    strcpy(m.version, "2.0.0");
    Flow upToDate;
    assert(upToDate.shouldCheck() && !upToDate.busy());
    upToDate.offline();
    assert(upToDate.pending() && !upToDate.requestCheck());
    upToDate.start();
    assert(!upToDate.shouldCheck() && upToDate.busy());
    assert(!upToDate.onManifest("2.0", m));
    assert(upToDate.state == State::UpToDate && !upToDate.busy());

    strcpy(m.version, "2.1.0");
    Flow upgrade;
    upgrade.start();
    assert(upgrade.onManifest("2.0", m));
    assert(upgrade.state == State::Downloading && upgrade.busy());
    upgrade.onProgress(500, 1000);
    assert(upgrade.progress == 50);
    upgrade.onComplete();
    assert(upgrade.state == State::Rebooting && upgrade.progress == 100 && !upgrade.busy());

    Flow failed;
    failed.start();
    failed.onFail();
    assert(failed.state == State::Failed && !failed.busy() && !failed.shouldCheck());
}

static void manualUpdate() {
    Flow f;
    f.start();
    f.onFail(401);
    assert(f.state == State::Unauthorized && !f.pending());
    assert(f.requestCheck() && !f.requestCheck() && !f.requestInstall());
    f.offline();
    assert(f.state == State::Failed && !f.pending());
    assert(f.requestCheck());
    f.start();
    Manifest m{};
    strcpy(m.version, "2.0.2");
    assert(!f.onManifest("2.0.2", m) && f.state == State::UpToDate);
    assert(!f.requestInstall());
    strcpy(m.version, "2.0.3");
    for (int attempt = 0; attempt < 3; ++attempt) {
        assert(f.requestCheck() && f.pending() && !f.progress);
        f.start();
        assert(f.busy() && !f.requestCheck() && !f.requestInstall());
        assert(!f.onManifest("2.0.2", m));  // never start flashing on a manual check
        assert(f.state == State::Available && !f.pending() && !strcmp(f.version, m.version));
        assert(!f.requestCheck() && f.requestInstall() && !f.requestInstall());
        assert(f.installing() && f.pending());
        if (attempt == 0) {
            f.offline();
            assert(f.state == State::InstallFailed && !f.pending());
            continue;
        }
        f.start();
        assert(f.state == State::Downloading && !f.pending() && !f.requestCheck());
        f.onProgress(3, 4);
        assert(f.progress == 75);
        if (attempt == 1) {
            f.onFail();
            assert(f.state == State::InstallFailed && !f.installing());
        } else {
            f.onComplete();
            assert(f.state == State::Rebooting && !f.requestCheck() && !f.requestInstall());
        }
    }
}

struct FakeFlash {
    std::string data;
    int finished = 0;
    Result write(const char* b, size_t n) { data.append(b, n); return {}; }
    Result finish() { ++finished; return {}; }
};

static void interrupted() {
    using ota::Error;
    using Stream = Download<FakeFlash>;
    Manifest image{};
    strcpy(image.version, "2.4.3");
    strcpy(image.path, releasePath(board, image.version).c_str());
    image.size = 2914768;
    std::string bin(image.size, '\x9d');
    bin[0] = char(0xe9);
    const std::string marker = "VIBERING_TARGET:" + board + ":2.4.3:END";
    // The first connection breaks in the middle of the marker at ~54%.
    const uint32_t cut = 1572864;
    bin.replace(cut-10, marker.size(), marker);
    for (bool ignoreRange : {true, false}) {
        Budget budget(0);
        budget.download(0, image.size);
        FakeFlash flash;
        Stream download(image, flash);
        int attempts = 0;
        Result done = download.run([&](Stream& s) -> Result {
            char request[1024];
            const int n = s.request(request, sizeof(request), "host", "2.4.2");
            assert(n > 0 && size_t(n) < sizeof(request));
            RangeHeaders headers;
            if (!attempts++) {
                assert(!strstr(request, "Range:") && !s.written);
                assert(s.validate(headers, 200).error == Error::None);
                assert(s.append(bin.data(), cut).error == Error::None);
                return {Error::Disconnected, 200};
            }
            assert(s.written == cut && strstr(request, "\r\nRange: bytes=1572864-\r\n"));
            if (ignoreRange) return s.validate(headers, 200);
            if (attempts == 2) return {Error::Timeout};
            const std::string range = "bytes 1572864-2914767/2914768";
            assert(headers.field("Content-Range", 13) && headers.value(range.data(), range.size()));
            assert(s.validate(headers, 206).error == Error::None);
            return s.append(bin.data()+cut, bin.size()-cut);
        }, [&](Result failure) { return budget.retryDelay(failure, 100); });
        if (ignoreRange) {
            assert(done.error == Error::Range && !flash.finished && flash.data.size() == cut);
        } else {
            assert(done.error == Error::None && flash.finished == 1 && flash.data == bin);
            assert(attempts == 3 && budget.retries == 2);
        }
    }
    FakeFlash flash;
    Stream broken(image, flash);
    Budget budget(0);
    int calls = 0;
    const auto exhausted = broken.run([&](Stream&) -> Result {
        ++calls;
        return {Error::Http, 503};
    }, [&](Result failure) { return budget.retryDelay(failure, 100); });
    assert(exhausted.http == 503 && calls == 4 && budget.retries == 3 && !flash.finished);
    assert(!Budget(0).retryDelay({Error::Timeout}, 59000));
    for (int status : {301, 401, 403, 404, 416}) assert(!Result(Error::Http, status).transient());
    for (Error err : {Error::Protocol, Error::Target, Error::Digest, Error::FlashBegin,
                      Error::FlashWrite, Error::FlashEnd, Error::BootSlot, Error::Deadline})
        assert(!Result(err).transient());

    Flow flow;
    flow.start();
    assert(flow.onManifest("2.4.2", image));
    flow.onProgress(cut, image.size);
    flow.report({Error::Disconnected, 200}, 1);
    flow.onFail(206, Error::FlashWrite, 0x103);
    assert(flow.progress == 53 && flow.bytes == cut && flow.total == image.size);
    assert(flow.error == Error::FlashWrite && flow.code == 0x103 && flow.http == 206 && flow.retries == 1);
    assert(flow.requestCheck() && flow.error == Error::None && !flow.retries && !flow.bytes);
}

int main() {
    versions();
    urls();
    hashes();
    manifests();
    targets();
    stateMachine();
    manualUpdate();
    interrupted();
    return 0;
}
