// curl and wget: HTTP/HTTPS downloads (see http.cpp for the shared code).
#include <string.h>

#include "../../hal/board.h"
#include "../../hal/net_compat.h"
#include "../../shell/session.h"
#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "http.h"
#include "list.h"

namespace {

// Terminal output: \n -> \r\n.
class TermSink : public Print {
 public:
  explicit TermSink(Tty& t) : t_(t) {}
  size_t write(uint8_t c) override {
    if (c == '\n') t_.write('\r');
    return t_.write(c);
  }

 private:
  Tty& t_;
};

void wget_progress(Context& ctx, size_t got, int total) {
  static uint32_t last = 0;
  if (millis() - last < 250 && (total < 0 || (int)got < total)) return;
  last = millis();
  if (total > 0)
    ctx.term.printf("\r%3u%% [%u/%u bytes]", (unsigned)(got * 100 / total), (unsigned)got, (unsigned)total);
  else
    ctx.term.printf("\r[%u bytes]", (unsigned)got);
}

}  // namespace

int cmd_curl(Context& ctx, int argc, char** argv) {
  const char* url = nullptr;
  const char* out_file = nullptr;
  bool silent = false;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-o") && i + 1 < argc) out_file = argv[++i];
    else if (!strcmp(argv[i], "-s") || !strcmp(argv[i], "-L") || !strcmp(argv[i], "-sL")) {
      silent |= strchr(argv[i], 's') != nullptr;
    } else if (argv[i][0] == '-') {
      ctx.out.print("usage: curl [-s] [-o FILE] URL\r\n");
      return 2;
    } else url = argv[i];
  }
  if (!url) {
    ctx.out.print("curl: try 'curl https://example.com' or 'curl -o page.html URL'\r\n");
    return 2;
  }
  String u = http::fix_url(url);
  http::Result r;
  if (out_file) {
    String path = vfs::resolve(ctx.session.cwd(), out_file);
    File f = vfs::open(path, "w");
    if (!f) {
      ctx.out.printf("curl: (23) cannot write to '%s'\r\n", out_file);
      return 23;
    }
    r = http::get(ctx, u, f);
    f.close();
    if (r.sink_full && r.code > 0) {
      r.code = -2;
      r.error = "write failed (disk full?)";
    }
    if (r.code <= 0) {
      const char* e;
      vfs::remove_file(path, &e);  // don't leave an empty or partial file
    }
    if (r.code > 0 && !silent)
      ctx.out.printf("Saved %u bytes to %s (HTTP %d)\r\n", (unsigned)r.received, out_file, r.code);
  } else {
    TermSink sink(ctx.out);
    r = http::get(ctx, u, sink);
    if (r.code > 0) ctx.out.print("\r\n");
  }
  if (r.code <= 0) {
    ctx.out.printf("curl: %s: %s\r\n", u.c_str(), r.error.c_str());
    return 7;
  }
  if (r.code >= 400 && !silent) ctx.out.printf("curl: server answered HTTP %d\r\n", r.code);
  return r.code >= 400 ? 22 : 0;
}

int cmd_wget(Context& ctx, int argc, char** argv) {
  const char* url = nullptr;
  const char* out_file = nullptr;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-O") && i + 1 < argc) out_file = argv[++i];
    else if (argv[i][0] == '-') {
      ctx.out.print("usage: wget [-O FILE] URL\r\n");
      return 2;
    } else url = argv[i];
  }
  if (!url) {
    ctx.out.print("wget: missing URL\r\nusage: wget [-O FILE] URL\r\n");
    return 1;
  }
  String u = http::fix_url(url);
  String name = out_file;
  if (!out_file) {
    String p = u.substring(u.indexOf("//") + 2);
    int slash = p.indexOf('/');
    p = slash < 0 ? "" : p.substring(slash + 1);
    int q = p.indexOf('?');
    if (q >= 0) p = p.substring(0, q);
    name = vfs::basename("/" + p);
    if (!name.length()) name = "index.html";
  }
  String path = vfs::resolve(ctx.session.cwd(), name.c_str());
  ctx.term.printf("Connecting to %s ...\r\n", u.c_str());
  File f = vfs::open(path, "w");
  if (!f) {
    ctx.out.printf("wget: %s: cannot write here\r\n", name.c_str());
    return 3;
  }
  ctx.term.printf("Saving to: '%s'\r\n", name.c_str());
  http::Result r = http::get(ctx, u, f, wget_progress);
  f.close();
  ctx.term.print("\r\n");
  if (r.sink_full && r.code > 0) {
    r.code = -2;
    r.error = "write failed (disk full?)";
  }
  if (r.code <= 0 || r.code >= 400) {
    const char* e;
    vfs::remove_file(path, &e);
    if (r.code <= 0) ctx.out.printf("wget: failed: %s.\r\n", r.error.c_str());
    else ctx.out.printf("ERROR %d.\r\n", r.code);
    return 8;
  }
  ctx.out.printf("'%s' saved [%u bytes]\r\n", name.c_str(), (unsigned)r.received);
  return 0;
}
