#pragma once
// Interactive line input: echo, backspace, history (up/down), tab completion,
// Ctrl-C / Ctrl-D / Ctrl-L / Ctrl-U. Non-blocking: call poll() from loop().
#include <stddef.h>
#include "tty.h"

class LineEditor {
 public:
  static constexpr size_t kMaxLine = 256;  // room for pasted URLs
  static constexpr size_t kHistory = 16;

  enum class Event { None, Line, Interrupt, Eof };

  // Fills `out` with up to `max` names starting with prefix[0..len); returns count.
  using Completer = int (*)(const char* prefix, size_t len, const char** out, int max);

  explicit LineEditor(Tty& tty) : tty_(tty) {}

  void set_completer(Completer c) { completer_ = c; }
  void begin(const char* prompt);   // prints the prompt, starts a fresh line
  Event poll();
  const char* line() const { return buf_; }

  void redraw();  // prints the prompt and the line typed so far

  size_t history_count() const { return hist_count_; }
  const char* history_at(size_t i) const;  // 0 = oldest

 private:
  enum class Esc { None, Esc, Csi };

  Event feed(uint8_t c);
  void replace_line(const char* s);
  void history_step(int dir);
  void push_history();
  void complete();

  Tty& tty_;
  Completer completer_ = nullptr;
  const char* prompt_ = "";
  char buf_[kMaxLine] = {0};
  size_t len_ = 0;
  Esc esc_ = Esc::None;
  bool last_was_cr_ = false;

  char hist_[kHistory][kMaxLine];
  size_t hist_count_ = 0;  // entries stored (<= kHistory)
  size_t hist_next_ = 0;   // ring write position
  int hist_pos_ = -1;      // -1 = editing a new line, 0 = newest entry
};
