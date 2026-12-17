#pragma once
// Lets a command's output go to a file (`cmd > file`). Terminal line endings
// (\r\n) are stored as plain \n.
#include <FS.h>

#include "../term/tty.h"

class FileTty : public Tty {
 public:
  explicit FileTty(File& f) : f_(f) {}
  int available() override { return 0; }
  int read() override { return -1; }
  size_t write(uint8_t c) override { return c == '\r' ? 1 : f_.write(c); }
  size_t write(const uint8_t* buf, size_t n) override {
    size_t start = 0;
    for (size_t i = 0; i < n; i++) {
      if (buf[i] == '\r') {
        if (i > start) f_.write(buf + start, i - start);
        start = i + 1;
      }
    }
    if (n > start) f_.write(buf + start, n - start);
    return n;
  }
  using Print::write;

 private:
  File& f_;
};
