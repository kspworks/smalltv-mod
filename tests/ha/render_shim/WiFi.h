// Platform.h's ESP32 branch names these; nothing here is ever called.
#pragma once
#include "Arduino.h"
#define WIFI_AUTH_OPEN 0
struct NetworkClient {};
struct WiFiClientSecure : NetworkClient { void setInsecure() {} void setHandshakeTimeout(unsigned long) {} };
struct WebServer {};
struct WiFiClass { void setHostname(const char*) {} int encryptionType(int) { return 0; } };
extern WiFiClass WiFi;
struct UpdateClass { const char* errorString() { return ""; } };
extern UpdateClass Update;
static inline void configTzTime(const char*, const char*, const char*) {}
enum { ESP_RST_POWERON, ESP_RST_EXT, ESP_RST_SW, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT,
       ESP_RST_WDT, ESP_RST_BROWNOUT, ESP_RST_DEEPSLEEP };
static inline int esp_reset_reason() { return ESP_RST_POWERON; }
