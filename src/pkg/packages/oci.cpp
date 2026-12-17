#include "oci.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

namespace oci {

const char kManifestAccept[] =
    "application/vnd.oci.image.index.v1+json, application/vnd.docker.distribution.manifest.list.v2+json, "
    "application/vnd.oci.image.manifest.v1+json, application/vnd.docker.distribution.manifest.v2+json";

// ================================================================== JSON
namespace {

struct Parser {
  const std::string& s;
  size_t i = 0;
  std::string err;
  int depth = 0;

  explicit Parser(const std::string& text) : s(text) {}

  void ws() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
  }
  bool fail(const char* m) {
    if (err.empty()) err = std::string(m) + " at byte " + std::to_string(i);
    return false;
  }
  static void put_utf8(std::string& o, uint32_t c) {
    if (c < 0x80) {
      o += (char)c;
    } else if (c < 0x800) {
      o += (char)(0xc0 | (c >> 6));
      o += (char)(0x80 | (c & 0x3f));
    } else if (c < 0x10000) {
      o += (char)(0xe0 | (c >> 12));
      o += (char)(0x80 | ((c >> 6) & 0x3f));
      o += (char)(0x80 | (c & 0x3f));
    } else {
      o += (char)(0xf0 | (c >> 18));
      o += (char)(0x80 | ((c >> 12) & 0x3f));
      o += (char)(0x80 | ((c >> 6) & 0x3f));
      o += (char)(0x80 | (c & 0x3f));
    }
  }
  bool hex4(uint32_t& v) {
    if (i + 4 > s.size()) return fail("bad \\u escape");
    v = 0;
    for (int k = 0; k < 4; k++) {
      char c = s[i++];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= c - '0';
      else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
      else return fail("bad \\u escape");
    }
    return true;
  }
  bool string(std::string& o) {
    if (i >= s.size() || s[i] != '"') return fail("expected a string");
    i++;
    while (i < s.size()) {
      char c = s[i++];
      if (c == '"') return true;
      if (c != '\\') {
        o += c;
        continue;
      }
      if (i >= s.size()) break;
      char e = s[i++];
      switch (e) {
        case 'n': o += '\n'; break;
        case 't': o += '\t'; break;
        case 'r': o += '\r'; break;
        case 'b': o += '\b'; break;
        case 'f': o += '\f'; break;
        case 'u': {
          uint32_t v = 0;
          if (!hex4(v)) return false;
          if (v >= 0xd800 && v < 0xdc00 && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
            i += 2;
            uint32_t lo = 0;
            if (!hex4(lo)) return false;
            v = 0x10000 + ((v - 0xd800) << 10) + (lo - 0xdc00);
          }
          put_utf8(o, v);
          break;
        }
        default: o += e;  // \" \\ \/
      }
    }
    return fail("unterminated string");
  }
  bool value(Json& v) {
    if (++depth > 32) return fail("too deeply nested");
    ws();
    if (i >= s.size()) return fail("unexpected end");
    char c = s[i];
    bool ok;
    if (c == '{') {
      v.type = Json::Object;
      i++;
      ws();
      ok = true;
      if (i < s.size() && s[i] == '}') {
        i++;
      } else {
        for (;;) {
          ws();
          std::pair<std::string, Json> m;
          if (!string(m.first)) return false;
          ws();
          if (i >= s.size() || s[i] != ':') return fail("expected :");
          i++;
          if (!value(m.second)) return false;
          v.obj.push_back(std::move(m));
          ws();
          if (i < s.size() && s[i] == ',') {
            i++;
            continue;
          }
          if (i < s.size() && s[i] == '}') {
            i++;
            break;
          }
          return fail("expected , or }");
        }
      }
    } else if (c == '[') {
      v.type = Json::Array;
      i++;
      ws();
      ok = true;
      if (i < s.size() && s[i] == ']') {
        i++;
      } else {
        for (;;) {
          Json e;
          if (!value(e)) return false;
          v.arr.push_back(std::move(e));
          ws();
          if (i < s.size() && s[i] == ',') {
            i++;
            continue;
          }
          if (i < s.size() && s[i] == ']') {
            i++;
            break;
          }
          return fail("expected , or ]");
        }
      }
    } else if (c == '"') {
      v.type = Json::String;
      ok = string(v.str);
    } else if (!s.compare(i, 4, "true")) {
      v.type = Json::Bool;
      v.b = true;
      i += 4;
      ok = true;
    } else if (!s.compare(i, 5, "false")) {
      v.type = Json::Bool;
      i += 5;
      ok = true;
    } else if (!s.compare(i, 4, "null")) {
      i += 4;
      ok = true;
    } else if (c == '-' || isdigit((unsigned char)c)) {
      const char* start = s.c_str() + i;
      char* end;
      v.type = Json::Number;
      v.num = strtod(start, &end);
      i += end - start;
      ok = end != start;
      if (!ok) fail("bad number");
    } else {
      ok = fail("unexpected character");
    }
    depth--;
    return ok;
  }
};

}  // namespace

const Json* Json::get(const char* key) const {
  if (type != Object) return nullptr;
  for (auto& m : obj)
    if (m.first == key) return &m.second;
  return nullptr;
}

std::string Json::get_str(const char* key) const {
  const Json* v = get(key);
  return v && v->type == String ? v->str : std::string();
}

std::vector<std::string> Json::get_strs(const char* key) const {
  std::vector<std::string> out;
  const Json* v = get(key);
  if (v && v->type == Array)
    for (auto& e : v->arr)
      if (e.type == String) out.push_back(e.str);
  return out;
}

bool parse_json(const std::string& text, Json& out, std::string& err) {
  Parser p(text);
  out = Json();
  if (!p.value(out)) {
    err = "bad JSON: " + p.err;
    return false;
  }
  p.ws();
  if (p.i != text.size()) {
    err = "bad JSON: extra text at byte " + std::to_string(p.i);
    return false;
  }
  return true;
}

std::string json_top_string(const std::string& text, const char* key) {
  Json j;
  std::string err;
  if (!parse_json(text, j, err)) return std::string();
  return j.get_str(key);
}

// ================================================================== names
namespace {

bool name_part(const std::string& p) {
  if (p.empty() || p.size() > 128) return false;
  if (!isalnum((unsigned char)p[0]) || !isalnum((unsigned char)p.back())) return false;
  for (char c : p)
    if (!(islower((unsigned char)c) || isdigit((unsigned char)c) || c == '.' || c == '_' || c == '-'))
      return false;
  return true;
}

bool tag_ok(const std::string& t) {
  if (t.empty() || t.size() > 128 || !(isalnum((unsigned char)t[0]) || t[0] == '_')) return false;
  for (char c : t)
    if (!(isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-')) return false;
  return true;
}

}  // namespace

std::string Ref::name() const { return repo.compare(0, 8, "library/") == 0 ? repo.substr(8) : repo; }
std::string Ref::full() const { return name() + ":" + tag; }

bool parse_ref(const std::string& text, Ref& out, std::string& err) {
  std::string t = text;
  if (t.find('@') != std::string::npos) {
    err = "image digests (@sha256:...) are not supported; use a tag";
    return false;
  }
  for (const char* p : {"docker.io/", "index.docker.io/", "registry-1.docker.io/"})
    if (t.compare(0, strlen(p), p) == 0) t = t.substr(strlen(p));
  size_t slash = t.find('/');
  if (slash != std::string::npos) {
    std::string first = t.substr(0, slash);
    if (first.find('.') != std::string::npos || first.find(':') != std::string::npos || first == "localhost") {
      err = "only Docker Hub images are supported (not " + first + ")";
      return false;
    }
  }
  size_t colon = t.rfind(':');
  if (colon != std::string::npos && t.find('/', colon) == std::string::npos) {
    out.tag = t.substr(colon + 1);
    t = t.substr(0, colon);
  } else {
    out.tag = "latest";
  }
  for (char c : t)
    if (isupper((unsigned char)c)) {
      err = "invalid reference format: repository name must be lowercase";
      return false;
    }
  size_t parts = 0, pos = 0;
  while (pos <= t.size()) {
    size_t s = t.find('/', pos);
    if (s == std::string::npos) s = t.size();
    if (!name_part(t.substr(pos, s - pos))) {
      err = "invalid reference format: '" + text + "'";
      return false;
    }
    parts++;
    pos = s + 1;
  }
  if (parts > 2 || !tag_ok(out.tag)) {
    err = "invalid reference format: '" + text + "'";
    return false;
  }
  out.repo = parts == 1 ? "library/" + t : t;
  return true;
}

std::string dir_name(const Ref& r) {
  std::string n = r.full();
  for (auto& c : n)
    if (c == '/') c = '+';
  return n;
}

bool valid_digest(const std::string& d) {
  if (d.size() != 71 || d.compare(0, 7, "sha256:") != 0) return false;
  for (size_t i = 7; i < d.size(); i++)
    if (!isxdigit((unsigned char)d[i]) || isupper((unsigned char)d[i])) return false;
  return true;
}

// ================================================================== manifests
namespace {

bool read_descriptor(const Json& j, Descriptor& d, std::string& err) {
  d.media_type = j.get_str("mediaType");
  d.digest = j.get_str("digest");
  const Json* size = j.get("size");
  d.size = size && size->type == Json::Number && size->num >= 0 ? (uint64_t)size->num : 0;
  const Json* plat = j.get("platform");
  if (plat) {
    d.os = plat->get_str("os");
    d.arch = plat->get_str("architecture");
  }
  if (!valid_digest(d.digest)) {
    err = "bad digest in manifest";
    return false;
  }
  return true;
}

}  // namespace

bool parse_manifest(const std::string& text, Manifest& out, std::string& err) {
  Json j;
  if (!parse_json(text, j, err)) return false;
  out = Manifest();
  if (j.type != Json::Object) {
    err = "the manifest is not a JSON object";
    return false;
  }
  const Json* errors = j.get("errors");
  if (errors && errors->type == Json::Array && !errors->arr.empty()) {
    err = errors->arr[0].get_str("message");
    if (err.empty()) err = "registry error";
    return false;
  }
  const Json* list = j.get("manifests");
  if (list && list->type == Json::Array) {
    out.is_index = true;
    for (auto& e : list->arr) {
      Descriptor d;
      if (!read_descriptor(e, d, err)) return false;
      out.manifests.push_back(d);
    }
    return true;
  }
  const Json* cfg = j.get("config");
  const Json* layers = j.get("layers");
  if (!cfg || !layers || layers->type != Json::Array) {
    err = "unknown manifest format (schema 1 images are not supported)";
    return false;
  }
  if (!read_descriptor(*cfg, out.config, err)) return false;
  for (auto& e : layers->arr) {
    Descriptor d;
    if (!read_descriptor(e, d, err)) return false;
    out.layers.push_back(d);
  }
  return true;
}

bool pick_wasm(const Manifest& index, Descriptor& out, std::string& platforms) {
  platforms.clear();
  for (auto& d : index.manifests) {
    if (d.os == "wasi" || d.os == "wasip1" || d.os == "wasip2" || d.arch == "wasm" || d.arch == "wasm32") {
      out = d;
      return true;
    }
    if (d.os == "unknown" || d.os.empty()) continue;  // attestation manifests
    std::string p = d.os + "/" + d.arch;
    if (platforms.find(p) == std::string::npos) platforms += (platforms.empty() ? "" : ", ") + p;
  }
  return false;
}

bool parse_config(const std::string& text, ImageConfig& out, std::string& err) {
  Json j;
  if (!parse_json(text, j, err)) return false;
  out = ImageConfig();
  out.os = j.get_str("os");
  out.arch = j.get_str("architecture");
  const Json* c = j.get("config");
  if (c && c->type == Json::Object) {
    out.entrypoint = c->get_strs("Entrypoint");
    out.cmd = c->get_strs("Cmd");
    out.env = c->get_strs("Env");
    out.workdir = c->get_str("WorkingDir");
  }
  return true;
}

// ================================================================== tar
namespace {

uint64_t octal(const uint8_t* p, size_t n) {
  if (p[0] & 0x80) {  // GNU base-256 for big sizes
    uint64_t v = p[0] & 0x7f;
    for (size_t i = 1; i < n; i++) v = (v << 8) | p[i];
    return v;
  }
  uint64_t v = 0;
  for (size_t i = 0; i < n && p[i]; i++) {
    if (p[i] == ' ') continue;
    if (p[i] < '0' || p[i] > '7') break;
    v = v * 8 + (p[i] - '0');
  }
  return v;
}

std::string field(const uint8_t* p, size_t n) {
  size_t len = 0;
  while (len < n && p[len]) len++;
  return std::string((const char*)p, len);
}

std::string clean_name(std::string n) {
  while (n.compare(0, 2, "./") == 0) n = n.substr(2);
  while (!n.empty() && n[0] == '/') n = n.substr(1);
  return n;
}

}  // namespace

int parse_tar_header(const uint8_t b[512], TarEntry& out) {
  bool zero = true;
  for (int i = 0; i < 512; i++)
    if (b[i]) {
      zero = false;
      break;
    }
  if (zero) return 0;
  uint32_t sum = 0;
  for (int i = 0; i < 512; i++) sum += (i >= 148 && i < 156) ? ' ' : b[i];
  if (sum != (uint32_t)octal(b + 148, 8)) return -1;
  std::string name = field(b, 100);
  if (!memcmp(b + 257, "ustar", 5)) {
    std::string prefix = field(b + 345, 155);
    if (!prefix.empty()) name = prefix + "/" + name;
  }
  out.name = clean_name(name);
  out.size = octal(b + 124, 12);
  out.type = b[156] ? (char)b[156] : '0';
  return 1;
}

bool TarReader::feed(const uint8_t* d, size_t n) {
  while (n > 0 && !done_) {
    if (left_ > 0) {  // file data
      size_t take = left_ < n ? (size_t)left_ : n;
      if (in_long_name_) {
        long_name_.append((const char*)d, take);
      } else if (keep_ && on_data && !on_data(d, take)) {
        err_ = "could not write the file";
        return false;
      }
      left_ -= take;
      d += take;
      n -= take;
      if (left_ == 0) {
        if (keep_ && !in_long_name_ && on_end && !on_end()) {
          err_ = "could not write the file";
          return false;
        }
        keep_ = false;
      }
      continue;
    }
    if (pad_ > 0) {  // up to the next 512-byte block
      size_t take = pad_ < n ? (size_t)pad_ : n;
      pad_ -= take;
      d += take;
      n -= take;
      continue;
    }
    size_t take = 512 - header_fill_ < n ? 512 - header_fill_ : n;
    memcpy(header_ + header_fill_, d, take);
    header_fill_ += take;
    d += take;
    n -= take;
    if (header_fill_ < 512) break;
    header_fill_ = 0;
    TarEntry e;
    int r = parse_tar_header(header_, e);
    if (r == 0) {
      done_ = true;
      break;
    }
    if (r < 0) {
      err_ = "not a tar archive";
      return false;
    }
    bool was_long = in_long_name_;
    in_long_name_ = e.type == 'L';
    if (in_long_name_) long_name_.clear();
    if (was_long && !in_long_name_) {
      std::string ln = long_name_.c_str();  // stops at the NUL
      e.name = clean_name(ln);
    }
    left_ = (e.type == '0' || e.type == '7' || e.type == 'L' || e.type == 'x' || e.type == 'g') ? e.size : 0;
    pad_ = (512 - (left_ % 512)) % 512;
    keep_ = false;
    if ((e.type == '0' || e.type == '7') && on_file) keep_ = on_file(e.name, e.size);
    if (keep_ && left_ == 0 && on_end && !on_end()) {
      err_ = "could not write the file";
      return false;
    }
    if (left_ == 0) keep_ = false;
  }
  return true;
}

// ================================================================== wasm
bool WasmStripper::emit(const uint8_t* d, size_t n) {
  if (!n) return true;
  out_bytes_ += n;
  if (out && !out(d, n)) {
    err_ = "could not write the module";
    return false;
  }
  return true;
}

void WasmStripper::read_memory(const std::string& b, bool import) {
  size_t i = 0;
  auto leb = [&](uint64_t& v) -> bool {
    v = 0;
    for (int shift = 0; shift < 64 && i < b.size(); shift += 7) {
      uint8_t x = (uint8_t)b[i++];
      v |= (uint64_t)(x & 0x7f) << shift;
      if (!(x & 0x80)) return true;
    }
    return false;
  };
  auto limits = [&](uint64_t& initial) -> bool {
    if (i >= b.size()) return false;
    uint8_t flags = (uint8_t)b[i++];
    uint64_t max;
    if (!leb(initial)) return false;
    if ((flags & 1) && !leb(max)) return false;
    return true;
  };
  uint64_t count, initial;
  if (!leb(count)) return;
  for (uint64_t k = 0; k < count; k++) {
    if (!import) {
      if (limits(initial) && initial_pages_ < 0) initial_pages_ = (int64_t)initial;
      return;
    }
    uint64_t len;
    for (int s = 0; s < 2; s++) {  // module and field names
      if (!leb(len) || i + len > b.size()) return;
      i += len;
    }
    if (i >= b.size()) return;
    uint8_t kind = (uint8_t)b[i++];
    uint64_t tmp;
    if (kind == 0) {
      if (!leb(tmp)) return;
    } else if (kind == 1) {
      i++;  // element type
      if (!limits(tmp)) return;
    } else if (kind == 2) {
      if (!limits(initial)) return;
      if (initial_pages_ < 0) initial_pages_ = (int64_t)initial;
    } else if (kind == 3) {
      i += 2;
    } else if (kind == 4) {
      i++;
      if (!leb(tmp)) return;
    } else {
      return;
    }
  }
}

bool WasmStripper::feed(const uint8_t* d, size_t n) {
  in_ += n;
  while (n > 0) {
    if (state_ == 0) {
      size_t take = 8 - header_fill_ < n ? 8 - header_fill_ : n;
      memcpy(header_ + header_fill_, d, take);
      header_fill_ += take;
      d += take;
      n -= take;
      if (header_fill_ < 8) break;
      if (memcmp(header_, "\0asm", 4) != 0) {
        err_ = "not a WebAssembly module";
        return false;
      }
      if (header_[4] != 1 || header_[5] || header_[6] || header_[7]) {
        err_ = "this is a WebAssembly component (WASI preview 2); only modules (preview 1) can run";
        return false;
      }
      if (!emit(header_, 8)) return false;
      state_ = 1;
    } else if (state_ == 1) {
      id_ = *d++;
      n--;
      size_fill_ = 0;
      size_ = 0;
      state_ = 2;
    } else if (state_ == 2) {
      uint8_t x = *d++;
      n--;
      if (size_fill_ >= 5) {
        err_ = "broken WebAssembly module";
        return false;
      }
      size_bytes_[size_fill_] = x;
      size_ |= (uint64_t)(x & 0x7f) << (7 * size_fill_);
      size_fill_++;
      if (x & 0x80) continue;
      copy_ = id_ != 0;  // custom sections are left out
      if (copy_) {
        if (!emit(&id_, 1) || !emit(size_bytes_, size_fill_)) return false;
      }
      body_.clear();
      left_ = size_;
      state_ = left_ ? 3 : 1;
    } else {
      size_t take = left_ < n ? (size_t)left_ : n;
      if (copy_ && !emit(d, take)) return false;
      if ((id_ == 2 || id_ == 5) && body_.size() < 65536) body_.append((const char*)d, take);
      left_ -= take;
      d += take;
      n -= take;
      if (left_ == 0) {
        if (id_ == 2 || id_ == 5) read_memory(body_, id_ == 2);
        body_.clear();
        state_ = 1;
      }
    }
  }
  return true;
}

bool WasmStripper::finish() {
  if (state_ != 1) {
    if (err_.empty()) err_ = "the WebAssembly module is cut short";
    return false;
  }
  return true;
}

}  // namespace oci
