#include "read_secret.h"

#include <Arduino.h>

static int wait_byte(Tty& tty, uint32_t timeout_ms) {
  uint32_t start = millis();
  while (tty.available() <= 0) {
    if (!tty.connected()) return -2;
    if (timeout_ms && millis() - start > timeout_ms) return -1;
    delay(5);
  }
  return tty.read();
}

bool read_secret(Tty& tty, char* out, size_t size) {
  size_t len = 0;
  out[0] = 0;
  for (;;) {
    int c = wait_byte(tty, 0);
    if (c == -2) return false;
    if (c == '\r' || c == '\n') {
      if (c == '\r') {
        // Swallow the LF of a CRLF so the shell doesn't see an empty line.
        uint32_t start = millis();
        while (millis() - start < 30 && tty.available() <= 0) delay(1);
        if (tty.available() > 0) {
          int n = tty.read();
          (void)n;
        }
      }
      tty.print("\r\n");
      out[len] = 0;
      return true;
    }
    if (c == 0x03 || c == 0x04) {
      tty.print("^C\r\n");
      return false;
    }
    if ((c == 0x7F || c == 0x08) && len > 0) {
      len--;
      continue;
    }
    if (c >= 0x20 && c < 0x7F && len < size - 1) out[len++] = (char)c;
  }
}
