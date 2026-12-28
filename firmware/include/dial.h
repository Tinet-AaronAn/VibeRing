#pragma once

#include <M5GFX.h>
#include <string>
#include <vector>
#include "approval.h"
#include "connection.h"
#include "daily.h"
#include "motion.h"
#include "questions.h"
#include "task_reader.h"
#include "ui_layout.h"

namespace dial {
constexpr uint16_t white = 0xf7bf, muted = 0x9d39, panel = 0x10e4;
constexpr uint16_t cyan = 0x471f, blue = 0x44ff, orange = 0xfd68, green = 0x470f, red = 0xfa6e;
constexpr uint16_t vacant = 0x18e5;

inline motion::Glint taskGlint(int index, uint16_t color, uint32_t now) {
  if (color == blue)   return motion::glide(index, now, 1800, 242);
  if (color == orange) return motion::glide(index, now, 2400, 216);
  if (color == red)    return motion::glide(index, now, 2400, 165);
  if (color == green)  return motion::glide(index, now, 2400, 252);
  if (color == muted)  return motion::glide(index, now, 3600, 255);
  return {};
}

struct Slot {
  const char* name;
  const char* status;
  uint16_t color;
  const char* hint;
};

struct Battery {
  int percent;
  bool charging;
};

using ReplyLines = std::vector<std::string>;
ReplyLines wrapReply(const char* text);
int approvalAdvance(uint16_t cp);

struct Typeface {
  lgfx::PointerWrapper bytes;
  lgfx::VLWfont font;
  bool loaded = false;
  void init(const uint8_t* data) {
    bytes.set(data);
    loaded = font.loadFont(&bytes);
  }
};

struct Face {
  lgfx::LGFXBase* g;
  int x, y;
  Typeface caption, body, title;

  void init(lgfx::LGFXBase& canvas, const uint8_t* small, const uint8_t* normal,
            const uint8_t* heading);
  void text(const char* s, int dx, int dy, uint16_t color, int width, int size = 24);
  void box(Box b, uint16_t fill, uint16_t edge);
  void menuRing(int selected);
  void settingsHub(int selected, const char* version);
  void beginMenuRows(int rows, int offset);
  void menuSetting(Box row, bool active, const char* name, const char* value, uint16_t ink = cyan);
  void endMenuRows() { g->clearClipRect(); }
  void dailyPage(const char* date, const daily::Report* report, const char* message);
  void dailyRing(const daily::Report* report, uint32_t elapsed, bool animate);
  void connectionPage(connection::Status status, int focus, bool configured, bool bound,
                      bool confirming, const char* code, const char* auth, const char* error = nullptr,
                      const char* network = nullptr, int offset = 0);
  void choice(Box b, const char* option, bool picked, const char* description = nullptr);
  void decisionCards(const std::string& reject, const std::string& allow, int pick, float confirm, bool last = true);
  void drawReadPanel(const approval::TextPage& text, uint16_t color);
  void approvalPage(int index, const approval::Review& review, const std::string* labels, int pick,
                    uint32_t now, float confirm);
  void questionPage(int slot, const questions::Items& items, const questions::Form& form,
                    bool continued, bool voice, uint32_t now, float confirm);
  void indexes();
  void track(int index, uint16_t color, float weight, float reveal, int level,
             motion::Glint glint = {}, uint16_t highlight = white);
  void wave(uint16_t color, uint32_t now);
  void footer(int wifiBars, Battery battery, int page, int pages);
  void slotName(char (&out)[40], const char* name, int width) const;
  void overview(const Slot* slots, int focus, const char* name, const char* status,
                int wifiBars, int count, uint16_t color, Battery battery,
                int page = 0, int pages = 1);
  void detail(int focus, const Slot& slot, const char* activity, bool awaiting);
  void scrollbar(int first, int count, int dy, uint16_t color);
  void historyBody(const ReplyLines& lines, int pixels, uint16_t color);
  void history(const char* heading, const char* status, uint16_t color,
               const ReplyLines& lines, int offset, const char* hint, const char* empty);
};
}  // namespace dial
