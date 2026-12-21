#pragma once

#include "sound.h"
#include <math.h>
#include <stddef.h>

namespace sound {
constexpr unsigned rate = 16000;
constexpr unsigned musicMs = 3000;
inline bool music(Cue cue) { return cue == Cue::Boot || cue == Cue::Shutdown; }
struct Phrase {
  uint16_t hz[3];
  uint16_t lengthMs, spacingMs, gain;

  unsigned duration() const {
    return lengthMs + spacingMs * (hz[2] ? 2 : hz[1] ? 1 : 0);
  }
  size_t samples() const { return duration() * (rate / 1000); }
};

// Related pitches, different contours. A short wooden attack for controls;
// longer, overlapping resonances for messages and the three startup stages.
inline Phrase phrase(Cue cue) {
  switch (cue) {
    case Cue::Step:         return {{784}, 30, 0, 9000};
    case Cue::Wrap:         return {{988}, 42, 0, 10000};
    case Cue::FocusPending: return {{880,1175}, 42, 25, 10500};
    case Cue::Enter:        return {{659,988}, 58, 31, 10500};
    case Cue::Back:         return {{880,587}, 64, 30, 10000};
    case Cue::Page:         return {{523,659,784}, 54, 22, 9000};
    case Cue::Scroll:       return {{698}, 22, 0, 6500};
    case Cue::Bottom:       return {{440}, 82, 0, 13500};
    case Cue::Key:          return {{988}, 26, 0, 8000};
    case Cue::Erase:        return {{659,494}, 40, 20, 8800};
    case Cue::Blocked:      return {{392,330}, 72, 40, 15000};
    case Cue::Beat1:        return {{523}, 58, 0, 10500};
    case Cue::Beat2:        return {{659}, 68, 0, 12500};
    case Cue::Lock:         return {{1047}, 135, 0, 17000};
    case Cue::Cancel:       return {{494}, 60, 0, 8500};
    case Cue::Power:        return {{659,440}, 135, 65, 17000};
    case Cue::Record:       return {{784,1175}, 42, 24, 14000};
    case Cue::Stop:         return {{1047,698}, 66, 36, 13000};
    case Cue::Preview:      return {{523,784,1047}, 130, 65, 16500};
    case Cue::Boot:
    case Cue::Shutdown:     return {{}, musicMs, 0, 0};
    case Cue::Wifi:         return {{523,659}, 135, 72, 14500};
    case Cue::Online:       return {{784,1047}, 180, 95, 15500};
    case Cue::Daily:        return {{659,880,784}, 140, 75, 14000};
    case Cue::NewTask:      return {{523,784}, 170, 120, 17500};
    case Cue::Reply:        return {{880}, 220, 0, 17500};
    case Cue::Done:         return {{659,784,1047}, 175, 80, 17500};
    case Cue::Error:        return {{587,392,330}, 160, 90, 18500};
    case Cue::Waiting:      return {{659,988}, 215, 160, 19000};
    case Cue::Draft:        return {{988,1319}, 115, 65, 14500};
    case Cue::Accepted:     return {{784,988}, 100, 60, 14500};
    case Cue::Failed:       return {{494,370}, 145, 85, 17000};
    default:                return {};
  }
}

struct Note {
  uint16_t atMs, lengthMs;
  float hz;
  uint16_t gain;
};

// D major. The opening climbs through an added ninth to a high D; the
// answering phrase settles on the octave below with a soft rolled chord.
constexpr Note opening[] = {
  {   0, 1450, 293.66f, 8500}, {  35,  920, 440.00f, 6500},
  { 290,  850, 587.33f, 9600}, { 515,  800, 739.99f, 8300},
  { 750, 1050, 880.00f, 9900}, { 780, 1100, 369.99f, 4800},
  {1190,  880, 659.26f, 7900}, {1440,  900, 880.00f, 8800},
  {1700, 1300, 587.33f, 6600}, {1750, 1250, 739.99f, 4500},
  {1810, 1190,1174.66f, 9200}, {2180,  820, 880.00f, 3000}
};
constexpr Note closing[] = {
  {   0, 1250, 587.33f, 6800}, {  35,  920,1174.66f, 8400},
  { 325, 1000, 880.00f, 9000}, { 630,  950, 739.99f, 8700},
  { 960, 1100, 440.00f, 5200}, {1000,  920, 659.26f, 7700},
  {1390,  850, 493.88f, 6800}, {1630,  970, 440.00f, 7100},
  {1880, 1120, 293.66f, 7300}, {1940, 1060, 440.00f, 4600},
  {2010,  990, 587.33f, 8800}
};

// Damped fundamental plus a faster-decaying mallet partial. Both ends
// reach zero. Oscillator recurrence avoids per-sample trigonometry on S3.
inline void strike(int16_t* pcm, Note note, bool sustained) {
  const int n = note.lengthMs * (rate / 1000);
  const float w = 6.2831853f * note.hz / rate;
  const float a = 2 * cosf(w), b = 2 * cosf(3.98f * w);
  float x = 0, lastX = -sinf(w), y = 0, lastY = -sinf(3.98f * w);
  auto out = pcm + note.atMs * (rate / 1000);
  const int attack = sustained ? 112 : 32;
  for (int i = 0; i < n; ++i) {
    const float t = 1.f - float(i) / (n - 1);
    const float envelope = (i < attack ? float(i) / attack : 1.f) * t * t * (sustained ? 1.f : t);
    out[i] += int16_t(note.gain * envelope * (x + .16f * envelope * y));
    const float nextX = a*x - lastX, nextY = b*y - lastY;
    lastX = x; x = nextX;
    lastY = y; y = nextY;
  }
}

inline void synthesize(Cue cue, int16_t* pcm) {
  const auto p = phrase(cue);
  for (size_t i = 0; i < p.samples(); ++i) pcm[i] = 0;
  if (cue == Cue::Boot) {
    for (const auto& note : opening) strike(pcm, note, true);
  } else if (cue == Cue::Shutdown) {
    for (const auto& note : closing) strike(pcm, note, true);
  } else {
    for (int i = 0; i < 3 && p.hz[i]; ++i)
      strike(pcm, {uint16_t(i * p.spacingMs), p.lengthMs, float(p.hz[i]), p.gain}, false);
  }
}
}  // namespace sound
