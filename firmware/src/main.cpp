#include <Arduino.h>
#include <ArduinoJson.h>
#include <M5Unified.h>
#include <Preferences.h>
#include <array>
#include <climits>
#include <cstdio>
#include <set>
#include <vector>
#include "motion.h"
#include "dictation.h"
#include "settings.h"
#include "transport.h"
#include "dial.h"

extern const uint8_t captionData[] asm("_binary_assets_caption_vlw_start");
extern const uint8_t bodyData[] asm("_binary_assets_body_vlw_start");
extern const uint8_t titleData[] asm("_binary_assets_title_vlw_start");

namespace {
constexpr int pageSize = motion::count;
constexpr uint32_t ackMs = 8000;
using dial::cyan;
using dial::white;
using dial::muted;
using dial::panel;
using dial::orange;
using dial::blue;
using dial::green;
using dial::red;
using settings::VoiceMode;
dial::Face face;
constexpr int labelX[] = {0, 130, 82, -82, -130};
constexpr int labelY[] = {-144, -43, 112, 112, -43};
const auto& small = fonts::efontCN_16;
const auto& large = fonts::efontCN_24;
auto& lcd = M5.Display;
M5Canvas frame;
lgfx::LGFXBase* surface = &lcd;
motion::Focus arcFocus;
uint32_t launchAt;
bool buffered = false, launching = true;

settings::Keys keys;
settings::Menu menu;
settings::Screen screen;
settings::PowerKey powerKey;
bool wakeForMessage = false, powerKeyEnabled = false, powerPressed = false;
settings::Messages messages;
settings::Pulse messagePulse, testPulse;
uint32_t messageWakes = 0, messageBuzzes = 0, motorErrors = 0;
Preferences uiPrefs;
enum Option { Brightness, DimTime, ScreenOff, Animation, Vibration, Hidden, AllMessages, BuzzTime, Options };
constexpr const char* optionKeys[] = {"brightness", "dim", "off", "motion", "buzz", "private", "buzzAll", "buzzTime"};
constexpr uint8_t brightnessLevels[] = {72, 142, 220};
constexpr uint32_t dimTimes[] = {motion::idleMs, 30000, 60000};
uint8_t values[Options] = {1, 0, settings::defaultOffTime, 1, 1, 0, 1, settings::defaultBuzzTime};
int choices(int option) {
  if (option == ScreenOff) return settings::offChoices;
  if (option == BuzzTime) return settings::buzzChoices;
  return option <= DimTime ? 3 : 2;
}
uint32_t idleMs() { return dimTimes[values[DimTime]]; }
uint32_t offMs() { return settings::offTimes[values[ScreenOff]]; }

void loadOptions() {
  if (!uiPrefs.begin("watch-ui", false)) {
    values[Hidden] = 1;
    return;
  }
  for (int i = 0; i < Options; ++i) {
    if (!uiPrefs.isKey(optionKeys[i])) continue;
    const auto value = uiPrefs.getUChar(optionKeys[i], 255);
    if (value < choices(i)) values[i] = value;
    else if (i == Hidden) values[i] = 1;
  }
}

const char demoSnapshot[] = R"json({"type":"snapshot","demo":true,"tasks":[
  {"slot":1,"name":"登录页","status":"active","activity":"刚修改了登录表单","reply":"登录表单已更新。输入有误时，页面会在对应输入框下方显示具体原因。正在检查手机上的显示效果。"},
  {"slot":2,"name":"订单表","status":"waiting","activity":"Shell · web/ · 仅本次","request":{"id":"test","title":"npm test -- orders","options":["Run · 运行一次","Skip · 跳过"]}},
  {"slot":3,"name":"回归","status":"active","activity":"已发起单元测试"},
  {"slot":4,"name":"导出","status":"waiting","activity":"AskQuestion · 单选","request":{"id":"export","title":"默认导出什么格式？","options":["CSV 文件","Excel 文件"]}},
  {"slot":5,"name":"文档","status":"done","activity":"本轮结束","reply":"已更新使用说明，补充了配对步骤和常见问题。"}
]})json";

struct Task {
  String name, topic, ref, status, activity, id, title;
  dial::ReplyLines reply;
  bool previous = false;
  bool archived = false;
  VoiceMode voice = VoiceMode::None;
  String conversation;
  std::array<String, 3> options;
  int count = 0;
  bool request = false;
  bool approval = false;
  bool readable = false;
  uint32_t order = 0;

  bool sameCard(const Task& other) const {
    return ref == other.ref && topic == other.topic &&
           id == other.id && title == other.title && options == other.options &&
           count == other.count && name == other.name && activity == other.activity &&
           status == other.status && request == other.request && approval == other.approval &&
           readable == other.readable && archived == other.archived &&
           voice == other.voice && conversation == other.conversation;
  }

  bool pending() const { return request || status == "waiting"; }

  bool sameReminder(const Task& other, bool reconnect) const {
    if (!pending() || !other.pending()) return false;
    // A reconnect rotates the ticket. Activity text and slot can also change
    // without creating another request. Never use this match for approval.
    if (!id.isEmpty() && id == other.id) return true;
    return (reconnect || (id.isEmpty() && other.id.isEmpty())) &&
           name == other.name && title == other.title && options == other.options;
  }
};

std::array<Task, pageSize> tasks;
std::array<String, pageSize> homeNames;
int page = 1, pages = 1, otherPending = 0, pendingPage = 0;
dial::Battery battery{-1, false};
bool turning = false;
uint32_t turnAt = 0;
// Never evict an uncertain send to make room for a retry. The bridge also
// needs to consume IDs atomically (a reboot clears this in-memory history).
std::set<String> attempted;
String awaiting, notice;
uint32_t sentAt, noticeAt, sequence;
bool localDemo, demo, synced, detail;
bool voiceEnabled = false;
int historyOffset = 0;
uint32_t bottomAt = 0;
bool bottomPulse = false;
bool dirty = true;
int focus = 0, pick = -1, cx, cy;

bool available() {
  return synced && (localDemo || transportOnline());
}

bool selectable(const Task& t) {
  return t.readable && !attempted.count(t.id) && attempted.size() < 512;
}

bool ready() {
  return !screen.asleep && !menu.open && !values[Hidden] && available() && detail &&
         awaiting.isEmpty() && selectable(tasks[focus]);
}

bool historyOpen() {
  const auto& task = tasks[focus];
  return detail && !menu.open && !values[Hidden] && available() && !task.pending() &&
         awaiting.isEmpty() && !task.status.isEmpty();
}

bool canDictate() {
  const auto& task = tasks[focus];
  return voiceEnabled && !demo && historyOpen() && task.voice != VoiceMode::None &&
         task.ref.length() == 16;
}

int oldest() {
  int result = -1;
  for (int i = 0; i < pageSize; ++i) {
    if (selectable(tasks[i]) && (result < 0 || tasks[i].order < tasks[result].order))
      result = i;
  }
  return result;
}

int nextTask(int current) {
  for (int step = 1; step <= pageSize; ++step) {
    const int i = (current + step) % pageSize;
    if (!tasks[i].status.isEmpty()) return i;
  }
  return 0;
}

void moveTo(int slot, bool open) {
  dictation::cancel();
  historyOffset = 0;
  bottomPulse = false;
  focus = slot;
  detail = open;
  pick = -1;
  if (open && ready()) {
    const Task& t = tasks[slot];
    // Legacy demos have fixed option pairs but no type marker. Live
    // questions require explicit approval metadata from the adapter.
    pick = settings::approvalPick(demo || t.approval, t.count,
                                  t.options[0].c_str(), t.options[1].c_str());
  }
  // A background task change invalidates single-key gestures, not A+B.
  keys.changeView();
  dirty = true;
}

void showPage(int next) {
  if (pages <= 1 || turning || detail || menu.open) return;
  if (next < 1) next = pages;
  if (next > pages) next = 1;
  if (transportSend(String("{\"type\":\"page\",\"page\":") + next + "}")) {
    turning = true;
    turnAt = millis();
    keys.drain();
  }
}

void finish(const String& message) {
  awaiting = "";
  notice = message;
  noticeAt = millis();
  int next = oldest();
  moveTo(next < 0 ? focus : next, false);
}

void invalidate() {
  turning = false;
  synced = false;
  if (!menu.open) finish(awaiting.isEmpty() ? "" : "请核对电脑");
}

// USB pairing can change while the UI is running. Never carry a simulated
// selection into a live session, or retain the previous user's task text.
void updateMode() {
  const bool unpaired = !transportConfigured();
  if (localDemo == unpaired) return;
  localDemo = unpaired;
  tasks = {};
  page = pages = 1;
  otherPending = pendingPage = 0;
  turning = false;
  demo = synced = false;
  awaiting = notice = "";
  if (!menu.open) {
    moveTo(0, false);
  } else focus = 0;
  if (localDemo) onBridgeMessage(demoSnapshot);
}

// Check the actual glyph table as well as measured width. M5GFX draws
// placeholders for missing glyphs; measuring the string alone is unsafe.
bool fits(const String& s, const lgfx::IFont& font, int width) {
  if (s.isEmpty() || s.length() > 192 || s[0] == ' ' || s[s.length()-1] == ' ') return false;
  const uint8_t* p = reinterpret_cast<const uint8_t*>(s.c_str());
  while (*p) {
    uint32_t cp = *p++;
    if (cp >= 0x80) {
      if (cp < 0xc2 || cp >= 0xf0) return false;
      const bool three = cp >= 0xe0;
      cp &= three ? 0x0f : 0x1f;
      for (int n = three ? 2 : 1; n; --n) {
        if ((*p & 0xc0) != 0x80) return false;
        cp = (cp << 6) | (*p++ & 63);
      }
      if (three && cp < 0x800) return false;
    }
    lgfx::FontMetrics metric{};
    if (cp < 32 || (cp >= 127 && cp <= 160) || (cp >= 0x2000 && cp <= 0x200f) ||
        (cp >= 0x2028 && cp <= 0x202f) || (cp >= 0x2060 && cp <= 0x206f) ||
        (cp >= 0xd800 && cp <= 0xdfff) || cp == 0xfffd || cp == 0xfeff ||
        !font.updateFontMetric(&metric, cp) || metric.x_advance <= 0) return false;
  }
  return lcd.textWidth(s, &font) <= width;
}

String field(JsonVariantConst value) {
  const JsonString s = value.as<JsonString>();
  if (!s || s.size() > 192 || s.size() != strlen(s.c_str())) return "";
  String copy(s.c_str());
  return copy.length() == s.size() ? copy : String();
}

// Only display labels survive power loss. Never reconstruct an actionable
// Task from flash, or write replies, request IDs, options or voice state.
bool decodeHome(const String& data, std::array<String, pageSize>& names) {
  JsonDocument doc;
  if (data.isEmpty() || data.length() > 512 || deserializeJson(doc, data) ||
      !doc.is<JsonArray>() || doc.size() != pageSize || measureJson(doc) != data.length()) return false;
  for (int i = 0; i < pageSize; ++i) {
    if (!doc[i].is<const char*>()) return false;
    const String name = field(doc[i]);
    if (name.length() <= 32 && fits(name, small, 196)) names[i] = name;
  }
  return true;
}

void loadHome() {
  if (!transportConfigured()) return;
  if (values[Hidden]) transportSaveHome("");
  else decodeHome(transportHome(), homeNames);
}

void saveHome() {
  if (demo || localDemo || !synced || page != 1 || values[Hidden]) return;
  std::array<String, pageSize> names;
  for (int i = 0; i < pageSize; ++i) {
    const auto& t = tasks[i];
    const auto& name = t.topic.isEmpty() ? t.name : t.topic;
    if (name.length() <= 32 && fits(name, small, 196)) names[i] = name;
  }
  if (names == homeNames) return;
  JsonDocument doc;
  for (const auto& name : names) doc.add(name);
  String data;
  if (!doc.overflowed() && serializeJson(doc, data) == measureJson(doc) &&
      transportSaveHome(data)) homeNames = std::move(names);
}

void parseTask(JsonObjectConst obj, Task& t) {
  t.name = field(obj["name"]);
  if (t.name == "m5stack") t.name = deviceName;  // Older bridges send the directory name.
  t.topic = field(obj["topic"]);
  if (!fits(t.topic, small, 160)) t.topic = "";
  t.ref = field(obj["ref"]);
  const JsonString reply = obj["reply"].as<JsonString>();
  if (reply && reply.size() <= 720 && reply.size() == strlen(reply.c_str())) {
    t.reply = dial::wrapReply(reply.c_str());
    t.previous = obj["previous"] | false;
  }
  t.activity = field(obj["activity"]);
  t.status = field(obj["status"]);
  t.archived = obj["archived"] | false;
  t.conversation = field(obj["voiceChat"]);
  t.voice = settings::voiceMode(t.status.c_str(), t.archived,
      obj["voicePreview"].is<bool>() && obj["voicePreview"].as<bool>(),
      obj["voiceCopy"].is<bool>() && obj["voiceCopy"].as<bool>(), t.conversation.length() == 16);
  t.request = !obj["request"].isNull();
  if (!t.request) return;
  t.approval = obj["approval"].is<bool>() && obj["approval"].as<bool>();
  JsonObjectConst req = obj["request"];
  t.id = field(req["id"]);
  t.title = field(req["title"]);
  JsonArrayConst opts = req["options"];
  if (req.size() != 3 || opts.size() < 2 || opts.size() > 3 || t.id.isEmpty() ||
      lcd.width() < 466 || lcd.height() < 466 ||
      (t.status != "waiting" && t.status != "active") ||
      !fits(t.name, small, 112) || !fits(t.activity, small, 260) ||
      !fits(t.title, large, 304)) return;
  t.count = opts.size();
  for (int j = 0; j < t.count; ++j) {
    t.options[j] = field(opts[j]);
    if (!fits(t.options[j], large, 244)) return;
    for (int k = 0; k < j; ++k) if (t.options[j] == t.options[k]) return;
  }
  t.readable = true;
}

bool snapshot(JsonObjectConst root) {
  JsonArrayConst list = root["tasks"];
  if (!list || list.size() > pageSize || !root["demo"].is<bool>()) return false;
  const int nextPage = root["page"] | 1, total = root["pages"] | 1;
  const int other = root["otherPending"] | 0, pendingTarget = root["pendingPage"] | 0;
  if (nextPage < 1 || total < nextPage || total > INT_MAX/pageSize || other < 0 ||
      other > (total-1)*pageSize ||
      (other && (pendingTarget < 1 || pendingTarget > total || pendingTarget == nextPage)))
    return false;
  const bool nextDemo = root["demo"];
  const bool nextVoice = !nextDemo && root["voice"].is<bool>() && root["voice"].as<bool>();
  std::array<Task, pageSize> next;
  bool seen[pageSize] = {};
  const bool initial = !synced || demo != nextDemo;
  const bool newPage = page != nextPage;
  bool changed = initial || newPage || total != pages || other != otherPending || nextVoice != voiceEnabled;
  int previousCount = otherPending, nextCount = other;
  for (const Task& old : tasks) previousCount += old.pending();
  int newHere = 0;
  for (JsonObjectConst obj : list) {
    if (!obj["slot"].is<int>()) return false;
    const int slot = obj["slot"];
    if (slot < 1 || slot > pageSize || seen[slot-1]) return false;
    const int i = slot-1;
    seen[i] = true;
    Task& t = next[i];
    parseTask(obj, t);
    if (!t.id.isEmpty()) {
      for (const Task& s : next) if (&s != &t && s.id == t.id) return false;
    }
    if (t.pending()) {
      ++nextCount;
      bool known = false;
      for (const Task& old : tasks) {
        if (t.sameReminder(old, initial)) {
          known = true;
          t.order = old.order;
          break;
        }
      }
      if (!known) ++newHere;
      if (selectable(t) && !t.order) t.order = ++sequence;
    }
  }
  // Switching pages or closing a gap left by an expired task can bring
  // existing requests into view. Only notify for additional requests.
  const bool incoming = nextCount > previousCount ||
      (!newPage && newHere > 0 && newHere > otherPending - other);
  if (root["messageSeq"].is<uint32_t>()) {
    if (messages.receive(root["messageSeq"].as<uint32_t>(), initial, root["messageEpoch"] | 0u,
                         root["activitySeq"] | 0u, values[AllMessages]) && !nextDemo)
      wakeForMessage = true;
  } else {
    // Older bridges have no global counter. Match by turn, not slot or page.
    messages.synced = false;
    if (incoming) wakeForMessage = true;
    if (!initial && !newPage && !nextDemo) {
      for (const Task& t : next) {
        if (t.previous || t.ref.isEmpty() || t.reply.empty()) continue;
        for (const Task& old : tasks) {
          if (old.ref == t.ref && (old.previous || old.reply != t.reply)) wakeForMessage = true;
        }
      }
    }
  }
  const bool replaced = initial || newPage || !next[focus].sameCard(tasks[focus]);
  // A direct send may start a new turn before the button receipt arrives.
  // Only that receipt (never an unconfirmed draft) can survive a ref change.
  const bool receiving = dictation::directPending() && tasks[focus].voice == VoiceMode::Direct &&
      next[focus].voice == VoiceMode::Direct && tasks[focus].conversation == next[focus].conversation;
  const bool sameHistory = !initial && !newPage && detail && !tasks[focus].pending() &&
      !tasks[focus].ref.isEmpty() && (tasks[focus].ref == next[focus].ref || receiving);
  if (sameHistory && tasks[focus].reply != next[focus].reply) historyOffset = 0;
  // A held key or an existing draft must never switch from follow-up to copy.
  if (sameHistory && (tasks[focus].voice != next[focus].voice ||
      tasks[focus].conversation != next[focus].conversation)) {
    dictation::cancel();
    keys.drain();
  }
  for (int i = 0; i < pageSize; ++i)
    changed |= !next[i].sameCard(tasks[i]) || next[i].reply != tasks[i].reply ||
               next[i].previous != tasks[i].previous;
  tasks = std::move(next);
  page = nextPage;
  pages = total;
  otherPending = other;
  pendingPage = pendingTarget;
  if (initial || newPage || pages == 1) turning = false;
  demo = nextDemo;
  voiceEnabled = nextVoice;
  synced = true;
  saveHome();
  if (newPage && !detail) moveTo(0, false);
  if (!detail && tasks[focus].status.isEmpty() && list.size())
    moveTo(nextTask(focus), false);
  if (incoming && screen.asleep) {
    menu = {};
    moveTo(focus, false);
  }
  if (menu.open) return true;  // Do not interrupt an active settings session.
  dirty |= changed;
  const uint32_t now = millis();
  if (detail && sameHistory && tasks[focus].pending()) {
    // A fresh card takes over the detail page. Discard any held B/voice
    // gesture, so it cannot double as approval.
    moveTo(focus, true);
    keys.drain();
  } else if (replaced && detail && !sameHistory) {
    finish(awaiting.isEmpty() ? "任务已变更" : "请核对电脑");
  }
  if (!canDictate() && dictation::active()) {
    dictation::cancel();
    keys.drain();
  }
  if (!detail && (initial || ((incoming || replaced) && now - screen.activeAt > 6000))) {
    const int first = oldest();
    if (first >= 0) moveTo(first, false);
  }
  if (!detail && tasks[focus].status.isEmpty() && focus) moveTo(0, false);
  return true;
}

void submit() {
  const Task& t = tasks[focus];
  if (!ready() || pick < 0 || pick >= t.count) return;
  if (localDemo) {
    Task& item = tasks[focus];
    item.activity = String("已选择：") + t.options[pick];
    item.status = "active";
    item.readable = item.request = false;
    finish("模拟已选");
    return;
  }
  JsonDocument doc;
  doc["type"] = "choose";
  doc["id"] = t.id;
  doc["index"] = pick;
  String text;
  if (doc.overflowed() || serializeJson(doc, text) != measureJson(doc)) {
    finish("请用电脑");
    return;
  }
  awaiting = t.id;
  if (awaiting != t.id || !attempted.insert(t.id).second || !attempted.count(t.id)) {
    finish("请用电脑");
    return;
  }
  keys.drain();
  sentAt = millis();
  dirty = true;
  if (!transportSend(text)) finish("请核对电脑");
}

struct State { const char* label; uint16_t color; };
State state(const Task& t) {
  if (!available()) return {"未同步", dial::vacant};
  if (!awaiting.isEmpty() && t.id == awaiting) return {"核验中", orange};
  if (attempted.count(t.id)) return {"待核对", muted};
  if (selectable(t)) return values[Hidden] ? State{"看电脑", muted} : State{"等你", orange};
  if (t.archived) return {"旧记录", muted};
  if (t.status == "error") return {"出错", red};
  if (t.status == "done") return {"已结束", green};
  if (t.request || t.status == "waiting") return {"看电脑", muted};
  if (t.status == "active") return {"进行中", blue};
  if (t.status == "idle") return {"已停止", muted};
  return t.status.isEmpty() ? State{"空位", dial::vacant} : State{"未知", muted};
}

void label(const String& s, int x, int y, uint16_t color, const lgfx::IFont& font = small) {
  const int width = lcd.textWidth(s, &font);
  face.text(s.c_str(), x, y, color, width+6, &font == &large ? 24 : 17);
}

String number(int i) {
  char text[12];
  snprintf(text, sizeof(text), "%02d", i + 1);
  return text;
}

uint16_t focusColor() {
  const auto color = state(tasks[focus]).color;
  return color == dial::vacant ? muted : color;
}

const char* activityHint(const Task& task) {
  if (task.pending()) return "待办";
  if (task.archived) return "历史";
  if (task.status == "done") return "结束";
  if (task.status == "error") return "出错";
  if (task.status == "idle") return "停止";
  if (task.activity == "已提交") return "提交";
  if (task.activity == "终端请求") return "终端";
  if (task.activity == "读取文件") return "读取";
  if (task.activity == "编辑文件" || task.activity == "已改文件") return "编辑";
  if (task.activity == "搜索") return "搜索";
  if (task.activity == "工具失败") return "失败";
  if (task.activity == "工具返回") return "返回";
  return "运行";
}

void overview() {
  dial::Slot ring[pageSize];
  const bool online = available();
  int pending = online && !values[Hidden] ? otherPending : 0;
  for (int i = 0; i < pageSize; ++i) {
    const auto& task = tasks[i];
    if (!online && !values[Hidden] && !homeNames[i].isEmpty()) {
      ring[i] = {homeNames[i].c_str(), "未同步", muted, "离线"};
      continue;
    }
    pending += online && !values[Hidden] && selectable(task);
    const auto st = state(task);
    const bool visible = online && !values[Hidden];
    const auto& name = task.topic.isEmpty() ? task.name : task.topic;
    const char* shown = visible && fits(name, small, 196) ? name.c_str() : nullptr;
    ring[i] = {shown, st.label, st.color,
               shown && task.topic.isEmpty() && !demo ? activityHint(task) : nullptr};
  }
  const auto& task = tasks[focus];
  const char* title = deviceName;
  const char* status = ring[focus].status;
  const char* subtitle = nullptr;
  if (!online) {
    status = transportOnline() ? "同步中" : "已断开";
    subtitle = "长按 A+B 设置";
  } else if (task.status.isEmpty()) {
    status = "等待新任务";
  } else if (values[Hidden]) {
    title = "隐私模式";
  } else {
    title = ring[focus].name ? ring[focus].name : "任务";
    if (!notice.isEmpty()) status = notice.c_str();
    else if (localDemo && !pending) subtitle = "长按 A 重置";
    else if (!pending && !task.topic.isEmpty() && fits(task.name, small, 116)) subtitle = task.name.c_str();
    else if (!pending && fits(task.activity, small, 116)) subtitle = task.activity.c_str();
  }
  const char* link = !online ? "离线" : demo ? "DEMO" : transportViaRelay() ? "中继" : "局域网";
  face.overview(ring, focus, title, status, link, pending, focusColor(), battery,
                online ? page-1 : 0, online ? pages : 1);
  if (subtitle) face.text(subtitle, 0, 89, muted, 116, 17);
}

void details() {
  const auto& task = tasks[focus];
  const int index = (page-1)*pageSize + focus;
  const auto st = state(task);
  String prefix = demo ? "DEMO " : "";
  const char* name = !values[Hidden] && fits(task.name, small, 180) ? task.name.c_str() : "任务";
  if (historyOpen()) {
    const String title = number(index) + " " + (task.topic.isEmpty() ? name : task.topic.c_str());
    if (dictation::active()) {
      dictation::draw(face, title.c_str());
      return;
    }
    const String status = task.topic.isEmpty() ? String(st.label) : String(name) + " · " + st.label;
    String hint = task.previous ? "此前回复" : task.reply.empty() ? "" : "最新回复";
    if (settings::atBottom(historyOffset, task.reply.size())) hint += " · 已到底";
    else if (task.reply.size() > settings::historyRows) hint += " · B 滚动";
    if (task.archived) hint = canDictate() ? "按住 B 说话 · 仅转写" : "旧记录未关联会话";
    else if (canDictate()) hint += hint.isEmpty() ? "按住 B 说话" : " · 按住 B 说话";
    face.history(title.c_str(), status.c_str(), st.color, task.reply, historyOffset, hint.c_str(),
                 task.archived ? "请在原会话发一条消息" :
                 task.status == "active" ? "等待电脑回复" : "暂无回复，请查看电脑");
  } else if (ready()) {
    const String title = prefix + number(index) + " " + name;
    face.text(title.c_str(), 0, -163, st.color, 148);
    face.text(task.activity.c_str(), 0, -132, muted, 260, 17);
    face.text(task.title.c_str(), 0, -102, white, 304);
    for (int i = 0; i < task.count; ++i) {
      face.choice(dial::option(task.count, i), task.options[i].c_str(), i == pick);
    }
    if (task.count == 3) {
      if (pick < 0) label("A 切换", 72, 145, white, large);
      else {
        label("按住 B", 72, 132, orange, large);
        label("确认", 72, 158, orange, large);
      }
    } else {
      face.text(pick < 0 ? "A 切换选项" : "按住 B 0.8秒确认", 0, 84, pick < 0 ? muted : orange, 270, 17);
    }
    face.backButton(dial::back(task.count));
  } else {
    const char* activity = nullptr;
    if (!awaiting.isEmpty()) activity = "等待回执，请勿重发";
    else if (values[Hidden]) activity = "内容已隐藏，请在电脑处理";
    else if (task.request || task.status == "waiting") activity = "请在电脑上核对处理";
    else if (!task.activity.isEmpty())
      activity = fits(task.activity, small, 332) ? task.activity.c_str() : "请在电脑查看完整内容";
    face.detail(index, demo, {name, st.label, focusColor(), nullptr}, activity, !awaiting.isEmpty());
  }
}

void bead(float angle, int radius, int size, uint16_t color) {
  const float rad = angle * DEG_TO_RAD;
  surface->fillCircle(cx+lroundf(radius*cosf(rad)), cy+lroundf(radius*sinf(rad)), size, color);
}

// A tapered streak with a bright leading point. Clip the trail to its own task.
void comet(float start, float head, uint16_t color) {
  for (int j = 5; j >= 0; --j) {
    const float end = head - j * 3.f;
    if (end <= start) continue;
    const float begin = end - 3.f;
    surface->fillArc(cx, cy, 218-j/2, 212+j/2, begin < start ? start : begin, end,
                     motion::blend(color, white, 210 - j*36));
  }
  bead(head, 215, 4, white);
}

void orbit(uint32_t now, bool animate) {
  const bool scanning = !available() || !awaiting.isEmpty();
  for (int i = 0; i < pageSize; ++i) {
    const float reveal = launching ? motion::reveal(i, now-launchAt) : 1.f;
    if (reveal <= 0.f) continue;
    const float start = i*72 - 122;
    const float end = start + 64.f*reveal;
    const float weight = animate ? arcFocus.weight(i, now) : float(i == focus);
    const uint16_t base = state(tasks[i]).color;
    int level = detail && i != focus ? 80 : 210 + int(weight*45);
    const bool live = animate && !scanning && !keys.confirming() && (!detail || i == focus);
    if (live && base == orange) {
      const float wave = cosf((now % 1800) * (2.f*PI/1800));
      level = 185 + int(65.f*wave);
    }
    const uint16_t tint = motion::blend(0, base, level);
    face.track(i, base, base == dial::vacant ? 0.f : weight, reveal, level);
    if (launching && reveal < 1.f) {
      comet(start, end, tint);
    } else if (live && base == blue) {
      const float u = ((now + i*377) % 1860) / 1860.f;
      if (u < .86f) comet(start, start + 64.f*u/.86f, tint);
    }
  }
  if (animate && scanning && !launching) {
    const float head = -90.f + 360.f*(now % 2400)/2400.f;
    comet(head-18, head, awaiting.isEmpty() ? muted : orange);
  }
}

constexpr const char* sections[] = {"连接", "显示", "提醒", "隐私", "诊断"};
constexpr const char* options[] = {"亮度", "闲置降亮", "自动熄屏", "动效", "震动总开关", "隐藏任务内容",
                                   "所有消息", "震动时长"};
const char* menuError = nullptr;

const char* linkState() {
  return transportStatus().title;
}

int menuOption(int row) {
  if (menu.section == settings::Alerts) {
    if (row == 0) return Vibration;
    return row == 1 ? AllMessages : BuzzTime;
  }
  if (menu.section == settings::Privacy) return Hidden;
  return row;
}

String optionValue(int i) {
  if (i == Brightness) {
    const char* levels[] = {"低", "中", "高"};
    return levels[values[i]];
  }
  if (i == DimTime) return String(idleMs()/1000) + " 秒";
  if (i == BuzzTime) return String(settings::buzzTimes[values[i]] / 1000.f, 1) + " 秒";
  if (i == ScreenOff) {
    if (!offMs()) return "永不";
    if (offMs() == 300000) return "5 分钟";
    return String(offMs()/1000) + " 秒";
  }
  return values[i] ? "开" : "关";
}

String summary() {
  switch (menu.section) {
    case settings::Connection: return linkState();
    case settings::Display: return "亮度 " + optionValue(Brightness);
    case settings::Alerts: return "震动 " + optionValue(Vibration);
    case settings::Privacy: return values[Hidden] ? "已隐藏 · 只读" : "完整显示";
    default: return transportWifi() ? "WiFi 已连接" : "WiFi 未连接";
  }
}

void drawMenu() {
  face.menuRing(menu.section);
  if (!menu.inside) {
    for (int i = 0; i < settings::Sections; ++i)
      label(sections[i], labelX[i], labelY[i], i == menu.section ? cyan : white, large);
    surface->fillCircle(cx, cy, 91, panel);
    label("设置", 0, -52, cyan, large);
    label(summary(), 0, -15, white);
    label("A 切换  B 进入", 0, 13, muted);
    face.backButton(dial::hubBack);
    face.text("VibeRing v" VIBERING_VERSION, 0, dial::hubVersion.y, muted, dial::hubVersion.w, 17);
    return;
  }
  if (menu.section == settings::Connection) {
    face.connectionPage(transportStatus(), transportRoute(), menu.row, transportHasRelay(),
                        transportConfigured() && !transportReconnecting(), transportOnline(), menuError);
    return;
  }
  label(sections[menu.section], 0, -150, cyan, large);
  if (menuError) label(menuError, 0, -107, orange);
  else if (menu.section == settings::Privacy) label("隐藏后仅可在电脑上处理", 0, -107, muted);
  else label(menu.section == settings::Diagnostics ? "VibeRing v" VIBERING_VERSION "  ·  B 返回"
                                                  : "A 切换  B 修改", 0, -107, muted);
  for (int i = 0; i < menu.rows(); ++i) {
    const auto row = dial::menuRow(menu.rows(), i);
    const bool active = i == menu.row;
    const char* title;
    String value;
    if (menu.section == settings::Diagnostics) {
      const char* names[] = {"WiFi", "原因码", "链路"};
      title = names[i];
      if (i == 0) value = transportWifi() ? "已连接" : "未连接";
      if (i == 1) value = String(transportReason());
      if (i == 2) value = linkState();
    } else if (menu.section == settings::Alerts && i == 3) {
      title = "试震一次";
      value = optionValue(BuzzTime);
    } else {
      title = options[menuOption(i)];
      value = optionValue(menuOption(i));
    }
    face.box(row, active ? 0x0947 : panel, active ? cyan : 0x2147);
    label(title, -61, row.y, white, large);
    label(value, 76, row.y, cyan);
  }
  face.backButton(dial::menuBack);
}

void render(uint32_t now) {
  static bool wasMoving = false;
  static uint32_t lastFrame = 0, lastWave = 0;
  const uint32_t powerMs = powerKey.duration(now);
  const bool powerPrompt = powerMs >= 400;
  if (powerPrompt && now-lastFrame >= 50) dirty = true;
  if (menu.open && (menu.section == settings::Connection || menu.section == settings::Diagnostics)
      && now-lastFrame >= 1000) dirty = true;
  if (detail || menu.open || now-launchAt >= motion::launchMs || !buffered || !values[Animation])
    launching = false;
  arcFocus.select(focus, now);
  const bool holding = keys.confirming() || keys.chording() || keys.recordingHold() || keys.centerHold();
  const bool fast = launching || holding || now-arcFocus.start < motion::focusMs;
  bool ambient = !available();
  if (!menu.open && now-screen.activeAt < idleMs()) {
    for (int i = 0; i < pageSize && !ambient; ++i) {
      if (detail && i != focus) continue;
      const auto color = state(tasks[i]).color;
      ambient = color == blue || color == orange;
    }
  } else ambient = false;
  const bool moving = buffered && !menu.open && values[Animation] &&
                      (fast || ambient || !awaiting.isEmpty());
  const uint32_t interval = fast ? 40 : 66;
  if (!dirty && moving == wasMoving &&
      ((!moving && !holding) || now-lastFrame < interval)) return;
  lastFrame = now;
  wasMoving = moving;

  if (!buffered) lcd.startWrite();
  if (powerPrompt) {
    const bool armed = powerKey.armed();
    surface->fillScreen(0);
    const int sweep = armed ? 360 : min(359, int(powerMs*360/settings::PowerKey::holdMs));
    surface->fillArc(cx, cy, 216, 206, 0, 360, panel);
    surface->fillArc(cx, cy, 216, 206, -90, -90+sweep, armed ? red : orange);
    face.text(armed ? "松开关机" : "长按关机", 0, -18, white, 300, 38);
    face.text(armed ? "继续按住将进入下载模式" : "提前松开取消", 0, 37, muted, 300, 17);
    if (buffered) frame.pushSprite(&lcd, 0, 0);
    else lcd.endWrite();
    dirty = false;
    return;
  }
  if (dirty) {
    face.x = cx;
    face.y = cy;
    surface->fillScreen(0);
    if (menu.open) drawMenu();
    else if (detail) details();
    else overview();
  } else if (buffered && !menu.open) {
    // The text stays cached inside r=199. Only repaint the outer tracks.
    surface->fillArc(cx, cy, 231, 200, 0, 360, 0);
  }
  if (!menu.open && !detail && (dirty || (moving && !holding && now-lastWave >= 100))) {
    face.wave(focusColor(), moving ? now : 1200);
    lastWave = now;
  }
  if (!menu.open && (dirty || buffered)) orbit(now, moving);
  if (holding) {
    const float progress = keys.progress();
    const uint16_t color = keys.confirming() ? orange : keys.recordingHold() ? blue : cyan;
    if (buffered) {
      const float head = -90.f + 360.f*progress;
      surface->fillArc(cx, cy, 199, 192, 0, 360, panel);
      if (progress > 0.f) surface->fillArc(cx, cy, 198, 193, -90, head, color);
      bead(head, 196, 3, white);
    }
    const int w = int(96.f * progress);
    surface->fillRoundRect(cx-48, cy+180, 96, 5, 2, panel);
    if (w > 4) surface->fillRoundRect(cx-48, cy+180, w, 5, 2, color);
  }
  if (buffered) frame.pushSprite(&lcd, 0, 0);
  else lcd.endWrite();
  dirty = false;
}

int sector(int x, int y) {
  return int((atan2f(x, -y)*RAD_TO_DEG + 396)/72) % pageSize;
}

void tap(int x, int y) {
  if (!detail) {
    if (dial::pending.contains(x, y) && !values[Hidden]) {
      if (oldest() >= 0) return moveTo(oldest(), true);
      if (otherPending) return showPage(pendingPage);
    }
    int target = x*x+y*y < 116*116 ? focus : sector(x, y);
    for (int i = 0; i < pageSize; ++i) {
      if (dial::tiles[i].contains(x, y)) target = i;
    }
    if (!tasks[target].status.isEmpty()) moveTo(target, true);
  } else if (historyOpen()) {
    if (dial::historyBack.contains(x, y)) moveTo(focus, false);
  } else if (dial::back(ready() ? tasks[focus].count : 0).contains(x, y)) moveTo(focus, false);
  else if (ready()) {
    for (int i = 0; i < tasks[focus].count; ++i)
      if (dial::option(tasks[focus].count, i).contains(x, y)) pick = i;
  }
  dirty = true;
}

void activateRow() {
  if (menu.section == settings::Diagnostics) {
    menu.back();
  } else if (menu.section == settings::Alerts && menu.row == 3) {
    testPulse.start(millis(), true, values[BuzzTime]);
  } else if (menu.section == settings::Connection) {
    if (menu.row == settings::reconnectRow) {
      if (transportReconnect()) invalidate();
      else if (!transportReconnecting()) menuError = transportConfigured() ? "重连失败" : "未配对";
    } else if (!settings::routeAllowed(menu.row, transportHasRelay())) menuError = "中继未配置";
    else if (menu.row != transportRoute()) {
      if (!transportSetRoute(menu.row)) menuError = "切换失败";
      else if (!localDemo) invalidate();
    }
  } else {
    const int i = menuOption(menu.row);
    const uint8_t next = (values[i]+1) % choices(i);
    if (uiPrefs.putUChar(optionKeys[i], next) == 1) {
      values[i] = next;
      if (i == Hidden && next) {
        forgetHome();
        if (!transportSaveHome("")) menuError = "清除失败";
      } else if (i == Hidden) saveHome();
    } else menuError = "保存失败";
  }
}

void enterSection() {
  menu.enter();
  if (menu.section == settings::Connection) {
    menu.row = transportConfigured() && !transportOnline() ? settings::reconnectRow : transportRoute();
  }
}

void menuInput(settings::Event event, int x, int y) {
  using settings::Event;
  menuError = nullptr;
  dirty = true;
  if (event == Event::LongA) menu.back();
  else if (event == Event::ClickA) menu.next();
  else if (event == Event::ClickB) {
    if (menu.inside) activateRow();
    else enterSection();
  } else if (event == Event::Tap) {
    if (!menu.inside) {
      if (dial::hubVersion.contains(x, y)) {
        menu.section = settings::Diagnostics;
        enterSection();
      } else if (x*x+y*y > 91*91) {
        menu.section = sector(x, y);
        enterSection();
      } else if (dial::hubBack.contains(x, y)) menu.back();
      else if (y < 30) enterSection();
    } else if (dial::menuBack.contains(x, y)) menu.back();
    else if (menu.section == settings::Connection) {
      for (int i = 0; i < menu.rows(); ++i) {
        if (!dial::connectionControls[i].contains(x, y)) continue;
        menu.row = i;
        activateRow();
        break;
      }
    } else if (abs(x) <= 150 && menu.section != settings::Diagnostics) {
      for (int i = 0; i < menu.rows(); ++i) {
        if (!dial::menuRow(menu.rows(), i).contains(x, y)) continue;
        menu.row = i;
        activateRow();
        break;
      }
    }
  }
  if (!menu.open) moveTo(focus, false);
}

bool configurePowerKey() {
  // M5Unified's BtnPWR only reports clicks on PM1. Verify BTN_CFG_1
  // before enabling our release-to-shut-down gesture. Leave BTN_CFG_2 alone.
  auto& pm = M5.Power.M5pm1;
  if (M5.getBoard() != m5::board_t::board_M5StopWatch || !pm.isEnabled()) return false;
  uint8_t config, actual;
  if (!pm.readRegister(0x49, &config, 1) || (config & 0x80)) return false;
  const uint8_t desired = settings::powerConfig(config);
  return (config == desired || pm.writeRegister8(0x49, desired)) &&
         pm.readRegister(0x49, &actual, 1) && actual == desired;
}

void pollPower(uint32_t now, bool otherInput) {
  static uint32_t lastRead = 0;
  if (!powerKeyEnabled) return;
  if (otherInput && powerKey.holding()) {
    powerKey.cancel();
    dirty = true;
  }
  if (now-lastRead < 25) return;
  lastRead = now;
  uint8_t status = 0;
  const bool valid = M5.Power.M5pm1.readRegister(0x48, &status, 1);
  powerPressed = valid && (status & 1);
  const bool wasHolding = powerKey.holding();
  const bool wasArmed = powerKey.armed();
  const bool blocked = screen.asleep || otherInput || !awaiting.isEmpty();
  if (powerKey.poll(now, valid, powerPressed, blocked)) {
    M5.Power.setVibration(0);
    M5.Power.M5pm1.powerOff();
  }
  dirty |= wasHolding != powerKey.holding() || wasArmed != powerKey.armed();
}

void input(uint32_t now) {
  using settings::Event;
  const bool a = M5.BtnA.isPressed(), b = M5.BtnB.isPressed();
  const auto& touch = M5.Touch.getDetail();
  const bool touched = M5.Touch.getCount() && touch.isPressed();
  pollPower(now, a || b || touched);
  const bool interaction = a || b || touched || powerPressed || M5.BtnPWR.wasClicked();
  const bool notify = wakeForMessage;
  wakeForMessage = false;
  const auto change = screen.update(now, offMs(), interaction, notify);
  if (change == settings::Screen::Sleep) {
    dictation::cancel();
    keys.drain();
    pick = -1;
    // Blank the old frame before sleep so waking cannot flash stale task text.
    lcd.fillScreen(0);
    lcd.sleep();
    return;
  }
  if (change == settings::Screen::Wake) {
    keys.drain();  // Single keys only wake. A+B can continue into settings.
    lcd.wakeup();
    if (notify) ++messageWakes;
  }
  if (notify || change == settings::Screen::Wake) {
    lcd.setBrightness(brightnessLevels[values[Brightness]]);
    screen.activeAt = millis();
    if (notify) messagePulse.start(screen.activeAt, values[Vibration], values[BuzzTime]);
    dirty = true;
    if (change == settings::Screen::Wake) return;
  }
  if (screen.asleep) return;
  if (powerPressed) {
    if (dictation::active()) {
      dictation::cancel();
      dirty = true;
    }
    keys.block();
    pick = -1;
    return;
  }
  if (turning && now-turnAt >= 2500) turning = false;
  if (dictation::active() && a && b) {
    dictation::cancel();
    keys.drain();
    dirty = true;
  }
  if (dictation::active()) {
    if (!canDictate() || a || touched) {
      dictation::cancel();
      keys.drain();
      dirty = true;
      return;
    }
    dirty |= dictation::poll(b);
    if (!dictation::reviewing()) {
      keys.drain();
      return;
    }
  }
  const bool confirming = keys.confirming(), recordingHold = keys.recordingHold(), center = keys.centerHold();
  if (turning) keys.drain();
  const Event event = keys.poll(now, a, b, touched, !awaiting.isEmpty(),
                                (pick >= 0 && ready()) || dictation::reviewing(),
                                touch.x-cx, touch.y-cy, canDictate() && !dictation::active(),
                                !menu.open && !detail && !turning);
  dirty |= confirming != keys.confirming() || recordingHold != keys.recordingHold() ||
           center != keys.centerHold();
  if (event == Event::None) return;
  if (event == Event::Cancel) {
    pick = -1;
    dirty = true;
    return;
  }
  if (event == Event::Toggle) {
    const bool entering = !menu.open;
    menu = {};
    menu.open = entering;
    menuError = nullptr;
    notice = "";
    moveTo(focus, false);
    return;
  }
  if (menu.open) {
    menuInput(event, keys.touchX, keys.touchY);
    return;
  }
  if (!available() || !awaiting.isEmpty()) return;
  if (event == Event::Record && canDictate()) {
    dictation::start(tasks[focus].ref, tasks[focus].voice);
    dirty = true;
  } else if (event == Event::Confirm && dictation::reviewing()) {
    dictation::confirm();
    dirty = true;
  } else if (historyOpen() && (event == Event::ClickB || event == Event::Older || event == Event::Newer)) {
    const int count = tasks[focus].reply.size();
    const int next = settings::scroll(historyOffset, count, event);
    if (next > historyOffset && settings::atBottom(next, count) && values[Vibration] && !messagePulse.active) {
      bottomAt = now;
      bottomPulse = true;
    }
    historyOffset = next;
    dirty = true;
  } else if (event == Event::Tap) tap(keys.touchX, keys.touchY);
  else if (event == Event::NextPage) showPage(page+1);
  else if (event == Event::PrevPage) showPage(page-1);
  else if (event == Event::LongA && detail) moveTo(focus, false);
  else if (event == Event::LongA && localDemo && oldest() == -1) {
    notice = "";
    moveTo(1, false);
    onBridgeMessage(demoSnapshot);
  } else if (event == Event::ClickA) {
    if (!detail) moveTo(nextTask(focus), false);
    else if (!ready()) moveTo(focus, false);
    else {
      pick = (pick+1) % tasks[focus].count;
      dirty = true;
    }
  } else if (event == Event::ClickB) {
    if (!detail && !tasks[focus].status.isEmpty()) moveTo(focus, true);
    else if (!ready()) moveTo(focus, false);
  } else if (event == Event::Confirm) submit();
}

void feedback(uint32_t now) {
  // The PM1 estimates charge from battery voltage. Sample on the UI thread,
  // independently of Wi-Fi, and repaint only if the indicator has changed.
  static uint32_t sampledAt = now - 10000;
  if (now - sampledAt >= 10000) {
    sampledAt = now;
    const dial::Battery reading{M5.Power.getBatteryLevel(), M5.Power.isCharging()};
    if (reading.percent != battery.percent || reading.charging != battery.charging) {
      battery = reading;
      if (!detail && !menu.open) dirty = true;
    }
  }
  static int lastBrightness = -1, motor = 0;
  static uint32_t lastShift = 0;
  if (!screen.asleep && now-lastShift >= 60000 && now-screen.activeAt >= idleMs()) {
    // Keep the 229 px outer radius inside the nominal 466 px round panel.
    cx = lcd.width()/2 + ((now/60000 & 1) ? 1 : -1);
    cy = lcd.height()/2 + ((now/60000 & 2) ? 1 : -1);
    lastShift = now;
    dirty = true;
  }
  int brightness = now-screen.activeAt < idleMs() ? brightnessLevels[values[Brightness]] : 36;
  if (!screen.asleep && brightness != lastBrightness) {
    lcd.setBrightness(brightness);
    lastBrightness = brightness;
  }
  const bool buzzing = messagePulse.running(now, values[Vibration] && !screen.asleep);
  const bool testing = testPulse.running(now, !screen.asleep);
  if (now-bottomAt >= 65 || buzzing || testing || !values[Vibration] || screen.asleep) bottomPulse = false;
  int level = buzzing || testing ? settings::Pulse::level : 0;
  if (bottomPulse) level = 120;
  if (motor != level) {
    // Only latch a successful PWM write. Retry a missed start or stop next frame.
    if (M5.Power.setVibration(level)) {
      motor = level;
      if (buzzing) ++messageBuzzes;
    } else {
      ++motorErrors;
      if (testing) {
        menuError = "震动启动失败";
        dirty = true;
      }
    }
  }
}
}  // namespace

void forgetHome() { homeNames = {}; }

bool seedHome(const String& data) {
  if (values[Hidden] || synced || !transportConfigured() || transportOnline() ||
      !transportHome().isEmpty()) return false;
  std::array<String, pageSize> names;
  if (!decodeHome(data, names)) return false;
  JsonDocument doc;
  for (const auto& name : names) doc.add(name);
  String normalized;
  if (doc.overflowed() || serializeJson(doc, normalized) != measureJson(doc) ||
      normalized != data || !transportSaveHome(normalized)) return false;
  homeNames = std::move(names);
  dirty = true;
  return true;
}

DisplayStatus displayStatus() {
  uint8_t cached = 0, voice = 0, preview = 0;
  for (const auto& name : homeNames) if (!name.isEmpty()) ++cached;
  if (available() && voiceEnabled && !demo && !values[Hidden]) {
    for (const auto& task : tasks) {
      if (task.pending() || task.ref.length() != 16 || task.voice == VoiceMode::None) continue;
      if (task.voice == VoiceMode::Preview) ++preview;
      else ++voice;
    }
  }
  return {screen.asleep, offMs()/1000, powerKeyEnabled, cached, bool(values[Vibration]),
          bool(values[AllMessages]), settings::buzzTimes[values[BuzzTime]],
          uint8_t(screen.asleep ? 0 : lcd.getBrightness()), voice, preview,
          messageWakes, messageBuzzes, motorErrors};
}

void onBridgeMessage(const String& text) {
  if (localDemo && transportConfigured()) updateMode();
  JsonDocument doc;
  if (deserializeJson(doc, text)) {
    invalidate();
    return;
  }
  String type = field(doc["type"]);
  if (type == "snapshot") {
    if (!snapshot(doc.as<JsonObjectConst>())) invalidate();
  } else if ((type == "voiceDraft" || type == "voiceAck") && canDictate()) {
    const bool draft = type == "voiceDraft";
    const String message = field(doc[draft ? "text" : "message"]);
    if (dictation::receive(field(doc["id"]), draft, message, fits(message, small, draft ? 900 : 296))) {
      if (values[AllMessages]) wakeForMessage = true;
      keys.drain();
      screen.activeAt = millis();
      dirty = true;
    }
  } else if (type == "ack" && !awaiting.isEmpty() && field(doc["id"]) == awaiting) {
    if (values[AllMessages]) wakeForMessage = true;
    String message = field(doc["message"]);
    finish(fits(message, small, 128) ? message : "请核对电脑");
  }
}

void setup() {
  auto cfg = M5.config();
  cfg.fallback_board = m5::board_t::board_M5StopWatch;
  cfg.internal_mic = true;  // Configure pins; voice::begin() starts capture only on a B hold.
  cfg.internal_spk = false;
  cfg.serial_baudrate = 0;
  M5.begin(cfg);
  powerKeyEnabled = configurePowerKey();
  loadOptions();
  cx = lcd.width()/2;
  cy = lcd.height()/2;
  // One reusable RGB565 buffer (~424 KiB) avoids black flashes on the AMOLED.
  frame.setPsram(true);
  frame.setColorDepth(16);
  buffered = psramFound() && frame.createSprite(lcd.width(), lcd.height());
  if (buffered) surface = &frame;
  face.init(*surface, captionData, bodyData, titleData);
  transportBegin();
  updateMode();
  loadHome();
  launchAt = screen.activeAt = millis();
}

void loop() {
  if (!localDemo && synced && !transportOnline()) invalidate();
  transportLoop();
  updateMode();
  M5.update();
  const uint32_t now = millis();
  if (!localDemo && synced && !transportOnline()) invalidate();
  if (!awaiting.isEmpty() && now-sentAt >= ackMs) finish("请核对电脑");
  if (!notice.isEmpty() && now-noticeAt >= 2500) {
    notice = "";
    dirty = true;
  }
  input(now);
  feedback(millis());
  if (!screen.asleep) render(millis());
  delay(screen.asleep ? 15 : 5);
}
