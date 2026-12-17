#include "../config.h"
#include "../hal/board.h"
#include "registry.h"

void format_uptime(char* buf, size_t size);  // system.cpp

// Our own ASCII art: a little microcontroller chip.
static const char* const kLogo[] = {
    "    | | | | |    ",
    "  .-+-+-+-+-+-.  ",
    "--|  MINI     |--",
    "--|   LINUX   |--",
    "--|  [_____]  |--",
    "  '-+-+-+-+-+-'  ",
    "    | | | | |    ",
    "                 ",
};

int cmd_neofetch(Context& ctx, int, char**) {
  char up[40];
  format_uptime(up, sizeof(up));
  char info[8][64];
  snprintf(info[0], 64, "\x1b[1;32m%s@%s\x1b[0m", MINILINUX_USER, MINILINUX_HOSTNAME);
  snprintf(info[1], 64, "--------------");
  snprintf(info[2], 64, "\x1b[1;36mOS:\x1b[0m %s %s", MINILINUX_NAME, MINILINUX_VERSION);
  snprintf(info[3], 64, "\x1b[1;36mHost:\x1b[0m %s (%s)", hal::chip_model(), hal::arch());
  snprintf(info[4], 64, "\x1b[1;36mCPU:\x1b[0m %u MHz", (unsigned)hal::cpu_mhz());
  if (hal::heap_total())
    snprintf(info[5], 64, "\x1b[1;36mMemory:\x1b[0m %u KB / %u KB",
             (unsigned)((hal::heap_total() - hal::heap_free()) / 1024),
             (unsigned)(hal::heap_total() / 1024));
  else
    snprintf(info[5], 64, "\x1b[1;36mMemory:\x1b[0m %u KB free", (unsigned)(hal::heap_free() / 1024));
  snprintf(info[6], 64, "\x1b[1;36mFlash:\x1b[0m %u MB", (unsigned)(hal::flash_size() / (1024 * 1024)));
  snprintf(info[7], 64, "\x1b[1;36mUptime:\x1b[0m %s", up);

  ctx.out.print("\r\n");
  for (int i = 0; i < 8; i++) {
    ctx.out.printf("\x1b[1;36m%s\x1b[0m   %s\r\n", kLogo[i], info[i]);
  }
  ctx.out.print("\r\n");
  return 0;
}
