#pragma once

#include <cmath>
#include <stdint.h>

// Shared inertial vertical controllers for the approval/question pages.
// Text is free-scrolling with rubber-band edges; Wheel snaps one row at a time
// and exposes the centered row as the selection.
namespace inertia {
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
inline float rubber(float distance, float travel = 28.f) {
  return travel * distance / (3.f * travel + distance);
}

class Text {
  float position = 0, velocity = 0;
  int origin = 0, lastY = 0, limit = 0;
  uint32_t lastMove = 0, lastTick = 0;
  bool tracking = false, dragging = false, hasText = false;

public:
  float shortPull = 28.f;
  void setShortPull(float pull) { shortPull = pull; }
  void layout(int content, int viewport) {
    position = velocity = 0;
    tracking = dragging = false;
    limit = content > viewport ? content - viewport : 0;
    hasText = content > 0;
    origin = lastY = 0;
  }
  int pixel() const { return lroundf(position); }
  int maxPixel() const { return limit; }
  bool bottom() const { return lroundf(position) >= limit; }
  bool scrollable() const { return limit > 0; }
  bool moving() const {
    return std::fabs(velocity) >= .025f || position < 0 || position > limit ||
           std::fabs(position - clampf(position, 0, limit)) > .5f;
  }
  bool interacted() const { return pixel() > 0 || tracking; }
  void stop() {
    position = clampf(position, 0, limit);
    velocity = 0;
    tracking = dragging = false;
  }
  void step(int pixels) {
    stop();
    position = clampf(position + pixels, 0, limit);
  }
  // Sample on every input pass, independently of LCD refresh.
  void update(uint32_t now, bool down, bool vertical, int startY, int y, bool animate) {
    if (!hasText) return;
    if (down) {
      if (!tracking) {
        stop();
        tracking = true;
        origin = pixel() + startY;
        lastY = startY;
        lastMove = now;
      }
      if (!vertical || y == lastY) return;
      if (!limit) {
        // Both edges coincide. Pull without carrying fling velocity into text.
        lastY = y;
        const int delta = origin - y;
        const float pull = animate ? rubber(std::abs(delta), shortPull) : 0;
        position = delta < 0 ? -pull : pull;
        return;
      }
      const uint32_t elapsed = now - lastMove;
      const float sample = clampf(float(lastY - y) / (elapsed < 8 ? 8 : elapsed), -2.4f, 2.4f);
      velocity = dragging && elapsed < 90 ? .55f * velocity + .45f * sample : sample;
      dragging = true;
      lastY = y;
      lastMove = now;
      position = origin - y;
      if (!animate) position = clampf(position, 0, limit);
      else if (position < 0) position = -rubber(-position);
      else if (position > limit) position = limit + rubber(position - limit);
      return;
    }
    if (tracking) {
      tracking = false;
      lastTick = now;
      if (!dragging || now - lastMove > 80 || std::fabs(velocity) < .16f) velocity = 0;
    }
    if (!moving()) return;
    const uint32_t dt = now - lastTick;
    if (!animate || dt > 180) return stop();
    if (dt < 5) return;
    lastTick = now;
    const float edge = clampf(position, 0, limit);
    if (position != edge) {
      velocity = 0;
      position = edge + (position - edge) * std::exp(-float(dt) / 55.f);
      if (std::fabs(position - edge) < .5f) position = edge;
    } else {
      const float decay = std::exp(-float(dt) / 195.f);
      position = clampf(position + velocity * 195.f * (1 - decay), -16, limit + 16);
      velocity *= decay;
      if (std::fabs(velocity) < .025f) velocity = 0;
    }
  }
};

class Wheel {
  float position = 0, startPos = 0, velocity = 0;
  int origin = 0, lastY = 0, limit = 0, pitch = 100, count = 0, target = 0;
  uint32_t lastMove = 0, snapStart = 0, snapDuration = 0;
  bool tracking = false, dragging = false, snapping = false, chosen = false;

public:
  uint32_t snaps = 0;  // Incremented when a released drag settles on a row.
  // True while a programmatic select() animation is running: callers keep the
  // requested focus instead of sampling intermediate rows.
  bool programmatic() const { return snapping && chosen; }
  void layout(int rows, int rowPitch) {
    count = rows < 0 ? 0 : rows;
    pitch = rowPitch;
    limit = count > 1 ? (count - 1) * pitch : 0;
    position = startPos = velocity = 0;
    target = 0;
    tracking = dragging = snapping = chosen = false;
    snapStart = snapDuration = 0;
    snaps = 0;
  }
  int index() const {
    if (count <= 1) return 0;
    int i = lroundf(position / pitch);
    return i < 0 ? 0 : i >= count ? count - 1 : i;
  }
  int pixel() const { return lroundf(position); }
  bool moving() const {
    return snapping || tracking || position < 0 || position > limit ||
           std::fabs(position - float(target)) > .5f;
  }
  void select(int row, bool animate) {
    if (count <= 0) return;
    row = row < 0 ? 0 : row >= count ? count - 1 : row;
    target = row * pitch;
    velocity = 0;
    tracking = dragging = false;
    if (!animate || pixel() == target) {
      position = target;
      snapping = chosen = false;
    } else {
      startPos = position;
      snapStart = 0;
      snapDuration = 0;
      snapping = true;
      chosen = true;
    }
  }
  void stop() {
    if (snapping) position = target;
    position = clampf(position, 0, limit);
    target = lroundf(position);
    velocity = 0;
    tracking = dragging = snapping = chosen = false;
  }
  bool update(uint32_t now, bool down, bool vertical, int startY, int y, bool animate) {
    const int beforePixel = pixel(), beforeIndex = index();
    if (count <= 1) {
      position = 0;
      target = 0;
      tracking = dragging = snapping = chosen = false;
      return false;
    }
    if (down) {
      if (!tracking) {
        if (snapping) {
          snapping = false;
          chosen = false;
          target = lroundf(position);
        }
        tracking = true;
        dragging = false;
        origin = pixel() + startY;
        lastY = startY;
        lastMove = now;
        velocity = 0;
      }
      if (!vertical || y == lastY) return false;
      const uint32_t elapsed = now - lastMove;
      const float sample = clampf(float(lastY - y) / (elapsed < 8 ? 8 : elapsed), -2.4f, 2.4f);
      velocity = dragging && elapsed < 90 ? .55f * velocity + .45f * sample : sample;
      dragging = true;
      lastY = y;
      lastMove = now;
      float next = float(origin - y);
      if (!animate) next = clampf(next, 0, limit);
      else if (next < 0) next = -rubber(-next);
      else if (next > limit) next = limit + rubber(next - limit);
      position = next;
      target = lroundf(position);
      return true;
    }
    if (tracking) {
      tracking = false;
      const bool dragged = dragging;
      dragging = false;
      if (!dragged) {
        velocity = 0;
        return pixel() != beforePixel;
      }
      float projected = position;
      if (animate && now - lastMove <= 80) projected += velocity * 140.f;
      projected = clampf(projected, 0, limit);
      int t = lroundf(projected / pitch) * pitch;
      t = t < 0 ? 0 : t > limit ? limit : t;
      target = t;
      velocity = 0;
      if (animate && pixel() != t) {
        startPos = position;
        snapping = true;
        chosen = false;
        snapStart = 0;
        snapDuration = 0;
      } else {
        position = t;
        snapping = false;
        chosen = false;
        ++snaps;
      }
    }
    if (snapping) {
      if (!animate) {
        position = target;
        snapping = chosen = false;
        ++snaps;
      } else {
        if (!snapStart) {
          snapStart = now;
          const float dist = std::fabs(target - startPos);
          snapDuration = uint32_t(170.f + std::sqrt(dist) * 14.f);
          if (snapDuration > 420) snapDuration = 420;
        }
        const uint32_t elapsed = now - snapStart;
        if (elapsed >= snapDuration) {
          position = target;
          snapping = false;
          const bool wasChosen = chosen;
          chosen = false;
          if (!wasChosen) ++snaps;
        } else {
          const float t = float(elapsed) / float(snapDuration);
          const float inv = 1.f - t;
          position = target + (startPos - target) * inv * inv * inv;
        }
      }
    } else if (!tracking && !dragging && position != float(target)) {
      position = target;
    }
    return pixel() != beforePixel || index() != beforeIndex;
  }
};
}  // namespace inertia
