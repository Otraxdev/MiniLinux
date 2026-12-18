// traceroute and mtr: find the routers on the way to a host, using ICMP echo
// requests with a growing IP TTL (a router that drops the packet at TTL 0 sends
// back "time exceeded", which tells us its address). Our own small versions, not
// the real traceroute/mtr. Needs the lwIP raw socket API (ICMP).
#include "../../hal/net_compat.h"  // Arduino network headers first

#include <lwip/inet_chksum.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <string.h>

#include <vector>

#include "../../term/terminal.h"
#include "list.h"

namespace {

// ICMP echo request/reply header (RFC 792), as it goes on the wire.
struct IcmpEcho {
  uint8_t type;   // 8 request, 0 reply, 11 time exceeded, 3 unreachable
  uint8_t code;
  uint16_t cksum;
  uint16_t id;
  uint16_t seq;
};

constexpr uint8_t kEchoRequest = 8, kEchoReply = 0, kTimeExceeded = 11, kUnreachable = 3;

// What one reply told us.
struct Reply {
  bool got = false;       // a reply arrived in time
  bool reached = false;   // it came from the target (echo reply)
  uint32_t from = 0;      // who sent it (network order)
  uint32_t ms = 0;        // round trip
};

bool resolve(const char* host, uint32_t& ip_net, String& shown) {
  struct addrinfo hint = {}, *res = nullptr;
  hint.ai_family = AF_INET;
  if (getaddrinfo(host, nullptr, &hint, &res) != 0 || !res) return false;
  struct in_addr a = ((struct sockaddr_in*)res->ai_addr)->sin_addr;
  freeaddrinfo(res);
  ip_net = a.s_addr;
  char buf[16];
  inet_ntoa_r(a, buf, sizeof(buf));
  shown = buf;
  return true;
}

String ip_str(uint32_t net) {
  struct in_addr a;
  a.s_addr = net;
  char buf[16];
  inet_ntoa_r(a, buf, sizeof(buf));
  return buf;
}

// Sends one echo request to `target` with the given TTL, then waits up to
// timeout_ms for the matching time-exceeded or echo reply.
Reply probe(int sock, uint32_t target, int ttl, uint16_t id, uint16_t seq, int timeout_ms) {
  Reply r;
  setsockopt(sock, IPPROTO_IP, IP_TTL, &ttl, sizeof(ttl));

  IcmpEcho echo = {};
  echo.type = kEchoRequest;
  echo.id = lwip_htons(id);
  echo.seq = lwip_htons(seq);
  echo.cksum = 0;
  echo.cksum = inet_chksum(&echo, sizeof(echo));

  struct sockaddr_in dst = {};
  dst.sin_family = AF_INET;
  dst.sin_addr.s_addr = target;
  uint32_t sent = millis();
  if (lwip_sendto(sock, &echo, sizeof(echo), 0, (struct sockaddr*)&dst, sizeof(dst)) < 0) return r;

  for (;;) {
    int elapsed = (int)(millis() - sent);
    int left = timeout_ms - elapsed;
    if (left <= 0) return r;
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(sock, &rd);
    struct timeval tv = {left / 1000, (left % 1000) * 1000};
    if (lwip_select(sock + 1, &rd, nullptr, nullptr, &tv) <= 0) return r;

    uint8_t buf[128];
    struct sockaddr_in from = {};
    socklen_t fl = sizeof(from);
    int n = lwip_recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr*)&from, &fl);
    if (n < 20 + (int)sizeof(IcmpEcho)) continue;
    // A raw IPv4 socket hands us the IP header first.
    int ihl = (buf[0] & 0x0f) * 4;
    if (n < ihl + (int)sizeof(IcmpEcho)) continue;
    IcmpEcho* icmp = (IcmpEcho*)(buf + ihl);

    uint16_t rid = 0, rseq = 0;
    if (icmp->type == kEchoReply) {
      rid = lwip_ntohs(icmp->id);
      rseq = lwip_ntohs(icmp->seq);
    } else if (icmp->type == kTimeExceeded || icmp->type == kUnreachable) {
      // The quoted original packet (our echo request) follows the 8-byte header.
      int off = ihl + 8;
      if (n < off + 20 + (int)sizeof(IcmpEcho)) continue;
      int oihl = (buf[off] & 0x0f) * 4;
      if (n < off + oihl + (int)sizeof(IcmpEcho)) continue;
      IcmpEcho* orig = (IcmpEcho*)(buf + off + oihl);
      rid = lwip_ntohs(orig->id);
      rseq = lwip_ntohs(orig->seq);
    } else {
      continue;
    }
    if (rid != id || rseq != seq) continue;  // not our probe
    r.got = true;
    r.reached = icmp->type == kEchoReply;
    r.from = from.sin_addr.s_addr;
    r.ms = millis() - sent;
    return r;
  }
}

int open_icmp() {
  int s = lwip_socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
  return s;
}

bool aborted(Context& ctx) {
  if (ctx.term.available() > 0) {
    int k = term::read_key(ctx.term, 1);
    if (k == term::ctrl('c') || k == term::kGone) return true;
  }
  return !ctx.term.connected();
}

}  // namespace

int cmd_traceroute(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  int maxhops = 30, probes = 3, timeout_ms = 1000;
  const char* host = nullptr;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-m") && i + 1 < argc) maxhops = max(1, min(64, atoi(argv[++i])));
    else if (!strcmp(argv[i], "-q") && i + 1 < argc) probes = max(1, min(5, atoi(argv[++i])));
    else if (!strcmp(argv[i], "-w") && i + 1 < argc) timeout_ms = max(100, min(5000, atoi(argv[++i])));
    else if (argv[i][0] == '-') {
      o.print("usage: traceroute [-m MAXHOPS] [-q PROBES] [-w MS] HOST\r\n");
      return 2;
    } else host = argv[i];
  }
  if (!host) {
    o.print("usage: traceroute [-m MAXHOPS] [-q PROBES] [-w MS] HOST\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("traceroute: no network connection\r\n");
    return 2;
  }
  uint32_t target;
  String shown;
  if (!resolve(host, target, shown)) {
    o.printf("traceroute: unknown host %s\r\n", host);
    return 2;
  }
  int sock = open_icmp();
  if (sock < 0) {
    o.print("traceroute: could not open an ICMP socket\r\n");
    return 1;
  }

  o.printf("traceroute to %s (%s), %d hops max\r\n", host, shown.c_str(), maxhops);
  uint16_t id = (uint16_t)(millis() & 0xffff) | 1;
  uint16_t seq = 0;
  bool done = false, stop = false;
  for (int ttl = 1; ttl <= maxhops && !done && !stop; ttl++) {
    o.printf("%2d ", ttl);
    uint32_t last_from = 0;
    bool any = false;
    for (int p = 0; p < probes; p++) {
      if (aborted(ctx)) {
        stop = true;
        break;
      }
      Reply r = probe(sock, target, ttl, id, ++seq, timeout_ms);
      if (!r.got) {
        o.print(" *");
        continue;
      }
      any = true;
      if (r.from != last_from) {
        o.printf("%s%s", p && last_from ? "  " : " ", ip_str(r.from).c_str());
        last_from = r.from;
      }
      o.printf("  %u ms", (unsigned)r.ms);
      if (r.reached) done = true;
    }
    if (!any && !stop) o.print("  (no reply)");
    o.print("\r\n");
  }
  lwip_close(sock);
  if (stop) o.print("traceroute: aborted\r\n");
  else if (done) o.printf("traceroute: reached %s\r\n", shown.c_str());
  else o.print("traceroute: did not reach the host within the hop limit\r\n");
  return stop ? 130 : done ? 0 : 1;
}

int cmd_mtr(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  int maxhops = 30, timeout_ms = 1000;
  const char* host = nullptr;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-m") && i + 1 < argc) maxhops = max(1, min(64, atoi(argv[++i])));
    else if (!strcmp(argv[i], "-w") && i + 1 < argc) timeout_ms = max(100, min(5000, atoi(argv[++i])));
    else if (argv[i][0] == '-') {
      o.print("usage: mtr [-m MAXHOPS] [-w MS] HOST   (live route stats; Ctrl-C stops)\r\n");
      return 2;
    } else host = argv[i];
  }
  if (!host) {
    o.print("usage: mtr [-m MAXHOPS] [-w MS] HOST\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("mtr: no network connection\r\n");
    return 2;
  }
  uint32_t target;
  String shown;
  if (!resolve(host, target, shown)) {
    o.printf("mtr: unknown host %s\r\n", host);
    return 2;
  }
  int sock = open_icmp();
  if (sock < 0) {
    o.print("mtr: could not open an ICMP socket\r\n");
    return 1;
  }

  struct Hop {
    uint32_t addr = 0;
    int sent = 0, recv = 0;
    uint32_t last = 0, best = 0xffffffff, worst = 0, sum = 0;
  };
  std::vector<Hop> hops(maxhops);
  int hop_count = maxhops;  // trimmed once we reach the target
  uint16_t id = (uint16_t)(millis() & 0xffff) | 1;
  uint16_t seq = 0;

  term::alt_screen(ctx.out, true);
  term::cursor(ctx.out, false);
  bool stop = false;
  int cycle = 0;
  while (!stop) {
    cycle++;
    for (int h = 0; h < hop_count && !stop; h++) {
      if (aborted(ctx)) {
        stop = true;
        break;
      }
      Hop& hop = hops[h];
      hop.sent++;
      Reply r = probe(sock, target, h + 1, id, ++seq, timeout_ms);
      if (r.got) {
        hop.addr = r.from;
        hop.recv++;
        hop.last = r.ms;
        hop.best = min(hop.best, r.ms);
        hop.worst = max(hop.worst, r.ms);
        hop.sum += r.ms;
        if (r.reached && h + 1 < hop_count) hop_count = h + 1;  // target found: stop here
      }
    }
    // Redraw the table.
    term::clear(ctx.out);
    o.printf("mtr to %s (%s)   cycle %d   Ctrl-C to stop\r\n\r\n", host, shown.c_str(), cycle);
    o.printf("%3s  %-16s %6s %6s %6s %6s %6s %6s\r\n", "Hop", "Address", "Loss%", "Snt", "Last",
             "Best", "Avg", "Wrst");
    for (int h = 0; h < hop_count; h++) {
      Hop& hop = hops[h];
      String addr = hop.addr ? ip_str(hop.addr) : String("???");
      int loss = hop.sent ? (hop.sent - hop.recv) * 100 / hop.sent : 0;
      if (!hop.recv) {
        o.printf("%3d  %-16s %5d%% %6d %6s %6s %6s %6s\r\n", h + 1, addr.c_str(), loss, hop.sent,
                 "-", "-", "-", "-");
      } else {
        o.printf("%3d  %-16s %5d%% %6d %6u %6u %6u %6u\r\n", h + 1, addr.c_str(), loss, hop.sent,
                 (unsigned)hop.last, (unsigned)hop.best, (unsigned)(hop.sum / hop.recv),
                 (unsigned)hop.worst);
      }
    }
  }
  term::cursor(ctx.out, true);
  term::alt_screen(ctx.out, false);
  lwip_close(sock);
  o.print("mtr: stopped\r\n");
  return 0;
}
