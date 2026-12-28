#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace photo {
// The round panel is 466 x 466. The device stores an exact full-screen
// little-endian RGB565 bitmap; uploaders crop and resize before sending it.
constexpr uint16_t width = 466;
constexpr uint16_t height = 466;
constexpr uint16_t formatRgb565 = 1;
constexpr uint32_t payloadSize = uint32_t(width) * height * 2;
constexpr uint32_t headerMagic = 0x48505256;  // "V R P H" in little-endian bytes.
constexpr uint16_t headerVersion = 1;
constexpr uint32_t headerSize = 64;
constexpr uint32_t slotSize = 512 * 1024;
constexpr uint32_t splashMs = 2000;
// Source-image limits are shared by the USB utility and the workbench upload.
constexpr uint32_t maxSourceBytes = 8 * 1024 * 1024;
constexpr uint16_t minSourceSide = 256;
constexpr uint16_t maxSourceSide = 4096;
enum class Source : uint8_t { Usb, Cloud };

#pragma pack(push, 1)
struct Header {
  uint32_t magic;
  uint16_t version;
  uint16_t format;
  uint16_t width;
  uint16_t height;
  uint32_t sequence;
  uint32_t length;
  uint32_t crc32;
  uint8_t reserved[40];
};
#pragma pack(pop)
static_assert(sizeof(Header) == headerSize, "Photo header layout changed");
static_assert(headerSize + payloadSize <= slotSize, "Photo does not fit one slot");

inline uint32_t crc32Start() { return 0xffffffffu; }
inline uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t length) {
  for (size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return crc;
}
inline uint32_t crc32Finish(uint32_t crc) { return crc ^ 0xffffffffu; }
inline uint32_t crc32(const uint8_t* data, size_t length) {
  return crc32Finish(crc32Update(crc32Start(), data, length));
}

inline bool validHeader(const Header& h) {
  if (h.magic != headerMagic || h.version != headerVersion || h.format != formatRgb565 ||
      h.width != width || h.height != height || h.length != payloadSize) return false;
  for (uint8_t b : h.reserved) if (b) return false;
  return true;
}
inline Header makeHeader(uint32_t sequence, uint32_t crc) {
  Header h{};
  h.magic = headerMagic;
  h.version = headerVersion;
  h.format = formatRgb565;
  h.width = width;
  h.height = height;
  h.sequence = sequence;
  h.length = payloadSize;
  h.crc32 = crc;
  return h;
}

// A wake splash is shown for a fixed interval, but any input may dismiss it.
struct Splash {
  uint32_t until = 0;
  bool active = false;

  void start(uint32_t now) {
    until = now + splashMs;
    active = true;
  }
  bool showing(uint32_t now) const {
    return active && int32_t(until - now) > 0;
  }
  bool expire(uint32_t now) {
    if (!active || showing(now)) return false;
    active = false;
    return true;
  }
  void skip() { active = false; }
};

// Two application-owned flash slots, committed payload first and header last.
// A power loss leaves the previous complete slot selectable.
template <class Flash>
class Store {
 public:
  explicit Store(Flash& flash) : flash_(flash) {}

  bool begin() {
    active_ = -1;
    header_ = {};
    Header a{}, b{};
    const bool va = readHeader(0, a), vb = readHeader(1, b);
    if (!va && !vb) return false;
    active_ = va && (!vb || a.sequence >= b.sequence) ? 0 : 1;
    header_ = active_ == 0 ? a : b;
    return validHeader(header_);
  }

  bool load(uint8_t* out, size_t capacity) {
    if (capacity < payloadSize) return false;
    Header a{}, b{};
    const bool va = readHeader(0, a), vb = readHeader(1, b);
    const int first = va && (!vb || a.sequence >= b.sequence) ? 0 : (vb ? 1 : -1);
    if (first < 0) return false;
    const int order[2] = {first, first ^ 1};
    for (int slot : order) {
      const Header& h = slot == first ? (first == 0 ? a : b) : (first == 0 ? b : a);
      if (!validHeader(h)) continue;
      if (!flash_.read(uint32_t(slot) * slotSize + headerSize, out, payloadSize)) continue;
      if (crc32(out, payloadSize) != h.crc32) continue;
      active_ = slot;
      header_ = h;
      return true;
    }
    return false;
  }

  // Optional metadata lives after the bitmap, outside the v1 header and CRC.
  // It shares the slot's erase and header-last commit with the primary photo.
  bool write(const uint8_t* data, const void* metadata = nullptr, size_t size = 0) {
    if (size > 256 || (size && !metadata)) return false;
    uint32_t seq = 1;
    for (int slot = 0; slot < 2; ++slot) {
      Header h{};
      if (readHeader(slot, h) && h.sequence >= seq) {
        if (h.sequence == 0xffffffffu) return false;
        seq = h.sequence + 1;
      }
    }
    const uint32_t crc = crc32(data, payloadSize);
    int target = active_ == 0 ? 1 : 0;
    if (active_ < 0) {
      // Without a valid active slot, prefer the slot with no stale high sequence.
      target = 0;
    }
    const uint32_t base = uint32_t(target) * slotSize;
    if (!flash_.erase(base, slotSize)) return false;
    if (!flash_.write(base + headerSize, data, payloadSize)) return false;
    // Verify the persisted bytes before publishing the header.
    uint8_t chunk[256];
    uint32_t check = crc32Start();
    for (uint32_t off = 0; off < payloadSize; off += sizeof(chunk)) {
      const uint32_t n = payloadSize - off < sizeof(chunk) ? payloadSize - off : sizeof(chunk);
      if (!flash_.read(base + headerSize + off, chunk, n)) return false;
      check = crc32Update(check, chunk, n);
    }
    if (crc32Finish(check) != crc) return false;
    if (size) {
      const uint32_t offset = base + headerSize + payloadSize;
      if (!flash_.write(offset, metadata, size) || !flash_.read(offset, chunk, size) ||
          memcmp(chunk, metadata, size) != 0) return false;
    }
    const Header next = makeHeader(seq, crc);
    if (!flash_.write(base, &next, sizeof(next))) return false;
    Header read{};
    if (!readHeader(target, read) || read.sequence != seq || read.crc32 != crc) return false;
    active_ = target;
    header_ = next;
    return true;
  }

  bool clear(bool full = false) {
    bool ok = true;
    for (int slot = 0; slot < 2; ++slot)
      ok = flash_.erase(uint32_t(slot) * slotSize, full ? slotSize : 4096) && ok;
    active_ = -1;
    header_ = {};
    return ok;
  }

  bool present() const { return active_ >= 0 && validHeader(header_); }
  int slot() const { return active_; }
  uint32_t sequence() const { return present() ? header_.sequence : 0; }
  uint32_t payloadCrc() const { return present() ? header_.crc32 : 0; }

 private:
  bool readHeader(int slot, Header& h) const {
    if (!flash_.read(uint32_t(slot) * slotSize, &h, sizeof(h))) return false;
    return validHeader(h);
  }

  Flash& flash_;
  int active_ = -1;
  Header header_{};
};

}  // namespace photo

namespace photo {
// Firmware runtime (implemented in src/photo.cpp; not used by host unit tests).
bool begin();
bool ready();
// Call once per interactive wake, not once per frame.
bool prepareWake();
unsigned count();
unsigned capacity();
const uint16_t* pixels();
// The committed primary CRC is independent of the in-memory wake cursor.
uint32_t activeCrc();
bool uploadBegin(uint32_t length, uint32_t crc, Source source = Source::Usb);
bool uploadChunk(uint32_t offset, const uint8_t* data, size_t length);
bool uploadBase64(uint32_t offset, const char* encoded, size_t length);
bool uploadCommit();
void uploadAbort();
bool uploadActive();
bool cloudUploadActive();
uint32_t uploadReceived();
bool clear();
uint32_t clearGeneration();
}  // namespace photo
