// python: MicroPython (micropython.org, MIT license) built into MiniLinux.
//   python                 interactive prompt (>>>)
//   python FILE [ARGS...]  run a script
//   python -c CODE         run one line of code
// The interpreter itself is lib/micropython; this file starts it in a FreeRTOS
// task of its own (16 KB stack: the shell's loop task is too small for the
// compiler) and gives it the terminal, the files and the clock.
// It also runs Python for docker (pyrun.h): in the background with a log file
// instead of a terminal, and in a sandbox whose "/" is a folder of its own.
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
#include "pyrun.h"
#include "pysocket.h"
#include "wasm.h"

namespace {

constexpr size_t kStack = 16 * 1024;
constexpr size_t kStackMargin = 2 * 1024;  // room below the VM's stack check
constexpr size_t kMaxHeap = 64 * 1024;
constexpr size_t kMinHeap = 16 * 1024;
constexpr size_t kKeepFree = 40 * 1024;  // left for Wi-Fi, SSH and the rest of the board

constexpr size_t kMaxLog = 16 * 1024;  // a container log is rotated to <log>.old past this
constexpr uint32_t kLogFlushMs = 1000;

// One interpreter, so one user at a time. Set by the shell's task before Python
// starts, cleared when it ends (by the background task for background jobs).
volatile bool g_busy = false;
String g_owner;  // meaningful while g_busy
Context* g_ctx = nullptr;  // the session Python talks to; nullptr in the background
uint64_t g_pwm_pins = 0;   // pins with PWM attached; stopped when Python exits
constexpr int kPwmBits = 10;

// Sandbox of the running job (pyrun.h); empty root = the whole filesystem.
pyrun::Sandbox g_sandbox;
File g_log;
String g_log_path;
size_t g_log_size = 0;
uint32_t g_log_flushed_ms = 0;
volatile bool g_stop = false;  // docker stop: ends the program like Ctrl-C

// Background job: owns its arguments until it ends.
struct Background {
  std::vector<String> args;
  std::vector<char*> argv;
  String cwd;
  void* heap = nullptr;
  size_t heap_size = 0;
  String owner;
  uint32_t started_ms = 0;
};
Background g_bg;
volatile bool g_bg_running = false;
int g_bg_last_status = -1;
String g_bg_last_owner;

// WebAssembly job (wasm.cpp): set by the shell's task before the engine task starts.
String g_wasm;
std::vector<String> g_wasm_env;
constexpr size_t kWasmStack = 20 * 1024;  // the interpreter's own frames live in its heap

int run_engine(void* heap, size_t heap_size, int argc, char** argv, const char* cwd) {
  if (g_wasm.length()) return wasm_run_job(g_wasm, argc, argv, g_wasm_env);
  return mlpy_run(heap, heap_size, kStack - kStackMargin, argc, argv, cwd);
}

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
  job->status = run_engine(job->heap, job->heap_size, job->argc, job->argv, job->cwd);
  xTaskNotifyGive(job->waiter);
  vTaskDelete(nullptr);
}

// Biggest Python heap we can take now (up to max) while leaving room for the rest
// of the board. nullptr if there isn't enough.
void* alloc_heap(size_t max, size_t* got) {
  size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  size_t want = largest > kStack + kKeepFree + kMinHeap ? largest - kStack - kKeepFree : 0;
  if (want > max) want = max;
  void* heap = want >= kMinHeap ? malloc(want) : nullptr;
  *got = heap ? want : 0;
  return heap;
}

void stop_all_pwm() {
  for (int pin = 0; pin < 64; pin++) mlpy_host_pwm_stop(pin);
}

void open_log(const String& path) {
  g_log_path = path;
  g_log_size = 0;
  if (!path.length()) return;
  g_log = vfs::open(path, "a");
  if (g_log) g_log_size = g_log.size();
  g_log_flushed_ms = millis();
}

void close_log() {
  if (g_log) g_log.close();
  g_log_path = "";
}

void log_write(const char* s, size_t n) {
  if (!g_log) return;
  if (g_log_size + n > kMaxLog) {  // keep the newest output: rotate to <log>.old
    g_log.close();
    const char* err = nullptr;
    String old = g_log_path + ".old";
    vfs::remove_file(old, &err);
    vfs::rename(g_log_path, old, &err);
    g_log = vfs::open(g_log_path, "w");
    g_log_size = 0;
    if (!g_log) return;
  }
  g_log_size += g_log.write((const uint8_t*)s, n);
}

// Python sees a sandboxed path p ("/app/x.py"); this is the real path.
String real_path(const String& p) {
  if (!g_sandbox.root.length()) return p;
  for (auto& m : g_sandbox.mounts) {
    const String& t = m.target;
    if (p == t || (p.startsWith(t) && p.charAt(t.length()) == '/')) {
      String rest = p.substring(t.length());
      if (m.source == "/") return rest.length() ? rest : String("/");
      return m.source + rest;
    }
  }
  return p == "/" ? g_sandbox.root : g_sandbox.root + p;
}

void begin_job(const pyrun::Job& job, Context* ctx) {
  g_busy = true;
  g_owner = job.owner;
  g_ctx = ctx;
  g_stop = false;
  g_sandbox = job.sandbox;
  g_wasm = job.wasm;
  g_wasm_env = job.env;
  pysock::begin(job.ports);
  open_log(job.log_path);
}

void end_job() {
  // Pins keep their level after Python exits (a script can leave an LED on),
  // but PWM channels are a shared resource: free them.
  stop_all_pwm();
  pysock::close_all();  // a server's port is free again at once
  close_log();
  g_sandbox = pyrun::Sandbox();
  g_ctx = nullptr;
  g_busy = false;  // g_owner is left alone: only the shell's task writes it
}

void background_task(void*) {
  int status = run_engine(g_bg.heap, g_bg.heap_size, (int)g_bg.args.size(), g_bg.argv.data(),
                          g_bg.cwd.c_str());
  if (g_stop) status = 137;  // stopped by docker stop, as Docker reports a killed container
  free(g_bg.heap);
  g_bg.heap = nullptr;
  g_bg_last_status = status;
  g_bg_last_owner = g_bg.owner;
  end_job();
  g_bg_running = false;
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

void mlpy_host_write(const char* s, size_t n) {
  if (g_ctx) g_ctx->out.write((const uint8_t*)s, n);
  log_write(s, n);
}

int mlpy_host_read_char(void) {
  if (!g_ctx) return -1;  // background: no terminal, input is at its end
  Tty& t = g_ctx->term;
  for (;;) {
    if (!t.connected()) return -1;
    if (t.available() > 0) return t.read();
    term::background();
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

int mlpy_host_poll_char(void) {
  if (!g_ctx) return -1;
  Tty& t = g_ctx->term;
  return t.available() > 0 ? t.read() : -1;
}

int mlpy_host_gone(void) { return g_stop || (g_ctx && !g_ctx->term.connected()); }

void mlpy_host_service(void) {
  if (g_log && millis() - g_log_flushed_ms >= kLogFlushMs) {  // so docker logs sees new lines
    g_log.flush();
    g_log_flushed_ms = millis();
  }
  if (g_ctx) {
    term::background();  // the shell's task is waiting for us: keep Wi-Fi and SSH alive
  } else {
    vTaskDelay(1);  // background: the shell runs at the same time; share the CPU
  }
}

uint64_t mlpy_host_ticks_us(void) { return (uint64_t)esp_timer_get_time(); }

void mlpy_host_delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1)); }

uint64_t mlpy_host_time_ns(void) {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return (uint64_t)tv.tv_sec * 1000000000ULL + (uint64_t)tv.tv_usec * 1000ULL;
}

uint32_t mlpy_host_random(void) { return esp_random(); }

void mlpy_host_path(const char* cwd, const char* in, char* out, size_t out_size) {
  String p = real_path(vfs::resolve(String(cwd), in));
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
  mlpy_host_write("Rebooting...\r\n", 14);
  if (g_log) g_log.close();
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
  pyrun::Job job;
  for (int i = first; i < argc; i++) job.args.push_back(argv[i]);
  job.cwd = ctx.session.cwd();
  String err;
  int status = pyrun::run_attached(ctx, job, &err);
  if (status < 0) {
    ctx.out.printf("python: %s\r\n", err.c_str());
    return 1;
  }
  return status;
}

// ---------------------------------------------------------------- pyrun.h
namespace pyrun {

bool busy() { return g_busy; }
const String& busy_owner() { return g_owner; }
bool attached() { return g_ctx != nullptr; }

static bool check_free(String* err) {
  if (!g_busy) return true;
  if (g_bg_running && g_bg.owner.length())
    *err = "busy: container '" + g_bg.owner + "' is running Python in the background (docker stop " +
           g_bg.owner + ")";
  else
    *err = "already running in another session";
  return false;
}

int run_attached(Context& ctx, const Job& job, String* err) {
  if (!check_free(err)) return -1;
  size_t heap_size = 0;
  void* heap = job.wasm.length() ? nullptr : alloc_heap(job.max_heap, &heap_size);
  if (!heap && !job.wasm.length()) {
    *err = "not enough free memory to start (close other programs?)";
    return -1;
  }
  std::vector<char*> argv;
  for (auto& a : job.args) argv.push_back((char*)a.c_str());
  argv.push_back(nullptr);

  ::Job run{heap, heap_size, (int)job.args.size(), argv.data(), job.cwd.c_str(), 1,
            xTaskGetCurrentTaskHandle()};
  begin_job(job, &ctx);
  TaskHandle_t task = nullptr;
  if (xTaskCreatePinnedToCore(python_task, job.wasm.length() ? "wasm" : "python",
                              job.wasm.length() ? kWasmStack : kStack, &run, uxTaskPriorityGet(nullptr),
                              &task, xPortGetCoreID()) != pdPASS) {
    end_job();
    free(heap);
    *err = "not enough free memory to start";
    return -1;
  }
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);  // the shell waits; Python keeps Wi-Fi/SSH going
  end_job();
  free(heap);
  return run.status;
}

bool start_background(const Job& job, String* err) {
  if (!check_free(err)) return false;
  if (job.args.empty()) {
    *err = "a background job needs a script (there is no terminal for the >>> prompt)";
    return false;
  }
  g_bg = Background();
  if (!job.wasm.length()) g_bg.heap = alloc_heap(job.max_heap, &g_bg.heap_size);
  if (!g_bg.heap && !job.wasm.length()) {
    *err = "not enough free memory to start (close other programs?)";
    return false;
  }
  g_bg.args = job.args;
  for (auto& a : g_bg.args) g_bg.argv.push_back((char*)a.c_str());
  g_bg.argv.push_back(nullptr);
  g_bg.cwd = job.cwd;
  g_bg.owner = job.owner;
  g_bg.started_ms = millis();
  begin_job(job, nullptr);
  g_bg_running = true;
  // Same priority as the shell: the two share the CPU.
  if (xTaskCreatePinnedToCore(background_task, "docker", job.wasm.length() ? kWasmStack : kStack, nullptr,
                              uxTaskPriorityGet(nullptr),
                              nullptr, xPortGetCoreID()) != pdPASS) {
    g_bg_running = false;
    end_job();
    free(g_bg.heap);
    g_bg.heap = nullptr;
    *err = "not enough free memory to start";
    return false;
  }
  return true;
}

bool background_running() { return g_bg_running; }
const String& background_owner() { return g_bg.owner; }
uint32_t background_started_ms() { return g_bg.started_ms; }
int background_last_status() { return g_bg_last_status; }
const String& background_last_owner() { return g_bg_last_owner; }

bool stop_background(uint32_t timeout_ms) {
  if (!g_bg_running) return true;
  g_stop = true;
  uint32_t start = millis();
  while (g_bg_running && millis() - start < timeout_ms) {
    term::background();
    delay(10);
  }
  return !g_bg_running;
}

}  // namespace pyrun
