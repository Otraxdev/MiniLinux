// The two-way interface between MicroPython (C) and MiniLinux (C++).
//   mlpy_run      called by the `python` command, in a task of its own
//   mlpy_host_*   implemented by MiniLinux in src/pkg/packages/python.cpp
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Runs the REPL (argc == 0), `-c CODE` or a script (argv[0] = path, rest = its
// arguments) on the given GC heap. Returns the exit status, like a shell would.
// stack_limit = bytes of the calling task's stack Python may use. cwd is the
// session's folder; Python's os.chdir() does not change the shell's.
int mlpy_run(void* heap, size_t heap_size, size_t stack_limit, int argc, char** argv, const char* cwd);

void mlpy_host_write(const char* s, size_t n);
int mlpy_host_read_char(void);   // waits for one byte; -1 when the user disconnected
int mlpy_host_poll_char(void);   // one byte if there is one, else -1
int mlpy_host_gone(void);        // the user disconnected
void mlpy_host_service(void);    // keeps Wi-Fi and SSH alive, lets other tasks run
uint64_t mlpy_host_ticks_us(void);
void mlpy_host_delay_ms(uint32_t ms);
uint64_t mlpy_host_time_ns(void);  // wall clock since 1970; 0 if the clock isn't set
uint32_t mlpy_host_random(void);
// Path as Python sees it ("/root/x.py", "x.py", "../y") -> path for newlib
// ("/littlefs/root/x.py"), relative to Python's current folder `cwd`.
void mlpy_host_path(const char* cwd, const char* in, char* out, size_t out_size);

// machine module (port/modmachine.c). Functions returning const char* return
// nullptr on success, else a message for ValueError.
const char* mlpy_host_pin_unavailable(int pin, int output);
void mlpy_host_pin_mode(int pin, int mode, int pull);  // mode 0 in, 1 out, 2 open drain; pull 1 up, 2 down
void mlpy_host_pin_write(int pin, int value);
int mlpy_host_pin_read(int pin);
const char* mlpy_host_pwm_start(int pin, int freq);  // also changes the frequency
void mlpy_host_pwm_duty(int pin, int duty_u16);
void mlpy_host_pwm_stop(int pin);
const char* mlpy_host_adc_unavailable(int pin);
int mlpy_host_adc_read(int pin);     // 0..4095
int mlpy_host_adc_read_mv(int pin);
const char* mlpy_host_led(int r, int g, int b);
void mlpy_host_reset(void);
uint32_t mlpy_host_cpu_hz(void);
void mlpy_host_unique_id(uint8_t id[6]);

#ifdef __cplusplus
}
#endif
