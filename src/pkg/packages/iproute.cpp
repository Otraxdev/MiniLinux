// iproute2 (ip) and ethtool, over the board's Wi-Fi. "wlan0" is the Wi-Fi station,
// "lo" the loopback. Our own small versions: show addresses, links, routes, the
// neighbour (ARP) cache and link settings, in the shape the real tools print.
#include "../../hal/net_compat.h"  // Arduino network headers first

#include <lwip/etharp.h>
#include <lwip/netif.h>
#include <lwip/tcpip.h>
#include <string.h>

#include "list.h"

namespace {

bool up() { return WiFi.status() == WL_CONNECTED; }

String mac_nocolon_ok() { return WiFi.macAddress(); }  // "AA:BB:..."

int prefix_len(IPAddress mask) {
  uint32_t m = (uint32_t)mask;
  int bits = 0;
  for (int i = 0; i < 32; i++)
    if (m & (1u << i)) bits++;
  return bits;
}

void show_addr(Tty& o) {
  o.print("1: lo: <LOOPBACK,UP,LOWER_UP> mtu 65536\r\n");
  o.print("    link/loopback 00:00:00:00:00:00 brd 00:00:00:00:00:00\r\n");
  o.print("    inet 127.0.0.1/8 scope host lo\r\n");
  o.printf("2: wlan0: <BROADCAST,MULTICAST%s> mtu 1500\r\n", up() ? ",UP,LOWER_UP" : "");
  o.printf("    link/ether %s brd ff:ff:ff:ff:ff:ff\r\n", WiFi.macAddress().c_str());
  if (up())
    o.printf("    inet %s/%d brd %s scope global wlan0\r\n", WiFi.localIP().toString().c_str(),
             prefix_len(WiFi.subnetMask()),
             IPAddress((uint32_t)WiFi.localIP() | ~(uint32_t)WiFi.subnetMask()).toString().c_str());
  else
    o.print("    (no address: Wi-Fi is down)\r\n");
}

void show_link(Tty& o) {
  o.print("1: lo: <LOOPBACK,UP,LOWER_UP> mtu 65536 state UNKNOWN\r\n");
  o.print("    link/loopback 00:00:00:00:00:00 brd 00:00:00:00:00:00\r\n");
  o.printf("2: wlan0: <BROADCAST,MULTICAST%s> mtu 1500 state %s\r\n", up() ? ",UP,LOWER_UP" : "",
           up() ? "UP" : "DOWN");
  o.printf("    link/ether %s brd ff:ff:ff:ff:ff:ff\r\n", WiFi.macAddress().c_str());
}

void show_route(Tty& o) {
  if (!up()) {
    o.print("(no routes: Wi-Fi is down)\r\n");
    return;
  }
  IPAddress net = IPAddress((uint32_t)WiFi.localIP() & (uint32_t)WiFi.subnetMask());
  o.printf("default via %s dev wlan0\r\n", WiFi.gatewayIP().toString().c_str());
  o.printf("%s/%d dev wlan0 scope link src %s\r\n", net.toString().c_str(),
           prefix_len(WiFi.subnetMask()), WiFi.localIP().toString().c_str());
}

void show_neigh(Tty& o) {
  if (!up()) {
    o.print("(Wi-Fi is down)\r\n");
    return;
  }
  int count = 0;
  LOCK_TCPIP_CORE();
  for (size_t i = 0; i < ARP_TABLE_SIZE; i++) {
    ip4_addr_t* ip = nullptr;
    struct netif* nif = nullptr;
    struct eth_addr* mac = nullptr;
    if (etharp_get_entry(i, &ip, &nif, &mac) && ip && mac) {
      char ipbuf[16];
      ip4addr_ntoa_r(ip, ipbuf, sizeof(ipbuf));
      o.printf("%s dev wlan0 lladdr %02x:%02x:%02x:%02x:%02x:%02x REACHABLE\r\n", ipbuf,
               mac->addr[0], mac->addr[1], mac->addr[2], mac->addr[3], mac->addr[4], mac->addr[5]);
      count++;
    }
  }
  UNLOCK_TCPIP_CORE();
  if (!count) o.print("(the neighbour cache is empty; try `ping <ip>` first)\r\n");
}

}  // namespace

int cmd_ip(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  // Skip a leading -4/-6/-br style flag; find the object word (addr/link/route/neigh).
  const char* obj = nullptr;
  for (int i = 1; i < argc; i++) {
    if (argv[i][0] == '-') continue;
    obj = argv[i];
    break;
  }
  if (!obj) {
    o.print("Usage: ip OBJECT\r\n  OBJECT := { addr | link | route | neigh }\r\n"
            "  e.g. ip addr, ip route, ip neigh\r\n");
    return 2;
  }
  // Match a prefix of the object word, as iproute2 does (ip a, ip ro, ...).
  size_t n = strlen(obj);
  if (n && !strncmp(obj, "address", n)) show_addr(o);
  else if (n && !strncmp(obj, "link", n)) show_link(o);
  else if (n && !strncmp(obj, "route", n)) show_route(o);
  else if (n && !strncmp(obj, "neighbour", n)) show_neigh(o);
  else {
    o.printf("ip: unknown object \"%s\" (try addr, link, route or neigh)\r\n", obj);
    return 2;
  }
  return 0;
}

int cmd_ethtool(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* iface = nullptr;
  for (int i = 1; i < argc; i++)
    if (argv[i][0] != '-') iface = argv[i];
  if (!iface) iface = "wlan0";
  if (strcmp(iface, "wlan0") && strcmp(iface, "lo")) {
    o.printf("ethtool: Cannot get device settings: No such device (%s)\r\n", iface);
    o.print("ethtool: this board has wlan0 (Wi-Fi) and lo.\r\n");
    return 1;
  }
  o.printf("Settings for %s:\r\n", iface);
  if (!strcmp(iface, "lo")) {
    o.print("\tLink detected: yes\r\n");
    return 0;
  }
  o.print("\tSupported ports: [ ]\r\n");
  o.print("\tSupported link modes:   802.11 b/g/n (2.4 GHz)\r\n");
  o.print("\tDriver: esp-wifi\r\n");
  if (up()) {
    o.printf("\tSSID: %s\r\n", WiFi.SSID().c_str());
    o.printf("\tChannel: %d\r\n", WiFi.channel());
    long rssi = WiFi.RSSI();
    o.printf("\tSignal: %ld dBm (%s)\r\n", rssi,
             rssi >= -60 ? "excellent" : rssi >= -70 ? "good" : rssi >= -80 ? "fair" : "weak");
    o.printf("\tBSSID: %s\r\n", WiFi.BSSIDstr().c_str());
  }
  o.printf("\tLink detected: %s\r\n", up() ? "yes" : "no");
  return 0;
}
