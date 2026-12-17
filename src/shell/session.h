#pragma once
// One logged-in shell: prompt, line editing, current folder, command dispatch.
#include <Arduino.h>

#include "../term/line_editor.h"
#include "../term/tty.h"

class Session {
 public:
  static constexpr int kMaxArgs = 16;

  explicit Session(Tty& tty);

  void start();  // banner + first prompt
  void poll();   // call from loop()
  bool closed() const { return closed_; }
  void request_exit() { exit_requested_ = true; }
  // Prints a message (e.g. a Wi-Fi event) above the prompt without losing
  // what the user was typing.
  void notify(const char* line);

  Tty& tty() { return tty_; }
  LineEditor& editor() { return editor_; }
  int last_status() const { return last_status_; }

  const String& cwd() const { return cwd_; }
  const String& prev_cwd() const { return prev_cwd_; }
  void set_cwd(const String& path);

 private:
  void run_line(char* line);
  void prompt();
  void print_motd();
  bool force_new_password();

  Tty& tty_;
  LineEditor editor_;
  int last_status_ = 0;
  bool closed_ = false;
  bool exit_requested_ = false;
  String cwd_ = "/root";
  String prev_cwd_ = "/root";
  char prompt_[192];
};
