// python: MicroPython (micropython.org, MIT license) built into MiniLinux.
//   python                 interactive prompt (>>>)
//   python FILE [ARGS...]  run a script
//   python -c CODE         run one line of code
// The interpreter itself is lib/micropython; this file starts it in a FreeRTOS
// task of its own (16 KB stack: the shell's loop task is too small for the
// compiler) and gives it the terminal, the files and the clock.
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <sys/time.h>

#include "../../hal/board.h"
#include "../../shell/context.h"
#include "../../shell/session.h"
#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "genhdr/mpversion.h"
#include "port/mlpy.h"

namespace {

constexpr size_t kStack = 16 * 1024;
constexpr size_t kStackMargin = 2 * 1024;  // room below the VM's stack check
constexpr size_t kMaxHeap = 64 * 1024;
constexpr size_t kMinHeap = 16 * 1024;
constexpr size_t kKeepFree = 40 * 1024;  // left for Wi-Fi, SSH and the rest of the board

Context* g_ctx = nullptr;  // the session running Python (one at a time)
uint64_t g_pwm_pins = 0;   // pins with PWM attached; stopped when Python exits
constexpr int kPwmBits = 10;

struct Job {
  void* heap;
  size_t heap_size;
  int argc;
  char** argv;
  const char* cwd;
  int status;
  TaskHandle_t waiter;
};

void python_task(void* arg) {
  Job* job = static_cast<Job*>(arg);
  job->status = mlpy_run(job->heap, job->heap_size, kStack - kStackMargin, job->argc, job->argv,
                         job->cwd);
  xTaskNotifyGive(job->waiter);
  vTaskDelete(nullptr);
}

void usage(Context& ctx) {
  ctx.out.print(
      "usage: python [-c CODE | FILE [ARGS...]]\r\n"
      "  python            interactive prompt (Ctrl-D or exit() to leave)\r\n"
      "  python FILE       run a script\r\n"
      "  python -c CODE    run some code, e.g. python -c \"print(2**64)\"\r\n"
      "MicroPython " MICROPY_GIT_TAG ": the Python 3 language for microcontrollers.\r\n");
}

}  // namespace

// ---- Host functions called by the interpreter (port/mlpy.h) ----
extern "C" {

void mlpy_host_write(const char* s, size_t n) { g_ctx->out.write((const uint8_t*)s, n); }

int mlpy_host_read_char(void) {
  Tty& t = g_ctx->term;
  for (;;) {
    if (!t.connected()) return -1;
    if (t.available() > 0) return t.read();
    term::background();
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

int mlpy_host_poll_char(void) {
  Tty& t = g_ctx->term;
  return t.available() > 0 ? t.read() : -1;
}

int mlpy_host_gone(void) { return !g_ctx->term.connected(); }

void mlpy_host_service(void) { term::background(); }

uint64_t mlpy_host_ticks_us(void) { return (uint64_t)esp_timer_get_time(); }

void mlpy_host_delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1)); }

uint64_t mlpy_host_time_ns(void) {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return (uint64_t)tv.tv_sec * 1000000000ULL + (uint64_t)tv.tv_usec * 1000ULL;
}

uint32_t mlpy_host_random(void) { return esp_random(); }

void mlpy_host_path(const char* cwd, const char* in, char* out, size_t out_size) {
  String p = vfs::resolve(String(cwd), in);
  snprintf(out, out_size, "/littlefs%s", p == "/" ? "" : p.c_str());
}

const char* mlpy_host_pin_unavailable(int pin, int output) {
  return hal::gpio_unavailable(pin, output != 0);
}

void mlpy_host_pin_mode(int pin, int mode, int pull) {
  if (g_pwm_pins & (1ULL << pin)) mlpy_host_pwm_stop(pin);
  if (mode == 1) {
    pinMode(pin, OUTPUT);
  } else if (mode == 2) {
    pinMode(pin, OUTPUT_OPEN_DRAIN);
  } else {
    pinMode(pin, pull == 1 ? INPUT_PULLUP : pull == 2 ? INPUT_PULLDOWN : INPUT);
  }
}

void mlpy_host_pin_write(int pin, int value) { digitalWrite(pin, value ? HIGH : LOW); }

int mlpy_host_pin_read(int pin) { return digitalRead(pin) == HIGH ? 1 : 0; }

const char* mlpy_host_pwm_start(int pin, int freq) {
  if (freq < 1 || freq > 40000) return "PWM frequency must be 1..40000 Hz";
  bool ok = (g_pwm_pins & (1ULL << pin)) ? ledcChangeFrequency(pin, freq, kPwmBits) != 0
                                         : ledcAttach(pin, freq, kPwmBits);
  if (!ok) return "could not start PWM on that pin (all PWM channels busy?)";
  g_pwm_pins |= 1ULL << pin;
  return nullptr;
}

void mlpy_host_pwm_duty(int pin, int duty_u16) {
  ledcWrite(pin, (uint32_t)duty_u16 >> (16 - kPwmBits));
}

void mlpy_host_pwm_stop(int pin) {
  if (!(g_pwm_pins & (1ULL << pin))) return;
  ledcDetach(pin);
  g_pwm_pins &= ~(1ULL << pin);
}

const char* mlpy_host_adc_unavailable(int pin) {
  return hal::gpio_has_adc(pin) ? nullptr : "that pin has no ADC (analog input)";
}

int mlpy_host_adc_read(int pin) { return analogRead(pin); }

int mlpy_host_adc_read_mv(int pin) { return analogReadMilliVolts(pin); }

const char* mlpy_host_led(int r, int g, int b) {
  int pin = hal::rgb_led_pin();
  if (pin < 0) return "this board has no built-in RGB LED that MiniLinux knows; use Pin()";
  rgbLedWrite(pin, r, g, b);
  return nullptr;
}

void mlpy_host_reset(void) {
  g_ctx->out.print("Rebooting...\r\n");
  delay(200);
  hal::restart();
}

uint32_t mlpy_host_cpu_hz(void) { return getCpuFrequencyMhz() * 1000000UL; }

void mlpy_host_unique_id(uint8_t id[6]) { esp_efuse_mac_get_default(id); }

}  // extern "C"

int cmd_python(Context& ctx, int argc, char** argv) {
  int first = 1;
  if (argc > 1) {
    const char* a = argv[1];
    if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
      usage(ctx);
      return 0;
    }
    if (!strcmp(a, "-V") || !strcmp(a, "--version")) {
      ctx.out.print("MicroPython " MICROPY_GIT_TAG " (Python 3 language)\r\n");
      return 0;
    }
    if (!strcmp(a, "-c") && argc < 3) {
      ctx.out.print("python: -c needs some code, e.g. python -c \"print(1+1)\"\r\n");
      return 2;
    }
    if (a[0] == '-' && strcmp(a, "-c") != 0) {
      ctx.out.printf("python: unknown option %s (try python --help)\r\n", a);
      return 2;
    }
    if (strcmp(a, "-c") != 0) {
      String path = vfs::resolve(ctx.session.cwd(), a);
      if (!vfs::exists(path) || vfs::is_dir(path)) {
        ctx.out.printf("python: can't open file '%s': %s\r\n", a,
                       vfs::is_dir(path) ? "Is a directory" : "No such file or directory");
        return 2;
      }
    }
  }
  if (g_ctx) {
    ctx.out.print("python: already running in another session\r\n");
    return 1;
  }

  size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  size_t want = largest > kStack + kKeepFree + kMinHeap ? largest - kStack - kKeepFree : 0;
  if (want > kMaxHeap) want = kMaxHeap;
  void* heap = want >= kMinHeap ? malloc(want) : nullptr;
  if (!heap) {
    ctx.out.print("python: not enough free memory to start (close other programs?)\r\n");
    return 1;
  }

  Job job{heap, want, argc - first, argv + first, ctx.session.cwd().c_str(), 1,
          xTaskGetCurrentTaskHandle()};
  g_ctx = &ctx;
  TaskHandle_t task = nullptr;
  if (xTaskCreatePinnedToCore(python_task, "python", kStack, &job, uxTaskPriorityGet(nullptr),
                              &task, xPortGetCoreID()) != pdPASS) {
    g_ctx = nullptr;
    free(heap);
    ctx.out.print("python: not enough free memory to start\r\n");
    return 1;
  }
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);  // the shell waits; Python keeps Wi-Fi/SSH going
  // Pins keep their level after Python exits (a script can leave an LED on),
  // but PWM channels are a shared resource: free them.
  for (int pin = 0; pin < 64; pin++) mlpy_host_pwm_stop(pin);
  g_ctx = nullptr;
  free(heap);
  return job.status;
}
