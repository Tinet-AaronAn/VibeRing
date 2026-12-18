#include "ota_logic.h"

#include <assert.h>
#include <string>

using namespace ota::logic;
using ota::State;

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
    char path[kPathSize];
    const std::string origin = std::string("https://") + zenava::auth::kHost;
    assert(extractSameOriginPath((origin + "/api/companions/firmware/download/2.1.bin").c_str(), path));
    assert(std::string(path) == "/api/companions/firmware/download/2.1.bin");

    assert(extractSameOriginPath((origin + ":443/fw.bin?v=2.1").c_str(), path));
    assert(std::string(path) == "/fw.bin?v=2.1");

    assert(extractSameOriginPath("/api/companions/firmware/download/2.1.bin", path));
    assert(std::string(path) == "/api/companions/firmware/download/2.1.bin");

    for (const char* bad : {
             "", "/", "//evil.example/fw.bin",
             "http://zenava-harness-dev.hs-sh.tinetcloud.com/fw.bin",
             "https://evil.example/fw.bin",
             "https://zenava-harness-dev.hs-sh.tinetcloud.com.evil.example/fw.bin",
             "https://zenava-harness-dev.hs-sh.tinetcloud.com:444/fw.bin",
             "/fw.bin#frag",
             "/fw.bin HTTP/1.1\r\n",
             "/fw with space.bin",
         }) {
        assert(!extractSameOriginPath(bad, path));
    }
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
    const std::string origin = std::string("https://") + zenava::auth::kHost;
    const std::string good =
        "{\"version\":\"2.1.0\",\"url\":\"" + origin +
        "/api/companions/firmware/2.1.0.bin\",\"sha256\":\"" + sha + "\",\"size\":1048576}";
    Manifest m{};
    assert(parseManifest(good.data(), good.size(), m));
    assert(std::string(m.version) == "2.1.0");
    assert(std::string(m.path) == "/api/companions/firmware/2.1.0.bin");
    assert(std::string(m.sha256) == sha);
    assert(m.size == 1048576u);

    // Reject trailing garbage, cross-origin URL, zero/oversized size, bad hash.
    const std::string trailing = good + " extra";
    assert(!parseManifest(trailing.data(), trailing.size(), m));

    const std::string crossOrigin =
        "{\"version\":\"2.1.0\",\"url\":\"https://evil.example/fw.bin\",\"sha256\":\"" + sha + "\",\"size\":1024}";
    assert(!parseManifest(crossOrigin.data(), crossOrigin.size(), m));

    const std::string zeroSize =
        "{\"version\":\"2.1.0\",\"url\":\"/fw.bin\",\"sha256\":\"" + sha + "\",\"size\":0}";
    assert(!parseManifest(zeroSize.data(), zeroSize.size(), m));

    const std::string tooBig =
        "{\"version\":\"2.1.0\",\"url\":\"/fw.bin\",\"sha256\":\"" + sha + "\",\"size\":9999999}";
    assert(!parseManifest(tooBig.data(), tooBig.size(), m));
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

int main() {
    versions();
    urls();
    hashes();
    manifests();
    stateMachine();
    manualUpdate();
    return 0;
}
