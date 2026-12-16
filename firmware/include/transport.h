#pragma once
#include <Arduino.h>
#include "connection.h"

constexpr char deviceName[] = "VibeRing";

struct DisplayStatus {
    bool asleep;
    uint32_t timeoutSeconds;
    bool powerKeyGuard;
    uint8_t cachedSlots;
    bool vibration, allMessages;
    uint16_t vibrationMs;
    uint8_t brightness, voiceSlots, previewSlots;
    uint32_t messageWakes, messageBuzzes, motorErrors;
};
DisplayStatus displayStatus();

void transportBegin();
void transportLoop();
bool transportOnline();
bool transportConfigured();
String transportHome();
bool transportSaveHome(const String& names);
void forgetHome();
bool seedHome(const String& names);
bool transportHasRelay();
uint8_t transportRoute();  // 0 automatic, 1 direct, 2 relay
bool transportSetRoute(uint8_t mode);
bool transportViaRelay();
bool transportWifi();
int transportReason();
connection::Status transportStatus();
bool transportReconnect();
bool transportReconnecting();
bool transportSend(const String& text);
bool transportAudio(const uint8_t* data, size_t length);
void onBridgeMessage(const String& text);
