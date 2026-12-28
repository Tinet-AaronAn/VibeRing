#pragma once

#include "private_cache.h"
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#include <string.h>

namespace private_cache {

// Device secret and epoch are in NVS. This protects isolated cache data,
// not a full dump of a stock board without flash encryption.
struct Epoch { uint8_t bytes[16]; };
struct Binding { Epoch id, salt; }; // salt stays in NVS; only id is persisted in each slot
struct Header {
    uint32_t magic, kind, slot, length, created, ttl;
    Epoch epoch;
    uint8_t nonce[12], tag[16];
};
static_assert(sizeof(Header) == 68, "cache record ABI");
constexpr uint32_t magic = 0x31435256;  // VRC1
constexpr uint32_t minClock = 1704067200;
constexpr uint32_t maxTtl = 7 * 86400;

inline bool readable(const Header& h, Kind kind, uint32_t slot, const Epoch& epoch, uint32_t now) {
    return h.magic == magic && h.kind == uint32_t(kind) && h.slot == slot && slot < slots(kind) &&
           h.length && h.length <= maxPayload && h.created >= minClock && now >= h.created &&
           h.ttl <= maxTtl && now - h.created < h.ttl &&
           !memcmp(&h.epoch, &epoch, sizeof(epoch));
}

class Key {
    uint8_t bytes[32]{};
    bool valid = false;
public:
    ~Key() { clear(); }
    void clear() {
        valid = false;
        mbedtls_platform_zeroize(bytes, sizeof(bytes));
    }
    bool derive(const char* secret, const uint8_t (&mac)[6]) {
        clear();
        if (!secret || strlen(secret) != 64) return false;
        const char label[] = "VibeRing/private-cache/v1";
        uint8_t context[sizeof(label) + sizeof(mac)];
        memcpy(context, label, sizeof(label));
        memcpy(context + sizeof(label), mac, sizeof(mac));
        const auto* sha = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
        valid = sha && !mbedtls_md_hmac(sha, reinterpret_cast<const uint8_t*>(secret), 64,
                                       context, sizeof(context), bytes);
        return valid;
    }
    bool crypt(bool seal, const Binding& binding, Header& h, const void* in, void* out) const {
        if (!valid || !in || !out || !h.length || h.length > maxPayload) return false;
        if (memcmp(&binding.id, &h.epoch, sizeof(Epoch))) return false;
        const auto* aad = reinterpret_cast<const uint8_t*>(&h);
        const auto* input = static_cast<const uint8_t*>(in);
        auto* output = static_cast<uint8_t*>(out);
        mbedtls_gcm_context ctx;
        mbedtls_gcm_init(&ctx);
        uint8_t scoped[32]{};
        const auto* sha = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
        int rc = sha ? mbedtls_md_hmac(sha, bytes, sizeof(bytes), binding.salt.bytes,
                                       sizeof(Epoch), scoped) : -1;
        if (!rc) rc = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, scoped, 256);
        mbedtls_platform_zeroize(scoped, sizeof(scoped));
        if (!rc) {
            rc = seal ? mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, h.length,
                h.nonce, sizeof(h.nonce), aad, offsetof(Header, tag), input, output, sizeof(h.tag), h.tag)
                : mbedtls_gcm_auth_decrypt(&ctx, h.length, h.nonce, sizeof(h.nonce), aad,
                offsetof(Header, tag), h.tag, sizeof(h.tag), input, output);
        }
        mbedtls_gcm_free(&ctx);
        if (rc) mbedtls_platform_zeroize(output, h.length);
        return rc == 0;
    }
};
}  // namespace private_cache
