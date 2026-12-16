#include "dictation.h"
#include "transport.h"
#include "voice.h"
#include <ArduinoJson.h>
#include <array>

namespace dictation {
using settings::VoiceMode;
namespace {
enum Phase { Idle, Recording, Upload, Recognizing, Review, Preview, Sending, Result };
Phase phase = Idle;
VoiceMode mode = VoiceMode::None;
String ref, id, message;
std::array<String, 4> lines;
uint32_t since, lastDraw;
size_t sent;

void enter(Phase next) {
  phase = next;
  since = millis();
}

bool send(const char* type) {
  JsonDocument doc;
  doc["type"] = type;
  doc["ref"] = ref;
  doc["id"] = id;
  if (phase == Recording) {
    doc["bytes"] = voice::samples()*sizeof(int16_t);
    if (mode == VoiceMode::Copy) doc["copyOnly"] = true;
    if (mode == VoiceMode::Direct) doc["direct"] = true;
    if (mode == VoiceMode::Preview) doc["previewOnly"] = true;
  }
  String text;
  return !doc.overflowed() && serializeJson(doc, text) == measureJson(doc) && transportSend(text);
}

void finish(const String& status) {
  cancel();
  message = status;
  enter(Result);
}

// The caller checks glyphs first. Do not present a partially visible draft.
bool wrap(const String& text) {
  size_t row = 0, start = 0, chars = 0;
  for (size_t i = 0; i < text.length(); ++i) {
    if ((text[i] & 0xc0) == 0x80) continue;
    if (++chars > 48) return false;
    if (chars > 1 && (chars-1)%12 == 0) {
      lines[row] = text.substring(start, i);
      if (lines[row++].length() != i-start) return false;
      start = i;
    }
  }
  lines[row] = text.substring(start);
  return chars && lines[row].length() == text.length()-start;
}
}  // namespace

bool active() { return phase != Idle; }
bool reviewing() { return phase == Review; }
bool directPending() { return mode == VoiceMode::Direct && (phase == Sending || phase == Result); }

void cancel() {
  if (phase == Upload || phase == Recognizing || phase == Review) send("voiceCancel");
  voice::clear();
  lines = {};
  ref = id = message = "";
  enter(Idle);
}

void start(const String& taskRef, VoiceMode requested) {
  if (active() || requested == VoiceMode::None) return;
  mode = requested;
  char key[17];
  snprintf(key, sizeof(key), "%08x%08x", unsigned(esp_random()), unsigned(esp_random()));
  ref = taskRef;
  id = key;
  if (ref.length() != 16 || id.length() != 16 || !voice::begin()) {
    finish("麦克风不可用");
    return;
  }
  enter(Recording);
}

void confirm() {
  if (!reviewing()) return;
  if (!send(mode == VoiceMode::Direct ? "voiceSend" : mode == VoiceMode::Copy ? "voiceCopy" : "voiceConfirm"))
    return finish(mode == VoiceMode::Copy ? "未复制" : "未发送");
  lines = {};
  enter(Sending);
}

bool poll(bool held) {
  const uint32_t now = millis(), elapsed = now-since;
  if (phase == Recording) {
    voice::poll();
    if (!held) voice::stop();
    if (!voice::recording()) {
      if (!voice::ready() || voice::samples() < 4000) finish("录音太短");
      else if (!send("voiceStart")) finish("连接不可用");
      else {
        sent = 0;
        enter(Upload);
      }
      return true;
    }
    if (now-lastDraw >= 120) {
      lastDraw = now;
      return true;
    }
  } else if (phase == Upload) {
    const size_t total = voice::samples()*sizeof(int16_t);
    const auto* data = reinterpret_cast<const uint8_t*>(voice::data());
    while (sent < total) {
      const size_t chunk = std::min(size_t(1024), total-sent);
      if (!transportAudio(data+sent, chunk)) break;
      sent += chunk;
    }
    if (sent == total && send("voiceEnd")) {
      voice::clear();
      enter(Recognizing);
      return true;
    }
  }
  if (phase == Preview && elapsed >= 58000) {
    cancel();
    return true;
  }
  if (((phase == Upload || phase == Recognizing) && elapsed >= 24000) ||
      (phase == Review && elapsed >= 58000) ||
      (phase == Sending && elapsed >= (mode == VoiceMode::Direct ? 14000u : 8000u))) {
    finish(phase == Sending ? "请核对电脑" : "语音已超时");
    return true;
  }
  if (phase == Result && elapsed >= 3500) {
    cancel();
    return true;
  }
  return false;
}

bool receive(const String& key, bool draft, const String& text, bool readable) {
  if (!active() || id.isEmpty() || key != id) return false;
  if (!draft) {
    enter(Result);  // An acknowledgement consumes the upload. Do not cancel it.
    finish(readable ? text : "请核对电脑");
  } else if (phase == Recognizing) {
    if (!readable || !wrap(text)) finish("文字无法完整显示");
    else enter(mode == VoiceMode::Preview ? Preview : Review);
  } else return false;
  return true;
}

void draw(dial::Face& face, const char* title) {
  using namespace dial;
  face.text(title, 0, -146, cyan, 206);
  if (phase == Review || phase == Preview) {
    face.text(phase == Preview ? "旧记录没有会话 ID，仅转写" :
              mode == VoiceMode::Direct ? "直接发送到原会话" :
              mode == VoiceMode::Copy ? "仅复制到 Mac，不自动发送" : "本轮结束后跟进 · 2 分钟有效",
              0, -106, muted, 300, 17);
    for (int i = 0; i < 4; ++i) face.text(lines[i].c_str(), 0, -58+34*i, white, 302);
    if (phase == Preview) {
      face.text("按 A 返回", 0, 110, white, 200);
      return;
    }
    face.text(mode == VoiceMode::Direct ? "按住 B 确认发送" :
              mode == VoiceMode::Copy ? "按住 B 复制到剪贴板" : "按住 B 确认回复", 0, 93, orange, 272);
  } else if (phase == Recording) {
    face.text("正在录音", 0, -50, red, 240, 38);
    char timer[24];
    snprintf(timer, sizeof(timer), "%.1f / 15 秒", voice::samples()/16000.0);
    face.text(timer, 0, 4, white, 220);
    face.text("松开 B 查看转写", 0, 58, white, 252);
  } else {
    const char* label = phase == Upload ? "传到电脑" : phase == Recognizing ? "本机转写中" :
                        phase == Sending ? "等待回执" : message.c_str();
    face.text(label, 0, -10, white, 310);
    if (message == "已排队") face.text("等待本轮结束，尚未发送", 0, 38, muted, 276, 17);
    if (message == "已复制到 Mac") face.text("请在原会话粘贴并发送", 0, 38, muted, 276, 17);
  }
  if (phase != Sending && phase != Result) face.text("按 A 取消", 0, 137, muted, 200, 17);
}
}  // namespace dictation
