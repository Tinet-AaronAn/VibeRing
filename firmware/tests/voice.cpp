// Host-only: -Ifirmware/include; add the ArduinoJson/src include path for
// Companion protocol tests using the same serializer as the device.
#include "voice.h"
#include "sound_pcm.h"
#include <algorithm>
#include <cassert>
#include <cstring>

namespace {
uint32_t now = UINT32_MAX - 100;
uint32_t millis() { return now; }

constexpr int MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2;
int16_t ram[480000];
int16_t effects[65536];
int16_t musicBuffer[48000];
bool musicAllocated = false;
size_t used = 0, audioBytes = 0;
bool allocated = false, outOfMemory = false;
void* heap_caps_malloc(size_t bytes, int flags) {
  if (bytes < sizeof ram && bytes != 160000) {
    if (outOfMemory) return nullptr;
    if (bytes == sizeof musicBuffer) {
      assert(!musicAllocated);
      musicAllocated = true;
      return musicBuffer;
    }
    const size_t offset = used;
    used += bytes / sizeof(int16_t);
    assert(used <= sizeof(effects)/sizeof(*effects));
    return effects + offset;
  }
  assert(!allocated && (bytes == sizeof ram || bytes == 160000) && flags == 3);
  audioBytes = bytes;
  if (outOfMemory) return nullptr;
  allocated = true;
  return ram;
}
void mbedtls_platform_zeroize(void* ptr, size_t bytes) {
  assert(allocated && ptr == ram && bytes == audioBytes);
  std::memset(ptr, 0, bytes);
}
void heap_caps_free(void* ptr) {
  if (ptr == musicBuffer) {
    assert(musicAllocated);
    musicAllocated = false;
    return;
  }
  assert(allocated && ptr == ram);
  for (size_t i = 0; i < audioBytes / 2; ++i) assert(ram[i] == 0);
  allocated = false;
}

// Run the worker deterministically until it parks. During its timed wait
// the test controls the capture task and loop, without wall-clock sleeps.
using TaskHandle_t = void (*)(void*);
TaskHandle_t task = nullptr;
constexpr int pdPASS = 1, eSetBits = 0;
constexpr uint32_t portMAX_DELAY = UINT32_MAX;
uint32_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
void vTaskDelay(uint32_t ms) { now += ms; }
uint32_t pending = 0;
void (*duringCapture)() = nullptr;
struct Parked {};
int xTaskCreate(TaskHandle_t fn, const char*, int, void*, int, TaskHandle_t* handle) {
  task = *handle = fn;
  return pdPASS;
}
void xTaskNotify(TaskHandle_t target, uint32_t bits, int) {
  assert(target == task);
  pending |= bits;
}
void xTaskNotifyWait(uint32_t, uint32_t, uint32_t* bits, uint32_t timeout) {
  if (bits) {
    if (!pending && timeout == 3200) {
      now += timeout;
      *bits = 0;
      return;
    }
    if (!pending) throw Parked{};
    *bits = pending;
  } else {
    assert(timeout <= 300000);
    duringCapture();
    if (!pending) now += timeout;
  }
  pending = 0;
}
void drain() {
  try { task(nullptr); } catch (Parked&) {}
}
}  // namespace

namespace m5 {
enum class board_t { board_M5StopWatch };
struct M5IOE1_Class { enum { gpio3 = 2 }; };
}
struct {
  m5::board_t getBoard() { return m5::board_t::board_M5StopWatch; }
  struct {
    bool running = false, fail = false;
    size_t played = 0, length = 0;
    uint8_t volume = 0;
    bool isEnabled() { return true; }
    bool isRunning() { return running; }
    void setVolume(uint8_t v) { volume = v; }
    bool playRaw(const int16_t* data, size_t n, unsigned rate, bool stereo, int repeats,
                 int channel, bool replace) {
      assert(data && rate == 16000 && !stereo && repeats == 1 && channel == 0 && replace);
      running = true;
      if (fail) return false;
      ++played;
      length = n;
      return true;
    }
    void end() { running = false; }
  } Speaker;
  struct {
    int shutdowns = 0;
    void digitalWrite(int pin, bool value) {
      assert(pin == 2 && !value);
      ++shutdowns;
    }
  } rail;
  decltype(rail)& getIOExpander(int) { return rail; }
  struct {
    bool enabled = true, fail = false, running = false, reject = false;
    int16_t* queued = nullptr;
    void (*callback)(void*, void*, size_t) = nullptr;
    void setBufferReleaseCallback(void*, decltype(callback) fn) {
      assert(!running);
      callback = fn;
    }
    void setSampleRate(uint32_t hz) { assert(hz == 16000); }
    bool isEnabled() { return enabled; }
    bool isRunning() { return running; }
    bool begin() { running = !fail; return running; }
    bool record(int16_t* ptr, size_t n, uint32_t hz, bool stereo) {
      assert(running && !queued && n == 320 && hz == 16000 && !stereo);
      assert(ptr >= ram && ptr + n <= ram + audioBytes / 2);
      if (reject) return false;
      queued = ptr;
      return true;
    }
    void complete(size_t count = 320) {
      auto ptr = queued;
      assert(ptr && count <= 320);
      queued = nullptr;
      std::fill_n(ptr, count, 42);
      callback(nullptr, ptr, count);
    }
    void end() {
      if (queued) queued[0] = 99;  // A partial block, never publish it.
      queued = nullptr;
      running = false;
    }
  } Mic;
} M5;

#define VOICE_HOST_TEST
#include "../src/voice.cpp"
#include "../src/sound.cpp"

#if __has_include(<ArduinoJson.h>)
#include <ArduinoJson.h>
#include <string>
#include <vector>
using String = std::string;
namespace lgfx {
struct FontMetrics { int x_advance; };
namespace fonts {
struct {
  bool updateFontMetric(FontMetrics* metric, unsigned cp) {
    metric->x_advance = cp < 128 ? 12 : 24;
    return cp != 0xfffe;
  }
} efontCN_24;
}
}
namespace dial {
enum { cyan, white, muted, orange, red };
struct Face {
  String body, hint;
  int first = 0, count = 0;
  void text(const char* text, int, int y, int, int, int = 24) {
    (y > 90 ? hint : body) += text;
  }
  void scrollbar(int start, int total, int, int) {
    first = start;
    count = total;
  }
};
}
namespace {
unsigned esp_random() {
  static unsigned seq;
  return ++seq;
}
std::vector<JsonDocument> messages;
size_t frames;
bool congested;
String rejectType;
bool transportSend(const String& text) {
  JsonDocument msg;
  assert(!deserializeJson(msg, text));
  if (msg["type"] == rejectType) return false;
  messages.emplace_back(std::move(msg));
  return true;
}
bool transportAudio(const uint8_t* data, size_t length) {
  assert(messages.back()["type"] == "audio.start" && length == 640);
  if (congested) return false;
  for (size_t i = 0; i < length; i += 2) assert(data[i] == 42 && data[i+1] == 0);
  ++frames;
  return true;
}
}
#include "../src/dictation.cpp"

namespace {
String streamId;
void openStream(bool forAnswer = false, uint16_t seconds = 30, bool automatic = false, bool toggle = false) {
  dictation::cancel();
  drain();
  frames = 0;
  messages.clear();
  dictation::start("s-1", "T_2", forAnswer, seconds, automatic, toggle);
  assert(messages.size() == 1 && messages[0].size() == 4);
  assert(messages[0]["type"] == "audio.start");
  assert(messages[0]["task"] == "s-1" && messages[0]["turn"] == "T_2");
  streamId = messages[0]["id"].as<String>();
  assert(!streamId.empty() && streamId.size() <= 64);
}

void dictate(bool forAnswer = false, bool automatic = false) {
  openStream(forAnswer, 30, automatic);
  duringCapture = [] {
    for (int i = 0; i < 50; ++i) M5.Mic.complete();
    assert(!dictation::receive("other", "ready", ""));
    assert(!dictation::receive(streamId, "draft", "early"));
    dictation::poll(false);  // Release before ready.
    assert(frames == 0 && messages.size() == 1);
    assert(dictation::receive(streamId, "ready", ""));
    assert(!dictation::receive(streamId, "ready", ""));
    for (int i = 0; i < 50; ++i) {
      dictation::poll(false);
      dictation::poll(false);
      assert(frames == size_t(i+1));
      now += 20;
    }
  };
  drain();
  assert(!allocated && messages.size() == 2 && messages[1].size() == 3);
  assert(messages[1]["type"] == "audio.end" && messages[1]["id"] == streamId);
  assert(messages[1]["frames"] == 50);
}

void extendedVoice() {
  using namespace dictation;
  for (uint16_t seconds : {120, 300}) {
    openStream(false, seconds, true, true);
    assert(audioBytes == 160000);
    duringCapture = [] {
      assert(receive(streamId, "ready", ""));
      size_t redraws = 0;
      const size_t total = maxSeconds * 50;
      for (size_t n = 0; n < total; ++n) {
        M5.Mic.complete();
        now += 20;
        congested = n >= 250 && n < 300;
        redraws += poll(false);  // Releasing B does not stop toggle mode.
        if (n == 100) {
          dial::Face face;
          draw(face, "录音");
          assert(face.body.find("2 / ") != String::npos && face.body.find("短按 B 结束") != String::npos);
        }
        poll(false);  // Catch up after congestion.
      }
      assert(redraws <= maxSeconds + 2u && frames == total);
    };
    drain();
    assert(!allocated && messages.size() == 2 && messages[1]["frames"] == seconds*50);
    const String text(4096, 'x');
    now += 36000;
    assert(receive(streamId, "draft", text) && directPending() && !reviewing());
    assert(!receive(streamId, "draft", text) && messages.size() == 3);
    assert(messages[2]["type"] == "prompt" && messages[2]["text"] == text);
    assert(receive(messages[2]["id"].as<String>(), "accepted", ""));
    cancel();
  }
  openStream(false, 30, false, true);
  duringCapture = [] {
    settings::Keys keys;
    assert(receive(streamId, "ready", ""));
    auto press = [&](bool a, bool b, bool touch = false) {
      now += 50;
      M5.Mic.complete();
      gesture(keys, now, a, b, touch, 0, 0);
      poll(b);
    };
    press(false,true); press(false,false);
    press(true,true); press(false,true); press(false,false);
    press(false,true,true); press(false,false);
    assert(voice::recording());
    press(false,true); press(false,false);
    assert(!voice::recording() && messages.back()["type"] == "audio.end");
  };
  drain();
  assert(receive(streamId, "draft", String(1000, 'a')) && reviewing() && !canSend());
  for (int i = 0; i < 10; ++i) scroll(settings::Event::NextPage);
  assert(canSend());
  cancel();
  for (const auto& invalid : {String(), String("   "), String(4097,'a'), String("a\0b",3)}) {
    dictate(false, true);
    assert(receive(streamId, "draft", invalid) && messages.size() == 2 && !directPending());
    cancel();
  }
  dictate(true, true);
  assert(receive(streamId, "draft", "答题") && answerDraft() && messages.size() == 2);
  cancel();
  openStream(false, 300, true);
  duringCapture = [] {
    assert(receive(streamId, "ready", ""));
    for (int i = 0; i < 250; ++i) M5.Mic.complete();
    poll(true);
  };
  drain();
  assert(!allocated && !retrying() && messages.back()["type"] == "audio.cancel");
  assert(!receive(streamId, "draft", "late"));
  cancel();
}

void protocol() {
  using namespace dictation;
  using settings::Event;
  start("", "t");
  start("bad id", "t");
  start("s", String(65, 't'));
  assert(!active() && messages.empty());
  now = UINT32_MAX - 2000;
  dictate();
  assert(receive(streamId, "draft", "未发送草稿"));
  now += 59999;
  assert(canSend());
  ++now;
  confirm();
  assert(!canSend() && messages.size() == 2 && poll(true));
  assert(!reviewing() && resultMessage() && !directPending());
  cancel();
  dictate(true);
  assert(receive(streamId, "draft", "语音回答") && !canSend());
  assert(answerDraft() && !strcmp(answerDraft(), "语音回答"));
  confirm();
  assert(messages.size() == 2 && !directPending());
  cancel();
  assert(!answerDraft() && !receive(streamId, "draft", "late"));
  dictate(true);
  const auto cancelled = streamId;
  cancel();
  assert(!receive(cancelled, "draft", "discarded"));
  now = UINT32_MAX - 400;
  dictate();
  assert(!receive(cancelled, "draft", "wrong question") && !answerDraft());
  String original;
  for (int i = 0; i < 500; ++i) original += (i / 12) % 2 ? "试" : "测";
  assert(receive(streamId, "draft", original) && reviewing());
  assert(!receive(streamId, "draft", "different"));
  confirm();
  assert(!canSend() && messages.size() == 2);
  auto screen = [] {
    dial::Face face;
    draw(face, "01 会话标题");
    return face;
  };
  // Five 12-character lines, with controls below, no title or identifiers.
  const size_t rowBytes = 12 * strlen("测");
  scroll(Event::Older);
  assert(screen().body == original.substr(0, 5*rowBytes));
  assert(screen().hint.find("读到底后长按 B 发送") != String::npos);
  assert(screen().hint.find("长按 A 取消") != String::npos);
  scroll(Event::NextPage);
  assert(screen().first == 5);
  scroll(Event::PrevPage);
  assert(screen().first == 0);

  settings::Keys keys;
  auto sample = [&](bool b, Event expected) {
    now += 100;
    const auto event = gesture(keys, now, false, b, false, 0, 0);
    assert(event == expected);
    if (event == Event::Confirm) confirm();
    else scroll(event);
  };
  sample(false, Event::None);
  for (int i = 1; i <= 37; ++i) {
    assert(!canSend());
    sample(true, Event::None);
    // Holding before reaching the end cannot send, even one line from it.
    if (i == 37) {
      for (int j = 0; j < 10; ++j) sample(true, Event::None);
      sample(false, Event::None);
      assert(screen().first == 36 && !canSend() && messages.size() == 2);
      sample(true, Event::None);
    }
    sample(false, Event::ClickB);
    const auto face = screen();
    assert(face.first == i && face.count == 42);
    assert(face.body == original.substr(i*rowBytes, 5*rowBytes));
  }
  assert(canSend() && messages.size() == 2);
  assert(screen().hint == "长按 B 发送长按 A 取消");
  scroll(Event::Older);
  confirm();
  assert(!canSend() && messages.size() == 2);
  scroll(Event::Newer);
  sample(true, Event::None);
  sample(false, Event::None);
  assert(canSend() && messages.size() == 2);
  sample(true, Event::None);
  for (int i = 0; i < 7; ++i) sample(true, Event::None);
  assert(messages.size() == 2);
  sample(true, Event::Confirm);
  confirm();
  assert(messages.size() == 3 && messages[2].size() == 5 && directPending());
  const String prompt = messages[2]["id"].as<String>();
  assert(prompt != streamId && messages[2]["type"] == "prompt");
  assert(messages[2]["text"] == original && messages[2]["task"] == "s-1" && messages[2]["turn"] == "T_2");
  assert(!receive(streamId, "accepted", ""));
  cancel();  // A after sending cannot retract the prompt or erase its ID.
  assert(directPending() && messages.size() == 3);
  now += 3999; poll(false);
  assert(messages.size() == 3);
  ++now; poll(false);
  assert(messages.size() == 4 && messages[3].size() == 2);
  assert(messages[3]["type"] == "result" && messages[3]["id"] == prompt);
  cancel();
  assert(directPending() && messages.size() == 4);
  assert(receive(prompt, "unknown", "") && !directPending());
  now += 8000; poll(false);
  assert(messages.size() == 4 && !active());

  dictate();
  assert(receive(streamId, "draft", "a\r\n\"b\"\\c"));
  assert(canSend() && screen().body == "a\"b\"\\c");
  assert(screen().hint == "长按 B 发送长按 A 取消");
  confirm();
  assert(messages[2]["text"] == "a\r\n\"b\"\\c");
  cancel();
  assert(receive(messages[2]["id"].as<String>(), "queued", ""));
  assert(!strcmp(resultMessage(), "已排队"));
  now += 4000; poll(false);
  assert(messages.size() == 3 && !active());

  dictate();
  assert(receive(streamId, "draft", "late ack"));
  confirm();
  const String late = messages[2]["id"].as<String>();
  cancel();
  now += 4000; poll(false);
  cancel();
  assert(messages.size() == 4 && messages[3]["id"] == late);
  assert(receive(late, "accepted", "") && !strcmp(resultMessage(), "已受理"));
  assert(!receive(late, "accepted", ""));
  dictate();
  assert(receive(streamId, "draft", "offline"));
  confirm();
  leaveSession();
  now += 4000; poll(false);
  assert(!active() && messages.size() == 3);
  assert(!receive(messages[2]["id"].as<String>(), "accepted", ""));

  dictate();
  assert(receive(streamId, "draft", "timeout"));
  confirm();
  now += 4000; poll(false);
  now += 4000; poll(false);
  assert(!directPending() && messages.size() == 4 && messages[3]["type"] == "result");
  assert(!receive(messages[2]["id"].as<String>(), "accepted", ""));
  dictate();
  assert(receive(streamId, "draft", "prompt rejected"));
  rejectType = "prompt";
  confirm();
  rejectType.clear();
  now += 4000; poll(false);
  assert(messages.size() == 2 && !active());

  dictate();
  assert(receive(streamId, "draft", String(4097, 'x')) && !reviewing());
  confirm();
  assert(messages.size() == 2);
  cancel();
  assert(!active() && messages.size() == 2);
  dictate();
  assert(receive(streamId, "draft", "    \n") && !reviewing());
  dictate();
  assert(receive(streamId, "draft", "abc😀") && !reviewing());
  // Transcription has its own deadline after audio.end; past 20 s from stop
  // is fine while still waiting for the draft.
  now = UINT32_MAX - 1500;
  dictate();
  now += 34979;
  poll(false);
  assert(protectedInput() && messages.size() == 2);
  ++now;
  assert(poll(false) && !protectedInput());
  assert(messages.size() == 3 && messages.back()["type"] == "audio.cancel");
  assert(!receive(streamId, "draft", "late"));
  assert(!strcmp(resultMessage(), "转写超时，请重录"));

  dictate();
  now += 34980;
  assert(receive(streamId, "draft", "late before poll") && !reviewing());
  assert(messages.size() == 3 && messages.back()["type"] == "audio.cancel");

  // Touch, A click, B click and A+B must not exit or arm a send. This
  // covers the old invisible Back target as well as the waiting state.
  dictate();
  settings::Keys guarded;
  auto press = [&](bool a, bool b, bool touch, Event expected = Event::None) {
    now += 100;
    assert(gesture(guarded, now, a, b, touch, 0, 145) == expected);
  };
  for (int stage = 0; stage < 2; ++stage) {
    if (stage) {
      assert(receive(streamId, "draft", "一条消息"));
      guarded.drain();
    }
    press(false,false,false);
    press(false,false,true);
    press(false,false,false);
    press(true,false,false);
    press(false,false,false);
    press(false,true,false);
    press(false,false,false);
    for (int i = 0; i < 10; ++i) press(true,true,false);
    press(false,true,false);
    press(false,false,false);
    assert(protectedInput() && reviewing() == bool(stage) && messages.size() == 2);
  }
  for (int i = 0; i < 6; ++i) press(true,false,false);
  press(true,false,false, Event::LongA);
  cancel();
  assert(!active() && messages.size() == 2);

  // A long recording stall must not permanently lose upload pacing: catch
  // up on following loops instead of resetting the frame clock to now.
  openStream();
  duringCapture = [] {
    for (int i = 0; i < 40; ++i) M5.Mic.complete();
    assert(receive(streamId, "ready", ""));
    poll(false);
    assert(frames == 1);
    now += 600;  // e.g. a full-screen redraw during recording
    poll(false);
    assert(frames == 2);
    for (int i = 0; i < 29; ++i) poll(false);
    assert(frames == 31);
    for (int i = 0; i < 9; ++i) {
      now += 20;
      poll(false);
    }
    assert(frames == 40 && messages.size() == 2 && messages.back()["type"] == "audio.end");
  };
  drain();
  assert(!allocated && messages.size() == 2 && messages.back()["frames"] == 40);
  cancel();
  assert(!active());

  // Upload timeout keeps the captured audio and offers an explicit retry.
  openStream();
  duringCapture = [] {
    for (int i = 0; i < 3; ++i) M5.Mic.complete();
    settings::Keys keys;
    poll(false);
    assert(gesture(keys, now, false, false, false, 0, 0) == Event::None);
    assert(gesture(keys, now, false, false, true, 0, 145) == Event::None);
    now += 4500;
    poll(false);
    assert(protectedInput() && receive(streamId, "ready", ""));
    poll(false);
    assert(frames == 1 && messages.size() == 1);
    assert(gesture(keys, now, false, false, true, 0, 145) == Event::None);
    now += 15499;
    poll(false);
    assert(protectedInput() && messages.size() == 1);
    ++now;
    assert(poll(false) && protectedInput() && retrying());
  };
  drain();
  assert(retrying() && protectedInput() && active() && !reviewing());
  assert(resultMessage() == nullptr);
  assert(voice::ready() && allocated && voice::samples() == 3 * voice::frameSamples);
  assert(messages.size() == 2 && messages.back()["type"] == "audio.cancel" &&
         messages.back()["id"] == streamId);
  {
    dial::Face face;
    draw(face, "01 会话");
    assert(face.body.find("上传超时") != String::npos);
    assert(face.body.find("长按 B 重试上传") != String::npos);
    assert(face.body.find("长按 A 放弃") != String::npos);
  }
  assert(!receive(streamId, "draft", "late"));
  settings::Keys retryKeys;
  assert(gesture(retryKeys, now, false, false, false, 0, 0) == Event::None);
  now += 100;
  assert(gesture(retryKeys, now, false, true, false, 0, 0) == Event::None);
  for (int i = 0; i < 7; ++i) {
    now += 100;
    assert(gesture(retryKeys, now, false, true, false, 0, 0) == Event::None);
  }
  now += 100;
  assert(gesture(retryKeys, now, false, true, false, 0, 0) == Event::Confirm);
  retry();
  assert(!retrying() && protectedInput());
  assert(messages.size() == 3 && messages.back()["type"] == "audio.start");
  const String retryId = messages.back()["id"].as<String>();
  assert(retryId != streamId && messages.back()["task"] == "s-1" &&
         messages.back()["turn"] == "T_2");
  assert(receive(retryId, "ready", ""));
  for (int i = 0; i < 3; ++i) {
    poll(false);
    now += 20;
  }
  drain();
  assert(!allocated && messages.size() == 4 && messages.back()["type"] == "audio.end" &&
         messages.back()["id"] == retryId && messages.back()["frames"] == 3);
  assert(!receive(streamId, "draft", "stale"));
  assert(receive(retryId, "draft", "重试成功") && reviewing());
  cancel();
  assert(!active() && !allocated);

  // Releasing before ready still keeps the recording when upload times out,
  // and long A discards it from the retry screen.
  openStream();
  duringCapture = [] {
    for (int i = 0; i < 2; ++i) M5.Mic.complete();
    poll(false);
    now += 20000;
    assert(poll(false) && protectedInput() && retrying());
  };
  drain();
  assert(voice::ready() && allocated);
  assert(messages.size() == 2 && messages.back()["type"] == "audio.cancel");
  settings::Keys discardKeys;
  assert(gesture(discardKeys, now, false, false, false, 0, 0) == Event::None);
  now += 100;
  assert(gesture(discardKeys, now, true, false, false, 0, 0) == Event::None);
  for (int i = 0; i < 5; ++i) {
    now += 100;
    assert(gesture(discardKeys, now, true, false, false, 0, 0) == Event::None);
  }
  now += 100;
  assert(gesture(discardKeys, now, true, false, false, 0, 0) == Event::LongA);
  cancel();
  drain();
  assert(!active() && !allocated && !retrying());

  dictate();
  press(false,false,false);
  for (int i = 0; i < 6; ++i) press(true,false,false);
  press(true,false,false, Event::LongA);
  cancel();
  assert(!active() && messages.size() == 3 && messages.back()["type"] == "audio.cancel");

  openStream();
  cancel();
  assert(messages.size() == 2 && messages[1]["type"] == "audio.cancel" && messages[1]["id"] == streamId);
  assert(!receive(streamId, "ready", ""));
  openStream();
  now += 10000; poll(true);
  assert(!frames && messages.back()["type"] == "audio.cancel");
  openStream();
  assert(receive(streamId, "stale", ""));
  assert(messages.back()["type"] == "sync");
  openStream();
  duringCapture = [] {
    assert(receive(streamId, "ready", ""));
    M5.Mic.complete();
    congested = true;
    poll(true);
    congested = false;
    poll(false);
  };
  drain();
  assert(!allocated && !frames && messages.size() == 2 && messages[1]["type"] == "audio.cancel");
  openStream();
  duringCapture = [] {
    assert(receive(streamId, "ready", ""));
    M5.Mic.complete();
    rejectType = "audio.end";
    poll(false);
    rejectType.clear();
  };
  drain();
  assert(allocated && retrying() && frames == 1 && messages.size() == 2 &&
         messages[1]["type"] == "audio.cancel");
  cancel();
  drain();
  assert(!allocated && !active());
  openStream();
  duringCapture = [] {
    assert(receive(streamId, "ready", ""));
    for (int i = 0; i < 1500; ++i) {
      M5.Mic.complete();
      now += 20;
      poll(true);
    }
  };
  drain();
  assert(!allocated && frames == 1500 && messages.size() == 2 && messages[1]["frames"] == 1500);
  cancel();
}
}
#endif

int main() {
  using namespace voice;
  poll(); stop(); clear();
  assert(!task && !allocated && !recording() && !ready() && !data());
  M5.Mic.enabled = false;
  assert(!begin());
  M5.Mic.enabled = true;
  outOfMemory = true;
  assert(!begin() && !task);
  outOfMemory = false;
  assert(begin());
  clear(); drain();
  assert(!allocated && M5.rail.shutdowns == 0);
  assert(begin());
  stop(); drain();
  assert(!allocated && !ready() && M5.rail.shutdowns == 0);
  M5.Mic.fail = true;
  assert(begin());
  drain(); poll(); drain();
  assert(!allocated && !recording() && !ready() && M5.rail.shutdowns == 1);
  M5.Mic.fail = false;

  assert(begin() && !begin());
  duringCapture = [] {
    uint8_t frame[640];
    assert(!readFrame(0, frame));
    M5.Mic.complete();
    assert(samples() == 320 && !data());
    ram[0] = -2;
    assert(readFrame(0, frame) && frame[0] == 0xfe && frame[1] == 0xff);
    assert(!readFrame(1, frame));
    stop();
    M5.Mic.complete();  // A late callback must not extend the retained data.
  };
  drain(); poll();
  assert(!M5.Mic.running && ready() && samples() == 320 && data()[319] == 42);
  assert(!begin());
  clear(); clear();
  assert(!data() && !samples() && !ready() && !begin());
  drain();
  assert(!allocated);

  assert(begin());
  duringCapture = [] { M5.Mic.complete(); clear(); };
  drain();
  assert(!allocated && !M5.Mic.running && !samples());

  assert(begin());
  duringCapture = [] { for (int i = 0; i < 1500; ++i) M5.Mic.complete(); };
  drain(); poll();
  assert(ready() && !M5.Mic.running && samples() == 480000 && data()[479999] == 42);
  uint8_t frame[640];
  assert(readFrame(1499, frame) && !readFrame(1500, frame));
  clear(); drain();

  assert(begin());
  duringCapture = [] { M5.Mic.complete(); };  // Stalled I2S, no loop, millis wraps.
  drain();
  assert(!M5.Mic.running);
  poll();
  assert(ready() && samples() == 320);
  clear(); drain();
  assert(!allocated && M5.rail.shutdowns == 5);

  assert(begin());
  now += 30000;  // Don't open the microphone for an expired request.
  drain(); poll(); drain();
  assert(!allocated && M5.rail.shutdowns == 5);

  assert(begin());
  duringCapture = [] {
    M5.Mic.reject = true;
    M5.Mic.complete();
    M5.Mic.reject = false;
  };
  drain(); poll(); drain();
  assert(!ready() && !allocated);

  assert(begin());
  duringCapture = [] {
    // Synthetic short completion: do not expose a partial frame while live.
    M5.Mic.complete(7);
    uint8_t partial[640];
    assert(!readFrame(0, partial));
    stop();
    assert(readFrame(0, partial) && partial[12] == 42);
    for (size_t i = 14; i < sizeof(partial); ++i) assert(partial[i] == 0);
    clear();
  };
  drain();
  assert(!allocated);

  // The same worker stops the PA before Mic.begin, never interrupts its
  // timed wait for an effect, and can play the stop cue after Mic.end.
  using sound::Cue;
  voice::output(Cue::Step, 80);
  assert(begin(140));
  duringCapture = [] {
    assert(!M5.Speaker.running && M5.Speaker.played == 1 && M5.Speaker.volume == 140);
    assert(M5.Speaker.length == sound::phrase(Cue::Record).samples());
    voice::output(Cue::Waiting, 150);
    assert(!pending);
    M5.Mic.complete();
    stop();
    voice::output(Cue::Stop, 140);
    clear();
  };
  drain();
  assert(!allocated && !M5.Mic.running && !M5.Speaker.running && !sound::powered());
  assert(M5.Speaker.played == 2 && M5.Speaker.length == sound::phrase(Cue::Stop).samples());
  M5.Speaker.fail = true;
  voice::output(Cue::Step, 80);
  drain();
  assert(!sound::powered() && !M5.Speaker.running);
  M5.Speaker.fail = false;

  auto expect = [](uint32_t at, bool wifi, bool online, Cue cue) {
    const auto before = M5.Speaker.played;
    sound::tick(at, wifi, online, false);
    drain();
    assert(M5.Speaker.played == before + (cue != Cue::Silent));
    if (cue != Cue::Silent) assert(M5.Speaker.length == sound::phrase(cue).samples());
  };
  sound::configure(sound::Full, sound::defaultVolume);
  sound::play(Cue::Boot);
  expect(UINT32_MAX - 2700, false, false, Cue::Boot);
  assert(!musicAllocated && M5.Speaker.volume == 255 && sound::recordVolume() == 255);
  expect(100, true, true, Cue::Silent);
  expect(299, true, true, Cue::Silent); // connections wait through the final chord
  expect(501, true, true, Cue::Wifi);
  expect(801, true, true, Cue::Online);
  expect(1200, false, false, Cue::Silent);
  expect(1500, true, true, Cue::Silent);  // short reconnect
  sound::play(Cue::Reply);
  sound::play(Cue::Waiting);
  sound::play(Cue::Done);
  expect(1600, true, true, Cue::Waiting);
  sound::play(Cue::Reply);
  expect(2100, true, true, Cue::Reply);
  sound::play(Cue::Reply);
  expect(2500, true, true, Cue::Silent);
  const uint8_t expectedVolumes[] = {90, 145, 205, 255};
  static_assert(sound::volumeLevels == 4, "Preserve three previous levels plus maximum");
  for (uint8_t level = 0; level < sound::volumeLevels; ++level) {
    sound::configure(sound::Full, level);
    sound::play(Cue::Preview);
    expect(2600 + level * 100, true, true, Cue::Preview);
    assert(M5.Speaker.volume == expectedVolumes[level]);
  }
  sound::configure(sound::AlertsOnly, 0);
  assert(!sound::recordVolume());
  sound::play(Cue::Step);
  expect(3000, true, true, Cue::Silent);
  sound::play(Cue::Error);
  expect(3100, true, true, Cue::Error);
  assert(M5.Speaker.volume == 90);
  const auto before = now;
  sound::farewell(UINT32_MAX - 2000);
  assert(!sound::farewellFinished(1200)); // pending, even across millis wrap
  assert(sound::farewellFinished(1500));  // bounded fallback if the worker stalls
  drain();
  assert(sound::farewellFinished(1200) && now-before == sound::musicMs + 65);
  assert(!musicAllocated && !M5.Speaker.running && M5.Speaker.length == 48000);
  M5.Speaker.fail = true;
  sound::farewell(4000);
  drain();
  assert(!musicAllocated && sound::farewellFinished(4001));
  M5.Speaker.fail = false;
  sound::configure(sound::Off, sound::defaultVolume);
  sound::farewell(4500);
  assert(sound::farewellFinished(4500) && !pending);
  sound::play(Cue::Boot);
  sound::play(Cue::Preview);
  sound::play(Cue::Waiting);
  expect(5000, false, false, Cue::Silent);

#if __has_include(<ArduinoJson.h>)
  protocol();
  extendedVoice();
#endif
  assert(!begin(0, 60));
  assert(begin(0, 300));
  duringCapture = [] {
    uint8_t data[frameBytes];
    for (size_t i = 0; i < 15000; ++i) {
      assert(M5.Mic.queued == ram + (i % 250) * frameSamples);
      M5.Mic.complete();
      ram[(i % 250) * frameSamples] = int16_t(i);
      if (i < 100) continue;
      const size_t n = i - 100;
      releaseFrame(n + 1);  // An out-of-order release must not discard n.
      assert(readFrame(n, data) && data[0] == uint8_t(n) && data[1] == uint8_t(n >> 8));
      releaseFrame(n);
      assert(!readFrame(n, data));
    }
  };
  drain(); poll();
  assert(ready() && !data() && samples() == 300 * sampleRate && !failedCapture());
  clear(); drain();
  assert(!allocated);
}
