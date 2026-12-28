#pragma once

#include "ota_download.h"

namespace ota {
namespace logic {

// Keep metadata outside the 6 MiB image area. A checkpoint is published
// only after writing the corresponding whole block. The last block is
// committed by finish(), after the HTTP parser saw the message terminator.
template<class Storage, class Writer>
class StagedImage {
    static constexpr uint32_t block = 65536;
    static constexpr uint32_t sector = 4096;
    struct Identity {
        uint32_t magic, size;
        char board[24], version[kVersionSize], sha[kSha256HexSize];
    };
    struct Checkpoint { uint32_t end, crc, inverse; };
    static_assert(sizeof(Identity) + sizeof(Checkpoint) * (kMaxFirmwareSize / block) <= sector,
                  "checkpoint log must fit a sector");
    const Manifest& image;
    Storage& flash;
    Writer& writer;
    char* buffer;
    uint32_t capacity;
    uint32_t used = 0, crc = 0;

    Result io() const { return {Error::Cache, 0, flash.error}; }
    uint32_t entry(uint32_t start) const {
        return sizeof(Identity) + (start / block) * sizeof(Checkpoint);
    }
    Result checkpoint() {
        Checkpoint c{used, crc, ~crc};
        if (!flash.publish(entry(used - 1), &c, sizeof(c))) return io();
        crc = 0;
        return {};
    }
    Result reset(ImageTarget& target) {
        used = crc = 0;
        target = ImageTarget(image.version);
        Identity id{};
        id.magic = 0x3141544f;
        id.size = image.size;
        strcpy(id.board, VIBERING_BOARD_ID);
        strcpy(id.version, image.version);
        strcpy(id.sha, image.sha256);
        if (!flash.reset() || !flash.publish(0, &id, sizeof(id))) return io();
        return {};
    }

public:
    StagedImage(const Manifest& m, Storage& storage, Writer& dst, char* scratch, uint32_t n)
        : image(m), flash(storage), writer(dst), buffer(scratch), capacity(n) {}

    Result restore(ImageTarget& target, uint32_t& offset) {
        offset = 0;
        if (!image.size || image.size > kMaxFirmwareSize || !capacity) return {Error::Size};
        Identity id{};
        if (!flash.metadata(0, &id, sizeof(id))) return io();
        if (id.magic != 0x3141544f || id.size != image.size ||
            strncmp(id.board, VIBERING_BOARD_ID, sizeof(id.board)) ||
            strncmp(id.version, image.version, sizeof(id.version)) ||
            strncmp(id.sha, image.sha256, sizeof(id.sha))) return reset(target);
        while (used < image.size) {
            Checkpoint c;
            if (!flash.metadata(entry(used), &c, sizeof(c))) return io();
            if (c.end == UINT32_MAX && c.crc == UINT32_MAX && c.inverse == UINT32_MAX) break;
            const uint32_t end = image.size - used < block ? image.size : used + block;
            if (c.end != end || c.inverse != ~c.crc) return reset(target);
            uint32_t actual = 0;
            while (used < end) {
                const uint32_t n = end - used < capacity ? end - used : capacity;
                if (!flash.read(used, buffer, n)) return io();
                actual = flash.checksum(actual, buffer, n);
                if (!target.feed(buffer, n)) return reset(target);
                used += n;
            }
            if (actual != c.crc) return reset(target);
        }
        offset = used;
        return {};
    }

    Result write(const char* bytes, size_t length) {
        if (length > image.size - used) return {Error::Size};
        while (length) {
            if (!(used % sector) && !flash.erase(used, sector)) return io();
            const size_t room = sector - used % sector;
            const size_t n = length < room ? length : room;
            if (!flash.write(used, bytes, n)) return io();
            crc = flash.checksum(crc, bytes, n);
            bytes += n;
            length -= n;
            used += n;
            if (!(used % block) && used < image.size) {
                const auto result = checkpoint();
                if (result.error != Error::None) return result;
            }
        }
        return {};
    }

    Result finish(bool restored = false) {
        if (used != image.size) return {Error::Size};
        if (!restored) {
            const auto saved = checkpoint();
            if (saved.error != Error::None) return saved;
        }
        // Verify the bytes read back, not just the network input. Only then
        // may Writer::write erase the first inactive application sector.
        ImageTarget scan(image.version);
        for (uint32_t pos = 0; pos < used;) {
            const uint32_t n = used - pos < capacity ? used - pos : capacity;
            if (!flash.read(pos, buffer, n)) return io();
            if (!scan.feed(buffer, n)) return {Error::Target};
            if (!flash.hash(buffer, n)) return {Error::Digest};
            pos += n;
        }
        if (!scan.valid() || !flash.matches(image.sha256)) {
            if (!flash.reset()) return io();
            return {scan.valid() ? Error::Digest : Error::Target};
        }
        for (uint32_t pos = 0; pos < used;) {
            const uint32_t n = used - pos < capacity ? used - pos : capacity;
            if (!flash.read(pos, buffer, n)) return io();
            const Result result = writer.write(buffer, n);
            if (result.error != Error::None) return result;
            pos += n;
        }
        return writer.finish();
    }
};
}  // namespace logic
}  // namespace ota
