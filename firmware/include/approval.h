#pragma once

#include <stdint.h>
#include <string>
#include <vector>

namespace approval {
using Advance = int (*)(uint16_t);
constexpr int rows = 5, width = 272;
constexpr size_t toolLimit = 128, reasonLimit = 512, argsLimit = 2048;

// Approval text must be readable verbatim. Unlike a reply preview, never
// replace missing glyphs with '?' or discard characters at a line boundary.
// Count UTF-16 units, not UTF-8 bytes. The watch font only covers the BMP.
inline bool layout(const std::string& text, size_t limit, Advance advance,
                   std::vector<std::string>* lines = nullptr, const char* prefix = "") {
  if (text.empty() || text.size() > 3 * limit) return false;
  std::string line;
  int used = 0;
  if (lines && *prefix) {
    line = prefix;
    used = 3 * 16; // Two full-width characters and a colon.
  }
  size_t units = 0;
  bool visible = false;
  for (size_t i = 0; i < text.size();) {
    const size_t start = i;
    unsigned cp = uint8_t(text[i++]);
    if (cp >= 128) {
      if (cp < 0xc2 || cp >= 0xf0) return false;
      const int n = cp < 0xe0 ? 1 : 2;
      cp &= n == 1 ? 31 : 15;
      for (int j = 0; j < n; ++j) {
        if (i == text.size() || (text[i] & 0xc0) != 0x80) return false;
        cp = (cp << 6) | (text[i++] & 63);
      }
      if (n == 2 && cp < 0x800) return false;
    }
    if (++units > limit) return false;
    if (cp == '\r' && i < text.size() && text[i] == '\n') continue;
    if (cp == '\n') {
      if (lines) {
        lines->push_back(line);
        line.clear();
        used = 0;
      }
      continue;
    }
    if (cp < 32 || (cp >= 127 && cp <= 160) || (cp >= 0x2000 && cp <= 0x200f) ||
        (cp >= 0x2028 && cp <= 0x202f) || (cp >= 0x2060 && cp <= 0x206f) ||
        (cp >= 0xd800 && cp <= 0xdfff) || cp == 0xfffd || cp == 0xfeff) return false;
    const int step = advance(cp);
    if (step <= 0 || step > width) return false;
    if (cp != ' ' && cp != 0x3000) visible = true;
    if (!lines) continue;
    if (used + step > width) {
      lines->push_back(line);
      line.clear();
      used = 0;
    }
    line.append(text, start, i-start);
    used += step;
  }
  if (lines) lines->push_back(line);
  return visible;
}

// Materialize only the opened card. Keep the choices on screen while the
// user reads, but require a separate hold on the final page to submit.
struct Review {
  std::vector<std::string> lines;
  int page = 0;

  void open(const std::string& tool, const std::string& reason, const std::string& args,
            Advance advance) {
    lines.clear();
    page = 0;
    if (!layout(tool, toolLimit, advance, &lines, "工具：") ||
        (reason.empty() && args.empty()) ||
        (!reason.empty() && !layout(reason, reasonLimit, advance, &lines, "理由：")) ||
        (!args.empty() && !layout(args, argsLimit, advance, &lines, "参数："))) lines.clear();
  }
  int pages() const { return (int(lines.size()) + rows - 1) / rows; }
  bool atEnd() const { return page + 1 == pages(); }
  bool move(int delta) {
    if (page + delta < 0 || page + delta >= pages()) return false;
    page += delta;
    return true;
  }
};
}  // namespace approval
