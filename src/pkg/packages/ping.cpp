// ping: ICMP echo using ESP-IDF's ping component.
#include "../../hal/net_compat.h"  // Arduino network headers first, then lwIP

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <lwip/inet.h>
#include <lwip/netdb.h>
#include <ping/ping_sock.h>
#include <string.h>

#include "../../term/terminal.h"
#include "list.h"

namespace {

struct Result {
  bool ok;
  bool end;
  uint16_t seq;
  uint8_t ttl;
  uint32_t ms;
  uint32_t bytes;
};

void on_success(esp_ping_handle_t h, void* arg) {
  Result r{true, false, 0, 0, 0, 0};
  esp_ping_get_profile(h, ESP_PING_PROF_SEQNO, &r.seq, sizeof(r.seq));
  esp_ping_get_profile(h, ESP_PING_PROF_TTL, &r.ttl, sizeof(r.ttl));
  esp_ping_get_profile(h, ESP_PING_PROF_TIMEGAP, &r.ms, sizeof(r.ms));
  esp_ping_get_profile(h, ESP_PING_PROF_SIZE, &r.bytes, sizeof(r.bytes));
  xQueueSend((QueueHandle_t)arg, &r, 0);
}

void on_timeout(esp_ping_handle_t h, void* arg) {
  Result r{false, false, 0, 0, 0, 0};
  esp_ping_get_profile(h, ESP_PING_PROF_SEQNO, &r.seq, sizeof(r.seq));
  xQueueSend((QueueHandle_t)arg, &r, 0);
}

void on_end(esp_ping_handle_t, void* arg) {
  Result r{false, true, 0, 0, 0, 0};
  xQueueSend((QueueHandle_t)arg, &r, 0);
}

}  // namespace

int cmd_ping(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  int count = 4;
  const char* host = nullptr;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-c") && i + 1 < argc) count = atoi(argv[++i]);
    else if (argv[i][0] == '-') {
      o.print("usage: ping [-c COUNT] HOST   (Ctrl-C stops)\r\n");
      return 2;
    } else host = argv[i];
  }
  if (!host || count < 1) {
    o.print("usage: ping [-c COUNT] HOST   (Ctrl-C stops)\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("ping: connect: Network is unreachable\r\n");
    return 2;
  }

  struct addrinfo hint = {}, *res = nullptr;
  hint.ai_family = AF_INET;
  if (getaddrinfo(host, nullptr, &hint, &res) != 0 || !res) {
    o.printf("ping: %s: Name or service not known\r\n", host);
    return 2;
  }
  struct in_addr addr = ((struct sockaddr_in*)res->ai_addr)->sin_addr;
  freeaddrinfo(res);
  char ip[16];
  inet_ntoa_r(addr, ip, sizeof(ip));

  QueueHandle_t q = xQueueCreate(8, sizeof(Result));
  esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
  ip_addr_t target = {};
  target.type = IPADDR_TYPE_V4;
  inet_addr_to_ip4addr(ip_2_ip4(&target), &addr);
  cfg.target_addr = target;
  cfg.count = count;
  cfg.interval_ms = 1000;
  esp_ping_callbacks_t cbs = {};
  cbs.cb_args = q;
  cbs.on_ping_success = on_success;
  cbs.on_ping_timeout = on_timeout;
  cbs.on_ping_end = on_end;
  esp_ping_handle_t h;
  if (esp_ping_new_session(&cfg, &cbs, &h) != ESP_OK) {
    vQueueDelete(q);
    o.print("ping: could not start\r\n");
    return 2;
  }

  o.printf("PING %s (%s) %u(%u) bytes of data.\r\n", host, ip, (unsigned)cfg.data_size,
           (unsigned)cfg.data_size + 28);
  esp_ping_start(h);
  unsigned sent = 0, got = 0;
  uint32_t mn = UINT32_MAX, mx = 0, sum = 0;
  uint32_t started = millis();
  bool stopped = false;
  for (;;) {
    Result r;
    if (xQueueReceive(q, &r, pdMS_TO_TICKS(20)) == pdTRUE) {
      if (r.end) break;
      sent++;
      if (r.ok) {
        got++;
        mn = min(mn, r.ms);
        mx = max(mx, r.ms);
        sum += r.ms;
        o.printf("%u bytes from %s: icmp_seq=%u ttl=%u time=%u ms\r\n", (unsigned)r.bytes, ip,
                 (unsigned)r.seq, (unsigned)r.ttl, (unsigned)r.ms);
      } else {
        o.printf("From %s icmp_seq=%u: no reply (timeout)\r\n", ip, (unsigned)r.seq);
      }
      continue;
    }
    int k = term::read_key(ctx.term, 1);
    if (!stopped && (k == term::ctrl('c') || k == term::kGone)) {
      esp_ping_stop(h);
      o.print("^C\r\n");
      stopped = true;
      on_end(h, q);  // stop doesn't always report the end
    }
  }
  esp_ping_delete_session(h);
  vQueueDelete(q);

  o.printf("\r\n--- %s ping statistics ---\r\n", host);
  o.printf("%u packets transmitted, %u received, %u%% packet loss, time %ums\r\n", sent, got,
           sent ? (sent - got) * 100 / sent : 0, (unsigned)(millis() - started));
  if (got)
    o.printf("rtt min/avg/max = %u/%u/%u ms\r\n", (unsigned)mn, (unsigned)(sum / got), (unsigned)mx);
  return got ? 0 : 1;
}
