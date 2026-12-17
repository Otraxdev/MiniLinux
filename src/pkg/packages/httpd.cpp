// httpd: serve a folder of files as a website to devices on your Wi-Fi.
#include <string.h>

#include "../../shell/session.h"
#include "../../vfs/vfs.h"
#include "../../web/server.h"
#include "list.h"

static void usage(Tty& o) {
  o.print(
      "usage: httpd [DIR] [-p PORT]   start serving DIR (default /root/www)\r\n"
      "       httpd stop              stop the web server\r\n"
      "       httpd status            show whether it is running\r\n"
      "\r\nServes .html, .css, .js, images and other files to anyone on your Wi-Fi.\r\n"
      "A folder without index.html shows a list of its files. Serves files only.\r\n");
}

int cmd_httpd(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  web::Server& s = web::server();

  const char* dir = nullptr;
  long port = 80;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "stop")) {
      if (!s.running()) {
        o.print("httpd: not running\r\n");
        return 1;
      }
      s.stop();
      o.print("httpd: stopped.\r\n");
      return 0;
    }
    if (!strcmp(argv[i], "status")) {
      if (s.running())
        o.printf("httpd: running on %s  serving %s  (%u request%s so far)\r\n", s.url().c_str(),
                 s.root().c_str(), (unsigned)s.hits(), s.hits() == 1 ? "" : "s");
      else
        o.print("httpd: not running\r\n");
      return 0;
    }
    if (!strcmp(argv[i], "-p") && i + 1 < argc) {
      char* end;
      port = strtol(argv[++i], &end, 10);
      if (*end || port < 1 || port > 65535) {
        o.printf("httpd: bad port '%s'\r\n", argv[i]);
        return 2;
      }
    } else if (argv[i][0] == '-') {
      usage(o);
      return 2;
    } else {
      dir = argv[i];
    }
  }

  // Default folder: /root/www, created on first use so `httpd` just works.
  String root;
  if (dir) {
    root = vfs::resolve(ctx.session.cwd(), dir);
  } else {
    root = "/root/www";
    if (!vfs::exists(root)) {
      const char* e = nullptr;
      vfs::make_dir(root, &e);
      vfs::write_text(root + "/index.html",
                      "<!doctype html><meta charset=utf-8><title>My MiniLinux site</title>\n"
                      "<h1>It works!</h1>\n<p>This page is served by my ESP32 running MiniLinux.</p>\n"
                      "<p>Edit <code>/root/www/index.html</code> with <code>nano</code> to change it.</p>\n");
      o.print("httpd: created /root/www with a starter index.html\r\n");
    }
  }

  String err;
  if (!s.start(root, (uint16_t)port, err)) {
    o.printf("httpd: %s\r\n", err.c_str());
    return 1;
  }
  o.printf("httpd: serving %s at %s\r\n", s.root().c_str(), s.url().c_str());
  o.printf("Open that address from any device on your Wi-Fi. `httpd stop` to stop.\r\n");
  return 0;
}
