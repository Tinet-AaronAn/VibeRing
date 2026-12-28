#pragma once

#include "approval.h"
#include "settings.h"
#include "ui_layout.h"

// The projection owns the immutable question text. The open form holds no
// pointers into it: every accepted snapshot replaces the underlying vector.
namespace questions {
struct Option {
  std::string label, description;
  bool expand = false;
  bool operator==(const Option& o) const {
    return label == o.label && description == o.description;
  }
};

struct Item {
  std::string id, header, prompt, detail;
  std::vector<Option> options;
  bool multi = false, longPrompt = false, quick = false;
  bool operator==(const Item& o) const {
    return id == o.id && header == o.header && prompt == o.prompt && detail == o.detail &&
           multi == o.multi && options == o.options;
  }
};
using Items = std::vector<Item>;

struct Answer {
  uint16_t mask = 0;
  std::string custom;
  bool skipped = false;
  bool selected(int index) const { return mask & (1u << index); }
  bool filled() const { return skipped || mask || !custom.empty(); }
  bool valid(const Item& item) const {
    if (skipped) return !mask && custom.empty();
    if (!filled() || (mask >> item.options.size())) return false;
    return item.multi || !mask || (custom.empty() && !(mask & (mask - 1)));
  }
};

enum class Page { Choices, Prompt, OptionText, More, Voice, Draft, Review, Exit, Skip, Replace };
enum class Effect { Changed, Blocked, Close };

struct Form {
  std::vector<Answer> answers;
  Page page = Page::Prompt;
  int index = 0, focus = -1, option = 0;
  approval::TextPage reader;
  inertia::Wheel wheel;
  std::string draft, target;
  uint32_t draftAt = 0;
  const char* warning = nullptr;
  bool voiceDenied = false;
  bool rereading = false;
  bool discardDraft = false, discardSelected = false;
  approval::Advance advance = nullptr;
  uint32_t pageAt = 0, focusAt = 0, serial = 0, seen = 0;

  bool active() const { return !answers.empty(); }
  bool reading() const {
    return page == Page::Prompt || page == Page::OptionText ||
           page == Page::Review || page == Page::Draft;
  }
  bool last(const Items& items) const { return index+1 == int(items.size()); }
  bool complete(const Items& items) const {
    if (!active() || answers.size() != items.size()) return false;
    for (size_t i = 0; i < items.size(); ++i)
      if (!answers[i].valid(items[i])) return false;
    return true;
  }
  // Single-question single-select answers can be submitted directly from the
  // choice wheel; everything else confirms on the review page.
  bool canSubmit(const Items& items) const {
    if (!complete(items) || index < 0 || index >= int(items.size())) return false;
    if (page == Page::Review) return reader.atEnd();
    if (page != Page::Choices) return false;
    if (items.size() != 1 || items[0].multi || items[0].options.empty()) return false;
    if (focus < 0 || focus >= int(items[0].options.size())) return false;
    const auto& a = answers[0];
    return a.selected(focus) && a.custom.empty() && !a.skipped;
  }

  void open(const Items& items, approval::Advance measure, const std::string& key) {
    *this = {};
    advance = measure;
    target = key;
    answers.resize(items.size());
    if (active()) edit(items, 0);
  }
  void show(Page next) {
    discardDraft = discardSelected = false;
    page = next;
    focus = 0;
    warning = nullptr;
    ++serial;
  }
  // Rows in the choice wheel. With options: N options + More + Next.
  // Without options: voice, skip, More, Next.
  int rowCount(const Items&, const Item& q) const {
    return q.options.empty() ? 4 : int(q.options.size()) + 2;
  }
  int moreRow(const Item& q) const { return q.options.empty() ? 2 : int(q.options.size()); }
  int nextRow(const Items& items, const Item& q) const { return rowCount(items, q) - 1; }

  void choices(const Items& items) {
    const auto& q = items[index];
    show(Page::Choices);
    reader.clear();
    wheel.layout(rowCount(items, q), dial::questionPitch);
    const int size = int(q.options.size());
    int initial = 0;
    if (size && !q.multi) {
      for (int i = 0; i < size; ++i)
        if (answers[index].selected(i)) { initial = i; break; }
    }
    focus = initial;
    wheel.select(focus, false);
  }
  void edit(const Items& items, int target) {
    index = target;
    read(items, Page::Prompt);
  }

  void read(const Items& items, Page next) {
    rereading = next == Page::Prompt && page == Page::More;
    show(next);
    reader.configure(approval::readPitch, approval::readViewport);
    const auto& q = items[index];
    const auto& a = answers[index];
    std::vector<std::string> lines;
    auto append = [&](const std::string& value, const char* prefix = "") {
      if (!value.empty()) approval::layout(value, value.size(), advance, &lines, prefix);
    };
    if (next == Page::OptionText) {
      append(q.options[option].label, "选项：");
      append(q.options[option].description, "说明：");
    } else if (next == Page::Draft) {
      append(draft);
    } else if (next == Page::Prompt) {
      append(q.header);
      append(q.prompt);
      append(q.detail);
    } else {
      append(q.header);
      append(q.prompt);
      if (a.skipped) append("已跳过", "答复：");
      for (int i = 0; i < int(q.options.size()); ++i)
        if (a.selected(i)) append(q.options[i].label, "选择：");
      append(a.custom, "自填：");
    }
    reader.assign(std::move(lines));
  }

  // One continuous review document for the whole batch.
  void review(const Items& items) {
    show(Page::Review);
    reader.configure(approval::readPitch, approval::readViewport);
    std::vector<std::string> lines;
    for (size_t i = 0; i < items.size(); ++i) {
      const auto& q = items[i];
      const auto& a = answers[i];
      if (items.size() > 1) lines.push_back("第 " + std::to_string(i + 1) + " 题");
      auto append = [&](const std::string& value, const char* prefix = "") {
        if (!value.empty()) approval::layout(value, value.size(), advance, &lines, prefix);
      };
      append(q.header);
      append(q.prompt);
      if (a.skipped) append("已跳过", "答复：");
      for (int j = 0; j < int(q.options.size()); ++j)
        if (a.selected(j)) append(q.options[j].label, "选择：");
      append(a.custom, "自填：");
      if (items.size() > 1 && i + 1 < items.size()) lines.push_back("");
    }
    reader.assign(std::move(lines));
    index = 0;
    focus = 0;
  }

  void transcribed(const Items& items, const std::string& raw, uint32_t now = 0) {
    if (page != Page::Voice || !active()) return;
    size_t start = 0, end = raw.size();
    while (start < end) {
      if (raw.compare(start, 3, "　") == 0) start += 3;
      else if (raw[start] == ' ' || raw[start] == '\n' || raw[start] == '\r' || raw[start] == '\t') ++start;
      else break;
    }
    while (end > start) {
      if (end-start >= 3 && raw.compare(end-3, 3, "　") == 0) end -= 3;
      else if (raw[end-1] == ' ' || raw[end-1] == '\n' || raw[end-1] == '\r' || raw[end-1] == '\t') --end;
      else break;
    }
    draft = raw.substr(start, end-start);
    if (!approval::layout(draft, 500, advance)) {
      draft.clear();
      warning = "文字为空、过长或缺字，请重录";
      return;
    }
    draftAt = now;
    read(items, Page::Draft);
  }
  bool expireDraft(uint32_t now) {
    if (draft.empty() || now - draftAt < settings::draftMs) return false;
    draft.clear();
    if (page == Page::Draft) {
      show(Page::Voice);
      warning = "草稿已过期，请重录";
    }
    return true;
  }
  bool hasDraft() const {
    for (const auto& answer : answers) if (answer.filled()) return true;
    return !draft.empty();
  }

  void autoSelect(const Item& q, int which) {
    if (q.multi) return;
    if (q.options[which].expand) return;  // Full text must be read first.
    auto& a = answers[index];
    if (!a.custom.empty()) return;  // Keep the explicit replace flow.
    a.skipped = false;
    a.mask = 1u << which;
  }
  void choose(const Items& items, int which) {
    const auto& q = items[index];
    auto& a = answers[index];
    option = which;
    if (!q.multi && !a.custom.empty() && page != Page::Replace) {
      show(Page::Replace);
      return;
    }
    a.skipped = false;
    if (q.multi) a.mask ^= 1u << which;
    else {
      a.custom.clear();
      a.mask = 1u << which;
    }
    if (page == Page::OptionText || page == Page::Replace) {
      choices(items);
      focus = which < 0 ? 0 : which;
      if (focus >= rowCount(items, q)) focus = 0;
      wheel.select(focus, false);
    }
  }
  // After a deliberate skip or voice adoption, land on the Next/Review row.
  void focusNext(const Items& items) {
    const auto& q = items[index];
    choices(items);
    focus = nextRow(items, q);
    wheel.select(focus, false);
    focusAt = pageAt;
  }
  void useDraft(const Items& items) {
    const auto& q = items[index];
    auto& a = answers[index];
    if (!q.multi) a.mask = 0;
    a.custom.swap(draft);
    draft.clear();
    a.skipped = false;
    focusNext(items);
  }
  void skip(const Items& items) {
    auto& a = answers[index];
    if (a.filled() && !a.skipped && page != Page::Skip) return show(Page::Skip);
    a = {};
    a.skipped = true;
    focusNext(items);
  }
  Effect next(const Items& items) {
    const auto& q = items[index];
    if (!answers[index].valid(q)) return Effect::Blocked;
    if (!last(items)) {
      edit(items, index + 1);
      return Effect::Changed;
    }
    if (!complete(items)) return Effect::Blocked;
    review(items);
    return Effect::Changed;
  }
  Effect back(const Items& items) {
    if (page == Page::Prompt && rereading) {
      choices(items);
      return Effect::Changed;
    }
    if (page == Page::Review) {
      edit(items, 0);
    } else if (page != Page::Choices && page != Page::Prompt) {
      draft.clear();
      choices(items);
    } else if (index) edit(items, index - 1);
    else if (hasDraft()) show(Page::Exit);
    else return Effect::Close;
    return Effect::Changed;
  }

  // Continuous scrolling/reading update; returns true if anything visible moved
  // or a page transition happened. Sampling runs every input pass.
  bool tick(const Items& items, uint32_t now, bool down, bool vertical, int startY, int y,
            bool animate) {
    if (!active() || index >= int(items.size())) return false;
    if (seen != serial) {
      seen = serial;
      pageAt = focusAt = now;
    }
    const auto& q = items[index];
    if (reading()) {
      const int before = reader.pixel();
      const bool wasMoving = reader.moving();
      reader.update(now, down, vertical, startY, y, animate);
      if (page == Page::Prompt || page == Page::OptionText) {
        const bool ready = reader.scrollable()
            ? (!down && reader.atEnd() && !reader.moving())
            : (now - pageAt >= approval::readDwellMs);
        if (ready) {
          if (page == Page::Prompt) choices(items);
          else choose(items, option);
          return true;
        }
      }
      return reader.pixel() != before || reader.moving() != wasMoving;
    }
    if (page == Page::Choices) {
      const int beforePixel = wheel.pixel();
      const int beforeFocus = focus;
      const uint32_t beforeSnaps = wheel.snaps;
      wheel.update(now, down, vertical, startY, y, animate);
      if (!wheel.programmatic()) {
        const int nextIndex = wheel.index();
        if (nextIndex != focus) {
          focus = nextIndex;
          focusAt = now;
          if (focus < int(q.options.size())) autoSelect(q, focus);
        }
      }
      return wheel.pixel() != beforePixel || focus != beforeFocus || wheel.snaps != beforeSnaps;
    }
    return false;
  }

  // Single-step selection for boards without an A key (Waveshare PWR short).
  Effect stepSelection(const Items& items, uint32_t now) {
    if (page != Page::Choices) return Effect::Blocked;
    const auto& q = items[index];
    const int rows = rowCount(items, q);
    focus = (focus + 1) % rows;
    wheel.select(focus, true);
    focusAt = now;
    if (focus < int(q.options.size())) autoSelect(q, focus);
    return Effect::Changed;
  }

  Effect readerInput(const Items& items, settings::Event event, int x, int y) {
    using settings::Event;
    const bool tap = event == Event::Tap;
    if (page == Page::Draft && reader.atEnd()) {
      if (event == Event::ClickA) {
        focus = (focus + 1) % 3;
        return Effect::Changed;
      }
      int action = event == Event::ClickB ? focus : -1;
      if (tap) {
        for (int i = 0; i < 3; ++i)
          if (dial::draftAction(i).contains(x, y)) action = i;
      }
      if (action == 0) useDraft(items);
      else if (action == 1) { draft.clear(); show(Page::Voice); }
      else if (action == 2) return back(items);
      else return Effect::Blocked;
      return Effect::Changed;
    }
    if (tap) {
      reader.stop();
      return Effect::Changed;
    }
    if (event == Event::ClickB) {
      if (page == Page::Draft || reader.scrollable()) {
        reader.step();
        return Effect::Changed;
      }
      if (page == Page::Prompt) { choices(items); return Effect::Changed; }
      if (page == Page::OptionText) { choose(items, option); return Effect::Changed; }
      return Effect::Blocked;
    }
    return Effect::Blocked;
  }

  Effect input(const Items& items, settings::Event event, int x = 0, int y = 0,
               uint32_t now = 0) {
    using settings::Event;
    if (!active() || index >= int(items.size())) return Effect::Blocked;
    if (discardDraft) {
      if (event == Event::ClickA) {
        discardSelected = !discardSelected;
        return Effect::Changed;
      }
      if ((event == Event::ClickB && discardSelected) ||
          (event == Event::Tap && dial::answerRow(1).contains(x,y))) return back(items);
      if (event == Event::LongA || event == Event::ClickB ||
          (event == Event::Tap && dial::answerRow(0).contains(x,y))) {
        discardDraft = discardSelected = false;
        return Effect::Changed;
      }
      return Effect::Blocked;
    }
    if (page == Page::Draft && event == Event::LongA) {
      discardDraft = true;
      return Effect::Changed;
    }
    if (event == Event::LongA) return back(items);
    if (reading()) return readerInput(items, event, x, y);
    const auto& q = items[index];
    if (page == Page::Voice) {
      if (event == Event::ClickA) return back(items);
      return Effect::Blocked;
    }
    if (page == Page::Choices) {
      const int size = int(q.options.size());
      const int rows = rowCount(items, q);
      const int more = moreRow(q);
      const int nextIndex = nextRow(items, q);
      if (event == Event::ClickA) {
        focus = (focus + 1) % rows;
        wheel.select(focus, true);
        focusAt = now;
        if (focus < size) autoSelect(q, focus);
        return Effect::Changed;
      }
      if (event == Event::ClickB) {
        if (focus < 0 || focus >= rows) return Effect::Blocked;
        if (!size) {
          if (focus == 0) show(Page::Voice);
          else if (focus == 1) skip(items);
          else if (focus == more) show(Page::More);
          else return next(items);
        } else if (focus < size) {
          if (q.options[focus].expand) {
            option = focus;
            read(items, Page::OptionText);
          } else choose(items, focus);
        } else if (focus == more) show(Page::More);
        else return next(items);
        return Effect::Changed;
      }
      if (event == Event::Tap) {
        const int hit = dial::questionHit(rows, wheel.pixel(), x, y);
        if (hit < 0) return Effect::Blocked;
        if (!size) {
          if (hit == 0) { show(Page::Voice); return Effect::Changed; }
          if (hit == 1) { skip(items); return Effect::Changed; }
          if (hit == more) { show(Page::More); return Effect::Changed; }
          return next(items);
        }
        if (hit == more) { show(Page::More); return Effect::Changed; }
        if (hit == nextIndex) return next(items);
        if (hit < 0 || hit >= size) return Effect::Blocked;
        focus = hit;
        wheel.select(hit, true);
        focusAt = now;
        if (q.options[hit].expand) {
          option = hit;
          read(items, Page::OptionText);
        } else choose(items, hit);
        return Effect::Changed;
      }
      return Effect::Blocked;
    }
    // Dialogs: More, Exit, Skip, Replace.
    const int rows = page == Page::More ? 3 : 2;
    if (event == Event::ClickA) {
      focus = (focus + 1) % rows;
      return Effect::Changed;
    }
    int action = event == Event::ClickB ? focus : -1;
    if (event == Event::Tap) {
      for (int i = 0; i < rows; ++i)
        if (dial::answerRow(i).contains(x, y)) action = i;
    }
    if (action < 0 || action >= rows) return Effect::Blocked;
    if (page == Page::More) {
      if (action == 0) read(items, Page::Prompt);
      else if (action == 1) show(Page::Voice);
      else skip(items);
    } else if (page == Page::Exit) {
      if (action == 0) choices(items);
      else return Effect::Close;
    } else if (page == Page::Skip) {
      if (action == 0) choices(items);
      else skip(items);
    } else if (page == Page::Replace) {
      if (action == 0) choices(items);
      else choose(items, option);
    }
    return Effect::Changed;
  }
};
}  // namespace questions
