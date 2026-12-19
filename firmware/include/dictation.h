#pragma once

#include "settings.h"
#ifndef VOICE_HOST_TEST
#include <Arduino.h>
#endif

namespace dial { struct Face; }

namespace dictation {
bool active();
bool reviewing();
bool canSend();
void start(const String& task, const String& turn);
bool directPending();
void cancel();
void confirm();
void scroll(settings::Event event);
bool poll(bool held);
bool receive(const String& id, const String& code, const String& text);
void draw(dial::Face& face, const char* title);
}
