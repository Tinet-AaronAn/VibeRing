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
  // Display layout only. The original option index stays on the answer wire.
  int rejectIndex() const {
    if (multi || options.size() != 2) return -1;
    for (int i = 0; i < 2; ++i) {
      const auto& other = options[1-i].label;
      if (options[i].label == "拒绝" && (other == "仅允许本次" || other == "允许" ||
          other == "允许本次" || other == "允许一次" || other == "同意本次")) return i;
    }
    return -1;
  }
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
    if (item.options.empty()) return mask == 0 && !custom.empty();
    if (!custom.empty() || !mask || (mask >> item.options.size())) return false;
    return item.multi || !(mask & (mask - 1));
  }
};

enum class Page { Choices, Prompt, Voice, Draft, Exit };
enum class Effect { Changed, Blocked, Close };

struct Form {
  std::vector<Answer> answers;
  Page page = Page::Prompt;
  int index = 0, focus = -1;
  approval::TextPage reader;
  inertia::Wheel wheel;
  std::string draft, target;
  uint32_t draftAt = 0;
  const char* warning = nullptr;
  bool voiceDenied = false;
  bool rereading = false;
  bool readerAtTouchEnd = false;
  bool discardDraft = false, discardSelected = false;
  approval::Advance advance = nullptr;
  uint32_t focusAt = 0, serial = 0, seen = 0;

  bool active() const { return !answers.empty(); }
  bool reading() const {
    return page == Page::Prompt || page == Page::Draft;
  }
  bool last(const Items& items) const { return index+1 == int(items.size()); }
  bool complete(const Items& items) const {
    if (!active() || answers.size() != items.size()) return false;
    for (size_t i = 0; i < items.size(); ++i)
      if (!answers[i].valid(items[i])) return false;
    return true;
  }
  bool canSubmit(const Items& items) const {
    return page == Page::Choices && last(items) && complete(items);
  }
  bool draftReady() const { return page == Page::Draft && reader.atEnd() && !discardDraft; }
  // Waveshare short PWR only moves. Skip, voice, draft buttons and the exit
  // dialog execute by tap; a hold is reserved for submit.
  bool cyclesFocus() const {
    return discardDraft || page == Page::Exit || draftReady();
  }
  // A completed batch submits only while the focused row is the chosen answer.
  // Multi-select may submit from any option row. Skip and voice rows do not submit.
  bool submitFocus(const Items& items) const {
    if (!canSubmit(items) || index < 0 || index >= int(items.size())) return false;
    const auto& q = items[index];
    if (q.rejectIndex() >= 0) return selectedRow(q, focus);
    if (q.multi) return focus >= 0 && focus < int(q.options.size());
    return selectedRow(q, focus);
  }
  bool selectedRow(const Item& q, int i) const {
    if (i < 0 || i > skipRow(q)) return false;
    const auto& a = answers[index];
    if (i == skipRow(q)) return a.skipped;
    if (i == voiceRow(q)) return !a.custom.empty();
    return i < int(q.options.size()) && a.selected(i);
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
  // Only questions without options offer voice self-fill. A choice question
  // lists its options followed by Skip, with no voice row.
  int voiceRow(const Item& q) const { return q.options.empty() ? 0 : -1; }
  int skipRow(const Item& q) const { return q.options.empty() ? 1 : int(q.options.size()); }
  int rowCount(const Items&, const Item& q) const { return q.rejectIndex() >= 0 ? 2 : skipRow(q)+1; }
  int pickedCard(const Item& q) const {
    const int left = q.rejectIndex();
    if (left < 0) return -1;
    return answers[index].selected(left) ? 0 : answers[index].selected(1-left) ? 1 : -1;
  }
  void pickCard(const Items& items, int card) {
    const int left = items[index].rejectIndex();
    if (left < 0 || card < 0 || card > 1) return;
    focus = card == 0 ? left : 1-left;
    choose(items, focus);
  }
  // Latch the gesture at touch-down: wheel movement can change the focus.
  bool navigating = false;
  bool navigationZone(const Item& q, int x, int y) const {
    if (y <= -142 || y >= 142) return true;
    // The focused card always settles at the screen centre; using that slot
    // (instead of the animating wheel offset) keeps a swipe started right
    // after a PWR/tap transition from falling through to the option wheel.
    return selectedRow(q, focus) && dial::questionRow(0).contains(x, y);
  }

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
    if (answers[index].skipped) initial = skipRow(q);
    focus = initial;
    wheel.select(focus, false);
  }
  void edit(const Items& items, int target) {
    index = target;
    read(items, Page::Prompt);
  }

  void read(const Items& items, Page next) {
    rereading = false;
    readerAtTouchEnd = false;
    show(next);
    reader.configure(approval::readPitch, approval::readViewport, approval::readShortPull);
    const auto& q = items[index];
    std::vector<std::string> lines;
    auto append = [&](const std::string& value) {
      if (!value.empty()) approval::layout(value, value.size(), advance, &lines);
    };
    if (next == Page::Draft) append(draft);
    else {
      append(q.header); append(q.prompt); append(q.detail);
      if (q.rejectIndex() >= 0)
        for (const auto& o : q.options)
          if (!o.description.empty()) append(o.label + "：" + o.description);
    }
    reader.assign(std::move(lines));
  }

  void transcribed(const Items& items, const std::string& raw, uint32_t now = 0) {
    if (page != Page::Voice || !active() || !items[index].options.empty()) return;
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
    auto& a = answers[index];
    a.skipped = false;
    a.mask = 1u << which;
  }
  void choose(const Items& items, int which) {
    const auto& q = items[index];
    auto& a = answers[index];
    a.skipped = false;
    a.custom.clear();
    if (q.multi) a.mask ^= 1u << which;
    else a.mask = 1u << which;
  }

  void useDraft(const Items& items) {
    auto& a = answers[index];
    a.mask = 0;
    a.custom.swap(draft);
    draft.clear();
    a.skipped = false;
    choices(items);
  }
  void skip(const Items& items) {
    auto& a = answers[index];
    a = {};
    a.skipped = true;
    choices(items);
  }
  Effect navigate(const Items& items, bool down) {
    if (page != Page::Choices) return Effect::Blocked;
    if (!down || !answers[index].valid(items[index])) {
      read(items, Page::Prompt);
      rereading = true;
    } else if (!last(items)) edit(items, index+1);
    else return Effect::Blocked;
    return Effect::Changed;
  }
  Effect back(const Items& items) {
    if (page == Page::Prompt && rereading) {
      choices(items);
      return Effect::Changed;
    }
    if (page == Page::Exit) {
      choices(items);
      return Effect::Changed;
    }
    if (page != Page::Choices && page != Page::Prompt) {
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
      focusAt = now;
    }
    const auto& q = items[index];
    if (reading()) {
      // A drag that itself scrolls to the bottom must not also unlock the
      // choices on release; only a fresh swipe started at the end may.
      if (down && !vertical) readerAtTouchEnd = reader.atEnd();
      const int before = reader.pixel();
      const bool wasMoving = reader.moving();
      reader.update(now, down, vertical, startY, y, animate);
      return reader.pixel() != before || reader.moving() != wasMoving;
    }
    if (page == Page::Choices) {
      if (q.rejectIndex() >= 0) return false;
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
    if (q.rejectIndex() >= 0) {
      pickCard(items, (pickedCard(q)+1)%2);
      return Effect::Changed;
    }
    focus = (focus + 1) % rows;
    wheel.select(focus, true);
    focusAt = now;
    if (focus < int(q.options.size())) autoSelect(q, focus);
    return Effect::Changed;
  }

  // Waveshare PWR short. A valid answer on a non-final question moves on to
  // the next question instead of stepping the focus, which would overwrite
  // a single-select answer with the next option. Otherwise it steps focus.
  Effect advanceOrStep(const Items& items, uint32_t now) {
    if (page != Page::Choices) return Effect::Blocked;
    if (!active() || index < 0 || index >= int(items.size())) return Effect::Blocked;
    if (!last(items) && answers[index].valid(items[index])) return navigate(items, true);
    return stepSelection(items, now);
  }

  // Explicit upward swipe on the prompt: short prompts are ready at once,
  // longer prompts only once this touch began at the settled bottom.
  bool readerSwipeReady() const {
    return page == Page::Prompt && reader.atEnd() && readerAtTouchEnd;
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
      if (page == Page::Draft || (reader.scrollable() && !reader.atEnd())) {
        reader.step();
        return Effect::Changed;
      }
      if (page == Page::Prompt) { choices(items); return Effect::Changed; }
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
      if (event == Event::ClickA) return stepSelection(items, now);
      if (q.rejectIndex() >= 0) {
        if (event == Event::ClickB) return stepSelection(items, now);
        if (event == Event::Tap) for (int i = 0; i < 2; ++i) {
          if (!dial::approvalCards[i].contains(x, y)) continue;
          pickCard(items, i);
          return Effect::Changed;
        }
        return Effect::Blocked;
      }
      int hit = event == Event::ClickB ? focus : -1;
      if (event == Event::Tap) hit = dial::questionHit(rows, wheel.pixel(), x, y);
      if (hit < 0 || hit >= rows) return Effect::Blocked;
      focus = hit;
      wheel.select(hit, event == Event::Tap);
      focusAt = now;
      if (hit < size) choose(items, hit);
      else if (hit == skipRow(q)) skip(items);
      else if (hit == voiceRow(q)) show(Page::Voice);
      return Effect::Changed;
    }
    const int rows = 2;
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
    if (action == 0) choices(items);
    else return Effect::Close;
    return Effect::Changed;
  }
};
}  // namespace questions
