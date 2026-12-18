// whois: look up who registered a domain or owns an IP range, over the whois
// protocol (plain text, TCP port 43). Starts at IANA and follows the referral to
// the registry that actually holds the record, like the real whois.
#include "../../hal/net_compat.h"  // Arduino network headers first

#include <string.h>

#include "../../term/terminal.h"
#include "list.h"

namespace {

// Asks one whois server and returns its reply. Appends to `out`; returns false on failure.
bool ask(const char* server, const char* query, String& out, String* err) {
  WiFiClient c;
  c.setTimeout(8000);
  if (!c.connect(server, 43)) {
    if (err) *err = String("could not connect to ") + server;
    return false;
  }
  c.printf("%s\r\n", query);
  uint32_t last = millis();
  while (c.connected() || c.available()) {
    while (c.available()) {
      char ch = (char)c.read();
      if (ch != '\r') out += ch;  // keep plain \n; the terminal \r is added when printing
      last = millis();
      if (out.length() > 16384) {  // keep the reply bounded
        c.stop();
        return true;
      }
    }
    if (millis() - last > 8000) break;
    delay(5);
  }
  c.stop();
  return true;
}

// Pulls the referral server out of a whois reply ("refer:" or "whois:").
String referral(const String& text) {
  int n = text.length();
  int i = 0;
  while (i < n) {
    int eol = text.indexOf('\n', i);
    if (eol < 0) eol = n;
    String line = text.substring(i, eol);
    line.trim();
    String low = line;
    low.toLowerCase();
    if (low.startsWith("refer:") || low.startsWith("whois:")) {
      int colon = line.indexOf(':');
      String v = line.substring(colon + 1);
      v.trim();
      if (v.length() && v.indexOf(' ') < 0) return v;
    }
    i = eol + 1;
  }
  return "";
}

}  // namespace

int cmd_whois(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* object = nullptr;
  const char* server = nullptr;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-h") && i + 1 < argc) server = argv[++i];
    else if (argv[i][0] == '-') {
      o.print("usage: whois [-h SERVER] DOMAIN|IP\r\n");
      return 2;
    } else object = argv[i];
  }
  if (!object) {
    o.print("usage: whois [-h SERVER] DOMAIN|IP\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("whois: no network connection\r\n");
    return 2;
  }

  String err;
  if (server) {  // user named a server: just ask it
    String reply;
    if (!ask(server, object, reply, &err)) {
      o.printf("whois: %s\r\n", err.c_str());
      return 1;
    }
    reply.replace("\n", "\r\n");
    o.print(reply);
    return 0;
  }

  // Start at IANA, then follow the referral to the owning registry.
  String iana;
  if (!ask("whois.iana.org", object, iana, &err)) {
    o.printf("whois: %s\r\n", err.c_str());
    return 1;
  }
  String refer = referral(iana);
  if (!refer.length()) {  // no referral: IANA's own answer is all there is
    iana.replace("\n", "\r\n");
    o.print(iana);
    return 0;
  }
  o.printf("[Querying %s]\r\n[Redirected to %s]\r\n\r\n", "whois.iana.org", refer.c_str());
  String reply;
  if (!ask(refer.c_str(), object, reply, &err)) {
    o.printf("whois: %s\r\n", err.c_str());
    iana.replace("\n", "\r\n");
    o.print(iana);
    return 1;
  }
  reply.replace("\n", "\r\n");
  o.print(reply);
  return 0;
}
