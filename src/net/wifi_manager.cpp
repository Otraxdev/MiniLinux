#include "wifi_manager.h"

#include <stdarg.h>

#include "../config.h"
#include "../hal/board.h"
#include "../hal/net_compat.h"
#include "portal.h"

namespace net {

static constexpr uint32_t kConnectTimeoutMs = 20000;
static constexpr uint32_t kSetupRetryMs = 120000;      // retry saved network while idle in setup
static constexpr uint32_t kKeepHotspotMs = 180000;     // after success, so the page can show the IP
static constexpr uint32_t kButtonHoldMs = 3000;
static constexpr uint32_t kButtonMaxHoldMs = 15000;
static constexpr uint32_t kIdleHotspotMs = 600000;  // opened while already online
static const char kNs[] = "wifi";

WifiManager& wifi() {
  static WifiManager instance;
  return instance;
}

void WifiManager::logf(const char* fmt, ...) {
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (logger_) logger_(buf);
}

const char* WifiManager::state_name() const {
  switch (state_) {
    case WifiState::Connecting: return "connecting";
    case WifiState::Connected: return "connected";
    case WifiState::Failed: return "failed";
    default: return "off";
  }
}

String WifiManager::saved_ssid() const { return hal::kv_get(kNs, "ssid"); }

String WifiManager::ip() const {
  return WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String();
}

String WifiManager::ap_ip() const { return setup_active_ ? WiFi.softAPIP().toString() : String(); }

int WifiManager::ap_clients() const { return setup_active_ ? WiFi.softAPgetStationNum() : 0; }

void WifiManager::begin() {
  pinMode(hal::boot_button_pin(), INPUT_PULLUP);
  WiFi.persistent(false);  // we store credentials ourselves
  hal::wifi_set_hostname(MINILINUX_HOSTNAME);
  WiFi.mode(WIFI_STA);
  hal::wifi_no_sleep();
  WiFi.setAutoReconnect(true);

  String ssid = saved_ssid();
  if (ssid.length()) {
    setup_on_fail_ = true;
    connect(ssid, hal::kv_get(kNs, "pass"));
  } else {
    logf("[wifi] No Wi-Fi saved yet.");
    start_setup();
  }
}

void WifiManager::connect(const String& ssid, const String& pass) {
  target_ssid_ = ssid;
  target_pass_ = pass;
  error_ = "";
  reconnecting_ = false;
  WiFi.disconnect(false);
  WiFi.mode(setup_active_ ? WIFI_AP_STA : WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.length() ? pass.c_str() : nullptr);
  state_ = WifiState::Connecting;
  connect_started_ = millis();
  logf("[wifi] Connecting to \"%s\"...", ssid.c_str());
}

void WifiManager::on_connected() {
  state_ = WifiState::Connected;
  hal::wifi_no_sleep();  // mode changes can turn power saving back on
  setup_on_fail_ = false;
  if (saved_ssid() != target_ssid_ || hal::kv_get(kNs, "pass") != target_pass_) {
    hal::kv_set(kNs, "ssid", target_ssid_);
    hal::kv_set(kNs, "pass", target_pass_);
  }
  if (!mdns_started_) mdns_started_ = MDNS.begin(MINILINUX_HOSTNAME);
  String addr = ip();
  logf("[wifi] Connected to \"%s\". IP address: %s", target_ssid_.c_str(), addr.c_str());
  logf("[wifi] Log in from your laptop with:  ssh root@%s  (or ssh root@%s.local)", addr.c_str(),
       MINILINUX_HOSTNAME);
  if (setup_active_) {
    // Keep the hotspot up a while so the setup page can show the IP,
    // unless nobody is connected to it.
    finish_setup(ap_clients() > 0 ? kKeepHotspotMs : 2000);
  }
}

void WifiManager::on_failed(const char* why) {
  state_ = WifiState::Failed;
  error_ = why;
  WiFi.disconnect(false);
  logf("[wifi] Could not connect to \"%s\": %s", target_ssid_.c_str(), why);
  if (setup_on_fail_ && !setup_active_) {
    setup_on_fail_ = false;
    start_setup();
  }
  last_retry_ = millis();
}

void WifiManager::forget() {
  hal::kv_erase(kNs, "ssid");
  hal::kv_erase(kNs, "pass");
  WiFi.disconnect(false);
  state_ = WifiState::Off;
  target_ssid_ = target_pass_ = "";
  logf("[wifi] Saved Wi-Fi forgotten.");
}

void WifiManager::start_setup() {
  if (setup_active_) return;
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char name[32];
  snprintf(name, sizeof(name), "MiniLinux-Setup-%02X%02X", mac[4], mac[5]);
  ap_ssid_ = name;

  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(ap_ssid_.c_str(), MINILINUX_SETUP_PASSWORD);
  setup_active_ = true;
  close_setup_at_ = 0;
  last_retry_ = millis();
  if (!portal_) portal_ = new Portal();
  portal_->begin();
  logf("[wifi] Setup hotspot is on. Join the Wi-Fi \"%s\" (password: %s)", ap_ssid_.c_str(),
       MINILINUX_SETUP_PASSWORD);
  logf("[wifi] The setup page opens by itself, or browse to http://%s", ap_ip().c_str());
  if (state_ == WifiState::Connected) finish_setup(kIdleHotspotMs);
}

void WifiManager::finish_setup(uint32_t delay_ms) {
  if (!setup_active_) return;
  close_setup_at_ = millis() + (delay_ms ? delay_ms : 1);
}

void WifiManager::close_setup() {
  if (portal_) {
    portal_->end();
    delete portal_;
    portal_ = nullptr;
  }
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  setup_active_ = false;
  close_setup_at_ = 0;
  logf("[wifi] Setup hotspot closed.");
}

// BOOT button: hold 3-15 s, then release, to open the setup hotspot.
// On many dev boards BOOT (GPIO0/GPIO9) is also wired to the USB-serial
// chip's DTR line, so a terminal program can hold it LOW for as long as the
// port is open. Acting only on release, ignoring very long holds, and never
// erasing the saved network keeps that from wiping the user's Wi-Fi.
void WifiManager::check_button() {
  bool down = digitalRead(hal::boot_button_pin()) == LOW;
  uint32_t now = millis();
  if (!button_armed_) {  // ignore a pin that is already LOW at boot
    if (!down) button_armed_ = true;
    return;
  }
  if (down) {
    if (!button_down_since_) button_down_since_ = now | 1;
    if (!button_hint_ && now - button_down_since_ >= kButtonHoldMs) {
      button_hint_ = true;
      logf("[wifi] BOOT held. Release it now to open the setup hotspot.");
    }
    return;
  }
  if (button_down_since_) {
    uint32_t held = now - button_down_since_;
    button_down_since_ = 0;
    button_hint_ = false;
    if (held >= kButtonHoldMs && held <= kButtonMaxHoldMs) {
      logf("[wifi] BOOT button: opening the setup hotspot (your saved Wi-Fi is kept).");
      start_setup();
    }
  }
}

void WifiManager::loop() {
  check_button();
  if (portal_) portal_->loop();
  hal::mdns_update();

  uint32_t now = millis();
  wl_status_t st = WiFi.status();

  switch (state_) {
    case WifiState::Connecting:
      if (st == WL_CONNECTED) {
        on_connected();
      } else if (st == WL_CONNECT_FAILED && now - connect_started_ > 3000) {
        on_failed("wrong password?");
      } else if (now - connect_started_ > kConnectTimeoutMs) {
        if (reconnecting_) {
          connect_started_ = now;  // the router may be rebooting; keep waiting
          break;
        }
        on_failed(st == WL_NO_SSID_AVAIL ? "network not found" : "timed out");
      }
      break;
    case WifiState::Connected:
      if (st != WL_CONNECTED) {
        // Auto-reconnect is on; just report it and wait.
        logf("[wifi] Lost connection to \"%s\", reconnecting...", target_ssid_.c_str());
        state_ = WifiState::Connecting;
        reconnecting_ = true;
        connect_started_ = now;
      }
      break;
    case WifiState::Failed:
    case WifiState::Off:
      // In setup mode with a saved network (e.g. the router rebooted slower
      // than us after a power cut), retry it now and then while nobody is
      // using the setup page.
      if (setup_active_ && now - last_retry_ > kSetupRetryMs && ap_clients() == 0) {
        last_retry_ = now;
        String ssid = saved_ssid();
        if (ssid.length()) connect(ssid, hal::kv_get(kNs, "pass"));
      }
      break;
  }

  if (close_setup_at_ && (int32_t)(now - close_setup_at_) >= 0) close_setup();
}

}  // namespace net
