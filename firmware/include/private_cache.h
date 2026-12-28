#pragma once

#include <stdint.h>
#include <stddef.h>

namespace private_cache {
enum class Kind : uint8_t { History, Voice };
constexpr size_t maxPayload = 65000;
constexpr uint32_t slotBytes = 65536;
constexpr uint32_t slots(Kind kind) { return kind == Kind::History ? 48 : 64; }

// Called on USB identity load/change and on binding loss respectively.
void identity(const char* usbSecret);
void clear();
void tick();
bool ready();
// Capture when the work is created, not when it reaches the flash queue.
uint32_t generation();
bool save(Kind kind, uint32_t slot, const void* data, size_t len, uint32_t ttlSeconds,
          uint32_t expectedGeneration);
size_t load(Kind kind, uint32_t slot, void* data, size_t capacity);
bool remove(Kind kind, uint32_t slot, uint32_t expectedGeneration);
}  // namespace private_cache
