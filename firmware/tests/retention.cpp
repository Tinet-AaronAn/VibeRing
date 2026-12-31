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
  if (deck.size() != int(ids.size()))
    fprintf(stderr, "Expected %s, got %d visible rows\n", ids.c_str(), deck.size());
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
  check(reboot, "bacdef");
  assert(reboot.knownTurn(one.tasks[0]));
}

static void deadlines() {
  Deck deck;
  Projection old, full, empty;
  old.tasks = {task("a", "error"), task("b", "stopped")};
  deck.merge(empty, old, start, label);
  for (char id : std::string("cdefghijkl")) full.tasks.push_back(task({id}));
  deck.merge(old, full, start + 1, label);
  check(deck, "cdefghijkl");
  old.tasks[0].reply = "late reply";
  deck.merge(full, old, start + lifetime - 1, label);
  check(deck, "cdefghijkl");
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
  check(deck, "alkjihgfed");
  assert(!deck.expire(start + lifetime));
  check(deck, "alkjihgfed");
  assert(deck.expire(start + lifetime + 1));
  check(deck, "alkjihgfed");
  assert(deck.expire(start + lifetime + 2));
  check(deck, "alkjihgfed");
  assert(!deck.expire(start + 86400));
  Deck reboot;
  assert(reboot.restore(deck.cache()));
  check(reboot, "alkjihgfed");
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
  assert(reboot.size() == keep && reboot.historyRows().size() == capacity);
  assert(reboot.historyRows().back().stamp.id == key("active"));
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

static void recentFirstAcrossPages() {
  Deck deck;
  Projection before, after;
  std::string ids;
  for (char id : std::string("abcdefghij")) {
    ids = std::string(1, id) + ids;
    after.tasks = {task({id})};  // Even a snapshot with only the newest task.
    deck.merge(before, after, start + ids.size() * (lifetime + 1), label);
    check(deck, ids);
    assert(deck.pages() == (ids.size() <= 5 ? 1 : 2));
    assert(deck.position(key("a")) == int(ids.size()) - 1);
    before = after;
  }
  Deck reboot;
  assert(reboot.restore(deck.cache()));
  check(reboot, ids);
  assert(reboot.pages() == 2 && reboot.at(5)->live < 0);
  LegacyCache invalid{};
  invalid.stamps[0] = {key("x"), key("turn"), start, 6};
  assert(!reboot.restore(invalid));
}

static void activityOrder() {
  Deck deck;
  Projection before, after, empty;
  for (char id : std::string("abcdef")) before.tasks.push_back(task({id}, "running"));
  deck.merge(empty, before, start, label);
  check(deck, "abcdef");  // One frame keeps server order.
  auto reshuffled = before;
  std::reverse(reshuffled.tasks.begin(), reshuffled.tasks.end());
  deck.merge(before, reshuffled, start + 1, label);
  check(deck, "abcdef");  // Repeated content in another wire order does not churn.
  before = reshuffled;
  after = before;
  for (auto& t : after.tasks) if (t.id == "c") t.turn = "second";
  deck.merge(before, after, start + 2, label);
  check(deck, "cabdef");
  before = after;
  after = before;
  for (auto& t : after.tasks) if (t.id == "e") t.reply = "new reply";
  deck.merge(before, after, start + 3, label);
  check(deck, "ecabdf");
  before = after;
  after = before;
  for (auto& t : after.tasks) {
    if (t.id == "b" || t.id == "c") t.turn += "-next";
  }
  deck.merge(before, after, start + 4, label);
  check(deck, "cbeadf");  // Same-frame ties follow current wire order: c before b.
  before = after;
  after = before;
  for (auto& t : after.tasks) if (t.id == "d") t.state = "done";
  deck.merge(before, after, start + 5, label);
  check(deck, "dcbeaf");
  before = after;
  after = before;
  for (auto& t : after.tasks) if (t.id == "f") t.activity = {"tool activity"};
  deck.merge(before, after, start + 6, label);
  check(deck, "fdcbea");
  Deck reboot;
  assert(reboot.restore(deck.cache()));
  check(reboot, "fdcbea");
  auto next = before;
  for (auto& t : next.tasks) if (t.id == "a") t.turn = "after-reboot";
  reboot.merge(empty, next, start + 7, label);
  check(reboot, "afdcbe");
}

static void expandedFeed() {
  static_assert(keep == 10 && companion::maxTasks == 32 && sizeof(LegacyCache) == 560,
                "Projection, protection and NVS sizes are independent");
  constexpr uint64_t now = uint64_t(start) * 1000 + 321;
  constexpr uint64_t timeout = uint64_t(lifetime) * 1000;
  Projection full;
  full.caps.status = full.caps.preview = full.synced = true;
  full.caps.taskLimit = 32;
  const std::string ids = "abcdefghijklmnopqrstuvwxyz012345";
  for (char id : ids) {
    Task t = task({id});
    t.endedAt = now - timeout;
    t.reply = "private-" + t.id;
    full.tasks.push_back(t);
  }
  auto& recent = full.tasks[10];
  recent.endedAt = now - timeout + 1;
  full.tasks[11].state = "running";
  full.tasks[12].state = full.tasks[13].state = "waiting";
  full.tasks[12].card.approval = true;
  full.tasks[12].card.request = "approval";
  full.tasks[13].card.request = "question";
  full.tasks[14].state = "idle";
  full.tasks[15].state = "stopped";
  full.tasks[16].state = "error";
  Deck deck;
  deck.mergeMs({}, full, now - 1, label);
  check(deck, "abcdefghmn");
  assert(deck.pages() == 2 && deck.at(9)->target(full) == &full.tasks[13]);
  Deck privateDeck;
  privateDeck.liveOnly(full);
  assert(privateDeck.pages() == 2 && privateDeck.positionOfLive(12) == 8);
  assert(privateDeck.positionOfLive(31) == -1);
  const auto all = deck.cache();
  deck.mergeMs(full, full, now - 1, label);
  assert(!memcmp(all.data(), deck.cache().data(), all.size()*sizeof(Record)));
  deck.mergeMs({}, full, now, label);
  check(deck, "abcdefghmn");
  for (int i = 0; i < keep; ++i) {
    const int live = i < 8 ? i : i + 4;
    assert(deck.at(i)->stamp.rank == (live < keep ? unsigned(live+1) : 0));
    assert(deck.at(i)->target(full) == &full.tasks[live]);
    assert(deck.at(i)->preview.reply == full.tasks[live].reply);
  }
  assert(deck.cache().size() == 32 && deck.positionOfLive(31) < 0);
  // Omitting protected rows in a smaller frame must not hand their slots to
  // old expired rows, even when the partial frame still contains 10+ tasks.
  auto partial = full;
  partial.tasks.erase(partial.tasks.begin(), partial.tasks.begin()+10);
  deck.mergeMs(full, partial, now, label);
  check(deck, "abcdefghmn");
  assert(deck.at(0)->readable() && !deck.at(0)->target(partial));
  assert(deck.at(8)->target(partial) == &partial.tasks[2]);
  deck.disconnect();
  check(deck, "abcdefghij");
  assert(deck.expireMs(now + 1));
  check(deck, "abcdefghij");
  assert(!deck.expireMs(now + 10*timeout));
  for (int i = 0; i < deck.size(); ++i) {
    assert(deck.at(i)->readable() && !deck.at(i)->target(full));
  }
  Projection repeated = full;
  repeated.tasks[10].endedAt = now + 1000;  // A resend cannot move a deadline forward.
  repeated.tasks[10].reply = "late preview";
  deck.mergeMs({}, repeated, now + 1000, label);
  check(deck, "abcdefghmn");
  Deck reboot;
  assert(reboot.restore(deck.cache()));
  check(reboot, "abcdefghij");
  reboot.mergeMs({}, repeated, now + 2000, label);
  check(reboot, "abcdefghmn");

  // Authoritative recency is not inferred from changes to the preview.
  Projection reshuffled = repeated;
  std::swap(reshuffled.tasks.front(), reshuffled.tasks.back());
  deck.mergeMs(repeated, reshuffled, now + 2000, label);
  check(deck, "5bcdefghmn");
  assert(deck.at(0)->stamp.rank == 1 && deck.at(0)->target(reshuffled) == &reshuffled.tasks[0]);
  deck.mergeMs(reshuffled, reshuffled, now + 3000, label);
  check(deck, "5bcdefghmn");
  auto active = reshuffled;
  active.tasks[10].state = "running";  // Same turn can become active again.
  deck.mergeMs(reshuffled, active, now + 4000, label);
  check(deck, "5bcdefghmn");
  assert(!deck.historyRows().at(10).stamp.ended);
  auto done = active;
  done.tasks[10].state = "done";
  done.tasks[10].endedAt = now + 5000;
  deck.mergeMs(active, done, now + 5000, label);
  assert(!deck.expireMs(now + 5000 + timeout - 1));
  assert(deck.expireMs(now + 5000 + timeout));
  check(deck, "5bcdefghmn");
  done.tasks[10].turn = "another";
  done.tasks[10].endedAt = 0;
  deck.mergeMs(active, done, now + 6000 + timeout, label);
  check(deck, "5bcdefghmn");
  deck.mergeMs(done, done, now + 6000 + 2*timeout, label);
  check(deck, "5bcdefghmn");
}

static void readOnlyAndRejoin() {
  Projection live;
  live.synced = live.caps.preview = live.caps.status = live.caps.prompt = live.caps.pcm = true;
  live.caps.approval = true;
  live.caps.taskLimit = 32;
  live.tasks = {task("a"), task("b", "waiting"), task("c")};
  live.tasks[0].reply = "last valid answer";
  live.tasks[1].reply = "earlier answer";
  live.tasks[1].card.request = "private-approval";
  live.tasks[1].card.approval = true;
  live.tasks[2].previousReply = "previous";
  Deck deck;
  deck.merge({}, live, start, label);
  assert(deck.at(1)->target(live)->card.valid());
  auto partial = live;
  partial.tasks = {live.tasks[2], live.tasks[0]};
  partial.tasks[1].reply.clear();
  partial.tasks[1].title.clear();
  deck.merge(live, partial, start + 1, label);
  check(deck, "cba");
  assert(deck.at(0)->preview.previous && deck.at(0)->preview.reply == "previous");
  assert(deck.at(1)->readable() && !deck.at(1)->target(partial) && !deck.at(1)->target(live));
  assert(deck.at(1)->preview.reply == "earlier answer");
  assert(deck.at(2)->preview.reply == live.tasks[0].reply && !deck.at(2)->preview.previous);
  assert(deck.at(2)->preview.title == live.tasks[0].title && !deck.at(2)->target(live));
  assert(deck.repeatedReply(live.tasks[0]) && !deck.missed(live.tasks[0], true));
  auto empty = live;
  empty.tasks.clear();
  deck.merge(partial, empty, start + 2, label);
  deck.disconnect();
  deck.merge({}, empty, start + 3, label);
  check(deck, "cba");
  assert(deck.pending(live, {}, 0, [](const Task&) { return true; }) < 0);
  assert(!deck.at(2)->target(live) && deck.at(2)->preview.reply == "last valid answer");
  const auto cache = deck.cache();
  const std::string bytes(reinterpret_cast<const char*>(cache.data()), cache.size()*sizeof(Record));
  assert(bytes.find("last valid answer") == std::string::npos &&
         bytes.find("private-approval") == std::string::npos);
  Deck reboot;
  assert(reboot.restore(cache));
  for (int i = 0; i < reboot.size(); ++i) assert(!reboot.at(i)->readable());

  auto returned = live;
  returned.tasks[1].card.request = "replacement";
  assert(!returned.tasks[1].sameAction(live.tasks[1]));
  assert(!deck.missed(returned.tasks[0], true));
  deck.merge(empty, returned, start + 4, label);
  check(deck, "abc");
  assert(deck.at(0)->target(returned)->voice(returned.caps));
  assert(deck.at(1)->target(returned)->card.request == "replacement");
  auto next = returned;
  next.tasks[0].turn = "second";
  next.tasks[0].reply.clear();
  deck.merge(returned, next, start + 5, label);
  assert(!deck.at(0)->target(returned) && deck.at(0)->preview.previous);
  assert(deck.at(0)->preview.reply == "last valid answer");
  auto status = next;
  status.caps.preview = false;
  assert(!deck.at(0)->target(status));
  deck.liveOnly(status);
  assert(!deck.at(0)->readable() && deck.cache().empty());
  deck.disconnect();
  assert(!deck.size() && !deck.missed(live.tasks[0], true));
  deck.merge({}, next, start + 6, label);
  assert(deck.at(0)->preview.reply.empty());
  deck = {};  // Scope reset / new binding.
  assert(!deck.size() && !deck.knownTurn(next.tasks[0]));
}

static void archivedRows() {
  const uint64_t now = uint64_t(start) * 1000 + 500;
  Projection first;
  first.caps.status = first.caps.preview = first.synced = true;
  first.caps.taskLimit = 32;
  for (char id : std::string("abcdef")) {
    Task t = task({id});
    t.endedAt = now - 1000;
    t.reply = "reply-" + t.id;
    first.tasks.push_back(t);
  }
  Deck deck;
  deck.mergeMs({}, first, now, label);
  check(deck, "abcdef");
  assert(deck.pages() == 2);
  Row savedB;
  for (const auto& row : deck.historyRows())
    if (row.stamp.id == key("b")) savedB = row;
  assert(savedB.stamp.id == key("b"));
  Projection next = first;
  next.tasks.erase(next.tasks.begin() + 1);
  next.tasks.erase(next.tasks.begin() + 3);
  next.archived = {"b", "e"};
  deck.mergeMs(first, next, now + 1000, label);
  check(deck, "acdf");
  assert(deck.pages() == 1);
  assert(deck.position(key("b")) < 0 && deck.position(key("e")) < 0);
  Deck reboot;
  assert(reboot.restore(deck.cache()));
  check(reboot, "acdf");
  // A restored preview carrying an archived id is ignored after the snapshot.
  Deck restored;
  restored.enableHistory();
  restored.merge({}, next, start, label);
  restored.restoreHistory(std::vector<Row>{savedB});
  check(restored, "acdf");
  // Reappearing in the feed means the session was unarchived.
  Projection back = first;
  deck.mergeMs(next, back, now + 2000, label);
  assert(deck.size() == 6 && deck.pages() == 2);
  for (char id : std::string("abcdef")) assert(deck.position(key({id})) >= 0);
}

int main() {
  expandedFeed();
  archivedRows();
  readOnlyAndRejoin();
  recentFirstAcrossPages();
  activityOrder();
  shrinkAndReconnect();
  deadlines();
  recentIsNotPosition();
  activeAndPrivacy();
  beyondFive();
  pendingAndReconnect();
}
