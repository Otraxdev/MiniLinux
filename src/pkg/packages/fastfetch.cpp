// fastfetch: system information next to a logo.
#include "../../config.h"
#include "../../hal/board.h"
#include "../../hal/net_compat.h"
#include "../apt.h"
#include "list.h"

int cmd_fastfetch(Context& ctx, int, char**) {
  static const char* const kLogo[] = {
      " __  __  _      ",
      "|  \\/  || |     ",
      "| |\\/| || |     ",
      "| |  | || |___  ",
      "|_|  |_||_____| ",
      "                ",
      "  MiniLinux     ",
  };
  const int logo_rows = sizeof(kLogo) / sizeof(kLogo[0]);

  char lines[14][96];
  int n = 0;
  auto add = [&](const char* key, const char* fmt, auto... args) {
    char val[72];
    snprintf(val, sizeof(val), fmt, args...);
    if (key) snprintf(lines[n++], sizeof(lines[0]), "\x1b[1;36m%s\x1b[0m: %s", key, val);
    else snprintf(lines[n++], sizeof(lines[0]), "%s", val);
  };

  uint64_t up = hal::uptime_ms() / 1000;
  uint32_t ht = hal::heap_total(), hf = hal::heap_free();
  size_t ft = hal::fs_total(), fu = hal::fs_used();

  add(nullptr, "\x1b[1;36m%s\x1b[0m@\x1b[1;36m%s\x1b[0m", MINILINUX_USER, MINILINUX_HOSTNAME);
  add(nullptr, "%s", "------------------");
  add("OS", "%s %s (Debian-like)", MINILINUX_NAME, MINILINUX_VERSION);
  add("Host", "%s dev board", hal::chip_model());
  add("Kernel", "FreeRTOS / ESP-IDF %s", hal::sdk_version());
  add("Uptime", "%u hours, %u mins", (unsigned)(up / 3600), (unsigned)(up / 60 % 60));
  add("Packages", "%u (apt)", (unsigned)pkg::installed_count());
  add("Shell", "%s", MINILINUX_SHELL);
  add("Terminal", "%s", ctx.term.kind());
  add("CPU", "%s (%d) @ %u MHz", hal::chip_model(), hal::cpu_cores(), (unsigned)hal::cpu_mhz());
  add("Memory", "%u KiB / %u KiB (%u%%)", (unsigned)((ht - hf) / 1024), (unsigned)(ht / 1024),
      ht ? (unsigned)((ht - hf) * 100 / ht) : 0);
  add("Disk (/)", "%u KiB / %u KiB (%u%%) - littlefs", (unsigned)(fu / 1024), (unsigned)(ft / 1024),
      ft ? (unsigned)(fu * 100 / ft) : 0);
  if (WiFi.status() == WL_CONNECTED) {
    add("Local IP (wlan0)", "%s", WiFi.localIP().toString().c_str());
    add("Wi-Fi", "%s (%d dBm)", WiFi.SSID().c_str(), (int)WiFi.RSSI());
  } else {
    add("Wi-Fi", "%s", "not connected");
  }

  Tty& o = ctx.out;
  o.print("\r\n");
  int total = max(n, logo_rows) + 2;
  for (int i = 0; i < total; i++) {
    o.printf("\x1b[1;32m%s\x1b[0m  ", i < logo_rows ? kLogo[i] : "                ");
    if (i < n) {
      o.print(lines[i]);
    } else if (i == n + 1) {
      for (int c = 0; c < 8; c++) o.printf("\x1b[4%dm   ", c);
      o.print("\x1b[0m");
    }
    o.print("\r\n");
  }
  return 0;
}
