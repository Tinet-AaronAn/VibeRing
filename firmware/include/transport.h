#pragma once
#ifdef ARDUINO
#include <Arduino.h>
#else
#include <stddef.h>
class String;
#endif
#include "connection.h"

constexpr char deviceName[] = "VibeRing";

struct DisplayStatus {
    bool asleep;
    uint32_t timeoutSeconds;
    bool powerKeyGuard;
    uint8_t cachedSlots;
    bool vibration, allMessages, photoReady, wakePhoto;
    uint16_t vibrationMs;
    uint8_t brightness, voiceSlots, previewSlots;
    uint32_t messageWakes, messageBuzzes, motorErrors;
};
DisplayStatus displayStatus();

void transportBegin();
void transportLoop();
bool transportOnline();
bool transportConfigured();
bool transportWifi();
int transportRssi();  // dBm, or zero when not available
bool transportRestricted();
uint8_t transportWifiCount();
uint8_t transportWifiIndex();  // Connected slot, one-based; 0 while offline or unknown.

// Loop task only. Slot numbers are one-based, zero means unknown / not saved.
struct WifiEntry {
    char ssid[33];
    int rssi;
    bool secure;
    bool supported;
    uint8_t saved;
};
struct WifiView {
    WifiEntry nearby[12];
    char names[6][33];
    char secrets[6][65];
    uint8_t count, saved, current, preferred;
    uint32_t job;
    const char* state;
};
void transportWifiView(WifiView& out);
uint32_t transportWifiScan();
// nullptr tries the stored credential. Zero job means busy or unavailable.
uint32_t transportWifiJoin(const char* ssid, const char* password);
bool transportWifiManage(const char* action, uint8_t index);
int transportReason();
connection::Status transportStatus();
bool transportReconnect();
bool transportReconnecting();
bool transportSend(const String& text);
bool transportAudio(const uint8_t* data, size_t length);
void onCompanionScopeReset();
bool onCompanionMessage(const String& text);
