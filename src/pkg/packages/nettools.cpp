// net-tools: arp and netstat. Our own small versions.
#include "../../hal/net_compat.h"  // Arduino network headers first

#include <lwip/etharp.h>
#include <lwip/netif.h>
#include <lwip/tcpip.h>
#include <string.h>

#include "list.h"

// ------------------------------------------------------------------ arp
int cmd_arp(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "-a") && strcmp(argv[i], "-n") && strcmp(argv[i], "-e")) {
      o.print("usage: arp [-a|-n|-e]   show the ARP cache (IP <-> MAC of known hosts)\r\n");
      return 2;
    }
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("arp: no network connection\r\n");
    return 1;
  }

  o.printf("%-16s %-18s %-8s %s\r\n", "Address", "HWaddress", "Flags", "Iface");
  int count = 0;
  // The ARP cache only holds hosts the board has talked to recently.
  // Reading the table must happen under the lwIP core lock.
  LOCK_TCPIP_CORE();
  for (size_t i = 0; i < ARP_TABLE_SIZE; i++) {
    ip4_addr_t* ip = nullptr;
    struct netif* nif = nullptr;
    struct eth_addr* mac = nullptr;
    if (etharp_get_entry(i, &ip, &nif, &mac) && ip && mac) {
      char ipbuf[16];
      ip4addr_ntoa_r(ip, ipbuf, sizeof(ipbuf));
      char macbuf[18];
      snprintf(macbuf, sizeof(macbuf), "%02x:%02x:%02x:%02x:%02x:%02x", mac->addr[0], mac->addr[1],
               mac->addr[2], mac->addr[3], mac->addr[4], mac->addr[5]);
      char iface[8];
      snprintf(iface, sizeof(iface), "%c%c%d", nif ? nif->name[0] : 's', nif ? nif->name[1] : 't',
               nif ? nif->num : 0);
      o.printf("%-16s %-18s %-8s %s\r\n", ipbuf, macbuf, "C", iface);
      count++;
    }
  }
  UNLOCK_TCPIP_CORE();
  if (!count)
    o.print("\r\n(The cache is empty. Try `ping <ip>` or `nmap <ip>` first, then arp again.)\r\n");
  return 0;
}

// ------------------------------------------------------------------ netstat
int cmd_netstat(Context& ctx, int, char**) {
  Tty& o = ctx.out;
  bool up = WiFi.status() == WL_CONNECTED;
  o.print("Active internet connections (MiniLinux)\r\n");
  o.printf("%-6s %-24s %-24s %s\r\n", "Proto", "Local Address", "Foreign Address", "State");
  if (up) {
    String ip = WiFi.localIP().toString();
    o.printf("%-6s %-24s %-24s %s\r\n", "tcp", (ip + ":22").c_str(), "0.0.0.0:*", "LISTEN");
    if (ctx.term.kind() && !strcmp(ctx.term.kind(), "ssh"))
      o.printf("%-6s %-24s %-24s %s\r\n", "tcp", (ip + ":22").c_str(),
               WiFi.gatewayIP().toString().length() ? "your-laptop:*" : "?", "ESTABLISHED");
  }
  o.print("\r\nInterface statistics\r\n");
  o.printf("%-8s %-16s %-18s %s\r\n", "Iface", "IP", "MAC", "State");
  o.printf("%-8s %-16s %-18s %s\r\n", "wlan0", up ? WiFi.localIP().toString().c_str() : "-",
           WiFi.macAddress().c_str(), up ? "UP" : "DOWN");
  return 0;
}
