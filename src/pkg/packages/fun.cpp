// cowsay, sl and cmatrix. All art here is original to MiniLinux.
#include <esp_random.h>
#include <string.h>

#include <vector>

#include "../../term/terminal.h"
#include "list.h"

// ------------------------------------------------------------------ cowsay
int cmd_cowsay(Context& ctx, int argc, char** argv) {
  String msg;
  for (int i = 1; i < argc; i++) {
    if (i > 1) msg += ' ';
    msg += argv[i];
  }
  if (!msg.length()) msg = "Moo! Try: cowsay Hello from MiniLinux";

  // Word-wrap to 40 columns.
  const int width = 40;
  std::vector<String> lines;
  String line, word;
  msg += ' ';
  for (size_t i = 0; i < msg.length(); i++) {
    char c = msg[i];
    if (c != ' ') {
      word += c;
      if ((int)word.length() >= width) {
        if (line.length()) lines.push_back(line);
        lines.push_back(word);
        line = word = "";
      }
      continue;
    }
    if (!word.length()) continue;
    if (line.length() && (int)(line.length() + 1 + word.length()) > width) {
      lines.push_back(line);
      line = "";
    }
    if (line.length()) line += ' ';
    line += word;
    word = "";
  }
  if (line.length()) lines.push_back(line);
  size_t w = 0;
  for (auto& l : lines) w = max(w, (size_t)l.length());

  Tty& o = ctx.out;
  o.print(" ");
  for (size_t i = 0; i < w + 2; i++) o.write('_');
  o.print("\r\n");
  for (size_t i = 0; i < lines.size(); i++) {
    char l, r;
    if (lines.size() == 1) l = '<', r = '>';
    else if (i == 0) l = '/', r = '\\';
    else if (i + 1 == lines.size()) l = '\\', r = '/';
    else l = '|', r = '|';
    o.printf("%c %s", l, lines[i].c_str());
    for (size_t p = lines[i].length(); p < w; p++) o.write(' ');
    o.printf(" %c\r\n", r);
  }
  o.print(" ");
  for (size_t i = 0; i < w + 2; i++) o.write('-');
  o.print("\r\n");
  o.print(
      "     \\\r\n"
      "      \\    .-----.\r\n"
      "        \\ ( o   o )__________\r\n"
      "           \\  ww  /          )~\r\n"
      "            '---' |  MOO   |\r\n"
      "                  |________|\r\n"
      "                   ||    ||\r\n");
  return 0;
}

// ------------------------------------------------------------------ sl
int cmd_sl(Context& ctx, int, char**) {
  static const char* const kTrain[] = {
      "      o  O   o                                      ",
      "     ___||____        _______________   ___________ ",
      "    |  MINI   |______|   []    []    |_|   []      |",
      "    |  LINUX  | (__) |               | |           |",
      "   /|_________|______|_______________|_|___________|",
      "    '-(O)---(O)-'  '-(O)-----(O)-'    '-(O)---(O)-' ",
  };
  const int h = sizeof(kTrain) / sizeof(kTrain[0]);
  const int w = strlen(kTrain[0]);
  Tty& t = ctx.term;
  int rows, cols;
  term::size(t, rows, cols);
  term::alt_screen(t, true);
  term::cursor(t, false);
  term::clear(t);
  int top = max(1, rows / 2 - h / 2);
  for (int x = cols; x > -w; x--) {
    for (int r = 0; r < h; r++) {
      term::move(t, top + r, 1);
      // Visible part of this row at horizontal position x.
      int from = max(0, -x);
      int to = min(w, cols - x);
      if (x > 0) {
        for (int s = 0; s < x && s < cols; s++) t.write(' ');
      }
      if (to > from) t.write((const uint8_t*)kTrain[r] + from, to - from);
      term::clear_line(t);
    }
    int k = term::read_key(t, 35);
    if (k == term::ctrl('c') || k == term::kGone) break;
  }
  term::cursor(t, true);
  term::alt_screen(t, false);
  return 0;
}

// ------------------------------------------------------------------ cmatrix
int cmd_cmatrix(Context& ctx, int, char**) {
  Tty& t = ctx.term;
  int rows, cols;
  term::size(t, rows, cols);
  term::alt_screen(t, true);
  term::cursor(t, false);
  term::clear(t);
  static const char kGlyphs[] = "0123456789ABCDEFabcdef@#$%&*+=<>?:;";
  struct Drop {
    int y;      // head row, 0 = inactive
    int len;
    int speed;  // frames per step
    int tick;
  };
  std::vector<Drop> drops(cols, Drop{0, 0, 1, 0});
  auto glyph = [&]() { return kGlyphs[esp_random() % (sizeof(kGlyphs) - 1)]; };

  for (;;) {
    for (int x = 0; x < cols; x += 2) {  // every other column looks better and is lighter
      Drop& d = drops[x];
      if (!d.y) {
        if (esp_random() % 40 == 0) d = Drop{1, 4 + (int)(esp_random() % (rows / 2)), 1 + (int)(esp_random() % 2), 0};
        continue;
      }
      if (++d.tick < d.speed) continue;
      d.tick = 0;
      if (d.y - 1 >= 1 && d.y - 1 <= rows) {
        term::move(t, d.y - 1, x + 1);
        t.printf("\x1b[32m%c", glyph());
      }
      if (d.y <= rows) {
        term::move(t, d.y, x + 1);
        t.printf("\x1b[1;37m%c\x1b[0m", glyph());
      }
      int tail = d.y - d.len;
      if (tail >= 1 && tail <= rows) {
        term::move(t, tail, x + 1);
        t.write(' ');
      }
      d.y++;
      if (tail > rows) d.y = 0;
    }
    int k = term::read_key(t, 45);
    if (k != term::kNone) break;  // any key quits
  }
  t.print("\x1b[0m");
  term::cursor(t, true);
  term::alt_screen(t, false);
  return 0;
}
