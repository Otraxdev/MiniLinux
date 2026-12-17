#include "terminal.h"

namespace term {

static void (*g_background)() = nullptr;

void set_background(void (*fn)()) { g_background = fn; }

void background() {
  if (g_background) g_background();
}

// Next raw byte, or kNone on timeout, kGone on disconnect.
static int next_byte(Tty& t, uint32_t timeout_ms) {
  uint32_t start = millis();
  while (t.available() <= 0) {
    if (!t.connected()) return kGone;
    if (timeout_ms && millis() - start >= timeout_ms) return kNone;
    background();
    delay(2);
  }
  return t.read();
}

int read_key(Tty& t, uint32_t timeout_ms) {
  static bool last_cr = false;
  int c = next_byte(t, timeout_ms);
  if (c == '\n' && last_cr) {  // CRLF from a serial terminal: one Enter
    last_cr = false;
    c = next_byte(t, timeout_ms);
  }
  last_cr = (c == '\r');
  if (c == '\n') return kEnter;
  if (c == 8) return kBackspace;
  if (c != kEscape) return c;

  // Escape sequence? Real ones arrive together; a lone ESC is the Esc key.
  int c2 = next_byte(t, 40);
  if (c2 == kNone || c2 == kGone) return kEscape;
  if (c2 != '[' && c2 != 'O') return kEscape;
  int num = 0;
  for (;;) {
    int c3 = next_byte(t, 40);
    if (c3 < 0) return kEscape;
    if (c3 >= '0' && c3 <= '9') {
      num = num * 10 + (c3 - '0');
      continue;
    }
    if (c3 == ';') {
      num = 0;
      continue;
    }
    switch (c3) {
      case 'A': return kUp;
      case 'B': return kDown;
      case 'C': return kRight;
      case 'D': return kLeft;
      case 'H': return kHome;
      case 'F': return kEnd;
      case '~':
        switch (num) {
          case 1: case 7: return kHome;
          case 4: case 8: return kEnd;
          case 2: return kInsert;
          case 3: return kDelete;
          case 5: return kPageUp;
          case 6: return kPageDown;
        }
        return kNone;
      default:
        return kNone;  // unknown sequence: ignore
    }
  }
}

void size(Tty& t, int& rows, int& cols) {
  rows = 24;
  cols = 80;
  // Save cursor, jump far bottom-right, ask "where am I?", restore.
  while (t.available() > 0) t.read();
  t.print("\x1b[s\x1b[999;999H\x1b[6n\x1b[u");
  char buf[16];
  int n = 0;
  uint32_t start = millis();
  bool in_reply = false;
  while (millis() - start < 400 && n < (int)sizeof(buf) - 1) {
    int c = next_byte(t, 50);
    if (c < 0) continue;
    if (c == 27) {
      in_reply = true;
      n = 0;
      continue;
    }
    if (!in_reply) continue;
    if (c == 'R') {
      buf[n] = 0;
      int r = 0, k = 0;
      if (sscanf(buf, "[%d;%d", &r, &k) == 2 && r >= 8 && k >= 20) {
        rows = min(r, 200);
        cols = min(k, 300);
      }
      return;
    }
    buf[n++] = (char)c;
  }
}

}  // namespace term
