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
  // Waiting never advances. A drag that starts at the top and reaches the
  // bottom also stays on the reading page; a fresh swipe from the bottom or
  // a short PWR press at the end enters choices.
  form.tick(items, now, false, false, 0, 0, true);
  form.tick(items, now += 5000, false, false, 0, 0, true);
  assert(form.page == Page::Prompt);
  form.tick(items, now += 16, true, false, 10, 10, true);
  form.reader.scroll.step(100000);
  assert(form.reader.atEnd());
  assert(!form.tick(items, now += 20, true, true, 10, 10, true));
  assert(!form.tick(items, now += 20, false, false, 0, 0, true));
  assert(form.page == Page::Prompt && !form.readerSwipeReady());
  form.tick(items, now += 16, true, false, 100, 100, true);
  assert(form.readerSwipeReady());
  form.tick(items, now += 16, false, false, 0, 0, true);
  assert(form.input(items, Event::ClickB, 0, 0, now) == Effect::Changed);
  assert(form.page == Page::Choices && form.focus == 0 && form.answers[0].mask == 0);
  // Tap the centered card toggles a multi-select checkbox in place.
  assert(tap(dial::questionRow(0)) == Effect::Changed);
  assert(form.answers[0].mask == 1 && form.page == Page::Choices);
  assert(form.navigate(items,false)==Effect::Changed && form.rereading);
  key(Event::LongA);
  assert(form.page==Page::Choices && form.answers[0].mask==1);
  form.wheel.select(3,false);
  form.tick(items,now+=16,false,false,0,0,true);
  assert(tap(dial::questionRow(0))==Effect::Changed && form.page==Page::Choices && form.answers[0].mask==9);
  // A choice question ends with Skip only; there is no voice row.
  assert(form.voiceRow(q) == -1 && form.skipRow(q) == 4 && form.rowCount(items, q) == 5);
  form.wheel.select(form.skipRow(q), false);
  form.tick(items, now += 16, false, false, 0, 0, true);
  assert(tap(dial::questionRow(0)) == Effect::Changed);
  assert(form.answers[0].skipped && form.answers[0].mask == 0 &&
         form.focus == form.skipRow(q) && form.page == Page::Choices);
  assert(form.navigate(items, true) == Effect::Changed);
  assert(form.index == 1 && form.page == Page::Prompt);
  form.tick(items, now, false, false, 0, 0, true);
  form.tick(items, now += 5000, false, false, 0, 0, true);
  assert(form.page == Page::Prompt);
  assert(form.input(items, Event::ClickB, 0, 0, now) == Effect::Changed);
  assert(form.page == Page::Choices && form.focus == 0 &&
         form.voiceRow(items[1]) == 0 && form.skipRow(items[1]) == 1 &&
         form.rowCount(items, items[1]) == 2);
  // Only the free-form question offers voice self-fill.
  assert(tap(dial::questionRow(0)) == Effect::Changed && form.page == Page::Voice);
  form.transcribed(items, "draft", now);
  assert(form.page == Page::Draft && form.reader.atEnd());
  key(Event::LongA);
  assert(form.discardDraft && !form.draft.empty());
  key(Event::LongA);
  assert(!form.discardDraft && form.page == Page::Draft && !form.draft.empty());
  // Short PWR cycles the draft actions. Using the draft is a tap.
  assert(form.draftReady() && form.cyclesFocus() && form.focus == 0);
  key(Event::ClickA);
  assert(form.focus == 1 && form.page == Page::Draft && form.draft == "draft");
  key(Event::ClickA);
  key(Event::ClickA);
  assert(form.focus == 0);
  assert(tap(dial::draftAction(0)) == Effect::Changed);
  assert(form.page == Page::Choices && form.answers[1].custom == "draft" &&
         form.answers[1].mask == 0 && !form.answers[1].skipped &&
         form.focus == form.voiceRow(items[1]) && form.submitFocus(items));
  assert(form.navigate(items, true) == Effect::Blocked);
  key(Event::LongA);
  assert(form.page == Page::Prompt && form.index == 0);
  key(Event::LongA);  // has draft -> Exit dialog
  assert(form.page == Page::Exit && form.focus == 0 && form.cyclesFocus());
  assert(form.back(items) == Effect::Changed && form.page == Page::Choices &&
         form.index == 0 && form.answers[1].custom == "draft");
  key(Event::LongA);
  assert(form.page == Page::Exit);
  key(Event::ClickA);
  assert(form.focus == 1);
  assert(tap(dial::answerRow(1)) == Effect::Close);
}


int main() {
  voiceInput();
  answerInput();
}
