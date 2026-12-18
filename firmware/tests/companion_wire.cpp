#include "companion_wire.h"
#include <cassert>

using namespace companion;

int main() {
    Upgrade upgrade{};
    assert(!upgrade.ok());
    assert(upgrade.field("connection", "Upgrade", "challenge"));
    assert(upgrade.field("upgrade", "WebSocket", "challenge"));
    assert(!upgrade.field("sec-websocket-accept", "wrong", "challenge"));
    assert(!upgrade.ok());
    assert(upgrade.field("sec-websocket-accept", "challenge", "challenge"));
    assert(upgrade.ok());
    assert(!upgrade.field("sec-websocket-accept", "challenge", "challenge"));
    assert(!upgrade.field("sec-websocket-extensions", "permessage-deflate", "challenge"));
    assert(!upgrade.field("sec-websocket-protocol", "example", "challenge"));

    Messages messages{};
    assert(messages.accept(0x81, 192 * 1024));
    assert(!messages.accept(0x81, 192 * 1024 + 1));
    assert(!messages.accept(0x81, UINT64_MAX));
    assert(!messages.accept(0x82, 640));
    assert(!messages.accept(0xc1, 64));
    assert(!messages.accept(0x80, 3));
    assert(messages.accept(0x01, 65536));
    assert(messages.accept(0x89, 125));
    assert(!messages.accept(0x09, 0));
    assert(!messages.accept(0x8a, 126));
    assert(!messages.accept(0x81, 1));
    assert(messages.accept(0x00, 65536));
    assert(!messages.accept(0x80, 65537));
    assert(messages.accept(0x80, 65536));
    assert(!messages.partial && !messages.used);
    assert(!messages.accept(0x88, 1));
    assert(messages.accept(0x88, 2));

    uint8_t header[8], mask[4] = {1, 2, 3, 4};
    assert(clientHeader(1, 125, mask, header) == 6);
    assert(header[0] == 0x81 && header[1] == 253 && !memcmp(header+2, mask, 4));
    assert(clientHeader(1, 32768, mask, header) == 8);
    assert(header[1] == 254 && header[2] == 128 && !header[3] && !memcmp(header+4, mask, 4));
    assert(!clientHeader(1, 32769, mask, header));
    assert(!canQueuePcm(0) && !canQueuePcm(1) && canQueuePcm(2));
    assert(!clientHeader(2, 639, mask, header) && !clientHeader(2, 641, mask, header));
    assert(clientHeader(2, 640, mask, header) == 8);
    assert(header[0] == 0x82 && header[2] == 2 && header[3] == 128);

    Backoff retry{};
    const unsigned expected[] = {1000, 2000, 4000, 8000, 16000, 30000, 30000};
    for (unsigned ms : expected) assert(retry.delayMs(0) == ms);
    assert(retry.delayMs(1234) < 30000);
    retry = {};
    assert(retry.delayMs(UINT32_MAX) >= 800);
}
