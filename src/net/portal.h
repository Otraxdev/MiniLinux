#pragma once
// Captive portal for the setup hotspot: a DNS server that answers every name
// with our address (so phones pop up the page), and a small web server.
#include "../hal/net_compat.h"

namespace net {

class Portal {
 public:
  void begin();
  void end();
  void loop();

 private:
  bool from_hotspot();  // only serve devices on the setup hotspot
  void handle_root();
  void handle_scan();
  void handle_connect();
  void handle_status();
  void handle_done();
  void handle_other();

  DNSServer dns_;
  HttpServer* http_ = nullptr;
  String scan_json_;  // cached result of the last scan
};

}  // namespace net
