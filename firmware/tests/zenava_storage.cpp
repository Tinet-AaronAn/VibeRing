#include "zenava_storage.h"
#include <cassert>
#include <string>

using namespace zenava::auth;

int main() {
    const std::string usb(64, 'a'), first(43, 'R'), rotated(43, 'S');
    const uint8_t watch[] = {0, 1, 2, 3, 4, 5}, other[] = {0, 1, 2, 3, 4, 6};
    BindingRecord saved{};
    for (unsigned i = 0; i < sizeof(saved.nonce); ++i) saved.nonce[i] = i;
    {
        BindingKey key;
        assert(!key.seal(first.c_str(), saved));
        assert(key.derive(usb.c_str(), watch));
        assert(!key.seal("3BC4-DA99", saved));
        assert(key.seal(first.c_str(), saved));
    }

    // Pin the v1 on-flash format across releases, independently generated
    // using Python's HMAC-SHA256 and cryptography AESGCM.
    if (!strcmp(kHost, "zenava-harness-dev.hs-sh.tinetcloud.com")) {
        const char* hex = "0123456789abcdef";
        std::string encoded;
        const auto* bytes = reinterpret_cast<const uint8_t*>(&saved);
        for (size_t i = 0; i < sizeof(saved); ++i) {
            encoded += hex[bytes[i] >> 4];
            encoded += hex[bytes[i] & 15];
        }
        assert(encoded == "000102030405060708090a0b"
                          "dfa4276152ad5f7974d0d3438b5794413a14ced97de5eabcf4c482a9286c6466"
                          "088d1ef05c2ba3d8998643b5b685ca4b6ba9799e2b4aa85b99d3e5");
    }

    char token[kTokenSize]{};
    {
        BindingKey reboot;
        assert(reboot.derive(usb.c_str(), watch));
        assert(reboot.open(saved, token) && token == first);
        ++saved.nonce[0];
        assert(reboot.seal(rotated.c_str(), saved));
    }
    BindingKey updated;
    assert(updated.derive(usb.c_str(), watch));
    assert(updated.open(saved, token) && token == rotated);
    for (size_t i = 0; i < sizeof(saved); ++i) {
        auto damaged = saved;
        reinterpret_cast<uint8_t*>(&damaged)[i] ^= 1;
        assert(!updated.open(damaged, token));
        for (char c : token) assert(!c);
    }
    assert(updated.derive(usb.c_str(), other) && !updated.open(saved, token));
    assert(updated.derive(std::string(64, 'b').c_str(), watch) && !updated.open(saved, token));
    assert(updated.derive(usb.c_str(), watch));
    updated.clear();
    assert(!updated.open(saved, token) && !updated.seal(first.c_str(), saved));
}
