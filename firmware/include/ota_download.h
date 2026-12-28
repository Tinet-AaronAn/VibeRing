#pragma once

#include "ota_logic.h"
#include "ota_range.h"
#include "ota_target.h"

namespace ota {
namespace logic {

// The TLS client and HTTP parser are per request. This object, the digest
// and the sequential OTA writer survive reconnects for one pinned manifest.
template<class Sink>
struct Download {
    const Manifest& image;
    Sink& sink;
    ImageTarget target;
    uint32_t written = 0;

    Download(const Manifest& m, Sink& s) : image(m), sink(s), target(m.version) {}

    int request(char* dst, size_t capacity, const char* host, const char* version) const {
        char range[48] = {};
        if (written)
            snprintf(range, sizeof(range), "Range: bytes=%lu-\r\n", (unsigned long)written);
        return snprintf(dst, capacity,
            "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n"
            "Accept: application/octet-stream\r\nAccept-Encoding: identity\r\n"
            "X-VibeRing-Version: %s\r\n%s\r\n", image.path, host, version, range);
    }

    Result validate(RangeHeaders& headers, int http) const {
        if (http != 200 && http != 206) return {Error::Http, http};
        if (!headers.accept(http, written, image.size)) return {Error::Range, http};
        return {Error::None, http};
    }

    Result append(const char* data, size_t n) {
        if (!n) return {};
        if (n > image.size - written) return {Error::Size};
        if (!target.feed(data, n)) return {Error::Target};
        const Result result = sink.write(data, n);
        if (result.error == Error::None) written += uint32_t(n);
        return result;
    }

    template<class Exchange, class Retry>
    Result run(Exchange exchange, Retry retry) {
        for (;;) {
            Result result = exchange(*this);
            if (result.error == Error::None && written == image.size) {
                if (!target.valid()) return {Error::Target, result.http};
                Result done = sink.finish();
                done.http = result.http;
                return done;
            }
            if (result.error == Error::None) result.error = Error::Disconnected;
            // Missing HTTP terminator after the last byte: never commit a
            // partial response, or issue a range at EOF.
            if (written == image.size || !result.transient() || !retry(result)) return result;
        }
    }
};

}  // namespace logic
}  // namespace ota
