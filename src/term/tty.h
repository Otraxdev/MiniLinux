#pragma once
// A terminal byte stream. Serial, SSH channels and telnet all implement this,
// so commands never know which transport they are talking to.
#include <Arduino.h>

class Tty : public Print {
 public:
  virtual int available() = 0;
  virtual int read() = 0;
  virtual bool connected() { return true; }
  virtual const char* kind() const { return "tty"; }  // "serial", "ssh", ...
  using Print::write;
};

// Wraps any Arduino Stream (Serial, WiFiClient, ...).
class StreamTty : public Tty {
 public:
  explicit StreamTty(Stream& s) : s_(s) {}
  const char* kind() const override { return "serial"; }
  int available() override { return s_.available(); }
  int read() override { return s_.read(); }
  size_t write(uint8_t c) override { return s_.write(c); }
  size_t write(const uint8_t* buf, size_t n) override { return s_.write(buf, n); }

 private:
  Stream& s_;
};
