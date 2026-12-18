#include "dictation.h"
#ifndef VOICE_HOST_TEST
#include "dial.h"
#include "transport.h"
#endif
#include "voice.h"
#include <ArduinoJson.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace dictation {
namespace {
enum Phase { Idle, Starting, Streaming, Recognizing, Review, Sending, Checking, Result };
Phase phase = Idle;
String task, turn, id, draft;
const char* message = "";
uint32_t since, lastDraw, lastFrame;
size_t sent, page, targetRows;
constexpr size_t rows = 5;
std::vector<std::string> lines;
bool tooLong;

void enter(Phase next) {
  phase = next;
  since = millis();
}

bool validKey(const String& value) {
  if (!value.length() || value.length() > 64) return false;
  for (size_t i = 0; i < value.length(); ++i) {
    const char c = value[i];
    if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
        !(c >= '0' && c <= '9') && c != '_' && c != '-') return false;
  }
  return true;
}

bool newId(char prefix) {
  char key[35];
  snprintf(key, sizeof(key), "%c-%08x%08x%08x%08x", prefix, unsigned(esp_random()),
           unsigned(esp_random()), unsigned(esp_random()), unsigned(esp_random()));
  id = key;
  return id == key;
}

bool send(const char* type) {
  JsonDocument doc;
  doc["type"] = type;
  doc["id"] = id.c_str();
  if (!strcmp(type, "audio.start") || !strcmp(type, "prompt")) {
    doc["task"] = task.c_str();
    doc["turn"] = turn.c_str();
  }
  if (!strcmp(type, "prompt")) doc["text"] = draft.c_str();
  if (!strcmp(type, "audio.end")) doc["frames"] = sent;
  String text;
  if (doc.overflowed()) return false;
  const size_t length = measureJson(doc);
  return serializeJson(doc, text) == length && text.length() == length && transportSend(text);
}

void reset() {
  voice::clear();
  task = turn = id = draft = "";
  lines.clear();
  message = "";
  enter(Idle);
}

void finish(const char* status) {
  reset();
  message = status;
  enter(Result);
}

bool streamOpen() { return phase == Starting || phase == Streaming || phase == Recognizing; }

void abortStream(const char* status) {
  // A full queue may also reject the control frame. Never defer it to a
  // different connection or claim the gateway cancelled an unqueued request.
  finish(send("audio.cancel") ? status : "录音已停，请重新连接");
}

// Do not silently replace unsupported glyphs in a prompt. The display font
// covers only the BMP, so each renderable code point is one UTF-16 unit.
bool wrap(const char* text, size_t& units) {
  auto p = reinterpret_cast<const uint8_t*>(text);
  bool visible = false;
  int width = 0;
  lines.emplace_back();
  while (*p) {
    const auto begin = p;
    unsigned cp = *p++;
    if (cp >= 128) {
      if (cp < 0xc2 || cp >= 0xf0) return false;
      const bool three = cp >= 0xe0;
      cp &= three ? 15 : 31;
      for (int n = three ? 2 : 1; n; --n) {
        if ((*p & 0xc0) != 0x80) return false;
        cp = (cp << 6) | (*p++ & 63);
      }
      if (three && cp < 0x800) return false;
    }
    ++units;
    if (cp == '\n' || cp == '\r') {
      if (cp == '\r' && *p == '\n') { ++p; ++units; }
      lines.emplace_back();
      width = 0;
      continue;
    }
    lgfx::FontMetrics metric{};
    if (cp < 32 || (cp >= 127 && cp <= 160) || (cp >= 0x2000 && cp <= 0x200f) ||
        (cp >= 0x2028 && cp <= 0x202f) || (cp >= 0x2060 && cp <= 0x206f) ||
        (cp >= 0xd800 && cp <= 0xdfff) || cp == 0xfffd || cp == 0xfeff ||
        !lgfx::fonts::efontCN_24.updateFontMetric(&metric, cp) || metric.x_advance <= 0) return false;
    if (width + metric.x_advance > 288) {
      lines.emplace_back();
      width = 0;
    }
    lines.back().append(reinterpret_cast<const char*>(begin), p-begin);
    width += metric.x_advance;
    if (cp != ' ' && cp != 0x3000) visible = true;
  }
  return visible;
}

void review(const String& text) {
  if (!text.length()) return finish("未识别到文字");
  if (text.length() > 3 * 500) return finish("草稿过长，请缩短重录");
  char target[160];
  snprintf(target, sizeof(target), "会话 %s\n轮次 %s", task.c_str(), turn.c_str());
  size_t units = 0;
  if (!wrap(target, units)) return finish("无法显示目标");
  targetRows = lines.size();
  units = 0;
  if (strlen(text.c_str()) != text.length() || !wrap(text.c_str(), units))
    return finish("草稿无法完整显示，未发送");
  tooLong = units > 500;
  draft = text;
  if (draft.length() != text.length()) return finish("内存不足，未发送");
  page = 0;
  enter(Review);
}

bool lastPage() { return (page + 1) * rows >= lines.size(); }
}  // namespace

bool active() { return phase != Idle; }
bool reviewing() { return phase == Review; }
bool directPending() { return phase == Sending || phase == Checking; }

void cancel() {
  if (streamOpen()) send("audio.cancel");
  reset();
}

void start(const String& selectedTask, const String& selectedTurn) {
  if (active() || !validKey(selectedTask) || !validKey(selectedTurn)) return;
  task = selectedTask;
  turn = selectedTurn;
  if (task != selectedTask || turn != selectedTurn || !newId('a') || !voice::begin())
    return finish("麦克风不可用");
  if (!send("audio.start")) return finish("连接不可用");
  sent = 0;
  lastDraw = millis();
  enter(Starting);
}

void scroll(int delta) {
  if (!reviewing()) return;
  if (delta > 0 && !lastPage()) ++page;
  if (delta < 0 && page > 0) --page;
}

void confirm() {
  if (!reviewing() || !lastPage() || tooLong) return;
  if (!newId('p') || !send("prompt")) return finish("未发送");
  draft = "";
  lines.clear();
  enter(Sending);
}

bool poll(bool held) {
  const uint32_t now = millis(), elapsed = now-since;
  if (phase == Starting || phase == Streaming) {
    voice::poll();
    if (!held) voice::stop();
    if (!voice::recording() && !voice::ready()) {
      abortStream("未录到完整音频");
      return true;
    }
    if (phase == Starting && elapsed >= 4000) {
      abortStream("录音连接超时");
      return true;
    }
    if (phase == Streaming) {
      // At most one frame per loop. Do not flood a small WS queue after
      // delayed ready, a redraw or a stalled capture.
      const uint32_t gap = now - lastFrame;
      if (gap >= voice::frameMs) {
        uint8_t frame[voice::frameBytes];
        if (voice::readFrame(sent, frame)) {
          if (!transportAudio(frame, sizeof(frame))) {
            abortStream("网络拥塞，已取消");
            return true;
          }
          ++sent;
          lastFrame = gap >= 2 * voice::frameMs ? now : lastFrame + voice::frameMs;
        }
      }
      if (voice::ready() && sent * voice::frameSamples >= voice::samples()) {
        if (!send("audio.end")) abortStream("网络拥塞，已取消");
        else {
          voice::clear();
          enter(Recognizing);
        }
        return true;
      }
    }
    if (now-lastDraw >= 120) {
      lastDraw = now;
      return true;
    }
  } else if (phase == Recognizing && elapsed >= 30000) {
    abortStream("转写超时");
    return true;
  } else if (directPending() && elapsed >= 4000) {
    if (phase == Sending && send("result")) enter(Checking);
    else finish("结果不明，请核对原会话");
    return true;
  } else if (phase == Result && elapsed >= 3500) {
    reset();
    return true;
  }
  return false;
}

bool receive(const String& key, const String& code, const String& text) {
  if ((!streamOpen() && !directPending()) || key != id) return false;
  if (code == "ready" && phase == Starting) {
    enter(Streaming);
    lastFrame = since - voice::frameMs;
  } else if (code == "draft" && phase == Recognizing) {
    review(text);
  } else if (directPending() && (code == "accepted" || code == "queued")) {
    finish(code == "queued" ? "已排队" : "已受理");
  } else if (code == "stale") {
    transportSend("{\"type\":\"sync\"}");
    finish("会话已更新，请重新选择");
  } else if (code == "forbidden" || code == "unsupported") finish("请核对语音授权");
  else if (code == "cancelled" && streamOpen()) finish("已取消");
  else if (code == "busy") finish("服务繁忙");
  else if (code == "bad_audio") finish("音频格式错误");
  else if (code == "asr_unavailable") finish("转写服务不可用");
  else if (code == "invalid") finish("请求无效");
  else if (code == "unknown" || code == "conflict") finish("结果不明，请核对原会话");
  else return false;
  return true;
}

void draw(dial::Face& face, const char* title) {
  using namespace dial;
  face.text(title, 0, -146, cyan, 206);
  if (reviewing()) {
    char heading[56];
    snprintf(heading, sizeof(heading), "核对会话和草稿  %u/%u", unsigned(page+1),
             unsigned((lines.size()+rows-1)/rows));
    face.text(heading, 0, -106, muted, 300, 17);
    for (size_t i = 0; i < rows && page*rows+i < lines.size(); ++i) {
      const size_t index = page*rows+i;
      face.text(lines[index].c_str(), 0, -68+int(i)*30, index < targetRows ? cyan : white, 302);
    }
    face.text(!lastPage() ? "翻页核对完整草稿" : tooLong ? "草稿过长，请缩短重录" :
              "按住 B 确认发送", 0, 96, orange, 288);
  } else if ((phase == Starting || phase == Streaming) && voice::recording()) {
    face.text("正在录音", 0, -50, red, 240, 38);
    char timer[32];
    snprintf(timer, sizeof(timer), "%.1f / 30 秒", double(voice::samples())/voice::sampleRate);
    face.text(timer, 0, 4, white, 220);
    face.text("松开 B 查看转写", 0, 58, white, 252);
  } else {
    const char* label = phase == Starting ? "等待上传" : phase == Streaming ? "上传录音中" :
                        phase == Recognizing ? "转写中" : phase == Sending ? "等待回执" :
                        phase == Checking ? "查询回执" : message;
    face.text(label, 0, -10, white, 310);
  }
  if (streamOpen() || reviewing()) face.text("按 A 取消", 0, 137, muted, 200, 17);
}
}  // namespace dictation
