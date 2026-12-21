#pragma once

#include "sound.h"
#include "companion.h"

namespace sound {
// The first complete snapshot is a baseline, not a burst of new tasks.
// Waiting requests use the existing request-ID/turn deduplication instead.
inline Cue change(const companion::Task* old, const companion::Task& task, bool synced) {
  if (!synced || task.waiting()) return Cue::Silent;
  const bool newTurn = !old || !old->sameTurn(task);
  if (newTurn || old->state != task.state) {
    if (task.state == "error") return Cue::Error;
    if (task.state == "done") return Cue::Done;
  }
  if (!task.reply.empty() && (!old || old->reply != task.reply)) return Cue::Reply;
  if (newTurn || (old->state == "idle" && task.state == "running")) return Cue::NewTask;
  return Cue::Silent;
}

inline Cue beat(float previous, float progress) {
  if (previous < .60f && progress >= .60f) return Cue::Beat2;
  if (previous < .20f && progress >= .20f) return Cue::Beat1;
  return Cue::Silent;
}
}  // namespace sound
