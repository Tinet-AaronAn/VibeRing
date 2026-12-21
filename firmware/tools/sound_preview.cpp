// Desktop audition of the firmware PCM, before device volume and amplification.
#include "sound_pcm.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

int main(int argc, char** argv) {
  using sound::Cue;
  std::vector<int16_t> pcm;
  const auto play = [&](Cue cue, unsigned intervalMs) {
    const auto p = sound::phrase(cue);
    const size_t start = pcm.size();
    pcm.resize(start + intervalMs * (sound::rate / 1000));
    if (p.samples() > pcm.size() - start) std::abort();
    sound::synthesize(cue, pcm.data() + start);
  };

  if (argc == 2) {
    if (!std::strcmp(argv[1], "boot")) play(Cue::Boot, sound::musicMs);
    else if (!std::strcmp(argv[1], "shutdown")) play(Cue::Shutdown, sound::musicMs);
    else return 1;
    return std::fwrite(pcm.data(), sizeof(int16_t), pcm.size(), stdout) == pcm.size() ? 0 : 1;
  }
  play(Cue::Boot, sound::musicMs + 350);
  play(Cue::Wifi, 550);
  play(Cue::Online, 900);
  for (auto c : {Cue::NewTask, Cue::Waiting, Cue::Reply, Cue::Done, Cue::Error}) play(c, 800);
  for (auto c : {Cue::Step, Cue::Step, Cue::Wrap, Cue::Enter, Cue::Scroll, Cue::Bottom}) play(c, 260);
  play(Cue::Beat1, 320);
  play(Cue::Beat2, 320);
  play(Cue::Lock, 520);
  play(Cue::Accepted, 700);
  play(Cue::Record, 850);
  play(Cue::Stop, 450);
  play(Cue::Draft, 600);
  play(Cue::Shutdown, sound::musicMs);
  return std::fwrite(pcm.data(), sizeof(int16_t), pcm.size(), stdout) == pcm.size() ? 0 : 1;
}
