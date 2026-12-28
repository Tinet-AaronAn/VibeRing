#include "photo_album.h"
#include "wake_dial.h"

#include <algorithm>
#include <cassert>
#include <initializer_list>
#include <vector>

using namespace photo;

struct Flash {
  explicit Flash(size_t size) : bytes(size, 0xff) {}
  std::vector<uint8_t> bytes;
  uint32_t failWrite = UINT32_MAX, failErase = UINT32_MAX;
  unsigned writes = 0;

  bool erase(uint32_t off, uint32_t size) {
    assert(!(off % 4096) && !(size % 4096) && off + size <= bytes.size());
    ++writes;
    if (off == failErase) {
      failErase = UINT32_MAX;
      return false;
    }
    std::fill(bytes.begin() + off, bytes.begin() + off + size, 0xff);
    return true;
  }
  bool write(uint32_t off, const void* src, size_t size) {
    assert(off + size <= bytes.size());
    ++writes;
    const bool cut = off == failWrite;
    if (cut) {
      failWrite = UINT32_MAX;
      size /= 2;
    }
    const auto* data = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < size; ++i) {
      assert((bytes[off + i] & data[i]) == data[i]);
      bytes[off + i] = data[i];
    }
    return !cut;
  }
  bool read(uint32_t off, void* out, size_t size) const {
    assert(off + size <= bytes.size());
    memcpy(out, bytes.data() + off, size);
    return true;
  }
  bool blank() const {
    return std::all_of(bytes.begin(), bytes.end(), [](uint8_t b) { return b == 0xff; });
  }
};

using Buffer = std::vector<uint8_t>;
struct Watch {
  Flash primary{2 * slotSize}, resources{resourceSize};
  Album<Flash> album{primary};
  Buffer out = Buffer(payloadSize);

  bool boot(bool expanded = true) {
    return album.begin(expanded ? &resources : nullptr) && album.load(out.data(), out.size());
  }
  void save(uint8_t value, Source source = Source::Usb) {
    const Buffer data(payloadSize, value);
    assert(album.write(data.data(), source));
    assert(album.load(out.data(), out.size()) && out == data);
  }
  void wakes(std::initializer_list<uint8_t> order) {
    const unsigned writes = primary.writes + resources.writes;
    const auto crc = album.payloadCrc();
    for (auto value : order) {
      assert(album.prepareWake(out.data()) && out == Buffer(payloadSize, value));
      assert(album.payloadCrc() == crc);  // WSS revision is not the wake cursor.
    }
    assert(writes == primary.writes + resources.writes);
  }
};

static void rotation() {
  Watch w;
  assert(!w.boot() && w.album.capacity() == 4);
  for (uint8_t n = 1; n <= 5; ++n) w.save(n);
  assert(w.album.count() == 4);
  w.wakes({5, 4, 3, 2, 5, 4});
  w.save(3);  // Upload again while an older photo is on screen.
  assert(w.boot() && w.album.count() == 4);
  w.wakes({3, 5, 4, 2, 3});
  w.save(3);
  w.wakes({3, 5, 4, 2});

  w.save(10, Source::Cloud);
  assert(w.album.count() == 5 && w.album.capacity() == 5);
  w.wakes({10, 3, 5, 4, 2});
  const auto writes = w.resources.writes;
  w.save(11, Source::Cloud);
  assert(w.boot());
  w.wakes({11, 3, 5, 4, 2});
  w.save(12);
  assert(w.resources.writes == writes);  // Neither cloud primary was archived.
  w.wakes({12, 3, 5, 4, 12});
}

static void compatibility() {
  Watch w;
  assert(!w.boot(false) && w.album.capacity() == 1);
  w.save(1);
  w.save(2);
  w.wakes({2, 2});
  assert(w.boot());
  w.save(3);
  assert(w.album.count() == 1 && w.resources.blank());  // Unknown old provenance.
  w.save(4);
  w.wakes({4, 3});
  // Old readers still see the v1 primary, and their writes orphan the index.
  Store<Flash> legacy(w.primary);
  assert(legacy.begin() && legacy.load(w.out.data(), w.out.size()) && w.out[0] == 4);
  assert(legacy.write(Buffer(payloadSize, 5).data()));
  assert(w.boot() && w.album.count() == 1);
  w.save(6);
  w.wakes({6, 6});
  assert(legacy.clear());
  assert(!w.boot());
  w.save(7);
  w.wakes({7, 7});  // Residual resource bytes are never discovered on their own.
}

static void powerLoss() {
  Watch w;
  assert(!w.boot());
  for (uint8_t n = 1; n <= 4; ++n) w.save(n);
  const Buffer next(payloadSize, 5);
  // Full album: fourth resource slot is still spare. Cut mid-copy, mid-
  // bitmap, mid-catalog, and mid-header; previous root remains usable.
  w.resources.failWrite = 3 * slotSize + 1024;
  assert(!w.album.write(next.data(), Source::Usb) && w.boot());
  w.wakes({4, 3, 2, 1});
  for (uint32_t off : {headerSize, headerSize + payloadSize, 0u}) {
    w.primary.failWrite = off;
    assert(!w.album.write(next.data(), Source::Usb) && w.boot());
    w.wakes({4, 3, 2, 1});
  }
  w.save(5);
  w.primary.bytes[headerSize] ^= 1;  // Corrupt primary: load matching fallback index.
  assert(w.boot());
  w.wakes({4, 3, 2, 1});
  w.resources.bytes[2 * slotSize] ^= 1;
  assert(w.boot());
  w.wakes({4, 2, 1, 4});
  assert(w.album.count() == 3);
  w.primary.bytes[slotSize + headerSize + payloadSize + 12] ^= 1;
  assert(w.boot() && w.album.count() == 1);  // Bad catalog: only valid primary.
  w.wakes({4, 4});
}

static void clearAndRecover() {
  for (int fault = 0; fault < 4; ++fault) {
    Watch w;
    assert(!w.boot());
    w.save(1);
    wake_dial::Pack clock{};
    clock.marker = wake_dial::magic;
    clock.crc = crc32(clock.masks, wake_dial::bytes);
    assert(wake_dial::save(w.resources, clock));
    w.save(2);
    assert(!memcmp(w.resources.bytes.data() + wake_dial::offset, &clock, sizeof(clock)));
    if (fault == 1) w.primary.failErase = slotSize;
    if (fault == 2) w.resources.failErase = 0;
    if (fault == 3) w.resources.failWrite = resourceSize - 4096;
    assert(w.album.clear() == (fault == 0));
    assert(!w.album.present() && !w.boot());
    assert(w.primary.blank() && w.resources.blank());
    w.save(3);
    w.wakes({3, 3});
  }
}

int main() {
  rotation();
  compatibility();
  powerLoss();
  clearAndRecover();
}
