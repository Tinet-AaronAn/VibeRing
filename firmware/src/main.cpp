#include <Arduino.h>
#include <ArduinoJson.h>
#ifdef VIBERING_WS175C
#include "ws_board.h"
#include "ws_display.h"
#include "extended_storage.h"
#include "flash_diagnostics.h"
#include "history_cache.h"
#include "private_cache.h"
#include "wake_dial.h"
#else
#include <M5Unified.h>
#endif
#include <Preferences.h>
#include <esp_system.h>
#include <cstdio>
#include <deque>
#include <set>
#include <sys/time.h>
#include <time.h>
#include "companion.h"
#include "retention.h"
#include "motion.h"
#include "dictation.h"
#include "voice.h"
#include "ota.h"
#include "photo.h"
#include "photo_render.h"
#include "photo_sync.h"
#include "settings.h"
#include "sound_events.h"
#include "transport.h"
#include "dial.h"
#include "reply_text.h"
#include "wifi_panel.h"
#include "zenava_auth.h"

extern const uint8_t captionData[] asm("_binary_assets_caption_vlw_start");
extern const uint8_t bodyData[] asm("_binary_assets_body_vlw_start");
extern const uint8_t titleData[] asm("_binary_assets_title_vlw_start");

namespace {
constexpr int pageSize = motion::count;
static_assert(pageSize == companion::pageSize, "One task per segment");
using dial::cyan;
using dial::white;
using dial::muted;
using dial::panel;
using dial::orange;
using dial::blue;
using dial::green;
using dial::red;
using companion::Task;
using sound::Cue;
dial::Face face;
daily::Summary yesterday;
uint32_t dailyOpenedAt = 0;
const auto& small = fonts::efontCN_16;
const auto& large = fonts::efontCN_24;
#ifdef VIBERING_WS175C
constexpr bool waveshare = true;
auto& lcd = ws::display();
#else
constexpr bool waveshare = false;
auto& lcd = M5.Display;
#endif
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
bool shuttingDown = false;
bool buzzForCompletion = false;
companion::Completions completions;
settings::Pulse messagePulse, testPulse;
uint32_t messageWakes = 0, messageBuzzes = 0, motorErrors = 0;
Preferences uiPrefs;
enum Option { Brightness, DimTime, ScreenOff, Animation, Vibration, ToggleRecord, AllMessages, BuzzTime,
              SoundMode, Volume, WakePhoto, VoiceDuration, AutoSend, Options };
constexpr const char* optionKeys[] = {"brightness", "dim", "off", "motion", "buzz", "toggleRecord", "buzzAll",
                                      "buzzTime", "sound", "volume", "wakePhoto", "voiceDuration", "autoSend"};
constexpr uint8_t brightnessLevels[] = {72, 142, 220};
constexpr uint32_t dimTimes[] = {motion::idleMs, 30000, 60000};
uint8_t values[Options] = {1, 0, settings::defaultOffTime, 1, 1, 0, 1, settings::defaultBuzzTime,
                           sound::Full, sound::defaultVolume, 1, 0, 0};
photo::Splash wakeSplash;
photo::Sync photoSync;
int choices(int option) {
  if (option == ScreenOff) return settings::offChoices;
  if (option == BuzzTime) return settings::buzzChoices;
  if (option == Volume) return sound::volumeLevels;
  return option <= DimTime || option == SoundMode || option == VoiceDuration ? 3 : 2;
}
uint32_t idleMs() { return dimTimes[values[DimTime]]; }
uint32_t offMs() { return settings::offTimes[values[ScreenOff]]; }

void loadOptions() {
  if (!uiPrefs.begin("watch-ui", false)) {
    values[SoundMode] = sound::Off;
    return;
  }
  if (uiPrefs.isKey("dailyShown")) yesterday.shown = uiPrefs.getUInt("dailyShown", 0);
  for (int i = 0; i < Options; ++i) {
    if (!uiPrefs.isKey(optionKeys[i])) continue;
    const auto value = uiPrefs.getUChar(optionKeys[i], 255);
    if (value < choices(i)) values[i] = value;
    else if (i == SoundMode) values[i] = sound::Off;
  }
}

companion::Projection session;
companion::Caps lastGrant;
retention::Deck deck;
retention::Cache savedHome{};
Preferences homePrefs;
constexpr char homeKey[] = "home-v1";
uint8_t cachedSlots = 0;
#ifdef VIBERING_WS175C
bool extendedHistory = false, historyStorage = false;
// Only used to validate a reconnect; never render or act on the stale card.
Task suspendedVoice;
int suspendedQuestion = -1;
#endif
bool resuming = false;
dial::Battery battery{-1, false};
int wifiBars = -1;
dial::ReplyLines history;
approval::Review review;
questions::Form form;
std::deque<std::string> notified;
std::set<std::string> attempted;
companion::Receipt receipt;
String notice;
uint32_t noticeAt;
bool detail = false, revokeConfirm = false, voiceOpen = false;
int historyOffset = 0, replyStart = -1;
dial::TaskReader reader;
bool dailyFromHome = false;
uint32_t bottomAt = 0;
bool bottomPulse = false;
bool dirty = true;
int page = 0, focus = 0, pick = -1, cx, cy;
// M5-only UI feedback: short selection ticks, snap ticks and blocked double-buzz.
uint32_t buzz1From = 0, buzz1To = 0, buzz2From = 0, buzz2To = 0;
uint8_t buzzLevel = 160;
bool decisionDrag = false;
void uiBuzz(uint32_t now, uint32_t ms = 18, uint8_t level = 150) {
  if (waveshare || !values[Vibration]) return;
  buzz1From = now; buzz1To = now + ms; buzzLevel = level;
}
void uiDoubleBuzz(uint32_t now) {
  if (waveshare || !values[Vibration]) return;
  buzz1From = now; buzz1To = now + 35;
  buzz2From = now + 70; buzz2To = now + 105;
  buzzLevel = 175;
}
// Touch press-and-hold on the selected card is a second confirm gesture.
bool touchConfirmActive = false, touchConfirmFired = false;
uint32_t touchConfirmSince = 0;
float touchConfirmPrevious = 0.f, touchConfirmProgress = 0.f;
void resetTouchConfirm() {
  touchConfirmActive = touchConfirmFired = false;
  touchConfirmSince = 0;
  touchConfirmPrevious = touchConfirmProgress = 0.f;
}

bool available() { return session.synced && transportOnline() && zenava::mayDisplay(); }
int indexOf(int slot) { return page * pageSize + slot; }
const retention::Preview* preview() {
  const auto* row = deck.at(indexOf(focus));
  return row && row->readable() ? &row->preview : nullptr;
}
uint64_t focusedKey() {
  const auto* row = deck.at(indexOf(focus));
  return row ? row->stamp.id : 0;
}
const Task& slotAt(int i) {
  static const Task empty;
  const auto* row = deck.at(indexOf(i));
  const auto* target = row ? row->target(session) : nullptr;
  return target ? *target : empty;
}
const Task& current() { return slotAt(focus); }
bool selectable(const Task& t) {
  return t.card.valid() && lcd.width() >= 466 && lcd.height() >= 466 &&
         (t.card.approval ? session.caps.approval : session.caps.answer) &&
         !attempted.count(t.card.request) && attempted.size() < 512;
}
bool ready() {
  return !screen.asleep && !menu.open && available() && detail &&
         !receipt.pending() && selectable(current()) &&
         (current().card.approval ? !review.text.lines.empty() : form.active());
}
bool canSubmit() {
  if (!ready() || dictation::active()) return false;
  if (current().card.approval) return review.choosing && pick >= 0 && pick < 2;
  if (!form.canSubmit(current().card.items)) return false;
#ifdef VIBERING_WS175C
  return form.submitFocus(current().card.items);
#else
  return true;
#endif
}
bool voiceAnswer() { return ready() && form.active() && form.page == questions::Page::Voice; }
bool voiceAvailable() { return session.caps.prompt && session.caps.pcm && !form.voiceDenied; }
bool historyOpen() {
  return detail && !menu.open && !receipt.pending() && !current().waiting() &&
         (preview() || (available() && !current().id.empty()));
}
bool canDictate() { return historyOpen() && available() && current().voice(session.caps); }
bool pairedQuestion() {
  return ready() && !current().card.approval && form.page == questions::Page::Choices &&
         current().card.items[form.index].rejectIndex() >= 0;
}
bool touchHoldTarget(int sx, int sy) {
  if (!ready()) return false;
  if (current().card.approval) {
    return review.choosing && pick >= 0 && pick < 2 && dial::approvalCards[pick].contains(sx, sy);
  }
  if (!form.active() || form.page != questions::Page::Choices ||
      !form.canSubmit(current().card.items)) return false;
  const auto& items = current().card.items;
  if (form.index < 0 || form.index >= int(items.size())) return false;
  if (pairedQuestion()) {
    const int card = form.pickedCard(items[form.index]);
    return card >= 0 && dial::approvalCards[card].contains(sx, sy);
  }
  if (!form.selectedRow(items[form.index], form.focus)) return false;
  const dial::Box b = dial::questionRow(form.focus * dial::questionPitch - form.wheel.pixel());
  return b.contains(sx, sy);
}
bool marqueeActive() {
  if (!ready() || current().card.approval || form.page != questions::Page::Choices) return false;
  const auto& items = current().card.items;
  if (form.index < 0 || form.index >= int(items.size())) return false;
  const auto& q = items[form.index];
  if (q.rejectIndex() >= 0 || form.focus < 0 || form.focus >= int(q.options.size())) return false;
  const auto& o = q.options[form.focus];
  const int avail = dial::questionTextAvail(dial::questionRow(0).w);
  if (lcd.textWidth(o.label.c_str(), &lgfx::fonts::efontCN_24) > avail) return true;
  return !o.description.empty() &&
         lcd.textWidth(o.description.c_str(), &lgfx::fonts::efontCN_16) > avail;
}

void updateHistory(bool keepPlace = false) {
  const int oldStart = replyStart;
  history.clear();
  historyOffset = 0;
  replyStart = -1;
  if (!historyOpen()) {
    reader.layout(0);
    return;
  }
  auto append = [](const std::string& text) {
    auto lines = dial::wrapReply(text.c_str());
    for (auto& line : lines) history.push_back(std::move(line));
  };
  const auto& t = current();
  const auto* saved = preview();
  if (saved && !saved->title.empty()) append(saved->title);
  else if (!t.id.empty()) {
    append("会话 " + t.id);
    append("轮次 " + t.turn);
  }
  if (saved && !saved->reply.empty()) {
    replyStart = history.size();
    history.emplace_back(saved->previous ? "此前回复" : "最新回复");
    reply_text::render(saved->reply, append);
  }
  reader.layout(history.size(), oldStart, replyStart, keepPlace);
#ifdef VIBERING_WS175C
  if (extendedHistory && saved) {
    if (keepPlace) deck.bookmark(indexOf(focus), reader.pixel());
    else history_cache::seek(reader, saved->pixel);
  }
#endif
  historyOffset = reader.pixel();
}

void moveTo(int index, bool open) {
  dictation::cancel();
  bottomPulse = false;
  if (index < 0 || index >= deck.size()) index = 0;
  page = index / pageSize;
  focus = index % pageSize;
  detail = open && (preview() || (available() && !current().id.empty()));
  if (open) voiceOpen = false;
  pick = -1;
  decisionDrag = false;
  resetTouchConfirm();
  review = {};
  form = {};
  const auto& card = current().card;
  if (detail && available() && selectable(current())) {
    if (card.approval) review.open(card.heading, card.body, card.extra, dial::approvalAdvance, millis());
    else form.open(card.items, dial::approvalAdvance, current().answerKey());
  }
  updateHistory();
  if (!menu.open) keys.changeView();
  dirty = true;
}

int nextPending() {
  if (!available()) return -1;
  return deck.pending(session, notified, page, selectable);
}

void finish(const char* message, Cue cue = Cue::Failed) {
  if (*message) sound::play(cue);
  const bool advance = receipt.pending() && !menu.open;
  receipt = {};
  resetTouchConfirm();
  notice = message;
  noticeAt = millis();
  const int next = advance ? nextPending() : -1;
  moveTo(next < 0 ? indexOf(focus) : next, false);
}

void invalidate() {
  const auto selected = focusedKey();
  const bool reading = historyOpen();
  const bool uncertain = receipt.pending() || dictation::directPending();
  photoSync.reset();
#ifdef VIBERING_WS175C
  const bool suspended = dictation::awaitingLink();
  if (zenava::mayDisplay() && (suspended || !current().id.empty()) && dictation::suspendUpload()) {
    if (!suspended) {
      suspendedQuestion = form.active() ? form.index : -1;
      if (suspendedQuestion >= 0) suspendedVoice = current();
      else {
        suspendedVoice.id = current().id;
        suspendedVoice.turn = current().turn;
      }
    }
    resuming |= session.synced && session.caps.preview;
    session = {};
    deck.disconnect();
    page = focus = 0;
    detail = true;
    form = {};
    review = {};
    yesterday.reset();
    resetTouchConfirm();
    dirty = true;
    return;
  }
#endif
  dictation::leaveSession();
  if (session.synced && session.caps.preview) resuming = true;
  session = {};
  deck.disconnect();
  const int index = deck.position(selected);
  page = focus = 0;
  yesterday.reset();
  buzzForCompletion = wakeForMessage = false;
  finish(uncertain ? "请到工作台核对" : "");
  if (index >= 0) moveTo(index, reading);
}

// An actionable line must have no bidi controls, missing glyphs or truncation.
bool fits(const std::string& s, int width) {
  if (lcd.width() < 466 || lcd.height() < 466 || s.empty() || s.front() == ' ' || s.back() == ' ' ||
      s.find('\n') != std::string::npos)
    return false;
  return approval::layout(s, s.size(), [](uint16_t cp) -> int {
    lgfx::FontMetrics metric{};
    if (!large.updateFontMetric(&metric, cp) || metric.x_advance <= 0) return 0;
    return dial::approvalAdvance(cp);
  }) && lcd.textWidth(s.c_str(), &small) <= width;
}

uint64_t wallMillis() {
  timeval now{};
  gettimeofday(&now, nullptr);
  return now.tv_sec >= retention::firstClock ?
         uint64_t(now.tv_sec) * 1000 + now.tv_usec / 1000 : 0;
}

void abbreviate(char (&name)[40], const std::string& title) {
  face.slotName(name, fits(title, 2048) ? title.c_str() : nullptr, 196);
}

#ifdef VIBERING_WS175C
void clearPrivateHistory() {
  // Cancel first: a queued write must never recreate data under a new key.
  dictation::clearCache();
  history_cache::reset();
  private_cache::clear();  // Shared epoch also invalidates all cached audio.
  cachedSlots = 0;
}
#endif

bool clearHome() {
  cachedSlots = 0;
  resuming = false;
  savedHome = {};
  deck = {};
#ifdef VIBERING_WS175C
  if (extendedHistory) {
    clearPrivateHistory();
    deck.enableHistory();
  }
#endif
  moveTo(0, false);
  return !homePrefs.isKey(homeKey) || homePrefs.remove(homeKey);
}

void restoreHome() {
  // Same namespace as USB unpair. Never import legacy, unscoped labels.
#ifdef VIBERING_WS175C
  extendedHistory = wsstore::available();
  if (extendedHistory) {
    deck.enableHistory();
    // Even a missing key, clock or unavailable PSRAM must not switch this
    // layout back to writing unencrypted labels in NVS.
    historyStorage = homePrefs.begin("watch-net", false) &&
                     (!homePrefs.isKey(homeKey) || homePrefs.remove(homeKey));
    if (!historyStorage || !zenava::mayDisplay()) clearPrivateHistory();
    return;  // Restore asynchronously once the wall clock is trustworthy.
  }
#endif
  if (!homePrefs.begin("watch-net", false)) return;
  if (!homePrefs.isKey(homeKey)) return;
  if (zenava::bound()) {
    const size_t length = homePrefs.getBytesLength(homeKey);
    if (length == sizeof(retention::LegacyCache)) {
      retention::LegacyCache legacy{};
      if (homePrefs.getBytes(homeKey, &legacy, length) == length && deck.restore(legacy)) {
        cachedSlots = deck.size();
        return;
      }
    } else if (length && length % sizeof(retention::Record) == 0 &&
               length <= retention::capacity * sizeof(retention::Record)) {
      savedHome.resize(length / sizeof(retention::Record));
      if (homePrefs.getBytes(homeKey, savedHome.data(), length) == length && deck.restore(savedHome)) {
        for (const auto& r : savedHome) cachedSlots += r.stamp.rank != retention::retired;
        return;
      }
    }
  }
  clearHome();
}

void saveHome() {
#ifdef VIBERING_WS175C
  if (extendedHistory) {
    history_cache::changed(millis());
    return;
  }
#endif
  auto cache = deck.cache();
  const size_t length = cache.size() * sizeof(retention::Record);
  if (!length || (cache.size() == savedHome.size() &&
      !memcmp(cache.data(), savedHome.data(), length))) return;
  if (homePrefs.putBytes(homeKey, cache.data(), length) == length) {
    savedHome = std::move(cache);
    cachedSlots = 0;
    for (const auto& r : savedHome) cachedSlots += r.stamp.rank != retention::retired;
  }
}

#ifdef VIBERING_WS175C
void serviceHistory(uint32_t now) {
  if (!historyStorage || !zenava::mayDisplay() || ota::status().installing() ||
      dictation::active()) return;
  const int open = historyOpen() ? indexOf(focus) : -1;
  int resume = -1;
  const auto result = history_cache::poll(deck, lastGrant, open, now, wallMillis() / 1000,
      shuttingDown || (keys.idle() && !reader.moving() && !receipt.pending()),
      shuttingDown, cachedSlots, resume);
  if (result == history_cache::Result::WrongScope) {
    // A newer welcome won the race with the scan. Only its live data is
    // in the deck, so discard the old epoch without dropping that session.
    clearPrivateHistory();
    saveHome();
  } else if (result == history_cache::Result::Restored) {
    if (!session.synced && !menu.open && !detail && !receipt.pending() &&
        keys.idle() && resume >= 0 && deck.at(resume)->live < 0)
      moveTo(resume, true);
    else if (open >= 0) updateHistory();
    dirty = true;
  }
}
#endif

void updateDeck(const companion::Projection& previous, const companion::Projection& next) {
  if (!next.caps.preview) {
    deck.liveOnly(next);
    return;
  }
  deck.mergeMs(previous, next, wallMillis(), abbreviate);
  saveHome();
}

void expireHistory(uint32_t now) {
  static uint32_t checked = 0;
  if (now - checked < 1000) return;
  checked = now;
  const auto selected = focusedKey();
  if (!deck.expireMs(wallMillis())) return;
#ifdef VIBERING_WS175C
  if (dictation::awaitingLink()) return;
#endif
  saveHome();
  const int index = deck.position(selected);
  if (index < 0) {
    if (dictation::directPending()) dictation::leaveSession();
    moveTo(0, false);
  }
  else if (index != indexOf(focus)) {
    page = index / pageSize;
    focus = index % pageSize;
    pick = -1;
    if (!menu.open) keys.changeView();
  }
  dirty = true;
}

bool snapshot(JsonObjectConst root) {
  if (!transportOnline() || !session.caps.status || !zenava::mayDisplay()) return false;
  if (session.obsolete(root)) return true;
  companion::Projection next;
  next.caps = session.caps;
  if (!next.snapshot(root, fits, dial::approvalAdvance)) return false;
  const auto& old = current();
  const auto selected = focusedKey();
  const bool reading = historyOpen();
  int index = next.find(old.id);
  const bool same = index >= 0 && old.sameTurn(next.tasks[index]);
  const bool preserved = same && (old.waiting() ? old.sameAction(next.tasks[index]) :
      !next.tasks[index].waiting() && old.voice(session.caps) == next.tasks[index].voice(next.caps));
  bool incoming = false, missed = false;
  const bool first = session.tasks.empty() && !next.tasks.empty();
  for (const auto& t : next.tasks) {
    const int previous = session.find(t.id);
    const Task* prior = previous >= 0 ? &session.tasks[previous] : nullptr;
    const bool catchUp = !prior && deck.missed(t, values[AllMessages]);
    if (catchUp) missed = true;
    if (completions.observe(prior, t)) buzzForCompletion = true;
    if (t.waiting()) {
      // With status-only access there is no request ID. Deduplicate the
      // reminder by turn instead, never use that fallback for a decision.
      const auto key = t.card.request.empty() ? t.id + ":" + t.turn : t.card.request;
      bool fresh = true;
      for (const auto& id : notified) if (key == id) fresh = false;
      if (fresh) {
        notified.push_back(key);
        if (notified.size() > 64) notified.pop_front();
        incoming = true;
        wakeForMessage = true;
        sound::play(Cue::Waiting);
      }
    }
    const bool restored = !prior && deck.knownTurn(t);
    // A sparse frame can omit a reply without retracting it. Its return
    // on the same turn must not sound or wake the display a second time.
    if (catchUp || (prior && prior->state == t.state && deck.repeatedReply(t))) continue;
    const auto cue = sound::change(prior, t, session.synced && !restored && !resuming);
    if (cue != Cue::Silent && (values[AllMessages] || cue != Cue::NewTask)) {
      sound::play(cue);
      wakeForMessage = true;
    }
    if (prior && t.wakesForUpdate(*prior, values[AllMessages])) wakeForMessage = true;
  }
  // Empty sync frames are not evidence of a missed event. Coalesce the
  // first populated frame; never route catch-up alerts through the motor.
  if (!next.tasks.empty()) resuming = false;
  if (missed) {
    wakeForMessage = true;
    if (!incoming) sound::play(Cue::Reply);
    if (!detail && !menu.open && notice.isEmpty()) {
      notice = "离线期间有更新";
      noticeAt = millis();
    }
  }
  const bool sameReply = same && old.reply == next.tasks[index].reply &&
                         old.previousReply == next.tasks[index].previousReply;
  const bool changedText = same && (!sameReply || old.label() != next.tasks[index].label());
  const bool refocus = !detail && !menu.open && !receipt.pending() && !dictation::active() &&
      (first || (incoming && keys.idle() && (screen.asleep || millis()-screen.activeAt > 6000)));
  // A pending prompt may already have advanced the turn. Keep only its
  // receipt view, never a recording or a draft, while the same task remains.
  const bool pendingPrompt = index >= 0 && dictation::directPending() && !next.tasks[index].waiting();
#ifdef VIBERING_WS175C
  if (dictation::awaitingLink()) {
    // A reconnect may begin with an empty synchronization frame. No grant
    // to transmit until the real destination is present and verified.
    if (next.tasks.empty()) return true;
    const int live = next.find(suspendedVoice.id);
    const bool answer = suspendedQuestion >= 0;
    const bool sameTarget = live >= 0 && suspendedVoice.sameTurn(next.tasks[live]) &&
        (!answer || (suspendedVoice.sameAction(next.tasks[live]) &&
          suspendedQuestion < int(next.tasks[live].card.items.size()) && selectable(next.tasks[live])));
    updateDeck(session, next);
    session = std::move(next);
    const int pos = deck.positionOfLive(live);
    if (sameTarget && pos >= 0 && dictation::resumeTarget(session)) {
      page = pos / pageSize;
      focus = pos % pageSize;
      detail = true;
      if (answer) {
        form.open(current().card.items, dial::approvalAdvance, current().answerKey());
        form.index = suspendedQuestion;
        form.show(questions::Page::Voice);
      }
      updateHistory();
      keys.drain();
    } else {
      notice = "目标已变，录音未发送";
      noticeAt = millis();
      moveTo(0, false);
    }
    suspendedVoice = {};
    suspendedQuestion = -1;
    dirty = true;
    return true;
  }
#endif
  updateDeck(session, next);
  index = index >= 0 ? deck.positionOfLive(index) : deck.position(selected);
  if (first && !detail) {
    for (int i = 0; i < deck.size(); ++i)
      if (deck.at(i)->live >= 0) { index = i; break; }
  }
  const bool moved = index != indexOf(focus);
  const bool sameHistory = !moved && old.id.empty() && index >= 0 && deck.at(index)->live < 0;
  session = std::move(next);
  if (dictation::directPending() && (!pendingPrompt || index < 0)) dictation::leaveSession();
  const int pending = refocus ? nextPending() : -1;
  if (pending >= 0) moveTo(pending, false);
  else if (index < 0 || (!preserved && !pendingPrompt && !sameHistory)) {
    if (form.active() && !receipt.pending()) {
      notice = "请求已更新，请重新查看";
      noticeAt = millis();
    }
    const auto* row = deck.at(index);
    const auto* live = row ? row->target(session) : nullptr;
    // Only the reader can survive a change between live and retained.
    // Enter through moveTo to discard all gestures, drafts and recordings.
    moveTo(index, reading && row && row->readable() && (!live || !live->waiting()));
  } else {
    page = index / pageSize;
    focus = index % pageSize;
    if (moved && !menu.open) {
      pick = -1;
      keys.changeView();
    }
    if (changedText || pendingPrompt) updateHistory(sameReply);
  }
  dirty = true;
  return true;
}

void submit() {
  const auto& t = current();
  if (!canSubmit()) return;
  char command[33];
  snprintf(command, sizeof(command), "%08x%08x%08x%08x",
           unsigned(esp_random()), unsigned(esp_random()), unsigned(esp_random()), unsigned(esp_random()));
  JsonDocument doc;
  String text;
  if (!companion::decision(doc, t, session.caps, command, t.card.approval ? approval::Review::wirePick(pick) : -1,
                           t.card.approval ? nullptr : &form) ||
      serializeJson(doc, text) != measureJson(doc) || text.length() != measureJson(doc))
    return finish("请到工作台处理");
  if (!attempted.insert(t.card.request).second) return finish("请到工作台核对");
  receipt.start(command, t.card.approval, millis());
  form = {};
  review = {};
  pick = -1;
  resetTouchConfirm();
  keys.drain();
  dirty = true;
  if (!transportSend(text)) finish("请到工作台核对");
  else sound::play(Cue::Lock);
}

void receiveAck(JsonObjectConst root) {
  if (companion::dailyAck(yesterday, root, millis())) {
    dirty = true;
    return;
  }
  const auto id = companion::field(root["id"]), code = companion::field(root["code"]);
  if (!companion::identifier(id) || code.empty()) return;
  if (!receipt.matches(id)) {
    if (!dictation::active()) return;
    if (code == "draft" && !voiceAnswer() && !canDictate()) {
      dictation::cancel();
      keys.block();
      dirty = true;
      return;
    }
    const auto draft = companion::field(root["text"], 32768);
    if (!dictation::receive(id.c_str(), code.c_str(), draft.c_str())) return;
    if (voiceAnswer()) {
      if (code == "stale") return finish("请求已更新，请重新查看");
      if (const auto* raw = dictation::answerDraft()) {
        form.transcribed(current().card.items, raw, millis());
        dictation::cancel();
      } else if (code == "forbidden" || code == "unsupported") {
        // Waiting-state audio can be refused even when follow-ups are allowed.
        form.voiceDenied = true;
      }
    } else if (code == "forbidden" || code == "unsupported") session.caps.pcm = false;
    // A delayed ready does not change the waiting gesture. A manual draft must
    // always be confirmed by a new press after the recording key is up.
    if (code != "ready" || dictation::resultMessage()) keys.drain();
    screen.activeAt = millis();
    dirty = true;
    return;
  }
  if (values[AllMessages]) wakeForMessage = true;
  if (code == "accepted") finish("已受理", Cue::Accepted);
  else if (code == "queued") finish("已排队", Cue::Accepted);
  else if (code == "stale") {
    transportSend("{\"type\":\"sync\"}");
    finish("请求已过期");
  } else if (code == "forbidden" || code == "unsupported") {
    if (receipt.approval) session.caps.approval = false;
    else session.caps.answer = false;
    finish("请核对授权");
  } else if (code == "invalid") finish("请求无效，请核对内容");
  else finish("请到工作台核对");
}

struct State { const char* label; uint16_t color; };
State state(const Task& t) {
  if (!available()) return {"未同步", dial::vacant};
  if (t.waiting()) {
    if (attempted.count(t.card.request)) return {"待核对", orange};
    return {selectable(t) ? "等你" : "待处理", orange};
  }
  if (t.state == "error") return {"出错", red};
  if (t.state == "done") return {"已完成", green};
  if (t.state == "stopped") return {"已停止", muted};
  if (t.state == "running") return {"进行中", blue};
  if (t.state == "idle") return {"空闲", muted};
  return t.id.empty() ? State{"空位", dial::vacant} : State{"未知", muted};
}

State slotState(int i) {
  const auto* row = deck.at(indexOf(i));
  if (row && row->live < 0)
    return {available() ? (row->readable() ? "待同步" : "历史") : "离线", muted};
  return state(slotAt(i));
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
  const auto color = slotState(focus).color;
  return color == dial::vacant ? muted : color;
}

void overview() {
  dial::Slot ring[pageSize];
  const bool online = available();
  int pending = 0;
  if (online)
    for (const auto& t : session.tasks) pending += t.waiting();
  for (int i = 0; i < pageSize; ++i) {
    const auto& task = slotAt(i);
    const auto st = slotState(i);
    const char* shown = online && fits(task.label(), 2048) ? task.label().c_str() : nullptr;
    const auto* row = deck.at(indexOf(i));
    if (row && row->readable() && fits(row->preview.title, 2048)) shown = row->preview.title.c_str();
    else if (row && row->live < 0 && fits(row->name, 2048)) shown = row->name;
    ring[i] = {shown, st.label, st.color, st.label};
  }
  const auto& task = current();
  const char* title = deviceName;
  const char* status = ring[focus].status;
  const char* subtitle = nullptr;
  char shortName[40];
  const String index = number(indexOf(focus));
  const String generic = "会话 " + index;
  if (task.id.empty() && preview()) {
    face.slotName(shortName, ring[focus].name, 196);
    title = *shortName && strcmp(shortName, "会话") ? shortName : generic.c_str();
    status = online ? "待同步 · 只读" : "离线 · 只读";
  } else if (!online) {
    const bool restricted = transportRestricted();
    status = connection::cloudStatus(transportConfigured(), wifiBars >= 0, zenava::bound(),
                                     restricted, transportOnline(), transportStatus().retrySeconds != 0);
    subtitle = restricted && wifiBars >= 0 ? "请切换网络" :
               waveshare ? "长按中心设置" : "长按 A+B 设置";
  } else if (task.id.empty() && !deck.size()) {
    status = "等待新会话";
    if (waveshare) subtitle = "长按中心设置";
  }
  else if (task.id.empty()) {
    title = ring[focus].name && strcmp(ring[focus].name, "会话") ? ring[focus].name : generic.c_str();
    status = "历史 · 只读";
  } else {
    face.slotName(shortName, ring[focus].name, 196);
    title = *shortName && strcmp(shortName, "会话") ? shortName : generic.c_str();
  }
  if (!notice.isEmpty()) status = notice.c_str();
  else if (receipt.pending()) status = "等待回执";
  face.overview(ring, focus, title, status, wifiBars, pending, focusColor(), battery, page, deck.pages());
  if (subtitle) face.text(subtitle, 0, 89, muted, 116, 17);
}

const char* unavailableReason(const Task& task) {
  using Block = companion::Card::Block;
  const auto& c = task.card;
  if (receipt.pending()) return "等待回执，请勿重发";
  if (!available()) return "等待重新同步";
  if (attempted.count(c.request)) return "已提交，请核对结果";
  if (c.block == Block::Missing) return "工作台未下发表端操作";
  if (c.block == Block::Ambiguous) return "请求不唯一，请在工作台核对";
  if (c.block == Block::Permission || !(c.approval ? session.caps.approval : session.caps.answer))
    return c.approval ? "未获审批权限，请检查配对" : "未获答题权限，请检查配对";
  if (attempted.size() >= 512) return "提交已达上限，请在工作台核对";
  return c.approval ? "审批信息无法完整显示，请在工作台核对" : "题目无法完整显示，请在工作台核对";
}

void details() {
#ifdef VIBERING_WS175C
  if (dictation::awaitingLink()) return dictation::draw(face, "语音录音");
#endif
  const auto& task = current();
  const int index = indexOf(focus);
  const auto st = slotState(focus);
  char name[40];
  const auto& heading = preview() ? preview()->title : task.label();
  face.slotName(name, fits(heading, 2048) ? heading.c_str() : nullptr, 160);
  const String title = number(index) + " " + name;
  if (historyOpen()) {
    if (dictation::active()) return dictation::draw(face, title.c_str());
    historyOffset = reader.pixel();
    const bool record = canDictate();
    const char* hint = reader.scrollable() ? "上下滑动 · 右滑返回" : "右滑返回";
    if (record)
      hint = waveshare ? "长按 PWR 0.8 秒录音"
                       : (values[ToggleRecord] ? "按 B 0.8 秒录音" : "按住 B 说话");
    const char* status = task.id.empty() ? (available() ? "待同步 · 只读" : "离线 · 只读") : st.label;
    face.history(title.c_str(), status, st.color, history, historyOffset, hint,
                 preview() ? "暂无回复" : "未授权预览");
    if (record) face.text(reader.scrollable() ? (waveshare ? "PWR 滚动 · 右滑返回" : "B 滚动 · 右滑返回")
                                              : "右滑返回",
                          0, 169, muted, 148, 17);
  } else if (ready()) {
    const auto& c = task.card;
    float progress = keys.confirming() && canSubmit() ? keys.progress() : 0.f;
    if (touchConfirmActive) progress = touchConfirmProgress;
    if (c.approval) return face.approvalPage(indexOf(focus), review, c.labels.data(), pick, millis(), progress);
    if (voiceAnswer() && dictation::active()) return dictation::draw(face, "语音回答");
    face.questionPage(indexOf(focus), c.items, form, c.continued, voiceAvailable(), millis(), progress);
  } else {
    face.detail(index, {*name ? name : title.c_str(), st.label, focusColor(), nullptr},
                unavailableReason(task), receipt.pending());
  }
}

void bead(float angle, int radius, int size, uint16_t color) {
  const float rad = angle * DEG_TO_RAD;
  surface->fillCircle(cx+lroundf(radius*cosf(rad)), cy+lroundf(radius*sinf(rad)), size, color);
}

void orbit(uint32_t now, bool animate) {
  const bool scanning = !available() || receipt.pending();
  for (int i = 0; i < pageSize; ++i) {
    const float reveal = launching ? motion::reveal(i, now-launchAt) : 1.f;
    if (reveal <= 0.f) continue;
    const float weight = animate ? arcFocus.weight(i, now) : float(i == focus);
    const uint16_t base = slotState(i).color;
    int level = detail && i != focus ? 80 : 210 + int(weight*45);
    const bool live = animate && !scanning && !slotAt(i).id.empty() &&
                      !keys.confirming() && (!detail || i == focus);
    if (live && base == orange) {
      const float wave = cosf((now % 1800) * (2.f*PI/1800));
      level = 207 + int(30.f*wave);
    }
    motion::Glint glint{};
    if (launching && reveal < 1.f) glint = {1.f, 220.f};
    else if (animate && scanning && !launching) glint = motion::scan(i, now);
    else if (live && (!detail || base == blue)) glint = dial::taskGlint(i, base, now);
    face.track(i, base, base == dial::vacant ? 0.f : weight, reveal, level,
               glint, receipt.pending() ? orange : white);
  }
}

constexpr const char* options[] = {"亮度", "闲置降亮", "自动熄屏", "动效", "震动", "录音方式",
                                   "所有消息", "震动时长", "声音", "音量", "唤醒照片", "最长时长", "发送方式"};
const char* menuError = nullptr;

const char* linkState() { return transportStatus().title; }

int menuOption(int row) {
  if (menu.section == settings::Alerts) {
    constexpr int rows[] = {Vibration, SoundMode, Volume, AllMessages};
    return rows[row + (waveshare ? 1 : 0)];
  }
  if (menu.section == settings::Voice) {
#ifdef VIBERING_WS175C
    constexpr int rows[] = {VoiceDuration, AutoSend};
#else
    constexpr int rows[] = {ToggleRecord, VoiceDuration, AutoSend};
#endif
    return rows[row];
  }
  if (menu.section == settings::Display) {
    constexpr int rows[] = {Brightness, DimTime, ScreenOff, Animation, WakePhoto};
    return rows[row];
  }
  return row;
}

String optionValue(int i) {
  if (i == ToggleRecord) return (waveshare || values[i]) ? "长按启动" : "按住说话";
  if (i == AutoSend) return values[i] ? "自动发送" : "确认发送";
  if (i == VoiceDuration) {
    const char* labels[] = {"30 秒", "2 分钟", "5 分钟"};
    return labels[values[i]];
  }
  if (i == Brightness || i == Volume) {
    const char* levels[] = {"低", "中", "高", "最大"};
    static_assert(sizeof(levels)/sizeof(*levels) == sound::volumeLevels, "One label per volume level");
    return levels[values[i]];
  }
  if (i == SoundMode) {
    const char* modes[] = {"关", "仅提醒", "全部"};
    return modes[values[i]];
  }
  if (i == Vibration) return values[i] ? optionValue(BuzzTime) : String("关");
  if (i == DimTime) return String(idleMs()/1000) + " 秒";
  if (i == BuzzTime) return String(settings::buzzTimes[values[i]] / 1000.f, 1) + " 秒";
  if (i == ScreenOff) {
    if (!offMs()) return "永不";
    if (offMs() == 300000) return "5 分钟";
    return String(offMs()/1000) + " 秒";
  }
  return values[i] ? "开" : "关";
}

String updateLabel(const ota::Status& update, String& action) {
  using ota::State;
  // Keep the last failure visible even if the download dropped off Wi-Fi.
  if (update.state == State::InstallFailed || update.state == State::Failed ||
      update.state == State::Unauthorized) {
    action = update.state == State::InstallFailed ? "安装失败 " :
             update.state == State::Unauthorized ? "未授权 " : "检查失败 ";
    action += String(update.progress) + "%";
    if (update.error == ota::Error::Http && update.http) return String("HTTP ") + update.http;
    return update.error == ota::Error::None ? "请重试" : ota::errorName(update.error);
  }
  if (!transportWifi() && !update.installing()) return "需连接 Wi-Fi";
  switch (update.state) {
    case State::Pending: return "等待检查";
    case State::Checking: return "检查中";
    case State::Available: return waveshare ? "长按 PWR 安装" : "长按 B 安装";
    case State::InstallPending: return "准备安装";
    case State::Downloading:
      if (update.progress == 100) return "正在安装";
      action = String("下载 ") + update.progress + "%";
      return String(update.bytesPerSecond / 1024) + " KiB/s";
    case State::UpToDate: return "已是最新";
    case State::Rebooting: return "正在重启";
    default: return "";
  }
}

void drawSystem() {
  const auto update = ota::status();
  const bool offer = update.state == ota::State::Available;
  label("更新与诊断", 0, -150, cyan, large);
  if (update.state == ota::State::Downloading)
    face.text((String("更新中，请勿关机  重试 ") + update.retries + " 次").c_str(), 0, -107, orange, 316, 17);
  else if (update.installing()) label("更新中，请勿关机", 0, -107, orange);
  else if (menuError) label(menuError, 0, -107, orange);
  else if (offer) face.text((String("新版本 v") + update.version).c_str(), 0, -107, green, 316, 17);
#ifdef VIBERING_WS175C
  else {
    String info = wsstore::available() ? "32 MiB  v" VIBERING_VERSION : "16 MiB  v" VIBERING_VERSION;
    if (menu.onUpdate()) info += "  点按检查";
    face.text(info.c_str(), 0, -107, muted, 316, 17);
  }
#else
  else face.text(menu.onUpdate() ? "v" VIBERING_VERSION "  A 切换  长按 A 返回  B 检查" :
                                   "v" VIBERING_VERSION "  A 切换  长按 A 返回", 0, -107, muted, 316, 17);
#endif
  String action = offer ? "安装更新" : update.installing() ? "正在更新" : "检查更新";
  const String value = updateLabel(update, action);
#ifdef VIBERING_WS175C
  const char* names[] = {action.c_str(), "Wi-Fi", "链路", "电池", "熄屏", "关机"};
  const String values[] = {value, transportWifi() ? "已连接" : String("未连接 ") + transportReason(),
      linkState(), battery.percent == -2 ? String("仅 USB") : battery.percent < 0 ? String("未知") :
      String(battery.percent) + (battery.charging ? "% 充电" : "%"),
      "立即熄屏", menu.onShutdown() ? "长按 PWR" : "点此选择"};
#else
  const char* names[] = {action.c_str(), "Wi-Fi", "原因码", "链路"};
  const String values[] = {value, transportWifi() ? "已连接" : "未连接",
                           String(transportReason()), linkState()};
#endif
  face.beginMenuRows(menu.rows(), menu.list.pixel());
  for (int i = 0; i < menu.rows(); ++i) {
    const auto row = dial::menuRow(i, menu.list.pixel());
    if (!dial::menuVisibleRow(row)) continue;
    face.menuSetting(row, i == menu.row, names[i], values[i].c_str(),
                     i == settings::updateRow && offer ? green : cyan);
  }
  face.endMenuRows();
  face.text("右滑返回", 0, 166, muted, 150, 17);
}

void pollDaily(uint32_t now) {
  const auto previous = yesterday.state;
  const auto day = yesterday.day;
  yesterday.tick(time(nullptr), now, available());
  if (yesterday.shouldFetch(menu.onDaily() && !screen.asleep, available() && session.caps.dailyStats, false) &&
      !receipt.pending() && !dictation::active() && !ota::pending()) {
    char request[160];
    yesterday.start(now, esp_random(), request);
    if (!transportSend(request)) yesterday.fail(millis());
  }
  if (menu.onDaily() && (day != yesterday.day || previous != yesterday.state)) dirty = true;
}

const char* dailyMessage() {
  if (!available()) return "请先连接 Zenava";
  if (!session.caps.dailyStats) return "工作台暂未提供统计";
  if (!yesterday.date[0]) return "等待校时";
  if (yesterday.state == daily::State::Denied) return "统计不可用，请核对授权";
  if (yesterday.state == daily::State::NotReady) return "昨日数据尚未就绪";
  if (yesterday.state == daily::State::Failed)
    return waveshare ? "获取失败，点按重试" : "获取失败，按 B 重试";
  return "正在获取昨日统计";
}

void drawMenu() {
  if (wifi_panel::active()) return wifi_panel::draw(face);
  if (!menu.inside) {
    face.settingsHub(menu.section, "VibeRing v" VIBERING_VERSION);
    return;
  }
  face.menuRing(menu.section);
  if (menu.section == settings::Connection) {
    WifiView wifi{};
    transportWifiView(wifi);
    const uint8_t slot = wifi.current ? wifi.current : wifi.preferred;
    const char* network = slot && slot <= wifi.saved ? wifi.names[slot - 1] : "";
    const auto status = transportStatus();
    const bool restricted = transportWifi() && transportRestricted();
    face.connectionPage(status, menu.row, transportConfigured(), zenava::bound(),
                        revokeConfirm, zenava::code().c_str(), zenava::status().c_str(), menuError,
                        restricted ? status.detail : network, menu.list.pixel());
    return;
  }
  if (menu.section == settings::Diagnostics) return drawSystem();
  label(menu.section == settings::Display ? "显示" : menu.section == settings::Alerts ? "提醒" : "语音",
        0, -150, cyan, large);
  if (menuError) label(menuError, 0, -107, orange);
  else if (menu.section == settings::Voice && menu.row == (waveshare ? 1 : 2))
    label(values[AutoSend] ? "转写后直接发送，不再确认" :
          waveshare ? "转写后长按 PWR 发送" : "转写后需长按 B 发送", 0, -107, muted);
  else if (menu.section == settings::Voice && menu.row == (waveshare ? 0 : 1))
    label("长录音需工作台支持", 0, -107, muted);
  else if (menu.section == settings::Voice && values[ToggleRecord])
    label("按 B 0.8 秒启动，短按结束", 0, -107, muted);
  else if (menu.onPreview()) label(waveshare ? "长按 PWR 切换消息范围" : "B 试听  长按 B 切换消息范围", 0, -107, muted);
  else label(waveshare ? "PWR 切换 · 点按修改" : "A 切换  B 修改", 0, -107, muted);
  face.beginMenuRows(menu.rows(), menu.list.pixel());
  for (int i = 0; i < menu.rows(); ++i) {
    const auto row = dial::menuRow(i, menu.list.pixel());
    if (!dial::menuVisibleRow(row)) continue;
    const char* title;
    String value;
    if (menu.section == settings::Alerts && i == menu.rows()-1) {
      title = waveshare ? "试听" : "试震试音";
      value = values[AllMessages] ? "所有消息" : "仅重点";
    } else {
      title = options[menuOption(i)];
      value = optionValue(menuOption(i));
    }
    face.menuSetting(row, i == menu.row, title, value.c_str());
  }
  face.endMenuRows();
  face.text("右滑返回", 0, 166, muted, 150, 17);
}

template<class Canvas>
void drawWake(Canvas& canvas, const uint16_t* image) {
  photo::drawSplash(canvas, image);
#ifdef VIBERING_WS175C
  const auto* pack = wake_dial::current();
  const auto utc = time(nullptr);
  if (!pack || utc < 1704067200) return;
  canvas.fillRoundRect(145, 324, 176, 56, 28, 0);
  uint16_t line[wake_dial::width];
  for (unsigned y = 0; y < wake_dial::height; ++y) {
    if (pack->row(utc, y, line)) photo::pushImage(canvas, 163, 336 + y, wake_dial::width, 1, line);
  }
#endif
}

constexpr dial::Box voiceButton = {0, 70, 276, 76, 38};

bool voiceSupported() { return session.caps.dictation && session.caps.pcm; }
bool voiceTargetAligned() {
  if (!voiceOpen || current().id.empty()) return false;
  // New gateways report the workspace's active session; older snapshots have
  // no active field, so the focused live session is the target.
  return !session.activePresent || current().id == session.activeTask;
}
bool voiceTargetReady() {
  if (!voiceTargetAligned() || !available() || !voiceSupported()) return false;
  return !session.activePresent || session.activeWritable;
}

bool alignVoiceTarget() {
  if (!voiceOpen || !session.activePresent) return false;
  const int live = session.find(session.activeTask);
  const int pos = live >= 0 ? deck.positionOfLive(live) : -1;
  if (pos < 0) return false;
  if (indexOf(focus) == pos) return false;
  page = pos / pageSize;
  focus = pos % pageSize;
  keys.changeView();
  dirty = true;
  return true;
}

void voiceHeading(char (&name)[40]) {
  const auto* row = deck.at(indexOf(focus));
  const auto& task = current();
  if (row && row->readable() && fits(row->preview.title, 2048)) {
    face.slotName(name, row->preview.title.c_str(), 320);
    return;
  }
  if (row && row->live < 0 && fits(row->name, 2048)) {
    face.slotName(name, row->name, 320);
    return;
  }
  face.slotName(name, task.label().empty() ? nullptr : task.label().c_str(), 320);
}

void drawVoicePage() {
  face.text("语音输入", 0, -146, dial::cyan, 206);
  char name[40];
  voiceHeading(name);
  const String caption = "当前对焦 · " + number(indexOf(focus));
  face.text(caption.c_str(), 0, -86, dial::muted, 220, 17);
  face.text(*name ? name : "无会话", 0, -42, *name ? dial::white : dial::muted, 320, 38);
  if (!voiceSupported()) {
    face.text("工作台暂不支持语音输入", 0, 8, dial::orange, 312);
    face.text("右滑返回", 0, 166, dial::muted, 150, 17);
    return;
  }
  if (!available()) {
    face.text("等待连接工作台", 0, 8, dial::orange, 312);
    face.box(voiceButton, dial::panel, dial::cyan);
    face.text("点按重试", 0, voiceButton.y, dial::cyan, 240);
    face.text("右滑返回", 0, 166, dial::muted, 150, 17);
    return;
  }
  if (!voiceTargetAligned()) {
    const char* reason = current().id.empty() && !session.activePresent
        ? "电脑上没有打开的会话" : "未对齐到当前会话";
    face.text(reason, 0, 8, dial::orange, 312);
    face.box(voiceButton, dial::panel, dial::cyan);
    face.text("点按重试", 0, voiceButton.y, dial::cyan, 240);
    face.text("右滑返回", 0, 166, dial::muted, 150, 17);
    return;
  }
  if (session.activePresent && !session.activeWritable) {
    face.text("当前会话不可写入", 0, 8, dial::orange, 312);
    face.box(voiceButton, dial::panel, dial::cyan);
    face.text("点按重试", 0, voiceButton.y, dial::cyan, 240);
    face.text("右滑返回", 0, 166, dial::muted, 150, 17);
    return;
  }
  face.box(voiceButton, dial::panel, dial::cyan);
  face.text("开始语音", 0, voiceButton.y, dial::white, 240, 38);
  face.text(waveshare ? "点按开始 · 长按 PWR 说话" : "点按开始 · 长按 B 说话",
            0, 130, dial::muted, 304, 17);
  face.text("右滑返回", 0, 166, dial::muted, 150, 17);
}

void openVoicePage() {
  if (voiceOpen || detail || menu.open) return;
  voiceOpen = true;
  alignVoiceTarget();
  keys.changeView();
  dirty = true;
}

void closeVoicePage() {
  if (!voiceOpen) return;
  voiceOpen = false;
  keys.changeView();
  dirty = true;
  sound::play(Cue::Back);
}

void retryVoiceTarget() {
  transportSend("{\"type\":\"sync\"}");
  sound::play(Cue::Step);
  dirty = true;
}

void startVoiceDictation(bool tapped = false) {
  if (!voiceTargetReady() || dictation::active()) return;
  const std::string& task = session.activePresent ? session.activeTask : current().id;
  const std::string& turn = session.activePresent ? session.activeTurn : current().turn;
  // A tapped button latches so the finger/button release cannot cut the clip;
  // a long-press start follows the same hold/toggle rule as reply recording.
  dictation::start(task.c_str(), turn.c_str(), false,
                   settings::voiceSeconds[values[VoiceDuration]], false,
                   tapped || waveshare || values[ToggleRecord], nullptr, nullptr, true);
  dirty = true;
}

void pullBadge(lgfx::LGFXBase& g, int dy) {
  float p = float(dy) / 72.f;
  if (p > 1.f) p = 1.f;
  const bool armed = dy >= 72;
  const int y = cy - 198 + int(26.f * p);
  const uint16_t ink = armed ? dial::panel : dial::white;
  g.fillCircle(cx, y, 27, armed ? dial::cyan : dial::panel);
  if (p > 0.05f) g.fillArc(cx, y, 33, 29, -90, -90.f + 360.f * p, armed ? dial::cyan : dial::muted);
  // Gear: centre ring plus eight teeth.
  g.drawCircle(cx, y, 8, ink);
  g.drawCircle(cx, y, 7, ink);
  for (int i = 0; i < 8; ++i) {
    const float a = i * 45.f * DEG_TO_RAD;
    const int x1 = cx + lroundf(11 * cosf(a)), y1 = y + lroundf(11 * sinf(a));
    const int x2 = cx + lroundf(16 * cosf(a)), y2 = y + lroundf(16 * sinf(a));
    g.drawWideLine(x1, y1, x2, y2, 3, ink);
  }
}

void render(uint32_t now) {
  static bool wasMoving = false;
  static uint32_t lastFrame = 0, lastWave = 0;
  const uint32_t powerMs = powerKey.duration(now);
  const bool powerPrompt = shuttingDown || powerMs >= 400;
  static bool splashDrawn = false;
  const bool splashNow = wakeSplash.showing(now) && photo::ready() && !powerPrompt;
  if (splashNow) {
    const auto* image = photo::pixels();
    if (image && (dirty || !splashDrawn)) {
      if (buffered) {
        drawWake(frame, image);
        frame.pushSprite(&lcd, 0, 0);
      } else {
        lcd.startWrite();
        drawWake(lcd, image);
        lcd.endWrite();
      }
      splashDrawn = true;
      dirty = false;
    }
    return;
  }
  splashDrawn = false;
  // The centered option's marquee keeps repainting only on the choice page.
  if (!dirty && detail && !menu.open && keys.idle() &&
      now-lastFrame >= 45 && marqueeActive())
    dirty = true;
  static bool hadPowerPrompt = false;
  if (hadPowerPrompt && !powerPrompt) dirty = true;  // Restore the page under a cancelled ring.
  hadPowerPrompt = powerPrompt;
  if (powerPrompt && !shuttingDown && now-lastFrame >= 50) dirty = true;
  if (menu.open && menu.section == settings::Connection && now-lastFrame >= 1000) dirty = true;
  if (menu.open && menu.section == settings::Diagnostics && now-lastFrame >= 250) dirty = true;
  if (detail || menu.open || voiceOpen || now-launchAt >= motion::launchMs || !buffered || !values[Animation])
    launching = false;
  arcFocus.select(focus, now);
  const bool holding = keys.confirming() || keys.chording() || keys.recordingHold() ||
                       keys.centerHold() || touchConfirmActive;
  if (!dirty && detail && ready() && (keys.confirming() || touchConfirmActive) &&
      now - lastFrame >= 33)
    dirty = true;
  // Restore the narrow left strip from the unchanged sprite as the back
  // indicator follows the finger. Never commit navigation before release.
  static int previousDrag = 0;
  const bool zoneDrag = buffered && ready() && ((current().card.approval && review.choosing) || pairedQuestion()) &&
                        keys.touching() && dial::approvalZone.contains(keys.touchX, keys.touchY);
  const int drag = buffered && !powerPrompt && !zoneDrag && (menu.open || detail)
                       ? min(100, keys.backDrag()) : 0;
  if (!dirty && (drag || previousDrag)) {
    if (drag == previousDrag || (drag && now-lastFrame < 30)) return;
    lastFrame = now;
    lcd.startWrite();
    lcd.setClipRect(cx-232, cy-34, 100, 68);
    frame.pushSprite(&lcd, 0, 0);
    lcd.clearClipRect();
    if (drag) {
      const int x = cx-204+drag/3;
      const bool armed = drag >= settings::Keys::backThreshold;
      lcd.fillCircle(x, cy, 26, armed ? cyan : panel);
      const auto ink = armed ? panel : white;
      lcd.drawWideLine(x+5, cy-11, x-6, cy, 3, ink);
      lcd.drawWideLine(x-6, cy, x+5, cy+11, 3, ink);
    }
    lcd.endWrite();
    previousDrag = drag;
    return;
  }
  previousDrag = 0;
  static int previousPull = 0;
  const int pullRaw = buffered && !powerPrompt && !zoneDrag && !menu.open && !detail && !voiceOpen &&
                      keys.touching() ? keys.touchDY() : 0;
  const int pull = pullRaw > 12 && pullRaw > abs(keys.touchDX()) ? pullRaw : 0;
  if (!dirty && (pull || previousPull)) {
    if (pull == previousPull || (pull && now-lastFrame < 30)) return;
    lastFrame = now;
    lcd.startWrite();
    lcd.setClipRect(cx-40, cy-233, 80, 104);
    frame.pushSprite(&lcd, 0, 0);
    lcd.clearClipRect();
    if (pull) pullBadge(lcd, pull);
    lcd.endWrite();
    previousPull = pull;
    return;
  }
  previousPull = 0;
  if (!dirty && !powerPrompt && historyOpen() && !dictation::active() &&
      historyOffset != reader.pixel()) {
    if (now-lastFrame < 32) return;
    lastFrame = now;
    historyOffset = reader.pixel();
    // Only transfer the seven-line viewport and its scroll thumb.
    if (!buffered) lcd.startWrite();
    face.historyBody(history, historyOffset, slotState(focus).color);
    if (buffered) {
      lcd.setClipRect(cx-146, cy+dial::TaskReader::top, 302, dial::TaskReader::height);
      frame.pushSprite(&lcd, 0, 0);
      lcd.clearClipRect();
    } else lcd.endWrite();
    return;
  }
  if (!dirty && reader.moving() && historyOpen() && !holding) return;
  // While a navigation gesture is down, sample its release before spending
  // another frame on ambient motion. Never defer a view or hold indicator.
  // Keep loop time available for the 20 ms audio frame cadence while waiting.
  if (!dirty && !menu.open && !holding && (!keys.idle() || dictation::protectedInput())) return;
  const bool fast = launching || holding || now-arcFocus.start < motion::focusMs;
  bool ambient = !available();
  if (!menu.open && now-screen.activeAt < idleMs()) {
    for (int i = 0; i < pageSize && !ambient; ++i) {
      if (detail && i != focus) continue;
      const auto color = slotState(i).color;
      ambient = detail ? (color == blue || color == orange) : color != dial::vacant;
    }
  } else ambient = false;
  const bool dailyPage = menu.onDaily();
  const bool hasReport = dailyPage && yesterday.state == daily::State::Ready && available();
  const bool moving = buffered && values[Animation] && !dictation::active() && !voiceOpen &&
                      (dailyPage ? hasReport && now-screen.activeAt < idleMs() :
                       !menu.open && (fast || ambient || receipt.pending()));
  const uint32_t interval = fast || (!detail && ambient) ? 40 : 66;
  if (!dirty && moving == wasMoving &&
      ((!moving && !holding) || now-lastFrame < interval)) return;
  lastFrame = now;
  wasMoving = moving;

  if (!buffered) lcd.startWrite();
  if (powerPrompt) {
    const bool armed = shuttingDown || powerKey.armed();
    surface->fillScreen(0);
    const int sweep = armed ? 360 : min(359, int(powerMs*360/settings::PowerKey::holdMs));
    surface->fillArc(cx, cy, 216, 206, 0, 360, panel);
    surface->fillArc(cx, cy, 216, 206, -90, -90+sweep, armed ? red : orange);
    face.text(shuttingDown ? "正在关机" : armed ? "松开关机" : "长按关机", 0, -18, white, 300, 38);
    face.text(shuttingDown ? deviceName : armed ? (waveshare ? "继续按住将强制关机" : "继续按住将进入下载模式")
                                                : "提前松开取消",
              0, 37, muted, 300, 17);
    if (buffered) frame.pushSprite(&lcd, 0, 0);
    else lcd.endWrite();
    dirty = false;
    return;
  }
  if (dailyPage) {
    const auto* report = hasReport ? &yesterday.report : nullptr;
    if (dirty) {
      face.x = cx;
      face.y = cy;
      surface->fillScreen(0);
      face.dailyPage(yesterday.date, report, dailyMessage());
    } else surface->fillArc(cx, cy, 231, 205, 0, 360, 0);
    face.dailyRing(report, now-dailyOpenedAt, moving);
  } else if (dirty) {
    face.x = cx;
    face.y = cy;
    surface->fillScreen(0);
    if (menu.open) drawMenu();
    else if (voiceOpen) {
      if (dictation::active()) dictation::draw(face, "语音输入");
      else drawVoicePage();
    }
    else if (detail) details();
    else overview();
  } else if (buffered && !menu.open && !voiceOpen) {
    // The text stays cached inside r=199. Only repaint the outer tracks.
    surface->fillArc(cx, cy, 231, 200, 0, 360, 0);
  }
  if (!menu.open && !detail && !voiceOpen && (dirty || (moving && !holding && now-lastWave >= 100))) {
    face.wave(focusColor(), moving ? now : 1200);
    lastWave = now;
  }
  if (!menu.open && !voiceOpen && (dirty || buffered)) orbit(now, moving);
  if (holding) {
    const bool confirmingCard = keys.confirming() || touchConfirmActive;
    const float progress = touchConfirmActive
        ? touchConfirmProgress
        : keys.confirming() ? keys.progress()
        : touchConfirmProgress > 0.f ? touchConfirmProgress : keys.progress();
    const uint16_t color = confirmingCard ? orange : keys.recordingHold() ? blue : cyan;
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
  if (pull > 0) {
    lcd.startWrite();
    pullBadge(lcd, pull);
    lcd.endWrite();
  }
  if (hasReport && yesterday.markShown()) uiPrefs.putUInt("dailyShown", yesterday.shown);
  dirty = false;
}

void tap(int x, int y) {
  if (!detail) {
    if (available() && dial::pending.contains(x, y)) {
      const int pending = nextPending();
      if (pending >= 0) return moveTo(pending, true);
      for (int i = 0; i < int(session.tasks.size()); ++i)
        if (session.tasks[i].waiting() && deck.positionOfLive(i) >= 0)
          return moveTo(deck.positionOfLive(i), true);
    }
    int target = x*x+y*y < 116*116 ? focus : dial::sector(x, y);
    for (int i = 0; i < pageSize; ++i) {
      if (dial::tiles[i].contains(x, y)) target = i;
    }
    if (deck.at(indexOf(target))) moveTo(indexOf(target), true);
  } else if (ready() && current().card.approval && review.choosing) {
    for (int i = 0; i < 2; ++i)
      if (dial::approvalCards[i].contains(x, y)) pick = i;
  } else return;
  dirty = true;
}

void updateFirmware(bool confirmed) {
  if (!transportWifi()) menuError = "请先连接 Wi-Fi";
  else if (receipt.pending() || dictation::directPending()) menuError = "请等待回执";
  else if (!confirmed && ota::status().state == ota::State::Available)
    menuError = waveshare ? "请长按 PWR 安装" : "请长按 B 安装";
  else if (!(confirmed ? ota::requestInstall() : ota::requestCheck())) menuError = "暂时无法更新";
}

bool saveOption(int i, uint8_t next) {
  if (values[i] == next) return true;
  if (uiPrefs.putUChar(optionKeys[i], next) != 1) {
    menuError = "保存失败";
    return false;
  }
  values[i] = next;
  return true;
}

void sleepDial();

void activateRow() {
  if (menu.onSystem()) {
    if (ota::status().installing()) return;
    if (menu.onUpdate()) updateFirmware(false);
#ifdef VIBERING_WS175C
    else if (menu.row == settings::sleepRow) {
      menu = {};
      sleepDial();
    } else if (menu.onShutdown()) {
      menuError = "请长按 PWR 关机";
    }
#endif
  } else if (menu.onPreview()) {
    if (!waveshare) testPulse.start(millis(), values[Vibration], values[BuzzTime]);
    sound::play(Cue::Preview);
    if (!values[Vibration] && !values[SoundMode])
      menuError = waveshare ? "声音已关闭" : "声音和震动均已关闭";
  } else if (menu.section == settings::Connection) {
    if (!transportConfigured()) menuError = "请先完成 USB 初始化";
    else if (menu.row == settings::wifiRow) wifi_panel::open();
    else if (menu.row == settings::reconnectRow) {
      if (transportReconnect()) invalidate();
      else if (!transportReconnecting()) menuError = "重连失败";
    } else if (zenava::bound()) {
      revokeConfirm = true;
      keys.drain();
    } else if (zenava::code().isEmpty()) {
      if (!clearHome()) menuError = "缓存清除失败";
      else if (!zenava::requestPair()) menuError = "暂时无法申请配对码";
    }
  } else {
    const int i = menuOption(menu.row);
    if (i == Vibration) {
      const int next = settings::nextBuzz(values[Vibration], values[BuzzTime]);
      if (next < 0) saveOption(Vibration, 0);
      else if (saveOption(BuzzTime, next)) saveOption(Vibration, 1);
    } else if (saveOption(i, (values[i]+1) % choices(i)) && (i == SoundMode || i == Volume)) {
      sound::configure(sound::Mode(values[SoundMode]), values[Volume]);
      sound::play(Cue::Preview);
    }
  }
}

void enterSection() {
  dailyFromHome = false;
  menu.enter();
  if (menu.onDaily()) dailyOpenedAt = millis();
  if (menu.section == settings::Connection && zenava::bound()) menu.row = settings::reconnectRow;
}

void menuInput(settings::Event event, int x, int y) {
  using settings::Event;
  menuError = nullptr;
  dirty = true;
  if (menu.onDaily()) {
    if (event == Event::ClickA || event == Event::LongA) {
      if (!dailyFromHome) return menu.back();
      menu = {};
      moveTo(indexOf(focus), false);
    } else if ((event == Event::ClickB && !waveshare) || (event == Event::Tap && waveshare)) {
      if (yesterday.state == daily::State::Failed || yesterday.state == daily::State::NotReady)
        yesterday.reset();
    }
    return;
  }
  if (wifi_panel::active()) return wifi_panel::input(event, x, y, millis());
  if (menu.onPreview() && event == Event::Confirm) {
    saveOption(AllMessages, !values[AllMessages]);
    return;
  }
  if (revokeConfirm) {
    revokeConfirm = false;
    if (event == Event::Confirm && zenava::bound()) {
      if (zenava::requestRevoke()) onCompanionScopeReset();
      else menuError = "暂时无法解绑";
    }
    return;
  }
#ifdef VIBERING_WS175C
  if (menu.onShutdown() && event == Event::Confirm) {
    if (!ws::hasPower()) menuError = "未检测到电源芯片";
    else if (receipt.pending() || dictation::active() || ota::status().installing())
      menuError = "请先完成当前操作";
    else {
      shuttingDown = true;
      sound::farewell(millis());
    }
    return;
  }
#endif
  if (menu.onUpdate() && event == Event::Confirm) updateFirmware(true);
  else if (event == Event::ClickB) {
    // Waveshare short PWR only moves. Tap enters a section or runs the row.
    if (waveshare) menu.navigate(Event::ClickA);
    else if (menu.inside) activateRow();
    else enterSection();
  } else if (event == Event::Tap) {
    if (!menu.inside) {
      menu.section = settings::hubSection(x, y);
      enterSection();
    } else {
      const int row = dial::menuHit(menu.rows(), menu.list.pixel(), x, y);
      if (row < 0) return;
      menu.row = row;
      activateRow();
    }
  } else menu.navigate(event);
  if (!menu.open) moveTo(indexOf(focus), false);
}

void menuAction(settings::Event event, int x, int y) {
  using settings::Event;
  const auto old = menu;
  const bool panelOpen = wifi_panel::active(), revoking = revokeConfirm;
  menuInput(event, x, y);
  if (panelOpen) return;  // Wi-Fi actions distinguish input, deletion and disabled keys.
  if (menuError) {
    sound::play(Cue::Blocked);
    uiDoubleBuzz(millis());
  }
  else if (event == Event::Confirm) sound::play(Cue::Lock);
  else if (!menu.open || (old.inside && !menu.inside) || (revoking && !revokeConfirm))
    sound::play(Cue::Back);
  else if ((!old.inside && menu.inside) || wifi_panel::active() || revokeConfirm)
    sound::play(Cue::Enter);
  else if (event == Event::ClickA || (waveshare && event == Event::ClickB && !menu.onDaily()))
    sound::play((menu.inside ? menu.row : menu.section) == 0 ? Cue::Wrap : Cue::Step);
  else if (old.inside && (event == Event::ClickB || event == Event::Tap)) {
    if (menu.section == settings::Alerts && (waveshare || menu.row != 0)) return; // preview or mute
    if (event == Event::Tap && dial::menuHit(menu.rows(), menu.list.pixel(), x, y) != menu.row) return;
    if (!menu.onDaily()) sound::play(Cue::Step);
  }
}

#ifndef VIBERING_WS175C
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
  const bool blocked = screen.asleep || otherInput || receipt.pending() ||
                       dictation::protectedInput() || dictation::directPending() || ota::status().installing();
  if (powerKey.poll(now, valid, powerPressed, blocked)) {
    M5.Power.setVibration(0);
    shuttingDown = true;
    sound::farewell(now);
  }
  if (!wasArmed && powerKey.armed()) sound::play(Cue::Power);
  dirty |= wasHolding != powerKey.holding() || wasArmed != powerKey.armed();
}
#endif

// Long A on the dial. The panel goes dark on the next input pass, through
// the same path as the idle timeout.
void sleepDial() {
  sound::play(Cue::Lock);
  screen.sleepNow();
  keys.block();
#ifdef VIBERING_WS175C
  powerKey.cancel();
#endif
}

void input(uint32_t now) {
  using settings::Event;
#ifdef VIBERING_WS175C
  const auto touch = ws::sample(now);
  // BOOT only sleeps/wakes; PWR (GPIO3 level) is the B input.
  const bool a = false, b = touch.pwr, touched = touch.touched;
  static bool previousTouch = false;
  const bool firstTouch = touched && !previousTouch;
  previousTouch = touched;
  if (touch.cancel) keys.block();
  // A press claimed by recording/confirmation cannot also become the
  // shutdown hold. Latch it from the previous frame's Keys state; the
  // release-to-shutdown path below then stays blocked for this press.
  static bool pwrClaimed = false;
  if (!b) pwrClaimed = false;
  else if (keys.confirming() || keys.recordingHold() || dictation::active() ||
           dictation::directPending()) pwrClaimed = true;
  const bool pwrWasHolding = powerKey.holding();
  const bool pwrWasArmed = powerKey.armed();
  const bool allowPowerHold = settings::powerHoldAllowed(menu.open, detail, wakeSplash.showing(now));
  if (powerKey.poll(now, ws::hasPower(), b,
                    pwrClaimed || !allowPowerHold || screen.asleep || touched ||
                    receipt.pending() || ota::status().installing() ||
                    dictation::protectedInput() || dictation::directPending())) {
    shuttingDown = true;
    sound::farewell(now);
  }
  if (!pwrWasArmed && powerKey.armed()) sound::play(Cue::Power);
  dirty |= pwrWasHolding != powerKey.holding() || pwrWasArmed != powerKey.armed();
  if (shuttingDown) return;
  // BOOT short-click sleeps from any screen. The press that woke the
  // panel must not sleep it again on release; long BOOT holds do nothing.
  static bool bootHeld = false, bootWoke = false;
  static uint32_t bootDownAt = 0;
  if (touch.boot && !bootHeld) {
    bootDownAt = now;
    bootWoke = screen.asleep;
  } else if (!touch.boot && bootHeld && !bootWoke && !b && !touched &&
             now - bootDownAt < settings::holdMs && !dictation::protectedInput() &&
             !ota::status().installing()) sleepDial();
  bootHeld = touch.boot;
  const bool interaction = touch.boot || b || touched;
#else
  const bool a = M5.BtnA.isPressed(), b = M5.BtnB.isPressed();
  const auto& touch = M5.Touch.getDetail();
  if (M5.Touch.getCount() > 1) keys.block();
  const bool touched = M5.Touch.getCount() && touch.isPressed();
  pollPower(now, a || b || touched);
  if (shuttingDown) return;
  const bool interaction = a || b || touched || powerPressed || M5.BtnPWR.wasClicked();
#endif
  const bool idle = screen.asleep || (!menu.open && !detail && !voiceOpen && keys.idle());
  const bool showDaily = yesterday.shouldShow(idle && !voiceOpen && !interaction && !wakeForMessage &&
      !receipt.pending() && !dictation::active() && !form.hasDraft() && notice.isEmpty() &&
      available() && !ota::pending());
  if (showDaily) {
    sound::play(Cue::Daily);
    // A sleeping panel can still have a detail or settings page underneath.
    if (detail) moveTo(indexOf(focus), false);
    menu.open = true;
    menu.section = settings::Yesterday;
    enterSection();
    dailyFromHome = true;
    keys.drain();
    dirty = true;
  }
  const bool notify = wakeForMessage || buzzForCompletion;
  wakeForMessage = false;
  const bool updating = menu.onSystem() && ota::status().installing();
  const bool capturing = dictation::protectedInput() && !dictation::reviewing();
  const auto change = screen.update(now, offMs(), interaction || updating || capturing, notify || showDaily);
  if (change == settings::Screen::Sleep) {
    reader.stop();
    wakeSplash.skip();
    dictation::cancel();
    wifi_panel::close();
    keys.drain();
    pick = -1;
    revokeConfirm = false;
    menu.list.stop();
    voiceOpen = false;
    if (waveshare && menu.onSystem()) menu.enter();
    // Blank the old frame before sleep so waking cannot flash stale task text.
    lcd.fillScreen(0);
    lcd.sleep();
    return;
  }
  if (change == settings::Screen::Wake) {
    keys.drain();  // Single keys only wake. A+B can continue into settings.
    lcd.wakeup();
    if (notify) ++messageWakes;
    if (interaction && values[WakePhoto] && photo::prepareWake()) wakeSplash.start(millis());
  }
  if (notify || change == settings::Screen::Wake) {
    lcd.setBrightness(brightnessLevels[values[Brightness]]);
    screen.activeAt = millis();
    if (buzzForCompletion) {
      messagePulse.start(screen.activeAt, values[Vibration], values[BuzzTime]);
      buzzForCompletion = false;
    }
    dirty = true;
    if (change == settings::Screen::Wake) return;
  }
  if (screen.asleep) return;
  if (powerPressed && !dictation::protectedInput()) {
    if (dictation::active()) dictation::cancel();
    keys.block();
    pick = -1;
    revokeConfirm = false;
    dirty = true;
    return;
  }
  const bool waitingPrompt = dictation::directPending();
  if (!waitingPrompt && dictation::active()) {
#ifdef VIBERING_WS175C
    // The transport task can drop the link between loop() and this sample.
    if (session.synced && !transportOnline()) invalidate();
    const bool localCapture = dictation::awaitingLink();
#else
    constexpr bool localCapture = false;
#endif
    if (!localCapture && dictation::protectedInput() && !canDictate() && !(voiceAnswer() && voiceAvailable())) {
      dictation::cancel();
      keys.drain();
      dirty = true;
      return;
    }
#ifdef VIBERING_WS175C
    // A touch that started in the cancel target wins over a simultaneous
    // PWR release. Scrolling across it must not cancel the draft.
    if (firstTouch && !dictation::reviewing() && !dictation::retrying() &&
        !wakeSplash.showing(now) && dictation::touchCancel(touch.x-cx, touch.y-cy)) {
      dictation::cancel();
      keys.block();
      sound::play(Cue::Cancel);
      dirty = true;
      return;
    }
#endif
    dirty |= dictation::poll(b);
    if (!dictation::protectedInput() || powerPressed) {
      keys.block();
      return;
    }
  }
  if (voiceOpen && !dictation::active()) alignVoiceTarget();
  const bool confirming = keys.confirming(), recordingHold = keys.recordingHold(), center = keys.centerHold();
  const bool charging = confirming || keys.chording() || center;
  const float previous = charging ? keys.progress() : 0.f;
  const bool systemConfirm = (menu.onShutdown() && !ota::status().installing()) ||
      (menu.onUpdate() && ota::status().state == ota::State::Available);
  const bool choiceTap = detail && !menu.open && ready() &&
      (current().card.approval ? review.choosing
                               : (form.active() && form.page == questions::Page::Choices));
  Event event = dictation::protectedInput()
      ? dictation::gesture(keys, now, a, b, touched, touch.x-cx, touch.y-cy)
      : keys.poll(now, a, b, touched, !menu.open && (receipt.pending() || waitingPrompt),
                  canSubmit() || revokeConfirm || systemConfirm ||
                  wifi_panel::confirmingDelete() || menu.onPreview(),
                  touch.x-cx, touch.y-cy,
                  ((canDictate() || (voiceAnswer() && voiceAvailable())) && !dictation::active()) ||
                      (voiceOpen && voiceTargetReady()),
                  !menu.open && !detail && !voiceOpen, menu.onPreview(),
                  // The 1.75C PWR key is toggle-only: a long hold would
                  // otherwise run into the PMU hardware power-off. Voice
                  // answers use the same 0.8 s hold the page asks for.
                  (canDictate() || (waveshare && voiceAnswer() && voiceAvailable())) &&
                  (waveshare || values[ToggleRecord]), choiceTap);
  if (keys.confirming() || keys.chording() || keys.centerHold()) {
    const auto beat = sound::beat(previous, keys.progress());
    sound::play(beat);
    if (beat != Cue::Silent) uiBuzz(now, 35, 200);
  } else if (charging && previous >= .2f && event != Event::Confirm && event != Event::Toggle &&
             event != Event::Voice && event != Event::ClickB) {
    sound::play(Cue::Cancel);
    uiBuzz(now, 25, 170);
  }
  // Press-and-hold on the selected card (touch) confirms like holding B/PWR.
  if (now && !wakeSplash.showing(now)) {
    if (keys.touching()) {
      const int tx = touch.x - cx, ty = touch.y - cy;
      if (!touchConfirmActive && !touchConfirmFired) {
        if (canSubmit() && touchHoldTarget(keys.touchX, keys.touchY) &&
            abs(tx - keys.touchX) < 14 && abs(ty - keys.touchY) < 14) {
          touchConfirmActive = true;
          touchConfirmSince = now;
          touchConfirmPrevious = 0.f;
          touchConfirmProgress = 0.f;
        }
      } else if (touchConfirmActive) {
        if (abs(tx - keys.touchX) >= 14 || abs(ty - keys.touchY) >= 14 ||
            !canSubmit() || !touchHoldTarget(keys.touchX, keys.touchY)) {
          if (touchConfirmProgress >= .2f) {
            sound::play(Cue::Cancel);
            uiBuzz(now, 25, 170);
          }
          touchConfirmActive = false;
          touchConfirmProgress = 0.f;
        } else {
          touchConfirmProgress = min(1.f, float(now - touchConfirmSince) / float(settings::holdMs));
          const auto beat = sound::beat(touchConfirmPrevious, touchConfirmProgress);
          sound::play(beat);
          if (beat != Cue::Silent) uiBuzz(now, 35, 200);
          touchConfirmPrevious = touchConfirmProgress;
          if (touchConfirmProgress >= 1.f) {
            touchConfirmFired = true;
            touchConfirmActive = false;
            touchConfirmProgress = 0.f;
            uiDoubleBuzz(now);
            submit();
            keys.drain();
            dirty = true;
            return;
          }
        }
      }
    } else {
      if (touchConfirmActive) {
        if (touchConfirmProgress >= .2f) {
          sound::play(Cue::Cancel);
          uiBuzz(now, 25, 170);
        }
        touchConfirmActive = false;
        touchConfirmProgress = 0.f;
      }
      touchConfirmFired = false;
    }
  }
  dirty |= confirming != keys.confirming() || recordingHold != keys.recordingHold() ||
           center != keys.centerHold();
  if (menu.open && menu.inside && !menu.onDaily() && !revokeConfirm && !wakeSplash.showing(now)) {
    if (wifi_panel::active()) dirty |= wifi_panel::scroll(now, keys, touch.y-cy, values[Animation]);
    else dirty |= menu.list.update(now, keys, touch.y-cy, menu.rows(), menu.row, values[Animation]);
    // The finger already moved the list; release must not navigate or act again.
    if (event == Event::Older || event == Event::Newer) return;
  }
  if (historyOpen() && !dictation::active() && !wakeSplash.showing(now) &&
      (keys.idle() || keys.touching())) {
    const bool wasBottom = reader.bottom();
    const int before = reader.pixel();
    reader.update(now, keys.touching(), keys.verticalDrag(), keys.touchY, touch.y-cy, values[Animation]);
    // A finger already moved the viewport while down. Only B/PWR adds a line.
    if (event == Event::ClickB) reader.step();
#ifdef VIBERING_WS175C
    if (extendedHistory && before != reader.pixel() &&
        deck.bookmark(indexOf(focus), reader.pixel())) history_cache::changed(now);
#endif
    if (!wasBottom && reader.bottom()) {
      sound::play(Cue::Bottom);
      if (!waveshare && values[Vibration] && !messagePulse.active) {
        bottomAt = now;
        bottomPulse = true;
      }
    } else if (event == Event::ClickB && reader.pixel() != before) sound::play(Cue::Scroll);
  } else reader.stop();
  // Continuous approval and question controllers sample every input pass so
  // reading inertia, wheel snapping and auto-advance stay smooth.
  if (ready() && !dictation::protectedInput() && !wakeSplash.showing(now) &&
      (keys.idle() || keys.touching())) {
    const auto& card = current().card;
    if (card.approval) {
      if (!review.choosing) {
        const int before = review.text.pixel();
        const bool wasMoving = review.text.moving();
        review.update(now, keys.touching(), keys.verticalDrag(), keys.touchY,
                      touch.y-cy, values[Animation]);
        if (event == Event::Tap) review.text.stop();
        if (event == Event::ClickB) {
          if (review.text.scrollable() && !review.text.atEnd()) {
            review.text.step();
            sound::play(Cue::Scroll);
          } else {
            review.skipReading();
          }
          dirty = true;
          event = Event::None;
        } else if (event == Event::Tap || event == Event::Older || event == Event::Newer) {
          if (event == Event::Newer && review.swipeAdvances()) {
            review.skipReading();
            dirty = true;
          }
          event = Event::None;
        }
        if (review.text.pixel() != before || review.text.moving() != wasMoving) dirty = true;
        if (review.choosing) {
          sound::play(Cue::Page);
          dirty = true;
        }
      } else {
        if (event == Event::Older) {
          review.reread();
          decisionDrag = false;
          resetTouchConfirm();
          keys.block();
          sound::play(Cue::Page);
          dirty = true;
          return;
        }
        const bool inZone = keys.touching() && dial::approvalZone.contains(keys.touchX, keys.touchY);
        if (keys.touching()) {
          if (inZone) decisionDrag = true;
          const int dx = keys.horizontalDrag();
          if (decisionDrag && dx != 0) {
            const int want = dx > 24 ? 1 : dx < -24 ? 0 : pick;
            if (want >= 0 && want != pick) {
              pick = want;
              sound::play(Cue::Step);
              uiBuzz(now, 18);
              dirty = true;
            }
          }
          if (event == Event::Older || event == Event::Newer) event = Event::None;
        } else if (decisionDrag) {
          if (event == Event::LongA || event == Event::NextPage) {
            event = Event::None;
            dirty = true;
          }
          decisionDrag = false;
        }
      }
    } else if (pairedQuestion()) {
      const auto& q = card.items[form.index];
      if (event == Event::Older || event == Event::Newer) {
        form.navigate(card.items, event == Event::Older && !form.last(card.items));
        sound::play(Cue::Page);
        dirty = true;
        event = Event::None;
      } else if (keys.touching() && dial::approvalZone.contains(keys.touchX, keys.touchY)) {
        const int dx = keys.horizontalDrag();
        if (abs(dx) > 24 && form.pickedCard(q) != (dx > 0 ? 1 : 0)) {
          form.pickCard(card.items, dx > 0 ? 1 : 0);
          sound::play(Cue::Step);
          dirty = true;
        }
      } else if (decisionDrag && event == Event::LongA) event = Event::None;
      decisionDrag = keys.touching() && dial::approvalZone.contains(keys.touchX, keys.touchY);
    } else if (form.active() && (form.reading() || form.page == questions::Page::Choices)) {
      const auto beforePage = form.page;
      const int beforeFocus = form.focus;
      const uint32_t beforeSnaps = form.wheel.snaps;
      if (keys.touching() && !keys.verticalDrag())
        form.navigating = form.page == questions::Page::Choices &&
            form.navigationZone(card.items[form.index], keys.touchX, keys.touchY);
      const bool navigate = form.navigating;
      if (!keys.touching()) form.navigating = false;
      const bool swipe = event == Event::Newer || event == Event::Older;
      if (navigate && swipe) {
        const auto result = form.navigate(card.items, event == Event::Older);
        if (result == questions::Effect::Blocked) sound::play(Cue::Blocked);
        dirty = true;
      } else if (form.readerSwipeReady() && event == Event::Newer) {
        form.choices(card.items);
        dirty = true;
      } else if (form.tick(card.items, now, keys.touching() && !navigate, keys.verticalDrag() && !navigate,
                           keys.touchY, touch.y-cy, values[Animation])) dirty = true;
      if (form.page != beforePage) {
        sound::play(Cue::Page);
      } else if (form.focus != beforeFocus) {
        sound::play(Cue::Step);
        uiBuzz(now, 18);
      } else if (form.wheel.snaps != beforeSnaps) {
        uiBuzz(now, 18);
      }
      if ((event == Event::Older || event == Event::Newer) &&
          (form.reading() || form.page == questions::Page::Choices))
        event = Event::None;
    }
  } else if (decisionDrag && !keys.touching()) {
    decisionDrag = false;
  }
  if (event == Event::NextPage && detail) event = Event::None;  // Left swipes are not paging any more.
  if (event == Event::None) return;
  if (wakeSplash.showing(now)) {
    wakeSplash.skip();
    keys.block();
    dirty = true;
    return;
  }
  if (dictation::protectedInput()) {
    if (event == Event::LongA) {
      dictation::cancel();
      keys.block();
      sound::play(Cue::Cancel);
    } else if (event == Event::Confirm && dictation::retrying() &&
               (canDictate() || (voiceAnswer() && voiceAvailable()))) dictation::retry();
    else if (event == Event::Confirm && canDictate()) dictation::confirm();
    else if (dictation::reviewing()) dictation::scroll(event);
    dirty = true;
    return;
  }
  if (event == Event::Cancel) {
    pick = -1;
    revokeConfirm = false;
    dirty = true;
    return;
  }
  if (event == Event::Voice) {
    if (wifi_panel::editingPassword()) {
      keys.changeView();
      return;
    }
    if (receipt.pending() || dictation::directPending()) {
      notice = "请等待回执";
      noticeAt = millis();
      keys.changeView();
      dirty = true;
      return;
    }
    openVoicePage();
    if (voiceOpen) sound::play(Cue::Lock);
    return;
  }
  if (event == Event::Toggle) {
    if (wifi_panel::editingPassword()) return menuAction(Event::LongA, 0, 0);
    if (ready() && form.hasDraft()) {
      if (form.page == questions::Page::Draft)
        form.input(current().card.items, Event::LongA);
      else form.show(questions::Page::Exit);
      dirty = true;
      return;
    }
    const bool entering = !menu.open;
    wifi_panel::close();
    menu = {};
    menu.open = entering;
    if (entering) voiceOpen = false;
    menuError = nullptr;
    revokeConfirm = false;
    notice = "";
    moveTo(indexOf(focus), false);
    sound::play(Cue::Lock);
    return;
  }
  if (menu.open) return menuAction(event, keys.touchX, keys.touchY);
  if (voiceOpen) {
    if (event == Event::LongA) return closeVoicePage();
    if (dictation::active()) return;
    if (event == Event::Record) {
      if (voiceTargetReady()) startVoiceDictation();
      else sound::play(Cue::Blocked);
      return;
    }
    if (event == Event::Tap || event == Event::ClickB) {
      if (voiceTargetReady()) startVoiceDictation(true);
      else if (!voiceTargetAligned() || !available() ||
               (session.activePresent && !session.activeWritable)) retryVoiceTarget();
      else sound::play(Cue::Blocked);
      return;
    }
    return;
  }
  if (receipt.pending()) return;
  // Works offline and with no session: the dial is the only view where
  // long A has no other meaning. A detail page uses it to go back.
  if (!detail && event == Event::LongA && !available()) return sleepDial();
  if (!detail && (event == Event::NextPage || event == Event::PrevPage)) {
    // Page navigation is read-only, including when showing cached names offline.
    const int pages = deck.pages();
    if (pages > 1) {
      const int delta = event == Event::NextPage ? 1 : -1;
      moveTo(((page + pages + delta) % pages) * pageSize, false);
      sound::play(Cue::Page);
    }
    return;
  }
  if (ready() && form.active()) {
    if (event == Event::Confirm) {
      uiDoubleBuzz(now);
      return submit();
    }
    if (event == Event::ClickB && waveshare &&
        (form.page == questions::Page::Choices || form.cyclesFocus())) {
      const int beforeFocus = form.focus;
      const auto beforePage = form.page;
      const bool beforeDiscard = form.discardSelected;
      if (form.page == questions::Page::Choices)
        form.advanceOrStep(current().card.items, now);
      else
        form.input(current().card.items, Event::ClickA, 0, 0, now);
      if (form.page != beforePage) {
        sound::play(Cue::Page);
      } else if (form.focus != beforeFocus || form.discardSelected != beforeDiscard) {
        sound::play(Cue::Step);
        uiBuzz(now, 18);
      }
      keys.changeView();
      dirty = true;
      return;
    }
    if (event == Event::Record && voiceAnswer() && voiceAvailable()) {
      form.warning = nullptr;
      const auto& card = current().card;
      dictation::start(current().id.c_str(), current().turn.c_str(), true, 30, false, waveshare,
                       card.request.c_str(), card.items[form.index].id.c_str());
    } else {
      const auto before = form.page;
      const int beforeFocus = form.focus;
      const auto result = form.input(current().card.items, event, keys.touchX, keys.touchY, now);
      if (result == questions::Effect::Close) {
        moveTo(indexOf(focus), false);
        sound::play(Cue::Back);
      } else if (result == questions::Effect::Blocked) {
        sound::play(Cue::Blocked);
        uiDoubleBuzz(now);
      } else if (form.page != before) sound::play(Cue::Page);
      else if (!form.reading()) {
        sound::play(Cue::Step);
        uiBuzz(now, 18);
      }
    }
    keys.changeView();
    dirty = true;
    return;
  }
  const bool wasDetail = detail;
  const int oldPage = page, oldFocus = focus, oldPick = pick;
  if (event == Event::Record && canDictate()) {
    dictation::start(current().id.c_str(), current().turn.c_str(), false,
                     settings::voiceSeconds[values[VoiceDuration]], values[AutoSend],
                     waveshare || values[ToggleRecord]);
    dirty = true;
  } else if (ready() && current().card.approval &&
             (event == Event::ClickB || event == Event::Older || event == Event::Newer)) {
    if (event == Event::ClickB && review.choosing && waveshare) {
      pick = (pick + 1) % 2;
      sound::play(Cue::Step);
      uiBuzz(now, 18);
      dirty = true;
    }
    return;  // Reading scroll and choice drags are handled by the controller above.
  } else if (historyOpen() && (event == Event::ClickB || event == Event::Older || event == Event::Newer)) {
    return;  // Already handled by the pixel reader above.
  } else if (event == Event::Tap) tap(keys.touchX, keys.touchY);
  else if (event == Event::LongA && detail) {
    moveTo(indexOf(focus), false);  // Leave without submitting, even with a selection.
  } else if (event == Event::LongA) {
    sleepDial();
    return;
  } else if (event == Event::ClickA) {
    if (!detail && deck.size()) moveTo((indexOf(focus)+1) % deck.size(), false);
    else if (!ready()) moveTo(indexOf(focus), false);
    else if (current().card.approval && review.choosing) {
      pick = (pick+1) % 2;  // Tool approvals only; questions own their focus.
      dirty = true;
    } else if (current().card.approval) {
      sound::play(Cue::Blocked);
      uiDoubleBuzz(now);
    }
  } else if (event == Event::ClickB) {
    if (!detail && (preview() || !current().id.empty())) moveTo(indexOf(focus), true);
    else if (!ready()) moveTo(indexOf(focus), false);
  } else if (event == Event::Confirm) {
    uiDoubleBuzz(now);
    return submit();
  }
  if (detail != wasDetail) sound::play(detail ? Cue::Enter : Cue::Back);
  else if (oldPick != pick) {
    sound::play(pick < 0 ? Cue::Cancel : Cue::Step);
    uiBuzz(now, 18);
  }
  else if (oldPage != page && event != Event::ClickA) sound::play(Cue::Page);
  else if (oldFocus != focus || oldPage != page)
    sound::play(current().waiting() ? Cue::FocusPending :
                indexOf(focus) == 0 ? Cue::Wrap : Cue::Step);
  else if (event == Event::ClickB && ready() && pick < 0) {
    sound::play(Cue::Blocked);
    uiDoubleBuzz(now);
  }
}

void feedback(uint32_t now) {
  static uint32_t signalAt = now - 2000;
  const bool wifi = transportWifi();
  sound::tick(now, wifi, available(), screen.asleep);
  if (wifi != (wifiBars >= 0) || (wifi && now-signalAt >= 2000)) {
    signalAt = now;
    const int bars = connection::wifiBars(wifi, transportRssi());
    if ((bars != wifiBars || !available()) && !detail && !menu.open) dirty = true;
    wifiBars = bars;
  }
  // The PM1 estimates charge from battery voltage. Sample on the UI thread,
  // independently of Wi-Fi, and repaint only if the indicator has changed.
  static uint32_t sampledAt = now - 10000;
  if (now - sampledAt >= 10000) {
    sampledAt = now;
#ifdef VIBERING_WS175C
    dial::Battery reading{-1, false};
    reading.percent = ws::batteryPercent(reading.charging);
#else
    const dial::Battery reading{M5.Power.getBatteryLevel(), M5.Power.isCharging()};
#endif
    if (reading.percent != battery.percent || reading.charging != battery.charging) {
      battery = reading;
      if (!detail && !menu.open) dirty = true;
    }
  }
  static int lastBrightness = -1;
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
#ifndef VIBERING_WS175C
  static int motor = 0;
  const bool buzzing = messagePulse.running(now, values[Vibration] && !screen.asleep);
  const bool testing = testPulse.running(now, values[Vibration] && !screen.asleep);
  const bool uiPulse = values[Vibration] && !screen.asleep &&
      ((now - buzz1From < buzz1To - buzz1From) || (now - buzz2From < buzz2To - buzz2From));
  if (now-bottomAt >= 65 || buzzing || testing || !values[Vibration] || screen.asleep) bottomPulse = false;
  int level = buzzing || testing ? settings::Pulse::level : 0;
  if (bottomPulse) level = 120;
  if (uiPulse) level = max(level, int(buzzLevel));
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
#endif
}
}  // namespace

DisplayStatus displayStatus() {
  DisplayStatus out{};
  out.asleep = screen.asleep;
  out.timeoutSeconds = offMs()/1000;
  out.powerKeyGuard = powerKeyEnabled;
  out.vibration = values[Vibration];
  out.allMessages = values[AllMessages];
  out.wakePhoto = values[WakePhoto];
  out.photoReady = photo::ready();
  out.vibrationMs = waveshare ? 0 : settings::buzzTimes[values[BuzzTime]];
  out.brightness = screen.asleep ? 0 : lcd.getBrightness();
  out.cachedSlots = cachedSlots;
  if (available()) {
    for (const auto& t : session.tasks) {
      out.voiceSlots += t.voice(session.caps);
      out.previewSlots += session.caps.preview;
    }
  }
  out.messageWakes = messageWakes;
  out.messageBuzzes = messageBuzzes;
  out.motorErrors = motorErrors;
  return out;
}

void onCompanionScopeReset() {
#ifdef VIBERING_WS175C
  suspendedVoice = {};
  suspendedQuestion = -1;
  dictation::clearCache();
#endif
  invalidate();
  clearHome();
  lastGrant = {};
  notified.clear();
  completions.seen.clear();
  attempted.clear();
  keys.block();
}

void requestPhotoChunk() {
  const unsigned offset = photo::uploadReceived();
  char request[128];
  snprintf(request, sizeof(request),
           "{\"type\":\"photo.get\",\"id\":\"photo-%u\",\"offset\":%u}",
           offset, offset);
  if (!transportSend(request)) photoSync.abort();
}

bool onCompanionMessage(const String& text) {
  JsonDocument doc;
  if (!deserializeJson(doc, text) && doc.is<JsonObject>()) {
    const auto root = doc.as<JsonObjectConst>();
    const auto type = companion::field(root["type"]);
    if (type == "welcome") {
      invalidate();
      companion::Projection next;
      if (!zenava::mayDisplay() || !next.welcome(root)) {
        onCompanionScopeReset();
        return false;
      }
      bool changed = lastGrant.status && !lastGrant.sameGrant(next.caps);
#ifdef VIBERING_WS175C
      if (extendedHistory && (!next.caps.preview || history_cache::grantChanged(next.caps)))
        changed = true;
#endif
      if (changed) onCompanionScopeReset();
      else if (!next.caps.preview) clearHome();
      lastGrant = next.caps;
      session = std::move(next);
      if (root["photoRev"].is<uint32_t>()) photoSync.offer(session.photoRev);
      return true;
    }
    if (photo::isReply(session.synced, root["type"])) {
      const auto result = photoSync.receive(root);
      if (result == photo::Sync::More) requestPhotoChunk();
      if (result == photo::Sync::Saved) dirty = true;
      return true;
    }
    if (type == "ack" && available()) {
#ifdef VIBERING_WS175C
      const auto before = session.caps;
#endif
      receiveAck(root);
#ifdef VIBERING_WS175C
      if (extendedHistory && companion::field(root["code"]) == "forbidden" &&
          !before.sameGrant(session.caps)) {
        onCompanionScopeReset();
        return false;  // Require a fresh welcome after a grant was withdrawn.
      }
#endif
    }
    if (type != "snapshot") return true;
    if (snapshot(root)) {
#ifdef VIBERING_WS175C
      dirty |= dictation::syncCache(session);
#endif
      if (photoSync.start(available())) requestPhotoChunk();
      return true;
    }
  }
  invalidate();
  return false;
}

void setup() {
#ifdef VIBERING_WS175C
  if (!ws::beginBoard()) {
    Serial.begin(115200);
    for (;;) {
      Serial.println("waveshare-175c: display initialization failed");
      delay(2000);
    }
  }
#else
  auto cfg = M5.config();
  cfg.fallback_board = m5::board_t::board_M5StopWatch;
  cfg.internal_mic = true;
  cfg.internal_spk = true;
  cfg.serial_baudrate = 0;
  M5.begin(cfg);
  powerKeyEnabled = configurePowerKey();
#endif
  loadOptions();
  if (waveshare) values[Vibration] = 0;
#ifdef VIBERING_WS175C
  if (const uint32_t pwrOffMs = ws::powerOffLevelMs()) powerKey.setWindow(pwrOffMs);
  wsstore::begin();
  flashdiag::begin();
#endif
  sound::configure(sound::Mode(values[SoundMode]), values[Volume]);
  cx = lcd.width()/2;
  cy = lcd.height()/2;
  // One reusable RGB565 buffer (~424 KiB) avoids black flashes on the AMOLED.
  frame.setPsram(true);
  frame.setColorDepth(16);
  buffered = psramFound() && frame.createSprite(lcd.width(), lcd.height());
  if (buffered) surface = &frame;
  face.init(*surface, captionData, bodyData, titleData);
  photo::begin();
  transportBegin();
  restoreHome();
  launchAt = screen.activeAt = millis();
  sound::play(Cue::Boot);
  sound::tick(launchAt, false, false, false);
}

void loop() {
  if (session.synced && !transportOnline()) invalidate();
  transportLoop();
#ifdef VIBERING_WS175C
  flashdiag::update(ota::status());
  if (!voice::recording()) flashdiag::tick();
  dictation::tickCache();
  if (!dictation::awaitingLink() && !suspendedVoice.id.empty()) {
    suspendedVoice = {};
    suspendedQuestion = -1;
    if (const auto* status = dictation::resultMessage()) {
      notice = status;
      noticeAt = millis();
    }
    moveTo(0, false);
  }
  if (!ota::status().installing() && !dictation::active() && !history_cache::busy())
    private_cache::tick();
#else
  M5.update();
#endif
  const uint32_t now = millis();
  if (session.synced && !transportOnline()) invalidate();
  static bool wasBound = false, wasConfigured = false;
  const bool bound = zenava::bound(), configured = transportConfigured();
  if (bound != wasBound || configured != wasConfigured) dirty = true;
  static uint32_t clearedPhotos = 0;
  if (!bound && wasBound) {
    photoSync.reset();
    if (clearedPhotos == photo::clearGeneration()) photo::clear();
  }
  if (clearedPhotos != photo::clearGeneration()) {
    clearedPhotos = photo::clearGeneration();
    wakeSplash.skip();
    dirty = true;
  }
  const bool allowed = zenava::mayDisplay();
  bool resetScope = session.caps.status || lastGrant.status || cachedSlots || deck.size();
#ifdef VIBERING_WS175C
  static bool wasAllowed = false;
  resetScope |= extendedHistory && wasAllowed;
  wasAllowed = allowed;
#endif
  if (!allowed && resetScope)
    onCompanionScopeReset();
  wasBound = bound;
  wasConfigured = configured;
  if (!bound && revokeConfirm) {
    revokeConfirm = false;
    keys.drain();
    dirty = true;
  }
  expireHistory(now);
  if (form.expireDraft(now)) {
    keys.drain();
    dirty = true;
  }
  // A sent prompt belongs to the connection, not the current page. Keep
  // querying its original ID even while keys are held or settings are open.
  if (dictation::directPending()) dirty |= dictation::poll(false);
  if (dictation::resultMessage() && !historyOpen()) {
    if (voiceAnswer()) form.warning = dictation::resultMessage();
    else {
      notice = dictation::resultMessage();
      noticeAt = millis();
    }
    dictation::cancel();
    dirty = true;
  }
  const auto action = receipt.poll(now);
  if (action == companion::Receipt::Uncertain ||
      (action == companion::Receipt::Query && (!available() ||
       !transportSend(String("{\"type\":\"result\",\"id\":\"") + receipt.id.c_str() + "\"}"))))
    finish("请到工作台核对");
  if (!notice.isEmpty() && millis()-noticeAt >= 3500) {
    notice = "";
    dirty = true;
  }
  if (!shuttingDown) {
    pollDaily(now);
    input(now);
  }
#ifdef VIBERING_WS175C
  serviceHistory(millis());
#endif
  if (shuttingDown) {
    // Keep draining the transport above, but do not let a new notification
    // replace the closing phrase. A boot-time OTA may have begun meanwhile.
    if (sound::farewellFinished(now)) {
#ifdef VIBERING_WS175C
      if (!ota::status().installing() && ws::powerOff()) delay(300);
      menu.enter();
      menuError = ota::status().installing() ? "更新中，请勿关机" : "未断电，请检查供电";
#else
      if (!ota::status().installing()) M5.Power.M5pm1.powerOff();
#endif
      shuttingDown = false;
      dirty = true;
      keys.block();
    } else if (dirty) render(now);
    delay(10);
    return;
  }
  if (wifi_panel::tick(millis())) {
    keys.changeView();
    dirty = true;
  }
  feedback(millis());
  if (wakeSplash.expire(millis())) dirty = true;
  if (!screen.asleep) render(millis());
  delay(screen.asleep ? 15 : 5);
}
