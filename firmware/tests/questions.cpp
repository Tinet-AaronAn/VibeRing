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

int main() {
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
  auto key = [&](Event e) { return f.input(items, e); };
  auto tap = [&](dial::Box b) { return f.input(items, Event::Tap, b.x, b.y); };
  auto next = [&] { return tap(dial::answerAction(1)); };
  JsonDocument out;
  auto send = [&] { return companion::decision(out, task, caps(), "cmd", -1, &f); };
  assert(next() == Effect::Blocked && !send());
  key(Event::ClickB);
  next();
  assert(f.index == 1 && !send());
  key(Event::ClickB);
  for (int i = 0; i < 3; ++i) key(Event::Newer);
  assert(f.first == 9 && f.focus == 9);
  tap(dial::answerRow(2));
  assert(f.answers[1].mask == 2049);
  key(Event::ClickB);
  assert(f.answers[1].mask == 1);
  key(Event::ClickB);
  key(Event::ClickA);
  key(Event::ClickB);
  assert(f.page == Page::More);
  key(Event::ClickA);
  key(Event::ClickB);
  assert(f.page == Page::Voice && !send());
  f.transcribed(items, " \n\t");
  assert(f.warning && f.page == Page::Voice && f.answers[1].mask == 2049);
  f.transcribed(items, std::string(501,'a'));
  assert(f.warning && f.page == Page::Voice);
  const uint32_t spoken = UINT32_MAX - 10;
  f.transcribed(items, "未采用", spoken);
  assert(!f.expireDraft(spoken + 59999) && f.expireDraft(spoken + 60000));
  assert(f.page == Page::Voice && f.draft.empty() && f.reader.lines.empty() && f.warning);
  assert(f.answers[1].mask == 2049 && !send());
  f.transcribed(items, " 　北京时间　 ");
  assert(f.page == Page::Draft && f.answers[1].custom.empty() && !send());
  key(Event::LongA);
  assert(f.discardDraft && !f.discardSelected && !send());
  key(Event::ClickA);
  assert(f.discardSelected && !send());
  key(Event::LongA);  // Swiping back a second time always keeps the draft.
  assert(!f.discardDraft && f.draft == "北京时间" && !send());
  key(Event::LongA);
  key(Event::ClickB);
  assert(f.page == Page::Draft && !f.discardDraft && f.draft == "北京时间");
  key(Event::LongA);
  key(Event::ClickA);
  key(Event::ClickB);
  assert(f.page == Page::Choices && f.draft.empty() && f.answers[1].mask == 2049);
  tap(dial::answerAction(0));
  tap(dial::answerRow(1));
  f.transcribed(items, "北京时间");
  key(Event::ClickB);
  assert(!f.expireDraft(61000));
  assert(f.answers[1].custom == "北京时间" && f.answers[1].mask == 2049);
  next();
  assert(f.index == 2 && !f.complete(items));
  tap(dial::answerRow(1));
  assert(f.answers[2].skipped && f.complete(items) && !send());
  next();
  assert(f.page == Page::Review && f.index == 0 && !send());
  key(Event::LongA);
  tap(dial::answerRow(1));
  next();
  assert(f.answers[1].mask == 2049 && f.answers[1].custom == "北京时间");
  next();
  next();
  key(Event::ClickB);
  assert(f.index == 1 && !send());
  key(Event::ClickB);
  assert(f.index == 2 && f.canSubmit(items));
  assert(tap(dial::readerAction(1)) == Effect::Blocked && f.page == Page::Review);
  key(Event::Older);
  assert(!send());
  key(Event::Newer);
  assert(send());
  assert(out["type"] == "answer" && out["task"] == "s0" && out["turn"] == "3" &&
         out["request"] == "q17" && out["answers"].size() == 3);
  auto batch = out["answers"].as<JsonArray>();
  assert(batch[0]["id"] == "format" && batch[0]["selected"][0] == "Excel");
  assert(batch[1]["selected"][0] == "date" && batch[1]["selected"][1] == "field11" &&
         batch[1]["custom"] == "北京时间");
  assert(batch[2]["selected"].is<JsonArray>() && !batch[2]["selected"].size() && batch[2]["custom"].isNull());
  f.answers[0].mask = 3;
  assert(!send());
  f.answers[0].mask = 1;
  f.answers[0].custom = "conflicting";
  assert(!send());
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
  auto longTask = parse(doc);
  assert(longTask.card.valid());
  const auto& longItems = longTask.card.items;
  f.open(longItems, advance, longTask.answerKey());
  f.edit(longItems, 1);
  assert(f.page == Page::Prompt && f.reader.pages() > 1);
  f.input(longItems, Event::NextPage);
  assert(f.reader.page == 1 && !f.canSubmit(longItems));
  while (f.page == Page::Prompt) f.input(longItems, Event::ClickB);
  f.input(longItems, Event::Tap, dial::answerAction(0).x, dial::answerAction(0).y);
  for (int i = 0; i < 3; ++i) f.input(longItems, Event::ClickA);
  assert(f.page == Page::More && f.focus == 0);
  f.input(longItems, Event::ClickB);
  assert(f.page == Page::Prompt);
  f.input(longItems, Event::LongA);
  assert(f.index == 1 && f.page == Page::Choices);
  f.input(longItems, Event::ClickA);
  f.input(longItems, Event::ClickB);
  assert(f.page == Page::OptionText && f.reader.pages() > 1);
  while (!f.reader.atEnd()) {
    assert(!f.answers[1].filled());
    f.input(longItems, Event::ClickB);
  }
  assert(!f.answers[1].filled());
  f.input(longItems, Event::ClickB);
  assert(f.answers[1].mask == 2);
  raw[1]["detail"] = std::string(2049,'d');
  assert(!parse(doc).card.valid());
  raw[1]["detail"] = "ok";
  for (int i = 3; i < 8; ++i) {
    auto item = raw.add<JsonObject>();
    item["id"] = std::to_string(i);
    item["question"] = "More?";
  }
  const auto eight = parse(doc);
  assert(eight.card.valid());
  // Buttons alone: explicitly skip every question, then step through all
  // review pages. No intermediate selection or skip may send anything.
  const auto& all = eight.card.items;
  f.open(all, advance, eight.answerKey());
  for (int i = 0; i < 8; ++i) {
    assert(f.index == i && !f.canSubmit(all));
    while (f.page == Page::Prompt) f.input(all, Event::ClickB);
    const int n = all[i].options.empty() ? 2 : int(all[i].options.size());
    for (int j = 0; j < n; ++j) f.input(all, Event::ClickA);
    f.input(all, Event::ClickB);
    assert(f.page == Page::More);
    f.input(all, Event::ClickA);
    f.input(all, Event::ClickA);
    f.input(all, Event::ClickB);
    assert(f.answers[i].skipped && !f.canSubmit(all));
    assert(f.page == Page::Choices && f.focus == n+1);
    f.input(all, Event::ClickB);
  }
  assert(f.page == Page::Review && f.index == 0);
  for (int steps = 0; !f.canSubmit(all); ++steps) {
    assert(steps < 100);
    f.input(all, Event::ClickB);
  }
  assert(f.index == 7);
  out.clear();
  assert(companion::decision(out, eight, caps(), "all", -1, &f));
  assert(out["answers"].size() == 8);
  for (JsonObject a : out["answers"].as<JsonArray>())
    assert(a["selected"].is<JsonArray>() && !a["selected"].size() && a["custom"].isNull());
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
