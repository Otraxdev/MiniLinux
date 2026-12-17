// tree: show the folders and files below a path.
#include <string.h>

#include "../../shell/session.h"
#include "../../vfs/vfs.h"
#include "list.h"

namespace {

struct Counts {
  unsigned dirs = 0, files = 0;
};

void walk(Tty& o, const String& path, const String& prefix, int depth, int max_depth, bool all,
          Counts& c) {
  if (max_depth && depth >= max_depth) return;
  std::vector<vfs::Entry> items;
  const char* err;
  if (!vfs::list(path, items, &err)) return;
  if (!all) {
    std::vector<vfs::Entry> shown;
    for (auto& e : items)
      if (e.name[0] != '.') shown.push_back(e);
    items.swap(shown);
  }
  for (size_t i = 0; i < items.size(); i++) {
    bool last = i + 1 == items.size();
    o.print(prefix);
    o.print(last ? "\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80 " : "\xe2\x94\x9c\xe2\x94\x80\xe2\x94\x80 ");
    if (items[i].dir) {
      o.printf("\x1b[1;34m%s\x1b[0m\r\n", items[i].name.c_str());
      c.dirs++;
      walk(o, vfs::join(path, items[i].name), prefix + (last ? "    " : "\xe2\x94\x82   "), depth + 1,
           max_depth, all, c);
    } else {
      o.printf("%s\r\n", items[i].name.c_str());
      c.files++;
    }
  }
}

}  // namespace

int cmd_tree(Context& ctx, int argc, char** argv) {
  const char* target = ".";
  int max_depth = 0;
  bool all = false;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-a")) all = true;
    else if (!strcmp(argv[i], "-L") && i + 1 < argc) max_depth = atoi(argv[++i]);
    else if (argv[i][0] == '-') {
      ctx.out.print("usage: tree [-a] [-L LEVEL] [FOLDER]\r\n");
      return 1;
    } else target = argv[i];
  }
  String path = vfs::resolve(ctx.session.cwd(), target);
  if (!vfs::is_dir(path)) {
    ctx.out.printf("%s [error opening dir]\r\n", target);
    return 1;
  }
  ctx.out.printf("\x1b[1;34m%s\x1b[0m\r\n", target);
  Counts c;
  walk(ctx.out, path, "", 0, max_depth, all, c);
  ctx.out.printf("\r\n%u director%s, %u file%s\r\n", c.dirs, c.dirs == 1 ? "y" : "ies", c.files,
                 c.files == 1 ? "" : "s");
  return 0;
}
