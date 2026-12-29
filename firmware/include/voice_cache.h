#pragma once

#if defined(VIBERING_WS175C) && (!defined(VOICE_HOST_TEST) || defined(VOICE_CACHE_HOST_TEST))
#define VIBERING_VOICE_CACHE

#include <stddef.h>
#include <stdint.h>
#include "voice.h"

namespace companion { struct Projection; }

// One loop-owned recording. No flash access from the microphone or WS tasks.
namespace voice_cache {
constexpr uint32_t ttlSeconds = 15 * 60;
constexpr size_t maxFrames = 63 * 100;

struct Target {
  char task[65], turn[65], request[65], question[385];
  uint8_t answer;
};

enum class Source { Disabled, Fresh, Interrupted, Complete };
Source open(const Target& target, uint16_t seconds);
uint16_t duration();
size_t frames();
bool append(size_t count);   // Copy published frames before releasing ring slots.
bool seal(bool interrupted); // Freeze only a complete prefix of a stopped mic.
bool saving();
bool stored();
bool scopeChanged();
bool valid();
enum class Read { More, Done, Failed };
Read prepare();              // Verify all blocks before starting a new WS stream.
bool readFrame(size_t index, uint8_t (&out)[voice::frameBytes]);
void detach();               // Disconnect: preserve only a sealed retry.
void discard();              // Local cancellation, stale target or successful ASR.
void tick();
bool matchesTarget(const companion::Projection& session);
bool reconcile(const companion::Projection& session);
}  // namespace voice_cache
#endif
