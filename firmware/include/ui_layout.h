#pragma once

#include <cmath>
#include <stdint.h>

// All coordinates are relative to the dial centre, including the idle pixel shift.
namespace dial {
struct Box {
  int x, y, w, h, radius;

  bool contains(int px, int py) const {
    const int dx = (px < x ? x - px : px - x) - (w / 2 - radius);
    const int dy = (py < y ? y - py : py - y) - (h / 2 - radius);
    if (dx > radius || dy > radius) return false;
    return dx <= 0 || dy <= 0 || dx * dx + dy * dy <= radius * radius;
  }
};

constexpr Box tiles[] = {
  {0, -155, 128, 56, 27}, {144, -47, 78, 58, 26}, {91, 120, 90, 56, 26},
  {-91, 120, 90, 56, 26}, {-144, -47, 78, 58, 26}
};
constexpr Box pending = {0, 93, 96, 44, 22};

// --- Reading + two large decision cards ---------------------------------
// Same box as the ordinary task result reader (Face::history).
constexpr Box readBox = {0, 8, 326, 226, 30};
// Decision cards: reject (red) on the left, allow-once (green) on the right.
constexpr Box approvalCards[] = {{-84, 6, 156, 136, 30}, {84, 6, 156, 136, 30}};
// A horizontal swipe that starts inside this zone changes the approval choice
// and must not be treated as the global back gesture.
constexpr Box approvalZone = {0, 6, 340, 148, 28};

// --- Question choice wheel ------------------------------------------------
// Cards are 86 px tall at a 96 px pitch. The centered card is the focus /
// selection and grows to 308 px wide; neighbors taper to stay inside r=192.
constexpr int questionPitch = 96, questionHeight = 86;
inline Box questionRow(int dy) {
  const int ad = dy < 0 ? -dy : dy;
  int w = 308;
  if (ad > 8) {
    int shrink = (ad - 8) * 60 / 88;
    if (shrink > 60) shrink = 60;
    w -= shrink;
  }
  const int outer = ad + questionHeight / 2;
  const float room = 190.f * 190.f - float(outer) * float(outer);
  if (room <= 0.f) return {0, dy, 0, questionHeight, 26};
  const int maxHalf = int(std::sqrt(room));
  if (w / 2 > maxHalf) w = maxHalf * 2;
  return {0, dy, w, questionHeight, 26};
}
inline bool questionVisible(int dy) {
  const int ad = dy < 0 ? -dy : dy;
  return ad + questionHeight / 2 < 190;
}
inline int questionHit(int rows, int pixel, int x, int y) {
  for (int i = 0; i < rows; ++i) {
    const int dy = i * questionPitch - pixel;
    if (!questionVisible(dy)) continue;
    const Box b = questionRow(dy);
    if (b.contains(x, y)) return i;
  }
  return -1;
}

// Question text shares the readPanel geometry with approval text.
constexpr int questionCardPaddingRight = 18;
constexpr int questionCardTextLeft = 54;
// Label/description marquee: only the centered card scrolls, pausing at ends.
constexpr int marqueeSpeed = 40;        // px per second for the label
constexpr int marqueeSlowSpeed = 28;    // px per second for descriptions
constexpr int marqueePauseMs = 800;

inline Box answerRow(int row) { return {0, -56 + 61*row, 300, 56, 22}; }
inline Box answerAction(int i) { return {i ? 70 : -70, 124, 132, 50, 25}; }
constexpr Box singleAction = {0, 124, 216, 50, 25};
constexpr Box readerNext = {0, 76, 260, 64, 30};
inline Box readerAction(int i, int count = 2) {
  return count == 3 ? Box{(i-1)*102, 74, 96, 56, 26} : Box{i ? 77 : -77, 74, 146, 60, 28};
}
constexpr Box answerText = {0, -35, 300, 140, 24};
// Three compact actions under the draft reader (use, rerecord, cancel).
inline Box draftAction(int i) { return {(i-1)*66, 138, 60, 32, 16}; }

// Width available to the label/description inside a centered option card.
inline int questionTextAvail(int boxWidth) {
  return boxWidth - questionCardTextLeft - questionCardPaddingRight;
}
// Horizontal marquee offset. Text narrower than the area never moves.
// Pause at both ends, scroll at `speed` px/s, then loop.
inline int marqueeOffset(int textWidth, int avail, uint32_t elapsed, int speed) {
  if (textWidth <= avail || speed <= 0) return 0;
  const int distance = textWidth - avail;
  const uint32_t travel = uint32_t(float(distance) * 1000.f / float(speed));
  const uint32_t pause = uint32_t(marqueePauseMs);
  const uint32_t period = pause * 2 + travel;
  if (!period) return 0;
  uint32_t t = elapsed % period;
  if (t < pause) return 0;
  t -= pause;
  if (t < travel) return int(float(t) * float(speed) / 1000.f);
  return distance;
}

constexpr int hubRadius = 91;
inline int sector(int x, int y) {
  return int((atan2f(x, -y)*57.2957795f + 396)/72) % 5;
}

// A three-row window, with the same dimensions as the voice controls.
// Taper by screen position, not row index, to clear the r=192 hold ring.
constexpr int menuVisible = 3, menuPitch = 81, menuHeight = 72;
constexpr int menuTop = -84, menuBottom = menuTop + (menuVisible-1)*menuPitch + menuHeight;
inline Box menuRow(int i, int offset = 0) {
  const int y = menuTop + menuHeight/2 + menuPitch*i - offset;
  const int inset = y <= 85 ? 0 : y >= 150 ? 44 : (y-85)*2/3;
  return {0, y, 300-2*inset, menuHeight, 30};
}
inline bool menuVisibleRow(Box b) {
  return b.y+b.h/2 > menuTop && b.y-b.h/2 < menuBottom;
}
inline int menuHit(int rows, int offset, int x, int y) {
  if (y < menuTop || y >= menuBottom) return -1;
  for (int i = 0; i < rows; ++i) {
    const Box b = menuRow(i, offset);
    if (y < b.y+b.h/2 && x < b.w/2 && b.contains(x, y)) return i;
  }
  return -1;
}
}  // namespace dial
