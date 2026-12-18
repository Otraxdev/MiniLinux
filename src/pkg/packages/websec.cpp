// gobuster and nikto: small web-recon tools for your own or authorized hosts.
// gobuster asks for a list of paths and reports which ones exist (by status code);
// nikto fetches a target and flags common sensitive paths and missing security
// headers. Both are rate-limited and bounded. Our own compressed versions -- they
// only look (GET/HEAD), never try to exploit anything. Use only where you have
// permission.
#include "../../hal/net_compat.h"  // Arduino network headers first

#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <string.h>

#include <vector>

#include "../../shell/session.h"
#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "list.h"

extern const uint8_t kCaBundleStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t kCaBundleEnd[] asm("_binary_x509_crt_bundle_end");

namespace {

constexpr int kRateMs = 80;        // pause between requests: stay polite
constexpr int kMaxRequests = 600;  // hard cap on a run

struct Resp {
  int code = -1;
  int size = -1;
  String location, server, extra;
};

// Issues one request (no redirect following, so 301/302/403 are visible).
Resp request(const String& url, const char* method, bool want_headers) {
  Resp r;
  bool https = url.startsWith("https://");
  NetworkClientSecure* secure = nullptr;
  NetworkClient* plain = nullptr;
  HTTPClient client;
  client.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  client.useHTTP10(true);
  client.setTimeout(8000);
  client.setConnectTimeout(6000);
  client.setUserAgent("gobuster/minilinux");
  static const char* keys[] = {"Location", "Server", "Content-Length", "WWW-Authenticate"};
  if (want_headers) client.collectHeaders(keys, 4);
  bool ok;
  if (https) {
    secure = new NetworkClientSecure();
    secure->setCACertBundle(kCaBundleStart, kCaBundleEnd - kCaBundleStart);
    ok = client.begin(*secure, url);
  } else {
    plain = new NetworkClient();
    ok = client.begin(*plain, url);
  }
  if (!ok) {
    delete secure;
    delete plain;
    r.extra = "bad URL";
    return r;
  }
  r.code = client.sendRequest(method);
  if (r.code > 0) {
    r.size = client.getSize();
    if (want_headers) {
      r.location = client.header("Location");
      r.server = client.header("Server");
      if (client.header("WWW-Authenticate").length()) r.extra = "auth required";
    }
  }
  client.end();
  delete secure;
  delete plain;
  return r;
}

String base_url(const char* arg) {
  String u = arg;
  u.trim();
  if (!u.startsWith("http://") && !u.startsWith("https://")) u = "http://" + u;
  while (u.endsWith("/")) u.remove(u.length() - 1);
  return u;
}

bool aborted(Context& ctx) {
  if (ctx.term.available() > 0) {
    int k = term::read_key(ctx.term, 1);
    if (k == term::ctrl('c') || k == term::kGone) return true;
  }
  return !ctx.term.connected();
}

// A small built-in path list for gobuster when no -w wordlist is given.
const char* kCommonPaths[] = {
    "admin", "administrator", "login", "logout", "dashboard", "config", "config.php",
    "wp-admin", "wp-login.php", "phpmyadmin", "api", "api/v1", "backup", "backup.zip",
    "test", "tests", "dev", "old", "tmp", "uploads", "images", "img", "css", "js",
    "assets", "static", "server-status", "status", "health", "metrics", "robots.txt",
    "sitemap.xml", ".git", ".git/HEAD", ".env", ".htaccess", "web.config", "readme",
    "README.md", "LICENSE", "db", "database", "sql", "users", "user", "account",
};

}  // namespace

int cmd_gobuster(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* target = nullptr;
  const char* wordlist = nullptr;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "dir") || !strcmp(argv[i], "dns")) continue;  // mode word (dir only)
    else if ((!strcmp(argv[i], "-u") || !strcmp(argv[i], "--url")) && i + 1 < argc) target = argv[++i];
    else if ((!strcmp(argv[i], "-w") || !strcmp(argv[i], "--wordlist")) && i + 1 < argc) wordlist = argv[++i];
    else if (argv[i][0] != '-' && !target) target = argv[i];
    else if (argv[i][0] == '-') {
      o.print("usage: gobuster dir -u URL [-w WORDLIST]\r\n"
              "  Finds paths that exist on a web server. Only scan hosts you are allowed to.\r\n");
      return 2;
    }
  }
  if (!target) {
    o.print("usage: gobuster dir -u URL [-w WORDLIST]\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("gobuster: no network connection\r\n");
    return 1;
  }

  std::vector<String> words;
  if (wordlist) {
    String wp = vfs::resolve(ctx.session.cwd(), wordlist);
    File f = vfs::open(wp, "r");
    if (!f) {
      o.printf("gobuster: cannot open wordlist %s\r\n", wordlist);
      return 1;
    }
    while (f.available() && (int)words.size() < kMaxRequests) {
      String line = f.readStringUntil('\n');
      line.trim();
      if (line.length() && line[0] != '#') words.push_back(line);
    }
    f.close();
  } else {
    for (auto p : kCommonPaths) words.push_back(p);
  }

  String base = base_url(target);
  o.print("===============================================================\r\n");
  o.printf("Gobuster (MiniLinux)\r\n[+] Url:          %s\r\n", base.c_str());
  o.printf("[+] Method:       GET\r\n[+] Words:        %u\r\n", (unsigned)words.size());
  o.print("===============================================================\r\n");

  int found = 0, done = 0;
  bool stop = false;
  for (auto& w : words) {
    if ((int)done >= kMaxRequests) break;
    if (aborted(ctx)) {
      stop = true;
      break;
    }
    String path = w.startsWith("/") ? w : ("/" + w);
    Resp r = request(base + path, "GET", true);
    done++;
    if (r.code > 0 && r.code != 404) {
      o.printf("/%-24s (Status: %d)", w.c_str(), r.code);
      if (r.size >= 0) o.printf(" [Size: %d]", r.size);
      if (r.location.length()) o.printf(" [--> %s]", r.location.c_str());
      if (r.extra.length()) o.printf(" [%s]", r.extra.c_str());
      o.print("\r\n");
      found++;
    }
    delay(kRateMs);
  }
  o.print("===============================================================\r\n");
  o.printf("Done: %d request%s, %d found%s\r\n", done, done == 1 ? "" : "s", found,
           stop ? " (aborted)" : "");
  return stop ? 130 : 0;
}

int cmd_nikto(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* target = nullptr;
  for (int i = 1; i < argc; i++) {
    if ((!strcmp(argv[i], "-h") || !strcmp(argv[i], "-host") || !strcmp(argv[i], "--host")) &&
        i + 1 < argc)
      target = argv[++i];
    else if (argv[i][0] != '-' && !target) target = argv[i];
    else if (argv[i][0] == '-') {
      o.print("usage: nikto -h URL   (checks a web server; only scan hosts you are allowed to)\r\n");
      return 2;
    }
  }
  if (!target) {
    o.print("usage: nikto -h URL\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("nikto: no network connection\r\n");
    return 1;
  }
  String base = base_url(target);
  o.print("- Nikto v-minilinux\r\n---------------------------------------------------------------\r\n");
  o.printf("+ Target:         %s\r\n", base.c_str());

  Resp root = request(base + "/", "GET", true);
  if (root.code <= 0) {
    o.printf("+ ERROR: could not reach the server (%s)\r\n",
             root.extra.length() ? root.extra.c_str() : "no response");
    return 1;
  }
  o.printf("+ Server:         %s\r\n", root.server.length() ? root.server.c_str() : "(not sent)");
  o.printf("+ Root (/):       HTTP %d\r\n", root.code);

  // Missing security headers (fetch returns them via collectHeaders in request()).
  // We re-request with a wider header set to inspect security headers.
  {
    HTTPClient c;
    NetworkClientSecure* secure = nullptr;
    NetworkClient* plain = nullptr;
    bool https = base.startsWith("https://");
    c.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    c.useHTTP10(true);
    c.setTimeout(8000);
    static const char* keys[] = {"X-Frame-Options", "X-Content-Type-Options",
                                 "Strict-Transport-Security", "Content-Security-Policy",
                                 "Set-Cookie"};
    c.collectHeaders(keys, 5);
    bool ok;
    if (https) {
      secure = new NetworkClientSecure();
      secure->setCACertBundle(kCaBundleStart, kCaBundleEnd - kCaBundleStart);
      ok = c.begin(*secure, base + "/");
    } else {
      plain = new NetworkClient();
      ok = c.begin(*plain, base + "/");
    }
    if (ok && c.GET() > 0) {
      if (!c.header("X-Frame-Options").length())
        o.print("+ Missing header: X-Frame-Options (clickjacking protection).\r\n");
      if (!c.header("X-Content-Type-Options").length())
        o.print("+ Missing header: X-Content-Type-Options (MIME-sniffing protection).\r\n");
      if (https && !c.header("Strict-Transport-Security").length())
        o.print("+ Missing header: Strict-Transport-Security (HSTS).\r\n");
      if (!c.header("Content-Security-Policy").length())
        o.print("+ Missing header: Content-Security-Policy.\r\n");
      String cookie = c.header("Set-Cookie");
      if (cookie.length()) {
        String low = cookie;
        low.toLowerCase();
        if (low.indexOf("httponly") < 0)
          o.print("+ Cookie set without the HttpOnly flag.\r\n");
      }
    }
    c.end();
    delete secure;
    delete plain;
  }

  // Interesting paths (sensitive files and common admin endpoints).
  struct Check {
    const char* path;
    const char* note;
  };
  const Check checks[] = {
      {"/robots.txt", "robots.txt present (lists paths)"},
      {"/.git/HEAD", "exposed .git repository (source code leak)"},
      {"/.env", "exposed .env file (may hold secrets)"},
      {"/server-status", "Apache server-status page exposed"},
      {"/phpinfo.php", "phpinfo() page exposed"},
      {"/.htaccess", ".htaccess readable"},
      {"/backup.zip", "backup archive present"},
      {"/admin/", "admin area present"},
      {"/wp-login.php", "WordPress login present"},
      {"/xmlrpc.php", "WordPress xmlrpc present"},
      {"/.well-known/security.txt", "security.txt present"},
      {"/config.php", "config.php present"},
  };
  int findings = 0, done = 0;
  bool stop = false;
  for (auto& ch : checks) {
    if (aborted(ctx)) {
      stop = true;
      break;
    }
    Resp r = request(base + ch.path, "GET", false);
    done++;
    if (r.code == 200 || r.code == 403 || r.code == 301 || r.code == 302) {
      o.printf("+ %s: %s (HTTP %d)\r\n", ch.path, ch.note, r.code);
      findings++;
    }
    delay(kRateMs);
  }
  o.print("---------------------------------------------------------------\r\n");
  o.printf("+ %d item%s reported, %d path%s checked%s\r\n", findings, findings == 1 ? "" : "s", done,
           done == 1 ? "" : "s", stop ? " (aborted)" : "");
  return stop ? 130 : 0;
}
