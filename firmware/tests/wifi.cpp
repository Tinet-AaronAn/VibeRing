#include "wifi_profiles.h"
#include <cassert>
#include <string>

using namespace wifi_profiles;

// The normal host suite has no Arduino dependencies. When the PlatformIO
// ArduinoJson include path is supplied, also exercise the actual NVS codec.
#if __has_include(<ArduinoJson.h>)
#include "wifi_storage.h"

static void storage() {
    JsonDocument doc;
    const char* legacy = R"({"type":"pair","ssid":"旧网","password":"legacy-pw","host":"192.0.2.1","token":"test","ca":"test-ca","port":8765,"relayHost":"example.org","relayPort":9442})";
    assert(!deserializeJson(doc, legacy));
    Profiles saved{};
    assert(unpack(doc, saved) && saved.count == 1 && saved.preferred == 1);
    assert(stripEndpoint(doc) && doc.size() == 4 && !stripEndpoint(doc));
    assert(saved.put("手机", "example1") == 2);
    assert(saved.put("home", "example2") == 3 && saved.prefer(3));
    assert(pack(doc, saved));
    std::string blob;
    serializeJson(doc, blob);
    Profiles restored{};
    assert(!deserializeJson(doc, blob, DeserializationOption::NestingLimit(3)));
    assert(unpack(doc, restored) && restored.count == 3 && restored.preferred == 3);
    assert(doc.size() == 4 && doc["relayHost"].isNull() && doc["relayPort"].isNull());
    assert(doc["token"] == "test" && doc["port"].isNull() && doc["ca"].isNull());
    assert(restored.remove(1) && restored.remove(2));
    assert(pack(doc, restored) && doc.size() == 4 && doc["ssid"] == "手机");
    Profiles empty{};
    const JsonDocument& stored = doc;
    assert(pack(doc, empty) && stored["ssid"].isUnbound() && stored["password"].isUnbound());
    assert(unpack(doc, empty) && !empty.count);
    doc["ssid"] = "回归";
    doc["password"] = "example9";
    assert(unpack(doc, empty) && empty.count == 1);
    blob.clear();
    serializeJson(doc, blob);
    assert(blob.find("legacy-pw") == std::string::npos && blob.find("example2") == std::string::npos);
    assert(pack(doc, saved));
    doc["preferred"] = 4;
    restored = {};
    assert(!unpack(doc, restored));
    doc["preferred"] = 1;
    doc["extra"][0]["ssid"] = "旧网";
    restored = {};
    assert(!unpack(doc, restored));

    // A watch-created identity is an ordinary pair record plus a marker.
    // The marker survives every network edit and is absent from a USB pair.
    JsonDocument own;
    assert(!deserializeJson(own, R"({"type":"pair","token":"test","local":true})"));
    Profiles mine{};
    assert(localIdentity(own) && unpack(own, mine) && !mine.count);
    assert(mine.put("home", "example1") == 1 && mine.put("手机", "example2") == 2);
    assert(pack(own, mine) && localIdentity(own) && own["token"] == "test");
    blob.clear();
    serializeJson(own, blob);
    assert(!deserializeJson(own, blob, DeserializationOption::NestingLimit(3)));
    restored = {};
    assert(unpack(own, restored) && restored.count == 2 && localIdentity(own));
    assert(restored.remove(1) && restored.remove(1) && pack(own, restored));
    assert(localIdentity(own) && own.size() == 3 && !stripEndpoint(own));
    JsonDocument usb;
    assert(!deserializeJson(usb, R"({"type":"pair","token":"test"})") && !localIdentity(usb));
    assert(!deserializeJson(usb, R"({"type":"pair","token":"test","local":"true"})"));
    assert(!localIdentity(usb));
}
#endif

int main() {
    Profiles p{};
    assert(!p.next(0) && !p.remove(1) && !p.prefer(1));
    assert(!p.put("", "example1") && !p.put(nullptr, "example1") && !p.put("abc", nullptr));
    assert(!p.put("abc", "short") && !p.put(std::string(33, 'x').c_str(), "example1"));
    const std::string psk(64, 'a');
    assert(!p.put("legacy", psk.c_str()));
    assert(p.put("only", "example1") == 1 && p.remove(1) && !p.count && !p.preferred && !p.remove(1));
    assert(p.put("legacy", psk.c_str(), true) == 1);
    assert(p.put("小安的 iPhone", "example1") == 2 && p.preferred == 1);
    assert(p.put("Android", "example2") == 3 && p.prefer(2));
    assert(p.next(0) == 2 && p.next(2) == 3 && p.next(3) == 1 && p.next(1) == 2);
    assert(!p.prefer(0) && !p.remove(4) && !p.prefer(4));
    assert(p.remove(1) && p.preferred == 1 && p.find("Android") == 2);
    assert(!p.entries[2].password[0] && !p.find("legacy"));
    assert(p.prefer(2) && p.remove(2) && p.preferred == 1);
    assert(p.put(std::string(32, 'x').c_str(), std::string(63, 'a').c_str()) == 2);
    for (unsigned n = 3; n <= capacity; ++n)
        assert(p.put(std::to_string(n).c_str(), "example3") == n);
    assert(!p.put("over-limit", "example4"));
    assert(p.put("小安的 iPhone", "changed1") == 1 && p.count == capacity);
    assert(!strcmp(p.entries[0].password, "changed1"));

    Link link{};
    const uint32_t start = UINT32_MAX - 9000;
    link.connected(start);
    link.connected(start + 20000);
    link.sessionEnded(start + 30000, false);
    assert(!link.stalled(start + 44999, 2));
    assert(link.stalled(start + 45000, 2) && !link.stalled(start + 45000, 1));
    link.sessionEnded(start + 60000, true);
    assert(link.hadSnapshot && !link.stalled(start + 104999, 2));
    assert(link.stalled(start + 105000, 2));
#if __has_include(<ArduinoJson.h>)
    storage();
#endif
}
