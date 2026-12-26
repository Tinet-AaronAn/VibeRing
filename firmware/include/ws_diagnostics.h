#pragma once

#include <stdint.h>
#include <stdio.h>
#ifdef ARDUINO
#include <Arduino.h>
#endif

// Shared by both boards, RAM only. Audio, Wi-Fi, WebSocket and UI tasks
// publish to the same timeline. Never log identifiers, text or PCM data.
namespace wsdiag {
// One per source, owned by its publishing task. Even alternating queue
// failures and successes must not evict a whole recording's history.
struct RateLimit {
  uint32_t last = 0;
  bool reported = false;
  bool allow(uint32_t now) {
    if (reported && now - last < 15000) return false;
    last = now;
    reported = true;
    return true;
  }
};

struct Event {
  uint32_t ms;
  const char* name;
  int32_t a, b;
};
constexpr unsigned capacity = 56;
struct Log {
  Event events[capacity]{};
  unsigned next = 0, count = 0;
#ifdef ARDUINO
  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  void lock() { portENTER_CRITICAL(&mux); }
  void unlock() { portEXIT_CRITICAL(&mux); }
#else
  void lock() {}
  void unlock() {}
#endif
};
inline Log& log() {
  static Log instance;
  return instance;
}

template<size_t N>
inline void record(const char (&name)[N], int32_t a = 0, int32_t b = 0) {
  static_assert(N <= 24, "Keep the full USB diagnostics reply below 4096 bytes");
  auto& l = log();
  l.lock();
  l.events[l.next] = {millis(), name, a, b};
  l.next = (l.next+1) % capacity;
  if (l.count < capacity) ++l.count;
  l.unlock();
}

// Only called by the USB command handler. Release the lock before any
// formatting or serial I/O, so a slow host cannot stall capture.
inline bool encode(char* out, size_t size) {
  auto& l = log();
  static Event snapshot[capacity];
  l.lock();
  const unsigned count = l.count;
  const unsigned first = (l.next + capacity - count) % capacity;
  for (unsigned i = 0; i < count; ++i) snapshot[i] = l.events[(first+i) % capacity];
  l.unlock();
  int n = snprintf(out, size, "{\"type\":\"diagnostics\",\"events\":[");
  if (n < 0 || size_t(n) >= size) return false;
  size_t used = n;
  for (unsigned i = 0; i < count; ++i) {
    const auto& e = snapshot[i];
    n = snprintf(out+used, size-used, "%s[%u,\"%s\",%d,%d]", i ? "," : "",
                 unsigned(e.ms), e.name, int(e.a), int(e.b));
    if (n < 0 || size_t(n) >= size-used) return false;
    used += n;
  }
  return size-used >= 3 && snprintf(out+used, size-used, "]}") == 2;
}
}  // namespace wsdiag

// Concatenation requires a string literal, never a pointer to request data.
#define WS_TRACE(...) wsdiag::record("" __VA_ARGS__)
