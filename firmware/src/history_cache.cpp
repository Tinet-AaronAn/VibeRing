#ifdef VIBERING_WS175C
#include "history_cache.h"
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <atomic>
#include <mutex>

namespace history_cache {
namespace {
enum class Job { Start, Loading, Loaded, Idle, Writing, Saved, Failed };
std::atomic<Job> job{Job::Start};
uint32_t jobGeneration = 0;
bool tracked = false;
std::mutex io;
TaskHandle_t worker = nullptr;
Snapshot *last = nullptr, *work = nullptr;
Schedule schedule;
uint8_t scope = 0;
int reading = -1;

// The UI owns both buffers unless Loading/Writing. Only reset needs to
// wait for an in-flight slot: no old write may follow key invalidation.
void run(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (job == Job::Loading) {
      for (uint32_t i = 0; i < slotCount; ++i) {
        {
          std::lock_guard<std::mutex> guard(io);
          if (job != Job::Loading) break;
          const size_t n = private_cache::load(kind, i, work, sizeof(*work));
          if (work->valid(n, i) && work->serial > last->serial) std::swap(last, work);
          if (i + 1 == slotCount) job = Job::Loaded;
        }
        vTaskDelay(1);
      }
    } else {
      std::lock_guard<std::mutex> guard(io);
      if (job != Job::Writing) continue;
      job = private_cache::save(kind, work->slot(), work, work->size(),
                                retention::previewLifetime, jobGeneration) ? Job::Saved : Job::Failed;
    }
  }
}

bool start(uint32_t now) {
  if (worker) return true;
  static uint32_t tried = now - 10000;
  if (now - tried < 10000) return false;
  tried = now;
  if (!private_cache::ready()) return false;
  auto allocate = [] {
    return static_cast<Snapshot*>(heap_caps_calloc(1, sizeof(Snapshot),
                                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  };
  if (!last) last = allocate();
  if (!work) work = allocate();
  return last && work && xTaskCreate(run, "history", 6144, nullptr, 1, &worker) == pdPASS;
}
}  // namespace

void reset() {
  std::lock_guard<std::mutex> guard(io);
  job = Job::Idle;
  tracked = false;  // The caller rotates the epoch right after this.
  if (last) memset(last, 0, sizeof(*last));
  if (work) memset(work, 0, sizeof(*work));
  schedule = {};
  scope = 0;
  reading = -1;
}

void changed(uint32_t now) { schedule.changed(now); }
bool busy() { return job == Job::Writing || job == Job::Loading; }
bool grantChanged(const companion::Caps& next) { return scope && grant(next) != scope; }

Result poll(retention::Deck& deck, const companion::Caps& caps, int open,
            uint32_t now, uint32_t wall, bool canWrite, bool shutdown,
            uint8_t& cached, int& resume) {
  if (wall < retention::firstClock || !start(now)) return Result::None;
  const auto generation = private_cache::generation();
  if (reading != open) {
    reading = open;
    changed(now);
  }
  if (tracked && jobGeneration != generation) return Result::WrongScope;
  jobGeneration = generation;
  tracked = true;
  switch (job.load()) {
    case Job::Start:
      job = Job::Loading;
      xTaskNotifyGive(worker);
      return Result::None;
    case Job::Loaded:
      job = Job::Idle;
      if (!last->serial) return Result::None;
      scope = last->scope;
      if (caps.status && grantChanged(caps)) return Result::WrongScope;
      resume = last->restore(deck, wall);
      cached = 0;
      for (unsigned i = 0; i < last->count; ++i)
        if (wall - last->entries[i].confirmed < retention::previewLifetime) ++cached;
      return Result::Restored;
    case Job::Saved:
      std::swap(last, work);
      cached = last->count;
      scope = last->scope;
      job = Job::Idle;
      break;
    case Job::Failed:
      schedule.failed = true;
      changed(now);
      job = Job::Idle;
      break;
    case Job::Idle: break;
    default: return Result::None;
  }
  if (canWrite && schedule.due(now, shutdown)) {
    schedule.pending = false;
    if (work->capture(deck, open, caps.status ? grant(caps) : scope, *last)) {
      schedule.writing(now);
      job = Job::Writing;
      xTaskNotifyGive(worker);
    }
  }
  return Result::None;
}
}  // namespace history_cache
#endif
