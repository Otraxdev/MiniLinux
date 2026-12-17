// htop: live CPU / memory / storage bars and a task list with CPU use.
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <vector>

#include "../../hal/board.h"
#include "../../hal/net_compat.h"
#include "../../term/terminal.h"
#include "list.h"

namespace {

struct Sample {
  std::vector<TaskStatus_t> tasks;
  uint32_t total = 0;
};

void take(Sample& s) {
  UBaseType_t n = uxTaskGetNumberOfTasks() + 4;
  s.tasks.resize(n);
  n = uxTaskGetSystemState(s.tasks.data(), n, &s.total);
  s.tasks.resize(n);
}

void bar(Tty& t, const char* label, float frac, const String& text, int width) {
  if (frac < 0) frac = 0;
  if (frac > 1) frac = 1;
  int inner = width - 2;
  int filled = (int)(frac * inner + 0.5f);
  t.printf("  \x1b[1;36m%s\x1b[0m[", label);
  // Text is right-aligned inside the bar, like htop.
  int text_at = inner - (int)text.length();
  for (int i = 0; i < inner; i++) {
    char c = i < filled ? '|' : ' ';
    if (i >= text_at) c = text[i - text_at];
    if (i < filled) t.printf("\x1b[%sm%c", frac > 0.8f ? "31" : "32", c);
    else t.printf("\x1b[0m%c", c);
  }
  t.print("\x1b[0m]");
}

const char* state_name(eTaskState s) {
  switch (s) {
    case eRunning: return "R";
    case eReady: return "R";
    case eBlocked: return "S";
    case eSuspended: return "T";
    case eDeleted: return "Z";
    default: return "?";
  }
}

}  // namespace

int cmd_htop(Context& ctx, int, char**) {
  Tty& t = ctx.term;
  int rows, cols;
  term::size(t, rows, cols);
  term::alt_screen(t, true);
  term::cursor(t, false);
  term::clear(t);

  Sample prev, now;
  take(prev);
  int cores = hal::cpu_cores();
  int rc = 0;

  for (;;) {
    int k = term::read_key(t, 1000);
    if (k == term::kGone) {
      rc = 1;
      break;
    }
    if (k == 'q' || k == 'Q' || k == term::ctrl('c') || k == term::kEscape) break;
    take(now);
    uint32_t dt = now.total - prev.total;
    if (!dt) dt = 1;

    // CPU use per task since the last sample.
    struct Row {
      const TaskStatus_t* s;
      float pct;
    };
    std::vector<Row> list;
    float idle = 0;
    for (auto& ts : now.tasks) {
      uint32_t before = 0;
      for (auto& p : prev.tasks)
        if (p.xTaskNumber == ts.xTaskNumber) before = p.ulRunTimeCounter;
      float pct = 100.0f * (float)(ts.ulRunTimeCounter - before) / (float)dt;
      if (!strncmp(ts.pcTaskName, "IDLE", 4)) idle += pct;
      list.push_back({&ts, pct});
    }
    for (size_t a = 1; a < list.size(); a++)
      for (size_t b = a; b > 0 && list[b].pct > list[b - 1].pct; b--) std::swap(list[b], list[b - 1]);
    float busy = 1.0f - idle / (100.0f * cores);

    int bw = max(30, min(60, cols / 2));
    char buf[48];
    term::move(t, 1, 1);
    snprintf(buf, sizeof(buf), "%.1f%%", busy * 100);
    bar(t, "CPU", busy, buf, bw);
    uint64_t up = hal::uptime_ms() / 1000;
    t.printf("   Tasks: %u   Cores: %d @ %u MHz", (unsigned)now.tasks.size(), cores,
             (unsigned)hal::cpu_mhz());
    term::clear_line(t);

    uint32_t ht = hal::heap_total(), hf = hal::heap_free();
    term::move(t, 2, 1);
    snprintf(buf, sizeof(buf), "%uK/%uK", (unsigned)((ht - hf) / 1024), (unsigned)(ht / 1024));
    bar(t, "Mem", ht ? (float)(ht - hf) / ht : 0, buf, bw);
    t.printf("   Uptime: %02u:%02u:%02u", (unsigned)(up / 3600), (unsigned)(up / 60 % 60),
             (unsigned)(up % 60));
    term::clear_line(t);

    size_t ft = hal::fs_total(), fu = hal::fs_used();
    term::move(t, 3, 1);
    snprintf(buf, sizeof(buf), "%uK/%uK", (unsigned)(fu / 1024), (unsigned)(ft / 1024));
    bar(t, "Dsk", ft ? (float)fu / ft : 0, buf, bw);
    if (WiFi.status() == WL_CONNECTED)
      t.printf("   Wi-Fi: %d dBm  %s", (int)WiFi.RSSI(), WiFi.localIP().toString().c_str());
    else
      t.print("   Wi-Fi: not connected");
    term::clear_line(t);

    term::move(t, 5, 1);
    t.print("\x1b[30;42m");
    t.printf("%5s %-16s %4s %2s %10s %6s", "PID", "TASK", "PRI", "S", "STACK FREE", "CPU%");
    for (int i = 47; i < cols; i++) t.write(' ');
    t.print("\x1b[0m");

    int row = 6;
    for (auto& r : list) {
      if (row > rows - 1) break;
      term::move(t, row++, 1);
      t.printf("%5u %-16.16s %4u %2s %8uB %5.1f", (unsigned)r.s->xTaskNumber, r.s->pcTaskName,
               (unsigned)r.s->uxCurrentPriority, state_name(r.s->eCurrentState),
               (unsigned)r.s->usStackHighWaterMark, r.pct);
      term::clear_line(t);
    }
    for (; row <= rows - 1; row++) {
      term::move(t, row, 1);
      term::clear_line(t);
    }
    term::move(t, rows, 1);
    t.print("\x1b[30;46mq\x1b[0m Quit   (refreshes every second; tasks are FreeRTOS tasks)");
    term::clear_line(t);
    prev = now;
  }
  term::cursor(t, true);
  term::alt_screen(t, false);
  return rc;
}
