#pragma once

#include <ArduinoJson.h>
#include <stdio.h>
#include "photo.h"

namespace photo {
inline bool isReply(bool snapshot, JsonVariantConst type) {
  return snapshot && (type == "photo.chunk" || type == "photo.error");
}

// The welcome belongs to the connection, not to the task projection replaced
// on every snapshot. A CRC of zero is valid and distinct from no offer.
class Sync {
 public:
  void offer(uint32_t crc) {
    revision_ = crc;
    pending_ = true;
  }

  void abort() {
    if (active_) uploadAbort();
    active_ = false;
  }

  void reset() {
    abort();
    pending_ = false;
  }

  bool start(bool online) {
    if (!pending_ || active_ || !online || uploadActive()) return false;
    if (ready() && activeCrc() == revision_) {
      pending_ = false;
      return false;
    }
    active_ = uploadBegin(payloadSize, revision_);
    return active_;
  }

  enum Result { Stop, More, Saved };
  Result receive(JsonObjectConst root) {
    if (!active_) return Stop;
    if (root["type"] == "photo.error") {
      reset();
      return Stop;
    }
    const uint32_t offset = uploadReceived();
    char id[24];
    snprintf(id, sizeof(id), "photo-%u", unsigned(offset));
    const JsonString data = root["data"].as<JsonString>();
    if (!uploadActive() || root["id"] != id || root["offset"] != offset ||
        root["total"] != payloadSize || root["crc"] != revision_ || !data ||
        !uploadBase64(offset, data.c_str(), data.size())) {
      abort();
      return Stop;
    }
    if (uploadReceived() != payloadSize) return More;
    active_ = false;
    pending_ = !uploadCommit();
    return pending_ ? Stop : Saved;
  }

 private:
  uint32_t revision_ = 0;
  bool pending_ = false;
  bool active_ = false;
};
}  // namespace photo
