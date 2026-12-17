#include "registry.h"

#include <string.h>

#include "../pkg/apt.h"

// basic.cpp
int cmd_help(Context&, int, char**);
int cmd_echo(Context&, int, char**);
int cmd_clear(Context&, int, char**);
int cmd_history(Context&, int, char**);
int cmd_exit(Context&, int, char**);
int cmd_true(Context&, int, char**);
int cmd_false(Context&, int, char**);
// system.cpp
int cmd_uname(Context&, int, char**);
int cmd_uptime(Context&, int, char**);
int cmd_free(Context&, int, char**);
int cmd_hostname(Context&, int, char**);
int cmd_whoami(Context&, int, char**);
int cmd_reboot(Context&, int, char**);
int cmd_shutdown(Context&, int, char**);
// net.cpp
int cmd_ifconfig(Context&, int, char**);
int cmd_wifi(Context&, int, char**);
// users.cpp
int cmd_passwd(Context&, int, char**);
// files.cpp
int cmd_ls(Context&, int, char**);
int cmd_cd(Context&, int, char**);
int cmd_pwd(Context&, int, char**);
int cmd_cat(Context&, int, char**);
int cmd_mkdir(Context&, int, char**);
int cmd_rmdir(Context&, int, char**);
int cmd_rm(Context&, int, char**);
int cmd_touch(Context&, int, char**);
int cmd_cp(Context&, int, char**);
int cmd_mv(Context&, int, char**);
int cmd_df(Context&, int, char**);
// pkg/apt.cpp
int cmd_apt(Context&, int, char**);
#ifdef MINILINUX_APT_TEST
int cmd_apttest(Context&, int, char**);  // pkg/apt_selftest.cpp
#endif
// neofetch.cpp
int cmd_neofetch(Context&, int, char**);

// Keep alphabetical: `help` prints in this order.
static const Command kCommands[] = {
#ifdef MINILINUX_APT_TEST
    {"apttest", "package security self-test (test build only)", cmd_apttest},
#endif
    {"apt", "install packages: nano, htop, fastfetch...", cmd_apt},
    {"apt-get", "same as apt", cmd_apt},
    {"cat", "print files", cmd_cat},
    {"cd", "change folder (cd, cd .., cd -, cd ~)", cmd_cd},
    {"clear", "clear the terminal screen", cmd_clear},
    {"cp", "copy files", cmd_cp},
    {"df", "show free space (-h)", cmd_df},
    {"echo", "print text (-n: no newline)", cmd_echo},
    {"exit", "log out of the shell", cmd_exit},
    {"false", "do nothing, unsuccessfully", cmd_false},
    {"free", "show memory usage", cmd_free},
    {"halt", "stop the board (deep sleep until RESET)", cmd_shutdown},
    {"help", "list available commands", cmd_help},
    {"history", "show command history", cmd_history},
    {"hostname", "show the system name", cmd_hostname},
    {"ifconfig", "show network interfaces", cmd_ifconfig},
    {"ls", "list files (-l long, -a hidden)", cmd_ls},
    {"mkdir", "make folders (-p: with parents)", cmd_mkdir},
    {"mv", "move or rename files and folders", cmd_mv},
    {"neofetch", "show system info with a logo", cmd_neofetch},
    {"passwd", "change the root password", cmd_passwd},
    {"poweroff", "stop the board (deep sleep until RESET)", cmd_shutdown},
    {"pwd", "print the current folder", cmd_pwd},
    {"reboot", "restart the board (reboot now)", cmd_reboot},
    {"rm", "remove files (-r folders, -f no errors)", cmd_rm},
    {"rmdir", "remove empty folders", cmd_rmdir},
    {"shutdown", "stop the board (-r reboots instead)", cmd_shutdown},
    {"touch", "create empty files", cmd_touch},
    {"true", "do nothing, successfully", cmd_true},
    {"uname", "print system information (-a -s -n -r -m)", cmd_uname},
    {"uptime", "show how long the system has been running", cmd_uptime},
    {"whoami", "print the current user", cmd_whoami},
    {"wifi", "Wi-Fi: status, scan, connect, forget, setup", cmd_wifi},
};

const Command* command_table(size_t* count) {
  *count = sizeof(kCommands) / sizeof(kCommands[0]);
  return kCommands;
}

const Command* find_command(const char* name) {
  for (const Command& c : kCommands) {
    if (strcmp(c.name, name) == 0) return &c;
  }
  return pkg::find_command(name);  // installed packages
}

int complete_command(const char* prefix, size_t len, const char** out, int max) {
  int n = 0;
  for (const Command& c : kCommands) {
    if (n < max && strncmp(c.name, prefix, len) == 0) out[n++] = c.name;
  }
  return n + pkg::complete(prefix, len, out + n, max - n);
}
