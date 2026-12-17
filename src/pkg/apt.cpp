#include "apt.h"

#include <string.h>

#include <vector>

#include "../shell/session.h"
#include "../vfs/vfs.h"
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
    {"fastfetch", "1.0", "utils", "System information with a logo",
     "Shows the board, chip, memory, storage, network and more next to a logo.", CMDS(kFastfetch)},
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
    {"sl", "1.0", "games", "A train for when you mistype ls",
     "Animates a small steam train across the terminal.", CMDS(kSl)},
    {"snake", "1.0", "games", "Snake game",
     "Steer the snake with the arrow keys (or WASD), eat the food, don't hit the walls or "
     "yourself. q quits.",
     CMDS(kSnake)},
    {"tree", "1.0", "utils", "List folders as a tree",
     "Prints the folders and files below a path as an indented tree.", CMDS(kTree)},
    {"wget", "1.0", "web", "Download files from the web",
     "Saves a URL to a file in the current folder (or -O FILE).", CMDS(kWget)},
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
  if (!f) return;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.length() && find(line.c_str())) g_installed.push_back(line);
  }
  f.close();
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
  return nullptr;
}

int complete(const char* prefix, size_t len, const char** out, int max) {
  int n = 0;
  for (auto& p : kPackages) {
    if (!installed(&p)) continue;
    for (size_t i = 0; i < p.command_count && n < max; i++)
      if (!strncmp(p.commands[i].name, prefix, len)) out[n++] = p.commands[i].name;
  }
  return n;
}

}  // namespace pkg

// ------------------------------------------------------------------ apt command
using pkg::Package;

static void apt_usage(Tty& o) {
  o.print(
      "MiniLinux apt 1.0 - install the tools that come with MiniLinux\r\n"
      "\r\n"
      "usage: apt list [--installed]   list packages\r\n"
      "       apt search WORD          find packages\r\n"
      "       apt show PACKAGE         details of a package\r\n"
      "       apt install PACKAGE...   install packages\r\n"
      "       apt remove PACKAGE...    remove packages\r\n"
      "       apt update | upgrade     check the package list\r\n"
      "\r\n"
      "Packages are MiniLinux's own small versions of popular tools, built into the\r\n"
      "firmware. Installing one makes its commands available.\r\n");
}

static void list_line(Tty& o, const Package& p) {
  o.printf("\x1b[32m%s\x1b[0m/minilinux %s all%s\r\n", p.name, p.version,
           pkg::installed(&p) ? " [installed]" : "");
}

static int apt_change(Context& ctx, int argc, char** argv, bool install) {
  Tty& o = ctx.out;
  std::vector<const Package*> todo;
  int named = 0;
  for (int i = 2; i < argc; i++) {
    if (argv[i][0] == '-') continue;  // accept -y and friends
    named++;
    const Package* p = pkg::find(argv[i]);
    if (!p) {
      // Maybe they typed a command name, e.g. "apt install ping".
      const Package* prov = pkg::provider(argv[i]);
      if (!prov) {
        o.printf("E: Unable to locate package %s\r\n", argv[i]);
        return 100;
      }
      o.printf("Note, selecting '%s' instead of '%s'\r\n", prov->name, argv[i]);
      p = prov;
    }
    bool have = pkg::installed(p);
    if (install && have) {
      o.printf("%s is already the newest version (%s).\r\n", p->name, p->version);
      continue;
    }
    if (!install && !have) {
      o.printf("Package '%s' is not installed, so not removed\r\n", p->name);
      continue;
    }
    bool dup = false;
    for (auto q : todo) dup |= q == p;
    if (!dup) todo.push_back(p);
  }
  if (!named) {
    o.printf("E: No packages given. Example: apt %s nano\r\n", install ? "install" : "remove");
    return 100;
  }
  o.print("Reading package lists... Done\r\nBuilding dependency tree... Done\r\n");
  if (todo.empty()) {
    o.print("0 upgraded, 0 newly installed, 0 to remove.\r\n");
    return 0;
  }
  o.printf("The following %s will be %s:\r\n ", install ? "NEW packages" : "packages",
           install ? "installed" : "REMOVED");
  for (auto p : todo) o.printf(" %s", p->name);
  o.print("\r\n");
  o.printf("0 upgraded, %u newly installed, %u to remove.\r\n",
           install ? (unsigned)todo.size() : 0u, install ? 0u : (unsigned)todo.size());
  for (auto p : todo) {
    if (install) {
      pkg::install(p);
      o.printf("Setting up %s (%s) ...\r\n", p->name, p->version);
    } else {
      pkg::remove(p);
      o.printf("Removing %s (%s) ...\r\n", p->name, p->version);
    }
  }
  if (install && todo.size() == 1) {
    o.printf("\r\nDone. Try it: \x1b[1m%s\x1b[0m\r\n", todo[0]->commands[0].name);
  }
  return 0;
}

static bool contains_ci(const char* hay, const char* needle) {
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
  size_t count;
  const Package* all = pkg::all(&count);

  if (!strcmp(sub, "install")) return apt_change(ctx, argc, argv, true);
  if (!strcmp(sub, "remove") || !strcmp(sub, "purge")) return apt_change(ctx, argc, argv, false);

  if (!strcmp(sub, "update")) {
    o.print("Hit:1 minilinux built-in packages\r\nReading package lists... Done\r\n");
    o.printf("%u packages available, %u installed. All packages are up to date.\r\n",
             (unsigned)count, (unsigned)pkg::installed_count());
    return 0;
  }
  if (!strcmp(sub, "upgrade") || !strcmp(sub, "full-upgrade")) {
    o.print("Reading package lists... Done\r\nCalculating upgrade... Done\r\n");
    o.print("0 upgraded, 0 newly installed, 0 to remove.\r\n");
    o.print("(Packages are updated together with the MiniLinux firmware.)\r\n");
    return 0;
  }
  if (!strcmp(sub, "list")) {
    bool only_installed = argc > 2 && !strcmp(argv[2], "--installed");
    o.print("Listing... Done\r\n");
    for (size_t i = 0; i < count; i++)
      if (!only_installed || pkg::installed(&all[i])) list_line(o, all[i]);
    return 0;
  }
  if (!strcmp(sub, "search")) {
    if (argc < 3) {
      o.print("E: You must give at least one search pattern\r\n");
      return 100;
    }
    o.print("Sorting... Done\r\nFull Text Search... Done\r\n");
    for (size_t i = 0; i < count; i++) {
      const Package& p = all[i];
      if (contains_ci(p.name, argv[2]) || contains_ci(p.summary, argv[2]) ||
          contains_ci(p.description, argv[2])) {
        list_line(o, p);
        o.printf("  %s\r\n\r\n", p.summary);
      }
    }
    return 0;
  }
  if (!strcmp(sub, "show")) {
    if (argc < 3) {
      o.print("E: No packages found\r\n");
      return 100;
    }
    const Package* p = pkg::find(argv[2]);
    if (!p) {
      o.printf("E: No packages found (%s)\r\n", argv[2]);
      return 100;
    }
    o.printf("Package: %s\r\nVersion: %s\r\nSection: %s\r\nMaintainer: MiniLinux\r\n",
             p->name, p->version, p->section);
    o.printf("Status: %s\r\nProvides commands:", pkg::installed(p) ? "installed" : "not installed");
    for (size_t i = 0; i < p->command_count; i++) o.printf(" %s", p->commands[i].name);
    o.printf("\r\nDescription: %s\r\n", p->summary);
    // Description body, indented like apt does.
    String d = p->description;
    int start = 0;
    while (start <= (int)d.length()) {
      int nl = d.indexOf('\n', start);
      if (nl < 0) nl = d.length();
      o.printf(" %s\r\n", d.substring(start, nl).c_str());
      start = nl + 1;
    }
    o.print(" Note: MiniLinux's own implementation, not the Debian program.\r\n");
    return 0;
  }
  o.printf("E: Invalid operation %s\r\n", sub);
  return 100;
}
