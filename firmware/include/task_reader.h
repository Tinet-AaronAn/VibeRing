#pragma once

#include <cmath>
#include <stdint.h>

namespace dial {
// The ordinary task reader scrolls in pixels. Approval and answer readers
// deliberately keep their page boundaries and explicit last-page checks.
class TaskReader {
  float position = 0, velocity = 0;
  int origin = 0, lastY = 0, limit = 0;
  uint32_t lastMove = 0, lastTick = 0;
  bool hasText = false, tracking = false, dragging = false;

  static float clamp(float v, float lo, float hi) {
    return v < lo ? lo : v > hi ? hi : v;
  }
  static float resistance(float distance, float travel = 28.f) {
    return travel * distance / (3.f*travel + distance);
  }

public:
  static constexpr int pitch = 30, rows = 7, height = pitch * rows;
  static constexpr int top = 8 - height/2, shortPull = pitch/2;
  int pixel() const { return lroundf(position); }
  bool bottom() const { return limit && pixel() >= limit; }
  bool scrollable() const { return limit > 0; }
  bool moving() const { return velocity || position < 0 || position > limit; }

  void stop() {
    position = clamp(position, 0, limit);
    velocity = 0;
    tracking = dragging = false;
  }
  void layout(int count, int oldStart = -1, int newStart = -1, bool keep = false) {
    stop();
    if (!keep) position = 0;
    else if (position > 0 && oldStart >= 0 && newStart >= 0 && position + height > oldStart*pitch)
      position += (newStart-oldStart)*pitch;
    hasText = count > 0;
    limit = count > rows ? (count-rows)*pitch : 0;
    stop();
  }
  void step() {
    stop();
    position = clamp(position + pitch, 0, limit);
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
        // Both edges coincide. Pull in either direction without carrying
        // fling velocity into the stationary text.
        lastY = y;
        const int delta = origin - y;
        const float pull = animate ? resistance(std::abs(delta), shortPull) : 0;
        position = delta < 0 ? -pull : pull;
        return;
      }
      const uint32_t elapsed = now - lastMove;
      const float sample = clamp(float(lastY-y)/(elapsed < 8 ? 8 : elapsed), -2.4f, 2.4f);
      velocity = dragging && elapsed < 90 ? .55f*velocity + .45f*sample : sample;
      dragging = true;
      lastY = y;
      lastMove = now;
      position = origin - y;
      if (!animate) position = clamp(position, 0, limit);
      else if (position < 0) position = -resistance(-position);
      else if (position > limit) position = limit + resistance(position-limit);
      return;
    }
    if (tracking) {
      tracking = false;
      lastTick = now;
      if (!dragging || now-lastMove > 80 || std::abs(velocity) < .16f) velocity = 0;
    }
    if (!moving()) return;
    const uint32_t dt = now-lastTick;
    if (!animate || dt > 180) return stop();
    if (dt < 5) return;
    lastTick = now;
    const float edge = clamp(position, 0, limit);
    if (position != edge) {
      velocity = 0;
      position = edge + (position-edge)*std::exp(-float(dt)/55.f);
      if (std::abs(position-edge) < .5f) position = edge;
    } else {
      const float decay = std::exp(-float(dt)/195.f);
      position = clamp(position + velocity*195.f*(1-decay), -16, limit+16);
      velocity *= decay;
      if (std::abs(velocity) < .025f) velocity = 0;
    }
  }
};
}  // namespace dial
