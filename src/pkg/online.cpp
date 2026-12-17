#include "online.h"

#include <mbedtls/sha256.h>
#include <string.h>

#include <vector>

#include "../cmds/registry.h"
#include "../hal/board.h"
#include "../vfs/vfs.h"
#include "apt.h"
#include "apt_keys.h"
#include "packages/http.h"
#include "sshsig.h"

int cmd_python(Context& ctx, int argc, char** argv);

namespace pkg {
namespace online {
namespace {

const char kList[] = "/var/lib/apt/lists/index.txt";
const char kSig[] = "/var/lib/apt/lists/index.txt.sig";
const char kSerial[] = "/var/lib/apt/serial";
const char kInfoDir[] = "/var/lib/apt/info";
const char kLibDir[] = "/usr/lib/apt";
const char kTmpDir[] = "/tmp/apt";
const char kNamespace[] = "minilinux-apt";
constexpr size_t kMaxSigBytes = 4096;
constexpr size_t kSpareBytes = 16384;  // keep this much of the filesystem free
#ifdef MINILINUX_APT_TEST
constexpr bool kHttpsOnly = false;  // the test build fetches from a PC on the LAN
#else
constexpr bool kHttpsOnly = true;
#endif

String g_url = MINILINUX_APT_URL;

// Installed online package: its version and commands, from /var/lib/apt/info/<name>.
struct PyCmd {
  String name, pkg, file;
};
struct Installed {
  String name, version;
};
std::vector<Installed> g_installed;
std::vector<PyCmd> g_cmds;
std::vector<Command> g_table;  // points into g_cmds (rebuilt together)

int run_online(Context& ctx, int argc, char** argv);

// ---------------------------------------------------------------- sinks
// Keeps at most `limit` bytes in a String; refuses more (http::get then stops).
class StringSink : public Print {
 public:
  StringSink(String& s, size_t limit) : s_(s), limit_(limit) {}
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* b, size_t n) override {
    if (s_.length() + n > limit_) return 0;
    s_.concat((const char*)b, n);
    return n;
  }

 private:
  String& s_;
  size_t limit_;
};

// Writes to a file and hashes what it writes; refuses more than `limit` bytes.
class HashFileSink : public Print {
 public:
  HashFileSink(File& f, size_t limit) : f_(f), limit_(limit) {
    mbedtls_sha256_init(&ctx_);
    mbedtls_sha256_starts(&ctx_, 0);
  }
  ~HashFileSink() { mbedtls_sha256_free(&ctx_); }
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* b, size_t n) override {
    if (written_ + n > limit_) return 0;
    size_t w = f_.write(b, n);
    mbedtls_sha256_update(&ctx_, b, w);
    written_ += w;
    return w;
  }
  void finish(uint8_t out[32]) { mbedtls_sha256_finish(&ctx_, out); }
  size_t written() const { return written_; }

 private:
  File& f_;
  size_t limit_;
  size_t written_ = 0;
  mbedtls_sha256_context ctx_;
};

// ---------------------------------------------------------------- helpers
void make_dirs(const char* path) {
  String p = path, cur;
  const char* err;
  int i = 1;
  while (i <= (int)p.length()) {
    int j = p.indexOf('/', i);
    if (j < 0) j = p.length();
    cur = p.substring(0, j);
    if (!vfs::exists(cur)) vfs::make_dir(cur, &err);
    i = j + 1;
  }
}

String read_file(const char* path) {
  File f = vfs::open(path, "r");
  if (!f) return String();
  String s = f.readString();
  f.close();
  return s;
}

uint32_t stored_serial() { return (uint32_t)read_file(kSerial).toInt(); }

bool verify_and_parse(const String& list, const String& sig, Index& out, String* err) {
  if (!sshsig::verify((const uint8_t*)list.c_str(), list.length(), sig.c_str(), sig.length(), kNamespace,
                      kTrustedKeys, kTrustedKeyCount, err)) {
    if (err) *err = "signature check FAILED (" + *err + ")";
    return false;
  }
  return parse_index(list.c_str(), list.length(), out, err);
}

String info_path(const String& name) { return String(kInfoDir) + "/" + name; }
String lib_path(const String& name) { return String(kLibDir) + "/" + name; }

// Commands that already mean something: shell built-ins and every built-in package.
bool command_taken(const String& name, const String& by_pkg) {
  size_t n;
  const Command* t = command_table(&n);
  for (size_t i = 0; i < n; i++)
    if (name == t[i].name) return true;
  if (provider(name.c_str())) return true;
  for (auto& c : g_cmds)
    if (c.name == name && c.pkg != by_pkg) return true;
  return false;
}

void rebuild_table() {
  g_table.clear();
  g_table.reserve(g_cmds.size());
  for (auto& c : g_cmds) g_table.push_back({c.name.c_str(), "online package", run_online});
}

void load_installed() {
  g_installed.clear();
  g_cmds.clear();
  std::vector<vfs::Entry> entries;
  const char* err;
  if (vfs::list(kInfoDir, entries, &err)) {
    for (auto& e : entries) {
      String name = e.name;
      if (!valid_package_name(name.c_str()) || !vfs::is_dir(lib_path(name))) continue;
      String info = read_file(info_path(name).c_str());
      Installed inst{name, ""};
      int pos = 0;
      while (pos < (int)info.length()) {
        int nl = info.indexOf('\n', pos);
        if (nl < 0) nl = info.length();
        String line = info.substring(pos, nl);
        pos = nl + 1;
        if (line.startsWith("version ")) inst.version = line.substring(8);
        if (line.startsWith("command ")) {
          int sp = line.indexOf(' ', 8);
          if (sp < 0) continue;
          PyCmd c{line.substring(8, sp), name, line.substring(sp + 1)};
          if (valid_package_name(c.name.c_str()) && valid_file_name(c.file.c_str())) g_cmds.push_back(c);
        }
      }
      g_installed.push_back(inst);
    }
  }
  rebuild_table();
}

int run_online(Context& ctx, int argc, char** argv) {
  for (auto& c : g_cmds) {
    if (c.name != argv[0]) continue;
    String path = lib_path(c.pkg) + "/" + c.file;
    std::vector<char*> args;
    static char kPython[] = "python3";
    args.push_back(kPython);
    args.push_back((char*)path.c_str());
    for (int i = 1; i < argc; i++) args.push_back(argv[i]);
    args.push_back(nullptr);
    return cmd_python(ctx, (int)args.size() - 1, args.data());
  }
  ctx.out.printf("%s: package files are missing, reinstall with apt install\r\n", argv[0]);
  return 127;
}

}  // namespace

// ---------------------------------------------------------------- public
const String& url() { return g_url; }
#ifdef MINILINUX_APT_TEST
void set_url(const String& u) { g_url = u; }
#endif

void begin() { load_installed(); }

bool update(Context& ctx) {
  Tty& o = ctx.out;
  String list, sig;
  o.printf("Get:1 %sindex.txt\r\n", g_url.c_str());
  StringSink ls(list, kMaxIndexBytes), ss(sig, kMaxSigBytes);
  http::Result r = http::get(ctx, g_url + "index.txt", ls, nullptr, "minilinux-apt/1.0", kHttpsOnly);
  if (r.code == 200 && !r.sink_full) {
    o.printf("Get:2 %sindex.txt.sig\r\n", g_url.c_str());
    r = http::get(ctx, g_url + "index.txt.sig", ss, nullptr, "minilinux-apt/1.0", kHttpsOnly);
  }
  if (r.code != 200 || r.sink_full) {
    String why = r.sink_full ? String("file too large") : r.code > 0 ? "HTTP " + String(r.code) : r.error;
    o.printf("E: Failed to fetch the package list: %s\r\nE: Keeping the old package list.\r\n",
             why.c_str());
    return false;
  }
  Index idx;
  String err;
  if (!verify_and_parse(list, sig, idx, &err)) {
    o.printf("E: Package list %s.\r\nE: Not using it; keeping the old package list.\r\n", err.c_str());
    return false;
  }
  uint32_t old = stored_serial();
  if (old < kMinSerial) old = kMinSerial;  // floor built into this firmware
  if (idx.serial < old) {
    o.printf("E: This package list (#%u) is older than the one already accepted (#%u).\r\n"
             "E: Not using it; keeping the old package list.\r\n",
             (unsigned)idx.serial, (unsigned)old);
    return false;
  }
  make_dirs("/var/lib/apt/lists");
  const char* ferr = nullptr;
  // Remember the serial first: if this fails, nothing changes (no silent rollback window).
  if (idx.serial != stored_serial() && !vfs::write_text(kSerial, String(idx.serial).c_str())) {
    o.print("E: Could not save the package list serial (filesystem full?)\r\n");
    return false;
  }
  String tmp_list = String(kList) + ".new", tmp_sig = String(kSig) + ".new";
  if (!vfs::write_text(tmp_list, list.c_str()) || !vfs::write_text(tmp_sig, sig.c_str())) {
    o.print("E: Could not save the package list (filesystem full?)\r\n");
    return false;
  }
  vfs::remove_file(kList, &ferr);
  vfs::remove_file(kSig, &ferr);
  if (!vfs::rename(tmp_sig, kSig, &ferr) | !vfs::rename(tmp_list, kList, &ferr)) {
    o.print("E: Could not save the package list\r\n");
    return false;
  }
  o.printf("Signature OK. Package list #%u: %u packages.\r\n", (unsigned)idx.serial,
           (unsigned)idx.packages.size());
  if (err.length()) o.printf("W: %s\r\n", err.c_str());
  return true;
}

bool load(Index& out, String* err) {
  String list = read_file(kList), sig = read_file(kSig);
  if (!list.length() || !sig.length()) {
    if (err) *err = "no package list yet";
    return false;
  }
  return verify_and_parse(list, sig, out, err);
}

bool ensure(Context& ctx, Index& out) {
  String err;
  if (load(out, &err)) return true;
  if (vfs::exists(kList)) ctx.out.printf("W: Saved package list unusable (%s); fetching it again.\r\n", err.c_str());
  if (!update(ctx)) return false;
  if (load(out, &err)) return true;
  ctx.out.printf("E: %s\r\n", err.c_str());
  return false;
}

bool is_installed(const char* name) {
  for (auto& i : g_installed)
    if (i.name == name) return true;
  return false;
}

String installed_version(const char* name) {
  for (auto& i : g_installed)
    if (i.name == name) return i.version;
  return String();
}

void installed_names(std::vector<String>& out) {
  for (auto& i : g_installed) out.push_back(i.name);
}

bool install(Context& ctx, const OnlinePackage& p) {
  Tty& o = ctx.out;
  if (p.kind != "python") return false;
  size_t total = 0;
  for (auto& f : p.files) total += f.size;
  size_t fs_free = hal::fs_total() - hal::fs_used();
  if (total + kSpareBytes > fs_free) {
    o.printf("E: Not enough space for %s: needs %u KB, %u KB free.\r\n", p.name.c_str(),
             (unsigned)((total + 1023) / 1024), (unsigned)(fs_free / 1024));
    return false;
  }
  const char* err = nullptr;
  String tmp = String(kTmpDir) + "/" + p.name;
  if (vfs::exists(tmp)) vfs::remove_tree(tmp, &err);
  make_dirs(tmp.c_str());

  bool ok = true;
  for (auto& f : p.files) {
    String dest = tmp + "/" + f.name;
    File out = vfs::open(dest, "w");
    if (!out) {
      o.printf("E: Could not write %s\r\n", dest.c_str());
      ok = false;
      break;
    }
    HashFileSink sink(out, f.size);
    o.printf("Get: %s %s (%u bytes)\r\n", p.name.c_str(), f.name.c_str(), (unsigned)f.size);
    http::Result r = http::get(ctx, g_url + "files/" + p.name + "/" + f.name, sink, nullptr,
                               "minilinux-apt/1.0", kHttpsOnly);
    uint8_t got[32];
    sink.finish(got);
    out.close();
    if (r.code != 200 || r.sink_full) {
      String why = r.sink_full ? String("larger than the package list says")
                               : r.code > 0 ? "HTTP " + String(r.code) : r.error;
      o.printf("E: %s: %s - not installing %s\r\n", f.name.c_str(), why.c_str(), p.name.c_str());
      ok = false;
      break;
    }
    if (sink.written() != f.size || memcmp(got, f.sha256, 32) != 0) {
      o.printf("E: %s: sha256 mismatch - the file is not the one the signed list names.\r\n"
               "E: Not installing %s.\r\n",
               f.name.c_str(), p.name.c_str());
      ok = false;
      break;
    }
  }
  if (!ok) {
    vfs::remove_tree(tmp, &err);
    return false;
  }

  // Everything checked: swap the new files in.
  make_dirs(kLibDir);
  make_dirs(kInfoDir);
  String dest = lib_path(p.name);
  if (vfs::exists(dest)) vfs::remove_tree(dest, &err);
  if (!vfs::rename(tmp, dest, &err)) {
    o.printf("E: Could not install %s: %s\r\n", p.name.c_str(), err ? err : "rename failed");
    vfs::remove_tree(tmp, &err);
    return false;
  }
  String info = "version " + p.version + "\n";
  for (auto& c : p.commands) {
    if (command_taken(c.name, p.name)) {
      o.printf("W: Command '%s' already exists; %s does not replace it.\r\n", c.name.c_str(), p.name.c_str());
      continue;
    }
    info += "command " + c.name + " " + c.file + "\n";
  }
  vfs::write_text(info_path(p.name), info.c_str());
  load_installed();
  return true;
}

bool remove(Context&, const char* name) {
  const char* err = nullptr;
  if (!valid_package_name(name) || !is_installed(name)) return false;
  if (vfs::exists(lib_path(name))) vfs::remove_tree(lib_path(name), &err);
  vfs::remove_file(info_path(name), &err);
  load_installed();
  return true;
}

const Command* find_command(const char* name) {
  for (size_t i = 0; i < g_cmds.size(); i++)
    if (g_cmds[i].name == name) return &g_table[i];
  return nullptr;
}

int complete(const char* prefix, size_t len, const char** out, int max) {
  int n = 0;
  for (size_t i = 0; i < g_cmds.size() && n < max; i++)
    if (!strncmp(g_cmds[i].name.c_str(), prefix, len)) out[n++] = g_cmds[i].name.c_str();
  return n;
}

}  // namespace online
}  // namespace pkg
