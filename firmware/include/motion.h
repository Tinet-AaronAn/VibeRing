#pragma once

#include <stdint.h>

// Visual state only: never drive selection or submit from animation progress.
namespace motion {
constexpr int count = 5;
constexpr uint32_t focusMs = 240, idleMs = 15000, launchMs = 680;

inline float ease(uint32_t elapsed, uint32_t duration) {
    if (elapsed >= duration) return 1.f;
    const float u = float(elapsed) / duration;
    return u * u * (3.f - 2.f * u);
}

struct Focus {
    float from[count] = {};
    int target = -1;
    uint32_t start = 0;

    float weight(int i, uint32_t now) const {
        const float u = ease(now - start, focusMs);
        return from[i] + ((target == i ? 1.f : 0.f) - from[i]) * u;
    }

    void select(int next, uint32_t now) {
        if (next == target) return;
        // Rapid A presses start at the current widths, not the last endpoints.
        for (int i = 0; i < count; ++i) from[i] = weight(i, now);
        target = next;
        start = now;
    }
};

inline float reveal(int i, uint32_t elapsed) {
    const uint32_t delay = 80 * i;
    return elapsed < delay ? 0.f : ease(elapsed - delay, 360);
}

struct Glint {
    float position;  // fraction of this track, clockwise
    float strength;  // 0..255
};

inline Glint glide(int index, uint32_t now, uint32_t period, float peak) {
    // Stagger adjacent sessions. Dissolve at both ends so the head never
    // jumps visibly from the end cap back to the beginning.
    const uint32_t t = (now % period + period * (index * 7 + 4) / 31) % period;
    const float fade = ease(t, period / 9) * ease(period - t, period / 6);
    return {float(t) / period, peak * fade};
}

// Project the single connectivity sweep onto the five disjoint arcs.
inline Glint scan(int index, uint32_t now) {
    float angle = 360.f * (now % 2400) / 2400.f + 32.f - 72.f * index;
    if (angle < -90.f) angle += 360.f;
    if (angle > 270.f) angle -= 360.f;
    if (angle < -10.f || angle > 94.f) return {};
    return {angle / 64.f, 205.f};
}

inline uint16_t blend(uint16_t a, uint16_t b, int amount) {
    const int inv = 255 - amount;
    auto channel = [&](int shift, int mask) {
        return (((a >> shift & mask) * inv + (b >> shift & mask) * amount + 127) / 255) << shift;
    };
    return channel(11, 31) | channel(5, 63) | channel(0, 31);
}
}  // namespace motion
