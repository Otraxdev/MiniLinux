#include "portal.h"

#include "../config.h"
#include "../users/auth.h"
#include "portal_page.h"
#include "wifi_manager.h"

namespace net {

static void json_str(String& out, const String& s) {
  out += '"';
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if ((uint8_t)c < 0x20) {
      char b[8];
      snprintf(b, sizeof(b), "\\u%04x", c);
      out += b;
    } else {
      out += c;
    }
  }
  out += '"';
}

void Portal::begin() {
  dns_.start(53, "*", WiFi.softAPIP());
  http_ = new HttpServer(80);
  http_->on("/", HTTP_GET, [this] { handle_root(); });
  http_->on("/scan", HTTP_GET, [this] { handle_scan(); });
  http_->on("/connect", HTTP_POST, [this] { handle_connect(); });
  http_->on("/status", HTTP_GET, [this] { handle_status(); });
  http_->on("/done", HTTP_POST, [this] { handle_done(); });
  http_->onNotFound([this] { handle_other(); });
  http_->begin();
  WiFi.scanNetworks(true);  // have a list ready when the page opens
}

void Portal::end() {
  dns_.stop();
  if (http_) {
    http_->stop();
    delete http_;
    http_ = nullptr;
  }
}

void Portal::loop() {
  dns_.processNextRequest();
  if (http_) http_->handleClient();
}

bool Portal::from_hotspot() {
  if (http_->client().localIP() == WiFi.softAPIP()) return true;
  http_->send(403, "text/plain", "Setup is only available on the setup hotspot.");
  return false;
}

void Portal::handle_root() {
  if (!from_hotspot()) return;
  http_->sendHeader("Cache-Control", "no-store");
  http_->send_P(200, "text/html", kPortalPage);
}

void Portal::handle_scan() {
  if (!from_hotspot()) return;
  if (http_->hasArg("refresh")) {
    scan_json_ = "";
    WiFi.scanDelete();
  }
  if (!scan_json_.length()) {
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) {
      http_->send(200, "application/json", "{\"scanning\":true}");
      return;
    }
    if (n < 0) {  // no scan yet, or it failed
      WiFi.scanNetworks(true);
      http_->send(200, "application/json", "{\"scanning\":true}");
      return;
    }
    // Strongest entry per network name, strongest first.
    int order[48];
    int count = 0;
    for (int i = 0; i < n && count < 48; i++) {
      String name = WiFi.SSID(i);
      if (!name.length()) continue;  // hidden network
      int dup = -1;
      for (int k = 0; k < count; k++) {
        if (WiFi.SSID(order[k]) == name) dup = k;
      }
      if (dup >= 0) {
        if (WiFi.RSSI(i) > WiFi.RSSI(order[dup])) order[dup] = i;
        continue;
      }
      order[count++] = i;
    }
    for (int a = 1; a < count; a++) {
      for (int b = a; b > 0 && WiFi.RSSI(order[b]) > WiFi.RSSI(order[b - 1]); b--) {
        int t = order[b];
        order[b] = order[b - 1];
        order[b - 1] = t;
      }
    }
    String out = "{\"networks\":[";
    for (int k = 0; k < count; k++) {
      int i = order[k];
      if (k) out += ',';
      out += "{\"ssid\":";
      json_str(out, WiFi.SSID(i));
      out += ",\"rssi\":";
      out += WiFi.RSSI(i);
      out += ",\"open\":";
      out += hal::wifi_scan_is_open(i) ? "true" : "false";
      out += '}';
    }
    out += "]}";
    scan_json_ = out;
    WiFi.scanDelete();
  }
  http_->send(200, "application/json", scan_json_);
}

void Portal::handle_connect() {
  if (!from_hotspot()) return;
  String ssid = http_->arg("ssid");
  String pass = http_->arg("pass");
  ssid.trim();
  const char* err = nullptr;
  if (!ssid.length() || ssid.length() > 32) err = "Enter a network name (up to 32 characters).";
  else if (pass.length() > 63) err = "That password is too long (63 characters at most).";
  else if (pass.length() && pass.length() < 8) err = "Wi-Fi passwords are at least 8 characters.";
  if (err) {
    String out = "{\"ok\":false,\"error\":";
    json_str(out, err);
    out += '}';
    http_->send(400, "application/json", out);
    return;
  }
  http_->send(200, "application/json", "{\"ok\":true}");
  wifi().connect(ssid, pass);
}

void Portal::handle_status() {
  if (!from_hotspot()) return;
  WifiManager& w = wifi();
  String out = "{\"state\":\"";
  out += w.state_name();
  out += "\",\"ssid\":";
  json_str(out, w.ssid());
  out += ",\"ip\":";
  json_str(out, w.ip());
  out += ",\"error\":";
  json_str(out, w.last_error());
  out += ",\"pass\":";
  json_str(out, auth::initial_password());  // only until the user changes it
  out += ",\"host\":\"" MINILINUX_HOSTNAME ".local\",\"user\":\"" MINILINUX_USER "\"}";
  http_->sendHeader("Cache-Control", "no-store");
  http_->send(200, "application/json", out);
}

void Portal::handle_done() {
  if (!from_hotspot()) return;
  http_->send(200, "application/json", "{\"ok\":true}");
  wifi().finish_setup(1500);  // give the response time to leave
}

void Portal::handle_other() {
  // Phones and laptops probe URLs like /generate_204 or /hotspot-detect.html.
  // Redirecting them to our page makes the "sign in to network" page pop up.
  http_->sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
  http_->send(302, "text/plain", "");
}

}  // namespace net
