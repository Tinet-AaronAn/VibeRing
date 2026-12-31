#include "history_cache.h"
#include <cassert>

using namespace history_cache;
using retention::Deck;
using companion::Projection;
constexpr uint32_t start = retention::firstClock + 100;

static void label(char (&name)[40], const std::string&) { strcpy(name, "同名"); }

static Projection feed(int first = 0, int count = 2) {
  Projection p;
  p.synced = p.caps.status = p.caps.preview = p.caps.approval = true;
  p.caps.pcm = p.caps.prompt = true;
  p.caps.taskLimit = companion::maxTasks;
  for (int i = first; i < first + count; ++i) {
    p.tasks.emplace_back();
    auto& t = p.tasks.back();
    t.id = "task_" + std::to_string(i);
    t.turn = "secret-turn";
    t.state = i ? "done" : "waiting";
    t.title = "同名";
    t.reply = "回复 " + std::to_string(i);
    t.activity = {"secret-activity"};
    if (t.waiting()) {
      t.card.approval = true;
      t.card.request = "secret-request";
      t.card.body = "secret-body";
    }
  }
  return p;
}

static void readOnly() {
  Deck deck;
  deck.enableHistory();
  auto p = feed();
  p.tasks[1].previousReply.swap(p.tasks[1].reply);
  deck.merge({}, p, start, label);
  assert(deck.cache().empty());
  assert(deck.at(0)->target(p)->card.valid());
  assert(deck.bookmark(0, 37) && deck.bookmark(1, 141));
  assert(!deck.bookmark(1, 141) && !deck.bookmark(1, -1) && !deck.bookmark(2, 10));
  Snapshot empty{}, saved{}, next{};
  assert(saved.capture(deck, 1, grant(p.caps), empty));
  const std::string bytes(reinterpret_cast<const char*>(&saved), saved.size());
  assert(bytes.find("secret-") == std::string::npos);
  assert(saved.valid(saved.size(), 0));
  auto denied = p.caps;
  denied.preview = false;
  assert(!grant(denied) && !next.capture(deck, 1, grant(denied), saved));
  denied = p.caps;
  denied.approval = false;
  assert(grant(denied) != saved.scope);
  Deck reboot;
  reboot.enableHistory();
  assert(saved.restore(reboot, start + 1) == 1);
  assert(reboot.size() == 2 && reboot.at(0)->preview.pixel == 37);
  assert(reboot.at(1)->preview.previous && reboot.at(1)->preview.pixel == 141);
  assert(reboot.at(1)->preview.reply == p.tasks[1].previousReply);
  assert(!reboot.at(0)->target(p) && !reboot.at(1)->target(p));
  assert(reboot.pending(p, {}, 0, [](const companion::Task&) { return true; }) < 0);
  assert(!next.capture(reboot, 1, saved.scope, saved));
  std::swap(p.tasks[0], p.tasks[1]);
  reboot.merge({}, p, start + 2, label);
  assert(reboot.at(0)->preview.pixel == 141 && reboot.at(1)->preview.pixel == 37);
  assert(reboot.at(1)->target(p) == &p.tasks[1]);
  auto changed = p;
  changed.tasks[0].turn = "another";
  changed.tasks[1].reply = "changed";
  reboot.merge(p, changed, start + 3, label);
  assert(!reboot.at(0)->preview.pixel && !reboot.at(1)->preview.pixel);
  reboot.liveOnly(changed);
  reboot.disconnect();
  assert(!reboot.size());

  // A late scan cannot replace an already synced task or its new reply.
  Deck live;
  live.enableHistory();
  auto current = feed(0, 1);
  current.tasks[0].reply = "live";
  live.merge({}, current, start + 4, label);
  saved.restore(live, start + 4);
  assert(live.size() == 2 && live.at(0)->target(current) == &current.tasks[0]);
  assert(live.at(0)->preview.reply == "live" && !live.at(0)->preview.pixel);
  assert(live.at(1)->preview.pixel == 141 && !live.at(1)->target(p));
  Deck sparse;
  sparse.enableHistory();
  current.tasks[0].reply.clear();
  sparse.merge({}, current, start + 5, label);
  saved.restore(sparse, start + 5);
  assert(sparse.at(0)->preview.pixel == 37 && sparse.at(0)->preview.reply == "回复 0");
  assert(sparse.at(0)->target(current)->reply.empty());
  sparse.disconnect();
  assert(sparse.expire(0) && sparse.size() == 0);
}

static void journal() {
  Deck deck;
  deck.enableHistory();
  auto p = feed();
  deck.merge({}, p, start, label);
  Snapshot a{}, b{};
  for (unsigned i = 0; i <= slotCount; ++i) {
    assert(deck.bookmark(0, i + 1));
    assert(b.capture(deck, 0, grant(p.caps), a));
    assert(b.serial == i + 1 && b.slot() == i % slotCount);
    assert(b.valid(b.size(), b.slot()));
    std::swap(a, b);
  }
  assert(a.slot() == 0 && b.slot() == slotCount - 1);
  // The new header or payload was torn: the adjacent generation is intact.
  for (size_t bytes = 0; bytes < a.size(); ++bytes) assert(!a.valid(bytes, a.slot()));
  assert(!a.valid(a.size(), b.slot()));
  assert(b.valid(b.size(), b.slot()) && b.entries[0].pixel == slotCount);
  a.entries[1] = a.entries[0];
  assert(!a.valid(a.size(), a.slot()));
  a = b;
  memset(a.entries[0].reply, 'x', sizeof(a.entries[0].reply));
  assert(!a.valid(a.size(), a.slot()));
  a = b;
  a.count = 255;
  assert(!a.valid(a.size(), a.slot()));
  a = b;
  a.scope = 0;
  assert(!a.valid(a.size(), a.slot()));
}

static void boundsAndExpiry() {
  Deck deck;
  deck.enableHistory();
  auto older = feed(0, 32), recent = feed(32, 32);
  for (auto& t : recent.tasks) {
    t.title.assign(192, 'a');
    t.reply.assign(540, 'b');
  }
  deck.merge({}, older, start, label);
  deck.merge(older, recent, start + 5000, label);
  assert(deck.size() == 10 && deck.historyRows().at(63).stamp.rank == 64);
  Snapshot empty{}, saved{}, updated{};
  const auto scope = grant(recent.caps);
  assert(saved.capture(deck, 5, scope, empty));
  assert(saved.size() <= 65000 && saved.valid(saved.size(), saved.slot()));
  deck.merge(recent, recent, start + 5001, label);
  assert(!updated.capture(deck, 5, scope, saved));
  deck.disconnect();
  assert(deck.bookmark(5, 17) && updated.capture(deck, 5, scope, saved));
  assert(updated.count == 64 && updated.entries[55].confirmed == start);
  Deck reboot;
  reboot.enableHistory();
  assert(updated.restore(reboot, 0) == -1 && !reboot.size());
  assert(updated.restore(reboot, start + retention::previewLifetime) == 5);
  assert(reboot.size() == 10 && reboot.historyRows().at(31).preview.reply.size() == 540);
  assert(reboot.expire(start + 5000 + retention::previewLifetime) && !reboot.size());
  assert(deck.expire(start + retention::previewLifetime) && deck.size() == 10);
}

static void readerAndSchedule() {
  dial::TaskReader reader;
  reader.layout(17);
  seek(reader, 107);
  assert(reader.pixel() == 107 && !reader.moving());
  reader.layout(8);
  seek(reader, 65535);
  assert(reader.pixel() == 30 && reader.bottom());
  reader.layout(2);
  seek(reader, 500);
  assert(!reader.pixel() && !reader.moving());
  Schedule schedule;
  schedule.changed(UINT32_MAX - 1000);
  schedule.changed(100);
  assert(!schedule.due(998, false) && schedule.due(999, false));
  schedule.writing(999);
  assert(!schedule.due(90000, true));
  schedule.changed(2000);
  assert(!schedule.due(30998, false) && schedule.due(30999, false));
  assert(schedule.due(2000, true));
  schedule.failed = true;
  assert(!schedule.due(2000, true) && schedule.due(30999, true));
}

static void archivedPreview() {
  Deck deck;
  deck.enableHistory();
  auto p = feed(0, 6);
  deck.merge({}, p, start, label);
  assert(deck.size() == 6);
  Snapshot before{}, after{}, empty{};
  const auto scope = grant(p.caps);
  assert(before.capture(deck, 0, scope, empty));
  assert(before.count == 6);
  const auto archived = p.tasks.front().id;
  Projection next = p;
  next.tasks.erase(next.tasks.begin());
  next.archived = {archived};
  deck.merge(p, next, start + 1, label);
  assert(deck.size() == 5 && deck.position(retention::key(archived)) < 0);
  assert(after.capture(deck, 0, scope, empty));
  assert(after.count == 5);
  Deck reboot;
  reboot.enableHistory();
  reboot.merge({}, next, start + 2, label);
  assert(before.restore(reboot, 0) == -1);
  assert(reboot.size() == 5 && reboot.position(retention::key(archived)) < 0);
}

int main() {
  readOnly();
  journal();
  archivedPreview();
  boundsAndExpiry();
  readerAndSchedule();
}
