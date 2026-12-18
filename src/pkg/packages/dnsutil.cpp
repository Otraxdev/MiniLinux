// dnsutils: dig, nslookup and host. A small DNS client that asks the board's
// resolver over UDP and prints the answers, like the real tools (compressed).
#include "../../hal/net_compat.h"  // Arduino network headers first

#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <string.h>

#include <string>
#include <vector>

#include "list.h"

namespace {

enum { T_A = 1, T_NS = 2, T_CNAME = 5, T_SOA = 6, T_PTR = 12, T_MX = 15, T_TXT = 16, T_AAAA = 28 };

struct QType {
  const char* name;
  uint16_t value;
};
const QType kTypes[] = {{"A", T_A},   {"AAAA", T_AAAA}, {"NS", T_NS}, {"CNAME", T_CNAME},
                        {"MX", T_MX}, {"TXT", T_TXT},   {"SOA", T_SOA}, {"PTR", T_PTR}};

const char* type_name(uint16_t t) {
  for (auto& q : kTypes)
    if (q.value == t) return q.name;
  return "?";
}
bool type_by_name(const char* s, uint16_t& out) {
  for (auto& q : kTypes)
    if (!strcasecmp(q.name, s)) {
      out = q.value;
      return true;
    }
  return false;
}

struct Answer {
  std::string name;
  uint16_t type = 0;
  uint32_t ttl = 0;
  std::string data;   // presentation form (address, name, "text"...)
  uint16_t pref = 0;  // MX preference
};

// Writes a DNS name ("www.example.com" -> 3www7example3com0) at p. Returns bytes written.
size_t write_name(uint8_t* p, const char* name) {
  uint8_t* start = p;
  const char* s = name;
  while (*s) {
    const char* dot = strchr(s, '.');
    size_t len = dot ? (size_t)(dot - s) : strlen(s);
    if (len > 63) len = 63;
    *p++ = (uint8_t)len;
    memcpy(p, s, len);
    p += len;
    if (!dot) break;
    s = dot + 1;
  }
  *p++ = 0;
  return p - start;
}

// Reads a (possibly compressed) DNS name at msg+off into out. Returns the offset
// just past the name in the record stream (following a pointer does not advance it).
size_t read_name(const uint8_t* msg, size_t len, size_t off, std::string& out) {
  size_t jumped_from = 0;
  bool jumped = false;
  int guard = 0;
  for (;;) {
    if (off >= len || ++guard > 128) break;
    uint8_t b = msg[off];
    if ((b & 0xc0) == 0xc0) {  // compression pointer
      if (off + 1 >= len) break;
      size_t ptr = ((b & 0x3f) << 8) | msg[off + 1];
      if (!jumped) {
        jumped_from = off + 2;
        jumped = true;
      }
      off = ptr;
      continue;
    }
    if (b == 0) {
      off++;
      break;
    }
    off++;
    if (off + b > len) break;
    if (!out.empty()) out += '.';
    out.append((const char*)msg + off, b);
    off += b;
  }
  return jumped ? jumped_from : off;
}

String ipv4(const uint8_t* p) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
  return buf;
}
String ipv6(const uint8_t* p) {
  char buf[40];
  snprintf(buf, sizeof(buf), "%x:%x:%x:%x:%x:%x:%x:%x", (p[0] << 8) | p[1], (p[2] << 8) | p[3],
           (p[4] << 8) | p[5], (p[6] << 8) | p[7], (p[8] << 8) | p[9], (p[10] << 8) | p[11],
           (p[12] << 8) | p[13], (p[14] << 8) | p[15]);
  return buf;
}

// Sends one query and parses the answer section. Returns an rcode (0 = ok, <0 = transport
// error) and fills `answers`. `server` is filled with the resolver used.
int query(const char* name, uint16_t qtype, std::vector<Answer>& answers, String& server,
          int& qms) {
  IPAddress dns;  // a server the caller named (dig @8.8.8.8), else the board's resolver
  if (!server.length() || !dns.fromString(server)) dns = WiFi.dnsIP();
  if (dns == IPAddress()) dns = IPAddress(8, 8, 8, 8);
  server = dns.toString();

  uint8_t pkt[512];
  uint16_t qid = (uint16_t)(millis() & 0xffff);
  memset(pkt, 0, 12);
  pkt[0] = qid >> 8;
  pkt[1] = qid & 0xff;
  pkt[2] = 0x01;  // recursion desired
  pkt[5] = 0x01;  // one question
  size_t len = 12;
  len += write_name(pkt + len, name);
  pkt[len++] = qtype >> 8;
  pkt[len++] = qtype & 0xff;
  pkt[len++] = 0;
  pkt[len++] = 1;  // class IN

  int sock = lwip_socket(AF_INET, SOCK_DGRAM, 0);
  if (sock < 0) return -1;
  struct timeval tv = {3, 0};
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  struct sockaddr_in to = {};
  to.sin_family = AF_INET;
  to.sin_port = lwip_htons(53);
  to.sin_addr.s_addr = (uint32_t)dns;
  uint32_t t0 = millis();
  if (lwip_sendto(sock, pkt, len, 0, (struct sockaddr*)&to, sizeof(to)) < 0) {
    lwip_close(sock);
    return -1;
  }
  uint8_t resp[512];
  int n = lwip_recv(sock, resp, sizeof(resp), 0);
  lwip_close(sock);
  qms = (int)(millis() - t0);
  if (n < 12) return -2;
  if (((resp[0] << 8) | resp[1]) != qid) return -2;
  int rcode = resp[3] & 0x0f;
  int qd = (resp[4] << 8) | resp[5];
  int an = (resp[6] << 8) | resp[7];

  size_t off = 12;
  for (int i = 0; i < qd; i++) {  // skip questions
    std::string skip;
    off = read_name(resp, n, off, skip);
    off += 4;
  }
  for (int i = 0; i < an && off + 10 <= (size_t)n; i++) {
    Answer a;
    off = read_name(resp, n, off, a.name);
    if (off + 10 > (size_t)n) break;
    a.type = (resp[off] << 8) | resp[off + 1];
    a.ttl = ((uint32_t)resp[off + 4] << 24) | (resp[off + 5] << 16) | (resp[off + 6] << 8) |
            resp[off + 7];
    uint16_t rdlen = (resp[off + 8] << 8) | resp[off + 9];
    size_t rd = off + 10;
    if (rd + rdlen > (size_t)n) break;
    switch (a.type) {
      case T_A:
        if (rdlen >= 4) a.data = ipv4(resp + rd).c_str();
        break;
      case T_AAAA:
        if (rdlen >= 16) a.data = ipv6(resp + rd).c_str();
        break;
      case T_NS:
      case T_CNAME:
      case T_PTR:
        read_name(resp, n, rd, a.data);
        break;
      case T_MX: {
        a.pref = (resp[rd] << 8) | resp[rd + 1];
        read_name(resp, n, rd + 2, a.data);
        break;
      }
      case T_TXT: {
        size_t p = rd;
        while (p < rd + rdlen) {
          uint8_t l = resp[p++];
          if (p + l > rd + rdlen) break;
          a.data.append((const char*)resp + p, l);
          p += l;
        }
        break;
      }
      case T_SOA: {
        std::string mname, rname;
        size_t p = read_name(resp, n, rd, mname);
        read_name(resp, n, p, rname);
        a.data = mname + " " + rname;
        break;
      }
      default:
        a.data = "(" + std::to_string(rdlen) + " bytes)";
        break;
    }
    answers.push_back(a);
    off = rd + rdlen;
  }
  return rcode;
}

const char* rcode_text(int r) {
  switch (r) {
    case 0: return "NOERROR";
    case 1: return "FORMERR";
    case 2: return "SERVFAIL";
    case 3: return "NXDOMAIN";
    case 4: return "NOTIMP";
    case 5: return "REFUSED";
    default: return "ERROR";
  }
}

}  // namespace

int cmd_dig(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* name = nullptr;
  uint16_t qtype = T_A;
  bool have_type = false, short_out = false;
  String server;  // @SERVER, else the board's resolver
  int words = 0;  // plain words: NAME and maybe TYPE
  for (int i = 1; i < argc; i++)
    if (argv[i][0] != '+' && argv[i][0] != '@') words++;
  for (int i = 1; i < argc; i++) {
    uint16_t t;
    if (!strcmp(argv[i], "+short")) short_out = true;
    else if (argv[i][0] == '+') continue;  // other +options: ignored
    else if (argv[i][0] == '@') server = argv[i] + 1;
    else if (!have_type && words > 1 && type_by_name(argv[i], t)) {  // "dig MX x.com" / "dig x.com MX"
      qtype = t;
      have_type = true;
    } else if (!name) name = argv[i];
  }
  if (server.length() && !IPAddress().fromString(server)) {
    o.printf("dig: @%s: give the server as an IP address\r\n", server.c_str());
    return 2;
  }
  if (!name) {
    o.print("usage: dig [TYPE] NAME [+short]   TYPE: A AAAA NS CNAME MX TXT SOA PTR\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("dig: no network connection\r\n");
    return 2;
  }
  std::vector<Answer> ans;
  int qms = 0;
  int rc = query(name, qtype, ans, server, qms);
  if (rc < 0) {
    o.printf("dig: no answer from the resolver (%s)\r\n", rc == -1 ? "socket error" : "timeout");
    return 1;
  }
  if (short_out) {
    for (auto& a : ans)
      o.printf("%s%s\r\n", a.type == T_MX ? (String(a.pref) + " ").c_str() : "", a.data.c_str());
    if (ans.empty()) return rc == 0 ? 0 : 1;
    return 0;
  }
  o.printf("; <<>> dig (MiniLinux) <<>> %s %s\r\n", type_name(qtype), name);
  o.printf(";; status: %s, %u answer%s\r\n\r\n", rcode_text(rc), (unsigned)ans.size(),
           ans.size() == 1 ? "" : "s");
  o.printf(";; QUESTION SECTION:\r\n;%s.\t\tIN\t%s\r\n\r\n", name, type_name(qtype));
  if (!ans.empty()) {
    o.print(";; ANSWER SECTION:\r\n");
    for (auto& a : ans) {
      if (a.type == T_MX)
        o.printf("%s.\t%u\tIN\t%s\t%u %s.\r\n", a.name.c_str(), (unsigned)a.ttl, type_name(a.type),
                 a.pref, a.data.c_str());
      else
        o.printf("%s.\t%u\tIN\t%s\t%s\r\n", a.name.c_str(), (unsigned)a.ttl, type_name(a.type),
                 a.data.c_str());
    }
    o.print("\r\n");
  }
  o.printf(";; Query time: %d ms\r\n;; SERVER: %s#53\r\n", qms, server.c_str());
  return rc == 0 ? 0 : 1;
}

int cmd_nslookup(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* name = nullptr;
  for (int i = 1; i < argc; i++)
    if (argv[i][0] != '-') name = argv[i];
  if (!name) {
    o.print("usage: nslookup NAME\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("nslookup: no network connection\r\n");
    return 2;
  }
  std::vector<Answer> a4, a6;
  String server;
  int qms = 0;
  query(name, T_A, a4, server, qms);
  query(name, T_AAAA, a6, server, qms);
  o.printf("Server:\t\t%s\r\nAddress:\t%s#53\r\n\r\n", server.c_str(), server.c_str());
  if (a4.empty() && a6.empty()) {
    o.printf("** server can't find %s: NXDOMAIN\r\n", name);
    return 1;
  }
  o.printf("Name:\t%s\r\n", name);
  for (auto& a : a4) o.printf("Address: %s\r\n", a.data.c_str());
  for (auto& a : a6) o.printf("Address: %s\r\n", a.data.c_str());
  return 0;
}

int cmd_host(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* name = nullptr;
  for (int i = 1; i < argc; i++)
    if (argv[i][0] != '-') name = argv[i];
  if (!name) {
    o.print("usage: host NAME\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("host: no network connection\r\n");
    return 2;
  }
  std::vector<Answer> a4, a6, mx;
  String server;
  int qms = 0;
  query(name, T_A, a4, server, qms);
  query(name, T_AAAA, a6, server, qms);
  query(name, T_MX, mx, server, qms);
  if (a4.empty() && a6.empty() && mx.empty()) {
    o.printf("Host %s not found: 3(NXDOMAIN)\r\n", name);
    return 1;
  }
  for (auto& a : a4) o.printf("%s has address %s\r\n", name, a.data.c_str());
  for (auto& a : a6) o.printf("%s has IPv6 address %s\r\n", name, a.data.c_str());
  for (auto& a : mx)
    o.printf("%s mail is handled by %u %s\r\n", name, a.pref, a.data.c_str());
  return 0;
}
