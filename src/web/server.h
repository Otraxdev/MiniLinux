#pragma once
// A small static-file HTTP server so users can host a website from the board.
// One instance runs in the background; the `httpd` command starts and stops it.
#include <Arduino.h>

#include "../hal/net_compat.h"

namespace web {

class Server {
 public:
  // Starts serving files under `root` on `port`. Returns false and sets err on
  // failure (already running, no Wi-Fi, folder missing). root must be an
  // absolute, resolved vfs path.
  bool start(const String& root, uint16_t port, String& err);
  void stop();
  void loop();  // serviced from the main loop and term::background

  bool running() const { return running_; }
  const String& root() const { return root_; }
  uint16_t port() const { return port_; }
  uint32_t hits() const { return hits_; }
  String url() const;

 private:
  void handle();
  HttpServer* http_ = nullptr;
  String root_;
  uint16_t port_ = 80;
  bool running_ = false;
  uint32_t hits_ = 0;
};

Server& server();

}  // namespace web
