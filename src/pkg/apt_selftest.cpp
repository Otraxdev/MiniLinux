// Hidden `apttest` command, only in the esp32-c6-apttest build: runs the package
// security code on files copied to the board, so it can be tested on hardware.
#ifdef MINILINUX_APT_TEST
#include <string.h>

#include "../shell/context.h"
#include "../shell/session.h"
#include "../vfs/vfs.h"
#include "apt_keys.h"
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
  o.print("usage: apttest sig MSGFILE SIGFILE\r\n");
  return 2;
}
#endif
