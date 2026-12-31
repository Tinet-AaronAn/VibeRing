#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// RFC 6455 subset used by Companion v1. No extensions, subprotocols or
// incoming binary messages. The limit applies to the whole fragmented message.
namespace companion {
constexpr size_t maxDown = 192 * 1024, maxUp = 32768, pcmBytes = 640;
constexpr uint32_t heartbeat = 25000, timeout = 65000;
constexpr int legacyTasks = 10, maxTasks = 32, maxArchived = 64;

template<size_t N>
bool hello(char (&out)[N], const char* token, const char* board, const char* version) {
    const int size = snprintf(out, N,
        R"({"type":"hello","v":1,"token":"%s","caps":["status","preview","prompt","pcm","approval","answer","dictation"],)"
        R"("taskLimit":%d,"boardId":"%s","firmwareVersion":"%s","ota":true})",
        token, maxTasks, board, version);
    return size > 0 && size_t(size) < N;
}

// The UI is the sole producer. Keep the final queue slot for audio.cancel
// on congestion or audio.end immediately after the last PCM frame.
constexpr bool canQueuePcm(size_t freeSlots) { return freeSlots > 1; }

struct Backoff {
    uint8_t failures;
    uint32_t delayMs(uint32_t random) {
        uint32_t base = failures < 5 ? (1000u << failures) : 30000u;
        if (failures < 5) ++failures;
        return base - random % (base / 5 + 1);
    }
};

struct Messages {
    size_t used;
    bool partial;
    bool accept(uint8_t first, uint64_t size) {
        if (first & 0x70) return false;
        const uint8_t op = first & 15;
        const bool fin = first & 0x80;
        if (op >= 8) return fin && size <= 125 &&
            ((op == 8 && size != 1) || op == 9 || op == 10);
        if (op != (partial ? 0 : 1) || size > maxDown - used) return false;
        partial = !fin;
        used = fin ? 0 : used + size;
        return true;
    }
};

inline size_t clientHeader(uint8_t op, size_t size, const uint8_t key[4], uint8_t out[8]) {
    if ((op == 1 && size > maxUp) || (op == 2 && size != pcmBytes) ||
        ((op == 8 || op == 10) && size > 125) ||
        (op != 1 && op != 2 && op != 8 && op != 10)) return 0;
    out[0] = 0x80 | op;
    out[1] = 0x80 | (size < 126 ? size : 126);
    size_t n = 2;
    if (size >= 126) {
        out[n++] = size >> 8;
        out[n++] = size & 255;
    }
    memcpy(out+n, key, 4);
    return n+4;
}

// The server must echo the challenge digest and must not negotiate an
// extension (including compression) or a protocol that we didn't offer.
struct Upgrade {
    bool websocket, connection, digest;
    bool field(const char* name, const char* value, const char* expected) {
        if (!strcmp(name, "upgrade")) {
            websocket = !strcasecmp(value, "websocket");
            return websocket;
        }
        if (!strcmp(name, "connection")) {
            connection = !strcasecmp(value, "upgrade");
            return connection;
        }
        if (!strcmp(name, "sec-websocket-accept")) {
            if (digest || strcmp(value, expected)) return false;
            digest = true;
            return true;
        }
        return strcmp(name, "sec-websocket-extensions") && strcmp(name, "sec-websocket-protocol");
    }
    bool ok() const { return websocket && connection && digest; }
};
}  // namespace companion
