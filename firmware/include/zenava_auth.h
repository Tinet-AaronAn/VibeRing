#pragma once

#include <Arduino.h>
#include "zenava_auth_logic.h"

class WiFiClientSecure;

namespace zenava {
// Load the USB identity before begin(). Only change it later on the loop
// task during initial USB pairing or after canClearUsb() allows removal.
void setUsbIdentity(const char* token);
bool canClearUsb();
void begin();

// Network task only. Tick while connected and time-synced.
// Each tick performs at most one request. Close the WS before servicing interrupt().
void tick(bool reconnected);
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
auth::Diagnostic diagnostic();
bool bound();  // includes restore, refresh and pending revocation
bool mayDisplay();  // excludes revoking and denied bindings
}  // namespace zenava
