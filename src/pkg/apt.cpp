#include "apt.h"

#include <string.h>

#include <vector>

#include "../cmds/registry.h"
#include "../shell/session.h"
#include "../vfs/vfs.h"
#include "online.h"
#include "packages/list.h"

namespace pkg {

static const char kDbDir[] = "/var/lib/apt";
static const char kDb[] = "/var/lib/apt/installed";

// ------------------------------------------------------------------ catalogue
static const Command kNano[] = {{"nano", "small text editor", cmd_nano}};
static const Command kHtop[] = {{"htop", "live system and task monitor", cmd_htop}};
static const Command kFastfetch[] = {{"fastfetch", "system information with a logo", cmd_fastfetch}};
static const Command kTree[] = {{"tree", "show folders as a tree", cmd_tree}};
static const Command kPing[] = {{"ping", "check if a host answers", cmd_ping}};
static const Command kCurl[] = {{"curl", "fetch a web page or file", cmd_curl}};
static const Command kWget[] = {{"wget", "download a file", cmd_wget}};
static const Command kCowsay[] = {{"cowsay", "a cow says your message", cmd_cowsay}};
static const Command kSl[] = {{"sl", "a train drives by", cmd_sl}};
static const Command kCmatrix[] = {{"cmatrix", "falling green characters", cmd_cmatrix}};
static const Command kSnake[] = {{"snake", "the classic snake game", cmd_snake}};
static const Command kLynx[] = {{"lynx", "text web browser", cmd_lynx}};
static const Command kPython[] = {{"python", "Python 3 (MicroPython)", cmd_python},
                                  {"python3", "Python 3 (MicroPython)", cmd_python}};
static const Command kNmap[] = {{"nmap", "scan a host for open TCP ports", cmd_nmap}};
static const Command kNetTools[] = {{"arp", "show the ARP cache (IP <-> MAC)", cmd_arp},
                                     {"netstat", "show connections and interfaces", cmd_netstat}};
static const Command kHttpd[] = {{"httpd", "host a website from a folder", cmd_httpd}};
static const Command kDocker[] = {{"docker", "run Python and WebAssembly apps in containers", cmd_docker}};
static const Command kNetwatch[] = {{"netwatch", "watch your network (bettercap-style)", cmd_netwatch}};
static const Command kTraceroute[] = {{"traceroute", "show the routers on the way to a host", cmd_traceroute}};
static const Command kMtr[] = {{"mtr", "live traceroute + ping stats", cmd_mtr}};
static const Command kDnsutils[] = {{"dig", "query DNS records", cmd_dig},
                                    {"nslookup", "look up a name", cmd_nslookup},
                                    {"host", "look up a name (short)", cmd_host}};
static const Command kWhois[] = {{"whois", "who owns a domain or IP", cmd_whois}};
static const Command kIproute2[] = {{"ip", "show addresses, links, routes, neighbours", cmd_ip}};
static const Command kEthtool[] = {{"ethtool", "show the Wi-Fi link settings", cmd_ethtool}};
static const Command kIperf3[] = {{"iperf3", "measure TCP throughput to an iperf3 server", cmd_iperf3}};
static const Command kUnzip[] = {{"unzip", "extract a .zip archive", cmd_unzip}};
static const Command kZip[] = {{"zip", "create a .zip archive (stored)", cmd_zip}};
static const Command kRsync[] = {{"rsync", "copy/sync folders locally", cmd_rsync}};
static const Command kGit[] = {{"git", "clone a GitHub repo snapshot", cmd_git}};
static const Command kGobuster[] = {{"gobuster", "find paths on a web server", cmd_gobuster}};
static const Command kNikto[] = {{"nikto", "check a web server for common issues", cmd_nikto}};
static const Command kTcpdump[] = {{"tcpdump", "show Wi-Fi frame headers", cmd_tcpdump}};
static const Command kTshark[] = {{"tshark", "show Wi-Fi frame headers", cmd_tshark}};
static const Command kTmux[] = {{"tmux", "terminal multiplexer (sessions, windows)", cmd_tmux}};
// vim and vim-colors provide the same commands; vim-colors switches the colours on.
static const Command kVim[] = {{"vim", "vim-style modal text editor", cmd_vim},
                               {"vi", "vim-style modal text editor", cmd_vim}};

#define CMDS(x) x, sizeof(x) / sizeof(x[0])

static const Package kPackages[] = {
    {"cmatrix", "1.0", "games", "Falling characters screensaver",
     "Fills the terminal with falling green characters. Press any key to stop.", CMDS(kCmatrix)},
    {"cowsay", "1.0", "games", "A talking cow",
     "Prints your message in a speech bubble, said by a cow.\nUsage: cowsay Hello there", CMDS(kCowsay)},
    {"curl", "1.0", "web", "Fetch web pages and files (http, https)",
     "Downloads a URL and prints it, or saves it with -o FILE.\nHTTPS certificates are "
     "checked against the built-in list of trusted authorities.",
     CMDS(kCurl)},
    {"docker", "1.2", "admin", "Run Python and WebAssembly apps in containers (Docker-style)",
     "MiniLinux's own small Docker: not the real one, which needs the Linux kernel.\n"
     "Containers run MicroPython or WebAssembly programs, each in a folder of its own\n"
     "that it sees as /, with its own variables (-e) and log. docker run hello-world,\n"
     "docker run -it python, docker build -t app ., docker run -d app, ps, logs, stop.\n"
     "docker pull gets WebAssembly (wasi/wasm) images from Docker Hub; big ones need an\n"
     "ESP32-S3 with PSRAM. Web servers: docker run -d -p 8080:80 hello-web (Python),\n"
     "or a WebAssembly server with -p. One Python container and up to 4 WebAssembly\n"
     "containers run at once.",
     CMDS(kDocker)},
    {"fastfetch", "1.0", "utils", "System information with a logo",
     "Shows the board, chip, memory, storage, network and more next to a logo.", CMDS(kFastfetch)},
    {"httpd", "1.0", "web", "Host a website from the board",
     "Serves a folder of files (.html, .css, .js, images) as a website to devices on your\n"
     "Wi-Fi. Usage: httpd [DIR] (default /root/www), httpd stop, httpd status.\n"
     "A folder without index.html shows a list of its files. Serves files only.",
     CMDS(kHttpd)},
    {"htop", "1.0", "utils", "Interactive system monitor",
     "Live CPU, memory and storage bars plus a list of running tasks with their CPU use.\n"
     "Keys: q or F10 quit.",
     CMDS(kHtop)},
    {"iputils-ping", "1.0", "net", "Tools to test whether hosts are reachable",
     "Provides ping. Sends ICMP echo requests and shows the round-trip time.\nUsage: ping "
     "[-c COUNT] HOST",
     CMDS(kPing)},
    {"lynx", "1.0", "web", "Text-mode web browser",
     "Browse the web in the terminal, as text. Links are numbered: type the number\n"
     "and Enter to follow one. g opens a URL, s searches, Left goes back, q quits.\n"
     "No images, CSS or JavaScript. lynx -dump URL prints a page as text.",
     CMDS(kLynx)},
    {"python3", "1.29.0", "interpreters", "Python 3 language (MicroPython)",
     "MicroPython 1.29 from micropython.org (MIT license): the Python 3 language for\n"
     "microcontrollers, built into MiniLinux. python = interactive prompt, python FILE\n"
     "runs a script. Modules: math, random, json, re, time, os, sys, collections and\n"
     "more. Not CPython: no pip or big libraries, and about 64 KB of memory.",
     CMDS(kPython)},
    {"nano", "1.0", "editors", "Small, friendly text editor",
     "A full-screen editor in the spirit of GNU nano, written for MiniLinux.\n"
     "Keys: ^O save, ^X exit, ^W search, ^K cut line, ^U paste, ^G help.",
     CMDS(kNano)},
    {"net-tools", "1.0", "net", "Classic network tools (arp, netstat)",
     "Provides arp (show which IPs map to which MAC addresses on your network) and\n"
     "netstat (list the board's connections and interfaces).",
     CMDS(kNetTools)},
    {"nmap", "1.0", "net", "Network port scanner",
     "Scans a host on your own network for open TCP ports.\nUsage: nmap [-p PORTS] HOST  "
     "(PORTS: 22 | 22,80,443 | 1-1024; default common ports)\n"
     "Only scan hosts and networks you own or have permission to test.",
     CMDS(kNmap)},
    {"netwatch", "1.0", "net", "Watch your own network (bettercap-style)",
     "A bettercap-style monitor for your OWN network. net.probe scans the subnet for\n"
     "devices, net.show lists them, net.watch warns if the gateway's MAC changes (the\n"
     "sign of ARP spoofing). It only watches: no spoofing and no sniffing of traffic.",
     CMDS(kNetwatch)},
    {"sl", "1.0", "games", "A train for when you mistype ls",
     "Animates a small steam train across the terminal.", CMDS(kSl)},
    {"snake", "1.0", "games", "Snake game",
     "Steer the snake with the arrow keys (or WASD), eat the food, don't hit the walls or "
     "yourself. q quits.",
     CMDS(kSnake)},
    {"tree", "1.0", "utils", "List folders as a tree",
     "Prints the folders and files below a path as an indented tree.", CMDS(kTree)},
    {"vim", "1.0", "editors", "Vim-style modal text editor (big files)",
     "MiniLinux's own vim-style editor, not the real Vim. It keeps the whole file in one\n"
     "block of memory, so it opens files much bigger than nano can. NORMAL and INSERT\n"
     "modes, hjkl, w b e, dd yy p, u undo, /search, :%s/old/new/g, :w :q :wq.\n"
     "Inside vim, :help lists the keys. For code colours install vim-colors.",
     CMDS(kVim)},
    {"vim-colors", "1.0", "editors", "vim with code colours (syntax highlighting)",
     "The vim editor with syntax colours switched on: C/C++/Arduino, Python,\n"
     "JavaScript, JSON, shell, HTML/XML, CSS, config files and Markdown.\n"
     "Same commands as vim; :syntax off and :syntax on toggle the colours.",
     CMDS(kVim)},
    {"wget", "1.0", "web", "Download files from the web",
     "Saves a URL to a file in the current folder (or -O FILE).", CMDS(kWget)},
    {"traceroute", "1.0", "net", "Show the routers on the way to a host",
     "Sends ICMP echoes with a growing TTL and prints each router that replies.\n"
     "traceroute HOST, -m MAXHOPS, -q PROBES, -w MS. Ctrl-C stops.", CMDS(kTraceroute)},
    {"mtr", "1.0", "net", "Live traceroute with ping statistics",
     "Combines traceroute and ping: a live table of every hop with loss% and\n"
     "last/best/avg/worst round-trip times. mtr HOST. Ctrl-C stops.", CMDS(kMtr)},
    {"dnsutils", "1.0", "net", "DNS lookup tools (dig, nslookup, host)",
     "Ask the board's DNS resolver for records. dig [TYPE] NAME [+short] (A, AAAA,\n"
     "NS, CNAME, MX, TXT, SOA, PTR); nslookup NAME; host NAME.", CMDS(kDnsutils)},
    {"whois", "1.0", "net", "Who owns a domain or IP address",
     "Looks up registration details over the whois protocol (TCP port 43), following\n"
     "the referral from IANA to the registry that holds the record. whois DOMAIN|IP.", CMDS(kWhois)},
    {"iproute2", "1.0", "net", "Show addresses, links, routes and neighbours (ip)",
     "The ip command over the board's Wi-Fi: ip addr, ip link, ip route, ip neigh.\n"
     "wlan0 is the Wi-Fi station, lo the loopback.", CMDS(kIproute2)},
    {"ethtool", "1.0", "net", "Show the Wi-Fi link settings",
     "ethtool [wlan0] shows whether the link is up and, for Wi-Fi, the SSID, channel,\n"
     "signal strength and BSSID.", CMDS(kEthtool)},
    {"iperf3", "1.0", "net", "Measure TCP throughput to an iperf3 server",
     "iperf3 -c HOST [-p PORT] [-t SECS] [-R]. Runs a real test against a standard\n"
     "`iperf3 -s` server: upload by default, download with -R. TCP only (no UDP).", CMDS(kIperf3)},
    {"unzip", "1.0", "utils", "Extract .zip archives",
     "unzip FILE.zip [-d DIR], or unzip -l FILE.zip to list. Handles stored and\n"
     "deflated entries. Unsafe paths (../) are refused. No encrypted or zip64 archives.", CMDS(kUnzip)},
    {"zip", "1.0", "utils", "Create .zip archives",
     "zip [-r] OUT.zip FILE|DIR... Packs files into a .zip. Entries are stored (not\n"
     "compressed), which any unzip can read. -r includes folders.", CMDS(kZip)},
    {"rsync", "1.0", "utils", "Copy and sync folders (local only)",
     "rsync [-a] [-v] [-n] [--delete] SRC... DEST on the board's own filesystem. No\n"
     "remote host, daemon or ssh. Copies files that are missing or a different size.", CMDS(kRsync)},
    {"git", "1.0", "admin", "Clone a snapshot of a public GitHub repo",
     "git clone [-b BRANCH] OWNER/REPO|URL [DIR] downloads the branch as a .tar.gz and\n"
     "unpacks it. A snapshot only: no .git history, so no commit/push/pull. git version.", CMDS(kGit)},
    {"gobuster", "1.0", "security", "Find paths that exist on a web server",
     "gobuster dir -u URL [-w WORDLIST]. Requests many paths and reports the ones that\n"
     "exist (by status code), rate-limited. Only looks; never exploits. Scan only hosts\n"
     "you are allowed to.", CMDS(kGobuster)},
    {"nikto", "1.0", "security", "Check a web server for common issues",
     "nikto -h URL. Flags sensitive paths (.git, .env, server-status...) and missing\n"
     "security headers. Only looks; never exploits. Scan only hosts you are allowed to.", CMDS(kNikto)},
    {"tcpdump", "1.0", "security", "Show Wi-Fi frame headers on the air",
     "tcpdump [-c COUNT] [-a]. Shows 802.11 frame headers (type, addresses, length,\n"
     "signal) on the current channel -- headers only, never payload. -a includes other\n"
     "devices' data frames. Capture only where you are allowed to. Ctrl-C stops.", CMDS(kTcpdump)},
    {"tshark", "1.0", "security", "Show Wi-Fi frame headers (tshark-style)",
     "Like tcpdump with a numbered, columned layout. tshark [-c COUNT] [-a]. Headers\n"
     "only, never payload. Capture only where you are allowed to.", CMDS(kTshark)},
    {"tmux", "1.0", "utils", "Terminal multiplexer (sessions and windows)",
     "Keeps named sessions and windows that persist in memory. Prefix Ctrl-b: c new\n"
     "window, n/p switch, w list, d detach, & kill, ? help. One window is interactive at\n"
     "a time (single terminal line); each keeps its own folder. tmux, tmux new -s NAME,\n"
     "tmux ls, tmux attach -t NAME.", CMDS(kTmux)},
};

static std::vector<String> g_installed;

// ------------------------------------------------------------------ state
static void save() {
  const char* err;
  if (!vfs::exists("/var/lib")) vfs::make_dir("/var/lib", &err);
  if (!vfs::exists(kDbDir)) vfs::make_dir(kDbDir, &err);
  String text;
  for (auto& n : g_installed) text += n + "\n";
  vfs::write_text(kDb, text.c_str());
}

void begin() {
  g_installed.clear();
  File f = vfs::open(kDb, "r");
  if (f) {  // no file yet: no built-in package installed (online ones are tracked apart)
    while (f.available()) {
      String line = f.readStringUntil('\n');
      line.trim();
      if (line.length() && find(line.c_str())) g_installed.push_back(line);
    }
    f.close();
  }
  online::begin();
}

const Package* all(size_t* count) {
  *count = sizeof(kPackages) / sizeof(kPackages[0]);
  return kPackages;
}

const Package* find(const char* name) {
  for (auto& p : kPackages)
    if (!strcmp(p.name, name)) return &p;
  return nullptr;
}

bool installed(const Package* p) {
  for (auto& n : g_installed)
    if (n == p->name) return true;
  return false;
}

size_t installed_count() { return g_installed.size(); }

void install(const Package* p) {
  if (installed(p)) return;
  g_installed.push_back(p->name);
  save();
}

void remove(const Package* p) {
  for (size_t i = 0; i < g_installed.size(); i++) {
    if (g_installed[i] == p->name) {
      g_installed.erase(g_installed.begin() + i);
      save();
      return;
    }
  }
}

const Package* provider(const char* command) {
  for (auto& p : kPackages)
    for (size_t i = 0; i < p.command_count; i++)
      if (!strcmp(p.commands[i].name, command)) return &p;
  return nullptr;
}

const Command* find_command(const char* name) {
  for (auto& p : kPackages) {
    if (!installed(&p)) continue;
    for (size_t i = 0; i < p.command_count; i++)
      if (!strcmp(p.commands[i].name, name)) return &p.commands[i];
  }
  return online::find_command(name);
}

int complete(const char* prefix, size_t len, const char** out, int max) {
  int n = 0;
  for (auto& p : kPackages) {
    if (!installed(&p)) continue;
    for (size_t i = 0; i < p.command_count && n < max; i++)
      if (!strncmp(p.commands[i].name, prefix, len)) out[n++] = p.commands[i].name;
  }
  if (n < max) n += online::complete(prefix, len, out + n, max - n);
  return n;
}

}  // namespace pkg


// ------------------------------------------------------------------ apt command
// Every package comes from the signed package list on the MiniLinux website. "builtin"
// packages are already in the firmware and are switched on; "python" packages are
// downloaded, checked against the list and saved under /usr/lib/apt.
using pkg::Index;
using pkg::OnlinePackage;
using pkg::Package;
namespace online = pkg::online;

static void apt_usage(Tty& o) {
  o.print(
      "MiniLinux apt 2.0 - install packages from the MiniLinux package list\r\n"
      "\r\n"
      "usage: apt update               fetch the signed package list\r\n"
      "       apt list [--installed]   list packages\r\n"
      "       apt search WORD          find packages\r\n"
      "       apt show PACKAGE         details of a package\r\n"
      "       apt install PACKAGE...   install packages\r\n"
      "       apt remove PACKAGE...    remove packages\r\n"
      "       apt upgrade              install newer versions\r\n"
      "\r\n"
      "Packages come only from the MiniLinux package list, which must carry a valid\r\n"
      "signature. They are MiniLinux's own programs, not Debian packages.\r\n");
}

static bool is_installed(const OnlinePackage& p) {
  if (p.kind == "builtin") {
    const Package* b = pkg::find(p.name.c_str());
    return b && pkg::installed(b);
  }
  return online::is_installed(p.name.c_str());
}

static void list_line(Tty& o, const String& name, const String& version, const char* tag) {
  o.printf("\x1b[32m%s\x1b[0m/minilinux %s all%s\r\n", name.c_str(), version.c_str(), tag);
}

static String status_tag(const OnlinePackage& p) {
  if (!is_installed(p)) return "";
  if (p.kind == "python") {
    String v = online::installed_version(p.name.c_str());
    if (v != p.version) return " [installed, upgradable from " + v + "]";
  }
  return " [installed]";
}

// Package named `name` in the list, or the one providing command `name`.
static const OnlinePackage* locate(Tty& o, const Index& idx, const char* name) {
  const OnlinePackage* p = pkg::find_online(idx, name);
  if (p) return p;
  for (auto& q : idx.packages) {
    bool provides = false;
    if (q.kind == "python") {
      for (auto& c : q.commands) provides |= c.name == name;
    } else {
      const Package* b = pkg::provider(name);
      provides = b && q.name == b->name;
    }
    if (provides) {
      o.printf("Note, selecting '%s' instead of '%s'\r\n", q.name.c_str(), name);
      return &q;
    }
  }
  return nullptr;
}

static int apt_install(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  int named = 0;
  for (int i = 2; i < argc; i++) named += argv[i][0] != '-';
  if (!named) {
    o.print("E: No packages given. Example: apt install nano\r\n");
    return 100;
  }
  Index idx;
  if (!online::ensure(ctx, idx)) return 100;
  std::vector<const OnlinePackage*> todo;
  for (int i = 2; i < argc; i++) {
    if (argv[i][0] == '-') continue;  // accept -y and friends
    const OnlinePackage* p = locate(o, idx, argv[i]);
    if (!p) {
      o.printf("E: Unable to locate package %s\r\n", argv[i]);
      return 100;
    }
    if (p->kind == "builtin" && !pkg::find(p->name.c_str())) {
      o.printf("E: %s needs a newer MiniLinux firmware.\r\n", p->name.c_str());
      return 100;
    }
    if (is_installed(*p) && status_tag(*p) == " [installed]") {
      o.printf("%s is already the newest version (%s).\r\n", p->name.c_str(), p->version.c_str());
      continue;
    }
    bool dup = false;
    for (auto q : todo) dup |= q == p;
    if (!dup) todo.push_back(p);
  }
  o.print("Reading package lists... Done\r\n");
  if (todo.empty()) {
    o.print("0 upgraded, 0 newly installed, 0 to remove.\r\n");
    return 0;
  }
  o.print("The following NEW packages will be installed:\r\n ");
  for (auto p : todo) o.printf(" %s", p->name.c_str());
  o.print("\r\n");
  int failed = 0;
  const char* first_cmd = nullptr;
  for (auto p : todo) {
    if (p->kind == "builtin") {
      const Package* b = pkg::find(p->name.c_str());
      pkg::install(b);
      first_cmd = b->commands[0].name;
    } else if (!online::install(ctx, *p)) {
      failed++;
      continue;
    } else {
      first_cmd = p->commands.empty() ? nullptr : p->commands[0].name.c_str();
    }
    o.printf("Setting up %s (%s) ...\r\n", p->name.c_str(), p->version.c_str());
  }
  if (failed) {
    o.printf("E: %d package(s) were not installed.\r\n", failed);
    return 100;
  }
  if (todo.size() == 1 && first_cmd && find_command(first_cmd))
    o.printf("\r\nDone. Try it: \x1b[1m%s\x1b[0m\r\n", first_cmd);
  return 0;
}

static int apt_remove(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  int named = 0, removed = 0;
  for (int i = 2; i < argc; i++) {
    if (argv[i][0] == '-') continue;
    named++;
    const Package* b = pkg::find(argv[i]);
    if (!b) {
      const Package* prov = pkg::provider(argv[i]);
      if (prov && pkg::installed(prov)) b = prov;
    }
    if (b && pkg::installed(b)) {
      pkg::remove(b);
      o.printf("Removing %s (%s) ...\r\n", b->name, b->version);
      removed++;
    } else if (online::is_installed(argv[i])) {
      String v = online::installed_version(argv[i]);
      online::remove(ctx, argv[i]);
      o.printf("Removing %s (%s) ...\r\n", argv[i], v.c_str());
      removed++;
    } else {
      o.printf("Package '%s' is not installed, so not removed\r\n", argv[i]);
    }
  }
  if (!named) {
    o.print("E: No packages given. Example: apt remove nano\r\n");
    return 100;
  }
  o.printf("0 upgraded, 0 newly installed, %d to remove.\r\n", removed);
  return 0;
}

static int apt_upgrade(Context& ctx) {
  Tty& o = ctx.out;
  if (!online::update(ctx)) return 100;
  Index idx;
  if (!online::ensure(ctx, idx)) return 100;
  int done = 0, failed = 0;
  std::vector<String> names;
  online::installed_names(names);
  for (auto& n : names) {
    const OnlinePackage* p = pkg::find_online(idx, n.c_str());
    if (!p || p->kind != "python" || online::installed_version(n.c_str()) == p->version) continue;
    o.printf("Upgrading %s to %s ...\r\n", n.c_str(), p->version.c_str());
    if (online::install(ctx, *p))
      done++;
    else
      failed++;
  }
  o.printf("%d upgraded, 0 newly installed, 0 to remove.\r\n", done);
  if (failed) o.printf("E: %d package(s) could not be upgraded.\r\n", failed);
  return failed ? 100 : 0;
}

static void list_unoffered(Tty& o, const Index* idx) {
  size_t count;
  const Package* all = pkg::all(&count);
  for (size_t i = 0; i < count; i++)
    if (pkg::installed(&all[i]) && (!idx || !pkg::find_online(*idx, all[i].name)))
      list_line(o, all[i].name, all[i].version, idx ? " [installed, no longer offered]" : " [installed]");
  std::vector<String> names;
  online::installed_names(names);
  for (auto& n : names)
    if (!idx || !pkg::find_online(*idx, n.c_str()))
      list_line(o, n, online::installed_version(n.c_str()),
                idx ? " [installed, no longer offered]" : " [installed]");
}

static bool contains_ci(const String& hay, const char* needle) {
  String h = hay, n = needle;
  h.toLowerCase();
  n.toLowerCase();
  return h.indexOf(n) >= 0;
}

int cmd_apt(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "help")) {
    apt_usage(o);
    return argc < 2 ? 1 : 0;
  }
  const char* sub = argv[1];
  if (!strcmp(sub, "install")) return apt_install(ctx, argc, argv);
  if (!strcmp(sub, "remove") || !strcmp(sub, "purge")) return apt_remove(ctx, argc, argv);
  if (!strcmp(sub, "update")) return online::update(ctx) ? 0 : 100;
  if (!strcmp(sub, "upgrade") || !strcmp(sub, "full-upgrade")) return apt_upgrade(ctx);

  if (!strcmp(sub, "list")) {
    bool only_installed = argc > 2 && !strcmp(argv[2], "--installed");
    Index idx;
    bool have = online::ensure(ctx, idx);
    if (!have) o.print("W: Showing installed packages only.\r\n");
    o.print("Listing... Done\r\n");
    if (have)
      for (auto& p : idx.packages)
        if (!only_installed || is_installed(p)) list_line(o, p.name, p.version, status_tag(p).c_str());
    list_unoffered(o, have ? &idx : nullptr);
    return have ? 0 : 100;
  }
  if (!strcmp(sub, "search")) {
    if (argc < 3) {
      o.print("E: You must give at least one search pattern\r\n");
      return 100;
    }
    Index idx;
    if (!online::ensure(ctx, idx)) return 100;
    o.print("Sorting... Done\r\nFull Text Search... Done\r\n");
    for (auto& p : idx.packages) {
      const Package* b = p.kind == "builtin" ? pkg::find(p.name.c_str()) : nullptr;
      if (contains_ci(p.name, argv[2]) || contains_ci(p.summary, argv[2]) ||
          (b && contains_ci(b->description, argv[2]))) {
        list_line(o, p.name, p.version, status_tag(p).c_str());
        o.printf("  %s\r\n\r\n", p.summary.c_str());
      }
    }
    return 0;
  }
  if (!strcmp(sub, "show")) {
    if (argc < 3) {
      o.print("E: No packages found\r\n");
      return 100;
    }
    Index idx;
    if (!online::ensure(ctx, idx)) return 100;
    const OnlinePackage* p = pkg::find_online(idx, argv[2]);
    if (!p) {
      o.printf("E: No packages found (%s)\r\n", argv[2]);
      return 100;
    }
    const Package* b = p->kind == "builtin" ? pkg::find(p->name.c_str()) : nullptr;
    o.printf("Package: %s\r\nVersion: %s\r\nMaintainer: MiniLinux\r\n", p->name.c_str(), p->version.c_str());
    o.printf("Type: %s\r\n", p->kind == "builtin" ? "built into the firmware" : "online (Python program)");
    if (p->kind == "python") {
      size_t total = 0;
      for (auto& f : p->files) total += f.size;
      o.printf("Download-Size: %u bytes\r\n", (unsigned)total);
    }
    o.printf("Status: %s\r\nProvides commands:", is_installed(*p) ? "installed" : "not installed");
    if (b)
      for (size_t i = 0; i < b->command_count; i++) o.printf(" %s", b->commands[i].name);
    for (auto& c : p->commands) o.printf(" %s", c.name.c_str());
    o.printf("\r\nDescription: %s\r\n", p->summary.c_str());
    if (b) {
      String d = b->description;
      int start = 0;
      while (start <= (int)d.length()) {
        int nl = d.indexOf('\n', start);
        if (nl < 0) nl = d.length();
        o.printf(" %s\r\n", d.substring(start, nl).c_str());
        start = nl + 1;
      }
    }
    o.print(" Note: MiniLinux's own implementation, not the Debian program.\r\n");
    return 0;
  }
  o.printf("E: Invalid operation %s\r\n", sub);
  return 100;
}
