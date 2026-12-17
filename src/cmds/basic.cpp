#include <string.h>

#include "../pkg/apt.h"
#include "../shell/session.h"
#include "registry.h"

int cmd_help(Context& ctx, int, char**) {
  size_t n;
  const Command* cmds = command_table(&n);
  ctx.out.print("MiniLinux built-in commands:\r\n\r\n");
  for (size_t i = 0; i < n; i++) {
    ctx.out.printf("  \x1b[1m%-10s\x1b[0m %s\r\n", cmds[i].name, cmds[i].summary);
  }
  size_t np;
  const pkg::Package* pk = pkg::all(&np);
  bool header = false;
  for (size_t i = 0; i < np; i++) {
    if (!pkg::installed(&pk[i])) continue;
    if (!header) {
      ctx.out.print("\r\nFrom installed packages:\r\n\r\n");
      header = true;
    }
    for (size_t c = 0; c < pk[i].command_count; c++)
      ctx.out.printf("  \x1b[1m%-10s\x1b[0m %s\r\n", pk[i].commands[c].name, pk[i].commands[c].summary);
  }
  ctx.out.print("\r\nMore tools: apt list, then apt install NAME.\r\n");
  ctx.out.print("\r\nKeys: Tab completes, Up/Down = history, Ctrl-C cancels, Ctrl-L clears.\r\n");
  return 0;
}

int cmd_echo(Context& ctx, int argc, char** argv) {
  int i = 1;
  bool newline = true;
  if (argc > 1 && strcmp(argv[1], "-n") == 0) {
    newline = false;
    i = 2;
  }
  for (; i < argc; i++) {
    ctx.out.print(argv[i]);
    if (i < argc - 1) ctx.out.print(' ');
  }
  if (newline) ctx.out.print("\r\n");
  return 0;
}

int cmd_clear(Context& ctx, int, char**) {
  ctx.out.print("\x1b[2J\x1b[H");
  return 0;
}

int cmd_history(Context& ctx, int, char**) {
  LineEditor& ed = ctx.session.editor();
  for (size_t i = 0; i < ed.history_count(); i++) {
    ctx.out.printf("%5u  %s\r\n", (unsigned)(i + 1), ed.history_at(i));
  }
  return 0;
}

int cmd_exit(Context& ctx, int, char**) {
  ctx.session.request_exit();
  return 0;
}

int cmd_true(Context&, int, char**) { return 0; }
int cmd_false(Context&, int, char**) { return 1; }
