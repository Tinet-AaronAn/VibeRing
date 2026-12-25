#pragma once

#include "settings.h"
#ifndef VOICE_HOST_TEST
#include <Arduino.h>
#endif

namespace dial { struct Face; }

namespace dictation {
bool active();
bool reviewing();
bool retrying();
bool protectedInput();  // Recording, uploading, recognizing, reviewing or retrying upload.
settings::Event gesture(settings::Keys& keys, uint32_t now, bool a, bool b, bool touch, int x, int y);
bool canSend();
void start(const String& task, const String& turn, bool forAnswer = false,
           uint16_t seconds = 30, bool automatic = false, bool toggle = false);
const char* answerDraft();
bool directPending();
const char* resultMessage();
void cancel();       // Local input cannot retract an already submitted prompt.
void leaveSession(); // Discard state when the original session is gone.
void confirm();
void retry();
void scroll(settings::Event event);
bool poll(bool held);
bool receive(const String& id, const String& code, const String& text);
void draw(dial::Face& face, const char* title);
}
