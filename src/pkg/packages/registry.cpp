#include "registry.h"

#include <mbedtls/sha256.h>

#include <memory>
#include <string>

#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "dockerfile.h"
#include "gunzip.h"
#include "http.h"

namespace registry {
namespace {

const char kAuth[] = "https://auth.docker.io/token?service=registry.docker.io&scope=repository:";
const char kRegistry[] = "https://registry-1.docker.io/v2/";
const char kAgent[] = "minilinux-docker/1.0";
constexpr size_t kMaxJson = 64 * 1024;
constexpr size_t kMaxOtherFile = 256 * 1024;  // files besides .wasm ones larger than this are left out
// A layer this big in an image that says it is for Linux is a Linux image: not downloaded.
constexpr uint64_t kMaxUnlabelledLayers = 8ULL * 1024 * 1024;

// Collects a small response (JSON) in memory.
class TextSink : public Print {
 public:
  explicit TextSink(size_t limit) : limit_(limit) {}
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* d, size_t n) override {
    if (text.size() + n > limit_) return 0;  // too big: http::get stops with sink_full
    text.append((const char*)d, n);
    return n;
  }
  std::string text;

 private:
  size_t limit_;
};

String S(const std::string& s) { return String(s.c_str()); }

bool is_wasm_platform(const std::string& os, const std::string& arch) {
  return os == "wasi" || os == "wasip1" || os == "wasip2" || arch == "wasm" || arch == "wasm32";
}

String linux_refusal(const oci::Ref& ref, const std::string& platforms) {
  return "docker: " + S(ref.full()) + " is a Linux image (" + S(platforms) +
         ").\r\nAn ESP32 can't run Linux programs: it has no Linux kernel, a different processor\r\n"
         "and about 1000 times less memory. MiniLinux runs WebAssembly images from Docker Hub\r\n"
         "(platform wasi/wasm), for example: docker run secondstate/rust-example-hello";
}

bool ends_with(const std::string& s, const char* suffix) {
  size_t n = strlen(suffix);
  return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

void make_dirs(const String& path) {
  const char* err;
  for (int i = 1; i <= (int)path.length(); i++)
    if (i == (int)path.length() || path[i] == '/') {
      String cur = path.substring(0, i);
      if (!vfs::exists(cur)) vfs::make_dir(cur, &err);
    }
}

class Client {
 public:
  Client(Context& ctx, const oci::Ref& ref) : ctx_(ctx), ref_(ref) {}

  bool login(String* err) {
    TextSink sink(kMaxJson);
    String url = String(kAuth) + S(ref_.repo) + ":pull";
    http::Result r = http::get(ctx_, url, sink, nullptr, kAgent, true);
    if (r.code != 200) {
      *err = "docker: could not reach Docker Hub (" + (r.code > 0 ? "HTTP " + String(r.code) : r.error) + ")";
      return false;
    }
    token_ = oci::json_top_string(sink.text, "token");
    if (token_.empty()) {
      *err = "docker: Docker Hub sent no login token";
      return false;
    }
    return true;
  }

  // GET kRegistry + repo + path with the token. code: HTTP status (or <= 0).
  bool get_json(const String& path, const char* accept, std::string& out, int& code, String* err) {
    TextSink sink(kMaxJson);
    http::Headers h = {{"Authorization", "Bearer " + S(token_)}};
    if (accept) h.push_back({"Accept", accept});
    http::Result r = http::get(ctx_, String(kRegistry) + S(ref_.repo) + path, sink, nullptr, kAgent, true, &h);
    code = r.code;
    if (r.sink_full) {
      *err = "docker: the registry's answer is too big for the board";
      return false;
    }
    if (r.code <= 0) {
      *err = "docker: download failed: " + r.error;
      return false;
    }
    out.swap(sink.text);
    return true;
  }

  bool get_blob(const String& digest, Print& sink, http::Progress progress, http::Result& r) {
    http::Headers h = {{"Authorization", "Bearer " + S(token_)}};
    r = http::get(ctx_, String(kRegistry) + S(ref_.repo) + "/blobs/" + digest, sink, progress, kAgent,
                  true, &h);
    return r.code == 200 && !r.sink_full;
  }

 private:
  Context& ctx_;
  const oci::Ref& ref_;
  std::string token_;
};

// Takes a layer as it downloads: checks its sha256, unpacks it and writes its files.
class LayerSink : public Print {
 public:
  LayerSink(const String& rootfs, size_t space, bool gz) : rootfs_(rootfs), space_(space) {
    mbedtls_sha256_init(&sha_);
    mbedtls_sha256_starts(&sha_, 0);
    if (gz) {
      gz_.reset(new oci::Gunzip());
      gz_->out = [this](const uint8_t* d, size_t n) { return tar_.feed(d, n); };
    }
    tar_.on_file = [this](const std::string& name, uint64_t size) { return open_file(name, size); };
    tar_.on_data = [this](const uint8_t* d, size_t n) { return strip_ ? strip_->feed(d, n) : put(d, n); };
    tar_.on_end = [this]() { return close_file(); };
  }
  ~LayerSink() {
    mbedtls_sha256_free(&sha_);
    if (file_) file_.close();
  }

  bool ready() const { return !gz_ || gz_->ready(); }

  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* d, size_t n) override {
    if (failed_) return 0;
    mbedtls_sha256_update(&sha_, d, n);
    bool ok = gz_ ? gz_->feed(d, n) : tar_.feed(d, n);
    if (!ok || why_.length()) {
      failed_ = true;
      return 0;
    }
    return n;
  }

  // After the download: whether it was whole and matches its digest.
  bool check(const std::string& digest, String* err) {
    if (failed_) {
      *err = error();
      return false;
    }
    if (gz_ && !gz_->finished()) {
      *err = "the layer was cut short";
      return false;
    }
    uint8_t sum[32];
    mbedtls_sha256_finish(&sha_, sum);
    char hex[72] = "sha256:";
    for (int i = 0; i < 32; i++) snprintf(hex + 7 + i * 2, 3, "%02x", sum[i]);
    if (digest != hex) {
      *err = "the layer's checksum does not match: the download was damaged";
      return false;
    }
    return true;
  }

  String error() const {
    if (why_.length()) return why_;
    if (gz_ && gz_->error().size()) return "unpacking failed: " + S(gz_->error());
    if (tar_.error().size()) return "unpacking failed: " + S(tar_.error());
    return "unpacking failed";
  }

  size_t written = 0;
  size_t skipped = 0;  // files left out (too big)
  struct Wasm {
    String path;
    int64_t pages;
  };
  std::vector<Wasm> wasm;

 private:
  bool open_file(const std::string& name, uint64_t size) {
    std::string path = dockerfile::join_path("/", name);  // never above the image's "/"
    std::string base = path.substr(path.rfind('/') + 1);
    if (path == "/" || base.compare(0, 4, ".wh.") == 0) return false;  // whiteouts: nothing to delete here
    bool is_wasm = ends_with(path, ".wasm");
    if (!is_wasm && size > kMaxOtherFile) {
      skipped++;
      return false;
    }
    String real = rootfs_ + S(path);
    make_dirs(real.substring(0, real.lastIndexOf('/')));
    file_ = vfs::open(real, "w");
    if (!file_) {
      why_ = "could not write " + S(path) + " (filesystem full?)";
      return false;  // TarReader skips it; write() then fails below
    }
    current_ = S(path);
    if (is_wasm) {
      strip_.reset(new oci::WasmStripper());
      strip_->out = [this](const uint8_t* d, size_t n) { return put(d, n); };
    }
    return true;
  }

  bool put(const uint8_t* d, size_t n) {
    if (written + n > space_) {
      why_ = "not enough space on the board for the image";
      return false;
    }
    if (file_.write(d, n) != n) {
      why_ = "could not write " + current_ + " (filesystem full?)";
      return false;
    }
    written += n;
    return true;
  }

  bool close_file() {
    file_.close();
    if (!strip_) return true;
    bool ok = strip_->finish();
    if (!ok) why_ = current_ + ": " + S(strip_->error());
    else wasm.push_back({current_, strip_->initial_pages()});
    strip_.reset();
    return ok;
  }

  String rootfs_;
  size_t space_;
  mbedtls_sha256_context sha_;
  std::unique_ptr<oci::Gunzip> gz_;
  oci::TarReader tar_;
  std::unique_ptr<oci::WasmStripper> strip_;
  File file_;
  String current_, why_;
  bool failed_ = false;
};

String sha256_of(const std::string& text) {
  uint8_t sum[32];
  mbedtls_sha256((const unsigned char*)text.data(), text.size(), sum, 0);
  char hex[72] = "sha256:";
  for (int i = 0; i < 32; i++) snprintf(hex + 7 + i * 2, 3, "%02x", sum[i]);
  return hex;
}

String short_id(const std::string& digest) {
  return digest.size() >= 19 ? S(digest.substr(7, 12)) : S(digest);
}

String g_progress_id;
uint32_t g_progress_ms = 0;
void progress(Context& ctx, size_t received, int total) {
  if (millis() - g_progress_ms < 500 && (total < 0 || (int)received < total)) return;
  g_progress_ms = millis();
  if (total > 0)
    ctx.out.printf("\r%s: Downloading %u/%u kB   ", g_progress_id.c_str(), (unsigned)(received / 1000),
                   (unsigned)(total / 1000));
  else
    ctx.out.printf("\r%s: Downloading %u kB   ", g_progress_id.c_str(), (unsigned)(received / 1000));
}

}  // namespace

bool pull(Context& ctx, const oci::Ref& ref, const String& rootfs, size_t space, Pulled& out,
          String* err) {
  Tty& o = ctx.out;
  out = Pulled();
  o.printf("%s: Pulling from %s\r\n", ref.tag.c_str(), ref.repo.c_str());
  Client hub(ctx, ref);
  if (!hub.login(err)) return false;

  // The manifest: one platform, or an index of platforms to pick the WebAssembly one from.
  std::string text, perr;
  int code = 0;
  if (!hub.get_json("/manifests/" + S(ref.tag), oci::kManifestAccept, text, code, err)) return false;
  if (code == 401 || code == 404) {
    *err = code == 404 ? "docker: manifest for " + S(ref.full()) + " not found: no such tag"
                       : "docker: pull access denied for " + S(ref.name()) +
                             ": the repository does not exist or needs a login (not supported)";
    return false;
  }
  if (code != 200) {
    *err = "docker: Docker Hub answered HTTP " + String(code);
    return false;
  }
  oci::Manifest m;
  if (!oci::parse_manifest(text, m, perr)) {
    *err = "docker: bad manifest: " + S(perr);
    return false;
  }
  out.digest = sha256_of(text);  // a manifest's digest is the sha256 of its text
  if (m.is_index) {
    oci::Descriptor pick;
    std::string platforms;
    if (!oci::pick_wasm(m, pick, platforms)) {
      *err = linux_refusal(ref, platforms.empty() ? "no WebAssembly platform" : platforms);
      return false;
    }
    if (!oci::valid_digest(pick.digest)) {
      *err = "docker: bad manifest digest";
      return false;
    }
    if (!hub.get_json("/manifests/" + S(pick.digest), oci::kManifestAccept, text, code, err)) return false;
    if (code != 200 || !oci::parse_manifest(text, m, perr) || m.is_index) {
      *err = "docker: could not read the WebAssembly manifest (HTTP " + String(code) + ")";
      return false;
    }
  }

  // The image config: platform, command, variables.
  if (!oci::valid_digest(m.config.digest)) {
    *err = "docker: bad image config digest";
    return false;
  }
  TextSink cfg_sink(kMaxJson);
  http::Result r;
  if (!hub.get_blob(S(m.config.digest), cfg_sink, nullptr, r)) {
    *err = "docker: could not download the image config (" +
           (r.code > 0 ? "HTTP " + String(r.code) : r.error) + ")";
    return false;
  }
  oci::ImageConfig cfg;
  if (!oci::parse_config(cfg_sink.text, cfg, perr)) {
    *err = "docker: bad image config: " + S(perr);
    return false;
  }
  out.config_id = short_id(m.config.digest);
  bool labelled_wasm = is_wasm_platform(cfg.os, cfg.arch);
  uint64_t total = 0;
  for (auto& l : m.layers) total += l.size;
  // Some WebAssembly images say linux/amd64 (built with Docker's defaults): small ones are
  // downloaded and looked into. Big ones are real Linux images.
  if (!labelled_wasm && total > kMaxUnlabelledLayers) {
    *err = linux_refusal(ref, cfg.os + "/" + cfg.arch);
    return false;
  }

  size_t wasm_files = 0;
  for (auto& l : m.layers) {
    bool gz = ends_with(l.media_type, "gzip");
    if (!gz && !ends_with(l.media_type, ".tar") && !ends_with(l.media_type, "tar")) {
      *err = "docker: layer type " + S(l.media_type) + " is not supported (only tar and tar+gzip)";
      return false;
    }
    if (!oci::valid_digest(l.digest)) {
      *err = "docker: bad layer digest";
      return false;
    }
    g_progress_id = short_id(l.digest);
    g_progress_ms = 0;
    LayerSink sink(rootfs, space - out.bytes, gz);
    if (!sink.ready()) {
      *err = "docker: not enough memory to unpack the layer (needs about 45 KB)";
      return false;
    }
    if (!hub.get_blob(S(l.digest), sink, progress, r)) {
      o.print("\r\n");
      if (r.sink_full) *err = "docker: " + sink.error();
      else *err = "docker: download failed (" + (r.code > 0 ? "HTTP " + String(r.code) : r.error) + ")";
      return false;
    }
    String why;
    if (!sink.check(l.digest, &why)) {
      o.print("\r\n");
      *err = "docker: " + why;
      return false;
    }
    out.bytes += sink.written;
    wasm_files += sink.wasm.size();
    for (auto& w : sink.wasm) out.wasm.push_back({w.path, w.pages});
    o.printf("\r%s: Pull complete (%u kB downloaded, %u kB kept)        \r\n", g_progress_id.c_str(),
             (unsigned)(l.size / 1000), (unsigned)(sink.written / 1000));
    if (sink.skipped)
      o.printf("  %u file(s) over %u KB left out\r\n", (unsigned)sink.skipped, (unsigned)(kMaxOtherFile / 1024));
    for (auto& w : sink.wasm) {
      o.printf("  %s: WebAssembly", w.path.c_str());
      if (w.pages > 0) o.printf(", needs %u KB of memory", (unsigned)(w.pages * 64));
      o.print("\r\n");
    }
  }

  if (!wasm_files) {
    *err = labelled_wasm ? String("docker: the image has no .wasm program")
                         : linux_refusal(ref, cfg.os + "/" + cfg.arch);
    return false;
  }
  for (auto& s : cfg.entrypoint) out.entrypoint.push_back(S(s));
  for (auto& s : cfg.cmd) out.cmd.push_back(S(s));
  for (auto& s : cfg.env) out.env.push_back(S(s));
  out.workdir = cfg.workdir.empty() ? String("/") : S(cfg.workdir);
  return true;
}

}  // namespace registry
