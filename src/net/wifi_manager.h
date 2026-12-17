#pragma once
// Wi-Fi lifecycle:
//   boot, saved network  -> connect; if that fails for 20 s -> setup hotspot
//   boot, nothing saved  -> setup hotspot (captive portal at 192.168.4.1)
//   setup hotspot        -> user picks a network on the page -> connect;
//                           credentials are saved only once the connection works
//   BOOT held 3-15 s and released -> open the setup hotspot (saved Wi-Fi kept)
#include <Arduino.h>

namespace net {

enum class WifiState { Off, Connecting, Connected, Failed };

class Portal;

class WifiManager {
 public:
  using Logger = void (*)(const char* line);

  void set_logger(Logger l) { logger_ = l; }
  void begin();
  void loop();

  void connect(const String& ssid, const String& pass);  // async; logs the result
  void forget();                                         // erase saved network
  void start_setup();                                    // open the setup hotspot
  void finish_setup(uint32_t delay_ms = 0);              // close it (after a delay)

  WifiState state() const { return state_; }
  const char* state_name() const;
  bool setup_active() const { return setup_active_; }
  const String& ssid() const { return target_ssid_; }  // network we use / try
  const String& last_error() const { return error_; }
  String saved_ssid() const;
  String ip() const;  // "" when not connected
  String ap_ssid() const { return ap_ssid_; }
  String ap_ip() const;
  int ap_clients() const;

 private:
  void logf(const char* fmt, ...);
  void on_connected();
  void on_failed(const char* why);
  void close_setup();
  void check_button();

  Logger logger_ = nullptr;
  Portal* portal_ = nullptr;
  WifiState state_ = WifiState::Off;
  String target_ssid_, target_pass_, error_, ap_ssid_;
  uint32_t connect_started_ = 0;
  bool setup_active_ = false;
  bool setup_on_fail_ = false;  // boot attempt: open the hotspot if it fails
  bool reconnecting_ = false;   // lost a working connection: wait, never give up
  bool mdns_started_ = false;
  uint32_t close_setup_at_ = 0;  // 0 = not scheduled
  uint32_t last_retry_ = 0;
  uint32_t button_down_since_ = 0;
  bool button_armed_ = false;
  bool button_hint_ = false;
};

WifiManager& wifi();

}  // namespace net
