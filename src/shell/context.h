#pragma once
#include "../term/tty.h"

class Session;

// Everything a command may touch.
//   out      where output goes (the terminal, or a file with > / >>)
//   term     the terminal itself, for reading keys and passwords
//   session  current folder, history, exit
struct Context {
  Tty& out;
  Tty& term;
  Session& session;
};

using CommandFn = int (*)(Context& ctx, int argc, char** argv);

struct Command {
  const char* name;
  const char* summary;
  CommandFn fn;
};
