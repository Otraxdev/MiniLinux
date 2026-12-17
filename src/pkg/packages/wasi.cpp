#include "wasi.h"

#include <string.h>

#include "dockerfile.h"
#include "wasm_export.h"

namespace wasi {
namespace {

constexpr int kMaxFds = 16;
constexpr int kPreopen = 3;  // fd 3 is the container's "/"
constexpr uint64_t kAllRights = 0x1fffffffULL;
constexpr uint64_t kRightRead = 1ULL << 1, kRightWrite = 1ULL << 6;

enum FdKind { kFree, kStdio, kFile, kDir };
struct Fd {
  FdKind kind = kFree;
  int handle = -1;
  std::string path;
  bool append = false;
};

// One program at a time (the board has room for one).
struct Process {
  Host* host = nullptr;
  const Options* opt = nullptr;
  Fd fds[kMaxFds];
  int exit_code = 0;
  bool exited = false;
  bool stopped = false;
};
Process* g_proc = nullptr;

wasm_module_inst_t inst_of(wasm_exec_env_t env) { return wasm_runtime_get_module_inst(env); }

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

Fd* fd_get(uint32_t fd) {
  if (fd >= kMaxFds || g_proc->fds[fd].kind == kFree) return nullptr;
  return &g_proc->fds[fd];
}

int fd_new() {
  for (int i = kPreopen + 1; i < kMaxFds; i++)
    if (g_proc->fds[i].kind == kFree) return i;
  return -1;
}

// A path given with a folder fd -> clean absolute path in the container, or "" if bad.
bool resolve(wasm_exec_env_t env, uint32_t dirfd, uint32_t ptr, uint32_t len, std::string& out,
             uint16_t& err) {
  Fd* d = fd_get(dirfd);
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

void args_get(wasm_exec_env_t env, uint64_t* args) { write_list(env, args, g_proc->opt->args); }
void args_sizes_get(wasm_exec_env_t env, uint64_t* args) { sizes(env, args, g_proc->opt->args); }
void environ_get(wasm_exec_env_t env, uint64_t* args) { write_list(env, args, g_proc->opt->env); }
void environ_sizes_get(wasm_exec_env_t env, uint64_t* args) { sizes(env, args, g_proc->opt->env); }

// ------------------------------------------------------------------ fds
void fd_write(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(ARG32(0));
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
      g_proc->host->write_out(ARG32(0), p, len);
      total += len;
    } else {
      if (f->append) g_proc->host->seek(f->handle, 0, 2);
      int w = g_proc->host->write(f->handle, p, len);
      if (w < 0) RET(-w);
      total += w;
      if ((uint32_t)w < len) break;
    }
  }
  put32(out, total);
  RET(kSuccess);
}

void fd_read(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(ARG32(0));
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
      r = g_proc->host->read_in(p, len);
      if (r < 0) {  // Ctrl-C / docker stop while waiting for input
        g_proc->stopped = true;
        wasm_runtime_set_exception(inst_of(env), "terminated");
        RET(kIo);
      }
    } else {
      r = g_proc->host->read(f->handle, p, len);
      if (r < 0) RET(-r);
    }
    total += r;
    if ((uint32_t)r < len || f->kind == kStdio) break;  // the terminal: return what there is
  }
  put32(out, total);
  RET(kSuccess);
}

void fd_seek(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(ARG32(0));
  int64_t off = (int64_t)ARG64(1);
  uint32_t whence = ARG32(2);
  uint8_t* out = mem(env, ARG32(3), 8);
  if (!out) RET(kFault);
  if (!f) RET(kBadf);
  if (f->kind != kFile) RET(f->kind == kDir ? kIsdir : kSpipe);
  if (whence > 2) RET(kInval);
  int64_t pos = g_proc->host->seek(f->handle, off, (int)whence);
  if (pos < 0) RET(-pos);
  put64(out, (uint64_t)pos);
  RET(kSuccess);
}

void fd_tell(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(ARG32(0));
  uint8_t* out = mem(env, ARG32(1), 8);
  if (!out) RET(kFault);
  if (!f) RET(kBadf);
  if (f->kind != kFile) RET(kSpipe);
  int64_t pos = g_proc->host->seek(f->handle, 0, 1);
  if (pos < 0) RET(-pos);
  put64(out, (uint64_t)pos);
  RET(kSuccess);
}

void fd_close(wasm_exec_env_t, uint64_t* args) {
  Fd* f = fd_get(ARG32(0));
  if (!f) RET(kBadf);
  if (f->kind == kFile) g_proc->host->close(f->handle);
  *f = Fd();
  RET(kSuccess);
}

void fd_fdstat_get(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(ARG32(0));
  uint8_t* out = mem(env, ARG32(1), 24);
  if (!out) RET(kFault);
  if (!f) RET(kBadf);
  memset(out, 0, 24);
  out[0] = f->kind == kStdio ? 2 : f->kind == kDir ? 3 : 4;  // character device, folder, file
  put16(out + 2, f->append ? 1 : 0);
  put64(out + 8, kAllRights);
  put64(out + 16, kAllRights);
  RET(kSuccess);
}

void fd_ok(wasm_exec_env_t, uint64_t* args) {  // fd_sync, fd_datasync, fd_advise, fd_fdstat_set_flags
  RET(fd_get(ARG32(0)) ? kSuccess : kBadf);
}

void write_filestat(uint8_t* out, const Stat& st, bool stdio) {
  memset(out, 0, 64);
  out[16] = stdio ? 2 : st.dir ? 3 : 4;
  put64(out + 24, 1);  // links
  put64(out + 32, st.size);
}

void fd_filestat_get(wasm_exec_env_t env, uint64_t* args) {
  Fd* f = fd_get(ARG32(0));
  uint8_t* out = mem(env, ARG32(1), 64);
  if (!out) RET(kFault);
  if (!f) RET(kBadf);
  Stat st;
  st.exists = true;
  st.dir = f->kind == kDir;
  if (f->kind == kFile) {
    int64_t sz = g_proc->host->size(f->handle);
    st.size = sz > 0 ? (uint64_t)sz : 0;
  }
  write_filestat(out, st, f->kind == kStdio);
  RET(kSuccess);
}

void fd_prestat_get(wasm_exec_env_t env, uint64_t* args) {
  uint8_t* out = mem(env, ARG32(1), 8);
  if (!out) RET(kFault);
  if (ARG32(0) != kPreopen || g_proc->fds[kPreopen].kind != kDir) RET(kBadf);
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
  Fd* f = fd_get(ARG32(0));
  uint32_t buf_len = ARG32(2);
  uint8_t* buf = mem(env, ARG32(1), buf_len);
  uint64_t cookie = ARG64(3);
  uint8_t* used = mem(env, ARG32(4), 4);
  if (!buf || !used) RET(kFault);
  if (!f) RET(kBadf);
  if (f->kind != kDir) RET(kNotdir);
  std::vector<std::pair<std::string, bool>> entries;
  if (!g_proc->host->list(f->path, entries)) RET(kNotdir);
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
  Stat st = g_proc->host->stat(full);
  if (st.exists && creat && excl) RET(kExist);
  int fd = fd_new();
  if (fd < 0) RET(kMfile);
  Fd& f = g_proc->fds[fd];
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
  int h = g_proc->host->open(full, read, write, creat, trunc, append);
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
  Stat st = g_proc->host->stat(full);
  if (!st.exists) RET(kNoent);
  write_filestat(out, st, false);
  RET(kSuccess);
}

template <int (Host::*Op)(const std::string&)>
void path_op(wasm_exec_env_t env, uint64_t* args) {
  std::string full;
  uint16_t err;
  if (!resolve(env, ARG32(0), ARG32(1), ARG32(2), full, err)) RET(err);
  if (full == "/") RET(kNotcapable);
  RET((g_proc->host->*Op)(full));
}

void path_rename(wasm_exec_env_t env, uint64_t* args) {
  std::string from, to;
  uint16_t err;
  if (!resolve(env, ARG32(0), ARG32(1), ARG32(2), from, err)) RET(err);
  if (!resolve(env, ARG32(3), ARG32(4), ARG32(5), to, err)) RET(err);
  if (from == "/" || to == "/") RET(kNotcapable);
  RET(g_proc->host->rename(from, to));
}

void path_readlink(wasm_exec_env_t, uint64_t* args) { RET(kInval); }  // no symbolic links here

// ------------------------------------------------------------------ time, random, exit
void clock_time_get(wasm_exec_env_t env, uint64_t* args) {
  uint8_t* out = mem(env, ARG32(2), 8);
  if (!out) RET(kFault);
  uint32_t id = ARG32(0);
  if (id > 3) RET(kInval);
  put64(out, id == 0 ? g_proc->host->realtime_ns() : g_proc->host->monotonic_ns());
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
  g_proc->host->random(out, ARG32(1));
  RET(kSuccess);
}

void proc_exit(wasm_exec_env_t env, uint64_t* args) {
  g_proc->exit_code = (int)ARG32(0);
  g_proc->exited = true;
  wasm_runtime_set_exception(inst_of(env), "wasi proc exit");
}

void sched_yield(wasm_exec_env_t, uint64_t* args) {
  g_proc->host->sleep_ms(0);
  RET(kSuccess);
}

// Sleeping (clock subscriptions) and waiting for stdin. Subscriptions are 48 bytes,
// events 32 bytes.
void poll_oneoff(wasm_exec_env_t env, uint64_t* args) {
  uint32_t nsubs = ARG32(2);
  uint8_t* in = mem(env, ARG32(0), (uint64_t)nsubs * 48);
  uint8_t* out = mem(env, ARG32(1), (uint64_t)nsubs * 32);
  uint8_t* nevents = mem(env, ARG32(3), 4);
  if (!in || !out || !nevents) RET(kFault);
  if (!nsubs) RET(kInval);
  uint32_t count = 0;
  int64_t wait_ns = -1;
  int clock_sub = -1;
  uint64_t now = g_proc->host->monotonic_ns();
  for (uint32_t i = 0; i < nsubs; i++) {
    const uint8_t* s = in + i * 48;
    uint8_t tag = s[8];
    if (tag == 0) {  // clock
      uint32_t id = get32(s + 16);
      uint64_t timeout = get64(s + 24);
      uint16_t flags;
      memcpy(&flags, s + 40, 2);
      int64_t rel = (int64_t)timeout;
      if (flags & 1) {  // absolute time
        uint64_t base = id == 0 ? g_proc->host->realtime_ns() : now;
        rel = timeout > base ? (int64_t)(timeout - base) : 0;
      }
      if (wait_ns < 0 || rel < wait_ns) {
        wait_ns = rel;
        clock_sub = (int)i;
      }
    } else {  // fd read / write: report it ready; the program's read or write then waits
      uint8_t* e = out + count++ * 32;
      memset(e, 0, 32);
      memcpy(e, s, 8);  // userdata
      e[10] = tag;
      put64(e + 16, 1);
    }
  }
  if (!count && clock_sub >= 0) {
    uint64_t end = now + (uint64_t)wait_ns;
    for (;;) {
      if (g_proc->host->stop_requested()) {
        g_proc->stopped = true;
        wasm_runtime_set_exception(inst_of(env), "terminated");
        RET(kIo);
      }
      uint64_t t = g_proc->host->monotonic_ns();
      if (t >= end) break;
      uint64_t left_ms = (end - t) / 1000000;
      g_proc->host->sleep_ms(left_ms > 20 ? 20 : (uint32_t)left_ms);
    }
    uint8_t* e = out;
    memset(e, 0, 32);
    memcpy(e, in + clock_sub * 48, 8);
    e[10] = 0;
    count = 1;
  }
  put32(nevents, count);
  RET(kSuccess);
}

void not_supported(wasm_exec_env_t, uint64_t* args) { RET(kNotsup); }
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
    {"fd_fdstat_set_flags", (void*)fd_ok, "(ii)i", nullptr},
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
    // No network sockets inside containers
    {"sock_accept", (void*)not_supported, "(iii)i", nullptr},
    {"sock_recv", (void*)not_supported, "(iiiiii)i", nullptr},
    {"sock_send", (void*)not_supported, "(iiiii)i", nullptr},
    {"sock_shutdown", (void*)not_supported, "(ii)i", nullptr},
};
#undef N

}  // namespace

bool register_natives() {
  return wasm_runtime_register_natives_raw("wasi_snapshot_preview1", kSymbols,
                                           sizeof(kSymbols) / sizeof(kSymbols[0]));
}

int run(Host& host, uint8_t* module, uint32_t size, const Options& opt, std::string* err) {
  char error[128] = "";
  wasm_module_t mod = wasm_runtime_load(module, size, error, sizeof(error));
  if (!mod) {
    *err = std::string("can't load the WebAssembly module: ") + error;
    return -1;
  }
  wasm_module_inst_t inst = wasm_runtime_instantiate(mod, opt.stack_size, 0, error, sizeof(error));
  if (!inst) {
    wasm_runtime_unload(mod);
    *err = std::string("can't start the WebAssembly module: ") + error;
    return -1;
  }
  wasm_function_inst_t start = wasm_runtime_lookup_function(inst, "_start");
  if (!start) {
    wasm_runtime_deinstantiate(inst);
    wasm_runtime_unload(mod);
    *err = "the module has no _start function (it is a library, not a program)";
    return -1;
  }
  wasm_exec_env_t env = wasm_runtime_create_exec_env(inst, opt.stack_size);
  if (!env) {
    wasm_runtime_deinstantiate(inst);
    wasm_runtime_unload(mod);
    *err = "not enough memory for the program's stack";
    return -1;
  }

  Process proc;
  proc.host = &host;
  proc.opt = &opt;
  for (int i = 0; i < 3; i++) proc.fds[i].kind = kStdio;
  proc.fds[kPreopen].kind = kDir;
  proc.fds[kPreopen].path = "/";
  g_proc = &proc;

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
  for (int i = kPreopen + 1; i < kMaxFds; i++)
    if (proc.fds[i].kind == kFile) host.close(proc.fds[i].handle);
  g_proc = nullptr;
  wasm_runtime_destroy_exec_env(env);
  wasm_runtime_deinstantiate(inst);
  wasm_runtime_unload(mod);
  return status;
}

}  // namespace wasi
