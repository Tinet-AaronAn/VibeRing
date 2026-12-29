#pragma once

#include "ota.h"
#include <stddef.h>

namespace flashdiag {
// Setup, after wsstore::begin() and before starting event producers. Restores
// the last committed records and synchronously records this reset.
void begin();

// Task context (including Wi-Fi event callbacks), not ISRs. Queue only.
// Pass OTA state transitions, including non-failures to rearm deduplication.
void update(const ota::Status& status);
void wifi(int reason);
void audioWrite(uint32_t elapsed, int error, unsigned queued);

// Single consumer: call from loop(). Persists at most one queued event.
void tick();

// USB {"type":"flashDiagnostics"} -> {type:"flashDiagnostics",available,
// events:[...]} as NUL-terminated JSON without newline (4096 bytes suffice).
// Up to 16 committed events, oldest first. Each has seq, boot (boot event's
// seq), ms (uptime), type. boot/wifi add reason; ota adds stage (check or
// install), error, code, http, progress, retries. No flash I/O. An absent
// partition or I/O fault sets available=false. False return: no valid reply.
bool encode(char* out, size_t capacity);
}  // namespace flashdiag
