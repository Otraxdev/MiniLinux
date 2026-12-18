// WebAssembly containers on the board: WAMR (lib/wamr, Bytecode Alliance, Apache-2.0 WITH
// LLVM-exception) with MiniLinux's own WASI (wasi.cpp). Each program runs in a FreeRTOS
// task of its own, so several run at once, beside the Python container.
#include "wasm.h"

#include <dirent.h>
#include <errno.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <fcntl.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <string>

#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "oci.h"
#include "pysocket.h"
#include "wasi.h"
#include "wasm_export.h"

namespace {

constexpr size_t kKeepFree = 48 * 1024;   // internal RAM left for Wi-Fi, SSH and the shell
constexpr size_t kBigBlock = 4096;        // blocks this big go to PSRAM when there is some
constexpr size_t kMaxModule = 4 * 1024 * 1024;
constexpr uint32_t kServiceUs = 10000;    // keep Wi-Fi/SSH going every 10 ms
constexpr size_t kTaskStack = 20 * 1024;  // the interpreter's own frames live in its heap
constexpr size_t kMaxLog = 16 * 1024;     // a log is rotated to <log>.old past this
constexpr uint32_t kLogFlushMs = 1000;

bool g_psram = false;
SemaphoreHandle_t g_lock = nullptr;
bool g_runtime_ready = false;

// One running program.
struct Run {
  pyrun::Job job;
  Context* ctx = nullptr;          // its terminal; nullptr in the background
  TaskHandle_t task = nullptr;     // set by the task itself when it starts
  TaskHandle_t waiter = nullptr;   // attached: the shell's task, woken at the end
  uint8_t* module = nullptr;
  size_t module_size = 0;
  std::vector<int> listeners;      // docker -p sockets, opened before the start
  volatile bool stop = false;      // docker stop
  volatile bool ctrl_c = false;
  volatile bool done = false;
  int status = 0;
  uint32_t started = 0;
  File log;
  size_t log_size = 0;
  uint32_t log_flushed = 0;
  uint8_t in[128];                 // keys typed while it runs, until it reads them
  size_t in_head = 0, in_tail = 0;
  uint64_t last_service = 0;
  uint8_t prev = 0;                // last byte written (for \n -> \r\n)
};
Run* g_runs[wasmrun::kMaxRunning] = {};
std::map<String, int> g_last;      // exit status of each container's last run

struct Lock {
  Lock() { xSemaphoreTake(g_lock, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(g_lock); }
};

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

// WAMR is started once and stays: programs come and go.
bool ensure_runtime(String* err) {
  if (!g_lock) g_lock = xSemaphoreCreateMutex();  // first call: from the shell's task
  Lock lock;
  if (g_runtime_ready) return true;
  g_psram = wasm_board_has_psram();
  RuntimeInitArgs init;
  memset(&init, 0, sizeof(init));
  init.mem_alloc_type = Alloc_With_Allocator;
  init.mem_alloc_option.allocator.malloc_func = (void*)wamr_malloc;
  init.mem_alloc_option.allocator.realloc_func = (void*)wamr_realloc;
  init.mem_alloc_option.allocator.free_func = (void*)wamr_free;
  if (!wasm_runtime_full_init(&init)) {
    *err = "could not start the WebAssembly engine (out of memory?)";
    return false;
  }
  wasi::register_natives();
  g_runtime_ready = true;
  return true;
}

// The run of the calling task (the interpreter's poll hook has no other way to know):
// per-task storage, set by the task when it starts.
__thread Run* t_run = nullptr;
Run* current() { return t_run; }

Run* find(const String& owner) {
  for (Run* r : g_runs)
    if (r && !r->done && r->job.owner == owner) return r;
  return nullptr;
}

// ---------------------------------------------------------------- output, log, terminal
void log_write(Run* r, const char* s, size_t n) {
  if (!r->log) return;
  if (r->log_size + n > kMaxLog) {  // keep the newest output: rotate to <log>.old
    r->log.close();
    const char* err = nullptr;
    String old = r->job.log_path + ".old";
    vfs::remove_file(old, &err);
    vfs::rename(r->job.log_path, old, &err);
    r->log = vfs::open(r->job.log_path, "w");
    r->log_size = 0;
    if (!r->log) return;
  }
  r->log_size += r->log.write((const uint8_t*)s, n);
}

void out(Run* r, const char* s, size_t n) {
  if (r->ctx) r->ctx->out.write((const uint8_t*)s, n);
  log_write(r, s, n);
}

void say(Run* r, const String& s) { out(r, s.c_str(), s.length()); }

void in_put(Run* r, uint8_t c) {
  size_t next = (r->in_head + 1) % sizeof(r->in);
  if (next != r->in_tail) {
    r->in[r->in_head] = c;
    r->in_head = next;
  }
}

int in_get(Run* r) {
  if (r->in_tail == r->in_head) return -1;
  int c = r->in[r->in_tail];
  r->in_tail = (r->in_tail + 1) % sizeof(r->in);
  return c;
}

bool must_stop(Run* r) {
  return r->stop || r->ctrl_c || (r->ctx && !r->ctx->term.connected());
}

// Keeps the board going while the program runs: the terminal's keys (Ctrl-C) and SSH when
// attached (the shell's task is waiting), a moment for the other tasks in the background.
void service(Run* r) {
  r->last_service = esp_timer_get_time();
  if (r->ctx) {
    Tty& t = r->ctx->term;
    while (t.available() > 0) {
      int c = t.read();
      if (c == 3) r->ctrl_c = true;
      else if (c >= 0) in_put(r, (uint8_t)c);
    }
    term::background();
  } else {
    vTaskDelay(1);
  }
  if (r->log && millis() - r->log_flushed >= kLogFlushMs) {  // so docker logs sees new lines
    r->log.flush();
    r->log_flushed = millis();
  }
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
    case EAGAIN: return wasi::kAgain;
    case EMFILE: case ENFILE: return wasi::kMfile;
    case ECONNABORTED: return 13;
    case ECONNREFUSED: return 14;
    case ECONNRESET: return 15;
    case ENOTCONN: return 53;
    case EPIPE: return 64;
    case ETIMEDOUT: return 73;
    default: return wasi::kIo;
  }
}

// ---------------------------------------------------------------- the board as a WASI host
class BoardHost : public wasi::Host {
 public:
  explicit BoardHost(Run* r) : r_(r) {
    for (int fd : r->listeners) socks_.push_back(fd);
  }
  ~BoardHost() {
    for (int fd : socks_) {
      ::close(fd);
      pysock::release();
    }
  }

  // "/data/x" in the container -> "/littlefs/var/lib/docker/containers/web/rootfs/data/x"
  std::string real(const std::string& p) {
    String q = pyrun::sandbox_path(r_->job.sandbox, String(p.c_str()));
    return std::string("/littlefs") + (q == "/" ? "" : q.c_str());
  }

  void write_out(int, const uint8_t* d, size_t n) override {
    // The terminal needs \r\n; send runs of bytes, not one at a time.
    size_t start = 0;
    for (size_t i = 0; i < n; i++) {
      if (d[i] == '\n' && r_->prev != '\r') {
        if (i > start) out(r_, (const char*)d + start, i - start);
        if (r_->ctx) r_->ctx->out.write((const uint8_t*)"\r", 1);  // the log keeps plain \n
        start = i;
      }
      r_->prev = d[i];
    }
    if (n > start) out(r_, (const char*)d + start, n - start);
  }

  // A line at a time, with echo and Backspace, like a terminal in its normal mode.
  int read_in(uint8_t* buf, size_t n) override {
    if (!pending_.empty()) return take_pending(buf, n);
    if (!r_->ctx) return 0;  // background: no terminal, end of input
    Tty& o = r_->ctx->out;
    std::string line;
    for (;;) {
      if (must_stop(r_)) return -1;
      int c = in_get(r_);
      if (c < 0) {
        service(r_);
        c = in_get(r_);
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
        o.print("\r\n");
        line += '\n';
        break;
      }
      if (c == 127 || c == 8) {
        if (!line.empty()) {
          line.pop_back();
          o.print("\b \b");
        }
        continue;
      }
      if (c == 27 || c < 32) continue;  // escape sequences and other control keys
      line += (char)c;
      o.write((uint8_t)c);
    }
    log_write(r_, line.data(), line.size());  // what was typed, as a terminal log shows it
    pending_ = line;
    return take_pending(buf, n);
  }

  bool stop_requested() override {
    service(r_);
    return must_stop(r_);
  }

  void sleep_ms(uint32_t ms) override {
    uint64_t end = esp_timer_get_time() + (uint64_t)ms * 1000;
    do {
      service(r_);
      if (must_stop(r_)) return;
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

  // ---- network: lwIP sockets, all non-blocking (wasi.cpp does the waiting)
  int sock_accept(int h) override {
    struct sockaddr_in a;
    socklen_t len = sizeof(a);
    int c = accept(h, (struct sockaddr*)&a, &len);
    if (c < 0) return -wasi_errno(errno == EWOULDBLOCK ? EAGAIN : errno);
    if (!pysock::reserve()) {
      ::close(c);  // too many sockets open on the board: this visitor is dropped
      return -wasi::kMfile;
    }
    int fl = fcntl(c, F_GETFL, 0);
    fcntl(c, F_SETFL, fl | O_NONBLOCK);
    socks_.push_back(c);
    return c;
  }
  int sock_recv(int h, uint8_t* b, size_t n) override {
    int r = recv(h, b, n, 0);
    return r >= 0 ? r : -wasi_errno(errno == EWOULDBLOCK ? EAGAIN : errno);
  }
  int sock_send(int h, const uint8_t* b, size_t n) override {
    int r = send(h, b, n, 0);
    return r >= 0 ? r : -wasi_errno(errno == EWOULDBLOCK ? EAGAIN : errno);
  }
  int sock_wait(int h, bool w, uint32_t ms) override {
    fd_set rd, wr, ex;
    FD_ZERO(&rd);
    FD_ZERO(&wr);
    FD_ZERO(&ex);
    FD_SET(h, w ? &wr : &rd);
    FD_SET(h, &ex);
    struct timeval tv = {(time_t)(ms / 1000), (suseconds_t)((ms % 1000) * 1000)};
    int r = select(h + 1, &rd, &wr, &ex, &tv);
    if (r < 0) return -wasi_errno(errno);
    if (r == 0 && ms) service(r_);  // waited a while: keep the board going
    return r > 0 ? 1 : 0;
  }
  int sock_shutdown(int h, bool rd, bool wr) override {
    return shutdown(h, rd && wr ? SHUT_RDWR : rd ? SHUT_RD : SHUT_WR) ? -wasi_errno(errno) : 0;
  }
  void sock_close(int h) override {
    auto it = std::find(socks_.begin(), socks_.end(), h);
    if (it == socks_.end()) return;
    socks_.erase(it);
    ::close(h);
    pysock::release();
  }

 private:
  int take_pending(uint8_t* buf, size_t n) {
    size_t k = pending_.size() < n ? pending_.size() : n;
    memcpy(buf, pending_.data(), k);
    pending_.erase(0, k);
    return (int)k;
  }
  Run* r_;
  std::vector<int> socks_;  // every socket the program has: closed at the end
  std::string pending_;
};

// ---------------------------------------------------------------- starting and ending
// Opens a listening socket on the board's port for docker -p.
int listen_on(uint16_t port, String* err) {
  if (!pysock::reserve()) {
    *err = "too many network sockets open on the board (8 for all containers)";
    return -1;
  }
  int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0) {
    pysock::release();
    *err = "could not open a network socket";
    return -1;
  }
  int on = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(fd, (struct sockaddr*)&a, sizeof(a)) != 0 || listen(fd, 4) != 0) {
    *err = "port " + String(port) + " is already in use on the board";
    ::close(fd);
    pysock::release();
    return -1;
  }
  int fl = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, fl | O_NONBLOCK);
  return fd;
}

void free_run(Run* r) {
  for (int fd : r->listeners) {  // only if the task never started (it owns them after)
    ::close(fd);
    pysock::release();
  }
  heap_caps_free(r->module);
  delete r;
}

// Gets everything ready in the shell's task, so errors are reported before it starts:
// the module in memory, its memory need, the published ports, a free slot.
Run* prepare(const pyrun::Job& job, Context* ctx, String* err) {
  if (!ensure_runtime(err)) return nullptr;
  {
    Lock lock;
    int n = 0;
    for (Run* r : g_runs)
      if (r) n++;
    if (n >= wasmrun::kMaxRunning) {
      *err = "already " + String(n) + " WebAssembly containers running (the most at once)";
      return nullptr;
    }
    if (find(job.owner)) {
      *err = "container " + job.owner + " is already running";
      return nullptr;
    }
  }
  String real = "/littlefs" + job.wasm;
  struct stat st;
  if (stat(real.c_str(), &st) != 0 || st.st_size <= 8) {
    *err = "the container's WebAssembly program is missing: " + job.wasm;
    return nullptr;
  }
  if ((size_t)st.st_size > kMaxModule) {
    *err = "the WebAssembly program is too big for this board";
    return nullptr;
  }
  Run* r = new Run();
  r->job = job;
  r->ctx = ctx;
  r->module_size = (size_t)st.st_size;
  r->module = (uint8_t*)wamr_malloc(r->module_size);
  if (!r->module) {
    *err = "not enough memory to load the program (" + String((unsigned)(r->module_size / 1024)) + " KB)";
    free_run(r);
    return nullptr;
  }
  int fd = ::open(real.c_str(), O_RDONLY);
  size_t got = 0;
  while (fd >= 0 && got < r->module_size) {
    ssize_t n = ::read(fd, r->module + got, r->module_size - got);
    if (n <= 0) break;
    got += (size_t)n;
  }
  if (fd >= 0) ::close(fd);
  if (got != r->module_size) {
    *err = "could not read the program";
    free_run(r);
    return nullptr;
  }
  // Will its memory fit? Say so clearly instead of WAMR's "allocate memory failed".
  oci::WasmStripper scan;
  scan.feed(r->module, r->module_size);
  int64_t pages = scan.initial_pages();
  size_t need = pages > 0 ? (size_t)pages * 65536 : 0;
  size_t have = wasm_memory_available();
  if (need + 32 * 1024 > have) {
    *err = "this program needs " + String((unsigned)(need / 1024)) + " KB of memory at start; " +
           String((unsigned)(have / 1024)) + " KB is free for WebAssembly now";
    if (!g_psram) *err += " (an ESP32-S3 with PSRAM has room for big programs)";
    else *err += " (stop another container?)";
    free_run(r);
    return nullptr;
  }
  for (auto& p : job.ports) {
    int lfd = listen_on(p.host, err);
    if (lfd < 0) {
      free_run(r);
      return nullptr;
    }
    r->listeners.push_back(lfd);
  }
  if (job.log_path.length()) {
    r->log = vfs::open(job.log_path, "a");
    if (r->log) r->log_size = r->log.size();
    r->log_flushed = millis();
  }
  r->started = millis();
  r->last_service = esp_timer_get_time();
  return r;
}

void run_task(void* arg) {
  Run* r = static_cast<Run*>(arg);
  r->task = xTaskGetCurrentTaskHandle();
  t_run = r;
  int status;
  {
    wasi::Options opt;
    for (auto& a : r->job.args) opt.args.push_back(a.c_str());
    for (auto& e : r->job.env) opt.env.push_back(e.c_str());
    opt.stack_size = g_psram ? 64 * 1024 : 16 * 1024;
    opt.listeners = r->listeners;
    r->listeners.clear();  // the host owns them now
    BoardHost host(r);
    std::string err;
    status = wasi::run(host, r->module, (uint32_t)r->module_size, opt, &err);
    if (status < 0) {
      say(r, String("docker: ") + err.c_str() + "\r\n");
      status = 125;
    }
  }  // the host closes the program's sockets here
  if (r->stop && !r->ctx) status = 137;  // stopped by docker stop, as Docker reports it
  heap_caps_free(r->module);
  r->module = nullptr;
  if (r->log) r->log.close();
  r->status = status;
  {
    Lock lock;
    g_last[r->job.owner] = status;
    r->done = true;
    if (!r->waiter) {  // background: nobody waits, so it ends itself
      for (Run*& slot : g_runs)
        if (slot == r) slot = nullptr;
      delete r;
      r = nullptr;
    }
  }
  t_run = nullptr;
  if (r) xTaskNotifyGive(r->waiter);  // attached: the shell's task cleans up
  vTaskDelete(nullptr);
}

bool launch(Run* r, String* err) {
  {
    Lock lock;
    bool placed = false;
    for (Run*& slot : g_runs)
      if (!slot) {
        slot = r;
        placed = true;
        break;
      }
    if (!placed) {
      *err = "too many WebAssembly containers running";
      return false;
    }
  }
  // Same priority as the shell: they share the CPU.
  if (xTaskCreatePinnedToCore(run_task, "wasm", kTaskStack, r, uxTaskPriorityGet(nullptr), nullptr,
                              xPortGetCoreID()) != pdPASS) {
    Lock lock;
    for (Run*& slot : g_runs)
      if (slot == r) slot = nullptr;
    *err = "not enough free memory to start";
    return false;
  }
  return true;
}

}  // namespace

// Called by the interpreter every 10000 instructions (the patch in scripts/gen_wamr.py).
extern "C" int minilinux_wasm_poll(void) {
  Run* r = current();
  if (!r) return 0;
  if ((uint64_t)esp_timer_get_time() - r->last_service >= kServiceUs) service(r);
  return must_stop(r) ? 1 : 0;
}

namespace wasmrun {

int run_attached(Context& ctx, const pyrun::Job& job, String* err) {
  {
    if (g_lock) {
      Lock lock;
      for (Run* r : g_runs)
        if (r && r->ctx) {
          *err = "another container is attached to a terminal; try again when it ends";
          return -1;
        }
    }
    if (pyrun::busy() && !pyrun::background_running()) {
      *err = "Python is running attached in another session; try again when it ends";
      return -1;
    }
  }
  Run* r = prepare(job, &ctx, err);
  if (!r) return -1;
  r->waiter = xTaskGetCurrentTaskHandle();
  if (!launch(r, err)) {
    free_run(r);
    return -1;
  }
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);  // the shell waits; the program keeps SSH going
  int status = r->status;
  {
    Lock lock;
    for (Run*& slot : g_runs)
      if (slot == r) slot = nullptr;
  }
  delete r;
  return status;
}

bool start_background(const pyrun::Job& job, String* err) {
  Run* r = prepare(job, nullptr, err);
  if (!r) return false;
  if (!launch(r, err)) {
    free_run(r);
    return false;
  }
  return true;
}

bool running(const String& owner) {
  if (!g_lock) return false;
  Lock lock;
  return find(owner) != nullptr;
}

bool attached(const String& owner) {
  if (!g_lock) return false;
  Lock lock;
  Run* r = find(owner);
  return r && r->ctx;
}

uint32_t started_ms(const String& owner) {
  if (!g_lock) return 0;
  Lock lock;
  Run* r = find(owner);
  return r ? r->started : 0;
}

int running_count() {
  if (!g_lock) return 0;
  Lock lock;
  int n = 0;
  for (Run* r : g_runs)
    if (r && !r->done) n++;
  return n;
}

int last_status(const String& owner) {
  if (!g_lock) return -1;
  Lock lock;
  auto it = g_last.find(owner);
  return it == g_last.end() ? -1 : it->second;
}

bool stop(const String& owner, uint32_t timeout_ms) {
  if (!g_lock) return true;
  {
    Lock lock;
    Run* r = find(owner);
    if (!r) return true;
    r->stop = true;
  }
  uint32_t start = millis();
  while (running(owner) && millis() - start < timeout_ms) {
    term::background();
    delay(10);
  }
  return !running(owner);
}

}  // namespace wasmrun

bool wasm_board_has_psram() { return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0; }

size_t wasm_memory_available() {
  if (wasm_board_has_psram()) return heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
  size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  return largest > kKeepFree ? largest - kKeepFree : 0;
}
