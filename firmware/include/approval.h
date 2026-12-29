#pragma once

#include <stdint.h>
#include <string>
#include <vector>
#include "scroll.h"

namespace approval {
using Advance = int (*)(uint16_t);
constexpr int rows = 5, width = 288;
constexpr size_t toolLimit = 128, reasonLimit = 512, argsLimit = 2048;

// Continuous reading geometry shared with the task result reader: seven 30 px
// rows of the 24 px font, wrapped at 288 px, with the same 15 px short pull.
constexpr int readPitch = 30, readRows = 7, readViewport = readPitch * readRows;
constexpr float readShortPull = 15.f;
// Text shorter than one screen still stays visible briefly before choices.
constexpr uint32_t readDwellMs = 1000;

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
    used = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(prefix); *p;) {
      unsigned cp = *p++;
      if (cp >= 128) {
        if (cp < 0xc2 || cp >= 0xf0) return false;
        const int n = cp < 0xe0 ? 1 : 2;
        cp &= n == 1 ? 31 : 15;
        for (int j = 0; j < n; ++j) {
          if (!*p || (*p & 0xc0) != 0x80) return false;
          cp = (cp << 6) | (*p++ & 63);
        }
        if (n == 2 && cp < 0x800) return false;
      }
      const int step = advance(uint16_t(cp));
      if (step <= 0 || step > width) return false;
      used += step;
    }
    if (used >= width) return false;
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

// Pixel-scrolling text page. Lines live in memory only while the card is open.
struct TextPage {
  std::vector<std::string> lines;
  inertia::Text scroll;
  int pitch = readPitch, viewport = readViewport;

  void configure(int linePitch, int visibleHeight, float shortPull = 28.f) {
    pitch = linePitch;
    viewport = visibleHeight;
    scroll.setShortPull(shortPull);
  }
  void clear() {
    lines.clear();
    scroll.layout(0, viewport);
  }
  void assign(std::vector<std::string>&& next) {
    lines = std::move(next);
    scroll.layout(int(lines.size()) * pitch, viewport);
  }
  int pixel() const { return scroll.pixel(); }
  bool scrollable() const { return scroll.scrollable(); }
  bool atEnd() const { return scroll.bottom(); }
  bool moving() const { return scroll.moving(); }
  void update(uint32_t now, bool down, bool vertical, int startY, int y, bool animate) {
    scroll.update(now, down, vertical, startY, y, animate);
  }
  void step() { scroll.step(viewport - pitch); }
  void stop() { scroll.stop(); }
};

// Materialize only the opened card. Keep the choice on screen while the user
// reads, but require the reading page to reach its bottom before the
// two large decision cards unlock.
struct Review {
  TextPage text;
  bool choosing = false, revisiting = false;
  // Visual order (reject, allow) is opposite to the v1 protocol indices.
  static int wirePick(int card) { return card == 0 ? 1 : card == 1 ? 0 : -1; }
  void reread() {
    choosing = false;
    revisiting = true;
    text.scroll.step(-text.scroll.maxPixel());
  }
  uint32_t enteredAt = 0, serial = 0, seen = 0;

  void open(const std::string& tool, const std::string& reason, const std::string& args,
            Advance advance, uint32_t now = 0) {
    text.configure(readPitch, readViewport, readShortPull);
    std::vector<std::string> lines;
    if (!layout(tool, toolLimit, advance, &lines, "工具：") ||
        (reason.empty() && args.empty()) ||
        (!reason.empty() && !layout(reason, reasonLimit, advance, &lines, "理由：")) ||
        (!args.empty() && !layout(args, argsLimit, advance, &lines, "参数："))) lines.clear();
    text.assign(std::move(lines));
    choosing = revisiting = false;
    enteredAt = now;
    ++serial;
  }
  // Returns true on the transition into the choice page.
  bool tick(uint32_t now, bool touching) {
    if (choosing) return false;
    if (seen != serial) {
      seen = serial;
      enteredAt = now;
    }
    if (text.lines.empty()) return false;
    const bool ready = text.scrollable()
        ? (!touching && text.atEnd() && !text.moving())
        : (!touching && !revisiting && now - enteredAt >= readDwellMs);
    if (!ready) return false;
    choosing = true;
    return true;
  }
  void skipReading() {
    if (!text.lines.empty()) choosing = true;
  }
};
}  // namespace approval
