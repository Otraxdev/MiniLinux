#pragma once
// WebAssembly programs (WASI preview 1) on the board, with WAMR. Used by docker through
// pyrun.h: the program's files, terminal, log and stop request are the same as Python's.
#include <Arduino.h>

#include <vector>

// Runs the module at `path` (real path) in the current task. argv[0] is the program name.
// Returns its exit status, 130 when stopped, 125 when it could not start (the reason is
// printed to its output).
int wasm_run_job(const String& path, int argc, char** argv, const std::vector<String>& env);

// How much memory a WebAssembly program can get on this board now, in bytes
// (PSRAM if the board has it, else internal RAM minus what the board itself needs).
size_t wasm_memory_available();
bool wasm_board_has_psram();
