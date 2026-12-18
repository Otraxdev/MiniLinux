#include "wasi.h"

#include <string.h>

#include <mutex>

#include "dockerfile.h"
#include "wasm_export.h"

namespace wasi {
namespace {

constexpr int kMaxFds = 16;
constexpr int kPreopen = 3;  // fd 3 is the container's "/"
constexpr uint64_t kAllRights = 0x1fffffffULL;
constexpr uint64_t kRightRead = 1ULL << 1, kRightWrite = 1ULL << 6;

enum FdKind { kFree, kStdio, kFile, kDir, kSocket, kListener };
struct Fd {
  FdKind kind = kFree;
  int handle = -1;
  std::string path;
  bool append = false;
  bool nonblock = false;  // sockets: fail with kAgain instead of waiting
};

// One running program. Several can run at once (each in its own task): the natives find
// theirs through the module instance's custom data.
struct Process {
  Host* host = nullptr;
  const Options* opt = nullptr;
  std::vector<std::string> env;  // opt->env plus LISTEN_FDS...
  Fd fds[kMaxFds];
  int exit_code = 0;
  bool exited = false;
  bool stopped = false;
};

wasm_module_inst_t inst_of(wasm_exec_env_t env) { return wasm_runtime_get_module_inst(env); }
Process* P(wasm_exec_env_t env) { return (Process*)wasm_runtime_get_custom_data(inst_of(env)); }

// Pointer into the program's memory, or nullptr (an exception is then set: it traps).
uint8_t* mem(wasm_exec_env_t env, uint32_t off, uint64_t len) {
  wasm_module_inst_t inst = inst_of(env);
  if (!wasm_runtime_validate_app_addr(inst, off, len)) return nullptr;
  return (uint8_t*)wasm_runtime_addr_app_to_native(inst, off);
}

void put16(uint8_t* p, uint16_t v) { memcpy(p, &v, 2); }
void put32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
void put64(uint8_t* p, uint64_t v) { memcpy(p, &v, 8); }
uint32_t get32(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}
uint64_t get64(const uint8_t* p) {
  uint64_t v;
  memcpy(&v, p, 8);
  return v;
}

// Raw native arguments: each in a 64-bit slot; the result goes in slot 0.
#define ARG32(i) ((uint32_t)args[i])
#define ARG64(i) ((uint64_t)args[i])
#define RET(v)                         \
  do {                                 \
    *(uint32_t*)args = (uint32_t)(v); \
    return;                            \
  } while (0)

Fd* fd_get(wasm_exec_env_t env, uint32_t fd) {
  Process* p = P(env);
  if (fd >= kMaxFds || p->fds[fd].kind == kFree) return nullptr;
  return &p->fds[fd];
}

int fd_new(wasm_exec_env_t env) {
  Process* p = P(env);
  for (int i = kPreopen + 1; i < kMaxFds; i++)
    if (p->fds[i].kind == kFree) return i;
  return -1;
}

// The program must end (Ctrl-C, docker stop): sets the exception that unwinds it.
void terminate(wasm_exec_env_t env) {
  P(env)->stopped = true;
  wasm_runtime_set_exception(inst_of(env), "terminated");
}

// A path given with a folder fd -> clean absolute path in the container, or "" if bad.
bool resolve(wasm_exec_env_t env, uint32_t dirfd, uint32_t ptr, uint32_t len, std::string& out,
             uint16_t& err) {
  Fd* d = fd_get(env, dirfd);
  if (!d) {
    err = kBadf;
    return false;
  }
  if (d->kind != kDir) {
    err = kNotdir;
    return false;
  }
  uint8_t* p = mem(env, ptr, len);
  if (!p) {
    err = kFault;
    return false;
  }
  std::string rel((const char*)p, len);
  if (rel.find('\0') != std::string::npos) {
    err = kInval;
    return false;
  }
  // join_path keeps ".." from going above "/": the program can't leave its container.
  out = dockerfile::join_path(d->path, rel);
  return true;
}

// ------------------------------------------------------------------ args, environment
void collect(const std::vector<std::string>& list, uint32_t& count, uint32_t& bytes) {
  count = (uint32_t)list.size();
  bytes = 0;
  for (auto& s : list) bytes += (uint32_t)s.size() + 1;
}

void write_list(wasm_exec_env_t env, uint64_t* args, const std::vector<std::string>& list) {
  uint32_t count, bytes;
  collect(list, count, bytes);
  uint8_t* ptrs = mem(env, ARG32(0), (uint64_t)count * 4);
  uint8_t* buf = mem(env, ARG32(1), bytes);
  if (!ptrs || !buf) RET(kFault);
  uint32_t off = ARG32(1);
  for (uint32_t i = 0; i < count; i++) {
    put32(ptrs + i * 4, off);
    memcpy(buf, list[i].c_str(), list[i].size() + 1);
    buf += list[i].size() + 1;
    off += (uint32_t)list[i].size() + 1;
  }
  RET(kSuccess);
}

void sizes(wasm_exec_env_t env, uint64_t* args, const std::vector<std::string>& list) {
  uint32_t count, bytes;
  collect(list, count, bytes);
  uint8_t* a = mem(env, ARG32(0), 4);
  uint8_t* b = mem(env, ARG32(1), 4);
  if (!a || !b) RET(kFault);
  put32(a, count);
  put32(b, bytes);
  RET(kSuccess);
}

void args_get(wasm_exec_env_t env, uint64_t* args) { write_list(env, args, P(env)->opt->args); }
void args_sizes_get(wasm_exec_env_t env, uint64_t* args) { sizes(env, args, P(env)->opt->args); }
void environ_get(wasm_exec_env_t env, uint64_t* args) { write_list(env, args, P(env)->env); }
void environ_sizes_get(wasm_exec_env_t env, uint64_t* args) { sizes(env, args, P(env)->env); }

// ------------------------------------------------------------------ sockets
// Waits for a socket to be ready, keeping Ctrl-C / docker stop working. false = stop.
bool sock_wait(wasm_exec_env_t env, int h, bool write) {
  Process* p = P(env);
  for (;;) {
    if (p->host->stop_requested()) {
      terminate(env);
      return false;
    }
    int r = p->host->sock_wait(h, write, 20);
    if (r != 0) return true;  // ready, or an error the next call reports
  }
}

// recv / send on a socket, waiting unless it is non-blocking. Returns bytes or -errno.
int sock_io(wasm_exec_env_t env, Fd* f, uint8_t* p, uint32_t len, bool write) {
  Host* h = P(env)->host;
  for (;;) {
    int r = write ? h->sock_send(f->handle, p, len) : h->sock_recv(f->handle, p, len);
    if (r != -kAgain || f->nonblock) return r;
    if (!sock_wait(env, f->handle, write)) return -kIo;
  }
}

// ------------------------------------------------------------------ fds
void fd_write(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(env, ARG32(0));
  uint32_t iovs = ARG32(1), n = ARG32(2);
  uint8_t* out = mem(env, ARG32(3), 4);
  uint8_t* vec = mem(env, iovs, (uint64_t)n * 8);
  if (!out || !vec) RET(kFault);
  if (!f) RET(kBadf);
  if (f->kind == kDir) RET(kIsdir);
  uint32_t total = 0;
  for (uint32_t i = 0; i < n; i++) {
    uint32_t ptr = get32(vec + i * 8), len = get32(vec + i * 8 + 4);
    uint8_t* p = mem(env, ptr, len);
    if (!p) RET(kFault);
    if (f->kind == kStdio) {
      if (ARG32(0) == 0) RET(kBadf);
      P(env)->host->write_out(ARG32(0), p, len);
      total += len;
    } else if (f->kind == kSocket) {
      int w = sock_io(env, f, p, len, true);
      if (w < 0) {
        if (total) break;
        RET(-w);
      }
      total += w;
      if ((uint32_t)w < len) break;
    } else if (f->kind == kListener) {
      RET(kNotsup);
    } else {
      if (f->append) P(env)->host->seek(f->handle, 0, 2);
      int w = P(env)->host->write(f->handle, p, len);
      if (w < 0) RET(-w);
      total += w;
      if ((uint32_t)w < len) break;
    }
  }
  put32(out, total);
  RET(kSuccess);
}

void fd_read(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(env, ARG32(0));
  uint32_t iovs = ARG32(1), n = ARG32(2);
  uint8_t* out = mem(env, ARG32(3), 4);
  uint8_t* vec = mem(env, iovs, (uint64_t)n * 8);
  if (!out || !vec) RET(kFault);
  if (!f) RET(kBadf);
  if (f->kind == kDir) RET(kIsdir);
  uint32_t total = 0;
  for (uint32_t i = 0; i < n; i++) {
    uint32_t ptr = get32(vec + i * 8), len = get32(vec + i * 8 + 4);
    uint8_t* p = mem(env, ptr, len);
    if (!p) RET(kFault);
    if (!len) continue;
    int r;
    if (f->kind == kStdio) {
      if (ARG32(0) != 0) RET(kBadf);
      r = P(env)->host->read_in(p, len);
      if (r < 0) {  // Ctrl-C / docker stop while waiting for input
        terminate(env);
        RET(kIo);
      }
    } else if (f->kind == kSocket) {
      r = sock_io(env, f, p, len, false);
      if (r < 0) {
        if (total) break;
        RET(-r);
      }
      total += r;
      break;  // a socket: return what has arrived
    } else if (f->kind == kListener) {
      RET(kNotsup);
    } else {
      r = P(env)->host->read(f->handle, p, len);
      if (r < 0) RET(-r);
    }
    total += r;
    if ((uint32_t)r < len || f->kind == kStdio) break;  // the terminal: return what there is
  }
  put32(out, total);
  RET(kSuccess);
}

void fd_seek(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(env, ARG32(0));
  int64_t off = (int64_t)ARG64(1);
  uint32_t whence = ARG32(2);
  uint8_t* out = mem(env, ARG32(3), 8);
  if (!out) RET(kFault);
  if (!f) RET(kBadf);
  if (f->kind != kFile) RET(f->kind == kDir ? kIsdir : kSpipe);
  if (whence > 2) RET(kInval);
  int64_t pos = P(env)->host->seek(f->handle, off, (int)whence);
  if (pos < 0) RET(-pos);
  put64(out, (uint64_t)pos);
  RET(kSuccess);
}

void fd_tell(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(env, ARG32(0));
  uint8_t* out = mem(env, ARG32(1), 8);
  if (!out) RET(kFault);
  if (!f) RET(kBadf);
  if (f->kind != kFile) RET(kSpipe);
  int64_t pos = P(env)->host->seek(f->handle, 0, 1);
  if (pos < 0) RET(-pos);
  put64(out, (uint64_t)pos);
  RET(kSuccess);
}

void fd_close(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(env, ARG32(0));
  if (!f) RET(kBadf);
  if (f->kind == kFile) P(env)->host->close(f->handle);
  if (f->kind == kSocket || f->kind == kListener) P(env)->host->sock_close(f->handle);
  *f = Fd();
  RET(kSuccess);
}

void fd_fdstat_get(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(env, ARG32(0));
  uint8_t* out = mem(env, ARG32(1), 24);
  if (!out) RET(kFault);
  if (!f) RET(kBadf);
  memset(out, 0, 24);
  bool sock = f->kind == kSocket || f->kind == kListener;
  // character device, folder, socket (stream), file
  out[0] = f->kind == kStdio ? 2 : f->kind == kDir ? 3 : sock ? 6 : 4;
  put16(out + 2, (f->append ? 1 : 0) | (f->nonblock ? 4 : 0));
  put64(out + 8, kAllRights);
  put64(out + 16, kAllRights);
  RET(kSuccess);
}

void fd_ok(wasm_exec_env_t env, uint64_t* args) {  // fd_sync, fd_datasync, fd_advise, ...
  RET(fd_get(env, ARG32(0)) ? kSuccess : kBadf);
}

void fd_fdstat_set_flags(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(env, ARG32(0));
  if (!f) RET(kBadf);
  uint32_t flags = ARG32(1);
  f->nonblock = flags & 4;
  if (f->kind == kFile) f->append = flags & 1;
  RET(kSuccess);
}

void write_filestat(uint8_t* out, const Stat& st, uint8_t type) {
  memset(out, 0, 64);
  out[16] = type ? type : st.dir ? 3 : 4;
  put64(out + 24, 1);  // links
  put64(out + 32, st.size);
}

void fd_filestat_get(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(env, ARG32(0));
  uint8_t* out = mem(env, ARG32(1), 64);
  if (!out) RET(kFault);
  if (!f) RET(kBadf);
  Stat st;
  st.exists = true;
  st.dir = f->kind == kDir;
  if (f->kind == kFile) {
    int64_t sz = P(env)->host->size(f->handle);
    st.size = sz > 0 ? (uint64_t)sz : 0;
  }
  bool sock = f->kind == kSocket || f->kind == kListener;
  write_filestat(out, st, f->kind == kStdio ? 2 : sock ? 6 : 0);
  RET(kSuccess);
}

void fd_prestat_get(wasm_exec_env_t env, uint64_t* args) {
  uint8_t* out = mem(env, ARG32(1), 8);
  if (!out) RET(kFault);
  if (ARG32(0) != kPreopen || P(env)->fds[kPreopen].kind != kDir) RET(kBadf);
  memset(out, 0, 8);  // tag 0: a folder
  put32(out + 4, 1);  // its name "/" is 1 byte
  RET(kSuccess);
}

void fd_prestat_dir_name(wasm_exec_env_t env, uint64_t* args) {
  uint8_t* out = mem(env, ARG32(1), ARG32(2));
  if (!out) RET(kFault);
  if (ARG32(0) != kPreopen) RET(kBadf);
  if (ARG32(2) < 1) RET(kInval);
  out[0] = '/';
  RET(kSuccess);
}

void fd_readdir(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(env, ARG32(0));
  uint32_t buf_len = ARG32(2);
  uint8_t* buf = mem(env, ARG32(1), buf_len);
  uint64_t cookie = ARG64(3);
  uint8_t* used = mem(env, ARG32(4), 4);
  if (!buf || !used) RET(kFault);
  if (!f) RET(kBadf);
  if (f->kind != kDir) RET(kNotdir);
  std::vector<std::pair<std::string, bool>> entries;
  if (!P(env)->host->list(f->path, entries)) RET(kNotdir);
  uint32_t pos = 0;
  for (uint64_t i = cookie; i < entries.size() && pos < buf_len; i++) {
    uint8_t head[24];
    memset(head, 0, sizeof(head));
    put64(head, i + 1);  // next cookie
    put64(head + 8, i + 1);
    put32(head + 16, (uint32_t)entries[i].first.size());
    head[20] = entries[i].second ? 3 : 4;
    // Entries may be cut at the end of the buffer: the program then asks again with more room.
    uint32_t n = buf_len - pos < 24 ? buf_len - pos : 24;
    memcpy(buf + pos, head, n);
    pos += n;
    n = buf_len - pos < entries[i].first.size() ? buf_len - pos : (uint32_t)entries[i].first.size();
    memcpy(buf + pos, entries[i].first.data(), n);
    pos += n;
  }
  put32(used, pos);
  RET(kSuccess);
}

// ------------------------------------------------------------------ paths
void path_open(wasm_exec_env_t env, uint64_t* args) {
  uint32_t dirfd = ARG32(0), path = ARG32(2), path_len = ARG32(3), oflags = ARG32(4);
  uint64_t rights = ARG64(5);
  uint32_t fdflags = ARG32(7);
  uint8_t* out = mem(env, ARG32(8), 4);
  if (!out) RET(kFault);
  std::string full;
  uint16_t err;
  if (!resolve(env, dirfd, path, path_len, full, err)) RET(err);
  bool creat = oflags & 1, want_dir = oflags & 2, excl = oflags & 4, trunc = oflags & 8;
  bool append = fdflags & 1;
  Stat st = P(env)->host->stat(full);
  if (st.exists && creat && excl) RET(kExist);
  int fd = fd_new(env);
  if (fd < 0) RET(kMfile);
  Fd& f = P(env)->fds[fd];
  if (want_dir || (st.exists && st.dir)) {
    if (!st.exists) RET(kNoent);
    if (!st.dir) RET(kNotdir);
    if (trunc || (rights & kRightWrite && !want_dir && creat)) RET(kIsdir);
    f.kind = kDir;
    f.path = full;
    put32(out, (uint32_t)fd);
    RET(kSuccess);
  }
  if (!st.exists && !creat) RET(kNoent);
  bool write = (rights & kRightWrite) || creat || trunc || append;
  bool read = (rights & kRightRead) || !write;
  int h = P(env)->host->open(full, read, write, creat, trunc, append);
  if (h < 0) RET(-h);
  f.kind = kFile;
  f.handle = h;
  f.path = full;
  f.append = append;
  put32(out, (uint32_t)fd);
  RET(kSuccess);
}

void path_filestat_get(wasm_exec_env_t env, uint64_t* args) {
  uint8_t* out = mem(env, ARG32(4), 64);
  if (!out) RET(kFault);
  std::string full;
  uint16_t err;
  if (!resolve(env, ARG32(0), ARG32(2), ARG32(3), full, err)) RET(err);
  Stat st = P(env)->host->stat(full);
  if (!st.exists) RET(kNoent);
  write_filestat(out, st, 0);
  RET(kSuccess);
}

template <int (Host::*Op)(const std::string&)>
void path_op(wasm_exec_env_t env, uint64_t* args) {
  std::string full;
  uint16_t err;
  if (!resolve(env, ARG32(0), ARG32(1), ARG32(2), full, err)) RET(err);
  if (full == "/") RET(kNotcapable);
  RET((P(env)->host->*Op)(full));
}

void path_rename(wasm_exec_env_t env, uint64_t* args) {
  std::string from, to;
  uint16_t err;
  if (!resolve(env, ARG32(0), ARG32(1), ARG32(2), from, err)) RET(err);
  if (!resolve(env, ARG32(3), ARG32(4), ARG32(5), to, err)) RET(err);
  if (from == "/" || to == "/") RET(kNotcapable);
  RET(P(env)->host->rename(from, to));
}

void path_readlink(wasm_exec_env_t, uint64_t* args) { RET(kInval); }  // no symbolic links here

// ------------------------------------------------------------------ time, random, exit
void clock_time_get(wasm_exec_env_t env, uint64_t* args) {
  uint8_t* out = mem(env, ARG32(2), 8);
  if (!out) RET(kFault);
  uint32_t id = ARG32(0);
  if (id > 3) RET(kInval);
  put64(out, id == 0 ? P(env)->host->realtime_ns() : P(env)->host->monotonic_ns());
  RET(kSuccess);
}

void clock_res_get(wasm_exec_env_t env, uint64_t* args) {
  uint8_t* out = mem(env, ARG32(1), 8);
  if (!out) RET(kFault);
  put64(out, 1000);  // 1 microsecond
  RET(kSuccess);
}

void random_get(wasm_exec_env_t env, uint64_t* args) {
  uint8_t* out = mem(env, ARG32(0), ARG32(1));
  if (!out) RET(kFault);
  P(env)->host->random(out, ARG32(1));
  RET(kSuccess);
}

void proc_exit(wasm_exec_env_t env, uint64_t* args) {
  P(env)->exit_code = (int)ARG32(0);
  P(env)->exited = true;
  wasm_runtime_set_exception(inst_of(env), "wasi proc exit");
}

void sched_yield(wasm_exec_env_t env, uint64_t* args) {
  P(env)->host->sleep_ms(0);
  RET(kSuccess);
}

// Waiting for a clock, the terminal or sockets. Subscriptions are 48 bytes, events 32.
// Terminal and file subscriptions are reported ready at once (the read then waits);
// socket subscriptions are ready when the socket is.
void poll_oneoff(wasm_exec_env_t env, uint64_t* args) {
  uint32_t nsubs = ARG32(2);
  uint8_t* in = mem(env, ARG32(0), (uint64_t)nsubs * 48);
  uint8_t* out = mem(env, ARG32(1), (uint64_t)nsubs * 32);
  uint8_t* nevents = mem(env, ARG32(3), 4);
  if (!in || !out || !nevents) RET(kFault);
  if (!nsubs) RET(kInval);
  Process* p = P(env);
  Host* host = p->host;
  int64_t wait_ns = -1;
  int clock_sub = -1;
  uint64_t now = host->monotonic_ns();
  for (uint32_t i = 0; i < nsubs; i++) {
    const uint8_t* sub = in + i * 48;
    if (sub[8] != 0) continue;
    uint32_t id = get32(sub + 16);
    uint64_t timeout = get64(sub + 24);
    uint16_t flags;
    memcpy(&flags, sub + 40, 2);
    int64_t rel = (int64_t)timeout;
    if (flags & 1) {  // absolute time
      uint64_t base = id == 0 ? host->realtime_ns() : now;
      rel = timeout > base ? (int64_t)(timeout - base) : 0;
    }
    if (wait_ns < 0 || rel < wait_ns) {
      wait_ns = rel;
      clock_sub = (int)i;
    }
  }
  uint64_t end = wait_ns >= 0 ? now + (uint64_t)wait_ns : 0;
  for (;;) {
    uint32_t count = 0;
    bool any_socket = false;
    int first_socket = -1;
    for (uint32_t i = 0; i < nsubs; i++) {
      const uint8_t* sub = in + i * 48;
      uint8_t tag = sub[8];
      if (tag == 0) continue;
      uint8_t* e = out + count * 32;
      Fd* f = fd_get(env, get32(sub + 16));
      bool ready = true;
      uint16_t err = kSuccess;
      if (!f) {
        err = kBadf;
      } else if (f->kind == kSocket || f->kind == kListener) {
        int r = host->sock_wait(f->handle, tag == 2, 0);
        if (r == 0) {
          ready = false;
          any_socket = true;
          if (first_socket < 0) first_socket = f->handle;
        } else if (r < 0) {
          err = (uint16_t)-r;
        }
      }
      if (!ready) continue;
      memset(e, 0, 32);
      memcpy(e, sub, 8);  // userdata
      put16(e + 8, err);
      e[10] = tag;
      put64(e + 16, 1);  // bytes available: unknown, at least one
      count++;
    }
    bool timed_out = clock_sub >= 0 && host->monotonic_ns() >= end;
    if (timed_out) {
      uint8_t* e = out + count * 32;
      memset(e, 0, 32);
      memcpy(e, in + clock_sub * 48, 8);
      e[10] = 0;
      count++;
    }
    if (count) {
      put32(nevents, count);
      RET(kSuccess);
    }
    if (host->stop_requested()) {
      terminate(env);
      RET(kIo);
    }
    // Nothing yet: wait a little on a socket, or sleep until the clock.
    uint32_t step = 20;
    if (clock_sub >= 0) {
      uint64_t t = host->monotonic_ns();
      uint64_t left_ms = end > t ? (end - t) / 1000000 : 0;
      if (left_ms < step) step = (uint32_t)left_ms;
    }
    if (any_socket) host->sock_wait(first_socket, false, step ? step : 1);
    else host->sleep_ms(step);
  }
}

// sock_accept(fd, flags, *new_fd)
void sock_accept(wasm_exec_env_t env, uint64_t* args) {
  uint8_t* out = mem(env, ARG32(2), 4);
  if (!out) RET(kFault);
  Fd* f = fd_get(env, ARG32(0));
  if (!f) RET(kBadf);
  if (f->kind != kListener) RET(kNotsup);
  Process* p = P(env);
  int fd = fd_new(env);
  if (fd < 0) RET(kMfile);
  for (;;) {
    int h = p->host->sock_accept(f->handle);
    if (h >= 0) {
      Fd& n = p->fds[fd];
      n = Fd();
      n.kind = kSocket;
      n.handle = h;
      n.nonblock = ARG32(1) & 4;
      put32(out, (uint32_t)fd);
      RET(kSuccess);
    }
    if (h != -kAgain || f->nonblock) RET(-h);
    if (!sock_wait(env, f->handle, false)) RET(kIo);
  }
}

// sock_recv(fd, iovs, iovs_len, flags, *nread, *out_flags) / sock_send(fd, iovs, iovs_len, flags, *nwritten)
void sock_xfer(wasm_exec_env_t env, uint64_t* args, bool write) {
  Fd* f = fd_get(env, ARG32(0));
  uint32_t iovs = ARG32(1), n = ARG32(2);
  uint8_t* vec = mem(env, iovs, (uint64_t)n * 8);
  uint8_t* done = mem(env, ARG32(4), 4);
  uint8_t* oflags = write ? nullptr : mem(env, ARG32(5), 2);
  if (!vec || !done || (!write && !oflags)) RET(kFault);
  if (!f) RET(kBadf);
  if (f->kind != kSocket) RET(kNotsup);
  uint32_t total = 0;
  for (uint32_t i = 0; i < n; i++) {
    uint32_t ptr = get32(vec + i * 8), len = get32(vec + i * 8 + 4);
    uint8_t* p = mem(env, ptr, len);
    if (!p) RET(kFault);
    if (!len) continue;
    int r = sock_io(env, f, p, len, write);
    if (r < 0) {
      if (total) break;
      RET(-r);
    }
    total += r;
    if ((uint32_t)r < len || !write) break;
  }
  put32(done, total);
  if (oflags) put16(oflags, 0);
  RET(kSuccess);
}
void sock_recv(wasm_exec_env_t env, uint64_t* args) { sock_xfer(env, args, false); }
void sock_send(wasm_exec_env_t env, uint64_t* args) { sock_xfer(env, args, true); }

void sock_shutdown(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(env, ARG32(0));
  if (!f) RET(kBadf);
  if (f->kind != kSocket) RET(kNotsup);
  uint32_t how = ARG32(1);  // 1 = read, 2 = write
  int r = P(env)->host->sock_shutdown(f->handle, how & 1, how & 2);
  RET(r < 0 ? -r : kSuccess);
}

void no_sys(wasm_exec_env_t, uint64_t* args) { RET(kNosys); }

#define N(name, sig) {#name, (void*)name, sig, nullptr}
NativeSymbol kSymbols[] = {
    N(args_get, "(ii)i"),
    N(args_sizes_get, "(ii)i"),
    N(environ_get, "(ii)i"),
    N(environ_sizes_get, "(ii)i"),
    N(fd_write, "(iiii)i"),
    N(fd_read, "(iiii)i"),
    {"fd_pwrite", (void*)no_sys, "(iiiIi)i", nullptr},
    {"fd_pread", (void*)no_sys, "(iiiIi)i", nullptr},
    N(fd_seek, "(iIii)i"),
    N(fd_tell, "(ii)i"),
    N(fd_close, "(i)i"),
    N(fd_fdstat_get, "(ii)i"),
    N(fd_fdstat_set_flags, "(ii)i"),
    {"fd_fdstat_set_rights", (void*)fd_ok, "(iII)i", nullptr},
    {"fd_sync", (void*)fd_ok, "(i)i", nullptr},
    {"fd_datasync", (void*)fd_ok, "(i)i", nullptr},
    {"fd_advise", (void*)fd_ok, "(iIIi)i", nullptr},
    {"fd_allocate", (void*)no_sys, "(iII)i", nullptr},
    {"fd_renumber", (void*)no_sys, "(ii)i", nullptr},
    N(fd_filestat_get, "(ii)i"),
    {"fd_filestat_set_size", (void*)no_sys, "(iI)i", nullptr},
    {"fd_filestat_set_times", (void*)fd_ok, "(iIIi)i", nullptr},
    N(fd_prestat_get, "(ii)i"),
    N(fd_prestat_dir_name, "(iii)i"),
    N(fd_readdir, "(iiiIi)i"),
    N(path_open, "(iiiiiIIii)i"),
    N(path_filestat_get, "(iiiii)i"),
    {"path_filestat_set_times", (void*)no_sys, "(iiiiIIi)i", nullptr},
    {"path_create_directory", (void*)path_op<&Host::mkdir>, "(iii)i", nullptr},
    {"path_remove_directory", (void*)path_op<&Host::rmdir>, "(iii)i", nullptr},
    {"path_unlink_file", (void*)path_op<&Host::unlink>, "(iii)i", nullptr},
    N(path_rename, "(iiiiii)i"),
    {"path_readlink", (void*)path_readlink, "(iiiiii)i", nullptr},
    {"path_symlink", (void*)no_sys, "(iiiii)i", nullptr},
    {"path_link", (void*)no_sys, "(iiiiiii)i", nullptr},
    N(clock_time_get, "(iIi)i"),
    N(clock_res_get, "(ii)i"),
    N(random_get, "(ii)i"),
    N(proc_exit, "(i)"),
    {"proc_raise", (void*)no_sys, "(i)i", nullptr},
    N(sched_yield, "()i"),
    N(poll_oneoff, "(iiii)i"),
    N(sock_accept, "(iii)i"),
    N(sock_recv, "(iiiiii)i"),
    N(sock_send, "(iiiii)i"),
    N(sock_shutdown, "(ii)i"),
};
#undef N

}  // namespace

bool register_natives() {
  return wasm_runtime_register_natives_raw("wasi_snapshot_preview1", kSymbols,
                                           sizeof(kSymbols) / sizeof(kSymbols[0]));
}

// Each program runs in a task (thread) of its own; WAMR needs this once per thread on some
// platforms (on ESP-IDF it does nothing).
// (wasm_runtime_thread_env_inited() can't tell without AOT, so it is always done.)
struct ThreadEnv {
  bool ok;
  ThreadEnv() : ok(wasm_runtime_init_thread_env()) {}
  ~ThreadEnv() {
    if (ok) wasm_runtime_destroy_thread_env();
  }
};

// Loading and unloading change WAMR's shared lists: one program at a time does it.
static std::mutex g_load_lock;

int run(Host& host, uint8_t* module, uint32_t size, const Options& opt, std::string* err) {
  ThreadEnv thread_env;
  char error[128] = "";
  wasm_module_t mod = nullptr;
  wasm_module_inst_t inst = nullptr;
  wasm_function_inst_t start = nullptr;
  wasm_exec_env_t env = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_load_lock);
    mod = wasm_runtime_load(module, size, error, sizeof(error));
    if (!mod) {
      *err = std::string("can't load the WebAssembly module: ") + error;
      return -1;
    }
    inst = wasm_runtime_instantiate(mod, opt.stack_size, 0, error, sizeof(error));
    if (!inst) {
      wasm_runtime_unload(mod);
      *err = std::string("can't start the WebAssembly module: ") + error;
      return -1;
    }
    start = wasm_runtime_lookup_function(inst, "_start");
    if (start) env = wasm_runtime_create_exec_env(inst, opt.stack_size);
    if (!env) {
      wasm_runtime_deinstantiate(inst);
      wasm_runtime_unload(mod);
      *err = start ? "not enough memory for the program's stack"
                   : "the module has no _start function (it is a library, not a program)";
      return -1;
    }
  }

  Process proc;
  proc.host = &host;
  proc.opt = &opt;
  proc.env = opt.env;
  for (int i = 0; i < 3; i++) proc.fds[i].kind = kStdio;
  proc.fds[kPreopen].kind = kDir;
  proc.fds[kPreopen].path = "/";
  int nl = 0;
  for (int h : opt.listeners) {
    if (kFirstListener + nl >= kMaxFds) break;
    Fd& f = proc.fds[kFirstListener + nl++];
    f.kind = kListener;
    f.handle = h;
  }
  if (nl) {
    proc.env.push_back("LISTEN_FDS=" + std::to_string(nl));
    proc.env.push_back("LISTEN_FDS_FIRST_FD=" + std::to_string(kFirstListener));
  }
  wasm_runtime_set_custom_data(inst, &proc);

  int status;
  if (wasm_runtime_call_wasm(env, start, 0, nullptr)) {
    status = 0;
  } else if (proc.exited) {
    status = proc.exit_code;
  } else {
    const char* e = wasm_runtime_get_exception(inst);
    bool stopped = proc.stopped || (e && strstr(e, "terminated"));
    if (stopped) {
      status = 130;
    } else {
      std::string msg = std::string("\r\nwasm trap: ") + (e ? e : "unknown error") + "\r\n";
      host.write_out(2, (const uint8_t*)msg.data(), msg.size());
      status = 1;
    }
  }
  for (int i = kPreopen + 1; i < kMaxFds; i++) {
    if (proc.fds[i].kind == kFile) host.close(proc.fds[i].handle);
    if (proc.fds[i].kind == kSocket || proc.fds[i].kind == kListener) host.sock_close(proc.fds[i].handle);
  }
  std::lock_guard<std::mutex> lock(g_load_lock);
  wasm_runtime_destroy_exec_env(env);
  wasm_runtime_deinstantiate(inst);
  wasm_runtime_unload(mod);
  return status;
}

}  // namespace wasi
