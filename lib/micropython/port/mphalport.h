// MicroPython HAL for MiniLinux: terminal I/O and time go to port/mlpy_port.c.
#pragma once
#include <errno.h>
#include "shared/runtime/interrupt_char.h"

#define mp_hal_stdio_poll mlpy_stdio_poll
uintptr_t mlpy_stdio_poll(uintptr_t poll_flags);

// Run a POSIX call (used by the file layer); raise on -1.
#define MP_HAL_RETRY_SYSCALL(ret, syscall, raise) \
    { \
        ret = syscall; \
        if (ret == -1) { \
            int err = errno; \
            raise; \
        } \
    }
