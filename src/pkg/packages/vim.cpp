// vim: a modal text editor in the spirit of Vim, written for MiniLinux.
// Not the real Vim: MiniLinux's own implementation of the everyday commands.
//
// The whole file lives in ONE gap buffer (a single malloc): no per-line
// objects, so a file costs its own size plus a little slack. That is why vim
// opens files far bigger than nano's 48 KB. The limit is decided when a file
// is opened, from the memory that is free at that moment.
//
// Package "vim" = no colours; package "vim-colors" = the same editor with
// syntax colours switched on (:syntax on/off toggles them).
#include <ctype.h>
#include <string.h>

#include <vector>

#include "../../hal/board.h"
#include "../../shell/session.h"
#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "../apt.h"
#include "list.h"

namespace {

using namespace term;

constexpr size_t kReserve = 48 * 1024;  // heap kept free for Wi-Fi, SSH and the rest
constexpr int kTabStop = 4;
constexpr int kShift = 4;                // >> and << move by this many spaces
constexpr size_t kUndoBudget = 24 * 1024;
constexpr size_t kMaxUndoSteps = 200;
constexpr long kMaxCount = 99999;

inline size_t zmin(size_t a, size_t b) { return a < b ? a : b; }
inline size_t zmax(size_t a, size_t b) { return a > b ? a : b; }
inline int imin(int a, int b) { return a < b ? a : b; }
inline int imax(int a, int b) { return a > b ? a : b; }
inline bool is_cont(char c) { return (c & 0xC0) == 0x80; }  // UTF-8 continuation byte
inline bool is_blank(char c) { return c == ' ' || c == '\t'; }
inline bool is_word(char c) { return isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 0x80; }

// ------------------------------------------------------------------ gap buffer
class GapBuf {
 public:
  ~GapBuf() { free(b_); }
  bool init(size_t cap) {
    b_ = (char*)malloc(cap);
    if (!b_) return false;
    cap_ = cap;
    gs_ = 0;
    ge_ = cap;
    return true;
  }
  size_t size() const { return cap_ - (ge_ - gs_); }
  size_t capacity() const { return cap_; }
  char at(size_t i) const { return i < gs_ ? b_[i] : b_[i + (ge_ - gs_)]; }

  bool insert(size_t pos, const char* s, size_t n) {
    if (ge_ - gs_ < n && !grow(n - (ge_ - gs_))) return false;
    move_gap(pos);
    memcpy(b_ + gs_, s, n);
    gs_ += n;
    return true;
  }
  void erase(size_t pos, size_t n) {
    move_gap(pos);
    ge_ += n;
  }
  // Copies [pos, pos+n) into out. False if there is no memory for the copy.
  bool copy(size_t pos, size_t n, String& out) const {
    out = "";
    if (n == 0) return true;
    if (!out.reserve(n)) return false;
    size_t end = pos + n;
    if (pos < gs_) out.concat(b_ + pos, zmin(end, gs_) - pos);
    if (end > gs_) {
      size_t from = zmax(pos, gs_);
      out.concat(b_ + from + (ge_ - gs_), end - from);
    }
    return out.length() == n;
  }

 private:
  void move_gap(size_t pos) {
    if (pos < gs_) {
      size_t n = gs_ - pos;
      memmove(b_ + ge_ - n, b_ + pos, n);
      gs_ = pos;
      ge_ -= n;
    } else if (pos > gs_) {
      size_t n = pos - gs_;
      memmove(b_ + gs_, b_ + ge_, n);
      gs_ += n;
      ge_ += n;
    }
  }
  bool grow(size_t need) {
    size_t extra = zmax(need, zmax(cap_ / 4, 4096));
    size_t free_now = hal::heap_free();
    if (free_now < extra + kReserve) {
      extra = need;
      if (free_now < extra + kReserve) return false;
    }
    size_t ncap = cap_ + extra;
    char* nb = (char*)realloc(b_, ncap);
    if (!nb) return false;
    size_t tail = cap_ - ge_;
    memmove(nb + ncap - tail, nb + ge_, tail);
    b_ = nb;
    ge_ = ncap - tail;
    cap_ = ncap;
    return true;
  }

  char* b_ = nullptr;
  size_t cap_ = 0, gs_ = 0, ge_ = 0;
};

// ------------------------------------------------------------------ syntax colours
enum Cls : uint8_t { C_NORMAL, C_COMMENT, C_CONST, C_STMT, C_TYPE, C_PREPROC, C_IDENT, C_SPECIAL, C_TITLE };
// Close to Vim's default colours on a dark terminal.
const char* const kSgr[] = {"\x1b[0m",  "\x1b[36m", "\x1b[95m", "\x1b[93m", "\x1b[92m",
                            "\x1b[94m", "\x1b[96m", "\x1b[91m", "\x1b[1;95m"};

enum State : uint8_t { ST_NORMAL, ST_BLOCK, ST_TDQ, ST_TSQ, ST_TAG };

struct Lang {
  const char* name;
  const char* line_comment;   // "//" or "#"
  const char* line_comment2;  // ";" (ini) only at line start
  const char* block_open;
  const char* block_close;
  const char* quotes;
  bool triple;        // Python """ and '''
  bool preproc_hash;  // C: # at line start
  bool shell_vars;    // $NAME
  bool html;
  bool markdown;
  bool sections;      // [section] (ini)
  bool decorators;    // @name (Python)
  const char* const* keywords;
  const char* const* types;
  const char* const* consts;
};

const char* const kCKw[] = {"if", "else", "for", "while", "do", "switch", "case", "default", "break",
                            "continue", "return", "goto", "sizeof", "typedef", "struct", "union", "enum",
                            "class", "public", "private", "protected", "virtual", "override", "template",
                            "typename", "namespace", "using", "new", "delete", "this", "const", "static",
                            "extern", "inline", "volatile", "constexpr", "auto", "operator", "friend",
                            "try", "catch", "throw", "noexcept", nullptr};
const char* const kCTypes[] = {"void", "char", "short", "int", "long", "float", "double", "signed",
                               "unsigned", "bool", "size_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t",
                               "int8_t", "int16_t", "int32_t", "int64_t", "String", "byte", "word", nullptr};
const char* const kCConst[] = {"true", "false", "NULL", "nullptr", "HIGH", "LOW", "INPUT", "OUTPUT",
                               "INPUT_PULLUP", nullptr};
const char* const kPyKw[] = {"and", "as", "assert", "async", "await", "break", "class", "continue", "def",
                             "del", "elif", "else", "except", "finally", "for", "from", "global", "if",
                             "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise",
                             "return", "try", "while", "with", "yield", nullptr};
const char* const kPyTypes[] = {"print", "len", "range", "int", "str", "float", "list", "dict", "set",
                                "tuple", "bool", "bytes", "open", "input", "self", "super", "type",
                                "isinstance", "enumerate", "zip", "min", "max", "sum", "abs", nullptr};
const char* const kPyConst[] = {"True", "False", "None", nullptr};
const char* const kJsKw[] = {"var", "let", "const", "function", "return", "if", "else", "for", "while",
                             "do", "switch", "case", "default", "break", "continue", "new", "this",
                             "class", "extends", "import", "export", "from", "try", "catch", "finally",
                             "throw", "typeof", "instanceof", "in", "of", "async", "await", "yield",
                             "delete", "static", "get", "set", nullptr};
const char* const kJsTypes[] = {"console", "Math", "JSON", "Object", "Array", "String", "Number",
                                "Boolean", "Promise", "Date", "document", "window", nullptr};
const char* const kJsConst[] = {"true", "false", "null", "undefined", "NaN", "Infinity", nullptr};
const char* const kJsonConst[] = {"true", "false", "null", nullptr};
const char* const kShKw[] = {"if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done",
                             "case", "esac", "function", "in", "return", "export", "local", "exit",
                             "echo", "cd", nullptr};
const char* const kIniConst[] = {"true", "false", "yes", "no", "on", "off", nullptr};

//                  name        //     ;     open    close  quotes   3q     #pre   $var   html   md     [s]    @dec
const Lang kC =    {"c",       "//",  nullptr, "/*", "*/", "\"'",   false, true,  false, false, false, false, false, kCKw, kCTypes, kCConst};
const Lang kPy =   {"python",  "#",   nullptr, nullptr, nullptr, "\"'", true, false, false, false, false, false, true, kPyKw, kPyTypes, kPyConst};
const Lang kJs =   {"javascript", "//", nullptr, "/*", "*/", "\"'`", false, false, false, false, false, false, false, kJsKw, kJsTypes, kJsConst};
const Lang kJson = {"json",    nullptr, nullptr, nullptr, nullptr, "\"", false, false, false, false, false, false, false, nullptr, nullptr, kJsonConst};
const Lang kSh =   {"sh",      "#",   nullptr, nullptr, nullptr, "\"'", false, false, true, false, false, false, false, kShKw, nullptr, nullptr};
const Lang kHtml = {"html",    nullptr, nullptr, "<!--", "-->", "\"'", false, false, false, true, false, false, false, nullptr, nullptr, nullptr};
const Lang kCss =  {"css",     nullptr, nullptr, "/*", "*/", "\"'",  false, false, false, false, false, false, false, nullptr, nullptr, nullptr};
const Lang kIni =  {"conf",    "#",   ";",  nullptr, nullptr, "\"'", false, false, false, false, false, true, false, nullptr, nullptr, kIniConst};
const Lang kMd =   {"markdown", nullptr, nullptr, nullptr, nullptr, nullptr, false, false, false, false, true, false, false, nullptr, nullptr, nullptr};

struct ExtLang {
  const char* ext;
  const Lang* lang;
};
const ExtLang kExts[] = {{".c", &kC},      {".h", &kC},       {".cpp", &kC},   {".hpp", &kC},  {".cc", &kC},
                         {".ino", &kC},    {".py", &kPy},     {".js", &kJs},   {".mjs", &kJs}, {".ts", &kJs},
                         {".json", &kJson}, {".sh", &kSh},    {".bash", &kSh}, {".html", &kHtml},
                         {".htm", &kHtml}, {".xml", &kHtml},  {".svg", &kHtml}, {".css", &kCss},
                         {".ini", &kIni},  {".conf", &kIni},  {".cfg", &kIni}, {".toml", &kIni},
                         {".yaml", &kIni}, {".yml", &kIni},   {".md", &kMd}};

bool in_list(const char* const* list, const char* w) {
  if (!list) return false;
  for (; *list; list++)
    if (!strcmp(*list, w)) return true;
  return false;
}

// Colours one line, one byte at a time. State that spans lines (block
// comments, triple-quoted strings, an open HTML tag) is kept in st_.
class Hl {
 public:
  Hl(const GapBuf& b, const Lang* L, uint8_t st) : b_(b), L_(L), st_(st) {}
  uint8_t state() const { return st_; }

  uint8_t step(size_t p, size_t le) {
    char c = b_.at(p);
    uint8_t cls = classify(p, le, c);
    if (!is_blank(c)) start_ = false;
    prev_ = c;
    return cls;
  }

 private:
  bool match(size_t p, size_t le, const char* s) const {
    if (!s) return false;
    for (; *s; s++, p++)
      if (p >= le || b_.at(p) != *s) return false;
    return true;
  }
  uint8_t run(uint8_t cls, size_t n) {
    run_cls_ = cls;
    run_left_ = n ? n - 1 : 0;
    return cls;
  }
  size_t word_len(size_t p, size_t le, bool dash = false) const {
    size_t n = 0;
    while (p + n < le) {
      char c = b_.at(p + n);
      if (!(is_word(c) || (dash && (c == '-' || c == ':')))) break;
      n++;
    }
    return n;
  }
  uint8_t word_class(size_t p, size_t n) const {
    if (n > 24) return C_NORMAL;
    char w[25];
    for (size_t i = 0; i < n; i++) w[i] = b_.at(p + i);
    w[n] = 0;
    if (in_list(L_->keywords, w)) return C_STMT;
    if (in_list(L_->types, w)) return C_TYPE;
    if (in_list(L_->consts, w)) return C_CONST;
    return C_NORMAL;
  }

  uint8_t html(size_t p, size_t le, char c) {
    if (st_ == ST_TAG) {
      if (c == '>') {
        st_ = ST_NORMAL;
        return C_IDENT;
      }
      if (c == '"' || c == '\'') {
        quote_ = c;
        return C_CONST;
      }
      if (is_word(c) && !is_word(prev_)) {
        uint8_t cls = tagname_ ? C_STMT : C_TYPE;
        tagname_ = false;
        return run(cls, word_len(p, le, true));
      }
      return C_IDENT;
    }
    if (match(p, le, "<!--")) {
      st_ = ST_BLOCK;
      return run(C_COMMENT, 4);
    }
    if (c == '<') {
      st_ = ST_TAG;
      tagname_ = true;
      return C_IDENT;
    }
    if (c == '&') {
      for (size_t n = 1; n < 10 && p + n < le; n++)
        if (b_.at(p + n) == ';') return run(C_SPECIAL, n + 1);
    }
    return C_NORMAL;
  }

  uint8_t classify(size_t p, size_t le, char c) {
    if (run_left_) {
      run_left_--;
      return run_cls_;
    }
    if (st_ == ST_BLOCK) {
      if (match(p, le, L_->block_close)) {
        st_ = ST_NORMAL;
        return run(C_COMMENT, strlen(L_->block_close));
      }
      return C_COMMENT;
    }
    if (st_ == ST_TDQ || st_ == ST_TSQ) {
      if (c == '\\') return run(C_SPECIAL, p + 1 < le ? 2 : 1);
      if (match(p, le, st_ == ST_TDQ ? "\"\"\"" : "'''")) {
        st_ = ST_NORMAL;
        return run(C_CONST, 3);
      }
      return C_CONST;
    }
    if (line_cmt_) return C_COMMENT;
    if (title_) return C_TITLE;
    if (quote_) {
      if (esc_) {
        esc_ = false;
        return C_SPECIAL;
      }
      if (c == '\\' && !L_->html) {
        esc_ = true;
        return C_SPECIAL;
      }
      if (c == quote_) quote_ = 0;
      return C_CONST;
    }
    if (L_->html) return html(p, le, c);
    if (L_->markdown) {
      if (start_ && c == '#') {
        title_ = true;
        return C_TITLE;
      }
      if (c == '`') {
        quote_ = '`';
        return C_CONST;
      }
      return C_NORMAL;
    }
    if (L_->block_open && match(p, le, L_->block_open)) {
      st_ = ST_BLOCK;
      return run(C_COMMENT, strlen(L_->block_open));
    }
    if (L_->line_comment && match(p, le, L_->line_comment) && !(L_->shell_vars && prev_ == '$')) {
      line_cmt_ = true;
      return C_COMMENT;
    }
    if (L_->line_comment2 && start_ && match(p, le, L_->line_comment2)) {
      line_cmt_ = true;
      return C_COMMENT;
    }
    if (L_->triple && (match(p, le, "\"\"\"") || match(p, le, "'''"))) {
      st_ = c == '"' ? ST_TDQ : ST_TSQ;
      return run(C_CONST, 3);
    }
    if (c && L_->quotes && strchr(L_->quotes, c)) {
      quote_ = c;
      return C_CONST;
    }
    if (L_->preproc_hash && start_ && c == '#') {
      pre_ = true;
      return C_PREPROC;
    }
    if (L_->sections && start_ && c == '[') {
      size_t n = 1;
      while (p + n < le && b_.at(p + n) != ']') n++;
      return run(C_STMT, p + n < le ? n + 1 : n);
    }
    if (L_->decorators && start_ && c == '@') return run(C_PREPROC, 1 + word_len(p + 1, le));
    if (L_->shell_vars && c == '$' && p + 1 < le) {
      char d = b_.at(p + 1);
      if (d == '{') {
        size_t n = 2;
        while (p + n < le && b_.at(p + n) != '}') n++;
        return run(C_IDENT, p + n < le ? n + 1 : n);
      }
      size_t n = word_len(p + 1, le);
      if (n) return run(C_IDENT, n + 1);
    }
    if (!is_word(prev_)) {
      if (isdigit((unsigned char)c)) {
        size_t n = 0;
        while (p + n < le && (is_word(b_.at(p + n)) || b_.at(p + n) == '.')) n++;
        return run(pre_ ? C_PREPROC : C_CONST, n);
      }
      if (is_word(c)) {
        size_t n = word_len(p, le);
        return run(pre_ ? C_PREPROC : word_class(p, n), n);
      }
    }
    return pre_ ? C_PREPROC : C_NORMAL;
  }

  const GapBuf& b_;
  const Lang* L_;
  uint8_t st_;
  uint8_t run_cls_ = 0;
  size_t run_left_ = 0;
  char quote_ = 0, prev_ = 0;
  bool esc_ = false, line_cmt_ = false, pre_ = false, title_ = false, start_ = true, tagname_ = false;
};

// ------------------------------------------------------------------ the editor
class Vim {
 public:
  Vim(Context& ctx, bool colors) : t_(ctx.term), ctx_(ctx), colors_available_(colors), syntax_(colors) {}
  int run(int argc, char** argv);

 private:
  enum Mode { NORMAL, INSERT };
  struct Op {
    bool ins;
    size_t pos;
    String text;
  };
  struct Step {
    std::vector<Op> ops;
    size_t cur_before = 0, cur_after = 0;
  };

  // ---- file
  bool open_file(const char* arg);
  bool load(const String& path, size_t size);
  bool write_file(const String& arg, bool quiet = false);
  void emergency_save();
  void detect_lang();

  // ---- text helpers
  size_t size() const { return buf_.size(); }
  char at(size_t i) const { return buf_.at(i); }
  size_t line_start(size_t p) const {
    while (p > 0 && at(p - 1) != '\n') p--;
    return p;
  }
  size_t line_end(size_t p) const {
    size_t n = size();
    while (p < n && at(p) != '\n') p++;
    return p;
  }
  size_t next_char(size_t p) const {
    size_t n = size();
    if (p < n) p++;
    while (p < n && is_cont(at(p))) p++;
    return p;
  }
  size_t prev_char(size_t p) const {
    if (p > 0) p--;
    while (p > 0 && is_cont(at(p))) p--;
    return p;
  }
  size_t first_nonblank(size_t ls) const {
    size_t le = line_end(ls);
    while (ls < le && is_blank(at(ls))) ls++;
    return ls;
  }
  int char_width(char c, int col) const {
    if (c == '\t') return kTabStop - col % kTabStop;
    if (is_cont(c)) return 0;
    if ((unsigned char)c < 32 || c == 127) return 2;
    return 1;
  }
  int col_of(size_t p) const {
    int col = 0;
    for (size_t i = line_start(p); i < p; i++) col += char_width(at(i), col);
    return col;
  }
  size_t pos_for_col(size_t ls, int want) const;
  size_t count_lines_to(size_t p) const {
    size_t n = 0;
    for (size_t i = 0; i < p; i++)
      if (at(i) == '\n') n++;
    return n;
  }
  size_t line_offset(size_t line) const {  // 0-based line -> offset of its start
    size_t p = 0, n = size();
    for (size_t l = 0; l < line && p < n; p++)
      if (at(p) == '\n') l++;
    return p;
  }
  int cls(char c, bool big) const {  // word classes for w/b/e
    if (is_blank(c) || c == '\n') return 0;
    if (big) return 1;
    return is_word(c) ? 2 : 1;
  }
  size_t word_fwd(size_t p, bool big) const;
  size_t word_back(size_t p, bool big) const;
  size_t word_end(size_t p, bool big) const;
  bool find_char(int cmd, char ch, long n, size_t& out) const;
  bool match_bracket(size_t& out) const;
  bool match_at(size_t p, const String& q) const {
    size_t n = size(), len = q.length();
    if (p + len > n) return false;
    for (size_t i = 0; i < len; i++)
      if (at(p + i) != q[i]) return false;
    return true;
  }

  // ---- cursor
  void set_cursor(size_t p);
  void move_lines(long delta);
  void goto_line(long line);  // 1-based
  void clamp_normal();
  void set_want() { want_col_ = col_of(cur_); }

  // ---- edits (all changes go through here, so undo sees them)
  bool readonly_check();
  void raw_insert(size_t pos, const char* s, size_t n);
  void raw_erase(size_t pos, size_t n, size_t newlines);
  bool ins(size_t pos, const char* s, size_t n);
  bool ins(size_t pos, const String& s) { return ins(pos, s.c_str(), s.length()); }
  bool del(size_t pos, size_t n, bool to_register, bool linewise = false);
  void record(bool ins, size_t pos, String&& text);
  void begin_change();
  void end_change();
  void undo(long n);
  void redo(long n);
  void touched(size_t pos, bool newlines);

  // ---- commands
  void normal(int k);
  void insert_key(int k);
  void start_insert() {
    mode_ = INSERT;
    line_dirty_ = true;
  }
  void open_line(bool below);
  void op(int which, long count);
  void put(long n, bool after);
  void join(long times);
  void shift_lines(size_t first_ls, size_t nlines, bool right);
  void search(bool back, const String& q, bool from_cmd);
  void ex(String cmd);
  bool substitute(size_t from_line, size_t to_line, const String& rest);
  bool read_cmdline(char prefix, String& out);
  void show_help();
  void file_info();

  // ---- screen
  int text_rows() const { return rows_ - 1; }
  int text_width() const { return cols_ - numw_; }
  void scroll();
  void draw();
  void draw_rows(int row, size_t off, size_t ln, uint8_t st);
  uint8_t draw_line(int row, size_t ls, size_t ln, uint8_t st);
  void draw_last_line();
  uint8_t state_at(size_t ls);
  void out(const char* s) {
    while (*s) out(*s++);
  }
  void out(char c) {
    if (on_ == sizeof(ob_)) flush();
    ob_[on_++] = c;
  }
  void flush() {
    if (on_) t_.write((const uint8_t*)ob_, on_);
    on_ = 0;
  }
  void msg(const String& m, bool err = false) {
    msg_ = m;
    msg_err_ = err;
  }

  Tty& t_;
  Context& ctx_;
  GapBuf buf_;
  String path_, name_;
  bool readonly_ = false, modified_ = false, gone_ = false, quit_ = false;
  size_t cur_ = 0, cur_line_ = 0, lines_ = 1;
  int want_col_ = 0;
  size_t top_off_ = 0, top_line_ = 0;
  bool top_stale_ = false;
  int leftcol_ = 0, numw_ = 0, rows_ = 24, cols_ = 80;
  Mode mode_ = NORMAL;
  bool number_ = false, expandtab_ = true, colors_available_, syntax_;
  const Lang* lang_ = nullptr;
  String reg_;
  bool reg_lines_ = false;
  String last_search_, last_cmd_;
  bool last_back_ = false;
  int last_find_cmd_ = 0;
  char last_find_ch_ = 0;
  String msg_;
  bool msg_err_ = false;
  std::vector<Step> undo_, redo_;
  Step pending_;
  size_t undo_bytes_ = 0;
  bool full_ = true, line_dirty_ = false;
  std::vector<uint8_t> row_state_;
  bool hl_valid_ = false;
  size_t hl_off_ = 0;
  uint8_t hl_state_ = 0;
  char ob_[256];
  size_t on_ = 0;
};

// ------------------------------------------------------------------ file
void Vim::detect_lang() {
  lang_ = nullptr;
  String n = name_;
  n.toLowerCase();
  int dot = n.lastIndexOf('.');
  if (dot >= 0) {
    String ext = n.substring(dot);
    for (auto& e : kExts)
      if (ext == e.ext) lang_ = e.lang;
  }
  if (!lang_ && size() > 2 && at(0) == '#' && at(1) == '!') {
    String first;
    buf_.copy(0, zmin(line_end(0), 64), first);
    if (first.indexOf("python") >= 0) lang_ = &kPy;
    else if (first.indexOf("sh") >= 0) lang_ = &kSh;
  }
}

bool Vim::load(const String& path, size_t fsize) {
  File f = vfs::open(path, "r");
  if (!f) return false;
  char chunk[256];
  size_t total = 0;
  while (f.available()) {
    int n = f.read((uint8_t*)chunk, sizeof(chunk));
    if (n <= 0) break;
    int k = 0;
    for (int i = 0; i < n; i++)
      if (chunk[i] != '\r') chunk[k++] = chunk[i];
    if (!buf_.insert(buf_.size(), chunk, k)) {
      f.close();
      return false;
    }
    total += n;
    if (total > fsize + 4096) break;  // the file grew while reading: stop
  }
  f.close();
  return true;
}

bool Vim::open_file(const char* arg) {
  path_ = vfs::resolve(ctx_.session.cwd(), arg);
  name_ = arg;
  if (vfs::is_dir(path_)) {
    ctx_.out.printf("vim: %s: Is a directory\r\n", arg);
    return false;
  }
  String virt;
  size_t fsize = 0;
  bool exists = vfs::exists(path_);
  if (exists && vfs::is_virtual(path_)) {
    if (!vfs::read_virtual(path_, virt)) {
      ctx_.out.printf("vim: %s: could not read the file\r\n", arg);
      return false;
    }
    fsize = virt.length();
    readonly_ = true;
  } else if (exists) {
    fsize = vfs::file_size(path_);
  }

  // How big a buffer can we afford right now?
  size_t free_now = hal::heap_free();
  size_t avail = free_now > kReserve ? free_now - kReserve : 0;
  size_t limit = zmin(avail, hal::heap_max_block());
  size_t need = fsize + 1024;
  if (need > limit) {
    ctx_.out.printf(
        "vim: %s: too big for the free memory (file %u KB, room for about %u KB now)\r\n"
        "Close other sessions or programs and try again.\r\n",
        arg, (unsigned)((fsize + 1023) / 1024), (unsigned)(limit / 1024));
    return false;
  }
  size_t slack = zmin(zmax(fsize / 4, 4096), 32 * 1024);
  if (!buf_.init(zmin(limit, fsize + slack))) {
    ctx_.out.printf("vim: %s: not enough memory\r\n", arg);
    return false;
  }

  if (virt.length()) {
    buf_.insert(0, virt.c_str(), virt.length());
  } else if (exists && !load(path_, fsize)) {
    ctx_.out.printf("vim: %s: could not read the whole file\r\n", arg);
    return false;
  }
  if (size() && at(size() - 1) == '\n') buf_.erase(size() - 1, 1);  // the last newline is implied
  lines_ = count_lines_to(size()) + 1;

  if (!exists) msg("\"" + name_ + "\" [New]");
  else
    msg("\"" + name_ + "\"" + (readonly_ ? " [readonly]" : "") + " " + String((unsigned)lines_) + "L, " +
        String((unsigned)fsize) + "B");
  return true;
}

bool Vim::write_file(const String& arg, bool quiet) {
  String target = arg.length() ? vfs::resolve(ctx_.session.cwd(), arg.c_str()) : path_;
  if (!target.length()) {
    msg("E32: No file name", true);
    return false;
  }
  if (vfs::is_virtual(target)) {
    msg("E212: Can't open file for writing: /proc is read-only", true);
    return false;
  }
  if (vfs::is_dir(target)) {
    msg("E502: \"" + target + "\" is a directory", true);
    return false;
  }
  bool is_new = !vfs::exists(target);
  File f = vfs::open(target, "w");
  if (!f) {
    msg("E212: Can't open file for writing", true);
    return false;
  }
  char chunk[256];
  size_t n = size(), i = 0;
  bool ok = true;
  while (i < n && ok) {
    size_t k = 0;
    while (k < sizeof(chunk) && i < n) chunk[k++] = at(i++);
    ok = f.write((const uint8_t*)chunk, k) == k;
  }
  if (ok && n) ok = f.write('\n') == 1;
  f.close();
  if (!ok) {
    msg("E514: Write error (file system full?)", true);
    return false;
  }
  if (!path_.length() || target == path_) {
    path_ = target;
    if (!name_.length()) {
      name_ = arg;
      detect_lang();
      hl_valid_ = false;
      full_ = true;
    }
    modified_ = false;
    readonly_ = false;
  }
  if (!quiet) {
    String shown = arg.length() ? arg : name_;
    msg("\"" + shown + "\" " + (is_new ? "[New] " : "") + String((unsigned)lines_) + "L, " +
        String((unsigned)(n ? n + 1 : 0)) + "B written");
  }
  return true;
}

void Vim::emergency_save() {
  // The connection dropped with unsaved work: keep it next to the file.
  if (!modified_) return;
  String keep = path_;
  path_ = (path_.length() ? path_ : vfs::resolve(ctx_.session.cwd(), "vim")) + ".save";
  write_file("", true);
  path_ = keep;
}

// ------------------------------------------------------------------ motions
size_t Vim::pos_for_col(size_t ls, int want) const {
  size_t le = line_end(ls), p = ls;
  int col = 0;
  while (p < le) {
    size_t nx = next_char(p);
    int w = char_width(at(p), col);
    if (col + w > want) break;
    col += w;
    p = nx;
  }
  if (mode_ == NORMAL && p >= le && le > ls) p = prev_char(le);
  return p;
}

size_t Vim::word_fwd(size_t p, bool big) const {
  size_t n = size();
  if (p >= n) return n;
  int c = cls(at(p), big);
  if (c)
    while (p < n && cls(at(p), big) == c) p++;
  while (p < n && cls(at(p), big) == 0) {
    if (at(p) == '\n' && p + 1 < n && at(p + 1) == '\n') return p + 1;  // stop on an empty line
    p++;
  }
  return p;
}

size_t Vim::word_back(size_t p, bool big) const {
  if (p == 0) return 0;
  p--;
  while (p > 0 && cls(at(p), big) == 0) p--;
  int c = cls(at(p), big);
  while (p > 0 && cls(at(p - 1), big) == c && c != 0) p--;
  return p;
}

size_t Vim::word_end(size_t p, bool big) const {
  size_t n = size();
  if (p + 1 >= n) return p;
  p++;
  while (p < n && cls(at(p), big) == 0) p++;
  if (p >= n) return n - 1;
  int c = cls(at(p), big);
  while (p + 1 < n && cls(at(p + 1), big) == c) p++;
  return p;
}

bool Vim::find_char(int cmd, char ch, long n, size_t& out) const {
  size_t ls = line_start(cur_), le = line_end(cur_), p = cur_;
  bool fwd = cmd == 'f' || cmd == 't';
  for (long i = 0; i < n; i++) {
    for (;;) {
      if (fwd) {
        if (p + 1 >= le) return false;
        p++;
      } else {
        if (p <= ls) return false;
        p--;
      }
      if (at(p) == ch) break;
    }
  }
  if (cmd == 't') p--;
  if (cmd == 'T') p++;
  out = p;
  return true;
}

bool Vim::match_bracket(size_t& out) const {
  static const char kPairs[] = "()[]{}";
  size_t le = line_end(cur_), p = cur_;
  while (p < le && !(at(p) && strchr(kPairs, at(p)))) p++;  // like Vim: the next bracket on the line
  if (p >= le) return false;
  char c = at(p);
  const char* k = strchr(kPairs, c);
  int idx = k - kPairs;
  char open = kPairs[idx & ~1], close = kPairs[idx | 1];
  bool fwd = c == open;
  long depth = 0;
  size_t n = size();
  for (;;) {
    char d = at(p);
    if (d == open) depth += fwd ? 1 : -1;
    else if (d == close) depth += fwd ? -1 : 1;
    if (depth == 0) {
      out = p;
      return true;
    }
    if (fwd) {
      if (++p >= n) return false;
    } else {
      if (p == 0) return false;
      p--;
    }
  }
}

// ------------------------------------------------------------------ cursor
void Vim::set_cursor(size_t p) {
  if (p > size()) p = size();
  cur_ = p;
  cur_line_ = count_lines_to(p);
  if (mode_ == NORMAL) clamp_normal();
  set_want();
}

void Vim::clamp_normal() {
  size_t ls = line_start(cur_), le = line_end(cur_);
  if (cur_ > le) cur_ = le;
  if (cur_ >= le && le > ls) cur_ = prev_char(le);
}

void Vim::move_lines(long delta) {
  size_t p = cur_;
  for (; delta > 0; delta--) {
    size_t le = line_end(p);
    if (le >= size()) break;
    p = le + 1;
    cur_line_++;
  }
  for (; delta < 0; delta++) {
    size_t ls = line_start(p);
    if (ls == 0) break;
    p = line_start(ls - 1);
    cur_line_--;
  }
  cur_ = pos_for_col(line_start(p), want_col_);
}

void Vim::goto_line(long line) {
  if (line < 1) line = 1;
  if ((size_t)line > lines_) line = lines_;
  cur_ = first_nonblank(line_offset(line - 1));
  cur_line_ = line - 1;
  if (mode_ == NORMAL) clamp_normal();
  set_want();
}

// ------------------------------------------------------------------ edits + undo
bool Vim::readonly_check() {
  if (!readonly_) return true;
  msg("E21: Cannot make changes, this file is read-only", true);
  return false;
}

void Vim::touched(size_t pos, bool newlines) {
  modified_ = true;
  if (hl_valid_ && pos < hl_off_) hl_valid_ = false;
  if (pos < top_off_) top_stale_ = true;
  if (newlines) full_ = true;
  else line_dirty_ = true;
}

void Vim::raw_insert(size_t pos, const char* s, size_t n) {
  buf_.insert(pos, s, n);  // only used where the room is known to exist (undo/redo)
  size_t nl = 0;
  for (size_t i = 0; i < n; i++)
    if (s[i] == '\n') nl++;
  lines_ += nl;
  touched(pos, nl > 0);
}

void Vim::raw_erase(size_t pos, size_t n, size_t newlines) {
  buf_.erase(pos, n);
  lines_ -= newlines;
  touched(pos, newlines > 0);
}

bool Vim::ins(size_t pos, const char* s, size_t n) {
  if (!n) return true;
  if (!readonly_check()) return false;
  if (!buf_.insert(pos, s, n)) {
    msg("E342: Out of memory! The file is too big for the free memory: save it with :w", true);
    return false;
  }
  size_t nl = 0;
  for (size_t i = 0; i < n; i++)
    if (s[i] == '\n') nl++;
  lines_ += nl;
  touched(pos, nl > 0);
  String t;
  t.concat(s, n);
  record(true, pos, std::move(t));
  return true;
}

bool Vim::del(size_t pos, size_t n, bool to_register, bool linewise) {
  if (!n) return true;
  if (!readonly_check()) return false;
  String t;
  if (!buf_.copy(pos, n, t)) {
    msg("E342: Out of memory! Too much text to delete at once", true);
    return false;
  }
  if (to_register) {
    String r = linewise && t.endsWith("\n") ? t.substring(0, t.length() - 1) : t;
    if (linewise && t.startsWith("\n") && !t.endsWith("\n")) r = t.substring(1);
    reg_ = r;
    reg_lines_ = linewise;
  }
  size_t nl = 0;
  for (size_t i = 0; i < t.length(); i++)
    if (t[i] == '\n') nl++;
  buf_.erase(pos, n);
  lines_ -= nl;
  touched(pos, nl > 0);
  record(false, pos, std::move(t));
  return true;
}

void Vim::record(bool is_ins, size_t pos, String&& text) {
  if (!pending_.ops.empty()) {
    Op& last = pending_.ops.back();
    if (is_ins && last.ins && pos == last.pos + last.text.length()) {
      last.text += text;
      return;
    }
    if (!is_ins && !last.ins && pos + text.length() == last.pos) {  // backspacing
      text += last.text;
      last.text = std::move(text);
      last.pos = pos;
      return;
    }
    if (!is_ins && !last.ins && pos == last.pos) {  // deleting forward
      last.text += text;
      return;
    }
  }
  pending_.ops.push_back(Op{is_ins, pos, std::move(text)});
}

void Vim::begin_change() {
  if (!pending_.ops.empty()) return;  // an insert session is still open
  pending_.cur_before = cur_;
}

void Vim::end_change() {
  if (pending_.ops.empty()) return;
  pending_.cur_after = cur_;
  for (auto& o : pending_.ops) undo_bytes_ += o.text.length();
  undo_.push_back(std::move(pending_));
  pending_ = Step();
  redo_.clear();
  while (undo_.size() > 1 && (undo_bytes_ > kUndoBudget || undo_.size() > kMaxUndoSteps)) {
    for (auto& o : undo_.front().ops) undo_bytes_ -= o.text.length();
    undo_.erase(undo_.begin());
  }
}

void Vim::undo(long n) {
  long done = 0;
  for (; done < n && !undo_.empty(); done++) {
    Step s = std::move(undo_.back());
    undo_.pop_back();
    for (size_t i = s.ops.size(); i-- > 0;) {
      Op& o = s.ops[i];
      size_t nl = 0;
      for (size_t j = 0; j < o.text.length(); j++)
        if (o.text[j] == '\n') nl++;
      if (o.ins) raw_erase(o.pos, o.text.length(), nl);
      else raw_insert(o.pos, o.text.c_str(), o.text.length());
    }
    for (auto& o : s.ops) undo_bytes_ -= o.text.length();
    set_cursor(s.cur_before);
    redo_.push_back(std::move(s));
  }
  full_ = true;
  top_stale_ = true;
  if (!done) msg("Already at oldest change");
  else msg(String(done) + (done == 1 ? " change" : " changes") + " undone");
}

void Vim::redo(long n) {
  long done = 0;
  for (; done < n && !redo_.empty(); done++) {
    Step s = std::move(redo_.back());
    redo_.pop_back();
    for (auto& o : s.ops) {
      size_t nl = 0;
      for (size_t j = 0; j < o.text.length(); j++)
        if (o.text[j] == '\n') nl++;
      if (o.ins) {
        if (!buf_.insert(o.pos, o.text.c_str(), o.text.length())) {
          msg("E342: Out of memory!", true);
          redo_.clear();
          full_ = true;
          return;
        }
        lines_ += nl;
        touched(o.pos, nl > 0);
      } else {
        raw_erase(o.pos, o.text.length(), nl);
      }
      undo_bytes_ += o.text.length();
    }
    set_cursor(s.cur_after);
    undo_.push_back(std::move(s));
  }
  full_ = true;
  top_stale_ = true;
  if (!done) msg("Already at newest change");
  else msg(String(done) + (done == 1 ? " change" : " changes") + " redone");
}

// ------------------------------------------------------------------ editing commands
void Vim::open_line(bool below) {
  size_t ls = line_start(cur_), le = line_end(cur_);
  String indent;
  for (size_t p = ls; p < le && is_blank(at(p)); p++) indent += at(p);
  if (below) {
    String s = "\n" + indent;
    if (!ins(le, s)) return;
    cur_ = le + s.length();
    cur_line_++;
  } else {
    String s = indent + "\n";
    if (!ins(ls, s)) return;
    cur_ = ls + indent.length();
  }
  start_insert();
}

void Vim::shift_lines(size_t ls, size_t nlines, bool right) {
  full_ = true;  // several lines may change
  for (size_t i = 0; i < nlines; i++) {
    size_t le = line_end(ls);
    if (right) {
      if (le > ls) ins(ls, "    ", kShift);
    } else {
      size_t n = 0;
      if (ls < le && at(ls) == '\t') n = 1;
      else
        while (n < (size_t)kShift && ls + n < le && at(ls + n) == ' ') n++;
      del(ls, n, false);
    }
    le = line_end(ls);
    if (le >= size()) break;
    ls = le + 1;
  }
}

// d c y < > followed by a motion (or doubled: dd cc yy >> <<).
void Vim::op(int which, long count) {
  long count2 = 0;
  int k = read_key(t_);
  while ((k >= '1' && k <= '9') || (k == '0' && count2 > 0)) {
    count2 = count2 * 10 + (k - '0');
    if (count2 > kMaxCount) count2 = kMaxCount;
    k = read_key(t_);
  }
  if (k == kGone) {
    gone_ = true;
    return;
  }
  long n = count * (count2 ? count2 : 1);
  if (n > kMaxCount) n = kMaxCount;

  // ---- line-wise: the operator doubled, or a line motion (j k G gg)
  bool linewise = k == which || k == 'j' || k == 'k' || k == kDown || k == kUp || k == 'G' || k == 'g';
  if (linewise) {
    size_t from_line = cur_line_, to_line = cur_line_;
    if (k == which) to_line = cur_line_ + n - 1;
    else if (k == 'j' || k == kDown) to_line = cur_line_ + n;
    else if (k == 'k' || k == kUp) from_line = cur_line_ >= (size_t)n ? cur_line_ - n : 0;
    else if (k == 'G') to_line = (count2 || count > 1) ? n - 1 : lines_ - 1;
    else {  // gg
      int k2 = read_key(t_);
      if (k2 != 'g') return;
      size_t target = (count2 || count > 1) ? n - 1 : 0;
      if (target < from_line) from_line = target;
      else to_line = target;
    }
    if (to_line >= lines_) to_line = lines_ - 1;
    if (from_line > to_line) {
      size_t t = from_line;
      from_line = to_line;
      to_line = t;
    }
    size_t s = line_offset(from_line);
    size_t e = line_end(s);
    for (size_t l = from_line; l < to_line; l++) e = line_end(e + 1);
    size_t nlines = to_line - from_line + 1;

    if (which == '>' || which == '<') {
      shift_lines(s, nlines, which == '>');
      cur_ = first_nonblank(s);
      cur_line_ = from_line;
      set_want();
      if (nlines > 2) msg(String((unsigned)nlines) + " lines " + (char)which + "ed 1 time");
      return;
    }
    if (which == 'y') {
      String t;
      if (!buf_.copy(s, e - s, t)) {
        msg("E342: Out of memory!", true);
        return;
      }
      reg_ = t;
      reg_lines_ = true;
      cur_ = s;
      cur_line_ = from_line;
      clamp_normal();
      set_want();
      if (nlines > 2) msg(String((unsigned)nlines) + " lines yanked");
      return;
    }
    if (which == 'c') {  // keep the first line's indent, then insert
      size_t keep = first_nonblank(s);
      String t;
      if (!buf_.copy(s, e - s, t)) return;
      if (!del(keep, e - keep, false)) return;
      reg_ = t;
      reg_lines_ = true;
      cur_ = keep;
      cur_line_ = from_line;
      start_insert();
      return;
    }
    // which == 'd'
    size_t ds = s, de = e;
    if (de < size()) de++;        // take the newline after the last line
    else if (ds > 0) ds--;        // last line of the file: take the newline before
    if (!del(ds, de - ds, true, true)) return;
    if (ds < s) {  // we removed the file's last lines: cursor on the new last line
      cur_line_ = from_line > 0 ? from_line - 1 : 0;
      cur_ = first_nonblank(line_start(ds > 0 ? ds : 0));
    } else {
      cur_line_ = from_line;
      cur_ = first_nonblank(ds);
    }
    clamp_normal();
    set_want();
    if (nlines > 2) msg(String((unsigned)nlines) + " fewer lines");
    return;
  }

  // ---- character-wise motions
  size_t a = cur_, b = cur_;
  size_t le = line_end(cur_), ls = line_start(cur_);
  bool inclusive = false;
  switch (k) {
    case 'w':
    case 'W': {
      bool big = k == 'W';
      if (which == 'c' && cls(at(cur_), big) != 0) {  // cw works like ce
        b = cur_;
        for (long i = 0; i < n; i++) b = word_end(b, big);
        inclusive = true;
      } else {
        b = cur_;
        for (long i = 0; i < n; i++) b = word_fwd(b, big);
        if (b > le) b = le;  // dw stops at the end of the line
      }
      break;
    }
    case 'e':
    case 'E':
      for (long i = 0; i < n; i++) b = word_end(b, k == 'E');
      inclusive = true;
      break;
    case 'b':
    case 'B':
      for (long i = 0; i < n; i++) a = word_back(a, k == 'B');
      break;
    case '$':
    case kEnd: b = le; break;
    case '0':
    case kHome: a = ls; break;
    case '^': {
      size_t f = first_nonblank(ls);
      if (f < cur_) a = f;
      else b = f;
      break;
    }
    case 'h':
    case kLeft:
      for (long i = 0; i < n && a > ls; i++) a = prev_char(a);
      break;
    case 'l':
    case kRight:
    case ' ':
      for (long i = 0; i < n && b < le; i++) b = next_char(b);
      break;
    case 'f':
    case 'F':
    case 't':
    case 'T': {
      int ch = read_key(t_);
      if (ch < 32 || ch > 255) return;
      size_t p;
      if (!find_char(k, (char)ch, n, p)) return;
      last_find_cmd_ = k;
      last_find_ch_ = (char)ch;
      if (k == 'f' || k == 't') {
        b = p;
        inclusive = true;
      } else {
        a = p;
      }
      break;
    }
    case '%': {
      size_t p;
      if (!match_bracket(p)) return;
      if (p < cur_) a = p;
      else b = p;
      inclusive = true;
      break;
    }
    default:
      return;  // Esc or an unknown motion cancels the operator
  }
  if (inclusive && b < size()) b = next_char(b);
  if (b <= a) return;

  if (which == '>' || which == '<') {
    size_t first = line_start(a);
    size_t nlines = count_lines_to(b) - count_lines_to(first) + 1;
    shift_lines(first, nlines, which == '>');
    return;
  }
  if (which == 'y') {
    String t;
    if (!buf_.copy(a, b - a, t)) return;
    reg_ = t;
    reg_lines_ = false;
    if (a < cur_) set_cursor(a);
    return;
  }
  bool joined = false;
  for (size_t i = a; i < b; i++)
    if (at(i) == '\n') joined = true;
  if (!del(a, b - a, true)) return;
  if (joined) set_cursor(a);
  else cur_ = a;
  if (which == 'c') {
    start_insert();
  } else {
    clamp_normal();
    set_want();
  }
}

void Vim::put(long n, bool after) {
  if (!reg_.length() && !reg_lines_) {
    msg("E353: Nothing in register \"", true);
    return;
  }
  String text;
  if (reg_lines_) {
    for (long i = 0; i < n; i++) text += after ? "\n" + reg_ : reg_ + "\n";
    size_t pos = after ? line_end(cur_) : line_start(cur_);
    if (!ins(pos, text)) return;
    if (after) {
      cur_ = pos + 1;
      cur_line_++;
    } else {
      cur_ = pos;
    }
    cur_ = first_nonblank(cur_);
  } else {
    for (long i = 0; i < n; i++) text += reg_;
    size_t pos = cur_;
    if (after && cur_ < line_end(cur_)) pos = next_char(cur_);
    if (!ins(pos, text)) return;
    bool nl = text.indexOf('\n') >= 0;
    if (nl) set_cursor(pos);
    else cur_ = prev_char(pos + text.length());
  }
  clamp_normal();
  set_want();
}

void Vim::join(long times) {
  for (long i = 0; i < times; i++) {
    size_t le = line_end(cur_);
    if (le >= size()) {
      if (i == 0) msg("Can't join: this is the last line");
      break;
    }
    size_t q = le + 1, n = size();
    while (q < n && is_blank(at(q))) q++;
    bool blank_cur = le == line_start(cur_);
    bool next_empty = q >= n || at(q) == '\n';
    bool add_space = !blank_cur && !next_empty && at(q) != ')';
    if (!del(le, q - le, false)) return;
    if (add_space && !ins(le, " ", 1)) return;
    cur_ = le;
  }
  clamp_normal();
  set_want();
}

void Vim::search(bool back, const String& q, bool from_cmd) {
  if (!q.length()) {
    msg("E35: No previous regular expression", true);
    return;
  }
  size_t n = size();
  if (n == 0) return;
  bool wrapped = false;
  size_t p = cur_;
  for (size_t step = 0; step <= n; step++) {
    if (back) {
      if (p == 0) {
        p = n - 1;
        wrapped = true;
      } else {
        p--;
      }
    } else {
      p++;
      if (p >= n) {
        p = 0;
        wrapped = true;
      }
    }
    if (match_at(p, q)) {
      set_cursor(p);
      if (wrapped) msg(back ? "search hit TOP, continuing at BOTTOM" : "search hit BOTTOM, continuing at TOP", true);
      else if (from_cmd) msg(String(back ? "?" : "/") + q);
      return;
    }
  }
  msg("E486: Pattern not found: " + q, true);
}

// ------------------------------------------------------------------ ex commands
bool Vim::read_cmdline(char prefix, String& text) {
  text = "";
  for (;;) {
    move(t_, rows_, 1);
    t_.write(prefix);
    t_.print(text.length() > (size_t)(cols_ - 2) ? text.substring(text.length() - (cols_ - 2)) : text);
    clear_line(t_);
    cursor(t_, true);
    int k = read_key(t_);
    if (k == kGone) {
      gone_ = true;
      return false;
    }
    if (k == kEnter) return true;
    if (k == kEscape || k == ctrl('c')) return false;
    if (k == kBackspace || k == ctrl('h')) {
      if (!text.length()) return false;
      text.remove(text.length() - 1);
    } else if (k == kUp) {
      text = prefix == ':' ? last_cmd_ : last_search_;
    } else if (k == ctrl('u')) {
      text = "";
    } else if (k >= 32 && k < 256 && k != 127 && text.length() < 200) {
      text += (char)k;
    }
  }
}

bool Vim::substitute(size_t from_line, size_t to_line, const String& rest) {
  // rest = "/pattern/replacement/flags" (any delimiter). Plain text, not regex.
  if (rest.length() < 2) {
    msg("E486: usage :s/old/new/  or  :%s/old/new/g", true);
    return false;
  }
  char d = rest[0];
  int p1 = rest.indexOf(d, 1);
  String pat = p1 < 0 ? rest.substring(1) : rest.substring(1, p1);
  String rep, flags;
  if (p1 >= 0) {
    int p2 = rest.indexOf(d, p1 + 1);
    rep = p2 < 0 ? rest.substring(p1 + 1) : rest.substring(p1 + 1, p2);
    if (p2 >= 0) flags = rest.substring(p2 + 1);
  }
  if (!pat.length()) pat = last_search_;
  if (!pat.length()) {
    msg("E35: No previous regular expression", true);
    return false;
  }
  last_search_ = pat;
  bool global = flags.indexOf('g') >= 0;
  size_t subs = 0, changed_lines = 0, last_ls = 0, last_line = from_line;
  size_t ls = line_offset(from_line);
  for (size_t l = from_line; l <= to_line && l < lines_; l++) {
    size_t le = line_end(ls);
    size_t p = ls;
    bool hit = false;
    while (p + pat.length() <= le) {
      if (match_at(p, pat)) {
        if (!del(p, pat.length(), false) || !ins(p, rep)) {
          full_ = true;
          return false;
        }
        le = le - pat.length() + rep.length();
        p += rep.length();
        subs++;
        hit = true;
        if (!global) break;
      } else {
        p++;
      }
    }
    if (hit) {
      changed_lines++;
      last_ls = ls;
      last_line = l;
    }
    if (le >= size()) break;
    ls = le + 1;
  }
  if (!subs) {
    msg("E486: Pattern not found: " + pat, true);
    return false;
  }
  cur_ = first_nonblank(last_ls);
  cur_line_ = last_line;
  top_stale_ = true;
  full_ = true;
  clamp_normal();
  set_want();
  if (subs > 1 || changed_lines > 1)
    msg(String((unsigned)subs) + " substitution" + (subs == 1 ? "" : "s") + " on " +
        String((unsigned)changed_lines) + " line" + (changed_lines == 1 ? "" : "s"));
  return true;
}

void Vim::ex(String c) {
  c.trim();
  if (!c.length()) return;
  last_cmd_ = c;

  // range: %  or  N  or  N,M  (then usually a command such as s)
  size_t r1 = cur_line_, r2 = cur_line_;
  size_t i = 0;
  bool has_range = false;
  auto number = [&](size_t& out) -> bool {
    if (i < c.length() && c[i] == '$') {
      out = lines_ - 1;
      i++;
      return true;
    }
    if (i < c.length() && c[i] == '.') {
      out = cur_line_;
      i++;
      return true;
    }
    if (i >= c.length() || !isdigit((unsigned char)c[i])) return false;
    long v = 0;
    while (i < c.length() && isdigit((unsigned char)c[i])) v = v * 10 + (c[i++] - '0');
    out = v > 0 ? v - 1 : 0;
    return true;
  };
  if (c[0] == '%') {
    r1 = 0;
    r2 = lines_ - 1;
    i = 1;
    has_range = true;
  } else if (number(r1)) {
    r2 = r1;
    has_range = true;
    if (i < c.length() && c[i] == ',') {
      i++;
      if (!number(r2)) r2 = r1;
    }
  }
  String rest = c.substring(i);
  rest.trim();
  if (has_range && !rest.length()) {  // :42  or  :$
    goto_line((long)r2 + 1);
    return;
  }
  // command word
  size_t w = 0;
  while (w < rest.length() && isalpha((unsigned char)rest[w])) w++;
  String cmd = rest.substring(0, w);
  bool bang = w < rest.length() && rest[w] == '!';
  String arg = rest.substring(w + (bang ? 1 : 0));
  arg.trim();

  if ((cmd == "s" || cmd == "substitute") && w < rest.length()) {
    substitute(zmin(r1, r2), zmax(r1, r2), rest.substring(w));
    return;
  }
  if (cmd == "w" || cmd == "write" || cmd == "wa") {
    write_file(arg);
    return;
  }
  if (cmd == "wq" || cmd == "x" || cmd == "xit" || cmd == "exit" || cmd == "wqa" || cmd == "xa") {
    bool need = cmd.startsWith("wq") || modified_ || arg.length();
    if (need && !write_file(arg)) return;
    quit_ = true;
    return;
  }
  if (cmd == "q" || cmd == "quit" || cmd == "qa" || cmd == "qall") {
    if (modified_ && !bang) {
      msg("E37: No write since last change (add ! to override)", true);
      return;
    }
    quit_ = true;
    return;
  }
  if (cmd == "set" || cmd == "se") {
    if (arg == "nu" || arg == "number") number_ = true;
    else if (arg == "nonu" || arg == "nonumber") number_ = false;
    else if (arg == "et" || arg == "expandtab") expandtab_ = true;
    else if (arg == "noet" || arg == "noexpandtab") expandtab_ = false;
    else if (arg == "" || arg == "all")
      msg(String(number_ ? "  number" : "  nonumber") + (expandtab_ ? "  expandtab" : "  noexpandtab") +
          (syntax_ ? "  syntax=on" : "  syntax=off") + "  tabstop=4");
    else msg("E518: Unknown option: " + arg, true);
    full_ = true;
    return;
  }
  if (cmd == "syntax" || cmd == "syn") {
    if (arg == "off") {
      syntax_ = false;
    } else if (arg == "on" || arg == "enable" || arg == "") {
      if (!colors_available_) {
        msg("Colours need the vim-colors package: apt install vim-colors", true);
        return;
      }
      syntax_ = true;
      if (!lang_) msg("No colours for this kind of file");
    } else {
      msg("E410: Use :syntax on  or  :syntax off", true);
      return;
    }
    hl_valid_ = false;
    full_ = true;
    return;
  }
  if (cmd == "noh" || cmd == "nohlsearch") return;
  if (cmd == "h" || cmd == "help") {
    show_help();
    return;
  }
  msg("E492: Not an editor command: " + c, true);
}

void Vim::show_help() {
  clear(t_);
  t_.print(
      "\x1b[7m MiniLinux vim help \x1b[0m   (MiniLinux's own vim-style editor, not the real Vim)\r\n\r\n"
      " Modes: NORMAL (keys are commands) and INSERT (keys type text). Esc = back to NORMAL.\r\n\r\n"
      " Move     h j k l / arrows   w b e  words   0 ^ $  line start/end   gg G  top/bottom\r\n"
      "          42G or :42 line 42   Ctrl-F Ctrl-B page   Ctrl-D Ctrl-U half page   %  bracket\r\n"
      "          f x / t x  to char x (; , repeat)\r\n"
      " Insert   i a  before/after   I A  line start/end   o O  new line below/above\r\n"
      " Delete   x  char   dd  line   dw  word   D  to end   d$ d0 dG dgg  (counts: 3dd)\r\n"
      " Change   cw  word   cc  line   C  to end   s  char   r x  replace   ~  case   J  join\r\n"
      " Copy     yy  line   yw  word   p P  paste after/before   >> <<  indent\r\n"
      " Undo     u  undo   Ctrl-R  redo\r\n"
      " Search   /text  ?text  n N   * #  word under cursor   (plain text, no regex)\r\n"
      " Files    :w  save   :w NAME   :q  quit   :q!  quit without saving   :wq :x ZZ\r\n"
      " Other    :%s/old/new/g  replace   :set nu / nonu  numbers   :syntax on / off\r\n"
      "          :set et / noet  Tab inserts spaces / a tab   Ctrl-G  file info\r\n\r\n"
      " Long lines scroll sideways. No visual mode, macros or . repeat.\r\n\r\n"
      " Press any key to go back.");
  int k = read_key(t_);
  if (k == kGone) gone_ = true;
  full_ = true;
}

void Vim::file_info() {
  String n = name_.length() ? "\"" + name_ + "\"" : String("[No Name]");
  if (modified_) n += " [Modified]";
  if (readonly_) n += " [readonly]";
  unsigned pct = lines_ ? (unsigned)((cur_line_ + 1) * 100 / lines_) : 0;
  msg(n + " " + String((unsigned)lines_) + " line" + (lines_ == 1 ? "" : "s") + " --" + String(pct) +
      "%--  " + String((unsigned)size()) + " bytes, buffer " + String((unsigned)(buf_.capacity() / 1024)) +
      " KB, free heap " + String((unsigned)(hal::heap_free() / 1024)) + " KB");
}

// ------------------------------------------------------------------ key handling
void Vim::insert_key(int k) {
  switch (k) {
    case kEscape:
    case ctrl('c'):
      mode_ = NORMAL;
      if (cur_ > line_start(cur_)) cur_ = prev_char(cur_);
      clamp_normal();
      set_want();
      end_change();
      line_dirty_ = true;
      return;
    case kEnter: {
      size_t ls = line_start(cur_);
      String s = "\n";
      for (size_t p = ls; p < cur_ && is_blank(at(p)); p++) s += at(p);  // keep the indent
      if (!ins(cur_, s)) return;
      cur_ += s.length();
      cur_line_++;
      break;
    }
    case kBackspace:
    case ctrl('h'):
      if (cur_ > 0) {
        size_t p = prev_char(cur_);
        bool nl = at(p) == '\n';
        if (!del(p, cur_ - p, false)) return;
        cur_ = p;
        if (nl) cur_line_--;
      }
      break;
    case kDelete:
      if (cur_ < size()) del(cur_, next_char(cur_) - cur_, false);
      break;
    case ctrl('w'): {
      size_t ls = line_start(cur_), p = cur_;
      while (p > ls && is_blank(at(p - 1))) p--;
      if (p > ls) {
        int c = cls(at(p - 1), false);
        while (p > ls && cls(at(p - 1), false) == c) p--;
      }
      if (p < cur_ && del(p, cur_ - p, false)) cur_ = p;
      break;
    }
    case '\t':
      if (expandtab_) {
        int col = col_of(cur_);
        int n = kTabStop - col % kTabStop;
        if (ins(cur_, "    ", n)) cur_ += n;
      } else if (ins(cur_, "\t", 1)) {
        cur_++;
      }
      break;
    case kLeft:
      if (cur_ > line_start(cur_)) cur_ = prev_char(cur_);
      break;
    case kRight:
      if (cur_ < line_end(cur_)) cur_ = next_char(cur_);
      break;
    case kUp: move_lines(-1); return;
    case kDown: move_lines(1); return;
    case kHome: cur_ = line_start(cur_); break;
    case kEnd: cur_ = line_end(cur_); break;
    case kPageUp: move_lines(-(text_rows() - 2)); return;
    case kPageDown: move_lines(text_rows() - 2); return;
    default:
      if ((k >= 32 && k < 127) || (k >= 128 && k < 256)) {
        char c = (char)k;
        if (ins(cur_, &c, 1)) cur_++;
      }
      break;
  }
  set_want();
}

void Vim::normal(int k) {
  long count = 0;
  while ((k >= '1' && k <= '9') || (k == '0' && count > 0)) {
    count = count * 10 + (k - '0');
    if (count > kMaxCount) count = kMaxCount;
    k = read_key(t_);
    if (k == kGone) {
      gone_ = true;
      return;
    }
  }
  long n = count ? count : 1;
  size_t ls = line_start(cur_), le = line_end(cur_);
  bool keep_want = false;

  switch (k) {
    // ---- movement
    case 'h':
    case kLeft:
    case kBackspace:
    case ctrl('h'):
      for (long i = 0; i < n && cur_ > ls; i++) cur_ = prev_char(cur_);
      break;
    case 'l':
    case kRight:
    case ' ':
      for (long i = 0; i < n; i++) {
        size_t nx = next_char(cur_);
        if (nx >= le) break;
        cur_ = nx;
      }
      break;
    case 'j':
    case kDown:
    case ctrl('n'):
      move_lines(n);
      keep_want = true;
      break;
    case 'k':
    case kUp:
    case ctrl('p'):
      move_lines(-n);
      keep_want = true;
      break;
    case kEnter:
    case '+':
      move_lines(n);
      cur_ = first_nonblank(line_start(cur_));
      break;
    case '-':
      move_lines(-n);
      cur_ = first_nonblank(line_start(cur_));
      break;
    case '0':
    case kHome: cur_ = ls; break;
    case '^': cur_ = first_nonblank(ls); break;
    case '$':
    case kEnd:
      if (n > 1) move_lines(n - 1);
      cur_ = line_end(cur_);
      clamp_normal();
      want_col_ = 1 << 30;
      keep_want = true;
      break;
    case 'w':
    case 'W':
      for (long i = 0; i < n; i++) cur_ = word_fwd(cur_, k == 'W');
      if (cur_ >= size() && size()) cur_ = size() - 1;
      cur_line_ = count_lines_to(cur_);
      break;
    case 'b':
    case 'B':
      for (long i = 0; i < n; i++) cur_ = word_back(cur_, k == 'B');
      cur_line_ = count_lines_to(cur_);
      break;
    case 'e':
    case 'E':
      for (long i = 0; i < n; i++) cur_ = word_end(cur_, k == 'E');
      cur_line_ = count_lines_to(cur_);
      break;
    case 'G': goto_line(count ? count : (long)lines_); break;
    case 'g': {
      int k2 = read_key(t_);
      if (k2 == kGone) {
        gone_ = true;
        return;
      }
      if (k2 == 'g') goto_line(count ? count : 1);
      break;
    }
    case ctrl('f'):
    case kPageDown:
      move_lines((long)(text_rows() - 2) * n);
      top_off_ = line_start(cur_);
      top_line_ = cur_line_;
      full_ = true;
      keep_want = true;
      break;
    case ctrl('b'):
    case kPageUp:
      move_lines(-(long)(text_rows() - 2) * n);
      keep_want = true;
      break;
    case ctrl('d'):
      move_lines(text_rows() / 2);
      keep_want = true;
      break;
    case ctrl('u'):
      move_lines(-(text_rows() / 2));
      keep_want = true;
      break;
    case '%': {
      size_t p;
      if (match_bracket(p)) set_cursor(p);
      break;
    }
    case 'f':
    case 'F':
    case 't':
    case 'T': {
      int ch = read_key(t_);
      if (ch == kGone) {
        gone_ = true;
        return;
      }
      if (ch < 32 || ch > 255) break;
      last_find_cmd_ = k;
      last_find_ch_ = (char)ch;
      size_t p;
      if (find_char(k, (char)ch, n, p)) cur_ = p;
      break;
    }
    case ';':
    case ',': {
      if (!last_find_cmd_) break;
      int c = last_find_cmd_;
      if (k == ',') c = c == 'f' ? 'F' : c == 'F' ? 'f' : c == 't' ? 'T' : 't';
      size_t p;
      if (find_char(c, last_find_ch_, n, p)) cur_ = p;
      break;
    }

    // ---- insert
    case 'i':
    case kInsert: start_insert(); break;
    case 'a':
      if (cur_ < le) cur_ = next_char(cur_);
      start_insert();
      break;
    case 'I':
      cur_ = first_nonblank(ls);
      start_insert();
      break;
    case 'A':
      cur_ = le;
      start_insert();
      break;
    case 'o': open_line(true); break;
    case 'O': open_line(false); break;

    // ---- delete / change / copy
    case 'x':
    case kDelete: {
      size_t e = cur_;
      for (long i = 0; i < n && e < le; i++) e = next_char(e);
      del(cur_, e - cur_, true);
      break;
    }
    case 'X': {
      size_t s = cur_;
      for (long i = 0; i < n && s > ls; i++) s = prev_char(s);
      if (del(s, cur_ - s, true)) cur_ = s;
      break;
    }
    case 'D':
      del(cur_, le - cur_, true);
      break;
    case 'C':
      if (del(cur_, le - cur_, true)) start_insert();
      break;
    case 's': {
      size_t e = cur_;
      for (long i = 0; i < n && e < le; i++) e = next_char(e);
      if (del(cur_, e - cur_, true)) start_insert();
      break;
    }
    case 'S': {
      size_t f = first_nonblank(ls);
      if (del(f, le - f, true)) {
        cur_ = f;
        start_insert();
      }
      break;
    }
    case 'd':
    case 'c':
    case 'y':
    case '>':
    case '<':
      op(k, n);
      keep_want = true;  // op() sets it
      break;
    case 'Y': {
      String t;
      size_t e = le;
      for (long i = 1; i < n && e < size(); i++) e = line_end(e + 1);
      if (buf_.copy(ls, e - ls, t)) {
        reg_ = t;
        reg_lines_ = true;
      }
      break;
    }
    case 'p': put(n, true); break;
    case 'P': put(n, false); break;
    case 'J': join(n > 2 ? n - 1 : 1); break;
    case 'r': {
      int ch = read_key(t_);
      if (ch == kGone) {
        gone_ = true;
        return;
      }
      if (ch == kEnter) ch = '\n';
      if ((ch < 32 && ch != '\n') || ch > 255 || ch == 127) break;
      size_t e = cur_;
      long i = 0;
      for (; i < n && e < le; i++) e = next_char(e);
      if (i < n || cur_ >= le) break;  // not enough characters: do nothing, like Vim
      String rep;
      for (long j = 0; j < n; j++) rep += (char)ch;
      if (del(cur_, e - cur_, false) && ins(cur_, rep)) {
        if (ch == '\n') set_cursor(cur_ + rep.length());
        else cur_ += rep.length() - 1;
      }
      break;
    }
    case '~': {
      for (long i = 0; i < n && cur_ < le; i++) {
        char c = at(cur_);
        char d = isupper((unsigned char)c) ? tolower(c) : islower((unsigned char)c) ? toupper(c) : c;
        if (d != c) {
          del(cur_, 1, false);
          ins(cur_, &d, 1);
        }
        size_t nx = next_char(cur_);
        if (nx >= le) break;
        cur_ = nx;
      }
      break;
    }
    case 'u': undo(n); break;
    case ctrl('r'): redo(n); break;

    // ---- search
    case '/':
    case '?': {
      String q;
      if (!read_cmdline((char)k, q)) {
        full_ = true;
        break;
      }
      if (q.length()) last_search_ = q;
      last_back_ = k == '?';
      for (long i = 0; i < n; i++) search(last_back_, last_search_, true);
      break;
    }
    case 'n':
      for (long i = 0; i < n; i++) search(last_back_, last_search_, true);
      break;
    case 'N':
      for (long i = 0; i < n; i++) search(!last_back_, last_search_, true);
      break;
    case '*':
    case '#': {
      size_t s = cur_, e = cur_;
      if (!is_word(at(cur_))) break;
      while (s > ls && is_word(at(s - 1))) s--;
      while (e < le && is_word(at(e))) e++;
      String w;
      buf_.copy(s, e - s, w);
      last_search_ = w;
      last_back_ = k == '#';
      cur_ = s;
      search(last_back_, w, true);
      break;
    }

    // ---- files and the rest
    case ':': {
      String c;
      bool ok = read_cmdline(':', c);
      full_ = true;
      if (ok) ex(c);
      break;
    }
    case 'Z': {
      int k2 = read_key(t_);
      if (k2 == kGone) {
        gone_ = true;
        return;
      }
      if (k2 == 'Z') {
        if (!modified_ || write_file("")) quit_ = true;
      } else if (k2 == 'Q') {
        quit_ = true;
      }
      break;
    }
    case ctrl('g'): file_info(); break;
    case ctrl('l'):
      term::size(t_, rows_, cols_);
      full_ = true;
      break;
    case ctrl('c'): msg("Type  :q!  and press Enter to quit without saving"); break;
    case 'v':
    case 'V':
    case ctrl('v'): msg("Visual mode is not supported in MiniLinux vim (try d with a motion)", true); break;
    case '.': msg(". (repeat) is not supported in MiniLinux vim", true); break;
    case 'q': msg("Macros are not supported in MiniLinux vim (quit with :q)", true); break;
    default: break;
  }
  if (mode_ == NORMAL) clamp_normal();
  if (!keep_want) set_want();
}

// ------------------------------------------------------------------ screen
uint8_t Vim::state_at(size_t target) {
  size_t off = 0;
  uint8_t st = ST_NORMAL;
  if (hl_valid_ && hl_off_ <= target) {
    off = hl_off_;
    st = hl_state_;
  }
  while (off < target) {
    size_t le = line_end(off);
    Hl h(buf_, lang_, st);
    for (size_t p = off; p < le; p++) h.step(p, le);
    st = h.state();
    off = le + 1;
  }
  hl_valid_ = true;
  hl_off_ = target;
  hl_state_ = st;
  return st;
}

void Vim::scroll() {
  int tr = text_rows();
  if (top_stale_ || cur_line_ < top_line_) {
    // keep the cursor on the same screen row if we can; centre big jumps
    size_t row = 0;
    if (top_stale_ && cur_line_ >= top_line_) row = zmin(cur_line_ - top_line_, tr - 1);
    else if (!top_stale_ && top_line_ - cur_line_ > (size_t)tr) row = tr / 2;
    size_t p = line_start(cur_);
    size_t back = 0;
    while (back < row && p > 0) {
      p = line_start(p - 1);
      back++;
    }
    top_off_ = p;
    top_line_ = cur_line_ - back;
    top_stale_ = false;
    full_ = true;
  } else if (cur_line_ >= top_line_ + tr) {
    size_t d = cur_line_ - (top_line_ + tr - 1);
    if (d > (size_t)tr) {  // a big jump: centre the cursor line
      size_t p = line_start(cur_), back = 0;
      while (back < (size_t)tr / 2 && p > 0) {
        p = line_start(p - 1);
        back++;
      }
      top_off_ = p;
      top_line_ = cur_line_ - back;
    } else {
      for (size_t i = 0; i < d; i++) {
        top_off_ = line_end(top_off_) + 1;
        top_line_++;
      }
    }
    full_ = true;
  }
  int w = text_width();
  int col = col_of(cur_);
  if (col < leftcol_) {
    leftcol_ = imax(0, col - w / 4);
    full_ = true;
  } else if (col >= leftcol_ + w) {
    leftcol_ = col - w + w / 4 + 1;
    full_ = true;
  }
}

uint8_t Vim::draw_line(int row, size_t ls, size_t ln, uint8_t st) {
  char tmp[24];
  snprintf(tmp, sizeof(tmp), "\x1b[%d;1H", row + 1);
  out(tmp);
  if (numw_) {
    snprintf(tmp, sizeof(tmp), "%*u ", numw_ - 1, (unsigned)(ln + 1));
    out("\x1b[93m");
    out(tmp);
    out("\x1b[0m");
  }
  size_t le = line_end(ls);
  int w = text_width(), right = leftcol_ + w;
  int col = 0;
  uint8_t shown = C_NORMAL;
  bool colours = syntax_ && lang_;
  Hl h(buf_, lang_ ? lang_ : &kC, st);
  bool lead_shown = false;
  for (size_t p = ls; p < le; p++) {
    char c = at(p);
    uint8_t cls = colours ? h.step(p, le) : C_NORMAL;
    if (col >= right) {
      if (!colours) break;  // nothing more to draw; colours still need the line's end state
      continue;
    }
    int cw = char_width(c, col);
    if (cw == 0) {  // UTF-8 continuation byte: goes with its lead byte
      if (lead_shown) out(c);
      continue;
    }
    lead_shown = false;
    if (col + cw > right) {
      col = right;
      continue;
    }
    if (col + cw <= leftcol_) {
      col += cw;
      continue;
    }
    if (cls != shown) {
      if (shown == C_TITLE) out("\x1b[0m");
      out(kSgr[cls]);
      shown = cls;
    }
    int vis = col < leftcol_ ? col + cw - leftcol_ : cw;  // a tab cut by the left edge
    if (c == '\t') {
      for (int i = 0; i < vis; i++) out(' ');
    } else if ((unsigned char)c < 32 || c == 127) {
      out("\x1b[94m");
      if (vis == 2) out('^');
      out(c == 127 ? '?' : (char)(c + '@'));
      out(kSgr[shown]);
    } else if (col < leftcol_) {
      out(' ');
    } else {
      out(c);
      lead_shown = (unsigned char)c >= 0xC0;
    }
    col += cw;
  }
  if (shown != C_NORMAL) out("\x1b[0m");
  out("\x1b[K");
  return colours ? h.state() : ST_NORMAL;
}

void Vim::draw_rows(int row, size_t off, size_t ln, uint8_t st) {
  int tr = text_rows();
  bool more = true;
  for (int r = row; r < tr; r++) {
    if ((size_t)r < row_state_.size()) row_state_[r] = st;
    if (more) {
      st = draw_line(r, off, ln, st);
      size_t le = line_end(off);
      if (le >= size()) more = false;
      off = le + 1;
      ln++;
    } else {
      char tmp[24];
      snprintf(tmp, sizeof(tmp), "\x1b[%d;1H", r + 1);
      out(tmp);
      out("\x1b[94m~\x1b[0m\x1b[K");
    }
  }
}

void Vim::draw_last_line() {
  char tmp[48];
  snprintf(tmp, sizeof(tmp), "\x1b[%d;1H\x1b[K", rows_);
  out(tmp);
  int used = 0;
  if (msg_.length()) {
    // a long message takes the whole line (the ruler is then left out, like Vim)
    String m = msg_.length() > (size_t)(cols_ - 1) ? msg_.substring(0, cols_ - 1) : msg_;
    if (msg_err_) out("\x1b[97;41m");
    out(m.c_str());
    if (msg_err_) out("\x1b[0m");
    used = m.length();
  } else if (mode_ == INSERT) {
    out("\x1b[1m-- INSERT --\x1b[0m");
    used = 12;
  }
  // ruler: line,column and where we are in the file
  int tr = text_rows();
  char where[8];
  if (lines_ <= (size_t)tr) strcpy(where, "All");
  else if (top_line_ == 0) strcpy(where, "Top");
  else if (top_line_ + tr >= lines_) strcpy(where, "Bot");
  else snprintf(where, sizeof(where), "%u%%", (unsigned)(top_line_ * 100 / (lines_ - tr)));
  char ruler[40];
  int n = snprintf(ruler, sizeof(ruler), "%u,%d", (unsigned)(cur_line_ + 1), col_of(cur_) + 1);
  int at_col = imax(used + 2, cols_ - 18);
  if (at_col + 18 <= cols_ + 1) {
    snprintf(tmp, sizeof(tmp), "\x1b[%d;%dH", rows_, at_col);
    out(tmp);
    out(ruler);
    for (int i = n; i < 14; i++) out(' ');
    out(where);
  }
}

void Vim::draw() {
  int nw = 0;
  if (number_) {
    nw = 1;
    for (size_t v = lines_; v >= 10; v /= 10) nw++;
    nw = imax(nw, 3) + 1;
  }
  if (nw != numw_) {
    numw_ = nw;
    full_ = true;
  }
  if ((int)row_state_.size() != text_rows()) {
    row_state_.assign(text_rows(), 0);
    full_ = true;
  }
  scroll();
  out("\x1b[?25l");
  bool colours = syntax_ && lang_;
  if (full_) {
    uint8_t st = colours ? state_at(top_off_) : ST_NORMAL;
    draw_rows(0, top_off_, top_line_, st);
  } else if (line_dirty_) {
    int row = (int)(cur_line_ - top_line_);
    size_t ls = line_start(cur_);
    uint8_t end = draw_line(row, ls, cur_line_, row_state_[row]);
    // a changed line can open or close a comment: then redraw what follows
    if (colours && row + 1 < text_rows() && row_state_[row + 1] != end && line_end(ls) < size())
      draw_rows(row + 1, line_end(ls) + 1, cur_line_ + 1, end);
  }
  full_ = false;
  line_dirty_ = false;
  draw_last_line();
  char tmp[40];
  int row = (int)(cur_line_ - top_line_) + 1;
  int col = col_of(cur_) - leftcol_ + numw_ + 1;
  snprintf(tmp, sizeof(tmp), "\x1b[%d;%dH\x1b[?25h", row, imax(1, col));
  out(tmp);
  flush();
}

// ------------------------------------------------------------------ main loop
int Vim::run(int argc, char** argv) {
  if (argc > 2) {
    ctx_.out.print("usage: vim [FILE]\r\n");
    return 1;
  }
  if (argc == 2) {
    if (!open_file(argv[1])) return 1;
  } else {
    size_t free_now = hal::heap_free();
    size_t cap = zmin(16 * 1024, free_now > kReserve ? free_now - kReserve : 0);
    if (cap < 1024 || !buf_.init(cap)) {
      ctx_.out.print("vim: not enough memory\r\n");
      return 1;
    }
  }
  detect_lang();

  term::size(t_, rows_, cols_);
  if (rows_ < 3) rows_ = 3;
  alt_screen(t_, true);
  clear(t_);

  while (!quit_) {
    draw();
    int k = read_key(t_);
    if (k == kGone) gone_ = true;
    if (gone_) {
      emergency_save();
      return 1;
    }
    if (k == kNone) continue;
    msg_ = "";
    if (mode_ == INSERT) {
      insert_key(k);
    } else {
      begin_change();
      normal(k);
      if (mode_ == NORMAL) end_change();
    }
    if (gone_) {
      emergency_save();
      return 1;
    }
  }
  alt_screen(t_, false);
  cursor(t_, true);
  return 0;
}

}  // namespace

int cmd_vim(Context& ctx, int argc, char** argv) {
  const pkg::Package* colors = pkg::find("vim-colors");
  bool with_colors = colors && pkg::installed(colors);
  Vim* editor = new Vim(ctx, with_colors);  // keep the big object off the small loop stack
  int rc = editor->run(argc, argv);
  delete editor;
  return rc;
}
