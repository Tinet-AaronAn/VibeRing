#include "companion.h"
#include <cassert>

int main() {
  using namespace daily;
  // 2024-01-01 08:00 in Shanghai, with a year boundary for yesterday.
  constexpr time_t morning = 1704067200;
  Summary s;
  s.tick(0, 0, true);
  assert(!s.due && !s.date[0]);
  s.tick(morning, 10, false);
  assert(!s.due && !strcmp(s.date, "2023-12-31"));
  s.tick(morning, 20, true);
  assert(s.due && s.shouldFetch(false, true, false));
  assert(!s.shouldFetch(true, false, false) && !s.shouldFetch(true, true, true));
  assert(!s.markShown() && !s.shouldShow(true));

  companion::Caps caps;
  JsonDocument welcome;
  assert(!deserializeJson(welcome, R"({"v":1,"caps":["status"]})"));
  assert(caps.negotiate(welcome.as<JsonObjectConst>()) && !caps.dailyStats);
  welcome["dailyStats"] = "true";
  assert(caps.negotiate(welcome.as<JsonObjectConst>()) && !caps.dailyStats);
  welcome["dailyStats"] = true;
  assert(caps.negotiate(welcome.as<JsonObjectConst>()) && caps.dailyStats);

  char query[160];
  s.start(30, 123, query);
  JsonDocument ack;
  assert(!deserializeJson(ack, query));
  assert(ack["type"] == "stats.daily" && ack["date"] == "2023-12-31" &&
         ack["tz"] == "Asia/Shanghai" && ack["id"] == s.id);
  assert(!s.shouldFetch(true, true, false));
  ack["type"] = "ack";
  ack["code"] = "ok";
  ack["activeTasks"] = 24;
  ack["completedTasks"] = 18;
  ack["interactions"] = 186;
  ack["interventions"] = 7;
  ack["totalTokens"] = 5000000001ULL;
  auto receive = [&]() { return companion::dailyAck(s, ack.as<JsonObjectConst>(), 50); };
  ack["id"] = "other";
  assert(!receive() && s.state == State::Loading);
  ack["id"] = std::string(s.id);
  assert(receive() && !receive() && s.state == State::Ready && s.report.tokens == 5000000001ULL);
  assert(s.report.completed == 18 && s.report.interventions == 7 && s.report.interactions == 186);
  assert(!s.shouldShow(false) && s.shouldShow(true));
  assert(s.markShown() && !s.markShown() && !s.due);
  s.tick(morning + 3600, 100, true);
  assert(!s.shouldShow(true));
  s.tick(morning + 3601, 120, false);
  assert(!s.report.tokens && s.state == State::Idle);
  Summary reboot;
  reboot.shown = s.shown;
  reboot.tick(morning + 3602, 130, true);
  assert(!reboot.due && reboot.shouldFetch(true, true, false));

  // Continuously connected watches don't pop at midnight. A missed 09:00
  // is caught up after the first complete snapshot, even without a reboot.
  const time_t nine = morning + 86400 + 3600;
  s.tick(nine - 1, 140, true);
  assert(!s.due && !strcmp(s.date, "2024-01-01"));
  s.tick(nine, 150, true);
  assert(s.due);
  reboot.tick(nine, 150, false);
  reboot.tick(nine + 7200, 200, true);
  assert(reboot.due);
  s.start(UINT32_MAX-5000, 234, query);
  s.tick(nine, 4998, true);
  assert(s.state == State::Loading);
  s.tick(nine, 4999, true);
  assert(s.state == State::Failed && !s.markShown());
  s.tick(nine, 304999, true);
  assert(s.shouldFetch(false, true, false));
  auto request = [&]() {
    s.start(40, 222, query);
    ack["id"] = std::string(s.id);
  };
  request();
  assert(receive() && s.state == State::Failed); // yesterday from the prior connection
  ack["date"] = s.date;
  for (auto key : {"interactions", "interventions", "completedTasks", "activeTasks", "totalTokens"}) {
    JsonDocument original = ack;
    for (auto bad : {"null", "-1", "1.5", "\"1\"", "true"}) {
      JsonDocument value;
      assert(!deserializeJson(value, bad));
      request();
      ack[key] = value.as<JsonVariantConst>();
      assert(receive() && s.state == State::Failed && !s.report.active);
    }
    ack = original;
  }
  request();
  ack["completedTasks"] = 25;
  assert(receive() && s.state == State::Failed);
  request();
  ack["code"] = "forbidden";
  assert(receive() && s.state == State::Denied && !s.shouldFetch(true, true, false));
  request();
  ack["code"] = "not_ready";
  assert(receive() && s.state == State::NotReady && !s.shouldFetch(false, true, false));
  assert(!s.shouldFetch(true, true, false));
  s.reset(); // the B-button handler resets before the explicit retry
  assert(s.shouldFetch(true, true, false));
  request();
  ack["code"] = "ok";
  for (auto key : {"interactions", "interventions", "completedTasks", "activeTasks", "totalTokens"})
    ack[key] = 0;
  assert(receive() && s.shouldShow(true) && s.report.tokens == 0);
  s.tick(nine + 86400, 400000, true);
  assert(!s.shouldShow(true) && s.state == State::Idle);

  char text[32];
  millions(text, 0);
  assert(!strcmp(text, "0.00 M"));
  millions(text, 123);
  assert(!strcmp(text, "<0.01 M"));
  millions(text, 1995000);
  assert(!strcmp(text, "2.00 M"));
  millions(text, UINT64_MAX);
  assert(!strcmp(text, "18446744073709.55 M"));
}
