#pragma once
// Running MicroPython for other programs (docker): attached to a terminal or in the
// background, optionally inside a sandbox where "/" is a folder of its own. One Python
// program at a time (the board has room for one interpreter). WebAssembly containers run
// beside it (wasm.h) and use the same Job description.
#include <Arduino.h>

#include <vector>

#include "../../shell/context.h"

namespace pyrun {

struct Mount {
  String source;  // folder in the real filesystem, e.g. /root/data
  String target;  // where Python sees it, e.g. /data (never "/")
};

// A published port (docker -p 8080:80): the program's port 80 is the board's 8080.
struct Port {
  uint16_t host;
  uint16_t container;
};

// Python sees `root` as "/" (and the mounts on top of it). root empty = the whole filesystem.
struct Sandbox {
  String root;
  std::vector<Mount> mounts;
};

struct Job {
  std::vector<String> args;  // empty = interactive prompt; else script path (in the sandbox) + its args
  String cwd = "/";          // Python's starting folder, as Python sees it
  Sandbox sandbox;
  String log_path;           // also write all output here (real path); empty = no log
  size_t max_heap = 64 * 1024;
  String owner;              // who runs it, for "busy" messages (container name)
  // WebAssembly (wasm.h) instead of Python: the module's real path, and the program's
  // variables (KEY=VALUE). args[0] is then the program name.
  String wasm;
  std::vector<String> env;
  std::vector<Port> ports;  // published ports (docker -p)
};

// The real path of p ("/app/x.py" as the program sees it) in sandbox box.
String sandbox_path(const Sandbox& box, const String& p);

// True while Python runs anywhere (an attached program or a background job).
bool busy();
// Who uses Python now: "" for the plain python command, else the job's owner.
const String& busy_owner();
// True while the running program has a terminal (run_attached), false in the background.
bool attached();

// Runs a job on the session's terminal and waits for it. Returns the exit status
// (130 after Ctrl-C), or -1 with *err when it could not start.
int run_attached(Context& ctx, const Job& job, String* err);

// Starts a job in the background, with no terminal (input reads as end of file).
bool start_background(const Job& job, String* err);
bool background_running();
const String& background_owner();
uint32_t background_started_ms();  // millis() when it started
// Exit status of the last background job that finished; -1 if none since boot.
int background_last_status();
const String& background_last_owner();
// Asks the background job to stop (like Ctrl-C) and waits up to timeout_ms.
// Returns true if it has stopped.
bool stop_background(uint32_t timeout_ms);

}  // namespace pyrun
