#pragma once

#include <Arduino.h>

class WiFiClientSecure;

namespace zenava {
// Network task only. Call begin once and tick while connected and time-synced.
// Each tick performs at most one request. Close the WS before servicing interrupt().
void begin();
void tick();
bool ready();
const char* token();  // borrowed until the next auth operation; never log it
const char* host();
bool connectTls(WiFiClientSecure& client);  // pass a fresh client, also for WSS
void unauthorized();  // once per 4401
void welcomed();      // only after a valid welcome
bool interrupt();

// UI-safe. A true return queues the explicit user action, not its result.
bool requestPair();
bool requestRevoke();
String code();
String status();
bool bound();  // includes restore, refresh and pending revocation
}  // namespace zenava
