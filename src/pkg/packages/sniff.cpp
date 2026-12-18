// tcpdump and tshark: show the 802.11 frames the board's radio sees on its current
// Wi-Fi channel, one summary line per frame -- frame type, addresses, length, signal.
// Our own compressed versions. They show FRAME HEADERS ONLY, never payload bytes (data
// frames on a WPA network are encrypted anyway), so this is a traffic overview, not a
// way to read anyone's data. Capture only on networks you are allowed to monitor.
#include "../../hal/net_compat.h"  // Arduino network headers first

#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "../../term/terminal.h"
#include "list.h"

namespace {

// One captured frame, boiled down to what a summary line needs.
struct Frame {
  uint8_t a1[6], a2[6];  // addr1 = receiver/dest, addr2 = transmitter/src
  uint8_t ftype, fsub;   // 802.11 type (0 mgmt,1 ctrl,2 data) and subtype
  bool has_a2;
  int8_t rssi;
  uint8_t channel;
  uint16_t len;
  char ssid[33];  // for beacons / probes, the (public) network name
};

QueueHandle_t g_queue = nullptr;
volatile bool g_only_mine = false;
uint8_t g_mac[6];

bool is_mac(const uint8_t* a, const uint8_t* b) { return memcmp(a, b, 6) == 0; }

// Runs in the Wi-Fi task for every frame on the channel: keep it short.
void sniff_cb(void* buf, wifi_promiscuous_pkt_type_t type) {
  if (!g_queue) return;
  auto* pkt = (wifi_promiscuous_pkt_t*)buf;
  int len = pkt->rx_ctrl.sig_len;
  if (len < 10) return;
  const uint8_t* p = pkt->payload;

  Frame f = {};
  f.ftype = (p[0] >> 2) & 3;
  f.fsub = (p[0] >> 4) & 0xf;
  f.rssi = pkt->rx_ctrl.rssi;
  f.channel = pkt->rx_ctrl.channel;
  f.len = len;
  memcpy(f.a1, p + 4, 6);
  if (len >= 16) {
    memcpy(f.a2, p + 10, 6);
    f.has_a2 = true;
  }
  // Privacy guard: data frames only when they involve this board.
  if (g_only_mine && f.ftype == 2) {
    if (!is_mac(f.a1, g_mac) && !(f.has_a2 && is_mac(f.a2, g_mac))) return;
  }
  // SSID from a beacon (8) or probe response (5): fixed 12 bytes then tags at 36;
  // probe request (4): tags at 24.
  if (f.ftype == 0 && (f.fsub == 8 || f.fsub == 5 || f.fsub == 4)) {
    int tags = f.fsub == 4 ? 24 : 36;
    if (len >= tags + 2 && p[tags] == 0) {
      int sl = p[tags + 1];
      if (sl > 32) sl = 32;
      if (tags + 2 + sl <= len) {
        memcpy(f.ssid, p + tags + 2, sl);
        f.ssid[sl] = 0;
      }
    }
  }
  xQueueSend(g_queue, &f, 0);
}

const char* mgmt_name(int sub) {
  switch (sub) {
    case 0: return "assoc-req";
    case 1: return "assoc-resp";
    case 4: return "probe-req";
    case 5: return "probe-resp";
    case 8: return "beacon";
    case 10: return "disassoc";
    case 11: return "auth";
    case 12: return "deauth";
    default: return "mgmt";
  }
}
const char* ctrl_name(int sub) {
  switch (sub) {
    case 11: return "rts";
    case 12: return "cts";
    case 13: return "ack";
    case 9: return "block-ack";
    default: return "ctrl";
  }
}
const char* data_name(int sub) {
  if (sub == 0) return "data";
  if (sub == 4) return "null";
  if (sub & 0x8) return "qos-data";
  return "data";
}

void mac_str(char* out, const uint8_t* a) {
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", a[0], a[1], a[2], a[3], a[4], a[5]);
}

void timestamp(char* out, size_t n) {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  if (tv.tv_sec > 1600000000) {
    struct tm tm;
    localtime_r(&tv.tv_sec, &tm);
    snprintf(out, n, "%02d:%02d:%02d.%03d", tm.tm_hour, tm.tm_min, tm.tm_sec, (int)(tv.tv_usec / 1000));
  } else {
    uint32_t ms = millis();
    snprintf(out, n, "%u.%03u", (unsigned)(ms / 1000), (unsigned)(ms % 1000));
  }
}

int run_sniff(Context& ctx, int argc, char** argv, bool tshark) {
  Tty& o = ctx.out;
  const char* tool = tshark ? "tshark" : "tcpdump";
  int count = 0;        // 0 = until Ctrl-C
  bool all = false;     // include other devices' data frames
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-c") && i + 1 < argc) count = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-a") || !strcmp(argv[i], "--all")) all = true;
    else if (argv[i][0] == '-' && strcmp(argv[i], "-i") != 0) {
      o.printf("usage: %s [-c COUNT] [-a]\r\n"
               "  Shows 802.11 frame headers on the current Wi-Fi channel (no payload).\r\n"
               "  -a also shows other devices' data frames (default: only this board's).\r\n"
               "  Capture only where you are allowed to. Ctrl-C stops.\r\n", tool);
      return 2;
    } else if (!strcmp(argv[i], "-i") && i + 1 < argc) i++;  // -i IFACE: ignored (wlan0 only)
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.printf("%s: Wi-Fi must be connected (capture runs on its channel)\r\n", tool);
    return 1;
  }

  esp_wifi_get_mac(WIFI_IF_STA, g_mac);
  g_only_mine = !all;
  g_queue = xQueueCreate(64, sizeof(Frame));
  if (!g_queue) {
    o.printf("%s: out of memory\r\n", tool);
    return 1;
  }

  wifi_promiscuous_filter_t filter = {};
  filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA |
                       WIFI_PROMIS_FILTER_MASK_CTRL;
  esp_wifi_set_promiscuous_filter(&filter);
  esp_wifi_set_promiscuous_rx_cb(sniff_cb);
  if (esp_wifi_set_promiscuous(true) != ESP_OK) {
    vQueueDelete(g_queue);
    g_queue = nullptr;
    o.printf("%s: could not start capture\r\n", tool);
    return 1;
  }

  uint8_t pri;
  wifi_second_chan_t sec;
  esp_wifi_get_channel(&pri, &sec);
  o.printf("%s: listening on wlan0 (channel %u), headers only. Ctrl-C to stop.\r\n", tool, pri);

  int shown = 0;
  bool stop = false;
  while (!stop && (count == 0 || shown < count)) {
    Frame f;
    if (xQueueReceive(g_queue, &f, pdMS_TO_TICKS(50)) == pdTRUE) {
      char ts[32], a1[18], a2[18] = "?";
      timestamp(ts, sizeof(ts));
      mac_str(a1, f.a1);
      if (f.has_a2) mac_str(a2, f.a2);
      const char* kind = f.ftype == 0 ? mgmt_name(f.fsub) : f.ftype == 1 ? ctrl_name(f.fsub)
                                                                         : data_name(f.fsub);
      shown++;
      if (tshark)
        o.printf("%5d %s  %-10s %s > %s  len=%u  %ddBm ch%u", shown, ts, kind, a2, a1, f.len,
                 f.rssi, f.channel);
      else
        o.printf("%s %-10s %s > %s len %u %ddBm ch%u", ts, kind, a2, a1, f.len, f.rssi, f.channel);
      if (f.ssid[0]) o.printf("  SSID \"%s\"", f.ssid);
      o.print("\r\n");
    }
    if (ctx.term.available() > 0) {
      int k = term::read_key(ctx.term, 1);
      if (k == term::ctrl('c') || k == term::kGone) stop = true;
    }
    if (!ctx.term.connected()) stop = true;
  }

  esp_wifi_set_promiscuous(false);
  esp_wifi_set_promiscuous_rx_cb(nullptr);
  QueueHandle_t q = g_queue;
  g_queue = nullptr;  // stop the callback touching it,
  delay(50);          // let a callback already running in the Wi-Fi task finish,
  vQueueDelete(q);    // then free it
  o.printf("\r\n%d frame%s captured\r\n", shown, shown == 1 ? "" : "s");
  return 0;
}

}  // namespace

int cmd_tcpdump(Context& ctx, int argc, char** argv) { return run_sniff(ctx, argc, argv, false); }
int cmd_tshark(Context& ctx, int argc, char** argv) { return run_sniff(ctx, argc, argv, true); }
