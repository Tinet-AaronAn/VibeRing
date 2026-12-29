#pragma once

#include <Arduino.h>
#include <WiFiClientSecure.h>
#include "companion_wire.h"

namespace companion {
// One TLS connection per attempt. No reconnects below the session layer:
// frames queued for a previous connection must never cross a new handshake.
class Socket {
public:
    bool open();
    bool poll(String& text);
    bool send(const char* text) { return send(1, reinterpret_cast<const uint8_t*>(text), strlen(text)); }
    bool send(uint8_t op, const uint8_t* data, size_t size);
    int writeError() {
        char unused[64]{};
        return tls.lastError(unused, sizeof(unused));
    }
    uint16_t closeCode = 0;
    uint16_t refusedHttp = 0;  // HTTP gateway, before the authenticated hello
private:
    WiFiClientSecure tls;
    Messages messages{};
    String buffer;
    size_t remaining = 0;
    uint32_t since = 0;
    bool readBytes(uint8_t* out, size_t count, uint32_t start);
    bool header(String& line, uint32_t start);
    bool next();
};
}
