#pragma once

#include <Arduino.h>
#include "dial.h"
#include "settings.h"

namespace dictation {
bool active();
bool reviewing();
void start(const String& ref, settings::VoiceMode mode);
bool directPending();
void cancel();
void confirm();
bool poll(bool held);
bool receive(const String& id, bool draft, const String& text, bool readable);
void draw(dial::Face& face, const char* title);
}
