#pragma once

#include <stdint.h>
#include <stdio.h>
#include <time.h>

namespace daily {
struct Report {
  uint32_t active, interactions, completed, interventions;
  uint64_t tokens;
};

inline void millions(char (&out)[32], uint64_t tokens) {
  if (tokens && tokens < 10000) {
    snprintf(out, sizeof(out), "<0.01 M");
    return;
  }
  const uint64_t hundredths = tokens / 10000 + (tokens % 10000 >= 5000);
  snprintf(out, sizeof(out), "%llu.%02u M", (unsigned long long)(hundredths / 100),
           unsigned(hundredths % 100));
}

enum class State { Idle, Loading, Ready, Failed, Denied, NotReady };

// One UI-loop owner. Only the day actually shown survives a reboot. Reports
// and outstanding queries belong to a single authenticated WSS connection.
struct Summary {
  State state = State::Idle;
  Report report{};
  uint32_t day = 0, shown = 0;
  char date[11] = {};
  char id[32] = {};
  uint32_t since = 0;
  bool firstSync = true, due = false;

  void reset() {
    report = {};
    id[0] = 0;
    state = State::Idle;
  }

  void tick(time_t utc, uint32_t now, bool online) {
    // Keep TLS/SNTP on UTC. Asia/Shanghai has no DST in the supported range.
    const int64_t local = int64_t(utc) + 8 * 3600;
    const uint32_t today = utc >= 1704067200 ? local / 86400 : 0;
    if (today != day) {
      reset();
      day = today;
      due = false;
      date[0] = 0;
      const time_t yesterday = local - 86400;
      struct tm calendar{};
      if (day && gmtime_r(&yesterday, &calendar))
        strftime(date, sizeof(date), "%Y-%m-%d", &calendar);
    }
    if (!online) {
      reset();
      return;
    }
    if (!date[0]) return;
    if (firstSync || local % 86400 >= 9 * 3600) due = day != shown;
    firstSync = false;
    if (state == State::Loading && now - since >= 10000) fail(now);
    if (state == State::Failed && now - since >= 300000) reset();
  }

  bool shouldFetch(bool manual, bool supported, bool hidden) const {
    return (manual || due) && supported && !hidden && date[0] && state == State::Idle;
  }
  bool shouldShow(bool homeIdle) const {
    return homeIdle && due && state == State::Ready;
  }
  bool markShown() {
    if (state != State::Ready || shown == day) return false;
    shown = day;
    due = false;
    return true;
  }
  void start(uint32_t now, uint32_t nonce, char (&request)[160]) {
    snprintf(id, sizeof(id), "daily_%08x%08x", unsigned(nonce), unsigned(now));
    snprintf(request, sizeof(request),
             R"({"type":"stats.daily","id":"%s","date":"%s","tz":"Asia/Shanghai"})", id, date);
    since = now;
    state = State::Loading;
  }
  void fail(uint32_t now) {
    reset();
    state = State::Failed;
    since = now;
  }
};
}  // namespace daily
