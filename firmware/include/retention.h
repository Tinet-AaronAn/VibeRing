#pragma once

#include "companion.h"
#include <algorithm>

namespace retention {
constexpr int keep = companion::maxTasks;
constexpr int legacyNames = 5;  // Fixed on-flash layout.
constexpr uint32_t lifetime = 30 * 60;
constexpr uint32_t firstClock = 1704067200;

// Stable display keys only. Never reconstruct a command target from these:
// the only source of an actionable ID is a slot in the current Projection.
inline uint64_t key(const std::string& text) {
  uint64_t hash = 14695981039346656037ULL;
  for (unsigned char c : text) hash = (hash ^ c) * 1099511628211ULL;
  return hash ? hash : 1;
}

struct Stamp {
  uint64_t id, turn;
  uint32_t ended, rank;  // 1 = most recent, 0 = outside the protected ten
};

// The original 560-byte blob stored only five names. Migrate in place on
// the next successful write, without ever reviving a timestamp as a task.
struct LegacyCache {
  Stamp stamps[legacyNames + companion::maxTasks];
  char names[legacyNames][40];
};
struct Record {
  Stamp stamp;
  char name[40];
};
static_assert(sizeof(LegacyCache) == 560 && sizeof(Record) == 64, "NVS layout changed");
constexpr size_t capacity = 32;  // at most 2 KiB in the shared 20 KiB NVS
constexpr uint32_t retired = UINT32_MAX;
using Cache = std::vector<Record>;

// Volatile baseline for a returning session. No message contents, requests
// or notification state are restored after a power cycle.
struct Observation {
  uint64_t state = 0, reply = 0;

  void observe(const companion::Task& task) {
    state = key(task.state);
    reply = key(task.reply);
  }
  bool changed(const companion::Task& task, bool newTurn, bool all) const {
    if (!state || task.waiting()) return false;
    const bool transition = newTurn || state != key(task.state);
    return (transition && (task.state == "done" || task.state == "error")) ||
           (!task.reply.empty() && reply != key(task.reply)) ||
           (all && transition);
  }
};

struct Row {
  Stamp stamp{};
  char name[40]{};
  int live = -1;
  bool hidden = false;
  uint64_t recent = 0;  // Volatile activity order; widest recent activity first.
  Observation observed;
};

inline bool terminal(const companion::Task& task) {
  return task.state == "done" || task.state == "error" || task.state == "idle" ||
         task.state == "stopped";
}

class Deck {
  std::vector<Row> rows;
  std::vector<size_t> visible;
  uint64_t clock = 0;

  Row* find(uint64_t id) {
    for (auto& row : rows) if (row.stamp.id == id) return &row;
    return nullptr;
  }

  void promote(Row& row) {
    const auto before = row.stamp.rank;
    for (auto& other : rows) {
      auto& rank = other.stamp.rank;
      if (rank && (!before || rank < before)) rank = rank == keep ? 0 : rank + 1;
    }
    row.stamp.rank = 1;
  }

  void rebuild(bool offline) {
    visible.clear();
    for (size_t i = 0; i < rows.size(); ++i)
      if (!rows[i].hidden && (!offline || rows[i].stamp.rank)) visible.push_back(i);
  }

  // Bound memory even when a server cycles through unrelated snapshots
  // without ever reporting completion. Never evict a live or protected row.
  void trim() {
    constexpr size_t limit = 256;
    while (rows.size() > limit) {
      auto candidate = rows.end();
      for (auto it = rows.begin(); it != rows.end(); ++it) {
        if (it->live >= 0 || it->stamp.rank) continue;
        if (candidate == rows.end() || (!candidate->stamp.ended && it->stamp.ended))
          candidate = it;
        if (it->hidden) { candidate = it; break; }
      }
      if (candidate == rows.end()) break;
      rows.erase(candidate);
    }
  }

 public:
  int size() const { return int(visible.size()); }
  int pages() const { return (size() + companion::pageSize - 1) / companion::pageSize; }
  const Row* at(int index) const {
    return index >= 0 && index < size() ? &rows[visible[index]] : nullptr;
  }
  int position(uint64_t id) const {
    for (int i = 0; i < size(); ++i) if (at(i)->stamp.id == id) return i;
    return -1;
  }
  int positionOfLive(int live) const {
    if (live >= 0)
      for (int i = 0; i < size(); ++i) if (at(i)->live == live) return i;
    return -1;
  }

  // The wire order can change. Prefer the earliest actionable request on
  // this page, then the earliest elsewhere, never a retained display row.
  template<class Selectable>
  int pending(const companion::Projection& session, const std::deque<std::string>& arrivals,
              int page, Selectable selectable) const {
    int best = -1;
    size_t score = SIZE_MAX;
    for (size_t i = 0; i < session.tasks.size(); ++i) {
      const auto& task = session.tasks[i];
      if (!task.waiting() || !selectable(task)) continue;
      const int pos = positionOfLive(i);
      if (pos < 0) continue;
      const auto it = std::find(arrivals.begin(), arrivals.end(), task.card.request);
      const size_t order = it == arrivals.end() ? 0 : size_t(it - arrivals.begin()) + 1;
      const size_t rank = order + (pos / companion::pageSize == page ? 0 : arrivals.size() + 1);
      if (rank < score) { best = pos; score = rank; }
    }
    return best;
  }
  bool knownTurn(const companion::Task& t) {
    auto* row = find(key(t.id));
    return row && row->stamp.turn == key(t.turn);
  }
  bool missed(const companion::Task& t, bool all) {
    const auto* row = find(key(t.id));
    return row && row->observed.changed(t, row->stamp.turn != key(t.turn), all);
  }

  void disconnect() {
    if (!rows.empty() && !rows.front().stamp.id) rows.clear();
    for (auto& row : rows) row.live = -1;
    rebuild(true);
  }

  // Privacy and status-only sessions still get the exact live layout, but
  // retain no history on disconnect or when the next snapshot replaces it.
  void liveOnly(const companion::Projection& current) {
    rows.clear();
    visible.clear();
    for (size_t i = 0; i < current.tasks.size(); ++i) {
      rows.emplace_back();
      rows.back().live = int(i);
      visible.push_back(i);
    }
  }

  bool expire(uint32_t now) {
    if (now < firstClock) return false;
    bool changed = false;
    for (auto& row : rows) {
      const auto& s = row.stamp;
      if (!row.hidden && !s.rank && s.ended && now >= s.ended && now - s.ended >= lifetime) {
        row.hidden = true;
        changed = true;
      }
    }
    if (changed) visible.erase(std::remove_if(visible.begin(), visible.end(),
        [this](size_t i) { return rows[i].hidden; }), visible.end());
    return changed;
  }

  using Label = void (*)(char (&)[40], const std::string&);
  void merge(const companion::Projection& previous, const companion::Projection& next,
             uint32_t now, Label label) {
    if (!rows.empty() && !rows.front().stamp.id) rows.clear();
    for (auto& row : rows) row.live = -1;
    bool updated[companion::maxTasks]{};
    for (size_t i = 0; i < next.tasks.size(); ++i) {
      const auto& task = next.tasks[i];
      const auto id = key(task.id), turn = key(task.turn);
      auto* row = find(id);
      if (!row) {
        rows.emplace_back();
        row = &rows.back();
      }
      auto& s = row->stamp;
      const int prior = previous.find(task.id);
      const bool ended = terminal(task);
      // A late preview or a repeated snapshot cannot extend a finished turn.
      updated[i] = s.turn != turn || ended != bool(s.ended) ||
          (!ended && prior >= 0 && (previous.tasks[prior].state != task.state ||
            previous.tasks[prior].activity != task.activity || previous.tasks[prior].reply != task.reply ||
            previous.tasks[prior].card.request != task.card.request));
      if (!ended) s.ended = 0;
      else if (s.turn != turn || !s.ended) s.ended = now;
      s.id = id;
      s.turn = turn;
      row->live = int(i);
      row->hidden = false;
      row->observed.observe(task);
      label(row->name, task.label());
    }
    // No server timestamps: move new tasks and tasks with a new turn, state,
    // reply, card or activity to the front. Break same-frame ties in server
    // order. Protection and display both follow this activity recency.
    for (int i = int(next.tasks.size()) - 1; i >= 0; --i)
      if (updated[i]) {
        Row& row = *find(key(next.tasks[i].id));
        promote(row);
        row.recent = ++clock;
      }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
      return a.recent > b.recent;
    });
    trim();
    rebuild(false);
    expire(now);
  }

  Cache cache() const {
    // Prefer protected entries, unfinished work, recent results, then
    // tombstones. Rows are kept in recent-activity order across reboot.
    size_t counts[4]{};
    auto priority = [](const Row& r) {
      return r.stamp.rank ? 0 : !r.stamp.ended ? 1 : !r.hidden ? 2 : 3;
    };
    for (const auto& row : rows) if (row.stamp.id) ++counts[priority(row)];
    size_t remaining = capacity;
    for (auto& count : counts) {
      const size_t take = std::min(count, remaining);
      remaining -= take;
      count -= take;
    }
    Cache result;
    result.reserve(capacity - remaining);
    for (const auto& row : rows) {
      if (!row.stamp.id) continue;
      auto& skip = counts[priority(row)];
      if (skip) { --skip; continue; }
      Record record{row.stamp, {}};
      if (row.hidden) record.stamp.rank = retired;
      else strcpy(record.name, row.name);
      result.push_back(record);
    }
    return result;
  }

  bool restore(const LegacyCache& saved) {
    Cache records;
    for (const auto& s : saved.stamps) {
      if (!s.id) break;
      if (s.rank > legacyNames) return false;
      Record record{s, {}};
      if (s.rank) memcpy(record.name, saved.names[s.rank-1], sizeof(record.name));
      else record.stamp.rank = retired;
      records.push_back(record);
    }
    return restore(records);
  }

  bool restore(const Cache& saved) {
    if (saved.empty() || saved.size() > capacity) return false;
    Deck next;
    unsigned ranks = 0;
    for (const auto& record : saved) {
      const auto& s = record.stamp;
      if (!s.id || !s.turn || (s.rank > keep && s.rank != retired) ||
          (s.rank == retired && !s.ended) || !memchr(record.name, 0, sizeof(record.name)) ||
          (s.ended && s.ended < firstClock) || next.find(s.id)) return false;
      next.rows.emplace_back();
      auto& row = next.rows.back();
      row.stamp = s;
      if (s.rank == retired) {
        row.hidden = true;
        row.stamp.rank = 0;
        continue;
      }
      if (s.rank) {
        if (ranks & (1u << s.rank)) return false;
        ranks |= 1u << s.rank;
      }
      strcpy(row.name, record.name);
    }
    // Upgrade older caches whose row order was insertion order. Among
    // unprotected rows preserve serialized order, now already by activity.
    std::stable_sort(next.rows.begin(), next.rows.end(), [](const Row& a, const Row& b) {
      const uint32_t ar = a.stamp.rank, br = b.stamp.rank;
      if (bool(ar) != bool(br)) return ar != 0;
      return ar && ar < br;
    });
    next.disconnect();
    if (!next.size() || ranks != (2u << next.size()) - 2) return false;
    next.clock = next.rows.size();
    for (size_t i = 0; i < next.rows.size(); ++i) next.rows[i].recent = next.clock - i;
    *this = std::move(next);
    return true;
  }
};
}  // namespace retention
