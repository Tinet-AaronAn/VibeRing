#pragma once

#include <ArduinoJson.h>
#include <array>
#include <cstring>
#include <deque>
#include <string>
#include <vector>
#include "approval.h"
#include "companion_wire.h"
#include "daily.h"
#include "questions.h"

// The wire model is independent of the LCD, Arduino String and the network task.
namespace companion {
constexpr int pageSize = 5;
constexpr uint32_t firstClock = 1704067200;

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
  bool approval = false, answer = false, dictation = false, dailyStats = false;
  int taskLimit = legacyTasks;

  bool sameGrant(const Caps& other) const {
    return status == other.status && preview == other.preview && prompt == other.prompt &&
           pcm == other.pcm && approval == other.approval && answer == other.answer &&
           dictation == other.dictation;
  }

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
      else if (cap == "dictation") dictation = true;
    }
    // Only an explicit integer echo opts this connection into the larger feed.
    if (root["taskLimit"].is<int>() && root["taskLimit"].as<int>() == maxTasks)
      taskLimit = maxTasks;
    dailyStats = root["dailyStats"].is<bool>() && root["dailyStats"].as<bool>();
    if (dictation && !pcm) dictation = false;
    return status && (!pcm || prompt);
  }
};

inline bool dailyAck(daily::Summary& summary, JsonObjectConst root, uint32_t now) {
  if (summary.state != daily::State::Loading || field(root["id"]) != summary.id) return false;
  const auto code = field(root["code"]);
  if (code == "forbidden" || code == "unsupported") {
    summary.state = daily::State::Denied;
  } else if (code == "not_ready") {
    summary.state = daily::State::NotReady;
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
  std::string request, heading, body, extra;
  std::array<std::string, 2> labels;
  questions::Items items;
  bool approval = false, continued = false;
  bool valid() const {
    return block == Block::None && !request.empty() && (approval || !items.empty());
  }

  bool operator==(const Card& other) const {
    return block == other.block && request == other.request && items == other.items &&
        approval == other.approval && continued == other.continued &&
        heading == other.heading && body == other.body && extra == other.extra &&
        labels == other.labels;
  }
};

struct Task {
  std::string id, turn, state, title, reply;
  std::string previousReply, fallback;
  std::vector<std::string> activity;
  Card card;
  uint64_t endedAt = 0;  // Unix milliseconds. Zero means an older feed without a timestamp.

  const std::string& label() const { return fallback.empty() ? title : fallback; }
  bool terminal() const {
    return state == "done" || state == "error" || state == "idle" || state == "stopped";
  }
  // Keep an old preview separate from the wire reply: it cannot cause a
  // new-reply alert or become part of an answer. Never bridge a disconnect.
  void inheritPreview(const Task& prior) {
    if (id != prior.id || !reply.empty() || !previousReply.empty()) return;
    if (turn != prior.turn && !prior.reply.empty()) previousReply = prior.reply;
    else previousReply = prior.previousReply;
  }

  bool waiting() const { return state == "waiting"; }
  // Pending cards have their own notifications. Tool activity is not a message.
  bool wakesForUpdate(const Task& prior, bool all) const {
    return !waiting() && ((!reply.empty() && prior.reply != reply) || (all && prior.state != state));
  }
  bool voice(const Caps& caps) const {
    return caps.prompt && caps.pcm && (state == "running" || state == "idle" ||
                                      state == "error" || state == "done");
  }
  bool sameTurn(const Task& other) const { return id == other.id && turn == other.turn; }
  // All three identifiers exclude ':'. Recheck the destination at serialization
  // even if two sessions happen to offer exactly the same labels.
  std::string answerKey() const { return id + ":" + turn + ":" + card.request; }
  bool sameAction(const Task& other) const {
    return sameTurn(other) && waiting() && other.waiting() && title == other.title && card == other.card;
  }
};

// The v1 feed does not include the user's prompt. Only use pre-approved
// topic labels, never copy an activity, reply or filesystem path to flash.
inline std::string fallbackName(const Task& t, const std::string& project) {
  if (!t.title.empty() && t.title != "未命名会话" && t.title != "Untitled") return {};
  static const struct { const char* topic; const char* words; } rules[] = {
    {"语音回复", "语音|转写|录音|dictation|voice input"},
    {"任务详情", "任务详情|活动记录|上下滚动"}, {"任务简称", "任务名|任务标题|会话标题|任务简称"},
    {"任务翻页", "翻页|分页|pagination"}, {"任务状态", "任务状态|任务保留|已停止的任务"},
    {"自动熄屏", "息屏|熄屏|亮屏|屏幕休眠|screen timeout"}, {"电源按键", "关机|电源键|开机键|power button"},
    {"电量显示", "电量|电池|充电|battery"}, {"无线连接", "wifi|wi-fi|无线网|热点|断网|网络重连"},
    {"授权确认", "授权|审批|approval"}, {"版本管理", "版本号|升级版本|version bump"},
    {"固件更新", "固件|烧录|刷机|firmware"}, {"界面布局", "布局|界面|排版|layout|css"},
    {"登录认证", "登录|登陆|认证|login|sign in|oauth"}, {"数据导出", "导出|export"},
    {"数据导入", "导入|import data"}, {"数据分析", "数据分析|统计|报表|图表|analytics"},
    {"数据库", "数据库|sql|database"}, {"接口开发", "接口|api |endpoint"},
    {"代码审查", "代码审查|代码评审|review"}, {"性能优化", "性能|提速|优化|performance"},
    {"代码重构", "重构|refactor"}, {"故障排查", "报错|故障|排查|闪退|debug|crash"},
    {"问题修复", "修复|修好|bug|fix "}, {"文档更新", "文档|说明书|readme|documentation"},
    {"测试验证", "测试|回归|验证|pytest|unit test"}
  };
  for (auto it = t.activity.rbegin(); it != t.activity.rend(); ++it) {
    auto text = *it;
    for (char& c : text) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    for (const auto& rule : rules) {
      const char* word = rule.words;
      while (*word) {
        const size_t n = strcspn(word, "|");
        if (text.find(word, 0, n) != std::string::npos) return rule.topic;
        word += n;
        if (*word) ++word;
      }
    }
  }
  if (!project.empty() && project.find_first_of("/\\\r\n") == std::string::npos)
    return project == "m5stack" ? "VibeRing" : project;
  return "会话";
}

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

using Fits = bool (*)(const std::string&, int);
inline bool readableField(JsonVariantConst value, std::string& out, size_t limit,
                          approval::Advance advance, bool optional = false) {
  const JsonString s = value.as<JsonString>();
  if (!s) return false;
  if (!s.size()) return optional;
  out = field(value, 3 * limit);
  return approval::layout(out, limit, advance);
}

inline bool parseItem(JsonObjectConst obj, Fits fits, approval::Advance advance, questions::Item& q) {
  const auto multi = obj["multiSelect"];
  if (!obj || (!multi.isNull() && !multi.is<bool>())) return false;
  q.multi = multi.as<bool>();
  if (!readableField(obj["id"], q.id, 128, [](uint16_t) { return 1; }) ||
      !readableField(obj["question"], q.prompt, 1024, advance) ||
      (!obj["header"].isNull() && !readableField(obj["header"], q.header, 128, advance, true)) ||
      (!obj["detail"].isNull() && !readableField(obj["detail"], q.detail, 2048, advance, true)))
    return false;
  const auto options = obj["options"].as<JsonArrayConst>();
  if ((!obj["options"].isNull() && !options) || options.size() > 12) return false;
  q.longPrompt = !fits(q.prompt, 232) ||
                 (!q.header.empty() && (q.multi || options.size() > 3 || !fits(q.header, 232))) ||
                 !q.detail.empty();
  q.quick = !q.multi && !q.longPrompt && options.size() >= 2 && options.size() <= 3;
  q.options.reserve(options.size());
  for (JsonObjectConst o : options) {
    questions::Option option;
    if (!readableField(o["label"], option.label, 256, advance) ||
        (!o["description"].isNull() &&
         !readableField(o["description"], option.description, 512, advance, true))) return false;
    for (const auto& other : q.options) if (option.label == other.label) return false;
    option.expand = !fits(option.label, 234) ||
        (!option.description.empty() && !fits(option.description, 234));
    if (option.expand) q.quick = false;
    q.options.push_back(std::move(option));
  }
  return true;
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
    if (!readableField(req["tool"], c.heading, approval::toolLimit, advance) ||
        !readableField(req["reason"], c.body, approval::reasonLimit, advance, true) ||
        !readableField(req["args"], c.extra, approval::argsLimit, advance, true) ||
        (c.body.empty() && c.extra.empty())) return;
    c.block = Card::Block::None;
    c.labels[0] = "仅允许本次";
    c.labels[1] = "拒绝";
    return;
  }
  const auto items = req["items"].as<JsonArrayConst>();
  if (!items.size() || items.size() > 8 || measureJson(items) > 8192 ||
      !req["continued"].is<bool>()) return;
  c.continued = req["continued"].as<bool>();
  c.items.reserve(items.size());
  for (JsonObjectConst item : items) {
    questions::Item q;
    if (!parseItem(item, fits, advance, q)) return;
    for (const auto& other : c.items) if (other.id == q.id) return;
    if (items.size() > 1) q.quick = false;
    c.items.push_back(std::move(q));
  }
  c.block = Card::Block::None;
}

struct Projection {
  Caps caps;
  std::vector<Task> tasks;
  std::vector<std::string> archived;
  uint64_t rev = 0;
  bool synced = false;
  uint32_t photoRev = 0;  // CRC32 of the owner photo, when the workbench has one.
  std::string activeTask, activeTurn;
  bool activePresent = false, activeWritable = false;

  int pages() const { return (int(tasks.size()) + pageSize - 1) / pageSize; }
  int find(const std::string& id) const {
    for (size_t i = 0; i < tasks.size(); ++i) if (tasks[i].id == id) return int(i);
    return -1;
  }
  bool welcome(JsonObjectConst root) {
    *this = {};
    if (!caps.negotiate(root)) {
      caps = {};
      return false;
    }
    if (root["photoRev"].is<uint32_t>()) photoRev = root["photoRev"].as<uint32_t>();
    return true;
  }

  // Parse into a candidate so malformed or partial frames can never expose a
  // mixture of two revisions. The UI reconciles selection before swapping.
  bool snapshot(JsonObjectConst root, Fits fits, approval::Advance advance) {
    const auto list = root["tasks"].as<JsonArrayConst>();
    if (!caps.status || !root["rev"].is<uint64_t>() || !list ||
        list.size() > size_t(caps.taskLimit) || list.size() > maxTasks) return false;
    rev = root["rev"].as<uint64_t>();
    tasks.clear();
    tasks.reserve(list.size());
    archived.clear();
    activeTask.clear();
    activeTurn.clear();
    activePresent = activeWritable = false;
    if (!root["archived"].isNull()) {
      const auto list = root["archived"].as<JsonArrayConst>();
      if (!list || list.size() > size_t(maxArchived)) return false;
      archived.reserve(list.size());
      for (JsonVariantConst value : list) {
        const auto id = field(value);
        if (!identifier(id)) return false;
        for (const auto& other : archived) if (other == id) return false;
        archived.push_back(id);
      }
    }
    for (JsonObjectConst obj : list) {
      const auto id = field(obj["id"]);
      if (!identifier(id) || find(id) != -1) return false;
      tasks.emplace_back();
      Task& t = tasks.back();
      t.id = id;
      t.turn = field(obj["turn"]);
      t.state = field(obj["state"]);
      if (!identifier(t.turn) || t.state.empty()) return false;
      if (t.terminal() && !obj["endedAt"].isUnbound()) {
        if (!obj["endedAt"].is<uint64_t>()) return false;
        t.endedAt = obj["endedAt"].as<uint64_t>();
        if (t.endedAt < uint64_t(firstClock) * 1000 || t.endedAt > uint64_t(UINT32_MAX) * 1000)
          return false;
      }
      if (caps.preview) {
        t.title = field(obj["title"], 64 * 3);
        t.reply = field(obj["reply"], 180 * 3);
        if (obj["previous"].is<bool>() && obj["previous"].as<bool>())
          t.previousReply.swap(t.reply);
        const auto activity = obj["activity"].as<JsonArrayConst>();
        if (activity.size() <= 5) {
          for (JsonVariantConst a : activity) {
            auto text = field(a, 48 * 3);
            if (!text.empty()) t.activity.push_back(std::move(text));
          }
        }
        t.fallback = fallbackName(t, field(obj["project"], 32 * 3));
      }
      if (!t.waiting()) continue;
      parseCard(obj, caps, fits, advance, t.card);
      if (t.card.request.empty()) continue;
      for (Task& other : tasks) {
        if (&other != &t && t.card.request == other.card.request) {
          other.card.block = t.card.block = Card::Block::Ambiguous;
        }
      }
    }
    if (caps.dictation && !root["active"].isNull()) {
      const auto active = root["active"].as<JsonObjectConst>();
      const auto task = field(active["task"]);
      const auto turn = field(active["turn"]);
      const auto writable = active["writable"];
      if (active && identifier(task) && identifier(turn) && writable.is<bool>() &&
          find(task) != -1) {
        activeTask = task;
        activeTurn = turn;
        activeWritable = writable.as<bool>();
        activePresent = true;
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
                     const char* command, int pick, const questions::Form* form = nullptr) {
  const Card& c = task.card;
  if (!task.waiting() || !caps.status || !c.valid() || !identifier(command) ||
      c.request == command) return false;
  if (c.approval) {
    if (!caps.approval || pick < 0 || pick > 1 || form) return false;
  } else if (!caps.answer || !form || form->target != task.answerKey() ||
             !form->canSubmit(c.items)) return false;
  doc["type"] = c.approval ? "approval" : "answer";
  doc["id"] = command;
  doc["task"] = task.id.c_str();
  doc["turn"] = task.turn.c_str();
  doc["request"] = c.request.c_str();
  if (c.approval) doc["decision"] = pick == 0 ? "allowed-once" : "rejected";
  else {
    auto answers = doc["answers"].to<JsonArray>();
    for (size_t i = 0; i < c.items.size(); ++i) {
      const auto& item = c.items[i];
      const auto& data = form->answers[i];
      auto answer = answers.add<JsonObject>();
      answer["id"] = item.id.c_str();
      auto selected = answer["selected"].to<JsonArray>();
      for (size_t j = 0; j < item.options.size(); ++j)
        if (data.selected(j)) selected.add(item.options[j].label.c_str());
      if (!data.custom.empty()) {
        if (!approval::layout(data.custom, 500, form->advance)) return false;
        answer["custom"] = data.custom.c_str();
      }
    }
  }
  return !doc.overflowed() && measureJson(doc) <= 32768;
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
