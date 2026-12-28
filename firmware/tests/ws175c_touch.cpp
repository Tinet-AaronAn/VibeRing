// Host test: exercise the controller with no A key and no board dependencies.
#define VIBERING_WS175C
#define VOICE_HOST_TEST
#include "questions.h"
#include "voice.h"
#include <cassert>

using String = std::string;
using settings::Event;
static uint32_t now;
static uint32_t millis() { return now; }
static unsigned esp_random() { return 1; }
static String sentMessage;
static bool transportSend(const String& text) { sentMessage = text; return true; }
static bool transportAudio(const uint8_t*, size_t) { return true; }
namespace sound {
void play(Cue) {}
uint8_t recordVolume() { return 0; }
}
namespace voice {
static bool running;
bool begin(uint8_t, uint16_t) { return running = true; }
bool recording() { return running; }
bool ready() { return !running; }
void stop() { running = false; }
void clear() { running = false; }
void poll() {}
bool failedCapture() { return false; }
size_t samples() { return 0; }
bool readFrame(size_t, uint8_t (&)[frameBytes]) { return false; }
void releaseFrame(size_t) {}
}
namespace lgfx {
struct FontMetrics { int x_advance; };
namespace fonts {
struct {
  bool updateFontMetric(FontMetrics* m, unsigned) { m->x_advance = 12; return true; }
} efontCN_24;
}
}
namespace dial {
enum { white, cyan, muted, red, orange, panel };
struct Face {
  Box target{};
  void box(Box b, int, int) { target = b; }
  void text(const char*, int, int, int, int, int = 24) {}
  void scrollbar(int, int, int, int) {}
};
}
#include "../src/dictation.cpp"

static void voiceInput() {
  using namespace dictation;
  dial::Face face;
  start("s", "t", false, 30, true);
  draw(face, "录音");
  const auto b = face.target;
  assert(b.w && touchCancel(b.x,b.y) && !touchCancel(b.x,b.y-b.h));
  assert(receive(id, "ready", "") && voice::recording());
  // Cancel before processing a simultaneous PWR release.
  if (touchCancel(b.x,b.y)) cancel();
  poll(false);
  assert(!active() && !touchCancel(b.x,b.y) && sentMessage.find("audio.cancel") != String::npos);

  start("s", "t");
  assert(receive(id, "ready", ""));
  poll(false);
  assert(phase == Recognizing && touchCancel(b.x,b.y));
  assert(receive(id, "draft", String(200, 'x')) && !canSend());
  settings::Keys keys;
  auto input = [&](bool pwr, bool down, int y = 0) {
    return gesture(keys, now += 50, false, pwr, down, b.x, y);
  };
  input(false,false);
  input(false,true,b.y);
  input(false,true,0);
  assert(input(false,false) == Event::Newer);  // Swipe from Cancel.
  input(false,true,0);
  input(false,true,b.y);
  assert(input(false,false) == Event::Older);  // Swipe across Cancel.
  input(false,true,b.y);
  assert(input(false,false) == Event::LongA);
  scroll(Event::NextPage);
  assert(canSend());
  auto swipeBack = [&] {
    gesture(keys, now+=50, false, false, true, -40, 0);
    gesture(keys, now+=50, false, false, true, 66, 4);
    return input(false,false);
  };
  assert(swipeBack() == Event::Cancel && discarding && !canSend());
  confirm();
  assert(reviewing() && !directPending());
  assert(swipeBack() == Event::Cancel && !discarding && canSend());
  confirm();
  assert(directPending() && !touchCancel(b.x,b.y));
  now += 4000;
  poll(false);
  assert(phase == Checking && !touchCancel(b.x,b.y));
  now += 4000;
  poll(false);
  assert(resultMessage() && !touchCancel(b.x,b.y));
  cancel();

  start("s", "t", true);
  poll(false);
  now += 20000;
  poll(false);
  assert(retrying() && touchCancel(b.x,b.y));
  input(true,false);
  input(true,true);
  for (int i = 0; i < 20; ++i) assert(input(true,false) == Event::None);
  input(false,false);
  input(false,true,b.y);
  assert(input(false,false) == Event::LongA);
  cancel();
}

static void answerInput() {
  using namespace questions;
  now = 1000;
  Items items(2);
  auto& q = items[0];
  q.prompt.assign(400, 'a');
  q.longPrompt = q.multi = true;
  q.options.resize(4);
  q.options[3].expand = true;
  q.options[3].label.assign(400, 'b');
  items[1].prompt = "Other?";
  Form form;
  form.open(items, [](uint16_t) { return 8; }, "test");
  auto tap = [&](dial::Box b) { return form.input(items, Event::Tap, b.x, b.y, now); };
  auto key = [&](Event e) { return form.input(items, e, 0, 0, now); };
  assert(form.page == Page::Prompt && form.reader.scrollable());
  // Dwell alone never advances a scrollable prompt; reaching its bottom does.
  form.tick(items, now, false, false, 0, 0, true);
  form.reader.scroll.step(100000);
  assert(form.reader.atEnd());
  assert(!form.tick(items, now += 20, true, true, 10, 10, true));
  assert(form.tick(items, now += 20, false, false, 0, 0, true));
  assert(form.page == Page::Choices && form.focus == 0 && form.answers[0].mask == 0);
  // Tap the centered card toggles a multi-select checkbox in place.
  assert(tap(dial::questionRow(0)) == Effect::Changed);
  assert(form.answers[0].mask == 1 && form.page == Page::Choices);
  // Scroll the wheel to the More row, then activate it with PWR.
  form.wheel.select(4, false);
  form.tick(items, now += 16, false, false, 0, 0, true);
  assert(form.focus == 4);
  key(Event::ClickB);
  assert(form.page == Page::More && form.focus == 0);
  key(Event::ClickB);  // 重读题目
  assert(form.page == Page::Prompt && form.rereading);
  key(Event::LongA);
  assert(form.page == Page::Choices && form.focus == 0);
  // An expanded option opens its full text before selecting.
  form.wheel.select(3, false);
  form.tick(items, now += 16, false, false, 0, 0, true);
  assert(form.focus == 3);
  key(Event::ClickB);
  assert(form.page == Page::OptionText && !form.answers[0].selected(3));
  form.reader.scroll.step(100000);
  form.tick(items, now += 16, false, false, 0, 0, true);
  form.tick(items, now += 16, false, false, 0, 0, true);
  assert(form.page == Page::Choices && form.focus == 3 && form.answers[0].mask == 9);
  // More -> voice -> transcript draft. Back asks before discarding a draft.
  form.focus = 4;
  form.wheel.select(4, false);
  key(Event::ClickB);
  assert(form.page == Page::More);
  key(Event::ClickA);
  key(Event::ClickB);
  assert(form.page == Page::Voice);
  form.transcribed(items, "draft", now);
  assert(form.page == Page::Draft && form.reader.atEnd());
  key(Event::LongA);
  assert(form.discardDraft && !form.draft.empty());
  key(Event::LongA);
  assert(!form.discardDraft && form.page == Page::Draft && !form.draft.empty());
  tap(dial::draftAction(0));
  assert(form.page == Page::Choices && form.answers[0].custom == "draft" &&
         form.answers[0].mask == 9 && form.focus == 5);
  // Next question (no options): skip via the wheel action rows.
  key(Event::ClickB);
  assert(form.index == 1 && form.page == Page::Prompt);
  form.tick(items, now, false, false, 0, 0, true);
  form.tick(items, now += approval::readDwellMs, false, false, 0, 0, true);
  assert(form.page == Page::Choices && form.focus == 0);
  key(Event::ClickA);
  key(Event::ClickB);  // 跳过本题
  assert(form.answers[1].skipped && form.focus == 3);
  // All answers are valid and the last question's final row is Submit; only a
  // hold may send, so a short PWR press is blocked.
  assert(form.page == Page::Choices && form.index == 1 && form.focus == 3 &&
         form.canSubmit(items));
  assert(key(Event::ClickB) == Effect::Blocked && form.canSubmit(items));
  key(Event::LongA);
  assert(form.page == Page::Prompt && form.index == 0);
  key(Event::LongA);  // has draft -> Exit dialog
  assert(form.page == Page::Exit);
  assert(tap(dial::answerRow(1)) == Effect::Close);
}


int main() {
  voiceInput();
  answerInput();
}
