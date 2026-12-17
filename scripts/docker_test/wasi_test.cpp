// Runs a WebAssembly program on a PC with the same engine (lib/wamr) and WASI code
// (src/pkg/packages/wasi.cpp) as the board. Built and run by scripts/test_docker.py.
//   wasi_test ROOT MODULE.wasm [ARGS...]   ROOT = folder the program sees as "/"
// Environment for the program: the WASI_ENV variable, "K=V;K2=V2".
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fstream>
#include <sstream>

#include "../../src/pkg/packages/wasi.h"
#include "wasm_export.h"

extern "C" int minilinux_wasm_poll(void) { return 0; }

class PcHost : public wasi::Host {
 public:
  explicit PcHost(std::string root) : root_(std::move(root)) {}
  std::string real(const std::string& p) { return root_ + (p == "/" ? "" : p); }
  static int err() {
    switch (errno) {
      case ENOENT: return -wasi::kNoent;
      case EEXIST: return -wasi::kExist;
      case EISDIR: return -wasi::kIsdir;
      case ENOTDIR: return -wasi::kNotdir;
      case ENOTEMPTY: return -wasi::kNotempty;
      default: return -wasi::kIo;
    }
  }
  void write_out(int fd, const uint8_t* d, size_t n) override { fwrite(d, 1, n, fd == 2 ? stderr : stdout); }
  int read_in(uint8_t* buf, size_t n) override { return (int)::read(0, buf, n); }
  bool stop_requested() override { return false; }
  void sleep_ms(uint32_t ms) override { usleep(ms * 1000); }
  uint64_t realtime_ns() override { return now(CLOCK_REALTIME); }
  uint64_t monotonic_ns() override { return now(CLOCK_MONOTONIC); }
  void random(uint8_t* b, size_t n) override { (void)!getrandom(b, n, 0); }
  int open(const std::string& p, bool r, bool w, bool c, bool t, bool a) override {
    int fl = (r && w) ? O_RDWR : w ? O_WRONLY : O_RDONLY;
    if (c) fl |= O_CREAT;
    if (t) fl |= O_TRUNC;
    if (a) fl |= O_APPEND;
    int h = ::open(real(p).c_str(), fl, 0644);
    return h < 0 ? err() : h;
  }
  int read(int h, uint8_t* b, size_t n) override {
    ssize_t r = ::read(h, b, n);
    return r < 0 ? err() : (int)r;
  }
  int write(int h, const uint8_t* b, size_t n) override {
    ssize_t r = ::write(h, b, n);
    return r < 0 ? err() : (int)r;
  }
  int64_t seek(int h, int64_t o, int w) override {
    off_t r = lseek(h, o, w == 0 ? SEEK_SET : w == 1 ? SEEK_CUR : SEEK_END);
    return r < 0 ? err() : r;
  }
  int64_t size(int h) override {
    struct stat st;
    return fstat(h, &st) ? -1 : st.st_size;
  }
  void close(int h) override { ::close(h); }
  wasi::Stat stat(const std::string& p) override {
    struct stat st;
    wasi::Stat s;
    if (::stat(real(p).c_str(), &st) == 0) {
      s.exists = true;
      s.dir = S_ISDIR(st.st_mode);
      s.size = st.st_size;
    }
    return s;
  }
  int mkdir(const std::string& p) override { return ::mkdir(real(p).c_str(), 0755) ? -err() : 0; }
  int unlink(const std::string& p) override { return ::unlink(real(p).c_str()) ? -err() : 0; }
  int rmdir(const std::string& p) override { return ::rmdir(real(p).c_str()) ? -err() : 0; }
  int rename(const std::string& a, const std::string& b) override {
    return ::rename(real(a).c_str(), real(b).c_str()) ? -err() : 0;
  }
  bool list(const std::string& d, std::vector<std::pair<std::string, bool>>& out) override {
    DIR* dir = opendir(real(d).c_str());
    if (!dir) return false;
    while (dirent* e = readdir(dir)) {
      if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
      out.push_back({e->d_name, e->d_type == DT_DIR});
    }
    closedir(dir);
    return true;
  }

 private:
  static uint64_t now(clockid_t c) {
    timespec t;
    clock_gettime(c, &t);
    return (uint64_t)t.tv_sec * 1000000000ULL + t.tv_nsec;
  }
  std::string root_;
};

int main(int argc, char** argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: wasi_test ROOT MODULE.wasm [ARGS...]\n");
    return 2;
  }
  std::ifstream f(argv[2], std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  std::string bytes = ss.str();
  std::vector<uint8_t> module(bytes.begin(), bytes.end());

  RuntimeInitArgs init;
  memset(&init, 0, sizeof(init));
  init.mem_alloc_type = Alloc_With_System_Allocator;
  if (!wasm_runtime_full_init(&init) || !wasi::register_natives()) {
    fprintf(stderr, "init failed\n");
    return 2;
  }
  wasi::Options opt;
  std::string m = argv[2];
  opt.args.push_back(m.substr(m.rfind('/') + 1));
  for (int i = 3; i < argc; i++) opt.args.push_back(argv[i]);
  if (const char* e = getenv("WASI_ENV")) {
    std::string s = e;
    size_t pos = 0;
    while (pos < s.size()) {
      size_t semi = s.find(';', pos);
      if (semi == std::string::npos) semi = s.size();
      opt.env.push_back(s.substr(pos, semi - pos));
      pos = semi + 1;
    }
  }
  PcHost host(argv[1]);
  std::string err;
  int status = wasi::run(host, module.data(), (uint32_t)module.size(), opt, &err);
  fflush(stdout);
  if (status < 0) fprintf(stderr, "error: %s\n", err.c_str());
  wasm_runtime_destroy();
  return status < 0 ? 125 : status;
}
