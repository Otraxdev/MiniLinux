// nano: a small full-screen text editor in the spirit of GNU nano.
#include <vector>

#include "../../shell/session.h"
#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "list.h"

namespace {

using namespace term;

constexpr size_t kMaxFileBytes = 48 * 1024;
constexpr int kTab = 4;

class Nano {
 public:
  explicit Nano(Context& ctx) : t_(ctx.term), ctx_(ctx) {}
  int run(int argc, char** argv);

 private:
  // file
  bool load(const String& path);
  bool save(const String& path);
  void emergency_save();
  // screen
  int text_rows() const { return rows_ - 4; }
  void draw();
  void draw_title();
  void draw_line(int idx);
  void draw_status();
  void draw_help_bar();
  void place_cursor();
  void scroll();
  void set_status(const String& s) {
    status_ = s;
    status_dirty_ = true;
  }
  // prompts
  bool prompt(const char* label, String& value);
  int ask_yes_no(const char* question);  // 1 yes, 0 no, -1 cancel
  void show_help();
  // editing
  String& cur() { return lines_[cy_]; }
  void mark_modified();
  void insert_char(char c);
  void newline();
  void backspace();
  void del();
  void cut_line();
  void paste();
  void search();
  void write_out();
  bool exit_requested();

  Tty& t_;
  Context& ctx_;
  std::vector<String> lines_;
  std::vector<String> cut_;
  bool last_was_cut_ = false;
  String path_;         // absolute path, "" for a new unnamed buffer
  String display_name_;
  bool read_only_ = false;
  bool modified_ = false;
  int cx_ = 0, cy_ = 0, top_ = 0, left_ = 0;
  int rows_ = 24, cols_ = 80;
  bool full_ = true, title_dirty_ = true, status_dirty_ = true;
  int line_dirty_ = -1;
  String status_, last_search_;
};

// ------------------------------------------------------------------ file
bool Nano::load(const String& path) {
  lines_.clear();
  if (vfs::is_virtual(path)) {
    String text;
    if (!vfs::read_virtual(path, text)) return false;
    read_only_ = true;
    int start = 0;
    while (start < (int)text.length()) {
      int nl = text.indexOf('\n', start);
      if (nl < 0) nl = text.length();
      lines_.push_back(text.substring(start, nl));
      start = nl + 1;
    }
  } else {
    File f = vfs::open(path, "r");
    if (!f) return false;
    String line;
    while (f.available()) {
      int c = f.read();
      if (c == '\n') {
        lines_.push_back(line);
        line = "";
      } else if (c != '\r') {
        line += (char)c;
      }
    }
    if (line.length()) lines_.push_back(line);
    f.close();
  }
  if (lines_.empty()) lines_.push_back("");
  return true;
}

bool Nano::save(const String& path) {
  if (vfs::is_virtual(path)) {
    set_status("[ Error writing " + path + ": Read-only file system ]");
    return false;
  }
  if (vfs::is_dir(path)) {
    set_status("[ Error writing " + path + ": Is a directory ]");
    return false;
  }
  File f = vfs::open(path, "w");
  if (!f) {
    set_status("[ Error writing " + path + ": No such file or directory ]");
    return false;
  }
  for (auto& l : lines_) {
    f.print(l);
    f.write('\n');
  }
  f.close();
  path_ = path;
  display_name_ = vfs::basename(path);
  modified_ = false;
  read_only_ = false;
  title_dirty_ = true;
  set_status("[ Wrote " + String((unsigned)lines_.size()) + " line" +
             (lines_.size() == 1 ? "" : "s") + " ]");
  return true;
}

void Nano::emergency_save() {
  // Like nano on a lost connection: keep the work in FILE.save.
  if (!modified_) return;
  String target = (path_.length() ? path_ : vfs::resolve(ctx_.session.cwd(), "nano")) + ".save";
  File f = vfs::open(target, "w");
  if (!f) return;
  for (auto& l : lines_) {
    f.print(l);
    f.write('\n');
  }
  f.close();
}

// ------------------------------------------------------------------ drawing
void Nano::draw_title() {
  String left = "  MiniLinux nano 1.0";
  String mid = display_name_.length() ? display_name_ : String("New Buffer");
  if (read_only_) mid += " [Read-only]";
  String right = modified_ ? "Modified  " : "";
  move(t_, 1, 1);
  t_.print("\x1b[7m");
  int pos = 0;
  t_.print(left);
  pos += left.length();
  int mid_at = max(pos + 1, (cols_ - (int)mid.length()) / 2);
  for (; pos < mid_at && pos < cols_; pos++) t_.write(' ');
  String m = mid.substring(0, max(0, cols_ - pos));
  t_.print(m);
  pos += m.length();
  int right_at = cols_ - (int)right.length();
  for (; pos < right_at; pos++) t_.write(' ');
  if (pos + (int)right.length() <= cols_) {
    t_.print(right);
    pos += right.length();
  }
  for (; pos < cols_; pos++) t_.write(' ');
  t_.print("\x1b[0m");
  title_dirty_ = false;
}

void Nano::draw_line(int idx) {
  int row = idx - top_;
  if (row < 0 || row >= text_rows()) return;
  move(t_, 2 + row, 1);
  if (idx < (int)lines_.size()) {
    const String& l = lines_[idx];
    if ((int)l.length() > left_) {
      String seg = l.substring(left_, min((int)l.length(), left_ + cols_));
      t_.print(seg);
    }
  }
  clear_line(t_);
}

void Nano::draw_status() {
  move(t_, rows_ - 2, 1);
  clear_line(t_);
  if (status_.length()) {
    int at = max(1, (cols_ - (int)status_.length()) / 2 + 1);
    move(t_, rows_ - 2, at);
    t_.print("\x1b[7m");
    t_.print(status_.substring(0, cols_));
    t_.print("\x1b[0m");
  }
  status_dirty_ = false;
}

void Nano::draw_help_bar() {
  static const char* const kRow1[][2] = {
      {"^G", "Help"}, {"^O", "Write Out"}, {"^W", "Where Is"}, {"^K", "Cut"}, {"^C", "Location"}};
  static const char* const kRow2[][2] = {
      {"^X", "Exit"}, {"^U", "Paste"}, {"^Y", "Prev Page"}, {"^V", "Next Page"}, {"^A", "Line Start"}};
  int slot = max(12, cols_ / 5);
  for (int r = 0; r < 2; r++) {
    move(t_, rows_ - 1 + r, 1);
    clear_line(t_);
    for (int i = 0; i < 5; i++) {
      const char* const* item = r == 0 ? kRow1[i] : kRow2[i];
      if ((i + 1) * slot > cols_ + slot / 2) break;
      move(t_, rows_ - 1 + r, 1 + i * slot);
      t_.printf("\x1b[7m%s\x1b[0m %s", item[0], item[1]);
    }
  }
}

void Nano::place_cursor() {
  move(t_, 2 + cy_ - top_, 1 + cx_ - left_);
  cursor(t_, true);
}

void Nano::scroll() {
  int tr = text_rows();
  if (cy_ < top_) {
    top_ = cy_;
    full_ = true;
  } else if (cy_ >= top_ + tr) {
    top_ = cy_ - tr + 1;
    full_ = true;
  }
  if (cx_ < left_) {
    left_ = max(0, cx_ - 8);
    full_ = true;
  } else if (cx_ >= left_ + cols_) {
    left_ = cx_ - cols_ + 9;
    full_ = true;
  }
}

void Nano::draw() {
  scroll();
  cursor(t_, false);
  if (full_) {
    draw_title();
    for (int i = 0; i < text_rows(); i++) draw_line(top_ + i);
    draw_status();
    draw_help_bar();
    full_ = false;
  } else {
    if (title_dirty_) draw_title();
    if (line_dirty_ >= 0) draw_line(line_dirty_);
    if (status_dirty_) draw_status();
  }
  line_dirty_ = -1;
  place_cursor();
}

// ------------------------------------------------------------------ prompts
bool Nano::prompt(const char* label, String& value) {
  for (;;) {
    move(t_, rows_ - 2, 1);
    t_.printf("\x1b[7m%s%s", label, value.c_str());
    int used = strlen(label) + value.length();
    for (int i = used; i < cols_; i++) t_.write(' ');
    t_.print("\x1b[0m");
    move(t_, rows_ - 2, min(cols_, used + 1));
    int k = read_key(t_);
    if (k == kGone) return false;
    if (k == kEnter) break;
    if (k == ctrl('c') || k == kEscape) {
      set_status("[ Cancelled ]");
      return false;
    }
    if (k == kBackspace) {
      if (value.length()) value.remove(value.length() - 1);
    } else if (k >= 32 && k < 127) {
      value += (char)k;
    }
  }
  status_dirty_ = true;
  return true;
}

int Nano::ask_yes_no(const char* question) {
  move(t_, rows_ - 2, 1);
  t_.printf("\x1b[7m%s\x1b[0m", question);
  clear_line(t_);
  move(t_, rows_ - 1, 1);
  clear_line(t_);
  t_.print("\x1b[7m Y\x1b[0m Yes");
  move(t_, rows_, 1);
  clear_line(t_);
  t_.print("\x1b[7m N\x1b[0m No           \x1b[7m^C\x1b[0m Cancel");
  for (;;) {
    int k = read_key(t_);
    if (k == kGone) return -1;
    if (k == 'y' || k == 'Y') return 1;
    if (k == 'n' || k == 'N') return 0;
    if (k == ctrl('c') || k == kEscape) {
      full_ = true;
      set_status("[ Cancelled ]");
      return -1;
    }
  }
}

void Nano::show_help() {
  clear(t_);
  t_.print(
      "\x1b[7m  MiniLinux nano help \x1b[0m\r\n\r\n"
      "  Type to insert text. Arrows, Home, End, PgUp and PgDn move the cursor.\r\n\r\n"
      "  ^O  Write Out    save the file (you can change the name)\r\n"
      "  ^X  Exit         leave nano (asks to save changes)\r\n"
      "  ^W  Where Is     search for text (again: ^W, Enter)\r\n"
      "  ^K  Cut          cut the current line (repeat to cut several)\r\n"
      "  ^U  Paste        paste the cut lines\r\n"
      "  ^A  / ^E         start / end of the line\r\n"
      "  ^Y  / ^V         previous / next page\r\n"
      "  ^C  Location     show the line and column\r\n"
      "  ^L               redraw the screen\r\n"
      "  Tab              inserts spaces\r\n\r\n"
      "  ^ means the Ctrl key: ^X is Ctrl+X.\r\n\r\n"
      "  Press any key to go back.");
  read_key(t_);
  full_ = true;
}

// ------------------------------------------------------------------ editing
void Nano::mark_modified() {
  if (!modified_) title_dirty_ = true;
  modified_ = true;
}

void Nano::insert_char(char c) {
  String& l = cur();
  l = l.substring(0, cx_) + c + l.substring(cx_);
  cx_++;
  line_dirty_ = cy_;
  mark_modified();
}

void Nano::newline() {
  String rest = cur().substring(cx_);
  cur().remove(cx_);
  lines_.insert(lines_.begin() + cy_ + 1, rest);
  cy_++;
  cx_ = 0;
  full_ = true;
  mark_modified();
}

void Nano::backspace() {
  if (cx_ > 0) {
    cur().remove(cx_ - 1, 1);
    cx_--;
    line_dirty_ = cy_;
    mark_modified();
  } else if (cy_ > 0) {
    cx_ = lines_[cy_ - 1].length();
    lines_[cy_ - 1] += cur();
    lines_.erase(lines_.begin() + cy_);
    cy_--;
    full_ = true;
    mark_modified();
  }
}

void Nano::del() {
  if (cx_ < (int)cur().length()) {
    cur().remove(cx_, 1);
    line_dirty_ = cy_;
    mark_modified();
  } else if (cy_ + 1 < (int)lines_.size()) {
    cur() += lines_[cy_ + 1];
    lines_.erase(lines_.begin() + cy_ + 1);
    full_ = true;
    mark_modified();
  }
}

void Nano::cut_line() {
  if (!last_was_cut_) cut_.clear();
  cut_.push_back(cur());
  if (lines_.size() == 1) {
    lines_[0] = "";
  } else {
    lines_.erase(lines_.begin() + cy_);
    if (cy_ >= (int)lines_.size()) cy_ = lines_.size() - 1;
  }
  cx_ = 0;
  full_ = true;
  mark_modified();
}

void Nano::paste() {
  if (cut_.empty()) return;
  lines_.insert(lines_.begin() + cy_, cut_.begin(), cut_.end());
  cy_ += cut_.size();
  cx_ = 0;
  full_ = true;
  mark_modified();
}

void Nano::search() {
  String q = last_search_;
  String label = last_search_.length() ? "Search [" + last_search_ + "]: " : String("Search: ");
  String typed;
  if (!prompt(label.c_str(), typed)) {
    full_ = true;
    return;
  }
  if (typed.length()) q = typed;
  if (!q.length()) {
    set_status("[ Cancelled ]");
    return;
  }
  last_search_ = q;
  int n = lines_.size();
  for (int step = 0; step <= n; step++) {
    int y = (cy_ + step) % n;
    int from = step == 0 ? cx_ + 1 : 0;
    if (from > (int)lines_[y].length()) continue;
    int hit = lines_[y].indexOf(q, from);
    if (hit >= 0) {
      if (step > 0 && y <= cy_) set_status("[ Search Wrapped ]");
      else set_status("");
      cy_ = y;
      cx_ = hit;
      full_ = true;
      return;
    }
  }
  set_status("[ \"" + q + "\" not found ]");
}

void Nano::write_out() {
  String name = path_.length() ? path_ : String("");
  if (!prompt("File Name to Write: ", name) || !name.length()) {
    full_ = true;
    return;
  }
  save(vfs::resolve(ctx_.session.cwd(), name.c_str()));
  full_ = true;
}

bool Nano::exit_requested() {
  if (!modified_) return true;
  int a = ask_yes_no("Save modified buffer?  ");
  full_ = true;
  if (a < 0) return false;
  if (a == 0) return true;
  String name = path_;
  if (!prompt("File Name to Write: ", name) || !name.length()) return false;
  return save(vfs::resolve(ctx_.session.cwd(), name.c_str()));
}

// ------------------------------------------------------------------ main loop
int Nano::run(int argc, char** argv) {
  if (argc > 2) {
    ctx_.out.print("usage: nano [FILE]\r\n");
    return 1;
  }
  if (argc == 2) {
    path_ = vfs::resolve(ctx_.session.cwd(), argv[1]);
    display_name_ = argv[1];
    if (vfs::is_dir(path_)) {
      ctx_.out.printf("nano: %s: Is a directory\r\n", argv[1]);
      return 1;
    }
    if (vfs::exists(path_)) {
      if (vfs::file_size(path_) > kMaxFileBytes) {
        ctx_.out.printf("nano: %s: too large to edit on this board (max %u KB)\r\n", argv[1],
                        (unsigned)(kMaxFileBytes / 1024));
        return 1;
      }
      if (!load(path_)) {
        ctx_.out.printf("nano: %s: could not read the file\r\n", argv[1]);
        return 1;
      }
      set_status("[ Read " + String((unsigned)lines_.size()) + " line" +
                 (lines_.size() == 1 ? "" : "s") + " ]");
    } else {
      lines_.push_back("");
      set_status("[ New File ]");
    }
  } else {
    lines_.push_back("");
  }

  term::size(t_, rows_, cols_);
  alt_screen(t_, true);
  clear(t_);

  for (;;) {
    draw();
    int k = read_key(t_);
    if (k == kGone) {
      emergency_save();
      return 1;
    }
    bool was_cut = false;
    if (status_.length() && k != kNone) set_status("");

    switch (k) {
      case kNone: break;
      case kUp:
        if (cy_ > 0) cy_--;
        break;
      case kDown:
        if (cy_ + 1 < (int)lines_.size()) cy_++;
        break;
      case kLeft:
        if (cx_ > 0) cx_--;
        else if (cy_ > 0) cx_ = lines_[--cy_].length();
        break;
      case kRight:
        if (cx_ < (int)cur().length()) cx_++;
        else if (cy_ + 1 < (int)lines_.size()) {
          cy_++;
          cx_ = 0;
        }
        break;
      case kHome:
      case ctrl('a'): cx_ = 0; break;
      case kEnd:
      case ctrl('e'): cx_ = cur().length(); break;
      case kPageUp:
      case ctrl('y'):
        cy_ = max(0, cy_ - text_rows());
        top_ = max(0, top_ - text_rows());
        full_ = true;
        break;
      case kPageDown:
      case ctrl('v'):
        cy_ = min((int)lines_.size() - 1, cy_ + text_rows());
        top_ = min(max(0, (int)lines_.size() - 1), top_ + text_rows());
        full_ = true;
        break;
      case kEnter: newline(); break;
      case kBackspace: backspace(); break;
      case kDelete:
      case ctrl('d'): del(); break;
      case '\t':
        do insert_char(' ');
        while (cx_ % kTab);
        break;
      case ctrl('k'):
        cut_line();
        was_cut = true;
        break;
      case ctrl('u'): paste(); break;
      case ctrl('w'): search(); break;
      case ctrl('o'): write_out(); break;
      case ctrl('g'): show_help(); break;
      case ctrl('l'): full_ = true; break;
      case ctrl('c'): {
        int n = lines_.size();
        set_status("[ line " + String(cy_ + 1) + "/" + String(n) + " (" + String((cy_ + 1) * 100 / n) +
                   "%), col " + String(cx_ + 1) + "/" + String((int)cur().length() + 1) + " ]");
        break;
      }
      case ctrl('x'):
        if (exit_requested()) {
          alt_screen(t_, false);
          cursor(t_, true);
          return 0;
        }
        break;
      default:
        if (k >= 32 && k < 127) insert_char((char)k);
        break;
    }
    last_was_cut_ = was_cut;
    if (cx_ > (int)cur().length()) cx_ = cur().length();
  }
}

}  // namespace

int cmd_nano(Context& ctx, int argc, char** argv) {
  Nano* editor = new Nano(ctx);  // keep the big object off the small loop stack
  int rc = editor->run(argc, argv);
  delete editor;
  return rc;
}
