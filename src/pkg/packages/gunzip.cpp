#include "gunzip.h"

#include <stdlib.h>
#include <string.h>

#include "miniz.h"

namespace oci {

Gunzip::Gunzip() {
  inflator_ = malloc(sizeof(tinfl_decompressor));
  dict_ = (uint8_t*)malloc(TINFL_LZ_DICT_SIZE);
  if (!inflator_ || !dict_) {
    free(inflator_);
    free(dict_);
    inflator_ = nullptr;
    dict_ = nullptr;
    return;
  }
  tinfl_init((tinfl_decompressor*)inflator_);
}

Gunzip::~Gunzip() {
  free(inflator_);
  free(dict_);
}

bool Gunzip::fail(const char* why) {
  state_ = kFailed;
  if (err_.empty()) err_ = why;
  return false;
}

// Collects the gzip header (RFC 1952). Returns false on bad data; leaves d/n after it.
bool Gunzip::header(const uint8_t*& d, size_t& n) {
  while (n > 0) {
    head_ += (char)*d++;
    n--;
    const std::string& h = head_;
    if (h.size() < 10) continue;
    if ((uint8_t)h[0] != 0x1f || (uint8_t)h[1] != 0x8b || h[2] != 8)
      return fail("not a gzip file");
    uint8_t flags = (uint8_t)h[3];
    if (flags & 0xe0) return fail("unknown gzip flags");
    size_t pos = 10;
    if (flags & 4) {  // FEXTRA
      if (h.size() < pos + 2) continue;
      pos += 2 + ((uint8_t)h[pos] | ((uint8_t)h[pos + 1] << 8));
      if (h.size() < pos) continue;
    }
    if (flags & 8) {  // FNAME
      size_t z = h.find('\0', pos);
      if (z == std::string::npos) continue;
      pos = z + 1;
    }
    if (flags & 16) {  // FCOMMENT
      size_t z = h.find('\0', pos);
      if (z == std::string::npos) continue;
      pos = z + 1;
    }
    if (flags & 2) pos += 2;  // FHCRC
    if (h.size() < pos) continue;
    if (h.size() > 64 * 1024) return fail("gzip header too long");
    head_.clear();
    state_ = kData;
    return true;
  }
  return true;
}

// The compressed data ended. The ROM's tinfl (miniz 9.1.15) reads ahead and does not give the
// extra bytes back: whole bytes still in its bit buffer are the start of the trailer.
void Gunzip::end_of_data() {
  auto* inf = (tinfl_decompressor*)inflator_;
  uint32_t bits = inf->m_num_bits;
  uint64_t buf = (uint64_t)inf->m_bit_buf >> (bits & 7);  // the rest of the last data byte
  for (bits /= 8; bits > 0 && trailer_fill_ < 8; bits--, buf >>= 8)
    trailer_[trailer_fill_++] = (uint8_t)buf;
  state_ = kTrailer;
}

bool Gunzip::feed(const uint8_t* d, size_t n) {
  if (!ready()) return fail("not enough memory to unpack");
  while (n > 0) {
    switch (state_) {
      case kHeader:
        if (!header(d, n)) return false;
        break;
      case kData: {
        size_t in = n, avail = TINFL_LZ_DICT_SIZE - dict_pos_;
        tinfl_status st = tinfl_decompress((tinfl_decompressor*)inflator_, d, &in, dict_,
                                           dict_ + dict_pos_, &avail, TINFL_FLAG_HAS_MORE_INPUT);
        d += in;
        n -= in;
        if (avail) {
          total_ += avail;
          if (out && !out(dict_ + dict_pos_, avail)) return fail("write refused");
          dict_pos_ = (dict_pos_ + avail) & (TINFL_LZ_DICT_SIZE - 1);
        }
        if (st < 0) return fail("broken compressed data");
        if (st == TINFL_STATUS_DONE) end_of_data();
        else if (st == TINFL_STATUS_NEEDS_MORE_INPUT && n == 0) return true;
        break;
      }
      case kTrailer:
        while (n > 0 && trailer_fill_ < 8) {
          trailer_[trailer_fill_++] = *d++;
          n--;
        }
        if (trailer_fill_ == 8) {
          uint32_t isize = trailer_[4] | (trailer_[5] << 8) | (trailer_[6] << 16) | ((uint32_t)trailer_[7] << 24);
          if (isize != (uint32_t)total_) return fail("unpacked size does not match");
          state_ = kDone;
        }
        break;
      case kDone:
        return true;  // padding after the end (rare): ignored
      case kFailed:
        return false;
    }
  }
  // Data that is all in may still have output waiting in the inflater.
  if (state_ == kData) {
    for (int guard = 0; guard < 1000; guard++) {
      size_t in = 0, avail = TINFL_LZ_DICT_SIZE - dict_pos_;
      tinfl_status st = tinfl_decompress((tinfl_decompressor*)inflator_, d, &in, dict_,
                                         dict_ + dict_pos_, &avail, TINFL_FLAG_HAS_MORE_INPUT);
      if (avail) {
        total_ += avail;
        if (out && !out(dict_ + dict_pos_, avail)) return fail("write refused");
        dict_pos_ = (dict_pos_ + avail) & (TINFL_LZ_DICT_SIZE - 1);
      }
      if (st < 0) return fail("broken compressed data");
      if (st == TINFL_STATUS_DONE) {
        end_of_data();
        break;
      }
      if (st != TINFL_STATUS_HAS_MORE_OUTPUT) break;
    }
  }
  return true;
}

}  // namespace oci
