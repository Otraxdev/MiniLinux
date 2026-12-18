// iperf3 client: measure TCP throughput to a real `iperf3 -s` server. Speaks enough
// of the iperf3 control protocol (cookie, parameter exchange, create streams, result
// exchange) to run an upload (default) or download (-R) test. Our own small client;
// UDP mode and multiple parallel streams are not implemented.
#include "../../hal/net_compat.h"  // Arduino network headers first

#include <esp_random.h>
#include <string.h>

#include "../../term/terminal.h"
#include "list.h"

namespace {

// iperf3 control-protocol states (server -> client, one byte each).
enum {
  TEST_START = 1, TEST_RUNNING = 2, TEST_END = 4, PARAM_EXCHANGE = 9, CREATE_STREAMS = 10,
  SERVER_TERMINATE = 11, EXCHANGE_RESULTS = 13, DISPLAY_RESULTS = 14, IPERF_DONE = 16,
  ACCESS_DENIED = -1, SERVER_ERROR = -2,
};

constexpr int kCookieSize = 37;
constexpr int kBlock = 16 * 1024;  // TCP block (iperf3's 128 KB default is too big without PSRAM)

void make_cookie(char* c) {
  static const char set[] = "abcdefghijklmnopqrstuvwxyz0123456789";
  for (int i = 0; i < kCookieSize - 1; i++) c[i] = set[esp_random() % 35];
  c[kCookieSize - 1] = 0;
}

// Sends a 4-byte big-endian length then the JSON text.
bool send_json(WiFiClient& c, const String& json) {
  uint32_t len = json.length();
  uint8_t hdr[4] = {(uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len};
  return c.write(hdr, 4) == 4 && c.write((const uint8_t*)json.c_str(), len) == len;
}

// Reads a 4-byte length then that many bytes into `out`.
bool recv_json(WiFiClient& c, String& out, uint32_t deadline) {
  uint8_t hdr[4];
  int got = 0;
  while (got < 4 && millis() < deadline) {
    if (c.available()) got += c.read(hdr + got, 4 - got);
    else delay(2);
  }
  if (got < 4) return false;
  uint32_t len = ((uint32_t)hdr[0] << 24) | (hdr[1] << 16) | (hdr[2] << 8) | hdr[3];
  if (len > 65535) return false;
  out = "";
  while (out.length() < len && millis() < deadline) {
    if (c.available()) out += (char)c.read();
    else delay(2);
  }
  return out.length() == len;
}

// Waits for one control byte from the server.
int read_state(WiFiClient& c, uint32_t deadline) {
  while (millis() < deadline) {
    if (c.available()) return (int8_t)c.read();
    if (!c.connected() && !c.available()) return -99;
    delay(2);
  }
  return -98;  // timeout
}

double find_bps(const String& results) {  // server result JSON -> receiver bits/s, best effort
  int k = results.indexOf("\"bits_per_second\"");
  if (k < 0) return 0;
  int colon = results.indexOf(':', k);
  if (colon < 0) return 0;
  return atof(results.c_str() + colon + 1);
}

String human_rate(double bps) {
  const char* unit = "bits/sec";
  double v = bps;
  if (v >= 1e9) { v /= 1e9; unit = "Gbits/sec"; }
  else if (v >= 1e6) { v /= 1e6; unit = "Mbits/sec"; }
  else if (v >= 1e3) { v /= 1e3; unit = "Kbits/sec"; }
  char buf[32];
  snprintf(buf, sizeof(buf), "%.2f %s", v, unit);
  return buf;
}

}  // namespace

int cmd_iperf3(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* host = nullptr;
  int port = 5201, secs = 10;
  bool reverse = false;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-c") && i + 1 < argc) host = argv[++i];
    else if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-t") && i + 1 < argc) secs = max(1, min(60, atoi(argv[++i])));
    else if (!strcmp(argv[i], "-R") || !strcmp(argv[i], "--reverse")) reverse = true;
    else if (argv[i][0] != '-' && !host) host = argv[i];
    else if (argv[i][0] == '-') {
      o.print("usage: iperf3 -c HOST [-p PORT] [-t SECS] [-R]\r\n"
              "  -R downloads (server sends); default uploads (board sends). TCP only.\r\n");
      return 2;
    }
  }
  if (!host) {
    o.print("usage: iperf3 -c HOST [-p PORT] [-t SECS] [-R]\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("iperf3: no network connection\r\n");
    return 1;
  }

  char cookie[kCookieSize];
  make_cookie(cookie);

  WiFiClient ctrl;
  ctrl.setTimeout(5000);
  o.printf("Connecting to host %s, port %d\r\n", host, port);
  if (!ctrl.connect(host, port)) {
    o.printf("iperf3: error - unable to connect to server: Connection refused\r\n");
    return 1;
  }
  ctrl.write((const uint8_t*)cookie, kCookieSize);  // identify this session

  WiFiClient data;
  bool data_open = false;
  uint64_t total = 0;
  uint32_t test_started = 0;
  bool ran = false;
  int rc = 0;
  uint8_t* block = (uint8_t*)malloc(kBlock);
  if (!block) {
    o.print("iperf3: out of memory\r\n");
    ctrl.stop();
    return 1;
  }
  for (int i = 0; i < kBlock; i++) block[i] = (uint8_t)i;

  uint32_t deadline = millis() + (uint32_t)(secs + 15) * 1000;
  bool done = false;
  while (!done) {
    if (ctx.term.available() > 0) {
      int k = term::read_key(ctx.term, 1);
      if (k == term::ctrl('c') || k == term::kGone) {
        o.print("\r\niperf3: interrupted\r\n");
        rc = 130;
        break;
      }
    }
    int state = read_state(ctrl, deadline);
    if (state == -98 || state == -99) {
      o.print("iperf3: lost contact with the server\r\n");
      rc = 1;
      break;
    }
    if (state == ACCESS_DENIED) {
      o.print("iperf3: the server is busy running a test. Try again later.\r\n");
      rc = 1;
      break;
    }
    if (state == SERVER_ERROR) {
      o.print("iperf3: the server reported an error\r\n");
      rc = 1;
      break;
    }
    switch (state) {
      case PARAM_EXCHANGE: {
        String p = "{\"tcp\":true,\"omit\":0,\"time\":" + String(secs) +
                   ",\"num\":0,\"blockcount\":0,\"parallel\":1,\"len\":" + String(kBlock) +
                   ",\"pacing_timer\":1000";
        if (reverse) p += ",\"reverse\":true";
        p += ",\"client_version\":\"3.9\"}";
        if (!send_json(ctrl, p)) {
          rc = 1;
          done = true;
        }
        break;
      }
      case CREATE_STREAMS: {
        data.setTimeout(5000);
        if (!data.connect(host, port)) {
          o.print("iperf3: could not open the data connection\r\n");
          rc = 1;
          done = true;
          break;
        }
        data.write((const uint8_t*)cookie, kCookieSize);
        data_open = true;
        break;
      }
      case TEST_START:
        o.printf("[  5] local %s port -> %s:%d  %s\r\n", WiFi.localIP().toString().c_str(), host,
                 port, reverse ? "(download)" : "(upload)");
        o.print("[ ID] Interval           Transfer     Bitrate\r\n");
        break;
      case TEST_RUNNING: {
        test_started = millis();
        uint32_t end = test_started + (uint32_t)secs * 1000;
        uint32_t next_report = test_started + 1000;
        uint64_t last_total = 0;
        int report_sec = 0;
        while ((int32_t)(millis() - end) < 0) {
          if (ctx.term.available() > 0) {
            int k = term::read_key(ctx.term, 1);
            if (k == term::ctrl('c') || k == term::kGone) {
              rc = 130;
              break;
            }
          }
          if (reverse) {
            int n = data.available() ? data.read(block, kBlock) : 0;
            if (n > 0) total += n;
            else delay(1);
            if (!data.connected() && !data.available()) break;
          } else {
            int n = data.write(block, kBlock);
            if (n > 0) total += n;
            else delay(1);
            if (!data.connected()) break;
          }
          if ((int32_t)(millis() - next_report) >= 0) {
            double mbps = (total - last_total) * 8.0 / 1e6;
            o.printf("[  5] %2d.0-%2d.0 sec   %s   %.2f Mbits/sec\r\n", report_sec, report_sec + 1,
                     human_rate((total - last_total) * 8.0).c_str(), mbps);
            last_total = total;
            report_sec++;
            next_report += 1000;
          }
        }
        ran = true;
        ctrl.write((uint8_t)TEST_END);  // tell the server we are done
        break;
      }
      case EXCHANGE_RESULTS: {
        double dur = test_started ? (millis() - test_started) / 1000.0 : secs;
        if (dur < 0.1) dur = secs;
        char bytes_str[24];
        snprintf(bytes_str, sizeof(bytes_str), "%llu", (unsigned long long)total);
        String mine = "{\"cpu_util_total\":0,\"cpu_util_user\":0,\"cpu_util_system\":0,"
                      "\"sender_has_retransmits\":-1,\"streams\":[{\"id\":1,\"bytes\":" +
                      String(bytes_str) + ",\"retransmits\":-1,\"jitter\":0,\"errors\":0,"
                      "\"packets\":0,\"start_time\":0,\"end_time\":" + String(dur, 2) + "}]}";
        send_json(ctrl, mine);
        String theirs;
        recv_json(ctrl, theirs, deadline);
        double server_bps = find_bps(theirs);
        o.print("- - - - - - - - - - - - - - - - - - - - - - - - -\r\n");
        double my_bps = total * 8.0 / dur;
        o.printf("[  5]  0.0-%.1f sec   %s   %s   %s\r\n", dur, human_rate((double)total * 8).c_str(),
                 human_rate(my_bps).c_str(), reverse ? "receiver" : "sender");
        if (server_bps > 0)
          o.printf("[  5]  0.0-%.1f sec                %s   %s\r\n", dur, human_rate(server_bps).c_str(),
                   reverse ? "sender" : "receiver");
        break;
      }
      case DISPLAY_RESULTS:
        ctrl.write((uint8_t)IPERF_DONE);
        done = true;
        break;
      case IPERF_DONE:
      case SERVER_TERMINATE:
        done = true;
        break;
      default:
        break;
    }
  }
  free(block);
  if (data_open) data.stop();
  ctrl.stop();
  if (rc == 0 && ran) o.print("\r\niperf Done.\r\n");
  return rc;
}
