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
// Wait on a reading page: it must never enter choices on its own. A fresh
// formed swipe at the end is ready, and B/PWR short completes the transition.
static void finishRead(Form& f, const Items& items, uint32_t& now) {
  f.tick(items, now, false, false, 0, 0, true);
  now += 5000;
  f.tick(items, now, false, false, 0, 0, true);
  assert(f.page == Page::Prompt);
  f.tick(items, now += 16, true, false, 0, 0, true);
  assert(f.readerSwipeReady());
  f.tick(items, now += 16, false, false, 0, 0, true);
  if (!f.rereading) f.input(items, Event::ClickB, 0, 0, now);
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

  assert(f.navigationZone(items[0], 0, 0));
  assert(!f.navigationZone(items[0], 0, 96));
  assert(f.navigationZone(items[0], 0, -160));
  // A choice question has only its options followed by Skip; no voice row.
  assert(f.rowCount(items, items[0]) == 3 && f.voiceRow(items[0]) == -1 &&
         f.skipRow(items[0]) == 2);
  assert(f.navigate(items,false)==Effect::Changed && f.rereading);
  finishRead(f,items,now);
  assert(f.page==Page::Prompt && f.answers[0].mask==2);
  key(Event::ClickB);
  assert(f.page == Page::Choices && f.focus == 1 && f.answers[0].mask == 2);
  key(Event::ClickA);
  assert(f.focus == f.skipRow(items[0]) && f.answers[0].mask == 2);
  key(Event::ClickA);
  assert(f.focus == 0 && f.answers[0].mask == 1);
  key(Event::ClickB);
  assert(f.answers[0].mask == 1 && f.answers[0].custom.empty());
  assert(f.navigate(items,true)==Effect::Changed);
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
  assert(f.rowCount(items,items[1])==13 && f.voiceRow(items[1])==-1 && !f.canSubmit(items));
  assert(f.navigate(items,true)==Effect::Changed && f.index==2 && f.page==Page::Prompt);
  finishRead(f,items,now);
  // A free-form question keeps voice self-fill followed by Skip.
  assert(f.rowCount(items,items[2])==2 && f.voiceRow(items[2])==0 &&
         f.skipRow(items[2])==1 && f.focus==0 && !f.canSubmit(items));
  key(Event::ClickB);
  assert(f.page == Page::Voice && !send());
  f.transcribed(items, " 　北京时间　 ", now);
  assert(f.page == Page::Draft && f.answers[2].custom.empty() && !send());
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
  assert(f.page == Page::Choices && f.answers[2].custom == "北京时间" &&
         f.answers[2].mask == 0 && f.focus == f.voiceRow(items[2]) && f.canSubmit(items));
  assert(f.navigate(items,true)==Effect::Blocked && f.index==2);
  JsonDocument out;
  assert(companion::decision(out, task, caps(), "cmd", -1, &f));
  assert(out["type"] == "answer" && out["task"] == "s0" && out["turn"] == "3" &&
         out["request"] == "q17" && out["answers"].size() == 3);
  auto batch = out["answers"].as<JsonArray>();
  assert(batch[0]["id"] == "format" && batch[0]["selected"].size() == 1 &&
         batch[0]["selected"][0] == "CSV" && batch[0]["custom"].isNull());
  assert(batch[1]["id"] == "fields" && batch[1]["selected"][0] == "field1" &&
         batch[1]["selected"][1] == "field2");
  assert(batch[2]["id"] == "note" && batch[2]["selected"].is<JsonArray>() &&
         !batch[2]["selected"].size() && batch[2]["custom"] == "北京时间");

  // Back steps through earlier questions with all answers intact.
  key(Event::LongA);
  assert(f.page == Page::Prompt && f.index == 1 && f.answers[0].mask == 1 &&
         f.answers[2].custom == "北京时间");
  key(Event::LongA);
  assert(f.page == Page::Prompt && f.index == 0 && f.answers[0].mask == 1 &&
         f.answers[2].custom == "北京时间");

  // Choice questions never accept a custom voice answer; Skip clears selection.
  {
    Form choiceForm;
    choiceForm.open(items, advance, task.answerKey());
    uint32_t t = 2000;
    finishRead(choiceForm, items, t);
    assert(choiceForm.voiceRow(items[0]) == -1 && choiceForm.skipRow(items[0]) == 2 &&
           choiceForm.rowCount(items, items[0]) == 3);
    choiceForm.answers[0].custom = "voice";
    assert(!choiceForm.answers[0].valid(items[0]));
    choiceForm.answers[0].custom.clear();
    choiceForm.choose(items, 0);
    assert(choiceForm.answers[0].mask == 1 && choiceForm.answers[0].custom.empty());
    choiceForm.skip(items);
    assert(choiceForm.answers[0].skipped && choiceForm.answers[0].mask == 0);
    assert(choiceForm.focus == choiceForm.skipRow(items[0]));
    choiceForm.stepSelection(items, t);
    assert(!choiceForm.answers[0].skipped && choiceForm.answers[0].mask == 1 &&
           choiceForm.focus == 0);
  }
  // A free-form question can still be explicitly skipped.
  {
    Items onlyNote{items[2]};
    Form note;
    note.open(onlyNote, advance, "note");
    uint32_t t = 2000;
    finishRead(note, onlyNote, t);
    assert(note.page == Page::Choices && note.focus == note.voiceRow(onlyNote[0]) &&
           note.rowCount(onlyNote, onlyNote[0]) == 2);
    note.input(onlyNote, Event::ClickA, 0, 0, t);
    assert(note.focus == note.skipRow(onlyNote[0]) && !note.answers[0].skipped);
    note.input(onlyNote, Event::ClickB, 0, 0, t);
    assert(note.answers[0].skipped && note.answers[0].custom.empty() &&
           note.canSubmit(onlyNote));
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
  // Scrollable long prompt: waiting and scrolling to the end never leave the
  // reading page by itself; a fresh upward swipe or B/PWR does.
  Items longItems = choices;
  longItems[0].prompt.assign(400, 'a');
  Form longForm;
  longForm.open(longItems, advance, singleTask.answerKey());
  assert(longForm.page == Page::Prompt && longForm.reader.scrollable());
  longForm.tick(longItems, t, false, false, 0, 0, true);
  assert(!longForm.tick(longItems, t + 5000, false, false, 0, 0, true));
  assert(longForm.page == Page::Prompt);
  // A drag that begins at the top and reaches the bottom must not advance.
  longForm.tick(longItems, t + 5020, true, false, 10, 10, true);
  longForm.reader.scroll.step(100000);
  assert(longForm.reader.atEnd());
  assert(!longForm.tick(longItems, t + 5040, true, true, 10, 10, true));
  assert(!longForm.tick(longItems, t + 5060, false, false, 0, 0, true));
  assert(longForm.page == Page::Prompt && !longForm.readerSwipeReady());
  // A fresh swipe started at the bottom is deliberate and unlocks choices.
  longForm.tick(longItems, t + 5080, true, false, 200, 200, true);
  assert(longForm.readerSwipeReady());
  longForm.tick(longItems, t + 5100, false, false, 0, 0, true);
  assert(longForm.page == Page::Prompt);
  assert(longForm.input(longItems, Event::ClickB, 0, 0, t + 5100) == Effect::Changed &&
         longForm.page == Page::Choices);
  longForm = {};

  finishRead(one, choices, t);
  assert(one.page == Page::Choices && one.focus == 0 && one.answers[0].mask == 0 &&
         !one.canSubmit(choices));
  // Drag down one row selects option 1; a fresh hold confirms.
  dragDown(one, choices, t, 104);
  assert(one.focus == 1 && one.answers[0].mask == 2 && one.canSubmit(choices));
  assert(one.rowCount(choices, choices[0]) == 6 && one.skipRow(choices[0]) == 5 &&
         one.voiceRow(choices[0]) == -1);
  // A cycles all rows: options 2-4 select, row 5 is Skip and keeps the choice.
  one.input(choices, Event::ClickA, 0, 0, t);
  assert(one.focus == 2 && one.answers[0].mask == 4 && one.canSubmit(choices));
  // The programmatic wheel animation must not pull focus back to row 1.
  settle(one, choices, t);
  assert(one.focus == 2 && one.answers[0].mask == 4 && one.wheel.pixel() == 2*96);
  one.input(choices, Event::ClickA, 0, 0, t);
  one.input(choices, Event::ClickA, 0, 0, t);
  one.input(choices, Event::ClickA, 0, 0, t);
  assert(one.focus == 5 && one.answers[0].mask == 16 && one.canSubmit(choices));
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
    ws.stepSelection(choices, w);
    ws.stepSelection(choices, w);
    assert(ws.focus == 4 && ws.answers[0].mask == 16);
    ws.stepSelection(choices, w);
    assert(ws.focus == ws.skipRow(choices[0]) && ws.answers[0].mask == 16 &&
           ws.canSubmit(choices));
    ws.stepSelection(choices, w);
    assert(ws.focus == 0 && ws.answers[0].mask == 1);
    // Short PWR only moves. Skip waits for a tap, and a completed last
    // question submits only while focus stays on the selected option.
    while (ws.focus != ws.skipRow(choices[0])) ws.stepSelection(choices, w);
    settle(ws, choices, w);
    assert(ws.answers[0].mask == 16 && !ws.answers[0].skipped && !ws.submitFocus(choices));
    assert(ws.input(choices, Event::Tap, dial::questionRow(0).x, dial::questionRow(0).y, w) ==
           Effect::Changed && ws.answers[0].skipped);
    ws.stepSelection(choices, w);
    assert(ws.focus == 0 && ws.answers[0].mask == 1 && ws.submitFocus(choices));
  }
  // Waveshare PWR short on a multi-question batch: before a valid answer it
  // moves focus; once the current question is valid and another follows, the
  // same short press advances to the next question and keeps the answer.
  {
    Form ws;
    ws.open(items, advance, task.answerKey());
    uint32_t w = 7000;
    finishRead(ws, items, w);
    assert(ws.page == Page::Choices && ws.index == 0 && ws.focus == 0 &&
           !ws.answers[0].filled());
    assert(ws.advanceOrStep(items, w) == Effect::Changed);
    assert(ws.index == 0 && ws.page == Page::Choices && ws.focus == 1 &&
           ws.answers[0].mask == 2);
    // The navigation zone follows the focused card's settled centre while
    // the wheel animates, so a swipe started at the screen centre does not
    // fall through to the wheel and overwrite the chosen row.
    assert(ws.navigationZone(items[0], 0, 0));
    assert(!ws.navigationZone(items[0], 0, 96));
    // A second short press advances instead of selecting option 3.
    assert(ws.advanceOrStep(items, w) == Effect::Changed);
    assert(ws.index == 1 && ws.page == Page::Prompt && ws.answers[0].mask == 2);
    // Question 2 is multi-select. Before anything is checked, PWR only moves
    // focus and never toggles a box.
    finishRead(ws, items, w);
    assert(ws.page == Page::Choices && ws.index == 1 && ws.focus == 0 &&
           ws.answers[1].mask == 0);
    assert(ws.advanceOrStep(items, w) == Effect::Changed);
    assert(ws.index == 1 && ws.page == Page::Choices && ws.focus == 1 &&
           ws.answers[1].mask == 0);
    settle(ws, items, w);
    assert(ws.input(items, Event::Tap, dial::questionRow(0).x, dial::questionRow(0).y, w) ==
           Effect::Changed && ws.answers[1].mask == 2 && ws.focus == 1);
    // Once at least one field is checked, PWR advances to question 3 without
    // scrolling the wheel onto another row or changing the mask.
    assert(ws.advanceOrStep(items, w) == Effect::Changed);
    assert(ws.index == 2 && ws.page == Page::Prompt && ws.answers[1].mask == 2);
    // On the last question the same key keeps cycling focus for selection.
    finishRead(ws, items, w);
    assert(ws.page == Page::Choices && ws.index == 2 && ws.focus == ws.voiceRow(items[2]));
    assert(ws.advanceOrStep(items, w) == Effect::Changed);
    assert(ws.index == 2 && ws.page == Page::Choices && ws.focus == ws.skipRow(items[2]));
    // A two-card consent question in a batch selects on the first press and
    // advances on the next one, keeping the chosen card.
    Form two;
    Items pairItems{items[0], items[1]};
    pairItems[0].options.resize(2);
    pairItems[0].options[0].label = "拒绝";
    pairItems[0].options[1].label = "允许";
    two.open(pairItems, advance, "pair-batch");
    uint32_t t2 = 9000;
    finishRead(two, pairItems, t2);
    assert(two.page == Page::Choices && two.pickedCard(pairItems[0]) == -1);
    assert(two.advanceOrStep(pairItems, t2) == Effect::Changed);
    assert(two.index == 0 && two.answers[0].mask == 1);
    assert(two.advanceOrStep(pairItems, t2) == Effect::Changed);
    assert(two.index == 1 && two.page == Page::Prompt && two.answers[0].mask == 1);
  }
  {
    Items multi{items[1]};
    Form pick;
    pick.open(multi, advance, "multi");
    uint32_t w = 5000;
    finishRead(pick, multi, w);
    assert(pick.page == Page::Choices && multi[0].multi && pick.focus == 0 &&
           pick.answers[0].mask == 0 && !pick.submitFocus(multi));
    pick.stepSelection(multi, w);
    settle(pick, multi, w);
    assert(pick.focus == 1 && pick.answers[0].mask == 0);
    assert(pick.input(multi, Event::Tap, dial::questionRow(0).x, dial::questionRow(0).y, w) ==
           Effect::Changed && pick.answers[0].mask == 2 && pick.submitFocus(multi));
    while (pick.focus != pick.skipRow(multi[0])) pick.stepSelection(multi, w);
    settle(pick, multi, w);
    assert(pick.answers[0].mask == 2 && !pick.submitFocus(multi));
    assert(pick.input(multi, Event::Tap, dial::questionRow(0).x, dial::questionRow(0).y, w) ==
           Effect::Changed && pick.answers[0].skipped);
  }
  {
    Items onlyNote{items[2]};
    Form note;
    note.open(onlyNote, advance, "note-hold");
    uint32_t w = 6000;
    finishRead(note, onlyNote, w);
    assert(note.focus == note.voiceRow(onlyNote[0]) && !note.submitFocus(onlyNote));
    assert(note.input(onlyNote, Event::Tap, dial::questionRow(0).x, dial::questionRow(0).y, w) ==
           Effect::Changed && note.page == Page::Voice);
    note.transcribed(onlyNote, "北京时间", w);
    assert(note.draftReady() && note.cyclesFocus() && note.focus == 0);
    assert(note.input(onlyNote, Event::ClickA, 0, 0, w) == Effect::Changed && note.focus == 1);
    assert(note.input(onlyNote, Event::Tap, dial::draftAction(1).x, dial::draftAction(1).y, w) ==
           Effect::Changed && note.page == Page::Voice && note.draft.empty());
    note.transcribed(onlyNote, "北京时间", w);
    assert(note.input(onlyNote, Event::Tap, dial::draftAction(0).x, dial::draftAction(0).y, w) ==
           Effect::Changed && note.answers[0].custom == "北京时间" && note.page == Page::Choices);
    assert(note.back(onlyNote) == Effect::Changed && note.page == Page::Exit);
    assert(note.cyclesFocus() && note.focus == 0);
    assert(note.back(onlyNote) == Effect::Changed && note.page == Page::Choices &&
           note.answers[0].custom == "北京时间");
    assert(note.back(onlyNote) == Effect::Changed && note.page == Page::Exit);
    assert(note.input(onlyNote, Event::ClickA, 0, 0, w) == Effect::Changed && note.focus == 1);
    assert(note.input(onlyNote, Event::Tap, dial::answerRow(1).x, dial::answerRow(1).y, w) ==
           Effect::Close);
  }
  Items longOptions=choices;
  longOptions[0].options[1].label.assign(200,'b');
  longOptions[0].options[1].description.assign(400,'d');
  Form longPick;
  longPick.open(longOptions,advance,singleTask.answerKey());
  finishRead(longPick,longOptions,t);
  assert(longPick.navigate(longOptions,true)==Effect::Changed && longPick.rereading);
  longPick.input(longOptions,Event::ClickB);
  assert(longPick.input(longOptions,Event::Tap,0,dial::questionPitch,t)==Effect::Changed);
  assert(longPick.page==Page::Choices && longPick.answers[0].mask==2 && longPick.canSubmit(longOptions));
  // Binary consent questions must not become approval commands.
  assert(items[0].rejectIndex() == -1);
  auto pair = singleTask;
  auto& pairItems = pair.card.items;
  auto& binary = pairItems[0];
  binary.options.resize(2);
  binary.options[1].label = "拒绝";
  for (int left : {1, 0}) {
    assert(binary.rejectIndex() == left);
    Form cards;
    cards.open(pairItems, advance, pair.answerKey());
    finishRead(cards, pairItems, t);
    assert(cards.rowCount(pairItems, binary) == 2 && !cards.canSubmit(pairItems));
    cards.stepSelection(pairItems, t);
    assert(cards.pickedCard(binary) == 0);
    for (int i : {1, 0}) {
      const auto box = dial::approvalCards[i];
      cards.input(pairItems, Event::Tap, box.x, box.y, t);
      assert(cards.pickedCard(binary) == i && cards.canSubmit(pairItems));
      JsonDocument result;
      assert(companion::decision(result, pair, caps(), "cmd", -1, &cards));
      assert(result["type"] == "answer" && result["answers"][0]["selected"][0] == (i ? "仅允许本次" : "拒绝"));
    }
    std::swap(binary.options[0], binary.options[1]);
  }
  binary.multi = true;
  assert(binary.rejectIndex() == -1);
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
