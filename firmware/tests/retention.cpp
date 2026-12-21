#include "retention.h"
#include <cassert>

using namespace retention;
using companion::Projection;
using companion::Task;
constexpr uint32_t start = firstClock + 10000;

static void label(char (&name)[40], const std::string& title) {
  assert(title.size() < sizeof(name));
  strcpy(name, title.c_str());
}

static Task task(std::string id, std::string state = "done") {
  Task t;
  t.id = id;
  t.turn = "first-turn";
  t.state = state;
  t.title = "同名任务";
  return t;
}

static void check(const Deck& deck, const std::string& ids) {
  assert(deck.size() == int(ids.size()));
  for (int i = 0; i < deck.size(); ++i)
    assert(deck.position(key(ids.substr(i, 1))) == i);
  assert(!deck.at(-1) && !deck.at(deck.size()));
}

static void shrinkAndReconnect() {
  Projection full, one, empty;
  for (char id : std::string("abcdef")) full.tasks.push_back(task({id}));
  full.tasks[1].state = "waiting";
  full.tasks[1].card.request = "private-request";
  full.tasks[1].reply = "private-reply";
  full.tasks[1].activity = {"private-activity"};
  Deck deck;
  deck.merge(empty, full, start, label);
  check(deck, "abcdef");
  assert(deck.pages() == 2);
  one.tasks = {full.tasks[1]};
  deck.merge(full, one, start + 5, label);
  check(deck, "abcdef");
  assert(deck.positionOfLive(0) == 1 && deck.positionOfLive(1) == -1);
  assert(deck.at(0)->live == -1 && deck.at(1)->live == 0);
  deck.merge(one, empty, start + 10, label);
  assert(deck.positionOfLive(0) == -1);
  check(deck, "abcdef");
  const auto saved = deck.cache();
  const std::string bytes(reinterpret_cast<const char*>(saved.data()), saved.size()*sizeof(Record));
  for (const char* text : {"private-request", "private-reply", "private-activity", "first-turn"})
    assert(bytes.find(text) == std::string::npos);
  deck.disconnect();
  check(deck, "abcdef");
  assert(!deck.expire(0));
  Deck reboot;
  assert(reboot.restore(saved));
  check(reboot, "abcdef");
  for (int i = 0; i < reboot.size(); ++i) {
    assert(reboot.at(i)->live == -1);
    assert(reboot.at(i)->name == one.tasks[0].title);
  }
  reboot.merge(empty, empty, start + 100, label);
  check(reboot, "abcdef");
  assert(reboot.knownTurn(one.tasks[0]));
  reboot.merge(empty, one, start + 150, label);
  assert(reboot.positionOfLive(0) == 1);
  const auto same = reboot.cache();
  assert(same.size() == saved.size() && !memcmp(same.data(), saved.data(), bytes.size()));
  one.tasks[0].turn = "second-turn";
  assert(!reboot.knownTurn(one.tasks[0]));
  reboot.merge(empty, one, start + 151, label);
  check(reboot, "abcdef");
  assert(reboot.knownTurn(one.tasks[0]));
}

static void deadlines() {
  Deck deck;
  Projection old, full, empty;
  old.tasks = {task("a", "error"), task("b", "stopped")};
  deck.merge(empty, old, start, label);
  for (char id : std::string("cdefghijkl")) full.tasks.push_back(task({id}));
  deck.merge(old, full, start + 1, label);
  old.tasks[0].reply = "late reply";
  deck.merge(full, old, start + lifetime - 1, label);
  check(deck, "abcdefghijkl");
  assert(deck.expire(start + lifetime));
  check(deck, "cdefghijkl");
  deck.merge(old, old, start + lifetime + 10, label);
  check(deck, "cdefghijkl");
  Deck reboot;
  assert(reboot.restore(deck.cache()));
  check(reboot, "cdefghijkl");
  auto resumed = old;
  resumed.tasks[0].turn = "next";
  resumed.tasks[0].state = "running";
  reboot.merge(empty, resumed, start + 86400, label);
  check(reboot, "acdefghijk");
}

static void recentIsNotPosition() {
  Deck deck;
  Projection empty, frame;
  uint32_t now = start;
  for (char id : std::string("abcdefghijkl")) {
    frame.tasks = {task({id})};
    deck.merge(empty, frame, now++, label);
  }
  frame.tasks = {task("a", "error")};
  frame.tasks[0].turn = "new";
  deck.merge(empty, frame, now, label);
  check(deck, "abcdefghijkl");
  assert(!deck.expire(start + lifetime));
  assert(deck.expire(start + lifetime + 1));
  check(deck, "acdefghijkl");
  assert(deck.expire(start + lifetime + 2));
  check(deck, "adefghijkl");
  assert(!deck.expire(start + 86400));
  Deck reboot;
  assert(reboot.restore(deck.cache()));
  check(reboot, "adefghijkl");
}

static void activeAndPrivacy() {
  Deck deck;
  Projection empty, full;
  for (char id : std::string("abcdefghi")) full.tasks.push_back(task({id}));
  full.tasks[5].state = "running";
  full.tasks[6].state = "waiting";
  full.tasks[7].state = "unknown";
  full.tasks[8].state = "idle";
  deck.merge(empty, full, start, label);
  deck.merge(full, empty, start + 86400, label);
  check(deck, "abcdefghi");
  assert(deck.positionOfLive(0) == -1);
  deck.liveOnly(full);
  assert(deck.size() == 9 && deck.positionOfLive(6) == 6);
  const auto cleared = deck.cache();
  assert(cleared.empty() && !deck.knownTurn(full.tasks[0]));
  deck.disconnect();
  assert(!deck.size());
  deck.liveOnly(full);
  deck.merge(empty, full, start + 86401, label);
  check(deck, "abcdefghi");
  auto damaged = deck.cache();
  Deck reboot;
  damaged[1].stamp.rank = damaged[0].stamp.rank;
  assert(!reboot.restore(damaged));
  damaged = deck.cache();
  memset(damaged[0].name, 'x', sizeof(damaged[0].name));
  assert(!reboot.restore(damaged) && !reboot.size());
}

static void beyondFive() {
  Projection full, one, empty;
  for (char id : std::string("abcdefgh")) full.tasks.push_back(task({id}));
  full.tasks[5].state = "running";
  full.tasks[6].state = "waiting";
  full.tasks[6].card.request = "must-not-return";
  one.tasks = {full.tasks[0]};
  Deck deck;
  deck.merge(empty, full, start, label);
  deck.merge(full, one, start+1, label);
  Deck reboot;
  assert(reboot.restore(deck.cache()));
  check(reboot, "abcdefgh");  // offline home
  reboot.merge(empty, one, start+lifetime-1, label);
  assert(reboot.at(5)->live < 0 && reboot.at(6)->live < 0);
  assert(!reboot.expire(start+lifetime));
  reboot.merge(one, full, start+86400, label);
  check(reboot, "abcdefgh");
  assert(reboot.positionOfLive(6) == 6);
  reboot.disconnect();
  check(reboot, "abcdefgh");

  LegacyCache old{};
  old.stamps[0] = {key("a"), key("first-turn"), 0, 1};
  strcpy(old.names[0], "原有简称");
  old.stamps[1] = {key("z"), key("first-turn"), start, 0};
  assert(reboot.restore(old));
  reboot.merge(empty, empty, start + 2, label);
  check(reboot, "a");
  assert(!strcmp(reboot.at(0)->name, "原有简称"));
  Deck migrated;
  assert(migrated.restore(reboot.cache()));
  check(migrated, "a");

  Deck many;
  one.tasks = {task("active", "running")};
  many.merge(empty, one, start, label);
  for (size_t i = 0; i < capacity+10; ++i) {
    one.tasks = {task(std::to_string(i))};
    many.merge(empty, one, start + 1, label);
  }
  assert(many.cache().size() == capacity && reboot.restore(many.cache()));
  reboot.merge(empty, empty, start + 10, label);
  assert(reboot.position(key("active")) == 0 && reboot.size() == int(capacity));
}

static void pendingAndReconnect() {
  Deck deck;
  Projection full;
  for (char id : std::string("abcdefg")) {
    auto t = task({id}, "waiting");
    t.card.request = t.id;
    full.tasks.push_back(t);
  }
  deck.merge({}, full, start, label);
  const std::deque<std::string> order{"g","c","a","b","d","e","f"};
  auto usable = [](const Task& t) { return t.id != "c"; };
  assert(deck.pending(full, order, 0, usable) == 0);
  assert(deck.pending(full, order, 1, usable) == 6);
  auto changed = full;
  changed.tasks.erase(changed.tasks.begin());
  std::reverse(changed.tasks.begin(), changed.tasks.end());
  deck.merge(full, changed, start+1, label);
  assert(deck.pending(changed, order, 0, usable) == 1);
  assert(deck.pending(changed, order, 1, [](const Task&){ return false; }) == -1);
  deck.disconnect();
  assert(deck.pending(changed, order, 0, usable) == -1);
  auto t = task("b", "done");
  assert(deck.missed(t, false));
  assert(!deck.missed(task("unseen"), true));
  assert(!deck.missed(task("b", "waiting"), true));
  Projection update;
  update.tasks = {t};
  deck.merge({}, update, start+2, label);
  deck.disconnect();
  deck.merge({}, {}, start+3, label);
  assert(!deck.missed(t, true));
  t.activity = {"tool"};
  assert(!deck.missed(t, true) && !deck.missed(t, false));
  t.state = "running";
  assert(deck.missed(t, true) && !deck.missed(t, false));
  t.state = "done";
  t.reply = "new result";
  assert(deck.missed(t, false));
  Deck reboot;
  assert(reboot.restore(deck.cache()) && !reboot.missed(t, true));
}

static void appendAfterOldFirstPage() {
  Deck deck;
  Projection before, after;
  std::string ids;
  for (char id : std::string("abcdefghij")) {
    ids += id;
    after.tasks = {task({id})}; // Even a snapshot with only the newest task.
    deck.merge(before, after, start + ids.size() * (lifetime + 1), label);
    check(deck, ids);
    assert(deck.pages() == (ids.size() <= 5 ? 1 : 2));
    before = after;
  }
  Deck reboot;
  assert(reboot.restore(deck.cache()));
  check(reboot, ids);
  assert(reboot.pages() == 2 && reboot.at(5)->live == -1);
  LegacyCache invalid{};
  invalid.stamps[0] = {key("x"), key("turn"), start, 6};
  assert(!reboot.restore(invalid));
}

int main() {
  appendAfterOldFirstPage();
  shrinkAndReconnect();
  deadlines();
  recentIsNotPosition();
  activeAndPrivacy();
  beyondFive();
  pendingAndReconnect();
}
