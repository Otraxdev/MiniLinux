#include "index.h"

#include <string.h>

namespace pkg {
namespace {

bool name_chars(const char* s, size_t max, bool (*ok)(char)) {
  size_t n = strlen(s);
  if (n == 0 || n > max) return false;
  for (size_t i = 0; i < n; i++)
    if (!ok(s[i])) return false;
  return true;
}

bool pkg_char(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; }
bool file_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
         c == '.' || c == '-';
}
bool version_char(char c) { return file_char(c) || c == '+' || c == '~'; }

int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool parse_hex32(const String& s, uint8_t out[32]) {
  if (s.length() != 64) return false;
  for (int i = 0; i < 32; i++) {
    int hi = hex_val(s[2 * i]), lo = hex_val(s[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = (uint8_t)(hi << 4 | lo);
  }
  return true;
}

bool parse_size(const String& s, size_t* out) {
  if (s.length() == 0 || s.length() > 9) return false;
  size_t v = 0;
  for (size_t i = 0; i < s.length(); i++) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + (s[i] - '0');
  }
  *out = v;
  return true;
}

// Splits "a b c" into at most `max` words; returns how many.
int words(const String& s, String* out, int max) {
  int n = 0, i = 0, len = s.length();
  while (i < len && n < max) {
    while (i < len && s[i] == ' ') i++;
    if (i >= len) break;
    int j = i;
    while (j < len && s[j] != ' ') j++;
    out[n++] = s.substring(i, j);
    i = j;
  }
  return n;
}

// Why the package can't be offered, or nullptr if it is fine.
const char* check(const OnlinePackage& p) {
  if (!valid_package_name(p.name.c_str())) return "bad name";
  if (!name_chars(p.version.c_str(), 24, version_char)) return "bad version";
  if (p.summary.length() == 0 || p.summary.length() > 100) return "bad summary";
  if (p.kind == "builtin") return p.files.empty() && p.commands.empty() ? nullptr : "built-in with files";
  if (p.kind != "python") return "unknown kind";
  if (p.files.empty() || p.commands.empty()) return "no files or commands";
  if (p.files.size() > 8 || p.commands.size() > 8) return "too many files or commands";
  for (auto& f : p.files) {
    if (!valid_file_name(f.name.c_str())) return "bad file name";
    if (f.size > kMaxFileBytes) return "file too large";
  }
  for (size_t i = 0; i < p.files.size(); i++)
    for (size_t j = i + 1; j < p.files.size(); j++)
      if (p.files[i].name == p.files[j].name) return "duplicate file";
  for (auto& c : p.commands) {
    if (!valid_package_name(c.name.c_str())) return "bad command name";
    bool found = false;
    for (auto& f : p.files) found |= f.name == c.file;
    if (!found) return "command uses a file not in the package";
  }
  return nullptr;
}

void note(String* err, const String& name, const char* why) {
  if (!err) return;
  if (err->length()) *err += "; ";
  *err += "skipped '" + name + "': " + why;
}

}  // namespace

bool valid_package_name(const char* s) { return name_chars(s, 32, pkg_char); }

bool valid_file_name(const char* s) {
  return name_chars(s, 32, file_char) && strcmp(s, ".") != 0 && strcmp(s, "..") != 0;
}

const OnlinePackage* find_online(const Index& idx, const char* name) {
  for (auto& p : idx.packages)
    if (p.name == name) return &p;
  return nullptr;
}

bool parse_index(const char* text, size_t len, Index& out, String* err) {
  out = Index();
  if (err) *err = "";
  auto reject = [&](const char* why) {
    out = Index();
    if (err) *err = why;
    return false;
  };
  if (len > kMaxIndexBytes) return reject("package list too large");
  if (memchr(text, 0, len)) return reject("package list contains binary data");

  std::vector<String> seen;  // every package name, also the skipped ones (duplicate check)
  OnlinePackage cur;
  bool in_pkg = false, bad_field = false, header = false;
  size_t pos = 0;
  while (pos < len) {
    const char* nl = (const char*)memchr(text + pos, '\n', len - pos);
    size_t end = nl ? (size_t)(nl - text) : len;
    String line(text + pos, end - pos);
    pos = end + 1;
    if (line.endsWith("\r")) line.remove(line.length() - 1);
    if (!header) {
      if (line != "minilinux-packages 1") return reject("not a MiniLinux package list (version 1)");
      header = true;
      continue;
    }
    if (line.length() == 0 || line[0] == '#') continue;
    int sp = line.indexOf(' ');
    String key = sp < 0 ? line : line.substring(0, sp);
    String val = sp < 0 ? String() : line.substring(sp + 1);

    if (!in_pkg) {
      if (key == "serial") {
        size_t v;
        if (!parse_size(val, &v) || v == 0) return reject("bad serial");
        out.serial = (uint32_t)v;
      } else if (key == "package") {
        for (auto& n : seen)
          if (n == val) return reject("duplicate package in list");
        seen.push_back(val);
        cur = OnlinePackage();
        cur.name = val;
        in_pkg = true;
        bad_field = false;
      } else if (key == "end") {
        return reject("'end' without 'package'");
      }
      continue;  // unknown top-level keys: ignored (newer list format)
    }

    if (key == "package") return reject("'package' inside a package (missing 'end')");
    if (key == "end") {
      const char* why = bad_field ? "malformed line" : check(cur);
      if (why)
        note(err, cur.name, why);
      else
        out.packages.push_back(cur);
      in_pkg = false;
    } else if (key == "version") {
      cur.version = val;
    } else if (key == "kind") {
      cur.kind = val;
    } else if (key == "summary") {
      cur.summary = val;
    } else if (key == "command") {
      String w[3];
      if (words(val, w, 3) != 2) bad_field = true;
      cur.commands.push_back({w[0], w[1]});
    } else if (key == "file") {
      String w[4];
      OnlineFile f;
      if (words(val, w, 4) != 3 || !parse_size(w[1], &f.size) || !parse_hex32(w[2], f.sha256))
        bad_field = true;
      f.name = w[0];
      cur.files.push_back(f);
    }
    // other keys inside a package: ignored (newer list format)
  }
  if (!header) return reject("empty package list");
  if (in_pkg) note(err, cur.name, "missing 'end'");
  if (out.serial == 0) return reject("missing serial");
  return true;
}

}  // namespace pkg
