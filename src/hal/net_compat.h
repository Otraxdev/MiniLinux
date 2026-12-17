#pragma once
// Wi-Fi / web server names differ between the ESP32 and ESP8266 cores.
// Networking code includes this instead of the core headers.
#include <Arduino.h>
#include <DNSServer.h>

#if defined(ESP32)
#include <ESPmDNS.h>
#include <WebServer.h>
#include <WiFi.h>
using HttpServer = WebServer;
#elif defined(ESP8266)
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
using HttpServer = ESP8266WebServer;
#endif

namespace hal {

inline void wifi_set_hostname(const char* name) {
#if defined(ESP32)
  WiFi.setHostname(name);
#else
  WiFi.hostname(name);
#endif
}

inline bool wifi_scan_is_open(int i) {
#if defined(ESP32)
  return WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
#else
  return WiFi.encryptionType(i) == ENC_TYPE_NONE;
#endif
}

// Human-readable security of scan result i.
inline const char* wifi_scan_security(int i) {
#if defined(ESP32)
  switch (WiFi.encryptionType(i)) {
    case WIFI_AUTH_OPEN: return "open";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-EAP";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    default: return "secured";
  }
#else
  switch (WiFi.encryptionType(i)) {
    case ENC_TYPE_NONE: return "open";
    case ENC_TYPE_WEP: return "WEP";
    case ENC_TYPE_TKIP: return "WPA";
    case ENC_TYPE_CCMP: return "WPA2";
    case ENC_TYPE_AUTO: return "WPA/WPA2";
    default: return "secured";
  }
#endif
}

// Bars for a signal strength in dBm: stronger is better.
inline const char* wifi_signal_bars(int rssi) {
  if (rssi >= -55) return "****";
  if (rssi >= -67) return "*** ";
  if (rssi >= -78) return "**  ";
  if (rssi >= -90) return "*   ";
  return "    ";
}

// Keep the radio awake. Modem sleep saves power but delays every incoming
// packet until the next router beacon (100-600 ms), which makes typing over
// SSH lag badly. Boards here run on USB power, so we turn it off.
inline void wifi_no_sleep() {
#if defined(ESP32)
  WiFi.setSleep(false);
#else
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
#endif
}

inline void mdns_update() {
#if defined(ESP8266)
  MDNS.update();
#endif
}

}  // namespace hal
