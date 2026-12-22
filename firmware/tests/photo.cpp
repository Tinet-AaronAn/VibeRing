#include "photo.h"
#include <cassert>
#include <vector>

using namespace photo;

struct FakeFlash {
  std::vector<uint8_t> bytes = std::vector<uint8_t>(2 * slotSize, 0xff);
  bool erase(uint32_t offset, uint32_t length) {
    if (offset > bytes.size() || length > bytes.size() - offset) return false;
    std::fill(bytes.begin() + offset, bytes.begin() + offset + length, 0xff);
    return true;
  }
  bool write(uint32_t offset, const void* data, size_t length) {
    if (offset > bytes.size() || length > bytes.size() - offset) return false;
    memcpy(bytes.data() + offset, data, length);
    return true;
  }
  bool read(uint32_t offset, void* data, size_t length) const {
    if (offset > bytes.size() || length > bytes.size() - offset) return false;
    memcpy(data, bytes.data() + offset, length);
    return true;
  }
};

int main() {
  const uint8_t check[] = "123456789";
  assert(crc32(check, 9) == 0xcbf43926u);
  assert(sizeof(Header) == headerSize && headerSize + payloadSize <= slotSize);
  const Header h = makeHeader(7, 0x12345678u);
  assert(validHeader(h));
  Header bad = h;
  bad.reserved[5] = 1;
  assert(!validHeader(bad));

  Splash splash;
  assert(!splash.showing(100));
  splash.start(100);
  assert(splash.showing(100) && splash.showing(2099) && !splash.showing(2100));
  assert(!splash.expire(2099) && splash.showing(2099));
  assert(splash.expire(2100) && !splash.showing(2100));
  splash.start(2100);
  splash.skip();
  assert(!splash.showing(2101));

  FakeFlash flash;
  Store<FakeFlash> store(flash);
  assert(!store.present() && !store.begin());
  const std::vector<uint8_t> a(payloadSize, 0x11), b(payloadSize, 0x22);
  const std::vector<uint8_t> c(payloadSize, 0x33);
  assert(store.write(a.data()));
  assert(store.present() && store.slot() == 0 && store.sequence() == 1);
  std::vector<uint8_t> out(payloadSize, 0);
  assert(store.load(out.data(), out.size()) && out == a);
  assert(store.write(b.data()));
  assert(store.slot() == 1 && store.sequence() == 2);
  assert(store.load(out.data(), out.size()) && out == b);
  // A damaged newest payload falls back to the older complete slot.
  flash.bytes[slotSize + headerSize + 10] ^= 0xff;
  Store<FakeFlash> damaged(flash);
  assert(damaged.begin());
  assert(damaged.load(out.data(), out.size()) && out == a);
  assert(damaged.slot() == 0 && damaged.sequence() == 1);
  // The next save still picks a fresh generation and succeeds.
  assert(damaged.write(c.data()));
  assert(damaged.load(out.data(), out.size()) && out == c);
  assert(damaged.sequence() == 3);
  assert(damaged.clear());
  Store<FakeFlash> empty(flash);
  assert(!empty.begin() && !empty.present());
  return 0;
}
