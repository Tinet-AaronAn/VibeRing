#include "zenava_socket.h"
#include "zenava_auth.h"
#include <mbedtls/base64.h>
#include <mbedtls/sha1.h>

namespace companion {
bool Socket::readBytes(uint8_t* out, size_t count, uint32_t start) {
    while (count && millis() - start < 5000) {
        int got = tls.read(out, count);
        if (got > 0) {
            out += got;
            count -= got;
        } else if (!tls.connected()) return false;
        else delay(1);
    }
    return count == 0;
}

bool Socket::header(String& line, uint32_t start) {
    line = "";
    uint8_t c;
    while (line.length() < 1024 && readBytes(&c, 1, start)) {
        if (c == '\r') return readBytes(&c, 1, start) && c == '\n';
        if (!c || c == '\n' || !line.concat(char(c))) return false;
    }
    return false;
}

bool Socket::open() {
    if (!zenava::connectTls(tls)) return false;
    uint8_t nonce[16], key[25]{}, digest[20], expected[29]{};
    esp_fill_random(nonce, sizeof(nonce));
    size_t length;
    if (mbedtls_base64_encode(key, sizeof(key), &length, nonce, sizeof(nonce))) return false;
    char challenge[64];
    int n = snprintf(challenge, sizeof(challenge), "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    if (n != 60 || mbedtls_sha1_ret(reinterpret_cast<uint8_t*>(challenge), n, digest) ||
        mbedtls_base64_encode(expected, sizeof(expected), &length, digest, sizeof(digest))) return false;
    char request[512];
    n = snprintf(request, sizeof(request),
                 "GET /v1/device HTTP/1.1\r\nHost: %s\r\nConnection: Upgrade\r\n"
                 "Upgrade: websocket\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: %s\r\n\r\n",
                 zenava::host(), key);
    if (n <= 0 || size_t(n) >= sizeof(request) ||
        tls.write(reinterpret_cast<uint8_t*>(request), n) != size_t(n)) return false;
    const uint32_t start = millis();
    String line;
    if (!header(line, start)) return false;
    if (line == "HTTP/1.1 403" || line.startsWith("HTTP/1.1 403 ")) refusedHttp = 403;
    if (line == "HTTP/1.1 401" || line.startsWith("HTTP/1.1 401 ")) refusedHttp = 401;
    if (!(line == "HTTP/1.1 101" || line.startsWith("HTTP/1.1 101 "))) return false;
    Upgrade upgrade{};
    for (unsigned i = 0; i < 64 && header(line, start); ++i) {
        if (line.isEmpty()) return upgrade.ok();
        const int colon = line.indexOf(':');
        if (colon < 1) return false;
        String name = line.substring(0, colon), value = line.substring(colon + 1);
        name.toLowerCase();
        value.trim();
        if (!upgrade.field(name.c_str(), value.c_str(), reinterpret_cast<char*>(expected))) return false;
    }
    return false;
}

bool Socket::send(uint8_t op, const uint8_t* data, size_t size) {
    uint8_t chunk[1032], key[4];
    esp_fill_random(key, sizeof(key));
    size_t prefix = clientHeader(op, size, key, chunk);
    if (!prefix) return false;
    size_t offset = 0;
    do {
        const size_t count = std::min(size-offset, sizeof(chunk)-prefix);
        for (size_t i = 0; i < count; ++i)
            chunk[prefix+i] = data[offset+i] ^ key[(offset+i) & 3];
        if (tls.write(chunk, count+prefix) != count+prefix) return false;
        offset += count;
        prefix = 0;
    } while (offset < size);
    return true;
}

bool Socket::next() {
    uint8_t bytes[125];
    const uint32_t start = millis();
    if (!readBytes(bytes, 2, start) || (bytes[1] & 0x80)) return false;
    const uint8_t first = bytes[0], op = first & 15;
    uint64_t length = bytes[1];
    if (length >= 126) {
        const unsigned n = length == 126 ? 2 : 8;
        if (!readBytes(bytes, n, start)) return false;
        length = 0;
        for (unsigned i = 0; i < n; ++i) length = (length << 8) | bytes[i];
        if (length < (n == 2 ? 126u : 65536u)) return false;
    }
    if (!messages.accept(first, length)) return false;
    if (op >= 8) {
        if (!readBytes(bytes, length, start)) return false;
        if (op == 8) {
            if (length >= 2) closeCode = uint16_t(bytes[0]) << 8 | bytes[1];
            send(8, bytes, length);
            return false;
        }
        return op == 10 || send(10, bytes, length);
    }
    if (op == 1) since = start;
    remaining = length;
    return buffer.reserve(buffer.length() + remaining);
}

// Read incrementally so a large snapshot cannot starve audio or Wi-Fi scans.
bool Socket::poll(String& text) {
    if ((remaining || messages.partial) && millis() - since > 15000) return false;
    if (tls.available() <= 0) return tls.connected();
    if (!remaining && !next()) return false;
    if (remaining) {
        uint8_t bytes[2049];
        int n = tls.read(bytes, std::min(remaining, sizeof(bytes) - 1));
        if (n <= 0) return tls.connected();
        bytes[n] = 0; // Arduino-ESP32 2.x String::concat copies n+1 bytes.
        if (memchr(bytes, 0, n) || !buffer.concat(reinterpret_cast<const char*>(bytes), n)) return false;
        remaining -= n;
    }
    if (!remaining && !messages.partial && buffer.length()) text = std::move(buffer);
    return true;
}
}  // namespace companion
