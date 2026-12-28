#pragma once

#include "private_cache.h"
#include "retention.h"
#include "task_reader.h"

namespace history_cache {
constexpr auto kind = private_cache::Kind::History;
constexpr uint32_t slotCount = private_cache::slots(kind);
constexpr uint32_t magic = 0x31485256;  // VRH1
constexpr uint8_t closed = 0xff;

// Only compare this tag with the next welcome. It must never populate Caps.
inline uint8_t grant(const companion::Caps& c) {
  return c.status && c.preview ? 1 | (c.prompt << 1) | (c.pcm << 2) |
                                  (c.approval << 3) | (c.answer << 4) : 0;
}

// All fields are display-only. In particular there is no raw turn, request,
// approval, question, draft, notification state or live slot in this format.
struct Entry {
  uint64_t turn, endedMs;
  uint32_t confirmed;
  uint16_t pixel;
  uint8_t previous;
  char id[65], title[193], reply[541];

  bool valid() const {
    return memchr(id, 0, sizeof(id)) && companion::identifier(id) &&
           memchr(title, 0, sizeof(title)) && memchr(reply, 0, sizeof(reply)) &&
           previous <= 1 && (!previous || reply[0]) && turn &&
           confirmed >= retention::firstClock &&
           (!endedMs || (endedMs >= uint64_t(retention::firstClock) * 1000 &&
                         endedMs <= uint64_t(UINT32_MAX) * 1000));
  }
};

// A journal slot is one complete checkpoint, not a delta. A torn write
// costs at most the newest change and never needs a separate index commit.
struct Snapshot {
  uint64_t serial;
  uint32_t version;
  uint8_t scope, count, reading, reserved;
  Entry entries[retention::extendedKeep];

  size_t size() const { return offsetof(Snapshot, entries) + count * sizeof(Entry); }
  uint32_t slot() const { return uint32_t((serial - 1) % slotCount); }

  bool valid(size_t bytes, uint32_t index) const {
    if (bytes < offsetof(Snapshot, entries) || version != magic || !serial ||
        slot() != index || !(scope & 1) || scope > 31 || reserved ||
        count > retention::extendedKeep || bytes != size() ||
        (reading != closed && reading >= count)) return false;
    for (unsigned i = 0; i < count; ++i) {
      if (!entries[i].valid()) return false;
      for (unsigned j = 0; j < i; ++j)
        if (!strcmp(entries[j].id, entries[i].id)) return false;
    }
    return true;
  }

  bool capture(const retention::Deck& deck, int open, uint8_t tag, const Snapshot& last) {
    if (!tag || last.serial == UINT64_MAX) return false;
    serial = last.serial + 1;
    version = magic;
    scope = tag;
    count = reserved = 0;
    reading = closed;
    const auto* opened = deck.at(open);
    for (const auto& row : deck.historyRows()) {
      if (count >= retention::extendedKeep) break;
      const auto& p = row.preview;
      if (!row.readable() || !p.confirmed) continue;
      auto& entry = entries[count];
      if (!companion::identifier(p.id) || p.title.size() >= sizeof(entry.title) ||
          p.reply.size() >= sizeof(entry.reply)) return false;
      memset(&entry, 0, sizeof(entry));
      entry.turn = row.stamp.turn;
      entry.endedMs = row.endedMs;
      entry.pixel = p.pixel;
      entry.previous = p.previous;
      strcpy(entry.id, p.id.c_str());
      strcpy(entry.title, p.title.c_str());
      strcpy(entry.reply, p.reply.c_str());
      // An otherwise identical feed is not a reason to rewrite flash.
      // Refresh its lease at most daily; scrolling cannot renew a lease.
      entry.confirmed = p.confirmed;
      if (count < last.count) {
        const auto& old = last.entries[count];
        if (entry.confirmed - old.confirmed < 86400 && old.turn == entry.turn &&
            !strcmp(old.id, entry.id) && !strcmp(old.reply, entry.reply) &&
            !strcmp(old.title, entry.title)) entry.confirmed = old.confirmed;
      }
      if (&row == opened) reading = count;
      ++count;
    }
    return (count || last.count) && (scope != last.scope || count != last.count ||
        reading != last.reading || memcmp(entries, last.entries, count * sizeof(Entry)));
  }

  // Expiration is per task, even if a newer task or a local bookmark
  // caused the enclosing slot to be saved again.
  int restore(retention::Deck& deck, uint32_t now) const {
    std::vector<retention::Row> rows;
    rows.reserve(count);
    uint64_t selected = 0;
    for (unsigned i = 0; i < count; ++i) {
      const auto& e = entries[i];
      if (now < e.confirmed || now - e.confirmed >= retention::previewLifetime) continue;
      rows.emplace_back();
      auto& row = rows.back();
      row.stamp = {retention::key(e.id), e.turn, uint32_t((e.endedMs + 999) / 1000), 0};
      row.endedMs = e.endedMs;
      auto& p = row.preview;
      p.id = e.id;
      p.title = e.title;
      p.reply = e.reply;
      p.previous = e.previous;
      p.pixel = e.pixel;
      p.confirmed = e.confirmed;
      if (i == reading) selected = row.stamp.id;
    }
    deck.restoreHistory(std::move(rows));
    return selected ? deck.position(selected) : -1;
  }
};
static_assert(sizeof(Entry) == 824 && offsetof(Snapshot, entries) == 16 &&
              sizeof(Snapshot) <= private_cache::maxPayload, "history format changed");

// Use the reader's non-animated, clamped pixel path, independent of keys.
inline void seek(dial::TaskReader& reader, int pixel) {
  reader.stop();
  reader.update(0, true, true, 0, reader.pixel() - pixel, false);
  reader.stop();
}

struct Schedule {
  bool pending = false, attempted = false, failed = false;
  uint32_t since = 0, last = 0;
  void changed(uint32_t now) {
    if (!pending) since = now;
    pending = true;
  }
  bool due(uint32_t now, bool shutdown) const {
    return pending && ((shutdown && !failed) || (now - since >= 2000 &&
                                               (!attempted || now - last >= 30000)));
  }
  void writing(uint32_t now) {
    pending = false;
    attempted = true;
    failed = false;
    last = now;
  }
};

#ifdef VIBERING_WS175C
void reset();
void changed(uint32_t now);
bool busy();
bool grantChanged(const companion::Caps& next);
// Non-blocking, UI task only. The returned index is never a command target.
enum class Result { None, Restored, WrongScope };
Result poll(retention::Deck& deck, const companion::Caps& caps, int open,
            uint32_t now, uint32_t wall, bool canWrite, bool shutdown,
            uint8_t& cached, int& resume);
#endif
}  // namespace history_cache
