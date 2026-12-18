#pragma once
// WASI preview 1 ("wasi_snapshot_preview1") for WAMR: the system calls a WebAssembly
// program uses for output, input, files, network sockets, the clock, random numbers and exit.
// Several programs can run at once, each in its own task with its own Host.
// No board code: the board (wasm.cpp) and the PC test (scripts/docker_test/wasi_test.cpp)
// each give a Host, which sees only paths inside the container ("/data/x.txt").
#include <stddef.h>
#include <stdint.h>

#include <string>
#include <utility>
#include <vector>

namespace wasi {

// WASI errno values used here
enum : uint16_t {
  kSuccess = 0, kAgain = 6, kBadf = 8, kExist = 20, kFault = 21, kInval = 28, kIo = 29, kIsdir = 31,
  kMfile = 33, kNoent = 44, kNospc = 51, kNosys = 52, kNotdir = 54, kNotempty = 55,
  kNotsup = 58, kSpipe = 70, kNotcapable = 76,
};

struct Stat {
  bool exists = false;
  bool dir = false;
  uint64_t size = 0;
};

class Host {
 public:
  virtual ~Host() {}
  virtual void write_out(int fd, const uint8_t* data, size_t n) = 0;  // fd 1 or 2
  // Waits for input: >0 bytes read, 0 at end of input, -1 when the program must stop.
  virtual int read_in(uint8_t* buf, size_t n) = 0;
  virtual bool stop_requested() = 0;
  virtual void sleep_ms(uint32_t ms) = 0;  // may return early when the program must stop
  virtual uint64_t realtime_ns() = 0;      // 0 if the clock isn't set
  virtual uint64_t monotonic_ns() = 0;
  virtual void random(uint8_t* buf, size_t n) = 0;

  // Files. Paths are absolute and clean, inside the container. Errors are WASI errno values.
  virtual int open(const std::string& path, bool read, bool write, bool create, bool truncate,
                   bool append) = 0;                      // handle >= 0, or -errno
  virtual int read(int h, uint8_t* buf, size_t n) = 0;    // bytes, or -errno
  virtual int write(int h, const uint8_t* buf, size_t n) = 0;
  virtual int64_t seek(int h, int64_t offset, int whence) = 0;  // new position, or -errno
  virtual int64_t size(int h) = 0;
  virtual void close(int h) = 0;
  virtual Stat stat(const std::string& path) = 0;
  virtual int mkdir(const std::string& path) = 0;  // 0 or errno
  virtual int unlink(const std::string& path) = 0;
  virtual int rmdir(const std::string& path) = 0;
  virtual int rename(const std::string& from, const std::string& to) = 0;
  // (name, is folder) for each entry; false if it is not a folder.
  virtual bool list(const std::string& dir, std::vector<std::pair<std::string, bool>>& out) = 0;

  // Network: TCP sockets the host opened for the program (Options::listeners) and the
  // connections accepted on them. Nothing here waits: -kAgain when it would.
  virtual int sock_accept(int /*h*/) { return -kNotsup; }  // new handle, or -errno
  virtual int sock_recv(int /*h*/, uint8_t* /*buf*/, size_t /*n*/) { return -kNotsup; }  // 0 = closed
  virtual int sock_send(int /*h*/, const uint8_t* /*buf*/, size_t /*n*/) { return -kNotsup; }
  // Waits up to ms until h can be read (or accepted on) / written: 1 ready, 0 not yet, -errno.
  virtual int sock_wait(int /*h*/, bool /*write*/, uint32_t /*ms*/) { return -kNotsup; }
  virtual int sock_shutdown(int /*h*/, bool /*read*/, bool /*write*/) { return -kNotsup; }
  virtual void sock_close(int /*h*/) {}
};


struct Options {
  std::vector<std::string> args;  // args[0] = program name
  std::vector<std::string> env;   // KEY=VALUE
  uint32_t stack_size = 16 * 1024;  // WebAssembly operand/call stack
  // Listening sockets (host handles) the program gets as file descriptors 4, 5, ...
  // (3 is "/"). LISTEN_FDS and LISTEN_FDS_FIRST_FD in its environment say so.
  std::vector<int> listeners;
};

// First file descriptor of Options::listeners.
constexpr int kFirstListener = 4;

// Registers the WASI functions with WAMR. Call once after wasm_runtime_full_init().
bool register_natives();

// Loads and runs a module that is in memory (it must stay there until this returns).
// Returns the exit status (proc_exit's code, 0 when _start returns, 130 when stopped,
// 1 after a trap) or -1 with *err when it could not start (bad module, not enough memory).
int run(Host& host, uint8_t* module, uint32_t size, const Options& opt, std::string* err);

}  // namespace wasi
