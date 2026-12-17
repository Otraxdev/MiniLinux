#include "session.h"

#include <string.h>

#include "../cmds/registry.h"
#include "../config.h"
#include "../hal/board.h"
#include "../pkg/apt.h"
#include "../pkg/online.h"
#include "../users/auth.h"
#include "../vfs/file_tty.h"
#include "../vfs/vfs.h"
#include "parser.h"

int cmd_passwd(Context& ctx, int argc, char** argv);  // cmds/users.cpp

Session::Session(Tty& tty) : tty_(tty), editor_(tty) {
  editor_.set_completer(complete_command);
}

void Session::start() {
  closed_ = false;
  exit_requested_ = false;
  last_status_ = 0;
  cwd_ = prev_cwd_ = vfs::is_dir(vfs::kHome) ? vfs::kHome : "/";
  tty_.printf("\r\n%s %s %s %s\r\n\r\n", MINILINUX_NAME, MINILINUX_VERSION, MINILINUX_HOSTNAME,
              hal::chip_model());
  print_motd();
  tty_.print("Type 'help' to see the available commands.\r\n\r\n");
  if (auth::initial_password().length()) {
    if (strcmp(tty_.kind(), "serial") == 0) {
      // Someone at the serial port has the board in hand: remind, don't force.
      // (This is also how a forgotten password gets reset.)
      tty_.print("\x1b[1;33mYou are still using the initial password. Change it with: passwd\x1b[0m\r\n\r\n");
    } else if (!force_new_password()) {
      closed_ = true;
      return;
    }
  }
  prompt();
}

// Over the network the first (random) password must be replaced before the
// shell opens. Returns false if the user gave up or disconnected.
bool Session::force_new_password() {
  tty_.print("\x1b[1;33mThis is the first login: choose your own root password now.\x1b[0m\r\n");
  Context ctx{tty_, tty_, *this};
  char name[] = "passwd";
  char* argv[] = {name, nullptr};
  for (int attempt = 0; attempt < 3; attempt++) {
    if (!tty_.connected()) return false;
    if (cmd_passwd(ctx, 1, argv) == 0) {
      tty_.print("\r\n");
      return true;
    }
  }
  tty_.print("The password was not changed. Logging out.\r\n");
  return false;
}

void Session::print_motd() {
  // /etc/motd is a normal file: users can change the welcome text.
  File f = vfs::open("/etc/motd", "r");
  if (!f) {
    tty_.print("Welcome to MiniLinux, a small Linux-like shell for ESP32/ESP8266.\r\n");
    return;
  }
  while (f.available()) {
    int c = f.read();
    if (c == '\n') tty_.write('\r');
    tty_.write((uint8_t)c);
  }
  f.close();
}

void Session::set_cwd(const String& path) {
  if (path == cwd_) return;
  prev_cwd_ = cwd_;
  cwd_ = path;
}

void Session::prompt() {
  // root@minilinux:~/projects#  (green user@host, blue path, ~ = /root)
  String shown = cwd_;
  String home = vfs::kHome;
  if (shown == home) shown = "~";
  else if (shown.startsWith(home + "/")) shown = "~" + shown.substring(home.length());
  snprintf(prompt_, sizeof(prompt_),
           "\x1b[1;32m" MINILINUX_USER "@" MINILINUX_HOSTNAME "\x1b[0m:\x1b[1;34m%s\x1b[0m# ",
           shown.c_str());
  editor_.begin(prompt_);
}

void Session::notify(const char* line) {
  if (closed_) {
    tty_.printf("%s\r\n", line);
    return;
  }
  tty_.printf("\r\x1b[K%s\r\n", line);  // wipe the prompt line, print, redraw it
  editor_.redraw();
}

void Session::poll() {
  if (closed_) return;
  switch (editor_.poll()) {
    case LineEditor::Event::Line: {
      char line[LineEditor::kMaxLine];
      strncpy(line, editor_.line(), sizeof(line));
      line[sizeof(line) - 1] = 0;
      run_line(line);
      if (exit_requested_) {
        tty_.print("logout\r\n");
        closed_ = true;
      } else {
        prompt();
      }
      break;
    }
    case LineEditor::Event::Interrupt:
      last_status_ = 130;
      prompt();
      break;
    case LineEditor::Event::Eof:
      tty_.print("logout\r\n");
      closed_ = true;
      break;
    case LineEditor::Event::None:
      break;
  }
}

void Session::run_line(char* line) {
  char* argv[kMaxArgs + 1];
  int argc = tokenize(line, argv, kMaxArgs);
  if (argc == -1) {
    tty_.printf("-%s: too many arguments (max %d)\r\n", MINILINUX_SHELL, kMaxArgs);
    last_status_ = 2;
    return;
  }
  if (argc == -2) {
    tty_.printf("-%s: syntax error: unterminated quote\r\n", MINILINUX_SHELL);
    last_status_ = 2;
    return;
  }
  if (argc == 0 || argv[0][0] == '#') return;

  // Pull out one `> file` or `>> file` redirection.
  const char* target = nullptr;
  bool append = false;
  int kept = 0;
  for (int i = 0; i < argc; i++) {
    if (argv[i] == kRedirectOut || argv[i] == kRedirectAppend) {
      if (i + 1 >= argc || argv[i + 1] == kRedirectOut || argv[i + 1] == kRedirectAppend) {
        tty_.printf("-%s: syntax error near unexpected token `%s'\r\n", MINILINUX_SHELL,
                    i + 1 >= argc ? "newline" : argv[i + 1]);
        last_status_ = 2;
        return;
      }
      if (target) {
        tty_.printf("-%s: only one redirection per command is supported\r\n", MINILINUX_SHELL);
        last_status_ = 2;
        return;
      }
      append = argv[i] == kRedirectAppend;
      target = argv[++i];
      continue;
    }
    argv[kept++] = argv[i];
  }
  argc = kept;
  argv[argc] = nullptr;
  if (argc == 0) {
    tty_.printf("-%s: syntax error: no command before the redirection\r\n", MINILINUX_SHELL);
    last_status_ = 2;
    return;
  }

  const Command* cmd = find_command(argv[0]);
  if (!cmd) {
    const pkg::Package* p = pkg::provider(argv[0]);
    String online_pkg;
    if (!p && pkg::valid_package_name(argv[0])) {
      pkg::Index idx;  // a Python package from the saved (signed) package list?
      if (pkg::online::load(idx, nullptr))
        for (auto& q : idx.packages)
          for (auto& c : q.commands)
            if (c.name == argv[0]) online_pkg = q.name;
    }
    if (p || online_pkg.length()) {
      tty_.printf("Command '%s' not found, but can be installed with:\r\n\r\napt install %s\r\n\r\n",
                  argv[0], p ? p->name : online_pkg.c_str());
    } else {
      tty_.printf("-%s: %s: command not found\r\n", MINILINUX_SHELL, argv[0]);
    }
    last_status_ = 127;
    return;
  }

  if (!target) {
    Context ctx{tty_, tty_, *this};
    last_status_ = cmd->fn(ctx, argc, argv);
    return;
  }

  String path = vfs::resolve(cwd_, target);
  const char* why = nullptr;
  if (vfs::is_virtual(path)) why = "Read-only file system";
  else if (vfs::is_dir(path)) why = "Is a directory";
  File f;
  if (!why) {
    f = vfs::open(path, append ? "a" : "w");
    if (!f) why = "No such file or directory";
  }
  if (why) {
    tty_.printf("-%s: %s: %s\r\n", MINILINUX_SHELL, target, why);
    last_status_ = 1;
    return;
  }
  FileTty file_out(f);
  Context ctx{file_out, tty_, *this};
  last_status_ = cmd->fn(ctx, argc, argv);
  f.close();
}
