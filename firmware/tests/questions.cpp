#include "companion.h"
#include <cassert>

using namespace questions;
using settings::Event;

static int advance(uint16_t cp) { return cp == 0xfffe ? 0 : cp > 127 ? 16 : 8; }
static bool fits(const std::string& text, int width) {
  return text.find('\n') == std::string::npos && text.size()*8 <= unsigned(width);
}
static companion::Caps caps() {
  companion::Caps c;
  c.status = c.answer = true;
  return c;
}
static companion::Task parse(const JsonDocument& doc) {
  companion::Projection p;
  p.caps = caps(); // No preview, approval or prompt capability.
  assert(p.snapshot(doc.as<JsonObjectConst>(), fits, advance));
  assert(p.tasks.size() == 1);
  return p.tasks.front();
}
// Advance a freshly opened reading page past its dwell time.
static void finishRead(Form& f, const Items& items, uint32_t& now) {
  f.tick(items, now, false, false, 0, 0, true);
  now += approval::readDwellMs;
  f.tick(items, now, false, false, 0, 0, true);
}
// Finish a wheel snap animation and its release settle ticks.
static void settle(Form& f, const Items& items, uint32_t& now) {
  for (int i = 0; i < 40 && (f.wheel.moving() || i < 2); ++i) {
    now += 16;
    f.tick(items, now, false, false, 0, 0, true);
  }
}
// Drag upward slowly by `distance` px, then release and settle on a row.
static void dragDown(Form& f, const Items& items, uint32_t& now, int distance) {
  const int startY = 200;
  now += 16;
  f.tick(items, now, true, true, startY, startY, true);
  int y = startY;
  const int targetY = startY - distance;
  while (y > targetY) {
    y -= 4;
    if (y < targetY) y = targetY;
    now += 20;
    f.tick(items, now, true, true, startY, y, true);
  }
  now += 16;
  f.tick(items, now, false, false, 0, 0, true);
  settle(f, items, now);
}

int main() {
  uint32_t now = 1000;
  JsonDocument doc;
  assert(!deserializeJson(doc, R"({"rev":3,"tasks":[{"id":"s0","turn":"3","title":"private",
    "state":"waiting","question":{"id":"q17","continued":false,"items":[
    {"id":"format","question":"Format?","options":[{"label":"CSV"},{"label":"Excel"}]},
    {"id":"fields","question":"Fields?","multiSelect":true,"options":[{"label":"date"}]},
    {"id":"note","question":"Notes?"}]}}]})"));
  auto q = doc["tasks"][0]["question"].as<JsonObject>();
  auto raw = q["items"].as<JsonArray>();
  auto options = raw[1]["options"].as<JsonArray>();
  for (int i = 1; i < 12; ++i) options.add<JsonObject>()["label"] = "field"+std::to_string(i);
  auto task = parse(doc);
  const auto& items = task.card.items;
  assert(task.title.empty() && task.card.valid() && !items[0].quick && items.size() == 3);

  Form f;
  f.open(items, advance, task.answerKey());
  auto key = [&](Event e) { return f.input(items, e, 0, 0, now); };
  auto tap = [&](dial::Box b) { return f.input(items, Event::Tap, b.x, b.y, now); };
  auto send = [&] {
    JsonDocument out;
    const bool ok = companion::decision(out, task, caps(), "cmd", -1, &f);
    return ok;
  };
  // Every question starts with its text; choices are reached only after the
  // reading page completes.
  assert(f.page == Page::Prompt && !f.canSubmit(items));
  finishRead(f, items, now);
  assert(f.page == Page::Choices && f.focus == 0 && !f.answers[0].filled());
  assert(!f.canSubmit(items));

  // Wheel drag: 100 px up moves focus to row 1 and selects it.
  dragDown(f, items, now, 100);
  assert(f.focus == 1 && f.answers[0].mask == 2);

  // Tap the More row (row 2) directly.
  {
    const dial::Box more = dial::questionRow(2 * dial::questionPitch - f.wheel.pixel());
    assert(dial::questionHit(f.rowCount(items, items[0]), f.wheel.pixel(), 0, more.y) == 2);
    assert(f.input(items, Event::Tap, 0, more.y, now) == Effect::Changed);
    assert(f.page == Page::More && f.focus == 0);
  }
  tap(dial::answerRow(0));  // reread
  assert(f.page == Page::Prompt && f.rereading);
  finishRead(f, items, now);
  assert(f.page == Page::Choices && f.focus == 1);
  // More again, then voice entry.
  f.input(items, Event::ClickA, 0, 0, now);  // -> More
  assert(f.focus == 2);
  key(Event::ClickB);
  assert(f.page == Page::More);
  key(Event::ClickA);
  key(Event::ClickB);
  assert(f.page == Page::Voice && !send());
  f.transcribed(items, " 　北京时间　 ", now);
  assert(f.page == Page::Draft && f.answers[0].custom.empty() && !send());
  key(Event::LongA);
  assert(f.discardDraft && !f.discardSelected && !send());
  key(Event::ClickA);
  assert(f.discardSelected && !send());
  key(Event::LongA);  // Swiping back again keeps the draft.
  assert(!f.discardDraft && f.draft == "北京时间" && !send());
  key(Event::LongA);
  key(Event::ClickB);
  assert(f.page == Page::Draft && !f.discardDraft && f.draft == "北京时间");
  // Draft text fits one screen, so its actions are immediately available.
  assert(f.reader.atEnd());
  key(Event::ClickB);  // 使用
  assert(f.page == Page::Choices && f.answers[0].custom == "北京时间" &&
         f.answers[0].mask == 0 && f.focus == 3);
  // Next row moves to question 2.
  key(Event::ClickB);
  assert(f.index == 1 && f.page == Page::Prompt);
  finishRead(f, items, now);
  assert(f.page == Page::Choices && f.focus == 0 && f.answers[1].mask == 0);
  // Multi-select: scrolling focuses without changing the mask; tap/ClickB toggles.
  dragDown(f, items, now, 104);
  assert(f.focus == 1 && f.answers[1].mask == 0);
  key(Event::ClickB);
  assert(f.answers[1].mask == 2);
  key(Event::ClickB);
  assert(f.answers[1].mask == 0);
  key(Event::ClickB);
  key(Event::ClickA);  // -> option 2
  assert(f.focus == 2);
  settle(f, items, now);
  key(Event::ClickB);
  assert(f.answers[1].mask == 6);
  // The 12 options page is paged through the wheel; Next sits at row 13.
  while (f.focus != 13) {
    f.input(items, Event::ClickA, 0, 0, now);
    settle(f, items, now);
  }
  key(Event::ClickB);
  assert(f.index == 2 && f.page == Page::Prompt);
  finishRead(f, items, now);
  assert(f.page == Page::Choices && f.focus == 0 && f.rowCount(items, items[2]) == 4);
  // No-option question: voice, skip, More, Next rows.
  key(Event::ClickA);
  assert(f.focus == 1);
  key(Event::ClickB);
  assert(f.answers[2].skipped && f.focus == 3);
  key(Event::ClickB);
  // The last question's final row is Submit; with every answer valid the
  // hold-confirm unlocks directly on the choice page, with no review step.
  assert(f.page == Page::Choices && f.index == 2 && f.focus == 3 && f.canSubmit(items));
  // Short activation never sends; tapping the centered Submit row only keeps focus.
  assert(f.input(items, Event::ClickB, 0, 0, now) == Effect::Blocked && f.canSubmit(items));
  assert(f.input(items, Event::Tap, 0, 0, now) == Effect::Changed && f.focus == 3 &&
         f.canSubmit(items));
  JsonDocument out;
  assert(companion::decision(out, task, caps(), "cmd", -1, &f));
  assert(out["type"] == "answer" && out["task"] == "s0" && out["turn"] == "3" &&
         out["request"] == "q17" && out["answers"].size() == 3);
  auto batch = out["answers"].as<JsonArray>();
  assert(batch[0]["id"] == "format" && batch[0]["selected"].size() == 0 &&
         batch[0]["custom"] == "北京时间");
  assert(batch[1]["id"] == "fields" && batch[1]["selected"][0] == "field1" &&
         batch[1]["selected"][1] == "field2");
  assert(batch[2]["id"] == "note" && batch[2]["selected"].is<JsonArray>() &&
         !batch[2]["selected"].size() && batch[2]["custom"].isNull());

  // Back steps through earlier questions with all answers intact.
  key(Event::LongA);
  assert(f.page == Page::Prompt && f.index == 1 && f.answers[0].custom == "北京时间");
  key(Event::LongA);
  assert(f.page == Page::Prompt && f.index == 0 && f.answers[0].custom == "北京时间");
  // Replace flow: choosing an option when a voice answer exists asks first.
  Form replaceForm;
  replaceForm.open(items, advance, task.answerKey());
  {
    uint32_t t = 2000;
    finishRead(replaceForm, items, t);
    replaceForm.choose(items, 0);
    assert(replaceForm.answers[0].mask == 1 && replaceForm.page == Page::Choices);
    // Force a voice custom answer to reach the Replace dialog.
    replaceForm.answers[0].mask = 0;
    replaceForm.answers[0].custom = "voice";
    replaceForm.choices(items);
    replaceForm.focus = 1;
    replaceForm.wheel.select(1, false);
    replaceForm.input(items, Event::ClickB, 0, 0, t);
    assert(replaceForm.page == Page::Replace && replaceForm.focus == 0);
    replaceForm.input(items, Event::ClickA, 0, 0, t);
    replaceForm.input(items, Event::ClickB, 0, 0, t);
    assert(replaceForm.page == Page::Choices && replaceForm.answers[0].mask == 2 &&
           replaceForm.answers[0].custom.empty() && replaceForm.focus == 1);
  }

  // Single question single-select: direct hold-confirm on the wheel.
  JsonDocument single;
  assert(!deserializeJson(single, R"({"rev":4,"tasks":[{"id":"s1","turn":"1","state":"waiting",
    "question":{"id":"q1","continued":false,"items":[{"id":"pick","question":"选择处理方式？",
    "options":[{"label":"仅允许本次"},{"label":"本会话内允许"},{"label":"始终允许"},
               {"label":"拒绝"},{"label":"转到工作台处理"}]}]}}]})"));
  auto singleTask = parse(single);
  const auto& choices = singleTask.card.items;
  assert(choices.size() == 1 && choices[0].options.size() == 5);
  Form one;
  one.open(choices, advance, singleTask.answerKey());
  uint32_t t = 3000;
  assert(one.page == Page::Prompt);
  // Scrollable long prompt: dwell alone never advances; scrolling to the end does.
  Items longItems = choices;
  longItems[0].prompt.assign(400, 'a');
  Form longForm;
  longForm.open(longItems, advance, singleTask.answerKey());
  assert(longForm.page == Page::Prompt && longForm.reader.scrollable());
  longForm.tick(longItems, t, false, false, 0, 0, true);
  assert(!longForm.tick(longItems, t + 5000, false, false, 0, 0, true));
  assert(longForm.page == Page::Prompt);
  longForm.reader.scroll.step(100000);
  assert(longForm.reader.atEnd());
  assert(!longForm.tick(longItems, t + 5020, true, true, 10, 10, true));  // finger still down
  assert(longForm.page == Page::Prompt);
  assert(longForm.tick(longItems, t + 5040, false, false, 0, 0, true) &&
         longForm.page == Page::Choices);
  longForm = {};

  finishRead(one, choices, t);
  assert(one.page == Page::Choices && one.focus == 0 && one.answers[0].mask == 0 &&
         !one.canSubmit(choices));
  // Drag down one row selects option 1; a fresh hold confirms.
  dragDown(one, choices, t, 104);
  assert(one.focus == 1 && one.answers[0].mask == 2 && one.canSubmit(choices));
  // A cycles all rows: option 2 selects, row 5 (More) and row 6 (Next) do not.
  one.input(choices, Event::ClickA, 0, 0, t);
  assert(one.focus == 2 && one.answers[0].mask == 4 && one.canSubmit(choices));
  // The programmatic wheel animation must not pull focus back to row 1.
  settle(one, choices, t);
  assert(one.focus == 2 && one.answers[0].mask == 4 && one.wheel.pixel() == 2*96);
  one.input(choices, Event::ClickA, 0, 0, t);
  one.input(choices, Event::ClickA, 0, 0, t);
  one.input(choices, Event::ClickA, 0, 0, t);
  assert(one.focus == 5 && one.answers[0].mask == 16 && !one.canSubmit(choices));
  one.input(choices, Event::ClickA, 0, 0, t);
  assert(one.focus == 6 && one.canSubmit(choices));  // Final Submit row.
  one.input(choices, Event::ClickA, 0, 0, t);
  assert(one.focus == 0 && one.answers[0].mask == 1 && one.canSubmit(choices));
  // Single-step selection (Waveshare PWR short) moves and selects the next row.
  {
    Form ws;
    ws.open(choices, advance, singleTask.answerKey());
    uint32_t w = 4000;
    finishRead(ws, choices, w);
    assert(ws.page == Page::Choices && ws.focus == 0 && ws.answers[0].mask == 0);
    ws.stepSelection(choices, w);
    assert(ws.focus == 1 && ws.answers[0].mask == 2 && ws.canSubmit(choices));
    ws.stepSelection(choices, w);
    assert(ws.focus == 2 && ws.answers[0].mask == 4);
  }
  // Expand options cannot be selected by wheel centering alone.
  Items expandItems = choices;
  expandItems[0].options[1].expand = true;
  Form expand;
  expand.open(expandItems, advance, singleTask.answerKey());
  finishRead(expand, expandItems, t);
  expand.focus = 1;
  expand.wheel.select(1, false);
  expand.tick(expandItems, t + 20, false, false, 0, 0, true);
  assert(expand.focus == 1 && expand.answers[0].mask == 0 && !expand.canSubmit(expandItems));
  expand.input(expandItems, Event::ClickB, 0, 0, t);
  assert(expand.page == Page::OptionText);
  expand.reader.scroll.step(100000);
  expand.tick(expandItems, t + 30, false, false, 0, 0, true);
  t += 40;
  assert(expand.tick(expandItems, t + approval::readDwellMs, false, false, 0, 0, true));
  assert(expand.page == Page::Choices && expand.focus == 1 && expand.answers[0].mask == 2);

  // Protocol validation stays identical.
  f.answers[0].mask = 3;
  JsonDocument bad;
  assert(!companion::decision(bad, task, caps(), "cmd", -1, &f));
  f.answers[0].mask = 1;
  f.answers[0].custom = "conflicting";
  bad.clear();
  assert(!companion::decision(bad, task, caps(), "cmd", -1, &f));
  q["continued"] = true;
  assert(!task.sameAction(parse(doc)));
  q["continued"] = false;
  options[11]["description"] = "new information";
  assert(!task.sameAction(parse(doc)));
  options.add<JsonObject>()["label"] = "13th";
  assert(!parse(doc).card.valid());
  options.remove(12);
  raw[2]["id"] = "format";
  assert(!parse(doc).card.valid());
  raw[2]["id"] = "note";
  raw[2]["question"] = "bad\u202e";
  assert(!parse(doc).card.valid());
  raw[2]["question"] = "Notes?";
  options[1]["label"] = std::string(257,'x');
  assert(!parse(doc).card.valid());
  options[1]["label"] = std::string(256,'x');
  options[1]["description"] = std::string(512,'y');
  raw[1]["question"] = std::string(1024,'z');
  raw[1]["detail"] = std::string(2048,'d');
  assert(parse(doc).card.valid());
  raw[1]["detail"] = std::string(2049,'d');
  assert(!parse(doc).card.valid());
  raw[1]["detail"] = "ok";
  for (int i = 3; i < 8; ++i) {
    auto item = raw.add<JsonObject>();
    item["id"] = std::to_string(i);
    item["question"] = "More?";
  }
  assert(parse(doc).card.valid());
  for (int i = 3; i < 5; ++i) raw[i]["detail"] = std::string(2048,'x');
  raw[5]["detail"] = "";
  const size_t padding = 8192-measureJson(raw);
  assert(padding < 2048);
  raw[5]["detail"] = std::string(padding, 'x');
  assert(measureJson(raw) == 8192 && parse(doc).card.valid());
  raw[5]["detail"] = std::string(padding+1, 'x');
  assert(!parse(doc).card.valid());
  raw[5].remove("detail");
  auto ninth = raw.add<JsonObject>();
  ninth["id"] = "9";
  ninth["question"] = "Ninth?";
  assert(!parse(doc).card.valid());
}
