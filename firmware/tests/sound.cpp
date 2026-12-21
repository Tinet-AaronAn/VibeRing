#include "settings.h"
#include "sound_events.h"
#include "sound_pcm.h"
#include <cassert>
#include <vector>

int main() {
  using sound::Cue;
  companion::Task task;
  task.id = "a";
  task.turn = "1";
  task.state = "running";
  assert(sound::change(nullptr, task, false) == Cue::Silent);
  assert(sound::change(nullptr, task, true) == Cue::NewTask);
  auto old = task;
  task.activity.push_back("working");
  assert(sound::change(&old, task, true) == Cue::Silent);
  task.reply = "result";
  assert(sound::change(&old, task, true) == Cue::Reply);
  task.state = "done";
  assert(sound::change(&old, task, true) == Cue::Done);
  old = task;
  assert(sound::change(&old, task, true) == Cue::Silent);
  task.turn = "2";
  task.state = "running";
  assert(sound::change(&old, task, true) == Cue::NewTask);
  task.state = "error";
  assert(sound::change(&old, task, true) == Cue::Error);
  task.state = "waiting";
  assert(sound::change(&old, task, true) == Cue::Silent);

  using settings::Event;
  settings::Keys keys;
  auto press = [&](int ms, bool down, bool preview = false) {
    return keys.poll(ms, false, down, false, false, true, 0, 0, false, false, preview);
  };
  press(0, false);
  assert(press(10, true, true) == Event::None);
  assert(press(90, false, true) == Event::ClickB);
  assert(press(100, true) == Event::None);
  assert(press(180, false) == Event::None); // no preview shortcut for a decision
  assert(press(200, true, true) == Event::None);
  int beats = 0;
  for (int ms = 240; ms < 1000; ms += 40) {
    const float oldProgress = keys.progress();
    assert(press(ms, true, true) == Event::None);
    const Cue cue = sound::beat(oldProgress, keys.progress());
    if (cue != Cue::Silent) assert(cue == (++beats == 1 ? Cue::Beat1 : Cue::Beat2));
  }
  assert(beats == 2 && press(1000, true, true) == Event::Confirm);
  assert(press(1050, false, true) == Event::None);
  assert(settings::nextBuzz(false, 2) == 0);
  assert(settings::nextBuzz(true, 1) == 2);
  assert(settings::nextBuzz(true, settings::buzzChoices-1) == -1);

  for (auto note : sound::opening) assert(note.atMs + note.lengthMs <= sound::musicMs);
  for (auto note : sound::closing) assert(note.atMs + note.lengthMs <= sound::musicMs);
  size_t total = 0;
  for (int i = 1; i < int(Cue::Count); ++i) {
    const auto p = sound::phrase(Cue(i));
    const bool music = sound::music(Cue(i));
    assert(music ? p.duration() == 3000 : p.duration() && p.duration() <= 500);
    std::vector<int16_t> samples(p.samples());
    sound::synthesize(Cue(i), samples.data());
    assert(!samples.front() && !samples.back());
    int peak = 0;
    for (int s : samples) if (abs(s) > peak) peak = abs(s);
    assert(peak > 2000 && peak < 30000);
    if (music) {
      assert(samples.size() == 48000);
      // Each half-second contains real music, including the decay.
      for (size_t start = 0; start < samples.size(); start += 8000) {
        int sum = 0;
        for (size_t j = start; j < start+8000; ++j) sum += abs(samples[j]);
        assert(sum > 8000 * 100);
      }
    } else total += samples.size() * sizeof(int16_t);
  }
  assert(total < 160 * 1024);
}
