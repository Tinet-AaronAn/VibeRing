#include "companion.h"
#include "settings.h"
#include <cassert>

using namespace companion;

static bool fits(const std::string& text, int width) {
  return text.size() * 8 <= size_t(width) && text.find('\n') == std::string::npos;
}

static int advance(uint16_t cp) { return cp < 128 ? 8 : 16; }

static void completions() {
  Completions events;
  Task task;
  task.id = "session";
  task.turn = "1";
  task.state = "running";
  assert(!events.observe(nullptr, task));
  auto prior = task;
  for (const auto state : {"running", "waiting", "running", "error", "idle", "running"}) {
    task.state = state;
    task.reply += "progress";
    task.activity.push_back("tool");
    assert(!events.observe(&prior, task));
    prior = task;
  }
  task.state = "done";
  assert(events.observe(&prior, task));
  assert(!events.observe(&task, task));
  assert(!events.observe(&prior, task));  // Running again, same turn.
  assert(!events.observe(nullptr, task)); // Reconnected.
  prior = task;
  task.turn = "2";
  assert(events.observe(&prior, task));
  task.id = "restored";
  assert(!events.observe(nullptr, task)); // History after empty first sync.
  prior = task;
  prior.state = "running";
  assert(!events.observe(&prior, task));
  task.id = prior.id = "other";
  assert(events.observe(&prior, task));
}

static JsonDocument parse(const char* json) {
  JsonDocument doc;
  assert(!deserializeJson(doc, json));
  return doc;
}

int main() {
  completions();
  Receipt receipt;
  const uint32_t start = UINT32_MAX - 2000;
  assert(!receipt.pending() && receipt.poll(start) == Receipt::Wait);
  receipt.start("cmd", true, start);
  assert(!receipt.matches("request") && receipt.matches("cmd") && receipt.approval);
  assert(receipt.poll(start + 3999) == Receipt::Wait);
  assert(receipt.poll(start + 4000) == Receipt::Query && receipt.id == "cmd");
  assert(receipt.poll(start + 7999) == Receipt::Wait);
  assert(receipt.poll(start + 8000) == Receipt::Uncertain);
  receipt = {};
  assert(!receipt.matches("cmd") && receipt.poll(start + 12000) == Receipt::Wait);
  receipt.start("answer", false, 1);
  assert(!receipt.approval && receipt.poll(4001) == Receipt::Query);
  receipt = {};
  assert(!receipt.pending() && receipt.poll(9000) == Receipt::Wait);
  Projection model;
  const auto empty = parse(R"({"rev":0,"tasks":[]})");
  assert(!model.snapshot(empty.as<JsonObjectConst>(), fits, advance));
  for (auto json : {R"({"v":2,"caps":["status"]})", R"({"v":1,"caps":["preview"]})",
                    R"({"v":1,"caps":["status","pcm"]})", R"({"v":1,"caps":"status"})",
                    R"({"v":1,"caps":["status",42]})"}) {
    assert(!model.welcome(parse(json).as<JsonObjectConst>()));
    assert(!model.caps.status);
  }
  const auto minimal = parse(R"({"v":1,"caps":["status","future"]})");
  assert(model.welcome(minimal.as<JsonObjectConst>()));
  assert(!model.synced && !model.obsolete(empty.as<JsonObjectConst>()));
  assert(model.snapshot(empty.as<JsonObjectConst>(), fits, advance));
  assert(model.synced && model.tasks.empty() && model.obsolete(empty.as<JsonObjectConst>()));
  auto frame = parse(R"({"rev":42,"tasks":[
    {"id":"s0","turn":"t-1","state":"running","title":"文档","activity":["a","b"],"reply":"done"},
    {"id":"s1","turn":"1","state":"waiting","approval":{"id":"app","tool":"bash","reason":"检查","args":"{\"command\":\"pwd\"}"}},
    {"id":"s2","turn":"2","state":"waiting","question":{"id":"q","continued":false,"items":[
      {"id":"format","header":"格式","question":"选哪种？","options":[{"label":"CSV","description":"表格"},{"label":"文本"}]}]}},
    {"id":"s3","turn":"3","state":"future"},{"id":"s4","turn":"4","state":"done"},
    {"id":"s5","turn":"5","state":"waiting"}]})");
  assert(model.snapshot(frame.as<JsonObjectConst>(), fits, advance));
  assert(model.pages() == 2 && model.find("s5") == 5 && model.find("missing") == -1);
  assert(model.tasks[0].title.empty() && model.tasks[0].activity.empty() && model.tasks[0].reply.empty());
  assert(!model.tasks[0].voice(model.caps));
  assert(!model.tasks[1].card.count && !model.tasks[2].card.count);
  assert(model.tasks[1].card.block == Card::Block::Permission);
  assert(model.tasks[5].card.block == Card::Block::Missing);
  assert(model.obsolete(frame.as<JsonObjectConst>()) && model.obsolete(empty.as<JsonObjectConst>()));
  const auto full = parse(R"({"v":1,"caps":["status","preview","prompt","pcm","approval","answer"]})");
  assert(model.welcome(full.as<JsonObjectConst>()));
  assert(model.tasks.empty() && !model.synced && !model.obsolete(empty.as<JsonObjectConst>()));
  assert(model.snapshot(frame.as<JsonObjectConst>(), fits, advance));
  assert(model.tasks[0].title == "文档" && model.tasks[0].activity.at(1) == "b");
  assert(model.tasks[0].reply == "done" && model.tasks[0].voice(model.caps));
  assert(!model.tasks[3].voice(model.caps) && !model.tasks[5].card.count);
  const Task approval = model.tasks[1], question = model.tasks[2];
  assert(question.sameAction(model.tasks[2]));
  auto changed = approval;
  changed.card.extra = "new arguments";
  assert(!approval.sameAction(changed));
  assert(approval.card.count == 2 && approval.card.approval && approval.card.extra == R"({"command":"pwd"})");
  assert(question.card.count == 2 && !question.card.approval && question.card.descriptions[0] == "表格");
  JsonDocument doc;
  assert(!decision(doc, approval, model.caps, "cmd", -1));
  assert(!decision(doc, approval, model.caps, "app", 0));
  assert(!decision(doc, question, model.caps, "cmd", 2));
  assert(!decision(doc, question, Caps{}, "cmd", 0));
  assert(decision(doc, approval, model.caps, "cmd", 0));
  assert(doc["type"] == "approval" && doc["request"] == "app" && doc["decision"] == "allowed-once");
  doc.clear();
  assert(decision(doc, approval, model.caps, "cmd2", 1) && doc["decision"] == "rejected");
  doc.clear();
  assert(decision(doc, question, model.caps, "cmd3", 1));
  assert(doc["type"] == "answer" && doc["task"] == "s2" && doc["turn"] == "2");
  assert(doc["request"] == "q" && doc["id"] == "cmd3" && doc["answers"].size() == 1);
  assert(doc["answers"][0]["id"] == "format" && doc["answers"][0]["selected"][0] == "文本");
  assert(model.welcome(parse(R"({"v":1,"caps":["status","answer","approval"]})").as<JsonObjectConst>()));
  auto longFrame = frame;
  auto longApp = longFrame["tasks"][1]["approval"].as<JsonObject>();
  std::string reason;
  for (int i = 0; i < 512; ++i) reason += "查";
  const std::string args = "第一行\n  " + std::string(2042, 'a');
  longApp["reason"] = reason;
  longApp["args"] = args;
  assert(model.snapshot(longFrame.as<JsonObjectConst>(), fits, advance));
  const auto& card = model.tasks[1].card;
  assert(card.count == 2 && card.body == reason && card.extra == args);
  assert(!approval.sameAction(model.tasks[1]));
  ::approval::Review review;
  review.open(card.heading, card.body, card.extra, advance);
  assert(review.pages() > 1 && !review.atEnd() && !review.move(-1));
  std::string all;
  for (const auto& row : review.lines) all += row;
  assert(all == "工具：bash理由：" + reason + "参数：第一行  " + std::string(2042, 'a'));
  while (review.move(1)) {}
  assert(review.atEnd() && review.move(-1) && !review.atEnd());
  review.open("bash", "", "pwd", advance);
  assert(review.page == 0 && review.atEnd());
  // A preselected choice cannot convert the last page turn into a confirmation.
  review.open("bash", "", "one\ntwo\nthree\nfour\nfive", advance);
  assert(review.pages() == 2);
  settings::Keys keys;
  auto press = [&](uint32_t ms, bool b) {
    return keys.poll(ms, false, b, false, false, review.atEnd());
  };
  using settings::Event;
  assert(press(0, false) == Event::None);
  for (int i = 1; i <= 10; ++i) assert(press(i*100, true) == Event::None);
  assert(press(1100, false) == Event::None && !review.atEnd());
  assert(press(1200, true) == Event::None && press(1300, false) == Event::ClickB);
  assert(review.move(1) && review.atEnd());
  for (int i = 14; i < 22; ++i) assert(press(i*100, true) == Event::None);
  assert(press(2200, true) == Event::Confirm);
  for (const auto& bad : {args + "x", std::string("a\u202eb"), std::string("\xc0\x80"),
                          std::string("   "), std::string("a\0b", 3)}) {
    longApp["args"] = bad;
    assert(model.snapshot(longFrame.as<JsonObjectConst>(), fits, advance));
    assert(!model.tasks[1].card.count && model.tasks[1].card.block == Card::Block::Invalid);
  }
  for (int i = 0; i < 16; ++i) {
    auto modified = frame;
    auto app = modified["tasks"][1]["approval"].as<JsonObject>();
    auto q = modified["tasks"][2]["question"].as<JsonObject>();
    auto items = q["items"].as<JsonArray>();
    auto opts = items[0]["options"].as<JsonArray>();
    switch (i) {
      case 0: items[0]["multiSelect"] = true; break;
      case 1: items.add<JsonObject>(); break;
      case 2: opts.clear(); break;
      case 3: opts[1]["label"] = "CSV"; break;
      case 4: opts[1]["description"] = "a\nb"; break;
      case 5: opts.add<JsonObject>()["label"] = "3"; opts.add<JsonObject>()["label"] = "4"; break;
      case 6: items[0]["question"] = "this question will not fit on one line on the watch"; break;
      case 7: app["tool"] = ""; break;
      case 8: app["args"] = ""; app["reason"] = ""; break;
      case 9: app["args"] = "too long to show this argument on a single line of the display"; break;
      case 10: modified["tasks"][1]["question"].to<JsonObject>(); break;
      case 11: app["id"] = "q"; break;
      case 12: q["continued"] = true; q["id"] = "q2"; break;
      case 13: modified["tasks"][2]["turn"] = "3"; break;
      case 14: opts[0]["label"] = "XLS"; break;
      case 15: app.remove("args"); break;
    }
    assert(model.snapshot(modified.as<JsonObjectConst>(), fits, advance));
    assert(model.tasks[0].title.empty());
    if (i < 7 || i == 11) assert(!model.tasks[2].card.count);
    if (i == 9) assert(model.tasks[1].card.count == 2);
    else if (i >= 7 && i <= 11) assert(!model.tasks[1].card.count);
    if (i == 10 || i == 11) assert(model.tasks[1].card.block == Card::Block::Ambiguous);
    if (i == 15) assert(!model.tasks[1].card.count);
    else if (i >= 12) assert(model.tasks[2].card.count == 2 && !question.sameAction(model.tasks[2]));
  }
  for (auto invalid : {R"({"tasks":[]})", R"({"rev":-1,"tasks":[]})", R"({"rev":1,"tasks":{}})",
                       R"({"rev":1,"tasks":[{"id":"s","state":"done"}]})",
                       R"({"rev":1,"tasks":[{"id":"bad id","turn":"1","state":"done"}]})",
                       R"({"rev":1,"tasks":[{"id":"s","turn":"1","state":"done"},{"id":"s","turn":"2","state":"done"}]})"}) {
    assert(!model.snapshot(parse(invalid).as<JsonObjectConst>(), fits, advance));
  }
  assert(model.snapshot(empty.as<JsonObjectConst>(), fits, advance) && model.find("s0") == -1);
}
