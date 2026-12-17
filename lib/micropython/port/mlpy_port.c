// MicroPython port for MiniLinux: HAL, REPL/script runner, path wrappers.
// Talks to the board only through the mlpy_host_* functions (port/mlpy.h).
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>

#include "py/builtin.h"
#include "py/compile.h"
#include "py/gc.h"
#include "py/lexer.h"
#include "py/mperrno.h"
#include "py/mphal.h"
#include "py/runtime.h"
#include "py/stackctrl.h"
#include "py/stream.h"
#include "extmod/vfs.h"
#include "extmod/vfs_posix.h"
#include "shared/readline/readline.h"
#include "shared/runtime/gchelper.h"
#include "shared/runtime/pyexec.h"
#include "port/mlpy.h"

// ---------------------------------------------------------------------------
// Terminal input. Bytes typed while a program runs are read early (to catch
// Ctrl-C), so they wait here until input() or the REPL asks for them.

static uint8_t in_buf[64];
static uint8_t in_head, in_tail;  // indexes into in_buf
static uint32_t last_poll_ms, last_yield_ms;

static int in_count(void) {
    return (uint8_t)(in_head - in_tail) % sizeof(in_buf);
}

static void in_put(int c) {
    uint8_t next = (in_head + 1) % sizeof(in_buf);
    if (next != in_tail) {  // full: drop the byte
        in_buf[in_head] = (uint8_t)c;
        in_head = next;
    }
}

static void poll_now(void) {
    int c;
    while ((c = mlpy_host_poll_char()) >= 0) {
        if (c == mp_interrupt_char) {
            mp_sched_keyboard_interrupt();
        } else {
            in_put(c);
        }
    }
    if (mlpy_host_gone()) {
        mp_sched_keyboard_interrupt();  // stop the program when the user is gone
    }
    mlpy_host_service();
}

// Called by the VM every 64 jumps (MICROPY_VM_HOOK_POLL).
void mlpy_poll(void) {
    uint32_t now = (uint32_t)(mlpy_host_ticks_us() / 1000);
    if (now - last_poll_ms < 10) {
        return;
    }
    last_poll_ms = now;
    poll_now();
    if (now - last_yield_ms >= 100) {  // let the idle task (watchdog) run
        last_yield_ms = now;
        mlpy_host_delay_ms(1);
    }
}

int mp_hal_stdin_rx_chr(void) {
    if (in_count() > 0) {
        int c = in_buf[in_tail];
        in_tail = (in_tail + 1) % sizeof(in_buf);
        return c;
    }
    int c = mlpy_host_read_char();
    return c < 0 ? CHAR_CTRL_D : c;  // disconnected: behave like end of input
}

uintptr_t mlpy_stdio_poll(uintptr_t poll_flags) {
    uintptr_t ret = 0;
    if (poll_flags & MP_STREAM_POLL_RD) {
        if (in_count() == 0) {
            int c = mlpy_host_poll_char();
            if (c >= 0) {
                in_put(c);
            }
        }
        if (in_count() > 0) {
            ret |= MP_STREAM_POLL_RD;
        }
    }
    if (poll_flags & MP_STREAM_POLL_WR) {
        ret |= MP_STREAM_POLL_WR;
    }
    return ret;
}

mp_uint_t mp_hal_stdout_tx_strn(const char *str, size_t len) {
    mlpy_host_write(str, len);
    return len;
}

// ---------------------------------------------------------------------------
// Time

mp_uint_t mp_hal_ticks_ms(void) {
    return (mp_uint_t)(mlpy_host_ticks_us() / 1000);
}

mp_uint_t mp_hal_ticks_us(void) {
    return (mp_uint_t)mlpy_host_ticks_us();
}

mp_uint_t mp_hal_ticks_cpu(void) {
    return (mp_uint_t)mlpy_host_ticks_us();
}

uint64_t mp_hal_time_ns(void) {
    return mlpy_host_time_ns();
}

void mp_hal_delay_ms(mp_uint_t ms) {
    uint64_t end = mlpy_host_ticks_us() + (uint64_t)ms * 1000;
    for (;;) {
        poll_now();
        mp_handle_pending(true);  // Ctrl-C ends time.sleep()
        uint64_t now = mlpy_host_ticks_us();
        if (now >= end) {
            break;
        }
        uint64_t left_ms = (end - now) / 1000;
        mlpy_host_delay_ms(left_ms > 10 ? 10 : (left_ms ? left_ms : 1));
    }
}

void mp_hal_delay_us(mp_uint_t us) {
    if (us >= 1000) {
        mp_hal_delay_ms(us / 1000);
        us %= 1000;
    }
    uint64_t end = mlpy_host_ticks_us() + us;
    while (mlpy_host_ticks_us() < end) {
    }
}

uint32_t mlpy_random_seed(void) {
    return mlpy_host_random();
}

// ---------------------------------------------------------------------------
// Files: Python's own current folder, and the POSIX wrappers (port/posix_wrap.h).

static char py_cwd[256] = "/";

static void map_path(const char *in, char *out, size_t n) {
    mlpy_host_path(py_cwd, in, out, n);
}

int mlpy_open(const char *path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    int mode = va_arg(ap, int);
    va_end(ap);
    char p[300];
    map_path(path, p, sizeof(p));
    return open(p, flags, mode);
}

int mlpy_stat(const char *path, struct stat *st) {
    char p[300];
    map_path(path, p, sizeof(p));
    if (strcmp(p, "/littlefs") == 0 || strcmp(p, "/littlefs/") == 0) {
        memset(st, 0, sizeof(*st));  // LittleFS can't stat its own root
        st->st_mode = S_IFDIR | 0755;
        return 0;
    }
    return stat(p, st);
}

int mlpy_mkdir(const char *path, mode_t mode) {
    char p[300];
    map_path(path, p, sizeof(p));
    return mkdir(p, mode);
}

int mlpy_rmdir(const char *path) {
    char p[300];
    map_path(path, p, sizeof(p));
    return rmdir(p);
}

int mlpy_unlink(const char *path) {
    char p[300];
    map_path(path, p, sizeof(p));
    return unlink(p);
}

int mlpy_rename(const char *from, const char *to) {
    char a[300], b[300];
    map_path(from, a, sizeof(a));
    map_path(to, b, sizeof(b));
    return rename(a, b);
}

DIR *mlpy_opendir(const char *path) {
    char p[300];
    map_path(path, p, sizeof(p));
    return opendir(p);
}

int mlpy_chdir(const char *path) {
    char p[300];
    map_path(path, p, sizeof(p));
    struct stat st;
    if (strcmp(p, "/littlefs") != 0 && (stat(p, &st) != 0 || !S_ISDIR(st.st_mode))) {
        errno = ENOENT;
        return -1;
    }
    const char *rel = p + strlen("/littlefs");
    snprintf(py_cwd, sizeof(py_cwd), "%s", *rel ? rel : "/");
    return 0;
}

char *mlpy_getcwd(char *buf, size_t size) {
    snprintf(buf, size, "%s", py_cwd);
    return buf;
}

// ---------------------------------------------------------------------------
// exit() / quit() and help()

static mp_obj_t mlpy_exit(size_t n_args, const mp_obj_t *args) {
    mp_raise_type_arg(&mp_type_SystemExit, n_args ? args[0] : mp_const_none);
}
MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mlpy_exit_obj, 0, 1, mlpy_exit);

const char mlpy_help_text[] =
    "MicroPython on MiniLinux: Python 3 for microcontrollers.\n"
    "\n"
    "Try:  print('hello')   2**100   [x*x for x in range(10)]\n"
    "      import math, random, json, re, time, os\n"
    "      help('modules')  lists every module; help(obj) shows what obj has.\n"
    "\n"
    "Files: open('notes.txt', 'w').write('hi'), os.listdir(), import mymodule\n"
    "       (mymodule.py from the current folder or /lib).\n"
    "Run a script from the shell with: python script.py\n"
    "\n"
    "Keys: Tab completes, Up/Down = history, Ctrl-C stops a program,\n"
    "      Ctrl-E paste mode, Ctrl-D or exit() leaves Python.\n"
    "\n"
    "Not a PC Python: no pip, numpy or requests, and about 64 KB of memory.\n";

// ---------------------------------------------------------------------------
// GC and fatal errors

void gc_collect(void) {
    gc_collect_start();
    gc_helper_collect_regs_and_stack();
    gc_collect_end();
}

void nlr_jump_fail(void *val) {
    (void)val;
    static const char msg[] = "python: fatal error (uncaught exception outside the VM)\r\n";
    mlpy_host_write(msg, sizeof(msg) - 1);
    for (;;) {
        mlpy_host_delay_ms(1000);
    }
}

// ---------------------------------------------------------------------------
// Runner

static int exit_status(int ret) {
    // pyexec: bit 0x100 = SystemExit, low byte = its code (or 1/130 for errors)
    if (ret & PYEXEC_FORCED_EXIT) {
        return ret & 0xff;
    }
    return ret;
}

int mlpy_run(void *heap, size_t heap_size, size_t stack_limit, int argc, char **argv, const char *cwd) {
    int status = 0;
    volatile int stack_top;
    mp_stack_set_top((void *)&stack_top);
    mp_stack_set_limit(stack_limit);
    gc_init(heap, (char *)heap + heap_size);
    mp_init();
    readline_init0();
    in_head = in_tail = 0;
    snprintf(py_cwd, sizeof(py_cwd), "%s", cwd);

    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        // The whole MiniLinux filesystem is "/", and Python starts in the shell's folder.
        mp_obj_t vfs = MP_OBJ_TYPE_GET_SLOT(&mp_type_vfs_posix, make_new)(&mp_type_vfs_posix, 0, 0, NULL);
        mp_obj_t mount_args[2] = { vfs, MP_OBJ_NEW_QSTR(MP_QSTR__slash_) };
        mp_vfs_mount(2, mount_args, (mp_map_t *)&mp_const_empty_map);
        mp_vfs_chdir(mp_obj_new_str(cwd, strlen(cwd)));
        // A plain string: the qstr generator names "/lib" _slash_lib and stores that text.
        mp_obj_list_append(mp_sys_path, mp_obj_new_str("/lib", 4));
        nlr_pop();
    } else {
        mp_obj_print_exception(&mp_plat_print, MP_OBJ_FROM_PTR(nlr.ret_val));
    }

    if (argc == 0) {
        for (;;) {
            int ret = pyexec_friendly_repl();
            if (ret & PYEXEC_FORCED_EXIT) {
                break;  // Ctrl-D, exit(), or the user disconnected
            }
        }
    } else if (strcmp(argv[0], "-c") == 0) {
        mp_obj_list_append(mp_sys_argv, MP_OBJ_NEW_QSTR(MP_QSTR__hyphen_c));
        for (int i = 2; i < argc; i++) {
            mp_obj_list_append(mp_sys_argv, mp_obj_new_str(argv[i], strlen(argv[i])));
        }
        vstr_t code;
        const char *src = argc > 1 ? argv[1] : "";
        vstr_init(&code, strlen(src) + 1);
        vstr_add_str(&code, src);
        status = exit_status(pyexec_vstr(&code, true));
        vstr_clear(&code);
    } else {
        for (int i = 0; i < argc; i++) {
            mp_obj_list_append(mp_sys_argv, mp_obj_new_str(argv[i], strlen(argv[i])));
        }
        // sys.path[0] = the script's folder, as in CPython
        const char *slash = strrchr(argv[0], '/');
        mp_obj_t dir = slash ? mp_obj_new_str(argv[0], slash == argv[0] ? 1 : slash - argv[0])
                             : MP_OBJ_NEW_QSTR(MP_QSTR_);
        mp_obj_list_store(mp_sys_path, MP_OBJ_NEW_SMALL_INT(0), dir);
        status = exit_status(pyexec_file(argv[0]));
    }

    gc_sweep_all();  // runs finalisers: closes files left open
    mp_deinit();
    return status;
}
