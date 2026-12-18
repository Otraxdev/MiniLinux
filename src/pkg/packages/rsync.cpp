// rsync: copy and keep folders in sync on the board's own filesystem. A local-only
// subset of the real rsync (no remote host, no daemon, no ssh): -a/-r recurse,
// -v verbose, -n dry run, --delete remove extra files. Files are copied when missing
// or a different size (LittleFS keeps no modification time to compare).
#include <Arduino.h>
#include <string.h>

#include <vector>

#include "../../shell/session.h"
#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "list.h"

namespace {

struct Opts {
  bool recurse = false, verbose = false, dry = false, del = false;
  int copied = 0, skipped = 0, deleted = 0;
  Tty* o = nullptr;
};

bool copy_file(const String& src, const String& dst, Opts& op, String* err) {
  if (vfs::exists(dst) && vfs::file_size(dst) == vfs::file_size(src)) {
    op.skipped++;
    return true;  // same size: assume unchanged
  }
  if (op.dry) {
    op.copied++;
    return true;
  }
  File in = vfs::open(src, "r");
  if (!in) { *err = "cannot read " + src; return false; }
  File out = vfs::open(dst, "w");
  if (!out) { in.close(); *err = "cannot create " + dst; return false; }
  uint8_t buf[1024];
  int n;
  bool ok = true;
  while ((n = in.read(buf, sizeof(buf))) > 0)
    if (out.write(buf, n) != (size_t)n) { ok = false; break; }
  in.close();
  out.close();
  if (!ok) { *err = "write failed (disk full?)"; return false; }
  op.copied++;
  return true;
}

// Removes entries under dst_dir that are not present under src_dir (for --delete).
void delete_extra(const String& src_dir, const String& dst_dir, Opts& op) {
  std::vector<vfs::Entry> list;
  const char* e;
  if (!vfs::list(dst_dir, list, &e)) return;
  for (auto& it : list) {
    String s = vfs::join(src_dir, it.name);
    String d = vfs::join(dst_dir, it.name);
    if (!vfs::exists(s)) {
      if (op.verbose || op.dry) op.o->printf("deleting %s\r\n", d.c_str() + 1);
      if (!op.dry) {
        if (vfs::is_dir(d)) vfs::remove_tree(d, &e);
        else vfs::remove_file(d, &e);
      }
      op.deleted++;
    } else if (it.dir && vfs::is_dir(s)) {
      delete_extra(s, d, op);
    }
  }
}

bool sync_dir(const String& src, const String& dst, Opts& op, String* err) {
  const char* e;
  if (!op.dry && !vfs::exists(dst) && !vfs::make_dir(dst, &e)) {
    *err = String("cannot create ") + dst;
    return false;
  }
  std::vector<vfs::Entry> list;
  if (!vfs::list(src, list, &e)) { *err = String(e); return false; }
  for (auto& it : list) {
    String s = vfs::join(src, it.name);
    String d = vfs::join(dst, it.name);
    if (it.dir) {
      if (!op.recurse) continue;
      if (!sync_dir(s, d, op, err)) return false;
    } else {
      if (op.verbose || op.dry) op.o->printf("%s\r\n", d.c_str() + 1);
      if (!copy_file(s, d, op, err)) return false;
    }
  }
  if (op.del) delete_extra(src, dst, op);
  return true;
}

}  // namespace

int cmd_rsync(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  Opts op;
  op.o = &o;
  std::vector<const char*> paths;
  for (int i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (!strcmp(a, "--delete")) op.del = true;
    else if (!strcmp(a, "-n") || !strcmp(a, "--dry-run")) op.dry = true;
    else if (a[0] == '-' && a[1] != '-' && a[1]) {
      for (const char* c = a + 1; *c; c++) {
        if (*c == 'a' || *c == 'r') op.recurse = true;
        else if (*c == 'v') op.verbose = true;
        else if (*c == 'n') op.dry = true;
        else {
          o.printf("rsync: unknown option -%c\r\n", *c);
          return 2;
        }
      }
    } else if (a[0] == '-' && a[1] == '-') {
      o.printf("rsync: unknown option %s\r\n", a);
      return 2;
    } else {
      paths.push_back(a);
    }
  }
  if (paths.size() < 2) {
    o.print("usage: rsync [-a] [-v] [-n] [--delete] SRC... DEST   (local only)\r\n");
    return 2;
  }
  const char* dest = paths.back();
  paths.pop_back();

  String err;
  String destp = vfs::resolve(ctx.session.cwd(), dest);
  for (auto src : paths) {
    String srcp = vfs::resolve(ctx.session.cwd(), src);
    if (!vfs::exists(srcp)) {
      o.printf("rsync: link_stat \"%s\" failed: No such file or directory\r\n", src);
      continue;
    }
    if (vfs::is_dir(srcp)) {
      if (!op.recurse) {
        o.printf("rsync: skipping directory %s (use -a or -r)\r\n", src);
        continue;
      }
      size_t len = strlen(src);
      bool slash = len && (src[len - 1] == '/');
      // "dir/" copies the contents into DEST; "dir" copies the folder into DEST.
      String target = slash ? destp : vfs::join(destp, vfs::basename(srcp));
      // A target inside the source would copy into itself until the flash is full.
      if (target == srcp || target.startsWith(srcp == "/" ? srcp : srcp + "/")) {
        o.printf("rsync: %s is inside %s: that would copy it into itself\r\n", dest, src);
        return 1;
      }
      if (!sync_dir(srcp, target, op, &err)) {
        o.printf("rsync: %s\r\n", err.c_str());
        return 1;
      }
    } else {
      String target = vfs::is_dir(destp) ? vfs::join(destp, vfs::basename(srcp)) : destp;
      if (op.verbose || op.dry) o.printf("%s\r\n", target.c_str() + 1);
      if (!copy_file(srcp, target, op, &err)) {
        o.printf("rsync: %s\r\n", err.c_str());
        return 1;
      }
    }
  }
  o.printf("\r\nsent: %d file%s copied, %d up to date%s%s\r\n", op.copied, op.copied == 1 ? "" : "s",
           op.skipped, op.del ? (String(", ") + op.deleted + " deleted").c_str() : "",
           op.dry ? " (dry run, nothing changed)" : "");
  return 0;
}
