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

static void taskLimits() {
  char out[320], tiny[180];
  for (const auto* board : {"m5stack-stopwatch", "waveshare-175c"}) {
    assert(hello(out, std::string(43, 'x').c_str(), board, "1.2.3"));
    const auto message = parse(out);
    assert(message["type"] == "hello" && message["v"] == 1 && message["taskLimit"] == 32);
    assert(message["caps"].size() == 7 && message["ota"] == true && message["boardId"] == board);
    assert(!hello(tiny, std::string(43, 'x').c_str(), board, "1.2.3"));
  }
  Projection model;
  auto welcome = parse(R"({"v":1,"caps":["status","preview","prompt","pcm"],"taskLimit":32})");
  auto frame = parse(R"({"rev":1,"tasks":[]})");
  auto list = frame["tasks"].as<JsonArray>();
  auto add = [&]() {
    auto t = list.add<JsonObject>();
    t["id"] = "t" + std::to_string(list.size());
    t["turn"] = "first";
    t["state"] = "done";
    t["endedAt"] = uint64_t(1760000000123ULL);
  };
  for (int i = 0; i < 32; ++i) add();
  auto read = [&]() { return model.snapshot(frame.as<JsonObjectConst>(), fits, advance); };
  assert(model.welcome(welcome.as<JsonObjectConst>()) && model.caps.taskLimit == 32);
  const auto grant = model.caps;
  assert(read() && model.pages() == 7 && model.tasks.size() == 32);
  assert(model.tasks.back().endedAt == 1760000000123ULL && model.tasks.back().voice(model.caps));
  add();
  assert(!read());
  while (list.size() > 11) list.remove(list.size() - 1);
  for (const auto* value : {"null", "true", "31", "33", "\"32\"", "32.0"}) {
    auto limit = parse(value);
    welcome["taskLimit"] = limit.as<JsonVariantConst>();
    assert(model.welcome(welcome.as<JsonObjectConst>()) && model.caps.taskLimit == 10);
    assert(grant.sameGrant(model.caps) && !read());
  }
  welcome.remove("taskLimit");
  assert(model.welcome(welcome.as<JsonObjectConst>()) && !read());
  list.remove(10);
  assert(read());
  auto t = list[0].as<JsonObject>();
  for (const auto* bad : {"null", "-1", "1760000000", "1760000000123.5", "\"1760000000123\"",
                          "18446744073709551615"}) {
    auto value = parse(bad);
    t["endedAt"] = value.as<JsonVariantConst>();
    assert(!read());
  }
  t.remove("endedAt");
  assert(read() && !model.tasks.front().endedAt);
  t["state"] = "waiting";
  t["endedAt"] = uint64_t(1760000000123ULL);
  assert(read() && !model.tasks.front().endedAt);
  welcome["caps"].as<JsonArray>().remove(1);
  assert(model.welcome(welcome.as<JsonObjectConst>()) && !grant.sameGrant(model.caps));
  assert(!model.caps.preview && model.tasks.empty() && !model.synced);
}

static void previews() {
  auto doc = parse(R"({"rev":1,"tasks":[
    {"id":"a","turn":"1","state":"done","title":"未命名会话","activity":["Wi-Fi 重连"],"reply":"旧回复"},
    {"id":"b","turn":"1","state":"running","project":"m5stack"},
    {"id":"c","turn":"1","state":"running","project":"/home/private","reply":"此前","previous":true},
    {"id":"d","turn":"1","state":"running","title":"正式标题","activity":["烧录"]}]})");
  Projection p;
  p.caps.status = true;
  assert(p.snapshot(doc.as<JsonObjectConst>(), fits, advance));
  for (const auto& t : p.tasks) assert(t.label().empty() && t.previousReply.empty());
  p.caps.preview = true;
  assert(p.snapshot(doc.as<JsonObjectConst>(), fits, advance));
  assert(p.tasks[0].label() == "无线连接" && p.tasks[1].label() == "VibeRing");
  assert(p.tasks[2].label() == "会话" && p.tasks[3].label() == "正式标题");
  assert(p.tasks[2].reply.empty() && p.tasks[2].previousReply == "此前");
  Task next;
  next.id = "a";
  next.turn = "2";
  next.inheritPreview(p.tasks[0]);
  assert(next.reply.empty() && next.previousReply == "旧回复");
  Task repeated;
  repeated.id = "a";
  repeated.turn = "2";
  repeated.inheritPreview(next);
  assert(repeated.previousReply == "旧回复");
  Task fresh;
  fresh.id = "a";
  fresh.turn = "2";
  fresh.reply = "新回复";
  fresh.inheritPreview(repeated);
  assert(fresh.previousReply.empty() && fresh.reply == "新回复");
  Task other;
  other.id = "b";
  other.inheritPreview(fresh);
  assert(other.previousReply.empty());
}

static void archivedIds() {
  Projection model;
  auto welcome = parse(R"({"v":1,"caps":["status","preview"],"taskLimit":32})");
  assert(model.welcome(welcome.as<JsonObjectConst>()));
  auto frame = parse(R"({"rev":1,"tasks":[],"archived":["a","b"]})");
  assert(model.snapshot(frame.as<JsonObjectConst>(), fits, advance));
  assert(model.archived.size() == 2 && model.archived[0] == "a" && model.archived[1] == "b");
  auto empty = parse(R"({"rev":2,"tasks":[]})");
  assert(model.snapshot(empty.as<JsonObjectConst>(), fits, advance) && model.archived.empty());
  auto explicitNull = parse(R"({"rev":3,"tasks":[],"archived":null})");
  assert(model.snapshot(explicitNull.as<JsonObjectConst>(), fits, advance) && model.archived.empty());
  for (const auto* bad : {R"({"rev":4,"tasks":[],"archived":{}})",
                          R"({"rev":4,"tasks":[],"archived":"a"})",
                          R"({"rev":4,"tasks":[],"archived":[1]})",
                          R"({"rev":4,"tasks":[],"archived":["bad id"]})",
                          R"({"rev":4,"tasks":[],"archived":["a","a"]})"}) {
    assert(!model.snapshot(parse(bad).as<JsonObjectConst>(), fits, advance));
  }
  JsonDocument big;
  big["rev"] = 5;
  big["tasks"].to<JsonArray>();
  auto list = big["archived"].to<JsonArray>();
  for (int i = 0; i <= companion::maxArchived; ++i) list.add("id" + std::to_string(i));
  assert(!model.snapshot(big.as<JsonObjectConst>(), fits, advance));
  list.remove(companion::maxArchived);
  assert(model.snapshot(big.as<JsonObjectConst>(), fits, advance) &&
         model.archived.size() == companion::maxArchived);
}

int main() {
  taskLimits();
  archivedIds();
  completions();
  previews();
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
  const auto minimal = parse(R"({"v":1,"caps":["status","future"],"photoRev":123})");
  assert(model.welcome(minimal.as<JsonObjectConst>()));
  assert(model.photoRev == 123);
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
  assert(!model.tasks[1].card.valid() && !model.tasks[2].card.valid());
  assert(model.tasks[1].card.block == Card::Block::Permission);
  assert(model.tasks[5].card.block == Card::Block::Missing);
  assert(model.obsolete(frame.as<JsonObjectConst>()) && model.obsolete(empty.as<JsonObjectConst>()));
  const auto full = parse(R"({"v":1,"caps":["status","preview","prompt","pcm","approval","answer"]})");
  assert(model.welcome(full.as<JsonObjectConst>()));
  {
    Caps dictation;
    const auto caps = parse(R"({"v":1,"caps":["status","prompt","pcm","dictation"]})");
    assert(dictation.negotiate(caps.as<JsonObjectConst>()) && dictation.dictation);
    const auto withoutPcm = parse(R"({"v":1,"caps":["status","dictation"]})");
    Caps rejected;
    assert(rejected.negotiate(withoutPcm.as<JsonObjectConst>()) && !rejected.dictation);
  }
  {
    Projection active;
    const auto caps = parse(R"({"v":1,"caps":["status","preview","prompt","pcm","dictation"]})");
    assert(active.welcome(caps.as<JsonObjectConst>()));
    const auto snap = parse(R"({"rev":1,"tasks":[{"id":"s1","turn":"2","state":"running","title":"导出"}],"active":{"task":"s1","turn":"2","writable":true}})");
    assert(active.snapshot(snap.as<JsonObjectConst>(), fits, advance));
    assert(active.activePresent && active.activeWritable && active.activeTask == "s1" &&
           active.activeTurn == "2");
    const auto missing = parse(R"({"rev":2,"tasks":[{"id":"s1","turn":"2","state":"running"}],"active":{"task":"gone","turn":"1","writable":true}})");
    assert(active.snapshot(missing.as<JsonObjectConst>(), fits, advance));
    assert(!active.activePresent);
    const auto readonly = parse(R"({"rev":3,"tasks":[{"id":"s1","turn":"2","state":"running"}],"active":{"task":"s1","turn":"2","writable":false}})");
    assert(active.snapshot(readonly.as<JsonObjectConst>(), fits, advance));
    assert(active.activePresent && !active.activeWritable);
  }
  assert(model.photoRev == 0);
  assert(model.tasks.empty() && !model.synced && !model.obsolete(empty.as<JsonObjectConst>()));
  assert(model.snapshot(frame.as<JsonObjectConst>(), fits, advance));
  assert(model.tasks[0].title == "文档" && model.tasks[0].activity.at(1) == "b");
  assert(model.tasks[0].reply == "done" && model.tasks[0].voice(model.caps));
  assert(!model.tasks[3].voice(model.caps) && !model.tasks[5].card.valid());
  const Task& baseline = model.tasks[0];
  auto update = baseline;
  update.activity = {"read file", "run test"};
  assert(!update.wakesForUpdate(baseline, true) && !update.wakesForUpdate(baseline, false));
  update.state = "idle";
  assert(update.wakesForUpdate(baseline, true) && !update.wakesForUpdate(baseline, false));
  update.reply = "new result";
  assert(update.wakesForUpdate(baseline, false));
  update.state = "waiting";
  assert(!update.wakesForUpdate(baseline, true));
  const Task approval = model.tasks[1], question = model.tasks[2];
  assert(question.sameAction(model.tasks[2]));
  auto changed = approval;
  changed.card.extra = "new arguments";
  assert(!approval.sameAction(changed));
  assert(approval.card.valid() && approval.card.approval && approval.card.extra == R"({"command":"pwd"})");
  assert(question.card.valid() && !question.card.approval && question.card.items[0].quick);
  assert(question.card.items[0].options[0].description == "表格");
  JsonDocument doc;
  assert(!decision(doc, approval, model.caps, "cmd", -1));
  assert(!decision(doc, approval, model.caps, "app", 0));
  assert(!decision(doc, question, model.caps, "cmd", 2));
  assert(!decision(doc, question, Caps{}, "cmd", 0));
  using Review = ::approval::Review;
  assert(approval.card.labels[Review::wirePick(1)] == "仅允许本次");
  assert(approval.card.labels[Review::wirePick(0)] == "拒绝");
  assert(decision(doc, approval, model.caps, "cmd", Review::wirePick(1)));
  assert(doc["type"] == "approval" && doc["request"] == "app" && doc["decision"] == "allowed-once");
  doc.clear();
  assert(decision(doc, approval, model.caps, "cmd2", Review::wirePick(0)) && doc["decision"] == "rejected");
  doc.clear();
  questions::Form form;
  form.open(question.card.items, advance, question.answerKey());
  assert(!decision(doc, question, model.caps, "cmd3", -1, &form));
  assert(form.page == questions::Page::Prompt && !form.canSubmit(question.card.items));
  form.tick(question.card.items, 0, false, false, 0, 0, true);
  form.tick(question.card.items, 5000, false, false, 0, 0, true);
  assert(form.page == questions::Page::Prompt);
  assert(form.input(question.card.items, settings::Event::ClickB, 0, 0, 0) ==
         questions::Effect::Changed && form.page == questions::Page::Choices);
  form.input(question.card.items, settings::Event::ClickA);
  assert(form.page == questions::Page::Choices && form.answers[0].mask == 2);
  assert(!decision(doc, question, Caps{}, "cmd3", -1, &form));
  auto replaced = question;
  replaced.card.request = "new_request";
  assert(!decision(doc, replaced, model.caps, "cmd3", -1, &form));
  replaced = question;
  replaced.turn = "new_turn";
  assert(!decision(doc, replaced, model.caps, "cmd3", -1, &form));
  assert(decision(doc, question, model.caps, "cmd3", -1, &form));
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
  assert(card.valid() && card.body == reason && card.extra == args);
  assert(!approval.sameAction(model.tasks[1]));
  ::approval::Review review;
  review.open(card.heading, card.body, card.extra, advance, 0);
  assert(review.text.scrollable() && !review.choosing);
  std::string all;
  for (const auto& row : review.text.lines) all += row;
  assert(all == "工具：bash理由：" + reason + "参数：第一行  " + std::string(2042, 'a'));
  // Reading never enters choices on its own; a drag starting at the top that
  // reaches the bottom does not unlock choices either.
  review.update(0, true, false, 0, 0, true);
  assert(!review.swipeAdvances());
  review.text.scroll.step(100000);
  assert(review.text.atEnd() && !review.swipeAdvances());
  review.update(16, true, true, 0, -200, true);
  assert(!review.swipeAdvances());
  review.update(32, false, false, 0, 0, true);
  assert(!review.choosing && !review.swipeAdvances());
  // A fresh swipe that starts at the end is deliberate; the main loop maps
  // it to skipReading only then.
  review.update(48, true, false, 200, 200, true);
  assert(review.text.atEnd() && review.swipeAdvances());
  review.update(64, false, false, 0, 0, true);
  assert(!review.choosing);
  review.skipReading();
  assert(review.choosing);
  review.reread();
  assert(!review.choosing && !review.text.pixel());
  review.open("bash", "", "pwd", advance, 0);
  assert(!review.choosing && !review.text.scrollable() && review.swipeAdvances());
  review.skipReading();
  assert(review.choosing);
  review.reread();
  assert(!review.choosing && review.text.atEnd());
  // A preselected choice cannot convert the reading page into a confirmation.
  review.open("bash", "", "one\ntwo\nthree\nfour\nfive", advance, 0);
  assert(!review.choosing);
  settings::Keys keys;
  auto press = [&](uint32_t ms, bool b) {
    return keys.poll(ms, false, b, false, false, review.choosing);
  };
  using settings::Event;
  assert(press(0, false) == Event::None);
  for (int i = 1; i <= 10; ++i) assert(press(i*100, true) == Event::None);
  assert(press(1100, false) == Event::None && !review.choosing);
  assert(press(1200, true) == Event::None && press(1300, false) == Event::ClickB);
  // No dwell transition; only the explicit ClickB handling enters choices.
  assert(!review.choosing);
  review.skipReading();
  assert(review.choosing);
  for (int i = 25; i < 33; ++i) assert(press(i*100, true) == Event::None);
  assert(press(3300, true) == Event::Confirm);
  for (const auto& bad : {args + "x", std::string("a\u202eb"), std::string("\xc0\x80"),
                          std::string("   "), std::string("a\0b", 3)}) {
    longApp["args"] = bad;
    assert(model.snapshot(longFrame.as<JsonObjectConst>(), fits, advance));
    assert(!model.tasks[1].card.valid() && model.tasks[1].card.block == Card::Block::Invalid);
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
    const auto& questionCard = model.tasks[2].card;
    if (i == 1 || i == 3 || i == 11) assert(!questionCard.valid());
    else if (i < 7) assert(questionCard.valid() && !questionCard.items[0].quick);
    if (i == 9) assert(model.tasks[1].card.valid());
    else if (i >= 7 && i <= 11) assert(!model.tasks[1].card.valid());
    if (i == 10 || i == 11) assert(model.tasks[1].card.block == Card::Block::Ambiguous);
    if (i == 15) assert(!model.tasks[1].card.valid());
    else if (i >= 12) assert(questionCard.valid() && !question.sameAction(model.tasks[2]));
  }
  for (auto invalid : {R"({"tasks":[]})", R"({"rev":-1,"tasks":[]})", R"({"rev":1,"tasks":{}})",
                       R"({"rev":1,"tasks":[{"id":"s","state":"done"}]})",
                       R"({"rev":1,"tasks":[{"id":"bad id","turn":"1","state":"done"}]})",
                       R"({"rev":1,"tasks":[{"id":"s","turn":"1","state":"done"},{"id":"s","turn":"2","state":"done"}]})"}) {
    assert(!model.snapshot(parse(invalid).as<JsonObjectConst>(), fits, advance));
  }
  assert(model.snapshot(empty.as<JsonObjectConst>(), fits, advance) && model.find("s0") == -1);
}
