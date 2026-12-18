#include "motion.h"
#include <cassert>
#include <cmath>

int main() {
    for (int i = 0; i < motion::count; ++i) {
        for (unsigned t = 0; t < 3600; ++t) {
            const auto a = motion::glide(i, t, 1800, 242);
            const auto b = motion::glide(i, t+1800, 1800, 242);
            assert(a.position >= 0 && a.position < 1 && a.strength >= 0 && a.strength <= 242);
            assert(a.position == b.position && a.strength == b.strength);
            if (!a.position) assert(!a.strength);
            const auto scan = motion::scan(i, t);
            assert(!scan.strength || (scan.position > -.2f && scan.position < 1.5f));
        }
    }
    assert(motion::glide(0, 0, 1800, 242).position != motion::glide(1, 0, 1800, 242).position);
    assert(motion::scan(0, 0).position == .5f && motion::scan(0, 2400).position == .5f);
    for (int i = 0; i < motion::count; ++i) {
        float previous = 0;
        for (unsigned t = 0; t <= motion::launchMs; t++) {
            const float v = motion::reveal(i, t);
            assert(previous <= v && v <= 1);
            if (i) assert(v <= motion::reveal(i-1, t));
            previous = v;
        }
        assert(previous == 1);
    }

    motion::Focus focus;
    // Rapidly change direction, including across millis() rollover.
    uint32_t now = UINT32_MAX - 510;
    focus.select(2, now);
    now += motion::focusMs;
    for (int step = 0; step < 100; ++step) {
        float before[motion::count];
        for (int i = 0; i < motion::count; ++i) before[i] = focus.weight(i, now);
        focus.select((step*3) % motion::count, now);
        float total = 0;
        for (int i = 0; i < motion::count; ++i) {
            const float w = focus.weight(i, now);
            assert(w == before[i] && w >= 0 && w <= 1);
            total += w;
        }
        assert(std::fabs(total - 1.f) < 1e-5f);
        now += 67;
    }
    for (int i = 0; i < motion::count; ++i)
        assert(focus.weight(i, now + motion::focusMs) == float(i == focus.target));
    assert(motion::blend(0x451f, 0xfc46, 0) == 0x451f);
    assert(motion::blend(0x451f, 0xfc46, 255) == 0xfc46);
}
