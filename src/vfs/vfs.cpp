#include "vfs.h"

#include <LittleFS.h>

#include "../config.h"
#include "../hal/board.h"

namespace vfs {

static const char kNoEnt[] = "No such file or directory";
static const char kNotDir[] = "Not a directory";
static const char kIsDir[] = "Is a directory";
static const char kExists[] = "File exists";
static const char kNotEmpty[] = "Directory not empty";
static const char kReadOnly[] = "Read-only file system";
static const char kIoError[] = "Input/output error";
static const char kNoFs[] = "Filesystem not available";

static const char* const kProcFiles[] = {"cpuinfo", "meminfo", "uptime", "version"};
static bool g_mounted = false;

// ------------------------------------------------------------------ paths
String resolve(const String& cwd, const char* path) {
  String in;
  if (!path || !*path) {
    in = cwd;
  } else if (path[0] == '~' && (path[1] == 0 || path[1] == '/')) {
    in = String(kHome) + (path + 1);
  } else if (path[0] == '/') {
    in = path;
  } else {
    in = cwd + "/" + path;
  }
  // Walk the components, applying "." and "..".
  std::vector<String> parts;
  int i = 0, n = in.length();
  while (i < n) {
    while (i < n && in[i] == '/') i++;
    int j = i;
    while (j < n && in[j] != '/') j++;
    if (j > i) {
      String part = in.substring(i, j);
      if (part == "..") {
        if (!parts.empty()) parts.pop_back();
      } else if (part != ".") {
        parts.push_back(part);
      }
    }
    i = j;
  }
  if (parts.empty()) return "/";
  String out;
  for (auto& p : parts) out += "/" + p;
  return out;
}

String basename(const String& path) {
  int slash = path.lastIndexOf('/');
  return slash < 0 ? path : path.substring(slash + 1);
}

String join(const String& dir, const String& name) {
  return dir == "/" ? "/" + name : dir + "/" + name;
}

// ------------------------------------------------------------------ /proc
bool is_virtual(const String& path) { return path == "/proc" || path.startsWith("/proc/"); }

static bool proc_file(const String& path) {
  for (const char* f : kProcFiles) {
    if (path == String("/proc/") + f) return true;
  }
  return false;
}

bool read_virtual(const String& path, String& out) {
  char buf[256];
  if (path == "/proc/version") {
    snprintf(buf, sizeof(buf), "%s version %s (%s, %s) ESP-IDF %s\n", MINILINUX_NAME,
             MINILINUX_VERSION, hal::chip_model(), hal::arch(), hal::sdk_version());
  } else if (path == "/proc/cpuinfo") {
    snprintf(buf, sizeof(buf),
             "processor\t: 0\nmodel name\t: %s\narchitecture\t: %s\ncpu cores\t: %d\n"
             "cpu MHz\t\t: %u\nrevision\t: %d\nflash size\t: %u kB\n",
             hal::chip_model(), hal::arch(), hal::cpu_cores(), (unsigned)hal::cpu_mhz(),
             hal::chip_revision(), (unsigned)(hal::flash_size() / 1024));
  } else if (path == "/proc/meminfo") {
    snprintf(buf, sizeof(buf), "MemTotal:   %8u kB\nMemFree:    %8u kB\nMemMinFree: %8u kB\n",
             (unsigned)(hal::heap_total() / 1024), (unsigned)(hal::heap_free() / 1024),
             (unsigned)(hal::heap_min_free() / 1024));
  } else if (path == "/proc/uptime") {
    uint64_t ms = hal::uptime_ms();
    snprintf(buf, sizeof(buf), "%llu.%02llu\n", (unsigned long long)(ms / 1000),
             (unsigned long long)((ms % 1000) / 10));
  } else {
    return false;
  }
  out = buf;
  return true;
}

// ------------------------------------------------------------------ queries
bool mounted() { return g_mounted; }

bool exists(const String& path) {
  if (path == "/" || path == "/proc" || proc_file(path)) return true;
  if (is_virtual(path) || !g_mounted) return false;
  return LittleFS.exists(path);
}

bool is_dir(const String& path) {
  if (path == "/" || path == "/proc") return true;
  if (is_virtual(path) || !g_mounted) return false;
  File f = LittleFS.open(path, "r");
  bool d = f && f.isDirectory();
  f.close();
  return d;
}

size_t file_size(const String& path) {
  if (is_virtual(path) || !g_mounted) return 0;
  File f = LittleFS.open(path, "r");
  size_t s = (f && !f.isDirectory()) ? f.size() : 0;
  f.close();
  return s;
}

bool list(const String& dir, std::vector<Entry>& out, const char** err) {
  out.clear();
  if (dir == "/proc") {
    for (const char* f : kProcFiles) out.push_back({f, false, 0});
    return true;
  }
  if (is_virtual(dir)) {
    *err = proc_file(dir) ? kNotDir : kNoEnt;
    return false;
  }
  if (!g_mounted) {
    *err = kNoFs;
    return false;
  }
  File d = LittleFS.open(dir, "r");
  if (!d) {
    *err = kNoEnt;
    return false;
  }
  if (!d.isDirectory()) {
    d.close();
    *err = kNotDir;
    return false;
  }
  for (File f = d.openNextFile(); f; f = d.openNextFile()) {
    out.push_back({basename(String(f.name())), f.isDirectory(), f.isDirectory() ? 0 : f.size()});
    f.close();
  }
  d.close();
  if (dir == "/") out.push_back({"proc", true, 0});
  // Sort by name.
  for (size_t a = 1; a < out.size(); a++) {
    for (size_t b = a; b > 0 && out[b].name < out[b - 1].name; b--) std::swap(out[b], out[b - 1]);
  }
  return true;
}

File open(const String& path, const char* mode) {
  if (!g_mounted || is_virtual(path)) return File();
  return LittleFS.open(path, mode);
}

// ------------------------------------------------------------------ changes
static bool writable(const String& path, const char** err) {
  if (is_virtual(path) || path == "/") {
    *err = kReadOnly;
    return false;
  }
  if (!g_mounted) {
    *err = kNoFs;
    return false;
  }
  return true;
}

bool make_dir(const String& path, const char** err) {
  if (!writable(path, err)) return false;
  if (exists(path)) {
    *err = kExists;
    return false;
  }
  int slash = path.lastIndexOf('/');
  String parent = slash <= 0 ? "/" : path.substring(0, slash);
  if (!is_dir(parent)) {
    *err = exists(parent) ? kNotDir : kNoEnt;
    return false;
  }
  if (!LittleFS.mkdir(path)) {
    *err = kIoError;
    return false;
  }
  return true;
}

bool remove_dir(const String& path, const char** err) {
  if (!writable(path, err)) return false;
  if (!exists(path)) {
    *err = kNoEnt;
    return false;
  }
  if (!is_dir(path)) {
    *err = kNotDir;
    return false;
  }
  std::vector<Entry> kids;
  if (list(path, kids, err) && !kids.empty()) {
    *err = kNotEmpty;
    return false;
  }
  if (!LittleFS.rmdir(path)) {
    *err = kIoError;
    return false;
  }
  return true;
}

bool remove_file(const String& path, const char** err) {
  if (!writable(path, err)) return false;
  if (!exists(path)) {
    *err = kNoEnt;
    return false;
  }
  if (is_dir(path)) {
    *err = kIsDir;
    return false;
  }
  if (!LittleFS.remove(path)) {
    *err = kIoError;
    return false;
  }
  return true;
}

bool remove_tree(const String& path, const char** err) {
  if (!is_dir(path)) return remove_file(path, err);
  std::vector<Entry> kids;
  if (!list(path, kids, err)) return false;
  for (auto& k : kids) {
    if (!remove_tree(join(path, k.name), err)) return false;
  }
  return remove_dir(path, err);
}

bool rename(const String& from, const String& to, const char** err) {
  if (!writable(from, err) || !writable(to, err)) return false;
  if (!exists(from)) {
    *err = kNoEnt;
    return false;
  }
  if (exists(to)) {
    if (is_dir(to)) {
      *err = kIsDir;
      return false;
    }
    LittleFS.remove(to);  // like mv: replace an existing file
  }
  if (!LittleFS.rename(from, to)) {
    *err = kIoError;
    return false;
  }
  return true;
}

bool write_text(const String& path, const char* text) {
  File f = open(path, "w");
  if (!f) return false;
  f.print(text);
  f.close();
  return true;
}

// ------------------------------------------------------------------ setup
static void ensure_dir(const char* path) {
  if (!LittleFS.exists(path)) LittleFS.mkdir(path);
}

bool begin() {
  g_mounted = hal::fs_begin();
  if (!g_mounted) return false;

  for (const char* d : {"/etc", "/home", "/root", "/tmp", "/var", "/var/log"}) ensure_dir(d);

  // /tmp starts empty on every boot, like a tmpfs.
  const char* err;
  std::vector<Entry> kids;
  if (list("/tmp", kids, &err)) {
    for (auto& k : kids) remove_tree(join("/tmp", k.name), &err);
  }

  // Default files, created once. Users may edit them afterwards.
  if (!LittleFS.exists("/etc/hostname")) write_text("/etc/hostname", MINILINUX_HOSTNAME "\n");
  if (!LittleFS.exists("/etc/os-release")) {
    write_text("/etc/os-release",
               "PRETTY_NAME=\"" MINILINUX_NAME " " MINILINUX_VERSION " (Debian-like)\"\n"
               "NAME=\"" MINILINUX_NAME "\"\n"
               "VERSION_ID=\"" MINILINUX_VERSION "\"\n"
               "ID=minilinux\n"
               "ID_LIKE=debian\n");
  }
  if (!LittleFS.exists("/etc/motd")) {
    write_text("/etc/motd",
               "Welcome to MiniLinux, a small Linux-like shell for ESP32/ESP8266.\n"
               "Files you create are kept when the board restarts (except in /tmp).\n");
  }
  if (!LittleFS.exists("/root/README.txt")) {
    write_text("/root/README.txt",
               "Hello! This is your home folder.\n"
               "\n"
               "Things to try:\n"
               "  ls /                      see the top-level folders\n"
               "  cat /proc/cpuinfo         information about the chip\n"
               "  echo hello > note.txt     write a file\n"
               "  cat note.txt              read it back\n"
               "  mkdir projects            make a folder\n"
               "  df                        free space on the board\n"
               "  help                      every command\n"
               "\n"
               "Power:\n"
               "  reboot now                restart the board\n"
               "  shutdown / halt           power off (sleeps until you press RESET)\n");
  }
  return true;
}

}  // namespace vfs
