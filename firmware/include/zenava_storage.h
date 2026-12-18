#pragma once

#include "zenava_auth_logic.h"
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>

namespace zenava {
namespace auth {
// Stock boards: a single versioned NVS blob, independent of the app version.
// The USB secret is also in flash. This protects the record in isolation,
// not against someone who can read all of an unencrypted device's flash.
struct BindingRecord {
    uint8_t nonce[12];
    uint8_t ciphertext[kTokenSize - 1];
    uint8_t tag[16];
};
static_assert(sizeof(BindingRecord) == 71, "Changing the record requires a new NVS key");

class BindingKey {
    uint8_t key[32]{};
    bool available = false;

public:
    void clear() {
        available = false;
        mbedtls_platform_zeroize(key, sizeof(key));
    }

    ~BindingKey() { clear(); }

    // The factory MAC separates watches initialized by the same computer.
    // It is public context, not the source of key material.
    bool derive(const char* usbSecret, const uint8_t (&mac)[6]) {
        clear();
        if (!usbSecret || strlen(usbSecret) != 64) return false;
        constexpr char label[] = "VibeRing/zenava/refresh/v1";
        uint8_t context[sizeof(label) + sizeof(mac)];
        memcpy(context, label, sizeof(label));
        memcpy(context + sizeof(label), mac, sizeof(mac));
        const auto* sha = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
        available = sha && !mbedtls_md_hmac(sha, reinterpret_cast<const uint8_t*>(usbSecret),
                                            64, context, sizeof(context), key);
        if (!available) clear();
        return available;
    }

    // The caller supplies a fresh hardware-random nonce for every rotation.
    bool seal(const char* token, BindingRecord& record) const {
        if (!available || !validToken(token)) return false;
        mbedtls_gcm_context ctx;
        mbedtls_gcm_init(&ctx);
        const bool ok = !mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 256) &&
            !mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, sizeof(record.ciphertext),
                record.nonce, sizeof(record.nonce), reinterpret_cast<const uint8_t*>(kHost),
                sizeof(kHost) - 1, reinterpret_cast<const uint8_t*>(token), record.ciphertext,
                sizeof(record.tag), record.tag);
        mbedtls_gcm_free(&ctx);
        return ok;
    }

    bool open(const BindingRecord& record, char (&token)[kTokenSize]) const {
        mbedtls_platform_zeroize(token, sizeof(token));
        if (!available) return false;
        mbedtls_gcm_context ctx;
        mbedtls_gcm_init(&ctx);
        const bool ok = !mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 256) &&
            !mbedtls_gcm_auth_decrypt(&ctx, sizeof(record.ciphertext), record.nonce,
                sizeof(record.nonce), reinterpret_cast<const uint8_t*>(kHost), sizeof(kHost) - 1,
                record.tag, sizeof(record.tag), record.ciphertext, reinterpret_cast<uint8_t*>(token)) &&
            validToken(token);
        mbedtls_gcm_free(&ctx);
        if (!ok) mbedtls_platform_zeroize(token, sizeof(token));
        return ok;
    }
};
}  // namespace auth
}  // namespace zenava
