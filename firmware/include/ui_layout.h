#pragma once

#include <cmath>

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
constexpr Box approvalOptions[] = {{0, 30, 298, 60, 26}, {0, 98, 284, 60, 26}};

// Both the native renderer and the button/touch controller use these targets.
inline Box answerRow(int row) { return {0, -56 + 61*row, 300, 56, 22}; }
inline Box answerAction(int i) { return {i ? 70 : -70, 124, 132, 50, 25}; }
constexpr Box singleAction = {0, 124, 216, 50, 25};
constexpr Box readerNext = {0, 76, 260, 64, 30};
inline Box readerAction(int i, int count = 2) {
  return count == 3 ? Box{(i-1)*102, 74, 96, 56, 26} : Box{i ? 77 : -77, 74, 146, 60, 28};
}
constexpr Box answerText = {0, -35, 300, 140, 24};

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
