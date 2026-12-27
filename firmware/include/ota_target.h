#pragma once

#include "board_identity.h"

#include <string.h>

namespace ota {
namespace logic {

// Keep one complete marker in the application. The scanner indexes this same
// object in live code so linker section GC cannot discard it. sizeof below
// does not emit a second copy of the marker prefix.
static const char kRunningTarget[] __attribute__((used)) =
    "VIBERING_TARGET:" VIBERING_BOARD_ID ":" VIBERING_VERSION ":END";

class ImageTarget {
    static constexpr size_t kPrefixSize = sizeof("VIBERING_TARGET:") - 1;
    static constexpr size_t kBoardEnd = kPrefixSize + sizeof(VIBERING_BOARD_ID ":") - 1;
    const char* version_;
    size_t versionSize_;
    size_t matched_ = 0;
    bool found_ = false;
    bool failed_ = false;

    char expected() const {
        if (matched_ < kBoardEnd) return kRunningTarget[matched_];
        const size_t i = matched_ - kBoardEnd;
        return i < versionSize_ ? version_[i] : ":END"[i - versionSize_];
    }

public:
    // Borrow the validated manifest's version for the lifetime of this stream.
    explicit ImageTarget(const char* version) : version_(version), versionSize_(strlen(version)) {}

    bool feed(const char* bytes, size_t len) {
        if (failed_) return false;
        for (size_t i = 0; i < len; ++i) {
            if (bytes[i] != expected()) {
                // Once the reserved prefix is complete, any mismatch is fatal.
                if (matched_ >= kPrefixSize) {
                    failed_ = true;
                    return false;
                }
                // Only the first byte of the prefix is 'V'.
                matched_ = bytes[i] == kRunningTarget[0] ? 1 : 0;
                continue;
            }
            ++matched_;
            if (matched_ == kPrefixSize && found_) {
                failed_ = true;
                return false;
            }
            if (matched_ == kBoardEnd + versionSize_ + sizeof(":END") - 1) {
                found_ = true;
                matched_ = 0;
            }
        }
        return true;
    }

    bool valid() const { return found_ && !failed_; }
};

}  // namespace logic
}  // namespace ota
