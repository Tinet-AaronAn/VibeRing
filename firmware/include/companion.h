#pragma once

#include <ArduinoJson.h>
#include <array>
#include <cstring>
#include <deque>
#include <string>
#include <vector>
#include "approval.h"
#include "daily.h"

// The wire model is independent of the LCD, Arduino String and the network task.
namespace companion {
constexpr int pageSize = 5, maxTasks = 10;

inline std::string field(JsonVariantConst value, size_t limit = 64) {
  const JsonString s = value.as<JsonString>();
  if (!s || s.size() > limit || s.size() != strlen(s.c_str())) return {};
  return {s.c_str(), s.size()};
}

inline bool identifier(const std::string& s) {
  return !s.empty() && s.size() <= 64 &&
      s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") ==
          std::string::npos;
}

struct Caps {
  bool status = false, preview = false, prompt = false, pcm = false;
  bool approval = false, answer = false, dailyStats = false;

  bool negotiate(JsonObjectConst root) {
    *this = {};
    if (!root["v"].is<int>() || root["v"].as<int>() != 1) return false;
    const auto list = root["caps"].as<JsonArrayConst>();
    for (JsonVariantConst item : list) {
      const auto cap = field(item);
      if (cap.empty()) return false;
      if (cap == "status") status = true;
      else if (cap == "preview") preview = true;
      else if (cap == "prompt") prompt = true;
      else if (cap == "pcm") pcm = true;
      else if (cap == "approval") approval = true;
      else if (cap == "answer") answer = true;
    }
    // Optional server advertisement; legacy v1 hello and OAuth scopes stay unchanged.
    dailyStats = root["dailyStats"].is<bool>() && root["dailyStats"].as<bool>();
    return status && (!pcm || prompt);
  }
};

inline bool dailyAck(daily::Summary& summary, JsonObjectConst root, uint32_t now) {
  if (summary.state != daily::State::Loading || field(root["id"]) != summary.id) return false;
  const auto code = field(root["code"]);
  if (code == "forbidden" || code == "unsupported") {
    summary.state = daily::State::Denied;
  } else if (code == "ok" && field(root["date"]) == summary.date &&
             field(root["tz"]) == "Asia/Shanghai" &&
             root["activeTasks"].is<uint32_t>() && root["interactions"].is<uint32_t>() &&
             root["completedTasks"].is<uint32_t>() && root["interventions"].is<uint32_t>() &&
             root["totalTokens"].is<uint64_t>() &&
             root["completedTasks"].as<uint32_t>() <= root["activeTasks"].as<uint32_t>()) {
    summary.report = {root["activeTasks"].as<uint32_t>(), root["interactions"].as<uint32_t>(),
                      root["completedTasks"].as<uint32_t>(), root["interventions"].as<uint32_t>(),
                      root["totalTokens"].as<uint64_t>()};
    summary.state = daily::State::Ready;
  } else summary.fail(now);
  return true;
}

struct Card {
  enum class Block { None, Missing, Permission, Invalid, Ambiguous };
  Block block = Block::None;
  std::string request, item, heading, body, extra;
  std::array<std::string, 3> labels, descriptions;
  bool approval = false, continued = false;
  int count = 0; // Zero is read-only, including unsupported and ambiguous requests.

  bool operator==(const Card& other) const {
    return block == other.block && request == other.request && item == other.item && count == other.count &&
        approval == other.approval && continued == other.continued &&
        heading == other.heading && body == other.body && extra == other.extra &&
        labels == other.labels && descriptions == other.descriptions;
  }
};

struct Task {
  std::string id, turn, state, title, reply;
  std::vector<std::string> activity;
  Card card;

  bool waiting() const { return state == "waiting"; }
  bool voice(const Caps& caps) const {
    return caps.prompt && caps.pcm && (state == "running" || state == "idle" ||
                                      state == "error" || state == "done");
  }
  bool sameTurn(const Task& other) const { return id == other.id && turn == other.turn; }
  bool sameAction(const Task& other) const {
    return sameTurn(other) && waiting() && other.waiting() && title == other.title && card == other.card;
  }
};

// A first sighting (including reconnects and restored history) is a baseline,
// not a completion. Remember completed turns across status churn and reordering.
struct Completions {
  std::deque<std::string> seen;
  bool observe(const Task* prior, const Task& next) {
    if (next.state != "done" ||
        (prior && prior->sameTurn(next) && prior->state == "done")) return false;
    const auto key = next.id + ":" + next.turn;
    for (const auto& id : seen) if (key == id) return false;
    seen.push_back(key);
    if (seen.size() > 64) seen.pop_front();
    return prior != nullptr;
  }
};

// Ordinary questions still have a single fixed screen.
using Fits = bool (*)(const std::string&, int);
inline bool line(JsonVariantConst value, std::string& out, int width, Fits fits,
                 bool optional = false) {
  if (value.isNull()) return optional;
  const JsonString s = value.as<JsonString>();
  if (!s) return false;
  out = field(value, 128);
  return out.empty() ? optional && !s.size() : fits(out, width);
}

inline bool approvalField(JsonVariantConst value, std::string& out, size_t limit,
                          approval::Advance advance, bool optional = false) {
  const JsonString s = value.as<JsonString>();
  if (!s) return false;
  if (!s.size()) return optional;
  out = field(value, 3 * limit);
  return approval::layout(out, limit, advance);
}

inline void parseCard(JsonObjectConst obj, const Caps& caps, Fits fits,
                      approval::Advance advance, Card& c) {
  const bool tool = !obj["approval"].isNull();
  const bool question = !obj["question"].isNull();
  if (tool == question) {
    c.block = tool ? Card::Block::Ambiguous : Card::Block::Missing;
    return;
  }
  c.approval = tool;
  if (!(tool ? caps.approval : caps.answer)) {
    c.block = Card::Block::Permission;
    return;
  }
  c.block = Card::Block::Invalid;
  const auto req = obj[tool ? "approval" : "question"].as<JsonObjectConst>();
  c.request = field(req["id"]);
  if (!identifier(c.request)) {
    c.request.clear();
    return;
  }
  if (tool) {
    if (!approvalField(req["tool"], c.heading, approval::toolLimit, advance) ||
        !approvalField(req["reason"], c.body, approval::reasonLimit, advance, true) ||
        !approvalField(req["args"], c.extra, approval::argsLimit, advance, true) ||
        (c.body.empty() && c.extra.empty())) return;
    c.block = Card::Block::None;
    c.labels[0] = "仅允许本次";
    c.labels[1] = "拒绝";
    c.count = 2;
    return;
  }
  const auto items = req["items"].as<JsonArrayConst>();
  if (items.size() != 1 || measureJson(items) > 8192 || !req["continued"].is<bool>()) return;
  const auto q = items[0].as<JsonObjectConst>();
  const auto options = q["options"].as<JsonArrayConst>();
  c.item = field(q["id"], 128);
  c.continued = req["continued"].as<bool>();
  if (c.item.empty() || options.size() < 2 || options.size() > 3 ||
      (!q["multiSelect"].isNull() && (!q["multiSelect"].is<bool>() || q["multiSelect"].as<bool>())) ||
      !line(q["header"], c.heading, 220, fits, true) ||
      !line(q["question"], c.body, 292, fits) ||
      !line(q["detail"], c.extra, 292, fits, true) ||
      (options.size() == 3 && !c.extra.empty())) return;
  int i = 0;
  for (JsonObjectConst option : options) {
    if (!line(option["label"], c.labels[i], 240, fits) ||
        !line(option["description"], c.descriptions[i], 240, fits, true)) return;
    for (int j = 0; j < i; ++j) if (c.labels[j] == c.labels[i]) return;
    ++i;
  }
  c.block = Card::Block::None;
  c.count = i;
}

struct Projection {
  Caps caps;
  std::vector<Task> tasks;
  uint64_t rev = 0;
  bool synced = false;

  int pages() const { return (int(tasks.size()) + pageSize - 1) / pageSize; }
  int find(const std::string& id) const {
    for (size_t i = 0; i < tasks.size(); ++i) if (tasks[i].id == id) return int(i);
    return -1;
  }
  bool welcome(JsonObjectConst root) {
    *this = {};
    if (caps.negotiate(root)) return true;
    caps = {};
    return false;
  }

  // Parse into a candidate so malformed or partial frames can never expose a
  // mixture of two revisions. The UI reconciles selection before swapping.
  bool snapshot(JsonObjectConst root, Fits fits, approval::Advance advance) {
    const auto list = root["tasks"].as<JsonArrayConst>();
    if (!caps.status || !root["rev"].is<uint64_t>() || !list || list.size() > maxTasks) return false;
    rev = root["rev"].as<uint64_t>();
    tasks.clear();
    tasks.reserve(list.size());
    for (JsonObjectConst obj : list) {
      const auto id = field(obj["id"]);
      if (!identifier(id) || find(id) != -1) return false;
      tasks.emplace_back();
      Task& t = tasks.back();
      t.id = id;
      t.turn = field(obj["turn"]);
      t.state = field(obj["state"]);
      if (!identifier(t.turn) || t.state.empty()) return false;
      if (caps.preview) {
        t.title = field(obj["title"], 64 * 3);
        t.reply = field(obj["reply"], 180 * 3);
        const auto activity = obj["activity"].as<JsonArrayConst>();
        if (activity.size() <= 5) {
          for (JsonVariantConst a : activity) {
            auto text = field(a, 48 * 3);
            if (!text.empty()) t.activity.push_back(std::move(text));
          }
        }
      }
      if (!t.waiting()) continue;
      parseCard(obj, caps, fits, advance, t.card);
      if (t.card.request.empty()) continue;
      for (Task& other : tasks) {
        if (&other != &t && t.card.request == other.card.request) {
          other.card.count = t.card.count = 0;
          other.card.block = t.card.block = Card::Block::Ambiguous;
        }
      }
    }
    synced = true;
    return true;
  }
  bool obsolete(JsonObjectConst root) const {
    return synced && root["rev"].is<uint64_t>() && root["rev"].as<uint64_t>() <= rev;
  }
};

inline bool decision(JsonDocument& doc, const Task& task, const Caps& caps,
                     const char* command, int pick) {
  const Card& c = task.card;
  if (!task.waiting() || !caps.status || !(c.approval ? caps.approval : caps.answer) ||
      pick < 0 || pick >= c.count || !identifier(command) || c.request == command) return false;
  doc["type"] = c.approval ? "approval" : "answer";
  doc["id"] = command;
  doc["task"] = task.id.c_str();
  doc["turn"] = task.turn.c_str();
  doc["request"] = c.request.c_str();
  if (c.approval) doc["decision"] = pick == 0 ? "allowed-once" : "rejected";
  else {
    auto answer = doc["answers"].to<JsonArray>().add<JsonObject>();
    answer["id"] = c.item.c_str();
    answer["selected"].to<JsonArray>().add(c.labels[pick].c_str());
  }
  return !doc.overflowed();
}

// Retain only the command identity. After a timeout the only possible outbound
// frame is a single result query; no approval or answer payload can be replayed.
struct Receipt {
  enum Action { Wait, Query, Uncertain };
  std::string id;
  uint32_t since = 0;
  bool approval = false, queried = false;

  bool pending() const { return !id.empty(); }
  bool matches(const std::string& key) const { return pending() && id == key; }
  void start(const char* command, bool isApproval, uint32_t now) {
    id = command;
    approval = isApproval;
    queried = false;
    since = now;
  }
  Action poll(uint32_t now) {
    if (!pending() || now - since < 4000) return Wait;
    if (queried) return Uncertain;
    queried = true;
    since = now;
    return Query;
  }
};
}  // namespace companion
