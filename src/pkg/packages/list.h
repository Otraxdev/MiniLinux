#pragma once
// Command functions of every package (one .cpp each in this folder).
#include "../../shell/context.h"

int cmd_nano(Context&, int, char**);
int cmd_htop(Context&, int, char**);
int cmd_fastfetch(Context&, int, char**);
int cmd_tree(Context&, int, char**);
int cmd_ping(Context&, int, char**);
int cmd_curl(Context&, int, char**);
int cmd_wget(Context&, int, char**);
int cmd_cowsay(Context&, int, char**);
int cmd_sl(Context&, int, char**);
int cmd_cmatrix(Context&, int, char**);
int cmd_snake(Context&, int, char**);
int cmd_nmap(Context&, int, char**);
int cmd_arp(Context&, int, char**);
int cmd_netstat(Context&, int, char**);
int cmd_lynx(Context&, int, char**);
int cmd_python(Context&, int, char**);
int cmd_httpd(Context&, int, char**);
int cmd_netwatch(Context&, int, char**);
int cmd_vim(Context&, int, char**);  // vim and vim-colors
int cmd_docker(Context&, int, char**);
void docker_boot();  // at startup: restart containers made with --restart always
