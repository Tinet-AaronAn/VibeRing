#pragma once

#ifndef VOICE_HOST_TEST
#include <Arduino.h>
#endif

namespace dial { struct Face; }

namespace dictation {
bool active();
bool reviewing();
void start(const String& task, const String& turn);
bool directPending();
void cancel();
void confirm();
void scroll(int delta);  // Positive for the next draft page.
bool poll(bool held);
bool receive(const String& id, const String& code, const String& text);
void draw(dial::Face& face, const char* title);
}
