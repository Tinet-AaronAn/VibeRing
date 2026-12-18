#include "companion.h"
#include <cassert>

using namespace companion;

static bool fits(const std::string& text, int width) {
  return text.size() * 8 <= size_t(width) && text.find('\n') == std::string::npos;
}

static JsonDocument parse(const char* json) {
  JsonDocument doc;
  assert(!deserializeJson(doc, json));
  return doc;
}

int main() {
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
  assert(!model.snapshot(empty.as<JsonObjectConst>(), fits));
  for (auto json : {R"({"v":2,"caps":["status"]})", R"({"v":1,"caps":["preview"]})",
                    R"({"v":1,"caps":["status","pcm"]})", R"({"v":1,"caps":"status"})",
                    R"({"v":1,"caps":["status",42]})"}) {
    assert(!model.welcome(parse(json).as<JsonObjectConst>()));
    assert(!model.caps.status);
  }
  const auto minimal = parse(R"({"v":1,"caps":["status","future"]})");
  assert(model.welcome(minimal.as<JsonObjectConst>()));
  assert(!model.synced && !model.obsolete(empty.as<JsonObjectConst>()));
  assert(model.snapshot(empty.as<JsonObjectConst>(), fits));
  assert(model.synced && model.tasks.empty() && model.obsolete(empty.as<JsonObjectConst>()));
  auto frame = parse(R"({"rev":42,"tasks":[
    {"id":"s0","turn":"t-1","state":"running","title":"文档","activity":["a","b"],"reply":"done"},
    {"id":"s1","turn":"1","state":"waiting","approval":{"id":"app","tool":"bash","reason":"检查","args":"{\"command\":\"pwd\"}"}},
    {"id":"s2","turn":"2","state":"waiting","question":{"id":"q","continued":false,"items":[
      {"id":"format","header":"格式","question":"选哪种？","options":[{"label":"CSV","description":"表格"},{"label":"文本"}]}]}},
    {"id":"s3","turn":"3","state":"future"},{"id":"s4","turn":"4","state":"done"},
    {"id":"s5","turn":"5","state":"waiting"}]})");
  assert(model.snapshot(frame.as<JsonObjectConst>(), fits));
  assert(model.pages() == 2 && model.find("s5") == 5 && model.find("missing") == -1);
  assert(model.tasks[0].title.empty() && model.tasks[0].activity.empty() && model.tasks[0].reply.empty());
  assert(!model.tasks[0].voice(model.caps));
  assert(!model.tasks[1].card.count && !model.tasks[2].card.count);
  assert(model.obsolete(frame.as<JsonObjectConst>()) && model.obsolete(empty.as<JsonObjectConst>()));
  const auto full = parse(R"({"v":1,"caps":["status","preview","prompt","pcm","approval","answer"]})");
  assert(model.welcome(full.as<JsonObjectConst>()));
  assert(model.tasks.empty() && !model.synced && !model.obsolete(empty.as<JsonObjectConst>()));
  assert(model.snapshot(frame.as<JsonObjectConst>(), fits));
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
      case 9: app["args"] = "too long to show this argument safely on the display"; break;
      case 10: modified["tasks"][1]["question"].to<JsonObject>(); break;
      case 11: app["id"] = "q"; break;
      case 12: q["continued"] = true; q["id"] = "q2"; break;
      case 13: modified["tasks"][2]["turn"] = "3"; break;
      case 14: opts[0]["label"] = "XLS"; break;
      case 15: app.remove("args"); break;
    }
    assert(model.snapshot(modified.as<JsonObjectConst>(), fits));
    assert(model.tasks[0].title.empty());
    if (i < 7 || i == 11) assert(!model.tasks[2].card.count);
    if (i >= 7 && i <= 11) assert(!model.tasks[1].card.count);
    if (i == 15) assert(!model.tasks[1].card.count);
    else if (i >= 12) assert(model.tasks[2].card.count == 2 && !question.sameAction(model.tasks[2]));
  }
  for (auto invalid : {R"({"tasks":[]})", R"({"rev":-1,"tasks":[]})", R"({"rev":1,"tasks":{}})",
                       R"({"rev":1,"tasks":[{"id":"s","state":"done"}]})",
                       R"({"rev":1,"tasks":[{"id":"bad id","turn":"1","state":"done"}]})",
                       R"({"rev":1,"tasks":[{"id":"s","turn":"1","state":"done"},{"id":"s","turn":"2","state":"done"}]})"}) {
    assert(!model.snapshot(parse(invalid).as<JsonObjectConst>(), fits));
  }
  assert(model.snapshot(empty.as<JsonObjectConst>(), fits) && model.find("s0") == -1);
}
