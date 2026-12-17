// snake: steer with arrows or WASD, eat food, don't crash. Original implementation.
#include <esp_random.h>

#include <deque>

#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "list.h"

namespace {

struct P {
  int x, y;
  bool operator==(const P& o) const { return x == o.x && y == o.y; }
};

const char kScores[] = "/var/lib/snake.highscore";

int load_high() {
  File f = vfs::open(kScores, "r");
  if (!f) return 0;
  int v = f.readString().toInt();
  f.close();
  return v;
}

void save_high(int v) {
  const char* err;
  if (!vfs::exists("/var/lib")) vfs::make_dir("/var/lib", &err);
  vfs::write_text(kScores, String(v).c_str());
}

}  // namespace

int cmd_snake(Context& ctx, int, char**) {
  Tty& t = ctx.term;
  int rows, cols;
  term::size(t, rows, cols);
  const int W = min(40, cols - 2), H = min(18, rows - 4);
  if (W < 15 || H < 8) {
    ctx.out.print("snake: the terminal is too small\r\n");
    return 1;
  }
  const int ox = 2, oy = 3;  // screen position of cell (0,0)
  int high = load_high();
  term::alt_screen(t, true);
  term::cursor(t, false);
  int rc = 0;

  for (;;) {  // one game per loop
    term::clear(t);
    term::move(t, oy - 1, ox - 1);
    t.print("\x1b[36m+");
    for (int i = 0; i < W; i++) t.write('-');
    t.print("+");
    for (int y = 0; y < H; y++) {
      term::move(t, oy + y, ox - 1);
      t.write('|');
      term::move(t, oy + y, ox + W);
      t.write('|');
    }
    term::move(t, oy + H, ox - 1);
    t.print("+");
    for (int i = 0; i < W; i++) t.write('-');
    t.print("+\x1b[0m");

    std::deque<P> body;
    for (int i = 0; i < 4; i++) body.push_back({W / 2 - i, H / 2});
    int dx = 1, dy = 0, ndx = 1, ndy = 0;
    int score = 0;
    auto occupied = [&](P p) {
      for (auto& b : body)
        if (b == p) return true;
      return false;
    };
    P food;
    auto place_food = [&]() {
      do food = {(int)(esp_random() % W), (int)(esp_random() % H)};
      while (occupied(food));
      term::move(t, oy + food.y, ox + food.x);
      t.print("\x1b[1;31m*\x1b[0m");
    };
    for (auto& b : body) {
      term::move(t, oy + b.y, ox + b.x);
      t.print("\x1b[32mo\x1b[0m");
    }
    place_food();

    bool quit = false, dead = false;
    while (!dead && !quit) {
      term::move(t, 1, ox - 1);
      t.printf("\x1b[1mSNAKE\x1b[0m   score: %d   best: %d   (arrows/WASD, q quits)", score,
               max(high, score));
      term::clear_line(t);

      uint32_t frame = max(60, 160 - score * 3);
      uint32_t start = millis();
      while (millis() - start < frame) {
        int k = term::read_key(t, frame - (millis() - start));
        if (k == term::kNone) break;
        if (k == term::kGone) {
          rc = 1;
          quit = true;
          break;
        }
        if (k == 'q' || k == 'Q' || k == term::ctrl('c')) quit = true;
        if ((k == term::kUp || k == 'w' || k == 'W') && dy != 1) ndx = 0, ndy = -1;
        if ((k == term::kDown || k == 's' || k == 'S') && dy != -1) ndx = 0, ndy = 1;
        if ((k == term::kLeft || k == 'a' || k == 'A') && dx != 1) ndx = -1, ndy = 0;
        if ((k == term::kRight || k == 'd' || k == 'D') && dx != -1) ndx = 1, ndy = 0;
      }
      if (quit) break;
      dx = ndx;
      dy = ndy;
      P head{body.front().x + dx, body.front().y + dy};
      bool eat = head == food;
      if (!eat) {
        P tail = body.back();
        body.pop_back();
        term::move(t, oy + tail.y, ox + tail.x);
        t.write(' ');
      }
      if (head.x < 0 || head.y < 0 || head.x >= W || head.y >= H || occupied(head)) {
        dead = true;
        break;
      }
      term::move(t, oy + body.front().y, ox + body.front().x);
      t.print("\x1b[32mo\x1b[0m");
      body.push_front(head);
      term::move(t, oy + head.y, ox + head.x);
      t.print("\x1b[1;32m@\x1b[0m");
      if (eat) {
        score++;
        place_food();
      }
    }
    if (score > high) {
      high = score;
      save_high(high);
    }
    if (quit) break;
    term::move(t, oy + H / 2, ox + W / 2 - 12);
    t.printf("\x1b[1;7m  GAME OVER! Score: %-3d  \x1b[0m", score);
    term::move(t, oy + H / 2 + 1, ox + W / 2 - 12);
    t.print("\x1b[7m  r: play again  q: quit  \x1b[0m");
    int k;
    do k = term::read_key(t);
    while (k != 'r' && k != 'R' && k != 'q' && k != 'Q' && k != term::kGone && k != term::ctrl('c'));
    if (k != 'r' && k != 'R') {
      if (k == term::kGone) rc = 1;
      break;
    }
  }
  term::cursor(t, true);
  term::alt_screen(t, false);
  return rc;
}
