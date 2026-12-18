#pragma once
// Streaming gunzip for Docker layers (.tar.gz), piece by piece as they download.
// Uses tinfl (miniz), which is in the ESP32's ROM: about 43 KB of RAM while it runs.
#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>

namespace oci {

class Gunzip {
 public:
  Gunzip();
  ~Gunzip();
  Gunzip(const Gunzip&) = delete;
  Gunzip& operator=(const Gunzip&) = delete;

  std::function<bool(const uint8_t* data, size_t n)> out;  // false = stop
  bool ready() const { return dict_ != nullptr; }  // false: not enough memory
  bool feed(const uint8_t* data, size_t n);  // false on bad data or a refused write
  bool finished() const { return state_ == kDone; }
  const std::string& error() const { return err_; }
  uint64_t bytes_out() const { return total_; }

 private:
  enum State { kHeader, kData, kTrailer, kDone, kFailed };
  bool fail(const char* why);
  void end_of_data();
  bool header(const uint8_t*& d, size_t& n);
  State state_ = kHeader;
  std::string head_;  // header bytes until the whole header is in
  uint8_t trailer_[8];
  size_t trailer_fill_ = 0;
  void* inflator_ = nullptr;
  uint8_t* dict_ = nullptr;
  size_t dict_pos_ = 0;
  uint64_t total_ = 0;
  std::string err_;
};

}  // namespace oci
