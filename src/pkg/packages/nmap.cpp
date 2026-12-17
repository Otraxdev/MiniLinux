// nmap-lite: a TCP connect() port scanner for hosts on your own network.
// Our own small implementation, not the real nmap.
#include "../../hal/net_compat.h"  // Arduino network headers first

#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <string.h>

#include <vector>

#include "../../term/terminal.h"
#include "list.h"

namespace {

struct Named {
  uint16_t port;
  const char* name;
};

// A small service list, like nmap's default well-known ports.
const Named kCommon[] = {
    {21, "ftp"},     {22, "ssh"},    {23, "telnet"}, {25, "smtp"},   {53, "domain"},
    {80, "http"},    {110, "pop3"},  {139, "netbios-ssn"}, {143, "imap"}, {443, "https"},
    {445, "microsoft-ds"}, {465, "smtps"}, {554, "rtsp"}, {587, "submission"}, {631, "ipp"},
    {993, "imaps"},  {995, "pop3s"}, {1883, "mqtt"}, {3000, "ppp"},  {3306, "mysql"},
    {3389, "ms-wbt-server"}, {5000, "upnp"}, {5432, "postgresql"}, {5900, "vnc"}, {6379, "redis"},
    {8080, "http-proxy"}, {8083, "us-srv"}, {8123, "http-alt"}, {8266, "esp-ota"}, {8443, "https-alt"},
    {8883, "secure-mqtt"}, {9000, "cslistener"}, {32400, "plex"},
};

const char* service_name(uint16_t port) {
  for (auto& s : kCommon)
    if (s.port == port) return s.name;
  return "unknown";
}

// Parse "-p 22,80,443" or "-p 1-1024" into a port list. Returns false on error.
bool parse_ports(const char* spec, std::vector<uint16_t>& ports) {
  const char* p = spec;
  while (*p) {
    char* end;
    long a = strtol(p, &end, 10);
    if (end == p || a < 1 || a > 65535) return false;
    long b = a;
    if (*end == '-') {
      p = end + 1;
      b = strtol(p, &end, 10);
      if (end == p || b < a || b > 65535) return false;
    }
    for (long v = a; v <= b; v++) ports.push_back((uint16_t)v);
    if (ports.size() > 4096) return false;  // keep scans bounded
    if (*end == ',') {
      p = end + 1;
      continue;
    }
    if (*end == 0) break;
    return false;
  }
  return !ports.empty();
}

// Probe one TCP port with a non-blocking connect. Returns 1 open, 0 closed,
// -1 timed out (filtered). A raw socket avoids the Arduino core's per-reset
// error logging.
int probe(uint32_t ip_net, uint16_t port, int timeout_ms) {
  // Use the lwip_* calls directly: FIONBIO reliably makes the socket
  // non-blocking (plain fcntl through the VFS layer did not), so connect
  // returns at once and select enforces our own timeout.
  int fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  int nb = 1;
  lwip_ioctl(fd, FIONBIO, &nb);
  struct sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_port = lwip_htons(port);
  addr.sin_addr.s_addr = ip_net;
  int result;
  int rc = lwip_connect(fd, (struct sockaddr*)&addr, sizeof(addr));
  if (rc == 0) {
    result = 1;  // connected immediately
  } else if (errno != EINPROGRESS) {
    result = 0;  // refused (reset) right away: closed
  } else if (fd >= FD_SETSIZE) {
    result = -1;  // can't select on this fd; treat as filtered
  } else {
    // Wake as soon as the connect completes (writable) OR fails (except set),
    // so a reset is detected at once and only no-answer ports wait the timeout.
    fd_set wr, ex;
    FD_ZERO(&wr);
    FD_ZERO(&ex);
    FD_SET(fd, &wr);
    FD_SET(fd, &ex);
    struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    int s = lwip_select(fd + 1, nullptr, &wr, &ex, &tv);
    if (s <= 0) {
      result = -1;  // no answer within the timeout: filtered
    } else {
      int err = 0;
      socklen_t len = sizeof(err);
      lwip_getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
      result = err == 0 ? 1 : 0;
    }
  }
  lwip_close(fd);
  return result;
}

}  // namespace

int cmd_nmap(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* host = nullptr;
  const char* pspec = nullptr;
  int timeout_ms = 500;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-p") && i + 1 < argc) pspec = argv[++i];
    else if (!strcmp(argv[i], "-w") && i + 1 < argc) timeout_ms = max(100, min(5000, atoi(argv[++i])));
    else if (argv[i][0] == '-') {
      o.print("usage: nmap [-p PORTS] [-w MS] HOST\r\n"
              "  PORTS: 22  or  22,80,443  or  1-1024   (default: common ports)\r\n");
      return 2;
    } else host = argv[i];
  }
  if (!host) {
    o.print("nmap: no host given. Example: nmap 192.168.1.1\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("nmap: no network connection\r\n");
    return 2;
  }

  std::vector<uint16_t> ports;
  if (pspec) {
    if (!parse_ports(pspec, ports)) {
      o.printf("nmap: bad port list '%s'\r\n", pspec);
      return 2;
    }
  } else {
    for (auto& s : kCommon) ports.push_back(s.port);
  }

  IPAddress ip;
  if (WiFi.hostByName(host, ip) != 1 || ip == IPAddress()) {
    o.printf("nmap: could not resolve '%s'\r\n", host);
    return 1;
  }

  o.printf("Starting nmap-lite for MiniLinux\r\n");
  o.printf("Scanning %s (%s), %u port%s, %d ms timeout. Ctrl-C aborts.\r\n", host,
           ip.toString().c_str(), (unsigned)ports.size(), ports.size() == 1 ? "" : "s", timeout_ms);

  uint32_t ip_net = (uint32_t)ip;
  uint32_t started = millis();
  int open = 0, scanned = 0;
  bool aborted = false, header = false;
  for (uint16_t port : ports) {
    // Non-blocking abort check: only read a key if one is already waiting
    // (read_key with timeout 0 would block until a key arrives).
    if (ctx.term.available() > 0) {
      int k = term::read_key(ctx.term, 1);
      if (k == term::ctrl('c') || k == term::kGone) {
        aborted = true;
        break;
      }
    }
    if (!ctx.term.connected()) {
      aborted = true;
      break;
    }
    scanned++;
    if (probe(ip_net, port, timeout_ms) == 1) {
      if (!header) {
        o.print("\r\nPORT      STATE  SERVICE\r\n");
        header = true;
      }
      char p[12];
      snprintf(p, sizeof(p), "%u/tcp", port);
      o.printf("%-9s open   %s\r\n", p, service_name(port));
      open++;
    }
  }

  uint32_t secs = (millis() - started) / 1000;
  o.print("\r\n");
  if (!open) o.printf("All %d scanned port%s are closed or filtered.\r\n", scanned,
                      scanned == 1 ? "" : "s");
  o.printf("nmap-lite done: %d port%s scanned, %d open, in %u.%us%s\r\n", scanned,
           scanned == 1 ? "" : "s", open, (unsigned)secs, (unsigned)((millis() - started) / 100 % 10),
           aborted ? " (aborted)" : "");
  return aborted ? 130 : 0;
}
