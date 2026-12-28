#include "dictation.h"
#include "ws_diagnostics.h"
#include "ui_layout.h"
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
using sound::Cue;
enum Phase { Idle, Starting, Streaming, Recognizing, Review, Sending, Checking, Result, Retry };
Phase phase = Idle;
String task, turn, id, draft;
const char* message = "";
uint32_t since, lastFrame;
uint16_t maxSeconds, shownSeconds;
bool automatic, latched, stopRequested;
constexpr size_t promptLimit = 4096;
constexpr uint32_t connectMs = 10000;
static_assert(voice::ringFrames * voice::frameMs > connectMs, "Allow a delayed ready");
constexpr uint32_t uploadMs = 20000;
// Short recordings keep the original deadline; long clips need gateway support.
uint32_t recognizeMs() { return maxSeconds == 30 ? 35000 : 120000; }
uint32_t stoppedAt;
bool stopped;
size_t sent;
int offset;
std::vector<std::string> lines;
bool answering, cancelled;
bool discarding = false;
uint32_t blockedAt;
bool blocked = false, reportedBlock = false;
wsdiag::RateLimit queueReports;
size_t peakBacklog = 0;

void resetUploadStats() {
  blocked = false;
  queueReports = {};
  peakBacklog = 0;
}

void traceQueue(uint32_t now, bool accepted, size_t pending) {
  if (!accepted && !blocked) {
    blocked = true;
    blockedAt = now;
    reportedBlock = queueReports.allow(now);
    if (reportedBlock) WS_TRACE("pcm.wait", sent, pending);
  } else if (accepted && blocked) {
    blocked = false;
    if (reportedBlock) WS_TRACE("pcm.resume", now-blockedAt, pending);
  }
}
uint32_t reviewMs() { return maxSeconds == 30 ? settings::draftMs : 300000; }

void enter(Phase next) {
  discarding = false;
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
  answering = false;
  cancelled = false;
  task = turn = id = draft = "";
  lines.clear();
  message = "";
  enter(Idle);
}

void finish(const char* status, Cue cue = Cue::Failed) {
  reset();
  sound::play(cue);
  message = status;
  enter(Result);
}

bool streamOpen() { return phase == Starting || phase == Streaming || phase == Recognizing; }

constexpr dial::Box keepButton = {0, -5, 276, 68, 30};
constexpr dial::Box discardButton = {0, 80, 276, 68, 30};

#ifdef VIBERING_WS175C
constexpr dial::Box cancelButton = {0, 146, 152, 50, 24};

void drawCancel(dial::Face& face) {
  face.box(cancelButton, dial::panel, dial::orange);
  face.text("取消", cancelButton.x, cancelButton.y, dial::white, cancelButton.w-12);
}
#endif

void abortStream(const char* status) {
  WS_TRACE("voice.abort", sent, peakBacklog);
  // A full queue may also reject the control frame. Never defer it to a
  // different connection or claim the gateway cancelled an unqueued request.
  finish(send("audio.cancel") ? status : "录音已停，请重新连接");
}

void uploadFailed(const char* status) {
  if (maxSeconds != 30) return abortStream("上传失败，请重录");
  // Keep the captured PCM so the user can retry without speaking again.
  cancelled = send("audio.cancel");
  message = status;
  enter(Retry);
  sound::play(Cue::Failed);
}

// Upload and transcription have separate deadlines. The upload budget starts
// when capture stops; transcription starts once audio.end is sent.
bool timedOut(uint32_t now) {
  if (!streamOpen()) return false;
  if (phase == Recognizing) {
    if (now - since >= recognizeMs()) {
      WS_TRACE("asr.timeout", now-since);
      abortStream("转写超时，请重录");
      return true;
    }
    return false;
  }
  if (stopped) {
    if (now - stoppedAt >= uploadMs) {
      WS_TRACE("upload.timeout", sent, voice::samples()/voice::frameSamples);
      uploadFailed("上传超时");
      return true;
    }
    return false;
  }
  if (phase == Starting && now - since >= connectMs) {
    WS_TRACE("ready.timeout", now-since);
    abortStream("录音连接超时");
    return true;
  }
  return false;
}

// Do not silently replace unsupported glyphs in a prompt. The display font
// covers only the BMP, so each renderable code point is one UTF-16 unit.
bool wrap(const char* text, size_t& units) {
  auto p = reinterpret_cast<const uint8_t*>(text);
  bool visible = false;
  int width = 0;
  if (!automatic) lines.emplace_back();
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
    if (++units > promptLimit) return false;
    if (cp == '\n' || cp == '\r') {
      if (cp == '\r' && *p == '\n') { ++p; ++units; }
      if (!automatic) {
        if (lines.size() >= 512) return false;
        lines.emplace_back();
      }
      width = 0;
      continue;
    }
    lgfx::FontMetrics metric{};
    if (cp < 32 || (cp >= 127 && cp <= 160) || (cp >= 0x2000 && cp <= 0x200f) ||
        (cp >= 0x2028 && cp <= 0x202f) || (cp >= 0x2060 && cp <= 0x206f) ||
        (cp >= 0xd800 && cp <= 0xdfff) || cp == 0xfffd || cp == 0xfeff ||
        !lgfx::fonts::efontCN_24.updateFontMetric(&metric, cp) || metric.x_advance <= 0) return false;
    if (cp != ' ' && cp != 0x3000) visible = true;
    if (automatic) continue;
    if (width + metric.x_advance > 288) {
      if (lines.size() >= 512) return false;
      lines.emplace_back();
      width = 0;
    }
    lines.back().append(reinterpret_cast<const char*>(begin), p-begin);
    width += metric.x_advance;
  }
  return visible;
}

void submitPrompt() {
  if (!newId('p') || !send("prompt")) {
    WS_TRACE("prompt.failed");
    return finish("未发送");
  }
  WS_TRACE("prompt.queued", automatic);
  sound::play(Cue::Lock);
  draft = "";
  lines.clear();
  enter(Sending);
}

void review(const String& text) {
  if (!text.length()) return finish("未识别到文字");
  // A question owns its own reader, length check and explicit adoption step.
  // Never give the prompt sender access to an answer recording.
  if (answering) {
    draft = text;
    if (draft.length() != text.length() || strlen(draft.c_str()) != draft.length())
      return finish("转写失败，请重录");
    enter(Review);
    sound::play(Cue::Draft);
    return;
  }
  if (text.length() > 3 * promptLimit) return finish("草稿过长，请缩短重录");
  size_t units = 0;
  const bool valid = strlen(text.c_str()) == text.length() && wrap(text.c_str(), units);
  if (units > promptLimit) return finish("草稿过长，请缩短重录");
  if (!valid) return finish("草稿无效，未发送");
  draft = text;
  if (draft.length() != text.length()) return finish("内存不足，未发送");
  if (automatic) return submitPrompt();
  offset = 0;
  enter(Review);
  sound::play(Cue::Draft);
}

bool atEnd() { return offset + settings::historyRows >= int(lines.size()); }
}  // namespace

bool active() { return phase != Idle; }
bool reviewing() { return phase == Review; }
bool retrying() { return phase == Retry; }
bool protectedInput() { return streamOpen() || reviewing() || retrying(); }
#ifdef VIBERING_WS175C
bool touchCancel(int x, int y) {
  return protectedInput() && cancelButton.contains(x, y);
}
#endif
bool canSend() {
  return !discarding && !answering && reviewing() && millis()-since < reviewMs() && atEnd();
}

settings::Event gesture(settings::Keys& keys, uint32_t now, bool a, bool b, bool touch, int x, int y) {
  using settings::Event;
  // Don't let a chord open Settings or become a send/cancel on release.
  // Starting B leaves Keys in Wait. Only a fresh, isolated short press
  // after release may finish a latched recording, never a chord or touch.
  const bool canStop = latched && (phase == Starting || phase == Streaming) && voice::recording();
  const bool interactive = reviewing() || retrying() || canStop;
  if ((a && b) || (!interactive && b) || (canStop && touch)) {
    keys.block();
    return Event::None;
  }
  // Keys reports both a swipe and a physical A hold as LongA. Remember
  // the source before poll consumes the release, including A-up events.
  const bool trackTouch = reviewing() || retrying();
  const bool wasTouching = keys.touching();
  const Event event = keys.poll(now, a, b, trackTouch && touch, false,
      !discarding && (canSend() || retrying()), x, y);
  if (discarding) {
    if (event == Event::Tap && discardButton.contains(keys.touchX, keys.touchY)) return Event::LongA;
    if (event == Event::LongA || (event == Event::Tap && keepButton.contains(keys.touchX, keys.touchY))) {
      discarding = false;
      return Event::Cancel; // redraw without closing or submitting
    }
    return Event::None;
  }
  if (event == Event::LongA && trackTouch && wasTouching) {
    discarding = true;
    return Event::Cancel;
  }
#ifdef VIBERING_WS175C
  if (event == Event::Tap && touchCancel(keys.touchX, keys.touchY))
    return Event::LongA;  // Reuse the controller's cancel-and-drain action.
#endif
  if (canStop && event == Event::ClickB) stopRequested = true;
  if (event == Event::LongA) return event;
  if (reviewing() && (event == Event::Confirm || event == Event::ClickB ||
      event == Event::Older || event == Event::Newer ||
      event == Event::PrevPage || event == Event::NextPage)) return event;
  if (retrying() && event == Event::Confirm) return event;
  return Event::None;
}
const char* answerDraft() { return answering && reviewing() ? draft.c_str() : nullptr; }
bool directPending() { return phase == Sending || phase == Checking; }
const char* resultMessage() { return phase == Result ? message : nullptr; }

void cancel() {
  if (directPending()) return;
  if (streamOpen() || reviewing() || retrying()) WS_TRACE("voice.cancel", phase, sent);
  if (streamOpen()) send("audio.cancel");
  reset();
}

void leaveSession() {
  if (active()) WS_TRACE("voice.link_lost", phase, sent);
  reset();
}

void retry() {
  if (discarding || phase != Retry || !voice::ready()) return;
  if (!cancelled) {
    if (!send("audio.cancel")) {
      message = "连接不可用";
      sound::play(Cue::Failed);
      return;
    }
    cancelled = true;
  }
  if (!newId('a') || !send("audio.start")) {
    message = "连接不可用";
    sound::play(Cue::Failed);
    return;
  }
  sent = 0;
  stopped = true;
  resetUploadStats();
  WS_TRACE("voice.retry", voice::samples()/voice::frameSamples);
  stoppedAt = millis();
  message = "";
  enter(Starting);
  sound::play(Cue::Lock);
}

void start(const String& selectedTask, const String& selectedTurn, bool forAnswer,
           uint16_t seconds, bool autoSend, bool toggle) {
  if (active() || !validKey(selectedTask) || !validKey(selectedTurn)) return;
  answering = forAnswer;
  maxSeconds = answering ? 30 : seconds;
  automatic = !answering && autoSend;
#ifdef VIBERING_WS175C
  latched = toggle;  // Answer recordings latch too: PWR is toggle-only.
#else
  latched = !answering && toggle;
#endif
  stopRequested = false;
  task = selectedTask;
  turn = selectedTurn;
  resetUploadStats();
  WS_TRACE("voice.start", maxSeconds, automatic | (latched << 1) | (answering << 2));
  if (task != selectedTask || turn != selectedTurn || !newId('a') || !voice::begin(sound::recordVolume(), maxSeconds)) {
    WS_TRACE("voice.start_failed");
    return finish("麦克风不可用");
  }
  if (!send("audio.start")) {
    WS_TRACE("audio.start_failed");
    return finish("连接不可用");
  }
  sent = 0;
  stopped = false;
  cancelled = false;
  shownSeconds = UINT16_MAX;
  enter(Starting);
}

void scroll(settings::Event event) {
  if (!reviewing()) return;
  const int old = offset;
  if (event == settings::Event::NextPage) offset += settings::historyRows;
  if (event == settings::Event::PrevPage) offset -= settings::historyRows;
  offset = settings::scroll(offset, lines.size(), event);
  if (offset != old) sound::play(offset > old && atEnd() ? Cue::Bottom : Cue::Scroll);
}

void confirm() {
  if (canSend()) submitPrompt();
}

bool poll(bool held) {
  const uint32_t now = millis(), elapsed = now-since;
  if (timedOut(now)) return true;
  if (phase == Starting || phase == Streaming) {
    const bool recording = voice::recording();
    voice::poll();
    if (latched ? stopRequested : !held) voice::stop();
    if (recording && voice::ready()) {
      stopped = true;
      stoppedAt = now;
      sound::play(Cue::Stop);
    }
    if (voice::failedCapture() || (!voice::recording() && !voice::ready())) {
      WS_TRACE("mic.incomplete", voice::failedCapture(), sent);
      abortStream(voice::failedCapture() ? "录音中断，请重录" : "未录到完整音频");
      return true;
    }
    const size_t samples = voice::samples();
    const size_t frames = samples / voice::frameSamples;
    if (frames < sent || samples % voice::frameSamples) {
      WS_TRACE("mic.incomplete", frames, sent);
      abortStream("录音中断，请重录");
      return true;
    }
    const size_t pending = frames > sent ? frames-sent : 0;
    if (pending > peakBacklog) {
      if (pending / 50 > peakBacklog / 50) WS_TRACE("pcm.backlog", pending, sent);
      peakBacklog = pending;
    }
    const bool redraw = recording && (stopped || (samples && shownSeconds != samples / voice::sampleRate));
    if (redraw) shownSeconds = samples / voice::sampleRate;
    if (phase == Streaming) {
      // At most one frame per loop. Do not flood a small WS queue after
      // delayed ready, a redraw or a stalled capture.
      const uint32_t gap = now - lastFrame;
      // Include frames captured before ready. Normally follow the 20 ms
      // source; only speed up while more than one frame awaits delivery.
      if (pending && gap >= (pending > 1 ? voice::catchUpMs : voice::frameMs)) {
        uint8_t frame[voice::frameBytes];
        if (!voice::readFrame(sent, frame)) {
          WS_TRACE("pcm.missing", sent, frames);
          abortStream("录音中断，请重录");
          return true;
        }
        // Pace rejected attempts too. The unread slot remains owned until
        // the queue has a copy; overflow or timeout aborts instead of skipping.
        lastFrame = now;
        const bool queued = transportAudio(frame, sizeof(frame));
        traceQueue(now, queued, pending);
        if (!queued) return redraw;
        voice::releaseFrame(sent);
        ++sent;
      }
      if (voice::ready() && sent == frames) {
        if (!send("audio.end")) {
          WS_TRACE("audio.end_failed", sent);
          uploadFailed("网络拥塞，请重试");
        } else {
          WS_TRACE("audio.end", sent, peakBacklog);
          voice::clear();
          enter(Recognizing);
        }
        return true;
      }
    }
    return redraw;
  } else if (phase == Review && elapsed >= reviewMs()) {
    finish("草稿已过期，请重录");
    return true;
  } else if (directPending() && elapsed >= 4000) {
    WS_TRACE("prompt.timeout", phase);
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
  if (timedOut(millis())) return true;
  if (code == "ready" && phase == Starting) {
    WS_TRACE("audio.ready", millis()-since, voice::samples()/voice::frameSamples);
    enter(Streaming);
    lastFrame = since - voice::frameMs;
  } else if (code == "draft" && phase == Recognizing) {
    WS_TRACE("asr.draft", millis()-since);
    review(text);
  } else if (directPending() && (code == "accepted" || code == "queued")) {
    WS_TRACE("prompt.accepted", code == "queued");
    finish(code == "queued" ? "已排队" : "已受理", Cue::Accepted);
  } else if (code == "stale") {
    WS_TRACE("voice.stale", phase);
    transportSend("{\"type\":\"sync\"}");
    finish("会话已更新，请重新选择");
  } else {
    if (code == "forbidden" || code == "unsupported") { WS_TRACE("ack.denied", phase); finish("请核对语音授权"); }
    else if (code == "cancelled" && streamOpen()) { WS_TRACE("ack.cancelled", phase); finish("已取消"); }
    else if (code == "busy") { WS_TRACE("ack.busy", phase); finish("服务繁忙"); }
    else if (code == "bad_audio") { WS_TRACE("ack.bad_audio", phase, sent); finish("音频格式错误"); }
    else if (code == "asr_unavailable") { WS_TRACE("ack.asr_unavailable", phase); finish("转写服务不可用"); }
    else if (code == "invalid") { WS_TRACE("ack.invalid", phase); finish("请求无效"); }
    else if (code == "unknown" || code == "conflict") { WS_TRACE("ack.uncertain", phase); finish("结果不明，请核对原会话"); }
    else return false;
  }
  return true;
}

void draw(dial::Face& face, const char* title) {
  using namespace dial;
  if (discarding) {
    face.text(reviewing() ? "放弃语音草稿？" : "放弃重试？", 0, -87, white, 276);
    face.box(keepButton, panel, cyan);
    face.text(reviewing() ? "继续核对" : "保留录音", 0, keepButton.y, white, 240);
    face.box(discardButton, panel, orange);
    face.text("放弃", 0, discardButton.y, orange, 240);
    return;
  }
  if (reviewing()) {
    const int count = lines.size();
    const int visible = count < settings::historyRows ? count : settings::historyRows;
    for (int i = 0; i < visible; ++i)
      face.text(lines[offset+i].c_str(), 0, (2*i-visible+1)*16, white, 302);
    face.scrollbar(offset, count, 0, muted);
#ifdef VIBERING_WS175C
    if (atEnd()) face.text("长按 PWR 发送", 0, 99, cyan, 240);
    else face.text("上下滑动，读到底再发送", 0, 99, muted, 292, 17);
    drawCancel(face);
#else
    if (!atEnd()) {
      face.text("短按 B 下滚，读到底后长按 B 发送", 0, 106, muted, 292, 17);
      face.text("长按 A 取消", 0, 135, muted, 200, 17);
    } else {
      face.text("长按 B 发送", 0, 106, cyan, 240);
      face.text("长按 A 取消", 0, 139, muted, 200, 17);
    }
#endif
    return;
  }
  if (retrying()) {
    face.text(title, 0, -146, cyan, 206);
    face.text(message ? message : "上传超时", 0, -50, orange, 280, 38);
#ifdef VIBERING_WS175C
    face.text("长按 PWR 重试上传", 0, 4, cyan, 260);
    drawCancel(face);
#else
    face.text("长按 B 重试上传", 0, 4, cyan, 260);
    face.text("长按 A 放弃", 0, 58, muted, 220, 17);
#endif
    return;
  }
  face.text(title, 0, -146, cyan, 206);
  if ((phase == Starting || phase == Streaming) && voice::recording()) {
    face.text(voice::samples() ? "正在录音" : "准备录音", 0, -50, red, 240, 38);
    char timer[32];
    snprintf(timer, sizeof(timer), "%u / %u 秒", unsigned(voice::samples()/voice::sampleRate), unsigned(maxSeconds));
    face.text(timer, 0, 4, white, 220);
#ifdef VIBERING_WS175C
    face.text(latched ? "短按 PWR 结束" : "松开 PWR 结束", 0, 58, white, 252);
    face.text(answering ? "松开后查看草稿" : automatic ? "转写后自动发送" : "转写后确认发送",
              0, 96, muted, 252, 17);
#else
    face.text(latched ? "短按 B 结束" : "松开 B 结束", 0, 58, white, 252);
    face.text(automatic ? "转写后自动发送" : "转写后确认发送", 0, 96, muted, 252, 17);
#endif
  } else {
    const char* label = phase == Starting ? "等待上传" : phase == Streaming ? "上传录音中" :
                        phase == Recognizing ? (automatic ? "转写后自动发送" : "转写中") : phase == Sending ? "等待回执" :
                        phase == Checking ? "查询回执" : message;
    face.text(label, 0, -10, white, 310);
  }
#ifdef VIBERING_WS175C
  if (streamOpen()) drawCancel(face);
#else
  if (streamOpen()) face.text("长按 A 取消", 0, 137, muted, 200, 17);
#endif
}
}  // namespace dictation
