#pragma once
// Linux-style filesystem view over LittleFS.
//   /            LittleFS root (kept across reboots)
//   /proc/...    virtual, read-only files generated on demand
// Paths given to these functions must be absolute and normalised (use resolve()).
#include <Arduino.h>
#include <FS.h>

#include <vector>

namespace vfs {

static const char kHome[] = "/root";

struct Entry {
  String name;
  bool dir;
  size_t size;
};

bool begin();     // mount, create the default folders, empty /tmp
bool mounted();

// Turns `path` (absolute, relative to cwd, or starting with ~) into a clean
// absolute path: no ".", "..", double or trailing slashes.
String resolve(const String& cwd, const char* path);
String basename(const String& path);
String join(const String& dir, const String& name);

bool exists(const String& path);
bool is_dir(const String& path);
bool is_virtual(const String& path);  // inside /proc (read-only)
size_t file_size(const String& path);

// Returns false and sets err (e.g. "No such file or directory") on failure.
bool list(const String& dir, std::vector<Entry>& out, const char** err);
bool read_virtual(const String& path, String& out);
File open(const String& path, const char* mode);  // real files only

bool make_dir(const String& path, const char** err);
bool remove_dir(const String& path, const char** err);
bool remove_file(const String& path, const char** err);
bool remove_tree(const String& path, const char** err);
bool rename(const String& from, const String& to, const char** err);
bool write_text(const String& path, const char* text);

}  // namespace vfs
