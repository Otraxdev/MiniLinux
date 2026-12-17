// MicroPython configuration for MiniLinux (the `python` package).
// MicroPython is the MIT-licensed Python 3 implementation from micropython.org;
// py/, extmod/, shared/, lib/ and genhdr/ in this folder are generated from it by
// scripts/gen_micropython.py. This file and port/ are ours.
//
// Keep this header free of ESP-IDF/Arduino includes: the generator preprocesses
// it with the bare compiler to collect qstrs. Board-specific code lives in
// src/pkg/packages/python.cpp, reached through port/mlpy.h.
#pragma once

#include <stdint.h>
#include <alloca.h>

// ---- Feature level, then our own choices ----
#define MICROPY_CONFIG_ROM_LEVEL (MICROPY_CONFIG_ROM_LEVEL_EXTRA_FEATURES)

#define MICROPY_ENABLE_COMPILER (1)
#define MICROPY_ENABLE_GC (1)
#define MICROPY_ENABLE_FINALISER (1)  // closes files the program forgot
#define MICROPY_GCREGS_SETJMP (1)     // portable register scan (RISC-V and Xtensa)
#define MICROPY_NLR_SETJMP (1)        // portable exceptions (RISC-V and Xtensa)
#define MICROPY_STACK_CHECK (1)
#define MICROPY_KBD_EXCEPTION (1)     // Ctrl-C raises KeyboardInterrupt
#define MICROPY_HELPER_REPL (1)
#define MICROPY_PYEXEC_ENABLE_EXIT_CODE_HANDLING (1)
#define MICROPY_REPL_AUTO_INDENT (1)
#define MICROPY_REPL_EMACS_KEYS (1)
#define MICROPY_READLINE_HISTORY_SIZE (16)
#define MICROPY_ENABLE_SOURCE_LINE (1)
#define MICROPY_ERROR_REPORTING (MICROPY_ERROR_REPORTING_DETAILED)
#define MICROPY_LONGINT_IMPL (MICROPY_LONGINT_IMPL_MPZ)       // big integers, like Python
#define MICROPY_FLOAT_IMPL (MICROPY_FLOAT_IMPL_DOUBLE)        // 0.1 + 0.2 as on a PC
#define MICROPY_USE_INTERNAL_PRINTF (0)                       // newlib's printf is linked anyway
#define MICROPY_USE_INTERNAL_ERRNO (0)                        // file errors come from newlib
#define MICROPY_ENABLE_EMERGENCY_EXCEPTION_BUF (1)
#define MICROPY_EMERGENCY_EXCEPTION_BUF_SIZE (256)
#define MICROPY_PERSISTENT_CODE_LOAD (0)
#define MICROPY_ENABLE_EXTERNAL_IMPORT (1)
#define MICROPY_MODULE_FROZEN (0)

// ---- Files: open(), import and os.* go through newlib's POSIX calls on LittleFS ----
#define MICROPY_VFS (1)
#define MICROPY_VFS_POSIX (1)
#define MICROPY_VFS_POSIX_WRITABLE (1)
#define MICROPY_READER_VFS (1)
#define MICROPY_PY_OS_STATVFS (0)
#define MICROPY_PY_OS_UNAME (1)
#define MICROPY_PY_OS_SEP (1)
#define MICROPY_PY_VFS (0)

// ---- Modules ----
#define MICROPY_PY_SYS_ARGV (1)
#define MICROPY_PY_SYS_PATH (1)
#define MICROPY_PY_SYS_EXIT (1)
#define MICROPY_PY_SYS_STDFILES (1)
#define MICROPY_PY_SYS_STDIO_BUFFER (0)  // the POSIX layer would bind these to the UART
#define MICROPY_PY_SYS_PLATFORM "minilinux"
#define MICROPY_PY_TIME (1)
#define MICROPY_PY_TIME_TIME_TIME_NS (1)
#define MICROPY_PY_TIME_GMTIME_LOCALTIME_MKTIME (1)
#define MICROPY_PY_TIME_INCLUDEFILE "port/modtime_port.h"
#define MICROPY_PY_RANDOM_SEED_INIT_FUNC (mlpy_random_seed())
#define MICROPY_PY_CMATH (1)
#define MICROPY_PY_BINASCII_CRC32 (0)
#define MICROPY_PY_MARSHAL (0)
#define MICROPY_PY_SELECT (0)
#define MICROPY_PY_ASYNCIO (0)
#define MICROPY_PY_UCTYPES (0)
#define MICROPY_PY_DEFLATE (0)
#define MICROPY_PY_HASHLIB (0)
#define MICROPY_PY_CRYPTOLIB (0)
#define MICROPY_PY_FRAMEBUF (0)
#define MICROPY_PY_MACHINE (0)
#define MICROPY_PY_NETWORK (0)
#define MICROPY_PY_SOCKET (0)
#define MICROPY_PY_SSL (0)
#define MICROPY_PY_BLUETOOTH (0)
#define MICROPY_PY_WEBSOCKET (0)
#define MICROPY_PY_WEBREPL (0)
#define MICROPY_PY_OS_DUPTERM (0)
#define MICROPY_PY_BUILTINS_HELP (1)
#define MICROPY_PY_BUILTINS_HELP_TEXT mlpy_help_text
#define MICROPY_PY_BUILTINS_HELP_MODULES (1)
#define MICROPY_PY_MICROPYTHON_MEM_INFO (1)

// exit() and quit(), as on a PC
#define MICROPY_PORT_EXTRA_BUILTINS \
    { MP_ROM_QSTR(MP_QSTR_exit), MP_ROM_PTR(&mlpy_exit_obj) }, \
    { MP_ROM_QSTR(MP_QSTR_quit), MP_ROM_PTR(&mlpy_exit_obj) },

// ---- Banner ----
#define MICROPY_HW_BOARD_NAME "MiniLinux"
#define MICROPY_HW_MCU_NAME MLPY_MCU_NAME
#if defined(__riscv)
#define MLPY_MCU_NAME "ESP32 (RISC-V)"
#else
#define MLPY_MCU_NAME "ESP32 (Xtensa)"
#endif

// ---- Keep the board alive while Python runs: Ctrl-C, Wi-Fi, SSH ----
// Every 64 jumps/calls the VM calls mlpy_poll(), which itself only does work
// every few milliseconds.
#define MICROPY_VM_HOOK_COUNT (64)
#define MICROPY_VM_HOOK_INIT static unsigned int vm_hook_divisor = MICROPY_VM_HOOK_COUNT;
#define MICROPY_VM_HOOK_POLL \
    if (--vm_hook_divisor == 0) { \
        vm_hook_divisor = MICROPY_VM_HOOK_COUNT; \
        mlpy_poll(); \
    }
#define MICROPY_VM_HOOK_LOOP MICROPY_VM_HOOK_POLL
#define MICROPY_VM_HOOK_RETURN MICROPY_VM_HOOK_POLL
#define MICROPY_EVENT_POLL_HOOK mlpy_poll();

// ---- Types ----
typedef intptr_t mp_int_t;
typedef uintptr_t mp_uint_t;
typedef long mp_off_t;
#define MP_SSIZE_MAX (0x7fffffff)
#define MP_STATE_PORT MP_STATE_VM

#define MICROPY_MPHALPORT_H "port/mphalport.h"
#define mp_hal_pin_obj_t  // no virtual pins

// Functions this header refers to (defined in port/mlpy_port.c).
void mlpy_poll(void);
uint32_t mlpy_random_seed(void);
extern const char mlpy_help_text[];
extern const struct _mp_obj_fun_builtin_var_t mlpy_exit_obj;
