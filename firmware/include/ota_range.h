#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace ota {
namespace logic {

// One instance per HTTP response. http_parser may split either callback at
// any byte; only a switch from value to field terminates a header.
class RangeHeaders {
public:
    bool field(const char* data, size_t len) {
        if (failed_ || (!data && len)) return fail();
        if (!len) return true;
        if (part_ != Name && !finish()) return fail();
        for (size_t i = 0; i < len; ++i) {
            if (static_cast<unsigned char>(data[i]) <= ' ') return fail();
            // A saturated name is longer than every recognized name.
            if (used_ < sizeof(buf_) - 1) buf_[used_++] = lower(data[i]);
        }
        return true;
    }

    bool value(const char* data, size_t len) {
        if (failed_ || (!data && len)) return fail();
        if (part_ == Name) {
            if (!used_) return fail();
            buf_[used_] = '\0';
            if (!strcmp(buf_, "content-range")) part_ = Range;
            else if (!strcmp(buf_, "content-length")) part_ = Length;
            else if (!strcmp(buf_, "content-encoding")) part_ = Encoding;
            else if (!strcmp(buf_, "transfer-encoding")) part_ = Transfer;
            else part_ = Other;
            used_ = 0;
        }
        if (part_ == Other) return true;
        for (size_t i = 0; i < len; ++i) {
            const char c = data[i];
            if (space(c) && (!used_ || used_ == sizeof(buf_) - 1)) continue;
            if (!c || used_ == sizeof(buf_) - 1) return fail();
            buf_[used_++] = lower(c);
        }
        return true;
    }

    // Called at on_headers_complete. The body consumer must still verify
    // the number of decoded bytes, including for chunked responses.
    bool accept(int http, uint32_t offset, uint32_t total) {
        if (failed_ || !finish()) return fail();
        if (offset >= total || (hasLength_ && (chunked_ || length_ != total - offset)))
            return false;
        if (!offset) return http == 200 && !hasRange_;
        return http == 206 && hasRange_ && first_ == offset &&
               last_ == total - 1 && size_ == total;
    }

private:
    enum Part : uint8_t { Name, Other, Range, Length, Encoding, Transfer };
    Part part_ = Name;
    bool failed_ = false;
    bool hasRange_ = false, hasLength_ = false, hasEncoding_ = false, chunked_ = false;
    uint32_t first_ = 0, last_ = 0, size_ = 0, length_ = 0;
    // "bytes " + three uint32 decimal numbers + two separators fits in 38.
    char buf_[48] = {};
    uint8_t used_ = 0;

    bool fail() {
        failed_ = true;
        return false;
    }

    static char lower(char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    }

    static bool space(char c) { return c == ' ' || c == '\t'; }

    static bool decimal(const char*& p, uint32_t& out) {
        if (*p < '0' || *p > '9') return false;
        out = 0;
        do {
            const uint32_t digit = static_cast<uint32_t>(*p++ - '0');
            if (out > (UINT32_MAX - digit) / 10u) return false;
            out = out * 10u + digit;
        } while (*p >= '0' && *p <= '9');
        return true;
    }

    bool finish() {
        if (part_ == Name) return used_ == 0;
        while (used_ && space(buf_[used_ - 1])) --used_;
        buf_[used_] = '\0';
        const char* p = buf_;
        switch (part_) {
        case Range:
            if (hasRange_ || strncmp(p, "bytes ", 6)) return false;
            p += 6;
            if (!decimal(p, first_) || *p++ != '-' || !decimal(p, last_) ||
                *p++ != '/' || !decimal(p, size_) || *p) return false;
            hasRange_ = true;
            break;
        case Length:
            if (hasLength_ || !decimal(p, length_) || *p) return false;
            hasLength_ = true;
            break;
        case Encoding:
            if (hasEncoding_ || strcmp(p, "identity")) return false;
            hasEncoding_ = true;
            break;
        case Transfer:
            if (chunked_ || strcmp(p, "chunked")) return false;
            chunked_ = true;
            break;
        default:
            break;
        }
        part_ = Name;
        used_ = 0;
        return true;
    }
};

}  // namespace logic
}  // namespace ota
