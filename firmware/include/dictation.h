#pragma once

#include "settings.h"
#ifndef VOICE_HOST_TEST
#include <Arduino.h>
#endif

namespace dial { struct Face; }
namespace companion { struct Projection; }

namespace dictation {
bool active();
bool reviewing();
bool retrying();
bool protectedInput();  // Recording, uploading, recognizing, reviewing or retrying upload.
#ifdef VIBERING_WS175C
// Centre-relative hit test only. During capture/upload/ASR test the first
// contact before poll(held); review and retry use a completed tap in gesture().
bool touchCancel(int x, int y);
#endif
settings::Event gesture(settings::Keys& keys, uint32_t now, bool a, bool b, bool touch, int x, int y);
bool canSend();
void start(const String& task, const String& turn, bool forAnswer = false,
           uint16_t seconds = 30, bool automatic = false, bool toggle = false,
           const char* request = "", const char* question = "", bool forInput = false);
#ifdef VIBERING_WS175C
// Call on every loop (including while disconnected), after accepting a full
// snapshot, and BEFORE invalidating a revoked identity/grant, respectively.
void tickCache();
// Keep only a local recording across transient outages, never a live stream.
bool suspendUpload();
bool awaitingLink();
bool resumeTarget(const companion::Projection& session);
bool syncCache(const companion::Projection& session);
void clearCache();
#endif
const char* answerDraft();
bool directPending();
const char* resultMessage();
void cancel();       // Local input cannot retract an already submitted prompt.
void leaveSession(); // Drop live state. Eligible WS clips can be explicitly recovered.
void confirm();
void retry();
void scroll(settings::Event event);
bool poll(bool held);
bool receive(const String& id, const String& code, const String& text);
void draw(dial::Face& face, const char* title);
}
