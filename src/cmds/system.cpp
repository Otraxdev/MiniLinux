#include <string.h>

#include "../config.h"
#include "../hal/board.h"
#include "registry.h"

static void print_kb(Tty& out, uint32_t bytes) {
  if (bytes == 0) out.printf("%11s", "?");
  else out.printf("%8u KB", (unsigned)(bytes / 1024));
}

int cmd_uname(Context& ctx, int argc, char** argv) {
  bool s = false, n = false, r = false, m = false;
  if (argc == 1) s = true;
  for (int i = 1; i < argc; i++) {
    if (argv[i][0] != '-') {
      ctx.out.printf("uname: extra operand '%s'\r\n", argv[i]);
      return 1;
    }
    for (const char* f = argv[i] + 1; *f; f++) {
      switch (*f) {
        case 'a': s = n = r = m = true; break;
        case 's': s = true; break;
        case 'n': n = true; break;
        case 'r': r = true; break;
        case 'm': m = true; break;
        default:
          ctx.out.printf("uname: invalid option -- '%c'\r\n", *f);
          return 1;
      }
    }
  }
  const char* parts[5];
  int count = 0;
  if (s) parts[count++] = MINILINUX_NAME;
  if (n) parts[count++] = MINILINUX_HOSTNAME;
  if (r) parts[count++] = MINILINUX_VERSION;
  if (m) {
    parts[count++] = hal::chip_model();
    parts[count++] = hal::arch();
  }
  for (int i = 0; i < count; i++) {
    ctx.out.print(parts[i]);
    ctx.out.print(i < count - 1 ? " " : "\r\n");
  }
  return 0;
}

void format_uptime(char* buf, size_t size) {
  uint64_t secs = hal::uptime_ms() / 1000;
  unsigned days = secs / 86400;
  unsigned h = (secs / 3600) % 24, m = (secs / 60) % 60, s = secs % 60;
  if (days > 0) snprintf(buf, size, "%u day%s, %02u:%02u:%02u", days, days == 1 ? "" : "s", h, m, s);
  else snprintf(buf, size, "%02u:%02u:%02u", h, m, s);
}

int cmd_uptime(Context& ctx, int, char**) {
  char buf[40];
  format_uptime(buf, sizeof(buf));
  ctx.out.printf("up %s\r\n", buf);
  return 0;
}

int cmd_free(Context& ctx, int, char**) {
  uint32_t total = hal::heap_total(), fr = hal::heap_free();
  ctx.out.printf("%17s%11s%11s%11s\r\n", "total", "used", "free", "min free");
  ctx.out.print("Mem:  ");
  print_kb(ctx.out, total);
  print_kb(ctx.out, total ? total - fr : 0);
  print_kb(ctx.out, fr);
  print_kb(ctx.out, hal::heap_min_free());
  ctx.out.print("\r\n");
  return 0;
}

int cmd_hostname(Context& ctx, int, char**) {
  ctx.out.print(MINILINUX_HOSTNAME "\r\n");
  return 0;
}

int cmd_whoami(Context& ctx, int, char**) {
  ctx.out.print(MINILINUX_USER "\r\n");
  return 0;
}

int cmd_reboot(Context& ctx, int, char**) {
  ctx.out.print("Rebooting...\r\n");
  ctx.out.flush();
  delay(200);
  hal::restart();
}
