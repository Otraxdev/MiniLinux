// WebAssembly programs on the board: WAMR (lib/wamr, Bytecode Alliance, Apache-2.0 WITH
// LLVM-exception) with MiniLinux's own WASI (wasi.cpp). Runs in pyrun's task, so a program
// gets the same terminal or log, sandbox and stop request as a Python container.
#include "wasm.h"

#include <dirent.h>
#include <errno.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <string>

#include "oci.h"
#include "port/mlpy.h"
#include "pyrun.h"
#include "wasi.h"
#include "wasm_export.h"

namespace {

constexpr size_t kKeepFree = 48 * 1024;   // internal RAM left for Wi-Fi, SSH and the shell
constexpr size_t kBigBlock = 4096;        // blocks this big go to PSRAM when there is some
constexpr size_t kMaxModule = 4 * 1024 * 1024;
constexpr uint32_t kServiceUs = 10000;    // keep Wi-Fi/SSH going every 10 ms

bool g_psram = false;
volatile bool g_ctrl_c = false;
uint64_t g_last_service = 0;
uint8_t g_in[128];  // keys typed while the program runs, until it reads them
size_t g_in_head = 0, g_in_tail = 0;

// ---------------------------------------------------------------- memory for WAMR
void* wamr_malloc(unsigned int size) {
  if (g_psram && size >= kBigBlock) {
    void* p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) return p;
  }
  return heap_caps_malloc(size, MALLOC_CAP_8BIT);
}

void* wamr_realloc(void* ptr, unsigned int size) {
  if (g_psram && size >= kBigBlock) {
    void* p = heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) return p;
  }
  return heap_caps_realloc(ptr, size, MALLOC_CAP_8BIT);
}

void wamr_free(void* ptr) { heap_caps_free(ptr); }

// ---------------------------------------------------------------- terminal input
void in_put(uint8_t c) {
  size_t next = (g_in_head + 1) % sizeof(g_in);
  if (next != g_in_tail) {
    g_in[g_in_head] = c;
    g_in_head = next;
  }
}

int in_get() {
  if (g_in_tail == g_in_head) return -1;
  int c = g_in[g_in_tail];
  g_in_tail = (g_in_tail + 1) % sizeof(g_in);
  return c;
}

// Reads typed keys early, so Ctrl-C stops a program that never reads input.
void pump() {
  int c;
  while ((c = mlpy_host_poll_char()) >= 0) {
    if (c == 3) g_ctrl_c = true;
    else in_put((uint8_t)c);
  }
}

bool must_stop() { return g_ctrl_c || mlpy_host_gone(); }

void service() {
  g_last_service = esp_timer_get_time();
  pump();
  mlpy_host_service();
}

int wasi_errno(int e) {
  switch (e) {
    case ENOENT: return wasi::kNoent;
    case EEXIST: return wasi::kExist;
    case EISDIR: return wasi::kIsdir;
    case ENOTDIR: return wasi::kNotdir;
    case ENOTEMPTY: return wasi::kNotempty;
    case ENOSPC: return wasi::kNospc;
    case EBADF: return wasi::kBadf;
    case EINVAL: return wasi::kInval;
    default: return wasi::kIo;
  }
}

// ---------------------------------------------------------------- the board as a WASI host
class BoardHost : public wasi::Host {
 public:
  // "/data/x" in the container -> "/littlefs/var/lib/docker/containers/web/rootfs/data/x"
  std::string real(const std::string& p) {
    char buf[320];
    mlpy_host_path("/", p.c_str(), buf, sizeof(buf));
    return buf;
  }

  void write_out(int, const uint8_t* d, size_t n) override {
    // The terminal needs \r\n; send runs of bytes, not one at a time.
    size_t start = 0;
    for (size_t i = 0; i < n; i++) {
      if (d[i] == '\n' && prev_ != '\r') {
        if (i > start) mlpy_host_write((const char*)d + start, i - start);
        mlpy_host_write("\r", 1);
        start = i;
      }
      prev_ = d[i];
    }
    if (n > start) mlpy_host_write((const char*)d + start, n - start);
  }

  // A line at a time, with echo and Backspace, like a terminal in its normal mode.
  int read_in(uint8_t* buf, size_t n) override {
    if (!pending_.empty()) return take_pending(buf, n);
    if (!pyrun::attached()) return 0;  // background: no terminal, end of input
    std::string line;
    for (;;) {
      if (must_stop()) return -1;
      int c = in_get();
      if (c < 0) {
        service();
        c = in_get();
        if (c < 0) {
          vTaskDelay(pdMS_TO_TICKS(5));
          continue;
        }
      }
      if (c == 4) {  // Ctrl-D: end of input (or end of this line)
        if (line.empty()) return 0;
        break;
      }
      if (c == '\r' || c == '\n') {
        mlpy_host_write("\r\n", 2);
        line += '\n';
        break;
      }
      if (c == 127 || c == 8) {
        if (!line.empty()) {
          line.pop_back();
          mlpy_host_write("\b \b", 3);
        }
        continue;
      }
      if (c == 27 || c < 32) continue;  // escape sequences and other control keys
      line += (char)c;
      char ch = (char)c;
      mlpy_host_write(&ch, 1);
    }
    pending_ = line;
    return take_pending(buf, n);
  }

  bool stop_requested() override {
    service();
    return must_stop();
  }

  void sleep_ms(uint32_t ms) override {
    uint64_t end = esp_timer_get_time() + (uint64_t)ms * 1000;
    do {
      service();
      if (must_stop()) return;
      vTaskDelay(1);
    } while ((uint64_t)esp_timer_get_time() < end);
  }

  uint64_t realtime_ns() override {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    if (tv.tv_sec < 1600000000) return 0;
    return (uint64_t)tv.tv_sec * 1000000000ULL + (uint64_t)tv.tv_usec * 1000ULL;
  }
  uint64_t monotonic_ns() override { return (uint64_t)esp_timer_get_time() * 1000ULL; }
  void random(uint8_t* b, size_t n) override { esp_fill_random(b, n); }

  int open(const std::string& p, bool r, bool w, bool c, bool t, bool a) override {
    int fl = (r && w) ? O_RDWR : w ? O_WRONLY : O_RDONLY;
    if (c) fl |= O_CREAT;
    if (t) fl |= O_TRUNC;
    if (a) fl |= O_APPEND;
    int h = ::open(real(p).c_str(), fl, 0644);
    return h < 0 ? -wasi_errno(errno) : h;
  }
  int read(int h, uint8_t* b, size_t n) override {
    ssize_t r = ::read(h, b, n);
    return r < 0 ? -wasi_errno(errno) : (int)r;
  }
  int write(int h, const uint8_t* b, size_t n) override {
    ssize_t r = ::write(h, b, n);
    return r < 0 ? -wasi_errno(errno) : (int)r;
  }
  int64_t seek(int h, int64_t o, int whence) override {
    off_t r = lseek(h, (off_t)o, whence == 0 ? SEEK_SET : whence == 1 ? SEEK_CUR : SEEK_END);
    return r < 0 ? -wasi_errno(errno) : (int64_t)r;
  }
  int64_t size(int h) override {
    struct stat st;
    return fstat(h, &st) ? -1 : (int64_t)st.st_size;
  }
  void close(int h) override { ::close(h); }
  wasi::Stat stat(const std::string& p) override {
    wasi::Stat s;
    std::string r = real(p);
    if (r == "/littlefs" || r == "/littlefs/") {  // LittleFS can't stat its own root
      s.exists = s.dir = true;
      return s;
    }
    struct stat st;
    if (::stat(r.c_str(), &st) == 0) {
      s.exists = true;
      s.dir = S_ISDIR(st.st_mode);
      s.size = (uint64_t)st.st_size;
    }
    return s;
  }
  int mkdir(const std::string& p) override { return ::mkdir(real(p).c_str(), 0755) ? wasi_errno(errno) : 0; }
  int unlink(const std::string& p) override { return ::unlink(real(p).c_str()) ? wasi_errno(errno) : 0; }
  int rmdir(const std::string& p) override { return ::rmdir(real(p).c_str()) ? wasi_errno(errno) : 0; }
  int rename(const std::string& a, const std::string& b) override {
    return ::rename(real(a).c_str(), real(b).c_str()) ? wasi_errno(errno) : 0;
  }
  bool list(const std::string& d, std::vector<std::pair<std::string, bool>>& out) override {
    DIR* dir = opendir(real(d).c_str());
    if (!dir) return false;
    while (struct dirent* e = readdir(dir)) {
      if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
      out.push_back({e->d_name, e->d_type == DT_DIR});
    }
    closedir(dir);
    return true;
  }

 private:
  int take_pending(uint8_t* buf, size_t n) {
    size_t k = pending_.size() < n ? pending_.size() : n;
    memcpy(buf, pending_.data(), k);
    pending_.erase(0, k);
    return (int)k;
  }
  std::string pending_;
  uint8_t prev_ = 0;
};

void say(const String& s) { mlpy_host_write(s.c_str(), s.length()); }

}  // namespace

// Called by the interpreter every 10000 instructions (the patch in scripts/gen_wamr.py).
extern "C" int minilinux_wasm_poll(void) {
  if ((uint64_t)esp_timer_get_time() - g_last_service >= kServiceUs) service();
  return must_stop() ? 1 : 0;
}

bool wasm_board_has_psram() { return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0; }

size_t wasm_memory_available() {
  if (wasm_board_has_psram()) return heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
  size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  return largest > kKeepFree ? largest - kKeepFree : 0;
}

int wasm_run_job(const String& path, int argc, char** argv, const std::vector<String>& env) {
  g_psram = wasm_board_has_psram();
  g_ctrl_c = false;
  g_in_head = g_in_tail = 0;
  g_last_service = esp_timer_get_time();

  // The whole module goes into memory: WAMR reads it in place.
  char real_path[320];
  snprintf(real_path, sizeof(real_path), "/littlefs%s", path.c_str());
  struct stat st;
  if (stat(real_path, &st) != 0 || st.st_size <= 8) {
    say("docker: the container's WebAssembly program is missing: " + path + "\r\n");
    return 125;
  }
  if ((size_t)st.st_size > kMaxModule) {
    say("docker: the WebAssembly program is too big for this board\r\n");
    return 125;
  }
  size_t size = (size_t)st.st_size;
  uint8_t* module = (uint8_t*)wamr_malloc(size);
  if (!module) {
    say("docker: not enough memory to load the program (" + String((unsigned)(size / 1024)) + " KB)\r\n");
    return 125;
  }
  int fd = ::open(real_path, O_RDONLY);
  size_t got = 0;
  while (fd >= 0 && got < size) {
    ssize_t r = ::read(fd, module + got, size - got);
    if (r <= 0) break;
    got += (size_t)r;
  }
  if (fd >= 0) ::close(fd);
  if (got != size) {
    wamr_free(module);
    say("docker: could not read the program\r\n");
    return 125;
  }

  // Will its memory fit? Say so clearly instead of WAMR's "allocate memory failed".
  oci::WasmStripper scan;
  scan.feed(module, size);
  int64_t pages = scan.initial_pages();
  size_t need = pages > 0 ? (size_t)pages * 65536 : 0;
  size_t have = wasm_memory_available();
  if (need + 32 * 1024 > have) {
    wamr_free(module);
    say("docker: this program needs " + String((unsigned)(need / 1024)) +
        " KB of memory at start; this board has " + String((unsigned)(have / 1024)) +
        " KB free for WebAssembly.\r\n");
    if (!g_psram)
      say("Programs built for small memory (64-128 KB) run here; an ESP32-S3 with PSRAM runs\r\n"
          "most Docker Hub WebAssembly images. See: help docker\r\n");
    return 125;
  }

  RuntimeInitArgs init;
  memset(&init, 0, sizeof(init));
  init.mem_alloc_type = Alloc_With_Allocator;
  init.mem_alloc_option.allocator.malloc_func = (void*)wamr_malloc;
  init.mem_alloc_option.allocator.realloc_func = (void*)wamr_realloc;
  init.mem_alloc_option.allocator.free_func = (void*)wamr_free;
  if (!wasm_runtime_full_init(&init)) {
    wamr_free(module);
    say("docker: could not start the WebAssembly engine (out of memory?)\r\n");
    return 125;
  }
  wasi::register_natives();

  wasi::Options opt;
  for (int i = 0; i < argc; i++) opt.args.push_back(argv[i]);
  for (auto& e : env) opt.env.push_back(e.c_str());
  opt.stack_size = g_psram ? 64 * 1024 : 16 * 1024;
  BoardHost host;
  std::string err;
  int status = wasi::run(host, module, (uint32_t)size, opt, &err);
  if (status < 0) {
    say(String("docker: ") + err.c_str() + "\r\n");
    status = 125;
  }
  wasm_runtime_destroy();
  wamr_free(module);
  return status;
}
