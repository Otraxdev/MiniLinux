#include <string.h>

#include "../hal/net_compat.h"
#include "../net/wifi_manager.h"
#include "registry.h"

int cmd_ifconfig(Context& ctx, int, char**) {
  net::WifiManager& w = net::wifi();
  Tty& o = ctx.out;
  bool up = WiFi.status() == WL_CONNECTED;
  o.printf("wlan0: flags=<%s>  mtu 1500\r\n", up ? "UP,BROADCAST,RUNNING,MULTICAST" : "UP,BROADCAST,MULTICAST");
  if (up) {
    o.printf("        inet %s  netmask %s  gateway %s\r\n", WiFi.localIP().toString().c_str(),
             WiFi.subnetMask().toString().c_str(), WiFi.gatewayIP().toString().c_str());
  }
  o.printf("        ether %s\r\n", WiFi.macAddress().c_str());
  if (up) {
    o.printf("        ssid \"%s\"  signal %d dBm  channel %d\r\n", WiFi.SSID().c_str(), (int)WiFi.RSSI(),
             (int)WiFi.channel());
  } else {
    o.printf("        state %s\r\n", w.state_name());
  }
  if (w.setup_active()) {
    o.print("\r\nap0: flags=<UP,BROADCAST,RUNNING,MULTICAST>  mtu 1500\r\n");
    o.printf("        inet %s  ssid \"%s\"  clients %d\r\n", w.ap_ip().c_str(), w.ap_ssid().c_str(),
             w.ap_clients());
  }
  return 0;
}

static void wifi_usage(Tty& o) {
  o.print(
      "usage: wifi [status]                 show the connection\r\n"
      "       wifi scan                     list nearby networks\r\n"
      "       wifi connect <name> [pass]    join a network (quote names with spaces)\r\n"
      "       wifi forget                   erase the saved network\r\n"
      "       wifi setup                    open the setup hotspot\r\n");
}

static int wifi_scan(Tty& o) {
  o.print("Scanning...\r\n");
  int n = WiFi.scanNetworks();
  if (n <= 0) {
    o.print("No networks found.\r\n");
    WiFi.scanDelete();
    return n < 0 ? 1 : 0;
  }
  o.printf("%-28s %-17s %-5s %-4s %-5s %s\r\n", "SSID", "BSSID", "SIGNL", "BARS", "CHAN",
           "SECURITY");
  for (int i = 0; i < n; i++) {
    String name = WiFi.SSID(i);
    if (name.length() > 28) name = name.substring(0, 27) + "+";
    o.printf("%-28s %-17s %3ddBm %s %4d  %s\r\n", name.length() ? name.c_str() : "(hidden)",
             WiFi.BSSIDstr(i).c_str(), (int)WiFi.RSSI(i), hal::wifi_signal_bars(WiFi.RSSI(i)),
             (int)WiFi.channel(i), hal::wifi_scan_security(i));
  }
  o.printf("\r\n%d network%s found.\r\n", n, n == 1 ? "" : "s");
  WiFi.scanDelete();
  return 0;
}

int cmd_wifi(Context& ctx, int argc, char** argv) {
  net::WifiManager& w = net::wifi();
  Tty& o = ctx.out;
  const char* sub = argc > 1 ? argv[1] : "status";

  if (!strcmp(sub, "status")) {
    o.printf("state:    %s\r\n", w.state_name());
    if (w.ssid().length()) o.printf("network:  \"%s\"\r\n", w.ssid().c_str());
    String ip = w.ip();
    if (ip.length()) o.printf("ip:       %s   (ssh root@%s)\r\n", ip.c_str(), ip.c_str());
    if (w.last_error().length() && w.state() == net::WifiState::Failed)
      o.printf("error:    %s\r\n", w.last_error().c_str());
    String saved = w.saved_ssid();
    o.printf("saved:    %s\r\n", saved.length() ? saved.c_str() : "(none)");
    o.printf("hotspot:  %s\r\n", w.setup_active() ? w.ap_ssid().c_str() : "off");
    return 0;
  }
  if (!strcmp(sub, "scan")) return wifi_scan(o);
  if (!strcmp(sub, "connect")) {
    if (argc < 3 || argc > 4) {
      wifi_usage(o);
      return 2;
    }
    size_t plen = argc == 4 ? strlen(argv[3]) : 0;
    if (plen && (plen < 8 || plen > 63)) {
      o.print("wifi: Wi-Fi passwords are 8 to 63 characters.\r\n");
      return 1;
    }
    w.connect(argv[2], argc == 4 ? argv[3] : "");
    return 0;  // the result is reported when it happens
  }
  if (!strcmp(sub, "forget")) {
    w.forget();
    return 0;
  }
  if (!strcmp(sub, "setup")) {
    w.start_setup();
    return 0;
  }
  wifi_usage(o);
  return 2;
}
