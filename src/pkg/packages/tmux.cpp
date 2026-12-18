// tmux: a small terminal multiplexer. Real tmux runs many shells behind one
// terminal; on a single serial/SSH line MiniLinux keeps named SESSIONS and WINDOWS
// that persist in memory, with the Ctrl-b prefix and a status bar. One window is
// interactive at a time (there is only one line), so windows switch rather than run
// side by side -- each keeps its own working directory. Detach with Ctrl-b d and the
// session stays alive to re-attach later. Our own compressed version.
#include <Arduino.h>
#include <string.h>

#include <string>
#include <vector>

#include "../../cmds/registry.h"
#include "../../shell/session.h"
#include "../../term/terminal.h"
#include "list.h"

namespace {

struct Window {
  String name;
  String cwd = "/root";
};

struct TmuxSession {
  String name;
  std::vector<Window> windows;
  int current = 0;
};

// Sessions live here between attach/detach, for the life of the board.
std::vector<TmuxSession> g_sessions;
int g_next_id = 0;
bool g_attached = false;  // tmux inside tmux would invalidate the session it runs in

TmuxSession* find_session(const String& name) {
  for (auto& s : g_sessions)
    if (s.name == name) return &s;
  return nullptr;
}

String new_session_name() { return "s" + String(g_next_id++); }

// ------------------------------------------------------------------ status bar
void status_bar(Tty& o, const TmuxSession& s) {
  o.print("\x1b[30;42m");  // black on green, like tmux
  o.printf(" [%s] ", s.name.c_str());
  for (size_t i = 0; i < s.windows.size(); i++)
    o.printf("%u:%s%c ", (unsigned)i, s.windows[i].name.c_str(), (int)i == s.current ? '*' : '-');
  o.print("\x1b[0m\r\n");
}

void prompt(Tty& o, const TmuxSession& s) {
  const Window& w = s.windows[s.current];
  o.printf("tmux(%s:%s) %s$ ", s.name.c_str(), w.name.c_str(), w.cwd.c_str());
}

// ------------------------------------------------------------------ line input
// Reads one line into `line`. Returns: 0 got a line, 2 Ctrl-b prefix (the key is in *pfx),
// 3 the connection dropped.
int read_line(Context& ctx, String& line, int* pfx) {
  line = "";
  for (;;) {
    int k = term::read_key(ctx.term, 0);
    if (k == term::kGone) return 3;
    if (k == term::ctrl('b')) {
      *pfx = term::read_key(ctx.term, 0);
      return 2;
    }
    if (k == '\r' || k == '\n') {
      ctx.out.print("\r\n");
      return 0;
    }
    if (k == 127 || k == 8) {
      if (line.length()) {
        line.remove(line.length() - 1);
        ctx.out.print("\b \b");
      }
      continue;
    }
    if (k == term::ctrl('c')) {
      ctx.out.print("^C\r\n");
      line = "";
      return 0;
    }
    if (k >= 32 && k < 127) {
      line += (char)k;
      ctx.out.write((uint8_t)k);
    }
  }
}

// A short prompt to read a value (for renames). Returns false if the line was empty.
bool read_value(Context& ctx, const char* ask, String& out) {
  ctx.out.printf("\r\n%s", ask);
  int pfx;
  read_line(ctx, out, &pfx);
  out.trim();
  return out.length() > 0;
}

// Splits a line into argv (very small: spaces, with simple "double quotes").
int tokenize(char* line, char** argv, int maxargs) {
  int argc = 0;
  char* p = line;
  while (*p && argc < maxargs) {
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) break;
    char* start;
    if (*p == '"') {
      p++;
      start = p;
      while (*p && *p != '"') p++;
    } else {
      start = p;
      while (*p && *p != ' ' && *p != '\t') p++;
    }
    if (*p) *p++ = 0;
    argv[argc++] = start;
  }
  argv[argc] = nullptr;
  return argc;
}

// Runs one command line in the current window. Returns false if the window should close.
bool run_command(Context& ctx, TmuxSession& s, const String& line) {
  Window& w = s.windows[s.current];
  String trimmed = line;
  trimmed.trim();
  if (!trimmed.length()) return true;

  if (trimmed == "exit" || trimmed == "logout") return false;  // exit kills the window

  ctx.session.set_cwd(w.cwd);  // the window's own folder
  char buf[256];
  strncpy(buf, trimmed.c_str(), sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = 0;
  char* argv[Session::kMaxArgs + 1];
  int argc = tokenize(buf, argv, Session::kMaxArgs);
  if (argc > 0) {
    const Command* cmd = find_command(argv[0]);
    if (cmd) {
      cmd->fn(ctx, argc, argv);
    } else {
      ctx.out.printf("tmux: %s: command not found\r\n", argv[0]);
    }
  }
  w.cwd = ctx.session.cwd();  // remember where the command left us
  return true;
}

void help(Tty& o) {
  o.print("\r\ntmux keys (prefix Ctrl-b, then):\r\n"
          "  c  new window        n / p  next / previous window     0-9 select window\r\n"
          "  w  list windows      ,  rename window   $  rename session\r\n"
          "  &  kill window       d  detach (session keeps running)  ?  this help\r\n");
}

// The interactive loop for an attached session. Returns when detached or empty.
void attach_loop(Context& ctx, TmuxSession& s);

// Attaches, and puts the shell's folder back afterwards (windows have their own).
void attach(Context& ctx, TmuxSession& s) {
  String outer_cwd = ctx.session.cwd();
  g_attached = true;
  attach_loop(ctx, s);
  g_attached = false;
  ctx.session.set_cwd(outer_cwd);
}

void attach_loop(Context& ctx, TmuxSession& s) {
  term::clear(ctx.out);
  ctx.out.printf("[attached to tmux session %s; Ctrl-b d detaches, Ctrl-b ? for keys]\r\n",
                 s.name.c_str());
  status_bar(ctx.out, s);
  for (;;) {
    if (s.windows.empty()) {
      ctx.out.print("[no windows left: session ended]\r\n");
      return;
    }
    if (s.current >= (int)s.windows.size()) s.current = s.windows.size() - 1;
    prompt(ctx.out, s);
    String line;
    int pfx = 0;
    int r = read_line(ctx, line, &pfx);
    if (r == 3) return;  // connection gone: leave it attached in memory
    if (r == 0) {
      if (!run_command(ctx, s, line)) {  // window closed
        s.windows.erase(s.windows.begin() + s.current);
        if (!s.windows.empty()) status_bar(ctx.out, s);
      }
      continue;
    }
    // r == 2: a Ctrl-b prefix command
    switch (pfx) {
      case 'c': {
        Window w;
        w.name = "win" + String((int)s.windows.size());
        w.cwd = s.windows.empty() ? "/root" : s.windows[s.current].cwd;
        s.windows.push_back(w);
        s.current = s.windows.size() - 1;
        term::clear(ctx.out);
        status_bar(ctx.out, s);
        break;
      }
      case 'n':
        s.current = (s.current + 1) % s.windows.size();
        term::clear(ctx.out);
        status_bar(ctx.out, s);
        break;
      case 'p':
        s.current = (s.current + s.windows.size() - 1) % s.windows.size();
        term::clear(ctx.out);
        status_bar(ctx.out, s);
        break;
      case 'w':
        status_bar(ctx.out, s);
        break;
      case '&':
      case 'x': {
        s.windows.erase(s.windows.begin() + s.current);
        if (!s.windows.empty()) {
          if (s.current >= (int)s.windows.size()) s.current = s.windows.size() - 1;
          term::clear(ctx.out);
          status_bar(ctx.out, s);
        }
        break;
      }
      case ',': {
        String name;
        if (read_value(ctx, "rename window to: ", name)) s.windows[s.current].name = name;
        status_bar(ctx.out, s);
        break;
      }
      case '$': {
        String name;
        if (read_value(ctx, "rename session to: ", name) && !find_session(name)) s.name = name;
        status_bar(ctx.out, s);
        break;
      }
      case 'd':
        ctx.out.printf("[detached (from session %s)]\r\n", s.name.c_str());
        return;
      case '?':
        help(ctx.out);
        break;
      default:
        if (pfx >= '0' && pfx <= '9') {
          int idx = pfx - '0';
          if (idx < (int)s.windows.size()) {
            s.current = idx;
            term::clear(ctx.out);
            status_bar(ctx.out, s);
          }
        }
        break;
    }
  }
}

TmuxSession& create_session(const String& name) {
  TmuxSession s;
  s.name = name.length() ? name : new_session_name();
  Window w;
  w.name = "bash";
  s.windows.push_back(w);
  g_sessions.push_back(s);
  return g_sessions.back();
}

}  // namespace

int cmd_tmux(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* sub = argc > 1 ? argv[1] : "";
  if (g_attached) {
    o.print("sessions should be nested with care: already inside tmux (Ctrl-b d detaches)\r\n");
    return 1;
  }
  const char* name = nullptr;
  for (int i = 1; i < argc; i++)
    if ((!strcmp(argv[i], "-s") || !strcmp(argv[i], "-t")) && i + 1 < argc) name = argv[++i];

  if (!strcmp(sub, "ls") || !strcmp(sub, "list-sessions")) {
    if (g_sessions.empty()) {
      o.print("no server running on /tmp (no sessions yet)\r\n");
      return 1;
    }
    for (auto& s : g_sessions)
      o.printf("%s: %u window%s\r\n", s.name.c_str(), (unsigned)s.windows.size(),
               s.windows.size() == 1 ? "" : "s");
    return 0;
  }
  if (!strcmp(sub, "kill-session")) {
    for (size_t i = 0; i < g_sessions.size(); i++)
      if (!name || g_sessions[i].name == name) {
        o.printf("killed session %s\r\n", g_sessions[i].name.c_str());
        g_sessions.erase(g_sessions.begin() + i);
        return 0;
      }
    o.print("tmux: no such session\r\n");
    return 1;
  }
  if (!strcmp(sub, "kill-server")) {
    g_sessions.clear();
    o.print("tmux server stopped\r\n");
    return 0;
  }
  if (!strcmp(sub, "attach") || !strcmp(sub, "attach-session") || !strcmp(sub, "a")) {
    TmuxSession* s = name ? find_session(name) : (g_sessions.empty() ? nullptr : &g_sessions[0]);
    if (!s) {
      o.print("tmux: no sessions to attach to (run tmux or tmux new)\r\n");
      return 1;
    }
    attach(ctx, *s);
    return 0;
  }
  if (!strcmp(sub, "help") || !strcmp(sub, "--help") || !strcmp(sub, "-h")) {
    o.print("usage: tmux [new [-s NAME] | ls | attach [-t NAME] | kill-session [-t NAME]]\r\n");
    help(o);
    return 0;
  }

  // Default and `tmux new`: create a session (optionally named) and attach.
  TmuxSession* s = nullptr;
  if (name) s = find_session(name);
  if (!s) s = &create_session(name ? name : "");
  attach(ctx, *s);
  return 0;
}
