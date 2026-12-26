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
  Page page = Page::Choices;
  int index = 0, first = 0, focus = -1, option = 0;
  approval::Review reader;
  std::string draft, target;
  uint32_t draftAt = 0;
  const char* warning = nullptr;
  bool voiceDenied = false;
  bool rereading = false;
  bool discardDraft = false, discardSelected = false;
  approval::Advance advance = nullptr;

  bool active() const { return !answers.empty(); }
  bool reading() const {
    return page == Page::Prompt || page == Page::OptionText ||
           page == Page::Review || page == Page::Draft;
  }
  bool last(const Items& items) const { return index+1 == int(items.size()); }
  bool quick(const Item& q) const {
    return q.quick && answers[index].custom.empty() && !answers[index].skipped;
  }
  bool complete(const Items& items) const {
    if (!active() || answers.size() != items.size()) return false;
    for (size_t i = 0; i < items.size(); ++i)
      if (!answers[i].valid(items[i])) return false;
    return true;
  }
  bool canSubmit(const Items& items) const {
    if (!complete(items) || index < 0 || index >= int(items.size())) return false;
    if (page == Page::Review) return last(items) && reader.atEnd();
    return page == Page::Choices && items.size() == 1 && quick(items[0]) &&
           focus >= 0 && focus < int(items[0].options.size()) && answers[0].selected(focus);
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
    reader.page = 0;
    reader.lines.clear();
  }
  void choices(const Item& q) {
    show(Page::Choices);
    if (quick(q)) {
      focus = -1;
      for (int i = 0; i < int(q.options.size()); ++i)
        if (answers[index].selected(i)) focus = i;
    } else focus = first;
  }
  void edit(const Items& items, int target) {
    index = target;
    first = 0;
    if (items[index].longPrompt) read(items, Page::Prompt);
    else choices(items[index]);
  }
  void read(const Items& items, Page next) {
    rereading = next == Page::Prompt && page == Page::More;
    show(next);
    const auto& q = items[index];
    const auto& a = answers[index];
    auto append = [&](const std::string& value, const char* prefix = "") {
      if (!value.empty()) approval::layout(value, value.size(), advance, &reader.lines, prefix);
    };
    if (next == Page::OptionText) {
      append(q.options[option].label, "选项：");
      append(q.options[option].description, "说明：");
    } else if (next == Page::Draft) {
      append(draft);
    } else {
      append(q.header);
      append(q.prompt);
      if (next == Page::Prompt) append(q.detail);
      else {
        if (a.skipped) append("已跳过", "答复：");
        for (int i = 0; i < int(q.options.size()); ++i)
          if (a.selected(i)) append(q.options[i].label, "选择：");
        append(a.custom, "自填：");
      }
    }
  }
  void review(const Items& items) {
    index = first = 0;
    read(items, Page::Review);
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
  void choose(const Item& q, int which) {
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
    choices(q);
    focus = which;
  }
  // After a deliberate skip or adoption, don't make a button-only user
  // cycle through up to twelve options again to reach Next / Review.
  void focusNext(const Item& q) {
    choices(q);
    focus = (q.options.empty() ? 2 : int(q.options.size())) + 1;
  }
  void useDraft(const Items& items) {
    const auto& q = items[index];
    auto& a = answers[index];
    if (!q.multi) a.mask = 0;
    a.custom.swap(draft);
    draft.clear();
    a.skipped = false;
    focusNext(q);
  }
  void skip(const Item& q) {
    auto& a = answers[index];
    if (a.filled() && !a.skipped && page != Page::Skip) return show(Page::Skip);
    a = {};
    a.skipped = true;
    focusNext(q);
  }
  Effect back(const Items& items) {
    if (page == Page::Prompt && rereading) {
      choices(items[index]);
      return Effect::Changed;
    }
    if (page == Page::Review) edit(items, index);
    else if (page != Page::Choices && page != Page::Prompt) {
      draft.clear();
      choices(items[index]);
    } else if (index) edit(items, index-1);
    else if (hasDraft()) show(Page::Exit);
    else return Effect::Close;
    return Effect::Changed;
  }

  // Page turns are local only. Confirmation is delivered separately by
  // Keys::poll on a fresh uninterrupted hold, never by a tap or a release.
  Effect readerInput(const Items& items, settings::Event event, int x, int y) {
    using settings::Event;
    const auto& q = items[index];
    const bool tap = event == Event::Tap;
    if (page == Page::Draft && reader.atEnd() && event != Event::Older) {
      if (event == Event::ClickA) {
        focus = (focus+1) % (reader.page ? 4 : 3);
        return Effect::Changed;
      }
      int action = event == Event::ClickB ? focus : -1;
      if (tap) for (int i = 0; i < 3; ++i)
        if (dial::readerAction(i, 3).contains(x,y)) action = i;
      if (action == 0) useDraft(items);
      else if (action == 1) { draft.clear(); show(Page::Voice); }
      else if (action == 2) return back(items);
      else if (action == 3) { reader.move(-1); focus = 0; }
      else return Effect::Blocked;
      return Effect::Changed;
    }
    if (tap && page == Page::Review && dial::readerAction(0).contains(x,y)) return back(items);
    const auto forward = page == Page::Review ? dial::readerAction(1) : dial::readerNext;
    if (tap && page == Page::Review && dial::answerText.contains(x,y)) return back(items);
    if (event == Event::Older || event == Event::ClickA) {
      focus = 0;
      if (reader.move(-1)) return Effect::Changed;
      if (page != Page::Review || !index) return Effect::Blocked;
      --index;
      read(items, Page::Review);
      reader.page = reader.pages()-1;
      return Effect::Changed;
    }
    const bool activate = event == Event::ClickB || (tap && forward.contains(x,y));
    if (!activate && event != Event::Newer) return Effect::Blocked;
    if (reader.move(1)) return Effect::Changed;
    if (page == Page::Review && !last(items)) {
      ++index;
      read(items, Page::Review);
    } else if (!activate) return Effect::Blocked;
    else if (page == Page::Prompt) choices(q);
    else if (page == Page::OptionText) choose(q, option);
    else return Effect::Blocked;
    return Effect::Changed;
  }

  int rowCount(const Item& q) const {
    if (page == Page::More) return 3;
    if (page != Page::Choices || q.options.empty()) return 2;
    const int remaining = int(q.options.size()) - first;
    return remaining < 3 ? remaining : 3;
  }
  Effect input(const Items& items, settings::Event event, int x = 0, int y = 0) {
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
    if (event == Event::NextPage) event = Event::Newer;
    if (event == Event::LongA) return back(items);
    if (reading()) return readerInput(items, event, x, y);
    const auto& q = items[index];
    if (page == Page::Voice) {
      if (event == Event::ClickA) return back(items);
      return Effect::Blocked;
    }
    const bool list = page == Page::Choices;
    const int size = int(q.options.size());
    const int rows = rowCount(q);
    const int count = list && size ? size : rows;
    const int start = list ? first : 0;
    const bool fast = list && quick(q);
    if (list && (event == Event::Newer || event == Event::Older)) {
      const int target = first + (event == Event::Newer ? 3 : -3);
      if (target < 0 || target >= size) return Effect::Blocked;
      focus = first = target;
      return Effect::Changed;
    }
    if (event == Event::ClickA) {
      // Only visit visible actions. Long A and a right swipe always go back.
      focus = (focus+1) % (count + (list ? (fast ? 1 : 2) : 0));
      if (list && focus < size) first = focus/3*3;
      if (fast && focus < size) choose(q, focus);
      return Effect::Changed;
    }
    int action = event == Event::ClickB ? focus : -1;
    if (event == Event::Tap) {
      for (int i = 0; i < rows; ++i)
        if (dial::answerRow(i).contains(x,y)) action = start+i;
      if (list) {
        if ((fast ? dial::singleAction : dial::answerAction(0)).contains(x,y)) action = count;
        if (!fast && dial::answerAction(1).contains(x,y)) action = count+1;
      }
    }
    if (action < 0) return Effect::Blocked;
    if (!list) {
      if (page == Page::More) {
        if (action == 0) read(items, Page::Prompt);
        if (action == 1) show(Page::Voice);
        if (action == 2) skip(q);
      } else if (action == 0) choices(q);
      else if (page == Page::Exit) return Effect::Close;
      else if (page == Page::Skip) skip(q);
      else if (page == Page::Replace) choose(q, option);
    } else if (action == count) show(Page::More);
    else if (action == count+1) {
      if (!answers[index].valid(q)) return Effect::Blocked;
      if (!last(items)) edit(items, index+1);
      else if (complete(items)) review(items);
      else return Effect::Blocked;
    } else if (!size) {
      if (!action) show(Page::Voice);
      else skip(q);
    } else if (q.options[action].expand) {
      option = action;
      read(items, Page::OptionText);
    } else choose(q, action);
    return Effect::Changed;
  }
};
}  // namespace questions
