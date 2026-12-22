#pragma once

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
constexpr Box approvalOptions[] = {{0, 23, 280, 48, 22}, {0, 78, 280, 48, 22}};
constexpr Box approvalBack = {0, 154, 152, 46, 23};

// Both the native renderer and the button/touch controller use these targets.
inline Box answerRow(int row) { return {0, -57 + 58*row, 300, 52, 20}; }
inline Box answerAction(int i) { return {i ? 67 : -67, 112, 126, 44, 20}; }
inline Box readerAction(int i, int count = 2) {
  return count == 3 ? Box{(i-1)*98, 74, 92, 48, 20} : Box{i ? 72 : -72, 68, 136, 50, 22};
}
constexpr Box answerText = {0, -35, 300, 140, 24};

inline Box option(int count, int i) {
  return {0, count == 3 ? -54 + 67 * i : -43 + 75 * i, 306, 64, 24};
}

// The third choice needs a shorter footer with the key hint beside it.
inline Box back(int count) {
  if (count == 3) return {-38, 145, 128, 56, 28};
  if (count == 2) return {0, 136, 180, 64, 32};
  return {0, 114, 204, 74, 37};
}

constexpr Box menuBack = {0, 143, 184, 56, 28};
constexpr Box historyBack = {0, 142, 166, 52, 26};
inline Box menuRow(int rows, int i) {
  if (rows == 4) return {0, -61 + 48*i, 292, 44, 19};
  if (rows == 5) return {0, -66 + 35*i, 292, 32, 16};
  return {0, rows == 1 ? 16 : -46 + 64*i, 300, 54, 20};
}
constexpr Box hubBack = {0, 54, 116, 46, 23};
constexpr Box hubDaily = {0, 114, 126, 44, 22};
constexpr Box hubVersion = {0, 159, 148, 40, 18};
constexpr Box dailyBack = {0, 178, 126, 44, 22};
constexpr Box connectionControls[] = {
  {0, -4, 288, 56, 22},
  {-79, 68, 150, 56, 22}, {79, 68, 150, 56, 22}
};
}  // namespace dial
