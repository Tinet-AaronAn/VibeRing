#include "wifi_radio.h"

#include <cassert>
#include <string>

using namespace wifi_radio;
using wifi_profiles::Profiles;

static void jobs() {
    Job job{};
    assert(!job.busy() && !job.accepts(0) && !strcmp(job.label(), "idle"));
    const uint32_t scan = job.start(State::scanning);
    assert(scan && job.accepts(scan) && !strcmp(job.label(), "scanning"));
    assert(!job.start(State::joining) && job.id == scan && job.busy());
    job.state = State::scanned;
    assert(!job.busy() && job.accepts(scan) && !strcmp(job.label(), "scanned"));
    const uint32_t join = job.start(State::joining);
    assert(join > scan && !job.accepts(scan) && !strcmp(job.label(), "joining"));
    assert(!job.start(State::scanning) && job.accepts(join));
    job.state = State::joined;
    job.index = 2;
    assert(!strcmp(job.label(), "joined") && !job.busy());
    job.reset();
    assert(!job.accepts(join) && !job.index && job.start(State::failed) > join);
    assert(!strcmp(job.label(), "failed"));
    job.sequence = UINT32_MAX;
    assert(job.start(State::full) == 1 && !strcmp(job.label(), "full"));
    assert(job.start(State::scanError) && !strcmp(job.label(), "scanError"));
    assert(job.start(State::saveError) && !strcmp(job.label(), "saveError"));
}

static void scanDuringReconnect() {
    ScanSchedule scan{};
    const uint32_t start = UINT32_MAX - 3200;  // millis() wraps mid-attempt
    assert(!scan.ready(start, start, false, 0));
    assert(!scan.ready(start + 5600, start, false, 0));
    assert(scan.ready(start + 5600, start, false, 201));
    assert(scan.ready(start + 100, start, true, 0));
    assert(scan.ready(start + 6500, start, false, 0));  // missing event

    // A second implicit association can still own the driver after 201.
    assert(scan.retry(start + 5600, start, false, true));
    assert(!scan.ready(start + 5999, start, false, 201));
    assert(scan.ready(start + 6000, start, false, 201));
    scan.running = true;
    assert(scan.ready(start + 6050, start, false, 0));
    assert(scan.retry(start + 12000, start, false, false));
    assert(!scan.running && !scan.ready(start + 12399, start, false, 201));
    assert(scan.ready(start + 12400, start, false, 201));
    assert(!scan.retry(start + 18400, start, false, false));

    scan = {};
    assert(scan.retry(0, 0, true, false));  // empty result
    assert(!scan.ready(399, 0, true, 0));
    assert(scan.ready(400, 0, true, 0));
    assert(!scan.retry(500, 0, true, false));
    scan = {};
    assert(scan.retry(11999, 0, false, true));
    assert(scan.retry(12400, 0, false, true));
    assert(!scan.retry(12800, 0, false, true));  // permanent rejection
}

static void scanList() {
    Nearby list{};
    uint8_t raw[33] = {};
    assert(!recordName(raw));
    memcpy(raw, "wifi\0hidden", 11);
    assert(!recordName(raw));
    memset(raw, 'x', 32);
    assert(validName(recordName(raw)));
    raw[32] = 'x';
    assert(!recordName(raw));
    assert(validName(" 小安的 iPhone 📱 ") && validName(std::string(32, 'a').c_str()));
    assert(!validName(nullptr) && !validName(std::string(33, 'a').c_str()));
    for (const char* bad : {"", "line\nbreak", "\x7f", "\x80", "\xc0\xaf", "\xc2\x85",
                            "\xe0\x80\x80", "\xed\xa0\x80", "\xe4\xb8", "\xf0\x80\x80\x80",
                            "\xf4\x90\x80\x80", "\xf5\x80\x80\x80", "\xf0\x9f\x93"})
        list.add(bad, -3, true, true);
    assert(!list.count);
    list.add("手机", -10, false, false);
    list.add("office", -45, true, false);
    list.add("手机", -80, true, true);
    list.add("手机", -85, true, true);
    list.add("手机", -1, false, false);
    assert(list.count == 2 && list.entries[1].rssi == -80 && list.entries[1].supported);
    assert(list.entries[0].secure && !list.entries[0].supported);
    list.add("手机", -30, true, true);
    assert(list.entries[0].rssi == -30 && list.count == 2);
    list.add("open", -25, false, true);
    assert(!list.entries[0].secure && !list.entries[0].supported);
    for (int i = 0; i < 20; ++i)
        list.add(std::to_string(i).c_str(), -60 - i, true, true);
    assert(list.count == 12 && !list.find("office") && !list.find("open"));
    assert(list.find("10") && !list.find("11"));
    list.add("new", -20, true, true);
    assert(list.count == 12 && !list.find("10") && list.find("new") == list.entries);
    for (unsigned i = 1; i < list.count; ++i)
        assert(list.entries[i-1].rssi >= list.entries[i].rssi);
}

static void joinTrial() {
    Nearby list{};
    list.add("open", -10, false, false);
    list.add("enterprise", -20, true, false);
    Profiles saved{};
    assert(saved.put("home", "original") == 1);
    assert(saved.put("work", "existing") == 2 && saved.prefer(2));
    Trial trial{};
    for (const char* bad : {"", "\xff", "open", "enterprise"})
        assert(trial.prepare(saved, list, bad, "candidate") == State::failed);
    assert(trial.prepare(saved, list, "unknown", nullptr) == State::failed);
    assert(trial.prepare(saved, list, "home", "") == State::failed);
    assert(trial.prepare(saved, list, "home", "1234567") == State::failed);
    const std::string psk(64, 'f');
    assert(trial.prepare(saved, list, "home", psk.c_str()) == State::failed);

    assert(trial.prepare(saved, list, "home", "candidate") == State::joining);
    assert(!trial.verified("work", true, 1, true));
    assert(!trial.verified("home", false, 1, true));
    assert(!trial.verified("home", true, 0, true));
    assert(!trial.verified("home", true, UINT32_MAX, true));
    assert(!trial.verified("home", true, 1, false));  // stale lease on the same SSID
    assert(trial.verified("home", true, 1, true));
    Profiles staged = saved;
    assert(trial.stage(staged) == 1 && !trial.useSaved);
    assert(!strcmp(staged.entries[0].password, "candidate") && staged.preferred == 2);
    // A failed flash commit discards staged and leaves the old secret available.
    assert(trial.prepare(saved, list, "home", nullptr) == State::joining && trial.useSaved);
    assert(!strcmp(trial.target.password, "original"));
    staged = saved;
    assert(trial.stage(staged) == 1 && staged.preferred == 2 && staged.count == 2);
    assert(trial.prepare(saved, list, "hidden", "new-pass") == State::joining);
    assert(trial.stage(staged) == 3 && staged.preferred == 2 && !saved.find("hidden"));

    assert(saved.put("legacy", psk.c_str(), true) == 3);
    assert(trial.prepare(saved, list, "legacy", nullptr) == State::joining);
    assert(psk == trial.target.password);
    assert(saved.put("unsafe", "", true) == 4);
    assert(trial.prepare(saved, list, "unsafe", nullptr) == State::failed);
    assert(saved.put("five", "example5") && saved.put("six", "example6"));
    assert(trial.prepare(saved, list, "seven", "example7") == State::full);
    assert(trial.prepare(saved, list, "six", "updated6") == State::joining);
    assert(trial.stage(saved) == 6 && saved.preferred == 2);
}

int main() {
    jobs();
    scanDuringReconnect();
    scanList();
    joinTrial();
}
