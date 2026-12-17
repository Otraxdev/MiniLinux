#pragma once
// Helpers for full-screen programs (nano, htop, games): keys, screen size,
// cursor control, and keeping Wi-Fi/SSH alive while a program runs.
#include <Arduino.h>

#include "tty.h"

namespace term {

enum Key : int {
  kNone = -1,       // timeout, nothing pressed
  kGone = -2,       // the connection dropped
  kUp = 1000, kDown, kLeft, kRight, kHome, kEnd, kPageUp, kPageDown, kDelete, kInsert,
  kEnter = '\r',
  kBackspace = 127,
  kEscape = 27,
};

constexpr int ctrl(char c) { return c & 0x1f; }

// Called while programs wait for input. main.cpp installs a function that
// services Wi-Fi and the SSH server (never the shell sessions themselves).
void set_background(void (*fn)());
void background();

// Waits up to timeout_ms (0 = forever) for a key. Arrow keys etc. are
// decoded into the Key values above.
int read_key(Tty& t, uint32_t timeout_ms = 0);

// Asks the terminal for its size; falls back to 24 x 80.
void size(Tty& t, int& rows, int& cols);

inline void clear(Tty& t) { t.print("\x1b[2J\x1b[H"); }
inline void move(Tty& t, int row, int col) { t.printf("\x1b[%d;%dH", row, col); }  // 1-based
inline void clear_line(Tty& t) { t.print("\x1b[K"); }
inline void cursor(Tty& t, bool visible) { t.print(visible ? "\x1b[?25h" : "\x1b[?25l"); }
inline void alt_screen(Tty& t, bool on) { t.print(on ? "\x1b[?1049h" : "\x1b[?1049l"); }

}  // namespace term
