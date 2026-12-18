#pragma once
// WebAssembly containers (WASI preview 1) on the board, with WAMR. Several run at once,
// each in a task of its own, beside the one Python container (pyrun.h). Each has its own
// terminal or log, sandbox, stop request and network sockets (docker -p).
#include <Arduino.h>

#include <vector>

#include "../../shell/context.h"
#include "pyrun.h"

namespace wasmrun {

// The most WebAssembly containers that run at once (memory decides first).
constexpr int kMaxRunning = 4;

// Runs job (job.wasm = the module's real path, job.args[0] = its name) on this terminal
// and waits for it: exit status, 130 after Ctrl-C, or -1 with *err when it could not start.
int run_attached(Context& ctx, const pyrun::Job& job, String* err);

// Starts job in the background, with no terminal (input is at its end). Output goes to
// job.log_path.
bool start_background(const pyrun::Job& job, String* err);

bool running(const String& owner);         // a container with this name runs
bool attached(const String& owner);        // ... on a terminal
uint32_t started_ms(const String& owner);  // millis() when it started
int running_count();
// Exit status of owner's last run since boot, or -1 if none.
int last_status(const String& owner);
// Asks owner's program to stop (like Ctrl-C) and waits up to timeout_ms.
bool stop(const String& owner, uint32_t timeout_ms);

}  // namespace wasmrun

// How much memory a WebAssembly program can get on this board now, in bytes
// (PSRAM if the board has it, else internal RAM minus what the board itself needs).
size_t wasm_memory_available();
bool wasm_board_has_psram();
