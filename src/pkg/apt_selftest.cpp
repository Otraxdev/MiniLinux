// Hidden `apttest` command, only in the esp32-c6-apttest build: runs the package
// security code on files copied to the board, so it can be tested on hardware.
#ifdef MINILINUX_APT_TEST
#include <string.h>

#include "../shell/context.h"
#include "../shell/session.h"
#include "../vfs/vfs.h"
#include "apt_keys.h"
#include "index.h"
#include "online.h"
#include "sshsig.h"

static bool read_all(Context& ctx, const char* arg, String& out) {
  File f = vfs::open(vfs::resolve(ctx.session.cwd(), arg), "r");
  if (!f) return false;
  out = f.readString();
  f.close();
  return true;
}

int cmd_apttest(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  if (argc == 4 && !strcmp(argv[1], "sig")) {
    String msg, sig, err;
    if (!read_all(ctx, argv[2], msg) || !read_all(ctx, argv[3], sig)) {
      o.print("cannot read file\r\n");
      return 1;
    }
    bool ok = sshsig::verify((const uint8_t*)msg.c_str(), msg.length(), sig.c_str(), sig.length(),
                             "minilinux-apt", pkg::kTrustedKeys, pkg::kTrustedKeyCount, &err);
    o.printf(ok ? "OK\r\n" : "FAIL: %s\r\n", err.c_str());
    return ok ? 0 : 1;
  }
  if (argc == 3 && !strcmp(argv[1], "index")) {
    String text, err;
    if (!read_all(ctx, argv[2], text)) {
      o.print("cannot read file\r\n");
      return 1;
    }
    pkg::Index idx;
    if (!pkg::parse_index(text.c_str(), text.length(), idx, &err)) {
      o.printf("REJECT: %s\r\n", err.c_str());
      return 1;
    }
    o.printf("serial %u\r\n", (unsigned)idx.serial);
    for (auto& p : idx.packages)
      o.printf("pkg %s %s %s cmds=%u files=%u\r\n", p.name.c_str(), p.version.c_str(), p.kind.c_str(),
               (unsigned)p.commands.size(), (unsigned)p.files.size());
    if (err.length()) o.printf("notes: %s\r\n", err.c_str());
    return 0;
  }
  if (argc == 3 && !strcmp(argv[1], "url")) {
    pkg::online::set_url(argv[2]);
    o.printf("package URL: %s\r\n", pkg::online::url().c_str());
    return 0;
  }
  o.print("usage: apttest sig MSGFILE SIGFILE | apttest index FILE | apttest url URL\r\n");
  return 2;
}
#endif
