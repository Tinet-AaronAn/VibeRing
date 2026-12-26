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

// Narrow the final row to clear the hold ring on the round display.
inline Box menuRow(int rows, int i) {
  if (rows == 5) return {0, -68 + 49*i, i == 4 ? 250 : 300, 44, 21};
  if (rows == 4) return {0, -62 + 62*i, i == 3 ? 254 : 300, 56, 25};
  if (rows == 3) return {0, -48 + 81*i, i == 2 ? 262 : 300, 72, 30};
  return {0, rows == 1 ? 16 : -46 + 64*i, 300, 54, 20};
}
constexpr Box hubDaily = {0, 114, 126, 44, 22};
constexpr Box hubVersion = {0, 159, 148, 40, 18};
constexpr Box connectionControls[] = {
  {0, 6, 304, 74, 32},
  {-76, 93, 144, 74, 32}, {76, 93, 144, 74, 32}
};
}  // namespace dial
