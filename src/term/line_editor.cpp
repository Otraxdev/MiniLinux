#include "line_editor.h"

#include <string.h>

void LineEditor::begin(const char* prompt) {
  prompt_ = prompt;
  len_ = 0;
  buf_[0] = 0;
  hist_pos_ = -1;
  tty_.print(prompt_);
}

LineEditor::Event LineEditor::poll() {
  while (tty_.available() > 0) {
    int c = tty_.read();
    if (c < 0) break;
    Event e = feed((uint8_t)c);
    if (e != Event::None) return e;
  }
  return Event::None;
}

LineEditor::Event LineEditor::feed(uint8_t c) {
  // ANSI escape sequences: ESC [ <params> <final>
  if (esc_ == Esc::Esc) {
    esc_ = (c == '[' || c == 'O') ? Esc::Csi : Esc::None;
    return Event::None;
  }
  if (esc_ == Esc::Csi) {
    if ((c >= '0' && c <= '9') || c == ';') return Event::None;
    esc_ = Esc::None;
    if (c == 'A') history_step(+1);
    else if (c == 'B') history_step(-1);
    return Event::None;  // left/right/etc. ignored for now
  }

  // Treat CR, LF and CRLF all as a single Enter.
  if (c == '\n' && last_was_cr_) {
    last_was_cr_ = false;
    return Event::None;
  }
  last_was_cr_ = (c == '\r');

  switch (c) {
    case '\r':
    case '\n':
      tty_.print("\r\n");
      buf_[len_] = 0;
      push_history();
      return Event::Line;
    case 0x03:  // Ctrl-C
      tty_.print("^C\r\n");
      len_ = 0;
      buf_[0] = 0;
      return Event::Interrupt;
    case 0x04:  // Ctrl-D on an empty line = logout
      if (len_ == 0) {
        tty_.print("\r\n");
        return Event::Eof;
      }
      return Event::None;
    case 0x08:
    case 0x7F:  // Backspace
      if (len_ > 0) {
        buf_[--len_] = 0;
        tty_.print("\b \b");
      }
      return Event::None;
    case 0x0C:  // Ctrl-L
      tty_.print("\x1b[2J\x1b[H");
      redraw();
      return Event::None;
    case 0x15:  // Ctrl-U
      replace_line("");
      return Event::None;
    case '\t':
      complete();
      return Event::None;
    case 0x1B:
      esc_ = Esc::Esc;
      return Event::None;
    default:
      break;
  }

  if (c >= 0x20 && c < 0x7F && len_ < kMaxLine - 1) {
    buf_[len_++] = (char)c;
    buf_[len_] = 0;
    tty_.write(c);
  }
  return Event::None;
}

void LineEditor::redraw() {
  tty_.print(prompt_);
  tty_.print(buf_);
}

void LineEditor::replace_line(const char* s) {
  if (len_ > 0) {
    tty_.printf("\x1b[%uD\x1b[K", (unsigned)len_);  // cursor back, erase to end
  }
  strncpy(buf_, s, kMaxLine - 1);
  buf_[kMaxLine - 1] = 0;
  len_ = strlen(buf_);
  tty_.print(buf_);
}

const char* LineEditor::history_at(size_t i) const {
  if (i >= hist_count_) return nullptr;
  size_t oldest = (hist_next_ + kHistory - hist_count_) % kHistory;
  return hist_[(oldest + i) % kHistory];
}

void LineEditor::history_step(int dir) {
  if (hist_count_ == 0) return;
  int pos = hist_pos_ + dir;
  if (pos >= (int)hist_count_) pos = (int)hist_count_ - 1;
  if (pos < -1) pos = -1;
  if (pos == hist_pos_) return;
  hist_pos_ = pos;
  replace_line(pos < 0 ? "" : history_at(hist_count_ - 1 - pos));
}

void LineEditor::push_history() {
  // Skip blank lines and repeats of the previous command.
  const char* p = buf_;
  while (*p == ' ') p++;
  if (!*p) return;
  if (hist_count_ > 0 && strcmp(history_at(hist_count_ - 1), buf_) == 0) return;
  strncpy(hist_[hist_next_], buf_, kMaxLine);
  hist_next_ = (hist_next_ + 1) % kHistory;
  if (hist_count_ < kHistory) hist_count_++;
}

void LineEditor::complete() {
  // Only the first word (the command name) is completed for now.
  if (!completer_ || strchr(buf_, ' ')) return;
  const char* matches[24];
  int n = completer_(buf_, len_, matches, 24);
  if (n <= 0) return;

  // Extend to the longest prefix shared by all matches.
  size_t common = strlen(matches[0]);
  for (int i = 1; i < n; i++) {
    size_t j = 0;
    while (j < common && matches[i][j] == matches[0][j]) j++;
    common = j;
  }
  if (common > len_ && common < kMaxLine - 1) {
    for (size_t i = len_; i < common; i++) {
      buf_[i] = matches[0][i];
      tty_.write((uint8_t)buf_[i]);
    }
    len_ = common;
    buf_[len_] = 0;
  }
  if (n == 1) {
    if (len_ < kMaxLine - 1) {
      buf_[len_++] = ' ';
      buf_[len_] = 0;
      tty_.write(' ');
    }
    return;
  }
  if (common == len_) {  // ambiguous: list the options
    tty_.print("\r\n");
    for (int i = 0; i < n; i++) {
      tty_.print(matches[i]);
      tty_.print("  ");
    }
    tty_.print("\r\n");
    redraw();
  }
}
