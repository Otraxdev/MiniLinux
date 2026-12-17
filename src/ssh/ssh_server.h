#pragma once
// SSH server (libssh) running in its own FreeRTOS task. One session at a
// time for now. Bytes travel between the SSH task and the shell (which runs
// in the Arduino loop) through two FreeRTOS stream buffers, wrapped as a Tty.
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/stream_buffer.h>

#include "../term/tty.h"

namespace ssh {

class SshTty : public Tty {
 public:
  int available() override;
  int read() override;
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* buf, size_t n) override;
  bool connected() override;
  const char* kind() const override { return "ssh"; }
  using Print::write;
};

class Server {
 public:
  using Logger = void (*)(const char* line);

  void set_logger(Logger l) { logger_ = l; }
  bool start();           // call once Wi-Fi is up
  void loop();            // call from the Arduino loop: forwards log lines
  bool running() const { return task_ != nullptr; }
  SshTty& tty() { return tty_; }
  void close_session();   // shell asked to log out
  String fingerprint() const { return fingerprint_; }

  // Used by the SSH task / SshTty.
  StreamBufferHandle_t rx_ = nullptr;  // client -> shell
  StreamBufferHandle_t tx_ = nullptr;  // shell -> client
  volatile bool connected_ = false;
  volatile bool close_requested_ = false;

 private:
  static void task_entry(void* arg);
  void run();
  bool load_host_key();
  bool authenticate(void* session, const char* peer, char* user_out, size_t user_n);
  void post(const char* fmt, ...);

  Logger logger_ = nullptr;
  TaskHandle_t task_ = nullptr;
  SshTty tty_;
  void* host_key_ = nullptr;  // ssh_key
  String fingerprint_;
  QueueHandle_t log_q_ = nullptr;
};

Server& server();

}  // namespace ssh
