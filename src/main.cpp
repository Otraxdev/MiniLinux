// MiniLinux - a Linux-like shell for ESP32 / ESP8266.
// Milestone 6: serial shell + Wi-Fi setup + SSH login + filesystem + apt packages.
#include <Arduino.h>

#include "config.h"
#include "hal/net_compat.h"
#include "net/wifi_manager.h"
#include "pkg/apt.h"
#include "pkg/packages/list.h"
#include "shell/session.h"
#include "ssh/ssh_server.h"
#include "term/terminal.h"
#include "term/tty.h"
#include "users/auth.h"
#include "vfs/vfs.h"
#include "web/server.h"

static StreamTty serial_tty(Serial);
static Session serial_session(serial_tty);
static Session ssh_session(ssh::server().tty());
static bool ssh_session_active = false;

static void log_to_serial(const char* line) { serial_session.notify(line); }

// Runs while a program (nano, htop, ping...) waits for input: keeps Wi-Fi and
// the SSH server alive. Never polls the shell sessions themselves.
static void background_services() {
  net::wifi().loop();
  ssh::server().loop();
  web::server().loop();
}

void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(500);  // let the USB/UART bridge settle so the banner isn't lost
  auth::begin();
  bool fs_ok = vfs::begin();
  pkg::begin();
  term::set_background(background_services);
  serial_session.start();
  if (!fs_ok) log_to_serial("[fs] Could not mount the filesystem; file commands won't work.");

  String initial = auth::initial_password();
  if (initial.length()) {
    char line[96];
    snprintf(line, sizeof(line), "[auth] Initial root password: %s  (change it with: passwd)",
             initial.c_str());
    log_to_serial(line);
  }

  net::wifi().set_logger(log_to_serial);
  ssh::server().set_logger(log_to_serial);
  net::wifi().begin();
  docker_boot();
}

static void run_ssh_session() {
  ssh::Server& srv = ssh::server();
  if (!srv.running() && WiFi.status() == WL_CONNECTED) srv.start();
  srv.loop();

  bool online = srv.tty().connected();
  if (online && !ssh_session_active) {
    ssh_session_active = true;
    ssh_session.start();
  }
  if (!ssh_session_active) return;
  if (!online) {
    ssh_session_active = false;  // client disconnected
    return;
  }
  ssh_session.poll();
  if (ssh_session.closed()) {  // user typed exit / Ctrl-D
    srv.close_session();
    ssh_session_active = false;
  }
}

void loop() {
  serial_session.poll();
  net::wifi().loop();
  web::server().loop();
  run_ssh_session();
  if (serial_session.closed()) {
    delay(300);
    serial_session.start();  // on serial, "logout" just opens a fresh session
  }
  delay(1);
}
