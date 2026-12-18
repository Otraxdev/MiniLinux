#pragma once
// Network sockets for Python programs (port/modsocket.c calls the mlpy_host_sock_*
// functions in pysocket.cpp). The running job's published ports (docker -p) are applied
// when the program binds, and every socket it left open is closed when it ends.
#include <vector>

#include "pyrun.h"

namespace pysock {

void begin(const std::vector<pyrun::Port>& ports);  // before a program starts
void close_all();                                   // after it ends
int open_count();                                   // sockets the program has open

// All containers together (Python and WebAssembly) may have kBudget sockets open: the
// board has 16 and SSH needs some. reserve() before opening one; release() after closing.
constexpr int kBudget = 8;
bool reserve();
void release();

}  // namespace pysock
