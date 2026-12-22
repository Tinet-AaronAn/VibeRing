#pragma once

#include "wifi_profiles.h"
#include <ArduinoJson.h>

namespace wifi_profiles {
// Boot-only migration: keep the USB key and profiles. Never use an old
// provisioning record as the authority for a cloud address or trust root.
inline bool stripEndpoint(JsonDocument& doc) {
    const size_t before = doc.size();
    for (const char* key : {"host", "port", "ca", "relayHost", "relayPort"})
        doc.remove(key);
    return before != doc.size();
}

// A watch that no computer initialized creates its own management token.
// The marker survives network edits and keeps USB initialization available.
// Older firmware ignores it and reads the record as an ordinary pair.
inline bool localIdentity(const JsonDocument& doc) {
    return doc["local"] | false;
}

// USB initialization stores only the management token. Networks already on
// the watch stay readable; a record with no SSID is a valid empty list.
inline bool unpack(JsonDocument& doc, Profiles& saved) {
    saved = {};
    // A non-const operator[] would insert a missing key. Read through const.
    const JsonDocument& stored = doc;
    if (stored["ssid"].isUnbound() && stored["password"].isUnbound())
        return stored["extra"].isUnbound() && stored["preferred"].isUnbound();
    if (!saved.put(doc["ssid"], doc["password"], true)) return false;
    if (doc["extra"].isNull()) return true;
    if (!doc["extra"].is<JsonArrayConst>()) return false;
    for (JsonObjectConst item : doc["extra"].as<JsonArrayConst>()) {
        const uint8_t next = saved.count + 1;
        if (item.size() != 2 || saved.put(item["ssid"], item["password"], true) != next)
            return false;
    }
    if (!doc["preferred"].is<uint8_t>() || !saved.prefer(doc["preferred"])) return false;
    doc.remove("extra");
    doc.remove("preferred");
    return true;
}

inline bool pack(JsonDocument& doc, const Profiles& saved) {
    doc.remove("ssid");
    doc.remove("password");
    doc.remove("extra");
    doc.remove("preferred");
    if (!saved.count) return !saved.preferred && !doc.overflowed();
    if (!saved.preferred || saved.preferred > saved.count) return false;
    doc["ssid"] = saved.entries[0].ssid;
    doc["password"] = saved.entries[0].password;
    if (saved.count > 1) {
        doc["preferred"] = saved.preferred;
        JsonArray extras = doc["extra"].to<JsonArray>();
        for (uint8_t i = 1; i < saved.count; ++i) {
            JsonObject item = extras.add<JsonObject>();
            item["ssid"] = saved.entries[i].ssid;
            item["password"] = saved.entries[i].password;
        }
    }
    return !doc.overflowed();
}
}  // namespace wifi_profiles
