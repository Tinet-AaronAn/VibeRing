#pragma once

#include "photo.h"

namespace photo {
// A USB primary has at most three older USB photos. The fourth resource
// slot is spare until the next primary header is durable. A cloud primary
// may reference all four: it will never need to be copied on replacement.
constexpr unsigned usbSlots = 4;
constexpr uint32_t resourceSize = usbSlots * slotSize;

template <class Flash>
class Album {
 public:
  explicit Album(Flash& primary) : primary_(primary), store_(primary) {}

  bool begin(Flash* resources) {
    resources_ = resources;
    catalog_ = {};
    blocked_ = false;
    if (resources_) {
      uint32_t intent = 0;
      if (!resources_->read(intentOffset, &intent, sizeof(intent))) {
        blocked_ = true;
        return false;
      }
      if (intent == clearMagic) {
        finishClear();
        return false;
      }
    }
    return store_.begin();
  }

  bool load(uint8_t* out, size_t size) {
    catalog_ = {};
    next_ = 0;
    if (blocked_ || !store_.load(out, size)) return false;
    // Never discover photos by scanning resources or the inactive v1 slot.
    // An old firmware write erases this tail along with the primary slot.
    Catalog saved{};
    if (resources_ && primary_.read(primaryOffset() + payloadSize, &saved, sizeof(saved)) &&
        valid(saved)) catalog_ = saved;
    return true;
  }

  bool write(const uint8_t* data, Source source) {
    if (blocked_) return false;
    if (!resources_) return store_.write(data);
    Catalog next{};
    next.magic = catalogMagic;
    next.primaryCrc = crc32(data, payloadSize);
    next.usb = source == Source::Usb;
    if (catalog_.usb && store_.payloadCrc() != next.primaryCrc) {
      // Only a successful USB commit by this version establishes provenance.
      // Copy the primary from flash, never the currently displayed bitmap.
      unsigned slot = 0;
      while (slot < usbSlots && referenced(slot)) ++slot;
      if (slot == usbSlots || !archive(slot)) return false;
      next.refs[next.used++] = {slot, store_.payloadCrc()};
    }
    for (unsigned i = 0; i < catalog_.used && next.used < usbSlots - next.usb; ++i) {
      if (catalog_.refs[i].crc != next.primaryCrc) next.refs[next.used++] = catalog_.refs[i];
    }
    next.checksum = checksum(next);
    if (!store_.write(data, &next, sizeof(next))) return false;
    catalog_ = next;
    next_ = 0;
    return true;
  }

  // out already holds the committed primary on boot/commit. Advance only
  // on a user wake; no flash writes and no second resident display buffer.
  bool prepareWake(uint8_t* out) {
    if (!present() || !out) return false;
    if (next_ == 0) {
      next_ = 1;
      return true;
    }
    if (!catalog_.used) return true;
    while (next_ <= catalog_.used) {
      const Entry& ref = catalog_.refs[next_ - 1];
      if (resources_->read(ref.slot * slotSize, out, payloadSize) &&
          crc32(out, payloadSize) == ref.crc) {
        ++next_;
        return true;
      }
      // Drop a damaged record from this session. Never display partial data.
      for (unsigned i = next_; i < catalog_.used; ++i)
        catalog_.refs[i - 1] = catalog_.refs[i];
      --catalog_.used;
    }
    next_ = 1;
    return primary_.read(primaryOffset(), out, payloadSize) &&
           crc32(out, payloadSize) == store_.payloadCrc();
  }

  bool clear() {
    catalog_ = {};
    next_ = 0;
    if (!resources_) return store_.clear();
    // Reserve the final sector outside all four bitmaps. If power is lost
    // mid-erase, finish before allowing either old primary to be selected.
    const bool armed = armClear();
    // Even if the marker fails, try to erase both stores before reporting it.
    return finishClear() && armed;
  }

  bool present() const { return !blocked_ && store_.present(); }
  uint32_t payloadCrc() const { return store_.payloadCrc(); }
  unsigned count() const { return present() ? 1 + catalog_.used : 0; }
  unsigned capacity() const {
    if (!resources_) return 1;
    return usbSlots + (catalog_.magic == catalogMagic && !catalog_.usb ? 1 : 0);
  }

 private:
  static constexpr uint32_t sectorSize = 4096;
  static constexpr uint32_t intentOffset = resourceSize - sectorSize;
  static constexpr uint32_t clearMagic = 0x31435256;    // VRC1
  static constexpr uint32_t catalogMagic = 0x31415256;  // VRA1
  static constexpr uint32_t eraseSize = (payloadSize + sectorSize - 1) / sectorSize * sectorSize;
  static_assert(eraseSize + sectorSize <= slotSize, "No room for clear intent");
  struct Entry { uint32_t slot, crc; };
  struct Catalog {
    uint32_t magic, primaryCrc, usb, used;
    Entry refs[usbSlots];
    uint32_t checksum;
  };
  static_assert(sizeof(Catalog) == 52 && headerSize + payloadSize + sizeof(Catalog) <= slotSize,
                "Album layout changed");

  static uint32_t checksum(const Catalog& c) {
    return crc32(reinterpret_cast<const uint8_t*>(&c), offsetof(Catalog, checksum));
  }
  bool valid(const Catalog& c) const {
    if (c.magic != catalogMagic || c.primaryCrc != store_.payloadCrc() ||
        c.usb > 1 || c.used > usbSlots - c.usb || c.checksum != checksum(c)) return false;
    for (unsigned i = 0; i < c.used; ++i) {
      if (c.refs[i].slot >= usbSlots || c.refs[i].crc == c.primaryCrc) return false;
      for (unsigned j = 0; j < i; ++j)
        if (c.refs[i].slot == c.refs[j].slot || c.refs[i].crc == c.refs[j].crc) return false;
    }
    return true;
  }
  bool referenced(unsigned slot) const {
    for (unsigned i = 0; i < catalog_.used; ++i)
      if (catalog_.refs[i].slot == slot) return true;
    return false;
  }
  uint32_t primaryOffset() const { return uint32_t(store_.slot()) * slotSize + headerSize; }
  bool archive(unsigned slot) {
    const uint32_t base = slot * slotSize;
    if (!resources_->erase(base, eraseSize)) return false;
    uint8_t chunk[1024];
    uint32_t check = crc32Start();
    for (uint32_t off = 0; off < payloadSize; off += sizeof(chunk)) {
      const size_t n = payloadSize - off < sizeof(chunk) ? payloadSize - off : sizeof(chunk);
      if (!primary_.read(primaryOffset() + off, chunk, n) ||
          !resources_->write(base + off, chunk, n) ||
          !resources_->read(base + off, chunk, n)) return false;
      check = crc32Update(check, chunk, n);
    }
    return crc32Finish(check) == store_.payloadCrc();
  }
  bool armClear() {
    uint32_t intent = 0;
    if (!resources_->read(intentOffset, &intent, sizeof(intent))) return false;
    if (intent == clearMagic) return true;
    if (intent != 0xffffffffu && !resources_->erase(intentOffset, sectorSize)) return false;
    const uint32_t marker = clearMagic;
    return resources_->write(intentOffset, &marker, sizeof(marker)) &&
           resources_->read(intentOffset, &intent, sizeof(intent)) && intent == marker;
  }
  bool finishClear() {
    blocked_ = true;
    const bool primaryCleared = store_.clear(true);
    if (!resources_->erase(0, intentOffset) || !primaryCleared ||
        !resources_->erase(intentOffset, sectorSize)) return false;
    blocked_ = false;
    return true;
  }

  Flash& primary_;
  Store<Flash> store_;
  Flash* resources_ = nullptr;
  Catalog catalog_{};
  unsigned next_ = 0;
  bool blocked_ = false;
};
}  // namespace photo
