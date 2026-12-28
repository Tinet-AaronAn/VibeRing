#include "cache_record.h"
#include "extended_storage.h"
#include <cassert>
#include <string>
#include <vector>

using namespace private_cache;

int main() {
    assert(wsstore::supported(0xc84019, 0x2000000, 0x2000000));
    assert(!wsstore::supported(0xc84019, 0x2000000, 0x1000000));
    assert(!wsstore::supported(0xc84019, 0x1000000, 0x2000000));
    assert(!wsstore::supported(0x123456, 0x2000000, 0x2000000));
    uint32_t next = 0x1000000;
    for (const auto& part : wsstore::layout) {
        assert(part.address == next);
        next += part.size;
    }
    assert(next == 0x2000000);
    assert(slots(Kind::Voice) * slotBytes == wsstore::layout[1].size);
    assert(slots(Kind::History) * slotBytes == wsstore::layout[2].size);
    const uint8_t mac[6] = {1, 2, 3, 4, 5, 6};
    Key key;
    assert(!key.derive("short", mac));
    assert(key.derive(std::string(64, 'a').c_str(), mac));
    Binding binding{};
    binding.salt.bytes[0] = 23;
    for (Kind kind : {Kind::Voice, Kind::History}) {
        Header h{magic, uint32_t(kind), 2, maxPayload, minClock, 900, binding.id, {}, {}};
        h.nonce[0] = uint8_t(kind);
        assert(readable(h, kind, 2, binding.id, minClock + 899));
        assert(!readable(h, kind, 2, binding.id, minClock + 900));
        assert(!readable(h, kind, 2, binding.id, 0));
        assert(!readable(h, kind, 3, binding.id, minClock));
        std::vector<uint8_t> plain(maxPayload, 0xaa), encrypted(maxPayload), out(maxPayload);
        assert(key.crypt(true, binding, h, plain.data(), encrypted.data()) && plain != encrypted);
        assert(key.crypt(false, binding, h, encrypted.data(), out.data()) && plain == out);
        auto other = binding;
        ++other.salt.bytes[0];
        assert(!key.crypt(false, other, h, encrypted.data(), out.data()));
        for (auto byte : out) assert(!byte);
        ++other.id.bytes[0];
        assert(!readable(h, kind, 2, other.id, minClock));
        ++h.ttl;
        assert(!key.crypt(false, binding, h, encrypted.data(), out.data()));
        --h.ttl;
        encrypted.back() ^= 1;
        assert(!key.crypt(false, binding, h, encrypted.data(), out.data()));
    }
}
