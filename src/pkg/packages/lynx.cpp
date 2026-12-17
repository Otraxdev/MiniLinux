// lynx-lite: a small text-mode web browser. Pages are shown as text with
// numbered links; type a number and Enter to follow one. MiniLinux's own
// program, inspired by Lynx; no images, CSS or JavaScript.
#include <stdlib.h>
#include <string.h>

#include <memory>
#include <string>
#include <vector>

#include "../../shell/session.h"
#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "html_text.h"
#include "http.h"
#include "list.h"

namespace {

using namespace term;

constexpr size_t kMaxText = 48 * 1024;  // text kept per page (one allocation)
constexpr size_t kMaxHistory = 20;
const char kAgent[] = "Lynx-lite/1.0 (MiniLinux; ESP32) libwww-FM/2.14";
const char kStartUrl[] = "about:start";

const char kStartPage[] =
    "<title>lynx-lite start page</title>"
    "<h1>lynx-lite</h1>"
    "<p>A text web browser for MiniLinux. Pages are shown as text: no images, no JavaScript.</p>"
    "<h2>Keys</h2><ul>"
    "<li>Up/Down, PgUp/PgDn, Space: scroll. Home/End: top and bottom.</li>"
    "<li>Type a link number, then Enter, to follow that link.</li>"
    "<li>g: go to a URL or file. s: search the web. l: list this page's links.</li>"
    "<li>Left or u: back. r: reload. =: show the address. q: quit.</li></ul>"
    "<h2>Try</h2><ul>"
    "<li><a href=\"https://lite.duckduckgo.com/lite/\">DuckDuckGo Lite</a> (search)</li>"
    "<li><a href=\"https://text.npr.org/\">NPR text-only news</a></li>"
    "<li><a href=\"https://lite.cnn.com/\">CNN Lite</a></li>"
    "<li><a href=\"https://en.m.wikipedia.org/wiki/ESP32\">Wikipedia: ESP32</a></li>"
    "<li><a href=\"https://news.ycombinator.com/\">Hacker News</a></li>"
    "<li><a href=\"https://www.gnu.org/\">GNU</a></li></ul>"
    "<p>Pages with more than 48 KB of text are cut off. Sites that need JavaScript will look empty.</p>";

struct FreeDeleter {
  void operator()(char* p) const { free(p); }
};

// Text plus the display lines that slice it.
struct Doc {
  std::unique_ptr<char, FreeDeleter> text;
  std::vector<html::Line> lines;
  const char* data() const { return text ? text.get() : ""; }
};

struct Page {
  String url;
  String title;
  Doc doc;
  std::vector<String> links;
  String note;  // shown in the status line after loading
};

// Puts a display line into `out` (indentation + text, heading marker kept).
void line_text(const Doc& d, const html::Line& l, std::string& out) {
  out.clear();
  if (l.heading) out += html::kHeading;
  out.append(l.indent, ' ');
  out.append(d.data() + l.off, l.len);
}

String url_encode(const String& s) {
  String out;
  for (size_t i = 0; i < s.length(); i++) {
    unsigned char c = s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else if (c == ' ') {
      out += '+';
    } else {
      char b[4];
      snprintf(b, sizeof(b), "%%%02X", c);
      out += b;
    }
  }
  return out;
}

// What the user typed -> URL. Paths of existing files become file:// URLs.
String to_url(Context& ctx, const char* input) {
  String in = input;
  in.trim();
  if (in == kStartUrl || in.startsWith("file://") || in.indexOf("://") > 0) return in;
  String path = vfs::resolve(ctx.session.cwd(), in.c_str());
  // Looks like a path, or names a file that exists: open it as a file.
  if (in.startsWith("/") || in.startsWith("./") || in.startsWith("../") || in.startsWith("~") ||
      vfs::exists(path))
    return "file://" + path;
  return http::fix_url(in.c_str());
}

// Fetches and converts a page. On failure returns false with `error` set.
bool load(Context& ctx, const String& url, int width, Page& page, String& error) {
  html::TextSink sink(url, kMaxText);
  int code = 200;
  String final_url = url;
  if (url == kStartUrl) {
    sink.write((const uint8_t*)kStartPage, strlen(kStartPage));
  } else if (url.startsWith("file://")) {
    String path = url.substring(7);
    if (vfs::is_dir(path)) {
      error = "is a directory";
      return false;
    }
    File f = vfs::open(path, "r");
    if (!f) {
      error = "no such file";
      return false;
    }
    uint8_t buf[256];
    int n;
    while ((n = f.read(buf, sizeof(buf))) > 0)
      if (sink.write(buf, n) != (size_t)n) break;
    f.close();
  } else {
    http::Result r = http::get(ctx, url, sink, nullptr, kAgent);
    if (r.code <= 0) {
      error = r.error;
      return false;
    }
    code = r.code;
    final_url = r.final_url;
  }
  if (sink.no_memory()) {
    error = "not enough free memory to show a page";
    return false;
  }
  if (sink.binary()) {
    error = "not a web page (binary file); save it with: wget " + url;
    return false;
  }
  page.url = final_url;
  page.title = sink.title().length() ? sink.title() : final_url;
  page.links.swap(sink.links());
  bool truncated = sink.truncated();
  size_t n = sink.size();
  page.doc.text.reset(sink.release());
  page.doc.lines.clear();
  html::wrap(page.doc.data(), n, width, page.doc.lines);
  if (page.doc.lines.empty()) {
    static const char kEmpty[] = "(This page has no text. It may need JavaScript.)";
    char* t = (char*)malloc(sizeof(kEmpty));
    if (t) {
      memcpy(t, kEmpty, sizeof(kEmpty));
      page.doc.text.reset(t);
      page.doc.lines.push_back({0, (uint16_t)(sizeof(kEmpty) - 1), 0, 0});
    }
  }
  page.note = "";
  if (code >= 400) page.note = "Server answered HTTP " + String(code) + ". ";
  if (truncated) page.note += "Page cut off at 48 KB of text. ";
  if (!page.note.length())
    page.note = String((unsigned)page.doc.lines.size()) + " lines, " +
                String((unsigned)page.links.size()) + " links.";
  return true;
}

class Browser {
 public:
  explicit Browser(Context& ctx) : ctx_(ctx), t_(ctx.term) {}
  int run(const String& first_url);

 private:
  int text_rows() const { return rows_ - 2; }
  int max_top() const { return max(0, (int)shown().lines.size() - text_rows()); }
  const Doc& shown() const { return show_links_ ? link_doc_ : page_.doc; }
  void draw();
  void draw_line(std::string& frame, const std::string& line);
  void status(const String& s) { status_ = s; }
  bool prompt(const char* label, String& value);
  bool navigate(const String& url, int top = 0);
  void follow(int n);
  void back();
  void build_link_lines();

  Context& ctx_;
  Tty& t_;
  int rows_ = 24, cols_ = 80;
  Page page_;
  int top_ = 0;
  bool show_links_ = false;
  Doc link_doc_;
  std::vector<std::pair<String, int>> history_;
  String status_;
  String number_;  // link number being typed
  std::string scratch_;
  bool gone_ = false;
};

// ------------------------------------------------------------------ drawing
void Browser::draw_line(std::string& frame, const std::string& line) {
  bool heading = !line.empty() && line[0] == html::kHeading;
  const char* normal = heading ? "\x1b[0;1m" : "\x1b[0m";
  frame += normal;
  size_t i = heading ? 1 : 0;
  while (i < line.size()) {
    if (line[i] == '[') {
      size_t j = i + 1;
      while (j < line.size() && isdigit((unsigned char)line[j])) j++;
      if (j > i + 1 && j < line.size() && line[j] == ']') {
        frame += "\x1b[1;36m";  // link numbers in cyan
        frame.append(line, i, j - i + 1);
        frame += normal;
        i = j + 1;
        continue;
      }
    }
    frame += line[i++];
  }
  frame += "\x1b[0m\x1b[K";
}

void Browser::draw() {
  std::string frame;
  frame.reserve(2048);
  frame += "\x1b[?25l\x1b[H";

  // Title bar.
  const Doc& doc = shown();
  const auto& lines = doc.lines;
  int pages = max(1, ((int)lines.size() + text_rows() - 1) / text_rows());
  int page_no = min(pages, top_ / max(1, text_rows()) + 1);
  if (top_ >= max_top() && top_ > 0) page_no = pages;
  char right[32];
  snprintf(right, sizeof(right), " (p%d of %d)", page_no, pages);
  String title = String(" lynx-lite  ") + (show_links_ ? String("Links on this page") : page_.title);
  int room = cols_ - (int)strlen(right);
  std::string bar(title.c_str());
  // Cut by display width, not bytes.
  std::string cut;
  int w = 0;
  for (size_t i = 0; i < bar.size() && w < room; i++) {
    unsigned char c = bar[i];
    if ((c & 0xC0) != 0x80) w++;
    cut += (char)c;
  }
  frame += "\x1b[7m";
  frame += cut;
  for (; w < room; w++) frame += ' ';
  frame += right;
  frame += "\x1b[0m";

  // Page text.
  for (int r = 0; r < text_rows(); r++) {
    char pos[16];
    snprintf(pos, sizeof(pos), "\x1b[%d;1H", r + 2);
    frame += pos;
    int idx = top_ + r;
    if (idx < (int)lines.size()) {
      line_text(doc, lines[idx], scratch_);
      draw_line(frame, scratch_);
    } else {
      frame += "\x1b[K";
    }
  }

  // Status line.
  char pos[16];
  snprintf(pos, sizeof(pos), "\x1b[%d;1H", rows_);
  frame += pos;
  String s;
  if (number_.length()) s = "Follow link [" + number_ + "]   Enter: go   Esc: cancel";
  else if (status_.length()) s = status_;
  else s = "Arrows scroll  NUM+Enter follow  g go  s search  l links  Left back  q quit";
  frame += "\x1b[7m";
  std::string st(s.c_str());
  int sw = 0;
  std::string scut;
  for (size_t i = 0; i < st.size() && sw < cols_ - 1; i++) {
    unsigned char c = st[i];
    if ((c & 0xC0) != 0x80) sw++;
    scut += (char)c;
  }
  frame += scut;
  frame += "\x1b[0m\x1b[K";
  t_.write((const uint8_t*)frame.data(), frame.size());
}

bool Browser::prompt(const char* label, String& value) {
  for (;;) {
    char pos[16];
    snprintf(pos, sizeof(pos), "\x1b[%d;1H", rows_);
    t_.print(pos);
    t_.printf("\x1b[0m%s%s\x1b[K\x1b[?25h", label, value.c_str());
    int k = read_key(t_);
    if (k == kGone) {
      gone_ = true;
      return false;
    }
    if (k == kEnter) return value.length() > 0;
    if (k == kEscape || k == ctrl('c') || k == ctrl('g')) return false;
    if (k == kBackspace) {
      if (value.length()) value.remove(value.length() - 1);
    } else if (k >= 32 && k < 127 && value.length() < 300) {
      value += (char)k;
    }
  }
}

// ------------------------------------------------------------------ navigation
bool Browser::navigate(const String& url, int top) {
  status_ = "Loading " + url + " ...  (Ctrl-C stops)";
  draw();
  Page next;
  String error;
  if (!load(ctx_, url, cols_ - 1, next, error)) {
    if (!ctx_.term.connected()) gone_ = true;
    status_ = "Can't open " + url + ": " + error;
    return false;
  }
  page_ = std::move(next);
  show_links_ = false;
  link_doc_ = Doc();
  top_ = min(max(0, top), max_top());
  status_ = page_.note;
  return true;
}

void Browser::follow(int n) {
  if (n < 1 || n > (int)page_.links.size()) {
    status_ = "There is no link [" + String(n) + "] on this page.";
    return;
  }
  String from = page_.url;
  int from_top = top_;
  if (navigate(page_.links[n - 1])) {
    history_.push_back({from, from_top});
    if (history_.size() > kMaxHistory) history_.erase(history_.begin());
  }
}

void Browser::back() {
  if (show_links_) {  // leave the link list first
    show_links_ = false;
    top_ = 0;
    status_ = "";
    return;
  }
  if (history_.empty()) {
    status_ = "This is the first page.";
    return;
  }
  auto prev = history_.back();
  history_.pop_back();
  navigate(prev.first, prev.second);
}

void Browser::build_link_lines() {
  std::string text;
  if (page_.links.empty()) text = "This page has no links.";
  for (size_t i = 0; i < page_.links.size(); i++) {
    char n[12];
    snprintf(n, sizeof(n), "[%u] ", (unsigned)(i + 1));
    text += n;
    text += page_.links[i].c_str();
    text += '\n';
  }
  link_doc_ = Doc();
  char* t = (char*)malloc(text.size() + 1);
  if (!t) return;
  memcpy(t, text.c_str(), text.size() + 1);
  link_doc_.text.reset(t);
  html::wrap(t, text.size(), cols_ - 1, link_doc_.lines);
}

int Browser::run(const String& first_url) {
  term::size(t_, rows_, cols_);
  if (rows_ < 8 || cols_ < 30) {
    ctx_.out.print("lynx: the terminal is too small\r\n");
    return 1;
  }
  alt_screen(t_, true);
  clear(t_);
  if (!navigate(first_url)) {
    // Show the error on the start page so there's somewhere to go from.
    String err = status_;
    String e2;
    load(ctx_, kStartUrl, cols_ - 1, page_, e2);
    status_ = err;
  }

  while (!gone_) {
    draw();
    int k = read_key(t_);
    if (k == kGone) break;
    if (k == kNone) continue;
    String keep_status = status_;
    status_ = "";

    if (k >= '0' && k <= '9') {
      if (number_.length() < 4) number_ += (char)k;
      continue;
    }
    if (number_.length()) {
      if (k == kEnter) {
        int n = number_.toInt();
        number_ = "";
        follow(n);
      } else if (k == kBackspace) {
        number_.remove(number_.length() - 1);
      } else if (k == kEscape || k == ctrl('c')) {
        number_ = "";
      }
      continue;
    }

    switch (k) {
      case 'q':
      case 'Q':
      case ctrl('c'):
        gone_ = true;  // leave the loop
        break;
      case kUp:
      case 'k':
        top_ = max(0, top_ - 1);
        break;
      case kDown:
      case 'j':
      case kEnter:
        top_ = min(max_top(), top_ + 1);
        break;
      case kPageUp:
      case '-':
      case 'b':
        top_ = max(0, top_ - text_rows());
        break;
      case kPageDown:
      case ' ':
      case '+':
        top_ = min(max_top(), top_ + text_rows());
        break;
      case kHome:
        top_ = 0;
        break;
      case kEnd:
        top_ = max_top();
        break;
      case kLeft:
      case 'u':
      case kBackspace:
        back();
        break;
      case 'g':
      case 'G': {
        String u;
        if (prompt("URL to open: ", u)) {
          String from = page_.url;
          int from_top = top_;
          if (navigate(to_url(ctx_, u.c_str()))) history_.push_back({from, from_top});
        }
        break;
      }
      case 's':
      case 'S': {
        String q;
        if (prompt("Search the web for: ", q)) {
          String from = page_.url;
          int from_top = top_;
          if (navigate("https://lite.duckduckgo.com/lite/?q=" + url_encode(q)))
            history_.push_back({from, from_top});
        }
        break;
      }
      case 'l':
      case 'L':
        show_links_ = !show_links_;
        if (show_links_) build_link_lines();
        top_ = 0;
        break;
      case 'r':
      case 'R':
        navigate(page_.url, top_);
        break;
      case '=':
        status_ = page_.url;
        break;
      case ctrl('l'):
        clear(t_);
        status_ = keep_status;
        break;
      default:
        status_ = keep_status;
        break;
    }
  }
  t_.print("\x1b[0m\x1b[?25h");
  alt_screen(t_, false);
  return 0;
}

// ------------------------------------------------------------------ -dump
int dump(Context& ctx, const String& url, int width) {
  Page page;
  String error;
  if (!load(ctx, url, width, page, error)) {
    ctx.out.printf("lynx: Can't access %s: %s\r\n", url.c_str(), error.c_str());
    return 1;
  }
  std::string line;
  for (auto& l : page.doc.lines) {
    line.assign(l.indent, ' ');
    line.append(page.doc.data() + l.off, l.len);
    ctx.out.write((const uint8_t*)line.data(), line.size());
    ctx.out.print("\r\n");
  }
  if (!page.links.empty()) {
    ctx.out.print("\r\nReferences\r\n\r\n");
    for (size_t i = 0; i < page.links.size(); i++)
      ctx.out.printf("%4u. %s\r\n", (unsigned)(i + 1), page.links[i].c_str());
  }
  if (page.note.indexOf("HTTP") >= 0 || page.note.indexOf("cut off") >= 0)
    ctx.out.printf("\r\n[%s]\r\n", page.note.c_str());
  return 0;
}

}  // namespace

int cmd_lynx(Context& ctx, int argc, char** argv) {
  bool dump_mode = false;
  int width = 78;
  const char* url = nullptr;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-dump")) dump_mode = true;
    else if (!strncmp(argv[i], "-width=", 7)) width = max(20, min(300, atoi(argv[i] + 7)));
    else if (argv[i][0] == '-') {
      ctx.out.print(
          "usage: lynx [URL|FILE]         browse (no URL: start page)\r\n"
          "       lynx -dump [-width=N] URL   print a page as text, with its links\r\n");
      return 2;
    } else url = argv[i];
  }
  String start = url ? to_url(ctx, url) : String(kStartUrl);
  if (dump_mode) return dump(ctx, start, width);
  Browser* b = new Browser(ctx);  // large object: keep it off the loop stack
  int rc = b->run(start);
  delete b;
  return rc;
}
