// File commands: ls cd pwd cat mkdir rmdir rm touch cp mv df
#include <string.h>

#include "../hal/board.h"
#include "../shell/session.h"
#include "../vfs/vfs.h"
#include "registry.h"

static String path_of(Context& ctx, const char* arg) {
  return vfs::resolve(ctx.session.cwd(), arg);
}

// Splits "-la" style flags off the front. Returns false on an unknown flag.
static bool parse_flags(Context& ctx, const char* cmd, int& argc, char**& argv, const char* allowed,
                        bool* seen /* indexed by position in allowed */) {
  int i = 1;
  for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
    if (!strcmp(argv[i], "--")) {
      i++;
      break;
    }
    for (const char* f = argv[i] + 1; *f; f++) {
      const char* p = strchr(allowed, *f);
      if (!p) {
        ctx.out.printf("%s: invalid option -- '%c'\r\n", cmd, *f);
        return false;
      }
      seen[p - allowed] = true;
    }
  }
  argv += i - 1;  // argv[0] stays meaningless, operands start at argv[1]
  argc -= i - 1;
  return true;
}

// Terminal output: turn \n into \r\n. File output (FileTty) strips the \r again.
static void put_text(Tty& out, const uint8_t* buf, size_t n) {
  size_t start = 0;
  for (size_t i = 0; i < n; i++) {
    if (buf[i] == '\n') {
      if (i > start) out.write(buf + start, i - start);
      out.write((const uint8_t*)"\r\n", 2);
      start = i + 1;
    }
  }
  if (n > start) out.write(buf + start, n - start);
}

// ------------------------------------------------------------------ pwd / cd
int cmd_pwd(Context& ctx, int, char**) {
  ctx.out.printf("%s\r\n", ctx.session.cwd().c_str());
  return 0;
}

int cmd_cd(Context& ctx, int argc, char** argv) {
  if (argc > 2) {
    ctx.out.print("cd: too many arguments\r\n");
    return 1;
  }
  String target;
  if (argc == 1) {
    target = vfs::kHome;
  } else if (!strcmp(argv[1], "-")) {
    target = ctx.session.prev_cwd();
    ctx.out.printf("%s\r\n", target.c_str());
  } else {
    target = path_of(ctx, argv[1]);
  }
  const char* label = argc > 1 ? argv[1] : target.c_str();
  if (!vfs::exists(target)) {
    ctx.out.printf("cd: %s: No such file or directory\r\n", label);
    return 1;
  }
  if (!vfs::is_dir(target)) {
    ctx.out.printf("cd: %s: Not a directory\r\n", label);
    return 1;
  }
  ctx.session.set_cwd(target);
  return 0;
}

// ------------------------------------------------------------------ ls
static void ls_long(Tty& out, const vfs::Entry& e) {
  out.printf("%s root root %8u ", e.dir ? "drwxr-xr-x" : "-rw-r--r--", (unsigned)e.size);
  if (e.dir) out.printf("\x1b[1;34m%s\x1b[0m\r\n", e.name.c_str());
  else out.printf("%s\r\n", e.name.c_str());
}

static void ls_columns(Tty& out, const std::vector<vfs::Entry>& items) {
  if (items.empty()) return;
  size_t width = 0;
  for (auto& e : items) width = max(width, (size_t)e.name.length());
  width += 2;
  size_t cols = max((size_t)1, (size_t)80 / width);
  size_t rows = (items.size() + cols - 1) / cols;
  for (size_t r = 0; r < rows; r++) {
    for (size_t c = 0; c < cols; c++) {
      size_t i = c * rows + r;  // fill down the columns, like ls
      if (i >= items.size()) break;
      const vfs::Entry& e = items[i];
      if (e.dir) out.printf("\x1b[1;34m%s\x1b[0m", e.name.c_str());
      else out.print(e.name);
      bool last = (c + 1) * rows + r >= items.size();
      if (!last) {
        for (size_t p = e.name.length(); p < width; p++) out.write(' ');
      }
    }
    out.print("\r\n");
  }
}

int cmd_ls(Context& ctx, int argc, char** argv) {
  bool f[2] = {false, false};  // l, a
  if (!parse_flags(ctx, "ls", argc, argv, "la", f)) return 2;
  bool longfmt = f[0], all = f[1];

  std::vector<String> targets;
  for (int i = 1; i < argc; i++) targets.push_back(argv[i]);
  if (targets.empty()) targets.push_back(".");

  int status = 0;
  // Files named on the command line are listed first, then each folder.
  std::vector<vfs::Entry> files;
  std::vector<String> dirs;
  for (auto& t : targets) {
    String p = path_of(ctx, t.c_str());
    if (!vfs::exists(p)) {
      ctx.out.printf("ls: cannot access '%s': No such file or directory\r\n", t.c_str());
      status = 2;
    } else if (vfs::is_dir(p)) {
      dirs.push_back(t);
    } else {
      files.push_back({t, false, vfs::file_size(p)});
    }
  }
  if (longfmt) {
    for (auto& e : files) ls_long(ctx.out, e);
  } else {
    ls_columns(ctx.out, files);
  }

  for (size_t d = 0; d < dirs.size(); d++) {
    std::vector<vfs::Entry> items;
    const char* err = "";
    if (!vfs::list(path_of(ctx, dirs[d].c_str()), items, &err)) {
      ctx.out.printf("ls: cannot open directory '%s': %s\r\n", dirs[d].c_str(), err);
      status = 2;
      continue;
    }
    if (!all) {
      std::vector<vfs::Entry> shown;
      for (auto& e : items)
        if (e.name[0] != '.') shown.push_back(e);
      items.swap(shown);
    }
    if (targets.size() > 1) {
      if (d > 0 || !files.empty()) ctx.out.print("\r\n");
      ctx.out.printf("%s:\r\n", dirs[d].c_str());
    }
    if (longfmt) {
      ctx.out.printf("total %u\r\n", (unsigned)items.size());
      for (auto& e : items) ls_long(ctx.out, e);
    } else {
      ls_columns(ctx.out, items);
    }
  }
  return status;
}

// ------------------------------------------------------------------ cat
int cmd_cat(Context& ctx, int argc, char** argv) {
  if (argc < 2) {
    ctx.out.print("usage: cat FILE...\r\n");
    return 1;
  }
  int status = 0;
  for (int i = 1; i < argc; i++) {
    String p = path_of(ctx, argv[i]);
    if (!vfs::exists(p)) {
      ctx.out.printf("cat: %s: No such file or directory\r\n", argv[i]);
      status = 1;
      continue;
    }
    if (vfs::is_dir(p)) {
      ctx.out.printf("cat: %s: Is a directory\r\n", argv[i]);
      status = 1;
      continue;
    }
    if (vfs::is_virtual(p)) {
      String text;
      vfs::read_virtual(p, text);
      put_text(ctx.out, (const uint8_t*)text.c_str(), text.length());
      continue;
    }
    File f = vfs::open(p, "r");
    uint8_t buf[256];
    while (f && f.available()) {
      size_t n = f.read(buf, sizeof(buf));
      if (!n) break;
      put_text(ctx.out, buf, n);
    }
    f.close();
  }
  return status;
}

// ------------------------------------------------------------------ mkdir / rmdir
int cmd_mkdir(Context& ctx, int argc, char** argv) {
  bool f[1] = {false};  // p
  if (!parse_flags(ctx, "mkdir", argc, argv, "p", f)) return 2;
  if (argc < 2) {
    ctx.out.print("usage: mkdir [-p] DIRECTORY...\r\n");
    return 1;
  }
  int status = 0;
  for (int i = 1; i < argc; i++) {
    String p = path_of(ctx, argv[i]);
    const char* err = "";
    if (f[0]) {
      // Create each missing level; existing folders are fine.
      int pos = 1;
      while (true) {
        int slash = p.indexOf('/', pos);
        String part = slash < 0 ? p : p.substring(0, slash);
        if (!vfs::exists(part) && !vfs::make_dir(part, &err)) {
          ctx.out.printf("mkdir: cannot create directory '%s': %s\r\n", argv[i], err);
          status = 1;
          break;
        }
        if (vfs::exists(part) && !vfs::is_dir(part)) {
          ctx.out.printf("mkdir: cannot create directory '%s': Not a directory\r\n", argv[i]);
          status = 1;
          break;
        }
        if (slash < 0) break;
        pos = slash + 1;
      }
    } else if (!vfs::make_dir(p, &err)) {
      ctx.out.printf("mkdir: cannot create directory '%s': %s\r\n", argv[i], err);
      status = 1;
    }
  }
  return status;
}

int cmd_rmdir(Context& ctx, int argc, char** argv) {
  if (argc < 2) {
    ctx.out.print("usage: rmdir DIRECTORY...\r\n");
    return 1;
  }
  int status = 0;
  for (int i = 1; i < argc; i++) {
    const char* err = "";
    if (!vfs::remove_dir(path_of(ctx, argv[i]), &err)) {
      ctx.out.printf("rmdir: failed to remove '%s': %s\r\n", argv[i], err);
      status = 1;
    }
  }
  return status;
}

// ------------------------------------------------------------------ rm / touch
int cmd_rm(Context& ctx, int argc, char** argv) {
  bool f[3] = {false, false, false};  // r, f, R
  if (!parse_flags(ctx, "rm", argc, argv, "rfR", f)) return 2;
  bool recursive = f[0] || f[2], force = f[1];
  if (argc < 2) {
    if (force) return 0;
    ctx.out.print("usage: rm [-rf] FILE...\r\n");
    return 1;
  }
  int status = 0;
  for (int i = 1; i < argc; i++) {
    String p = path_of(ctx, argv[i]);
    if (p == "/") {
      ctx.out.print("rm: it is dangerous to operate recursively on '/'\r\n");
      status = 1;
      continue;
    }
    if (!vfs::exists(p)) {
      if (!force) {
        ctx.out.printf("rm: cannot remove '%s': No such file or directory\r\n", argv[i]);
        status = 1;
      }
      continue;
    }
    const char* err = "";
    bool ok;
    if (vfs::is_dir(p)) {
      if (!recursive) {
        ctx.out.printf("rm: cannot remove '%s': Is a directory\r\n", argv[i]);
        status = 1;
        continue;
      }
      if (ctx.session.cwd() == p || ctx.session.cwd().startsWith(p + "/")) {
        ctx.session.set_cwd(vfs::resolve(p, ".."));  // don't leave the shell in a deleted folder
      }
      ok = vfs::remove_tree(p, &err);
    } else {
      ok = vfs::remove_file(p, &err);
    }
    if (!ok) {
      ctx.out.printf("rm: cannot remove '%s': %s\r\n", argv[i], err);
      status = 1;
    }
  }
  return status;
}

int cmd_touch(Context& ctx, int argc, char** argv) {
  if (argc < 2) {
    ctx.out.print("usage: touch FILE...\r\n");
    return 1;
  }
  int status = 0;
  for (int i = 1; i < argc; i++) {
    String p = path_of(ctx, argv[i]);
    if (vfs::exists(p)) continue;  // no timestamps to update yet
    File f = vfs::open(p, "w");
    if (!f) {
      ctx.out.printf("touch: cannot touch '%s': %s\r\n", argv[i],
                     vfs::is_virtual(p) ? "Read-only file system" : "No such file or directory");
      status = 1;
      continue;
    }
    f.close();
  }
  return status;
}

// ------------------------------------------------------------------ cp / mv
// With exactly two operands the destination may be a file or a folder;
// with more, it must be a folder. Returns the final path for `src`.
static bool dest_for(Context& ctx, const char* cmd, const String& src, const String& dst_arg,
                     bool many, String& out) {
  String dst = path_of(ctx, dst_arg.c_str());
  if (vfs::is_dir(dst)) {
    out = vfs::join(dst, vfs::basename(src));
    return true;
  }
  if (many) {
    ctx.out.printf("%s: target '%s' is not a directory\r\n", cmd, dst_arg.c_str());
    return false;
  }
  out = dst;
  return true;
}

int cmd_cp(Context& ctx, int argc, char** argv) {
  if (argc < 3) {
    ctx.out.print("usage: cp SOURCE... DEST\r\n");
    return 1;
  }
  int status = 0;
  bool many = argc > 3;
  for (int i = 1; i < argc - 1; i++) {
    String src = path_of(ctx, argv[i]);
    if (!vfs::exists(src)) {
      ctx.out.printf("cp: cannot stat '%s': No such file or directory\r\n", argv[i]);
      status = 1;
      continue;
    }
    if (vfs::is_dir(src)) {
      ctx.out.printf("cp: -r not supported yet; omitting directory '%s'\r\n", argv[i]);
      status = 1;
      continue;
    }
    String dst;
    if (!dest_for(ctx, "cp", src, argv[argc - 1], many, dst)) return 1;
    if (dst == src) {
      ctx.out.printf("cp: '%s' and '%s' are the same file\r\n", argv[i], argv[argc - 1]);
      status = 1;
      continue;
    }
    if (vfs::is_virtual(dst)) {
      ctx.out.printf("cp: cannot create regular file '%s': Read-only file system\r\n",
                     argv[argc - 1]);
      status = 1;
      continue;
    }
    File out = vfs::open(dst, "w");
    if (!out) {
      ctx.out.printf("cp: cannot create regular file '%s': No such file or directory\r\n",
                     argv[argc - 1]);
      status = 1;
      continue;
    }
    if (vfs::is_virtual(src)) {
      String text;
      vfs::read_virtual(src, text);
      out.print(text);
    } else {
      File in = vfs::open(src, "r");
      uint8_t buf[512];
      while (in && in.available()) {
        size_t n = in.read(buf, sizeof(buf));
        if (!n || out.write(buf, n) != n) {
          ctx.out.printf("cp: error writing '%s': No space left on device?\r\n", argv[argc - 1]);
          status = 1;
          break;
        }
      }
      in.close();
    }
    out.close();
  }
  return status;
}

int cmd_mv(Context& ctx, int argc, char** argv) {
  if (argc < 3) {
    ctx.out.print("usage: mv SOURCE... DEST\r\n");
    return 1;
  }
  int status = 0;
  bool many = argc > 3;
  for (int i = 1; i < argc - 1; i++) {
    String src = path_of(ctx, argv[i]);
    if (!vfs::exists(src)) {
      ctx.out.printf("mv: cannot stat '%s': No such file or directory\r\n", argv[i]);
      status = 1;
      continue;
    }
    String dst;
    if (!dest_for(ctx, "mv", src, argv[argc - 1], many, dst)) return 1;
    if (dst == src) continue;
    if (dst.startsWith(src + "/")) {
      ctx.out.printf("mv: cannot move '%s' to a subdirectory of itself\r\n", argv[i]);
      status = 1;
      continue;
    }
    const char* err = "";
    if (!vfs::rename(src, dst, &err)) {
      ctx.out.printf("mv: cannot move '%s' to '%s': %s\r\n", argv[i], argv[argc - 1], err);
      status = 1;
      continue;
    }
    if (ctx.session.cwd() == src || ctx.session.cwd().startsWith(src + "/")) {
      ctx.session.set_cwd(dst + ctx.session.cwd().substring(src.length()));
    }
  }
  return status;
}

// ------------------------------------------------------------------ df
int cmd_df(Context& ctx, int argc, char** argv) {
  bool f[1] = {false};  // h
  if (!parse_flags(ctx, "df", argc, argv, "h", f)) return 2;
  if (!vfs::mounted()) {
    ctx.out.print("df: no filesystem mounted\r\n");
    return 1;
  }
  size_t total = hal::fs_total(), used = hal::fs_used();
  size_t avail = total > used ? total - used : 0;
  unsigned pct = total ? (unsigned)((used * 100 + total - 1) / total) : 0;
  if (f[0]) {
    ctx.out.printf("%-10s %6s %6s %6s %4s %s\r\n", "Filesystem", "Size", "Used", "Avail", "Use%",
                   "Mounted on");
    ctx.out.printf("%-10s %5uK %5uK %5uK %3u%% %s\r\n", "littlefs", (unsigned)(total / 1024),
                   (unsigned)(used / 1024), (unsigned)(avail / 1024), pct, "/");
    ctx.out.printf("%-10s %6s %6s %6s %4s %s\r\n", "proc", "0", "0", "0", "-", "/proc");
    return 0;
  } else {
    ctx.out.printf("%-10s %9s %6s %9s %4s %s\r\n", "Filesystem", "1K-blocks", "Used", "Available",
                   "Use%", "Mounted on");
    ctx.out.printf("%-10s %9u %6u %9u %3u%% %s\r\n", "littlefs", (unsigned)(total / 1024),
                   (unsigned)(used / 1024), (unsigned)(avail / 1024), pct, "/");
  }
  ctx.out.printf("%-10s %9s %6s %9s %4s %s\r\n", "proc", "0", "0", "0", "-", "/proc");
  return 0;
}
