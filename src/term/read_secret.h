#pragma once
#include <stddef.h>
#include "tty.h"

// Reads a line without echoing it (for passwords). Blocks until Enter.
// Returns false on Ctrl-C, Ctrl-D or if the connection drops.
bool read_secret(Tty& tty, char* out, size_t size);
