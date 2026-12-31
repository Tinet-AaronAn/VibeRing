#pragma once

#include "companion.h"
#include <algorithm>

namespace retention {
constexpr int keep = 10;  // Independent of the number of tasks on the wire.
constexpr int extendedKeep = 64;
constexpr uint32_t previewLifetime = 7 * 86400;
constexpr int legacyNames = 5;  // Fixed on-flash layout.
constexpr uint32_t lifetime = 30 * 60;
constexpr uint32_t firstClock = companion::firstClock;

// Stable display keys only. Never reconstruct a command target from these:
// the only source of an actionable ID is a slot in the current Projection.
inline uint64_t key(const std::string& text) {
  uint64_t hash = 14695981039346656037ULL;
  for (unsigned char c : text) hash = (hash ^ c) * 1099511628211ULL;
  return hash ? hash : 1;
}

struct Stamp {
  uint64_t id, turn;
  uint32_t ended, rank;  // 1 = most recent, 0 = outside the protected set
};

// The original 560-byte blob stored only five names. Migrate in place on
// the next successful write, without ever reviving a timestamp as a task.
struct LegacyCache {
  Stamp stamps[legacyNames + companion::legacyTasks];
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

// Volatile notification baseline. Never reconstructed from offline previews.
struct Observation {
  uint64_t state = 0, reply = 0;

  void observe(const companion::Task& task, bool newTurn) {
    state = key(task.state);
    if (newTurn || !task.reply.empty()) reply = key(task.reply);
  }
  bool changed(const companion::Task& task, bool newTurn, bool all) const {
    if (!state || task.waiting()) return false;
    const bool transition = newTurn || state != key(task.state);
    return (transition && (task.state == "done" || task.state == "error")) ||
           (!task.reply.empty() && (newTurn || reply != key(task.reply))) ||
           (all && transition);
  }
};

// Display data only. Never retain a card, request, turn or action capabilities.
// The exact ID guards against combining two different previews by fingerprint.
struct Preview {
  std::string id, title, reply;
  bool previous = false;
  uint16_t pixel = 0;
  uint32_t confirmed = 0;  // Last authenticated feed, never a local read.

  void update(const companion::Task& task, bool newTurn) {
    if (id != task.id) {
      *this = {};
      id = task.id;
    }
    if (newTurn || (!task.reply.empty() && (previous || task.reply != reply)) ||
        ((reply.empty() || previous) && !task.previousReply.empty() && task.previousReply != reply))
      pixel = 0;
    if (!task.label().empty() && (title.empty() || !task.title.empty() || task.label() != "会话"))
      title = task.label();
    if (!task.reply.empty()) {
      reply = task.reply;
      previous = false;
    } else if (newTurn || reply.empty() || previous) {
      if (!task.previousReply.empty()) reply = task.previousReply;
      previous = !reply.empty();
    }
  }
};

struct Row {
  Stamp stamp{};
  char name[40]{};
  int live = -1;
  bool hidden = false, waiting = false;
  uint64_t recent = 0;  // Volatile activity order; widest recent activity first.
  uint64_t endedMs = 0;
  Preview preview;
  Observation observed;

  bool readable() const { return !hidden && !preview.id.empty(); }

  const companion::Task* target(const companion::Projection& current) const {
    if (hidden || !current.synced || !current.caps.status || live < 0 ||
        size_t(live) >= current.tasks.size()) return nullptr;
    const auto& task = current.tasks[live];
    if (stamp.id && (!current.caps.preview || preview.id != task.id || stamp.turn != key(task.turn)))
      return nullptr;
    return &task;
  }
};

class Deck {
  std::vector<Row> rows;
  std::vector<size_t> visible;
  std::vector<uint64_t> archivedKeys;
  uint64_t clock = 0;
  bool extended = false;

  bool archivedKey(uint64_t id) const {
    return std::find(archivedKeys.begin(), archivedKeys.end(), id) != archivedKeys.end();
  }
  void rememberArchived(uint64_t id) {
    if (archivedKey(id)) return;
    if (archivedKeys.size() >= 128) archivedKeys.erase(archivedKeys.begin());
    archivedKeys.push_back(id);
  }
  void forgetArchived(uint64_t id) {
    archivedKeys.erase(std::remove(archivedKeys.begin(), archivedKeys.end(), id), archivedKeys.end());
  }

  void rankRows() {
    unsigned rank = 0;
    const unsigned limit = extended ? extendedKeep : keep;
    for (auto& row : rows)
      row.stamp.rank = !row.hidden && rank < limit ? ++rank : 0;
  }

  Row* find(uint64_t id) {
    for (auto& row : rows) if (row.stamp.id == id) return &row;
    return nullptr;
  }

  void rebuild(bool offline) {
    visible.clear();
    // Reserve room for live requests without reordering the history journal.
    int pending = 0;
    for (const auto& row : rows)
      if (!row.hidden && row.live >= 0 && row.waiting) ++pending;
    for (size_t i = 0; i < rows.size() && size() < keep; ++i) {
      const auto& row = rows[i];
      if (row.hidden || (offline && !row.stamp.rank && !row.readable())) continue;
      if (row.live >= 0 && row.waiting) --pending;
      else if (size() + pending >= keep) continue;
      visible.push_back(i);
    }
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
  const std::vector<Row>& historyRows() const { return rows; }
  void enableHistory() { extended = true; }

  bool bookmark(int index, int pixel) {
    if (!extended || !at(index) || !at(index)->readable() || pixel < 0 || pixel > UINT16_MAX)
      return false;
    auto& saved = rows[visible[index]].preview.pixel;
    if (saved == pixel) return false;
    saved = uint16_t(pixel);
    return true;
  }

  // A live snapshot can arrive while the journal is being read. Never
  // replace a live row or use an offline record to construct a live index.
  void restoreHistory(std::vector<Row>&& saved) {
    if (!extended) return;
    for (auto& item : saved) {
      if (auto* row = find(item.stamp.id)) {
        auto& p = row->preview;
        const auto& prior = item.preview;
        if (!row->hidden && p.id == prior.id && row->stamp.turn == item.stamp.turn) {
          if (p.reply.empty()) {
            p.reply = std::move(item.preview.reply);
            p.previous = prior.previous;
            p.pixel = prior.pixel;
          } else if (p.reply == prior.reply && p.previous == prior.previous && !p.pixel)
            p.pixel = prior.pixel;
        }
        continue;
      }
      if (archivedKey(item.stamp.id)) continue;
      item.live = -1;
      item.observed = {};
      rows.push_back(std::move(item));
    }
    clock = rows.size();
    for (size_t i = 0; i < rows.size(); ++i) rows[i].recent = clock - i;
    rankRows();
    trim();
    rebuild(false);
  }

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
  bool repeatedReply(const companion::Task& t) {
    const auto* row = find(key(t.id));
    return row && row->stamp.turn == key(t.turn) && !t.reply.empty() &&
           row->observed.reply == key(t.reply);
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
    archivedKeys.clear();
    for (size_t i = 0; i < current.tasks.size(); ++i) {
      rows.emplace_back();
      rows.back().live = int(i);
      rows.back().waiting = current.tasks[i].waiting();
    }
    rebuild(false);
  }

  bool expire(uint32_t now) { return expireMs(uint64_t(now) * 1000); }
  bool expireMs(uint64_t now) {
    if (!extended && now < uint64_t(firstClock) * 1000) return false;
    bool changed = false;
    for (auto& row : rows) {
      const auto confirmed = row.preview.confirmed;
      const bool stale = extended && row.live < 0 && confirmed &&
          (now / 1000 < confirmed || now / 1000 - confirmed >= previewLifetime);
      if (!row.hidden && (stale || (!row.stamp.rank && row.endedMs &&
          now >= row.endedMs + uint64_t(lifetime) * 1000))) {
        row.hidden = true;
        row.live = -1;
        row.preview = {};
        changed = true;
      }
    }
    if (changed) rebuild(false);
    return changed;
  }

  using Label = void (*)(char (&)[40], const std::string&);
  void merge(const companion::Projection& previous, const companion::Projection& next,
             uint32_t now, Label label) {
    mergeMs(previous, next, uint64_t(now) * 1000, label);
  }
  void mergeMs(const companion::Projection& previous, const companion::Projection& next,
               uint64_t now, Label label) {
    if (!rows.empty() && !rows.front().stamp.id) rows.clear();
    for (auto& row : rows) row.live = -1;
    const bool ordered = next.caps.taskLimit == companion::maxTasks;
    const bool complete = ordered && next.tasks.size() == companion::maxTasks;
    // Reverse traversal breaks simultaneous activity ties in wire order.
    for (int i = int(next.tasks.size()) - 1; i >= 0; --i) {
      const auto& task = next.tasks[i];
      const auto id = key(task.id), turn = key(task.turn);
      forgetArchived(id);
      auto* row = find(id);
      if (!row) {
        rows.emplace_back();
        row = &rows.back();
      }
      auto& s = row->stamp;
      const int prior = previous.find(task.id);
      const bool ended = task.terminal(), newTurn = s.turn != turn;
      // A late preview or a repeated snapshot cannot extend a finished turn.
      const bool updated = newTurn || ended != bool(s.ended) ||
          (!ended && (row->observed.changed(task, false, true) ||
            (prior >= 0 && (previous.tasks[prior].state != task.state ||
             previous.tasks[prior].activity != task.activity ||
             previous.tasks[prior].card.request != task.card.request))));
      if (updated || complete) row->recent = ++clock;
      if (!ended || newTurn) row->endedMs = 0;
      if (ended) {
        const uint64_t when = task.endedAt && (!now || task.endedAt < now) ? task.endedAt : now;
        if (!row->endedMs || (when && when < row->endedMs)) row->endedMs = when;
      }
      // NVS retains its seconds layout; round up so reboot cannot expire early.
      s.ended = uint32_t((row->endedMs + 999) / 1000);
      s.id = id;
      s.turn = turn;
      row->live = i;
      row->waiting = task.waiting();
      row->hidden = false;
      row->observed.observe(task, newTurn);
      row->preview.update(task, newTurn);
      if (extended && now / 1000 >= firstClock && now / 1000 <= UINT32_MAX)
        row->preview.confirmed = uint32_t(now / 1000);
      label(row->name, row->preview.title);
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
      return a.recent > b.recent;
    });
    if (ordered && !complete) {
      // A partial sync orders the tasks it contains, but omission alone is
      // not activity. Keep the missing tasks' places until a full feed arrives.
      size_t index = 0;
      for (auto& row : rows) {
        if (row.live < 0) continue;
        auto* wanted = find(key(next.tasks[index++].id));
        if (!wanted || wanted == &row) continue;
        std::swap(row.recent, wanted->recent);
        std::swap(row, *wanted);
      }
    }
    // Archived ids come from the workbench and are authoritative: hide any
    // locally retained row immediately instead of waiting for its preview to
    // age out. A row still present in the live feed wins over a stale id.
    for (const auto& archived : next.archived) {
      const auto id = key(archived);
      rememberArchived(id);
      auto* row = find(id);
      if (!row || row->live >= 0 || row->hidden) continue;
      row->hidden = true;
      row->stamp.rank = 0;
      row->waiting = false;
      row->preview = {};
      row->observed = {};
      if (!row->stamp.ended && now >= uint64_t(firstClock) * 1000) {
        row->endedMs = now;
        row->stamp.ended = uint32_t((now + 999) / 1000);
      }
    }
    rankRows();
    trim();
    rebuild(false);
    expireMs(now);
  }

  Cache cache() const {
    if (extended) return {};  // Never export private history into plaintext NVS.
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
      count = take;
    }
    Cache result;
    result.reserve(capacity - remaining);
    for (const auto& row : rows) {
      if (!row.stamp.id || (row.hidden && !row.stamp.ended)) continue;
      auto& slots = counts[priority(row)];
      if (!slots) continue;
      --slots;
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
    if (extended || saved.empty() || saved.size() > capacity) return false;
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
      row.endedMs = uint64_t(s.ended) * 1000;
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
