#pragma once
// Reading what Docker Hub sends (OCI / Docker image format), with no board code, so
// scripts/test_docker.py can test it on a PC with real Docker Hub data:
//   image names, manifests and image indexes, image configs, tar archives, and .wasm files.
#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace oci {

// ------------------------------------------------------------------ JSON
// A small JSON reader: enough for manifests and configs (a few KB).
struct Json {
  enum Type { Null, Bool, Number, String, Array, Object } type = Null;
  bool b = false;
  double num = 0;
  std::string str;
  std::vector<Json> arr;
  std::vector<std::pair<std::string, Json>> obj;

  const Json* get(const char* key) const;  // object member, or nullptr
  // The member's string, or "" if missing / not a string.
  std::string get_str(const char* key) const;
  // A list of strings (["a","b"]); empty if missing. null counts as empty.
  std::vector<std::string> get_strs(const char* key) const;
};
bool parse_json(const std::string& text, Json& out, std::string& err);
// First "key":"value" string found at the top level of a JSON object (used for the
// login token, which can be large).
std::string json_top_string(const std::string& text, const char* key);

// ------------------------------------------------------------------ names
// "nginx" -> repo library/nginx, tag latest. "wasmedge/example-wasi:1.0",
// "docker.io/library/nginx:1.27". Only Docker Hub (no other registries) and no @digest.
struct Ref {
  std::string repo;  // library/nginx
  std::string tag;   // latest
  std::string name() const;  // how docker shows it: nginx, wasmedge/example-wasi
  std::string full() const;  // name():tag
};
bool parse_ref(const std::string& text, Ref& out, std::string& err);
// A folder name for the image: '/' becomes '+' ("wasmedge+example-wasi:latest").
std::string dir_name(const Ref& r);
bool valid_digest(const std::string& d);  // sha256:<64 hex>

// ------------------------------------------------------------------ manifests
struct Descriptor {
  std::string media_type, digest;
  uint64_t size = 0;
  std::string os, arch;  // index entries only
};

struct Manifest {
  bool is_index = false;               // a list of per-platform manifests
  std::vector<Descriptor> manifests;   // index: the platforms
  Descriptor config;                   // manifest: the image config
  std::vector<Descriptor> layers;      // manifest: the file layers (tar or tar+gzip)
};
bool parse_manifest(const std::string& text, Manifest& out, std::string& err);

// Picks the WebAssembly entry of an index (os wasi / wasip1 / wasip2, or arch wasm / wasm32).
// Returns false and lists the platforms the image does have ("linux/amd64, linux/arm64").
bool pick_wasm(const Manifest& index, Descriptor& out, std::string& platforms);

struct ImageConfig {
  std::string os, arch;
  std::vector<std::string> entrypoint, cmd, env;
  std::string workdir;
};
bool parse_config(const std::string& text, ImageConfig& out, std::string& err);

// The Accept header for manifests (index and single-platform, OCI and Docker).
extern const char kManifestAccept[];

// ------------------------------------------------------------------ tar
struct TarEntry {
  std::string name;  // without a leading "./" or "/"
  uint64_t size = 0;
  char type = '0';   // '0' file, '5' folder, 'L' long name follows, ...
};
// One 512-byte header: 1 = entry, 0 = end of archive (zero block), -1 = not a tar header.
int parse_tar_header(const uint8_t block[512], TarEntry& out);

// Reads a tar stream piece by piece. on_file(name, size) is called for each regular file
// and returns whether to keep it; kept files' bytes go to on_data, then on_end.
class TarReader {
 public:
  std::function<bool(const std::string& name, uint64_t size)> on_file;
  std::function<bool(const uint8_t* data, size_t n)> on_data;  // false = stop with an error
  std::function<bool()> on_end;
  bool feed(const uint8_t* data, size_t n);  // false on a broken archive or a refused write
  bool finished() const { return done_; }
  const std::string& error() const { return err_; }

 private:
  uint8_t header_[512];
  size_t header_fill_ = 0;
  uint64_t left_ = 0, pad_ = 0;
  bool keep_ = false, in_long_name_ = false, done_ = false;
  std::string long_name_, err_;
};

// ------------------------------------------------------------------ wasm
// Copies a .wasm module piece by piece, leaving out custom sections (debug info, names),
// which are often 95% of the file. Also reads how much memory the module needs.
class WasmStripper {
 public:
  std::function<bool(const uint8_t* data, size_t n)> out;  // false = stop
  bool feed(const uint8_t* data, size_t n);
  bool finish();  // false if the module was cut short
  const std::string& error() const { return err_; }
  uint64_t bytes_in() const { return in_; }
  uint64_t bytes_out() const { return out_bytes_; }
  // Memory the module asks for at start, in 64 KB pages (from its memory section or
  // memory import); -1 if it has none.
  int64_t initial_pages() const { return initial_pages_; }

 private:
  bool emit(const uint8_t* d, size_t n);
  void read_memory(const std::string& body, bool import);
  int state_ = 0;  // 0 header, 1 section id, 2 size, 3 body
  uint8_t header_[8];
  size_t header_fill_ = 0;
  uint8_t id_ = 0;
  uint8_t size_bytes_[5];
  size_t size_fill_ = 0;
  uint64_t size_ = 0, left_ = 0;
  bool copy_ = false;
  std::string body_;  // memory / import section, kept to read the memory size
  uint64_t in_ = 0, out_bytes_ = 0;
  int64_t initial_pages_ = -1;
  std::string err_;
};

}  // namespace oci
