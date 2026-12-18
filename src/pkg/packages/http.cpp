#include "http.h"

#include <memory>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>

#include "../../hal/net_compat.h"
#include "../../term/terminal.h"

extern const uint8_t kCaBundleStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t kCaBundleEnd[] asm("_binary_x509_crt_bundle_end");

namespace http {

String fix_url(const char* u) {
  String url = u;
  url.trim();
  if (!url.startsWith("http://") && !url.startsWith("https://")) url = "http://" + url;
  return url;
}

// ------------------------------------------------------------------ URLs
static String origin_of(const String& url) {  // "https://host:port"
  int s = url.indexOf("//");
  if (s < 0) return "";
  int end = url.length();
  for (char c : {'/', '?', '#'}) {
    int at = url.indexOf(c, s + 2);
    if (at >= 0 && at < end) end = at;
  }
  return url.substring(0, end);
}

static String host_of(const String& url) {
  String o = origin_of(url);
  String h = o.substring(o.indexOf("//") + 2);
  int at = h.lastIndexOf('@');
  if (at >= 0) h = h.substring(at + 1);
  int colon = h.indexOf(':');
  if (colon >= 0) h = h.substring(0, colon);
  return h;
}

// Removes "." and ".." segments from an absolute path ("/a/./b/../c" -> "/a/c").
static String normalize_path(const String& path) {
  String out;
  int i = 0, n = path.length();
  while (i < n) {
    int j = path.indexOf('/', i + 1);
    if (j < 0) j = n;
    String seg = path.substring(i, j);  // starts with '/'
    if (seg == "/.") {
      if (j == n) out += "/";
    } else if (seg == "/..") {
      int cut = out.lastIndexOf('/');
      out = cut > 0 ? out.substring(0, cut) : String("");
      if (j == n) out += "/";
    } else {
      out += seg;
    }
    i = j;
  }
  return out.length() ? out : String("/");
}

String resolve(const String& base, const String& href_in) {
  String href = href_in;
  href.trim();
  int hash = href.indexOf('#');
  if (hash >= 0) href = href.substring(0, hash);
  if (!href.length()) return "";  // fragment-only: same page
  String lower = href;
  lower.toLowerCase();
  if (lower.startsWith("http://") || lower.startsWith("https://")) return href;
  if (href.startsWith("//")) return base.substring(0, base.indexOf("//")) + href;
  // Any other scheme (mailto:, javascript:, tel:, data: ...) can't be followed.
  int colon = href.indexOf(':');
  int slash = href.indexOf('/');
  if (colon > 0 && (slash < 0 || colon < slash)) return "";

  String origin = origin_of(base);
  if (!origin.length()) return "";
  String rest = base.substring(origin.length());
  int q = rest.indexOf('?');
  if (q >= 0) rest = rest.substring(0, q);
  int h = rest.indexOf('#');
  if (h >= 0) rest = rest.substring(0, h);
  if (!rest.length()) rest = "/";

  String query;
  q = href.indexOf('?');
  if (q >= 0) {
    query = href.substring(q);
    href = href.substring(0, q);
  }
  String path;
  if (!href.length()) path = rest;  // "?x=1"
  else if (href.startsWith("/")) path = href;
  else path = rest.substring(0, rest.lastIndexOf('/') + 1) + href;
  return origin + normalize_path(path) + query;
}

// ------------------------------------------------------------------ download
static bool is_redirect(int code) {
  return code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
}

Result get(Context& ctx, const String& url, Print& sink, Progress progress, const char* agent,
           bool https_only, const Headers* headers) {
  Result r;
  String cur = url;
  const String first_host = host_of(url);
  if (WiFi.status() != WL_CONNECTED) {
    r.error = "no network connection";
    return r;
  }
  for (int hop = 0; hop <= 5; hop++) {
    r.final_url = cur;
    if (https_only && !cur.startsWith("https://")) {
      r.code = -6;
      r.error = "refused: not https";
      return r;
    }
    // Resolve first, so "no DNS answer" isn't reported as "connection refused".
    String host = host_of(cur);
    IPAddress ip;
    // hostByName returns 1 on success and an error code (not 0) on failure.
    if (!host.length() || WiFi.hostByName(host.c_str(), ip) != 1 || ip == IPAddress()) {
      r.code = -1;
      r.error = "Could not resolve host: " + host;
      return r;
    }

    bool https = cur.startsWith("https://");
    // Declared before `client`, so freed after it: ~HTTPClient still calls stop() on them.
    std::unique_ptr<NetworkClientSecure> secure;
    std::unique_ptr<WiFiClient> plain;
    HTTPClient client;
    client.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);  // we follow them ourselves
    client.useHTTP10(true);  // no chunked bodies: we read the raw stream
    client.setTimeout(15000);
    client.setUserAgent(agent);
    const char* keys[] = {"Location", "Content-Type"};
    client.collectHeaders(keys, 2);
    bool ok;
    if (https) {
      secure.reset(new NetworkClientSecure());
      secure->setCACertBundle(kCaBundleStart, kCaBundleEnd - kCaBundleStart);
      ok = client.begin(*secure, cur);
    } else {
      plain.reset(new WiFiClient());
      ok = client.begin(*plain, cur);
    }

    // After begin(): it clears earlier headers.
    if (ok && headers && host == first_host)
      for (auto& h : *headers) client.addHeader(h.first, h.second);
    String next;
    if (!ok) {
      r.code = -1;
      r.error = "bad URL";
    } else {
      r.code = client.GET();
      if (r.code <= 0) {
        r.error = client.errorToString(r.code);
        if (secure && r.code == HTTPC_ERROR_CONNECTION_REFUSED)
          r.error = "SSL connection failed (certificate not trusted, or the server refused)";
      } else if (is_redirect(r.code) && client.header("Location").length()) {
        next = resolve(cur, client.header("Location"));
        if (!next.length()) r.error = "bad redirect";
      } else {
        r.content_type = client.header("Content-Type");
        r.total = client.getSize();
        NetworkClient* s = client.getStreamPtr();
        uint8_t buf[512];
        uint32_t last_data = millis();
        while (r.total < 0 || (int)r.received < r.total) {
          size_t avail = s->available();
          if (avail) {
            int n = s->readBytes(buf, min(avail, sizeof(buf)));
            if (n <= 0) continue;
            size_t taken = sink.write(buf, n);
            r.received += taken;
            if (taken != (size_t)n) {
              r.sink_full = true;
              break;
            }
            last_data = millis();
            if (progress) progress(ctx, r.received, r.total);
            continue;
          }
          if (!s->connected()) break;  // server closed: body complete
          if (millis() - last_data > 15000) {
            r.code = -3;
            r.error = "timed out";
            break;
          }
          int k = ctx.term.available() > 0 ? term::read_key(ctx.term, 1) : term::kNone;
          if (k == term::ctrl('c') || k == term::kGone || !ctx.term.connected()) {
            r.code = -4;
            r.error = "interrupted";
            break;
          }
          term::background();  // keep Wi-Fi and SSH serviced during long downloads
          delay(2);
        }
      }
    }
    client.end();
    if (!next.length()) return r;
    cur = next;  // follow the redirect
  }
  r.code = -5;
  r.error = "too many redirects";
  return r;
}

}  // namespace http
