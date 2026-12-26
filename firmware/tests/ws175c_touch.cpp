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
  // Cancel before processing a simultaneous BOOT release.
  if (touchCancel(b.x,b.y)) cancel();
  poll(false);
  assert(!active() && !touchCancel(b.x,b.y) && sentMessage.find("audio.cancel") != String::npos);

  start("s", "t");
  assert(receive(id, "ready", ""));
  poll(false);
  assert(phase == Recognizing && touchCancel(b.x,b.y));
  assert(receive(id, "draft", String(200, 'x')) && !canSend());
  settings::Keys keys;
  auto input = [&](bool boot, bool down, int y = 0) {
    return gesture(keys, now += 50, false, boot, down, b.x, y);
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
  Items items(2);
  auto& q = items[0];
  q.prompt.assign(200, 'a');
  q.longPrompt = q.multi = true;
  q.options.resize(4);
  q.options[3].expand = true;
  q.options[3].label.assign(200, 'b');
  items[1].prompt = "Other?";
  Form form;
  form.open(items, [](uint16_t) { return 8; }, "test");
  auto tap = [&](dial::Box b) { return form.input(items, Event::Tap, b.x, b.y); };
  auto next = [&] { return form.input(items, Event::NextPage); };
  assert(form.page == Page::Prompt && !form.reader.atEnd());
  next();
  tap(dial::readerNext);
  tap(dial::answerAction(0));
  tap(dial::answerRow(0));
  assert(form.page == Page::Prompt);
  form.input(items, Event::LongA);
  assert(form.page == Page::Choices);
  next();
  tap(dial::answerRow(0));
  assert(form.page == Page::OptionText && !form.answers[0].filled());
  next();
  tap(dial::readerNext);
  assert(form.answers[0].selected(3));
  tap(dial::answerAction(1));
  tap(dial::answerRow(0));
  assert(form.page == Page::Voice);
  form.transcribed(items, "draft");
  form.input(items, Event::LongA);
  assert(form.discardDraft && !form.draft.empty());
  form.input(items, Event::LongA);
  assert(!form.discardDraft && form.page == Page::Draft && !form.draft.empty());
  tap(dial::readerAction(2,3));
  assert(form.draft.empty() && !form.answers[1].filled());
  tap(dial::answerRow(1));
  tap(dial::answerAction(1));
  assert(form.page == Page::Review && !form.canSubmit(items));
  for (int i = 0; i < 5 && !form.canSubmit(items); ++i) next();
  assert(form.canSubmit(items) && tap(dial::readerAction(1)) == Effect::Blocked);
  form.input(items, Event::Older);
  assert(!form.canSubmit(items) && form.index == 0);
  tap(dial::readerAction(0));
  assert(form.page == Page::Prompt);
  form.input(items, Event::LongA);
  assert(form.page == Page::Exit && tap(dial::answerRow(1)) == Effect::Close);
}

int main() {
  voiceInput();
  answerInput();
}
