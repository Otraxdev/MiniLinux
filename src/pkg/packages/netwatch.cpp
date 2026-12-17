// netwatch: a bettercap-style monitor for your OWN network. It only looks:
// it discovers hosts (ARP), lists them, and warns if the gateway's MAC
// changes (the sign of ARP spoofing). It never forges packets or reads other
// devices' traffic -- no spoofing, no sniffing.
#include "../../hal/net_compat.h"  // Arduino network headers first

#include <lwip/etharp.h>
#include <lwip/netif.h>
#include <lwip/tcpip.h>
#include <string.h>

#include "../../term/terminal.h"
#include "list.h"

namespace {

// ---- bettercap-like colours -------------------------------------------------
const char* kReset = "\x1b[0m";
const char* kDim = "\x1b[90m";             // grey
const char* kBold = "\x1b[1m";
const char* kGreen = "\x1b[32m";
const char* kSubnet = "\x1b[48;5;208m\x1b[30m";  // orange background, black text

String clock_str() {
  uint32_t s = millis() / 1000;
  char buf[9];
  snprintf(buf, sizeof(buf), "%02u:%02u:%02u", (unsigned)(s / 3600 % 24), (unsigned)(s / 60 % 60),
           (unsigned)(s % 60));
  return String(buf);
}

// A bettercap log line: [time] [sys.log] [lvl] message
void log(Tty& o, const char* level, const String& msg) {
  const char* col = kGreen;
  if (!strcmp(level, "wrn") || !strcmp(level, "war")) col = "\x1b[33m";   // yellow
  else if (!strcmp(level, "err")) col = "\x1b[31m";                       // red
  else if (!strcmp(level, "inf")) col = "\x1b[32m";                       // green
  o.printf("%s[%s]%s %s[sys.log]%s %s[%s]%s %s\r\n", kDim, clock_str().c_str(), kReset, kGreen,
           kReset, col, level, kReset, msg.c_str());
}

// The Wi-Fi station interface (matched by our own IP), for ARP requests.
struct netif* sta_netif() {
  ip4_addr_t self;
  self.addr = (uint32_t)WiFi.localIP();
  for (struct netif* n = netif_list; n; n = n->next)
    if (netif_ip4_addr(n)->addr == self.addr) return n;
  return netif_default;
}

int cidr_from_mask(uint32_t mask_host_order) {
  int bits = 0;
  for (int i = 31; i >= 0; i--) {
    if (mask_host_order & (1u << i)) bits++;
    else break;
  }
  return bits;
}

String mac_str(struct eth_addr* m) {
  char b[18];
  snprintf(b, sizeof(b), "%02x:%02x:%02x:%02x:%02x:%02x", m->addr[0], m->addr[1], m->addr[2],
           m->addr[3], m->addr[4], m->addr[5]);
  return String(b);
}

// Look up one IP in the ARP cache. Returns "" if not known.
String mac_of(uint32_t ip_net) {
  String out;
  LOCK_TCPIP_CORE();
  for (size_t i = 0; i < ARP_TABLE_SIZE; i++) {
    ip4_addr_t* eip = nullptr;
    struct netif* nif = nullptr;
    struct eth_addr* em = nullptr;
    if (etharp_get_entry(i, &eip, &nif, &em) && eip && em && eip->addr == ip_net) {
      out = mac_str(em);
      break;
    }
  }
  UNLOCK_TCPIP_CORE();
  return out;
}

// Send an ARP request for every usable host in the /24 around us, so the cache
// fills in. Returns false if interrupted with Ctrl-C.
bool probe_subnet(Context& ctx, Tty& o) {
  struct netif* nif = sta_netif();
  if (!nif) {
    log(o, "err", "no network interface");
    return true;
  }
  uint32_t self = (uint32_t)WiFi.localIP();
  uint32_t mask = (uint32_t)WiFi.subnetMask();
  uint32_t net = self & mask;
  uint32_t bcast = net | ~mask;
  // host-order first/last
  uint32_t first = lwip_ntohl(net) + 1;
  uint32_t last = lwip_ntohl(bcast) - 1;
  if (last - first > 1022) last = first + 1022;  // keep it to a /22 at most
  log(o, "inf", "probing " + String(last - first + 1) + " addresses on the subnet...");
  for (uint32_t h = first; h <= last; h++) {
    if (ctx.term.available() > 0) {
      int k = term::read_key(ctx.term, 1);
      if (k == term::ctrl('c') || k == term::kGone) {
        log(o, "wrn", "probe stopped.");
        return false;
      }
    }
    uint32_t ip_host = h;
    ip4_addr_t target;
    target.addr = lwip_htonl(ip_host);
    if (target.addr == self) continue;
    LOCK_TCPIP_CORE();
    etharp_request(nif, &target);
    UNLOCK_TCPIP_CORE();
    term::background();
    delay(6);
  }
  delay(400);  // let replies arrive
  return true;
}

// Print the discovered hosts, bettercap net.show style.
void show_hosts(Tty& o) {
  uint32_t gw = (uint32_t)WiFi.gatewayIP();
  uint32_t self = (uint32_t)WiFi.localIP();
  o.printf("\r\n%s  %-16s %-18s %s%s\r\n", kBold, "IP", "MAC", "what", kReset);
  int count = 0;
  LOCK_TCPIP_CORE();
  for (size_t i = 0; i < ARP_TABLE_SIZE; i++) {
    ip4_addr_t* ip = nullptr;
    struct netif* nif = nullptr;
    struct eth_addr* mac = nullptr;
    if (etharp_get_entry(i, &ip, &nif, &mac) && ip && mac) {
      char ipbuf[16];
      ip4addr_ntoa_r(ip, ipbuf, sizeof(ipbuf));
      const char* what = ip->addr == gw ? "gateway" : "";
      o.printf("  %-16s %-18s %s\r\n", ipbuf, mac_str(mac).c_str(), what);
      count++;
    }
  }
  UNLOCK_TCPIP_CORE();
  char selfbuf[16];
  ip4_addr_t s;
  s.addr = self;
  ip4addr_ntoa_r(&s, selfbuf, sizeof(selfbuf));
  o.printf("  %-16s %-18s %s\r\n", selfbuf, WiFi.macAddress().c_str(), "this board");
  o.printf("\r\n%d host%s in the ARP cache (run net.probe to find more).\r\n\r\n", count,
           count == 1 ? "" : "s");
}

// Watch the gateway's MAC; warn if it changes. Runs until a key is pressed.
void watch_gateway(Context& ctx, Tty& o) {
  struct netif* nif = sta_netif();
  uint32_t gw = (uint32_t)WiFi.gatewayIP();
  if (!gw || !nif) {
    log(o, "err", "no gateway to watch");
    return;
  }
  char gwbuf[16];
  ip4_addr_t g;
  g.addr = gw;
  ip4addr_ntoa_r(&g, gwbuf, sizeof(gwbuf));
  String first;
  log(o, "inf", "watching the gateway " + String(gwbuf) + " for ARP spoofing. Press a key to stop.");
  uint32_t next = 0;
  while (true) {
    if (ctx.term.available() > 0) {
      int k = term::read_key(ctx.term, 1);
      if (k != term::kNone) {
        log(o, "inf", "stopped watching.");
        return;
      }
    }
    if (!ctx.term.connected()) return;
    if (millis() >= next) {
      next = millis() + 3000;
      ip4_addr_t target;
      target.addr = gw;
      LOCK_TCPIP_CORE();
      etharp_request(nif, &target);
      UNLOCK_TCPIP_CORE();
      delay(300);
      String mac = mac_of(gw);
      if (mac.length()) {
        if (!first.length()) {
          first = mac;
          log(o, "inf", "gateway " + String(gwbuf) + " is at " + mac);
        } else if (mac != first) {
          log(o, "war", "gateway MAC changed! was " + first + ", now " + mac +
                            " -- someone may be spoofing ARP on this network.");
          first = mac;
        }
      }
    }
    term::background();
    delay(20);
  }
}

// Minimal line reader with the bettercap prompt. Returns false on Ctrl-C/drop.
bool read_line(Context& ctx, Tty& o, const String& prompt, String& line) {
  o.print(prompt);
  line = "";
  while (true) {
    int k = term::read_key(ctx.term, 0);
    if (k == term::kGone || k == term::ctrl('d')) return false;
    if (k == term::ctrl('c')) {
      o.print("\r\n");
      line = "";
      return true;
    }
    if (k == term::kEnter) {
      o.print("\r\n");
      return true;
    }
    if (k == term::kBackspace || k == 8) {
      if (line.length()) {
        line.remove(line.length() - 1);
        o.print("\b \b");
      }
      continue;
    }
    if (k >= 32 && k < 127) {
      line += (char)k;
      o.write((uint8_t)k);
    }
  }
}

void banner(Tty& o) {
  o.printf("%snetwatch v1.0%s %s(built for MiniLinux) [type 'help' for a list of commands]%s\r\n",
           kBold, kReset, kDim, kReset);
}

void help(Tty& o) {
  o.print(
      "commands:\r\n"
      "  net.probe        ARP-scan the subnet to discover devices\r\n"
      "  net.show         list the devices found (IP and MAC)\r\n"
      "  net.watch        watch the gateway for ARP spoofing (key stops)\r\n"
      "  help             this help\r\n"
      "  clear            clear the screen\r\n"
      "  quit / exit / q  leave netwatch\r\n"
      "\r\nnetwatch only watches your own network. It does not spoof or sniff.\r\n");
}

}  // namespace

int cmd_netwatch(Context& ctx, int argc, char** argv) {
  (void)argc;
  (void)argv;
  Tty& o = ctx.out;
  if (WiFi.status() != WL_CONNECTED) {
    o.print("netwatch: no network connection\r\n");
    return 1;
  }
  banner(o);

  uint32_t net = (uint32_t)WiFi.localIP() & (uint32_t)WiFi.subnetMask();
  int cidr = cidr_from_mask(lwip_ntohl((uint32_t)WiFi.subnetMask()));
  ip4_addr_t n;
  n.addr = net;
  char netbuf[16];
  ip4addr_ntoa_r(&n, netbuf, sizeof(netbuf));
  String prompt = String(kSubnet) + " " + netbuf + "/" + cidr + " > " +
                  WiFi.gatewayIP().toString() + " " + kReset + " " + kBold + "\xc2\xbb" + kReset +
                  " ";

  while (true) {
    String line;
    if (!read_line(ctx, o, prompt, line)) break;
    line.trim();
    if (!line.length()) continue;
    if (line == "quit" || line == "exit" || line == "q") break;
    else if (line == "help" || line == "?") help(o);
    else if (line == "clear") term::clear(o);
    else if (line == "net.probe") { if (!probe_subnet(ctx, o)) {} show_hosts(o); }
    else if (line == "net.show" || line == "net.recon") show_hosts(o);
    else if (line == "net.watch" || line == "net.watch on") watch_gateway(ctx, o);
    else log(o, "wrn", "unknown command '" + line + "' (try help)");
  }
  o.print("bye.\r\n");
  return 0;
}
