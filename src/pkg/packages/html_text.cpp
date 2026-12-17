#include "html_text.h"

#include <ctype.h>
#include <string.h>

#include "http.h"

namespace html {

namespace {

struct NamedEntity {
  const char* name;
  uint32_t cp;
};

const NamedEntity kEntities[] = {
    {"amp", '&'},      {"lt", '<'},        {"gt", '>'},        {"quot", '"'},
    {"apos", '\''},    {"nbsp", 0xA0},     {"copy", 0xA9},     {"reg", 0xAE},
    {"trade", 0x2122}, {"mdash", 0x2014},  {"ndash", 0x2013},  {"hellip", 0x2026},
    {"laquo", 0xAB},   {"raquo", 0xBB},    {"lsquo", 0x2018},  {"rsquo", 0x2019},
    {"ldquo", 0x201C}, {"rdquo", 0x201D},  {"middot", 0xB7},   {"bull", 0x2022},
    {"euro", 0x20AC},  {"pound", 0xA3},    {"yen", 0xA5},      {"cent", 0xA2},
    {"times", 0xD7},   {"divide", 0xF7},   {"deg", 0xB0},      {"plusmn", 0xB1},
    {"sect", 0xA7},    {"para", 0xB6},     {"larr", 0x2190},   {"rarr", 0x2192},
    {"uarr", 0x2191},  {"darr", 0x2193},   {"ensp", ' '},      {"emsp", ' '},
    {"thinsp", ' '},   {"shy", 0},         {"zwj", 0},         {"zwnj", 0},
    {"aacute", 0xE1},  {"agrave", 0xE0},   {"acirc", 0xE2},    {"auml", 0xE4},
    {"aring", 0xE5},   {"ccedil", 0xE7},   {"eacute", 0xE9},   {"egrave", 0xE8},
    {"ecirc", 0xEA},   {"euml", 0xEB},     {"iacute", 0xED},   {"iuml", 0xEF},
    {"ntilde", 0xF1},  {"oacute", 0xF3},   {"ocirc", 0xF4},    {"ouml", 0xF6},
    {"uacute", 0xFA},  {"uuml", 0xFC},     {"szlig", 0xDF},    {"Auml", 0xC4},
    {"Ouml", 0xD6},    {"Uuml", 0xDC},     {"Eacute", 0xC9},
};

bool in_list(const std::string& name, const char* const* list) {
  for (; *list; list++)
    if (name == *list) return true;
  return false;
}

const char* const kSkip[] = {"script", "style", "noscript", "template", "svg", "select",
                             "textarea", "iframe", "object", "canvas", nullptr};
const char* const kBlock2[] = {"p",       "ul",     "ol",     "dl",     "table",   "blockquote",
                               "figure",  "form",   "section", "article", "header", "footer",
                               "nav",     "main",   "aside",  "address", "fieldset", "details",
                               nullptr};
const char* const kBlock1[] = {"div", "tr", "dt", "caption", "figcaption", "center", "summary",
                               "option", "legend", nullptr};

void append_utf8(std::string& out, uint32_t cp) {
  if (cp == 0xA0) cp = ' ';
  if (cp == 0 || (cp < 0x20 && cp != '\t')) return;
  if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
  if (cp < 0x80) {
    out += (char)cp;
  } else if (cp < 0x800) {
    out += (char)(0xC0 | (cp >> 6));
    out += (char)(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += (char)(0xE0 | (cp >> 12));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  } else {
    out += (char)(0xF0 | (cp >> 18));
    out += (char)(0x80 | ((cp >> 12) & 0x3F));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  }
}

// Decodes &name; and &#n; inside an attribute value.
std::string decode_entities(const std::string& v) {
  std::string out;
  for (size_t i = 0; i < v.size(); i++) {
    if (v[i] == '&') {
      size_t semi = v.find(';', i + 1);
      if (semi != std::string::npos && semi - i <= 12) {
        std::string e = v.substr(i + 1, semi - i - 1);
        bool done = false;
        if (e.size() > 1 && e[0] == '#') {
          bool hex = e[1] == 'x' || e[1] == 'X';
          append_utf8(out, hex ? strtoul(e.c_str() + 2, nullptr, 16) : strtoul(e.c_str() + 1, nullptr, 10));
          done = true;
        } else {
          for (auto& n : kEntities)
            if (e == n.name) {
              append_utf8(out, n.cp);
              done = true;
              break;
            }
        }
        if (done) {
          i = semi;
          continue;
        }
      }
    }
    out += v[i];
  }
  return out;
}

// Value of attribute `name` inside a tag's text, entities decoded.
std::string attr(const std::string& tag, const char* name) {
  size_t n = strlen(name);
  for (size_t i = 0; i + n <= tag.size(); i++) {
    if (strncasecmp(tag.c_str() + i, name, n) != 0) continue;
    if (i > 0 && !isspace((unsigned char)tag[i - 1]) && tag[i - 1] != '/') continue;
    size_t j = i + n;
    while (j < tag.size() && isspace((unsigned char)tag[j])) j++;
    if (j >= tag.size() || tag[j] != '=') continue;
    j++;
    while (j < tag.size() && isspace((unsigned char)tag[j])) j++;
    std::string v;
    if (j < tag.size() && (tag[j] == '"' || tag[j] == '\'')) {
      char q = tag[j++];
      size_t end = tag.find(q, j);
      v = tag.substr(j, end == std::string::npos ? std::string::npos : end - j);
    } else {
      size_t end = j;
      while (end < tag.size() && !isspace((unsigned char)tag[end]) && tag[end] != '/') end++;
      v = tag.substr(j, end - j);
    }
    return decode_entities(v);
  }
  return "";
}

}  // namespace

TextSink::TextSink(const String& base_url, size_t max_text) : base_(base_url) {
  // One allocation up front; settle for less if the heap is short.
  for (size_t want = max_text; want >= 4096 && !buf_; want /= 2) {
    buf_ = (char*)malloc(want);
    if (buf_) cap_ = want;
  }
  if (!buf_) full_ = true;
}

TextSink::~TextSink() { free(buf_); }

char* TextSink::release() {
  char* b = buf_;
  if (b && len_ < cap_) {
    char* smaller = (char*)realloc(b, len_ ? len_ : 1);  // give back the unused tail
    if (smaller) b = smaller;
  }
  buf_ = nullptr;
  cap_ = 0;
  return b;
}

bool TextSink::push(char c) {
  if (len_ >= cap_) {
    full_ = true;
    return false;
  }
  buf_[len_++] = c;
  return true;
}

// ------------------------------------------------------------------ output
void TextSink::out_char(char c) {
  if (len_ >= cap_) {
    full_ = true;
    return;
  }
  if (pending_space_) {
    pending_space_ = false;
    if (newlines_ == 0 && len_) push(' ');
  }
  if (push(c)) newlines_ = 0;
}

void TextSink::out_str(const char* s) {
  while (*s) out_char(*s++);
}

void TextSink::line_break(int lines) {
  pending_space_ = false;
  while (newlines_ < lines && push('\n')) newlines_++;
}

void TextSink::feed_text(char c) {
  if (in_title_) {
    if (title_.length() >= 120) return;
    if (isspace((unsigned char)c)) {
      if (title_.length() && !title_.endsWith(" ")) title_ += ' ';
    } else {
      title_ += c;
    }
    return;
  }
  if (pre_) {
    if (c == '\r') return;
    if (c == '\n') {
      if (push('\n')) newlines_ = newlines_ < 2 ? newlines_ + 1 : 2;
      return;
    }
    if (c == '\t') {
      out_str("    ");
      return;
    }
    out_char(c);
    return;
  }
  if (c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == '\f') {
    pending_space_ = true;
    return;
  }
  out_char(c);
}

void TextSink::out_utf8(uint32_t cp) {
  if (cp == 0) return;
  if (cp == 0xA0) cp = ' ';
  if (cp < 0x20 && cp != '\n' && cp != '\t') return;
  if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
  char b[4];
  int n;
  if (cp < 0x80) {
    b[0] = cp;
    n = 1;
  } else if (cp < 0x800) {
    b[0] = 0xC0 | (cp >> 6);
    b[1] = 0x80 | (cp & 0x3F);
    n = 2;
  } else if (cp < 0x10000) {
    b[0] = 0xE0 | (cp >> 12);
    b[1] = 0x80 | ((cp >> 6) & 0x3F);
    b[2] = 0x80 | (cp & 0x3F);
    n = 3;
  } else {
    b[0] = 0xF0 | (cp >> 18);
    b[1] = 0x80 | ((cp >> 12) & 0x3F);
    b[2] = 0x80 | ((cp >> 6) & 0x3F);
    b[3] = 0x80 | (cp & 0x3F);
    n = 4;
  }
  for (int i = 0; i < n; i++) feed_text(b[i]);
}

// ------------------------------------------------------------------ parsing
// Decodes entity_ if it is one we know. Returns false if not.
bool TextSink::decode_entity() {
  const std::string& e = entity_;
  if (e.size() > 1 && e[0] == '#') {
    bool hex = e[1] == 'x' || e[1] == 'X';
    if (hex && e.size() < 3) return false;
    out_utf8(hex ? strtoul(e.c_str() + 2, nullptr, 16) : strtoul(e.c_str() + 1, nullptr, 10));
    return true;
  }
  for (auto& n : kEntities) {
    if (e == n.name) {
      out_utf8(n.cp);
      return true;
    }
  }
  return false;
}

void TextSink::handle_entity() {
  if (!skip_.empty() || decode_entity()) return;
  feed_text('&');  // unknown: show it as written
  for (char c : entity_) feed_text(c);
  feed_text(';');
}

void TextSink::handle_tag() {
  const std::string& t = tag_;
  if (t.empty() || t[0] == '!' || t[0] == '?') return;  // <!DOCTYPE>, <?xml?>
  bool closing = t[0] == '/';
  std::string name;
  for (size_t i = closing ? 1 : 0; i < t.size(); i++) {
    char c = t[i];
    if (!isalnum((unsigned char)c) && c != '-' && c != ':') break;
    name += (char)tolower((unsigned char)c);
  }
  if (!skip_.empty()) {
    if (closing && name == skip_) skip_.clear();
    return;
  }
  bool self_closing = !t.empty() && t.back() == '/';

  if (!closing && in_list(name, kSkip)) {
    if (!self_closing) skip_ = name;
    return;
  }
  if (name == "title") {
    in_title_ = !closing;
    if (!closing) title_ = "";
    return;
  }
  if (name == "base" && !closing) {
    String b = http::resolve(base_, attr(t, "href").c_str());
    if (b.length()) base_ = b;
    return;
  }
  if (name == "pre") {
    line_break(2);
    if (closing) pre_ = pre_ > 0 ? pre_ - 1 : 0;
    else pre_++;
    return;
  }
  if (name == "br") {
    pending_space_ = false;
    if (newlines_ < 2 && push('\n')) newlines_++;
    return;
  }
  if (name == "hr") {
    line_break(2);
    out_str("----------");
    line_break(2);
    return;
  }
  if (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6') {
    line_break(2);
    if (!closing) out_char(kHeading);
    return;
  }
  if (name == "li") {
    line_break(1);
    if (!closing) out_str("  * ");
    return;
  }
  if (name == "dd") {
    line_break(1);
    if (!closing) out_str("    ");
    return;
  }
  if (name == "td" || name == "th") {
    if (!closing && newlines_ == 0) out_str("  ");
    return;
  }
  if (in_list(name, kBlock2)) {
    line_break(2);
    return;
  }
  if (in_list(name, kBlock1)) {
    line_break(1);
    return;
  }
  if (name == "a" && !closing) {
    std::string href = attr(t, "href");
    if (href.empty() || links_.size() >= 500) return;
    String url = http::resolve(base_, href.c_str());
    if (!url.length()) return;
    links_.push_back(url);
    char mark[12];
    snprintf(mark, sizeof(mark), "[%u]", (unsigned)links_.size());
    out_str(mark);
    return;
  }
  if (name == "img" && !closing) {
    std::string alt = attr(t, "alt");
    if (alt.empty() || alt.size() > 80) return;
    pending_space_ = true;
    for (char c : alt) feed_text(c);
    pending_space_ = true;
  }
}

size_t TextSink::write(uint8_t c) {
  if (full_ || binary_) return 0;
  if (sniffed_ < 1024) {
    sniffed_++;
    if (c == 0) {  // NUL bytes: an image, archive or other binary file
      binary_ = true;
      return 0;
    }
  }
  switch (mode_) {
    case Mode::Sniff:
      // Skip a UTF-8 byte-order mark and leading blanks, then decide.
      if (isspace(c) || c == 0xEF || c == 0xBB || c == 0xBF) return 1;
      if (c == '<') {
        mode_ = Mode::Tag;
        tag_.clear();
        return 1;
      }
      mode_ = Mode::Plain;
      // fall through
    case Mode::Plain:  // not HTML: keep the text exactly as it is
      if (c == '\r') return 1;
      if (!push(c == '\t' ? ' ' : (char)c)) return 0;
      newlines_ = c == '\n' ? 1 : 0;
      break;
    case Mode::Text:
      if (c == '<') {
        mode_ = Mode::Tag;
        tag_.clear();
      } else if (c == '&' && skip_.empty()) {
        mode_ = Mode::Entity;
        entity_.clear();
      } else if (skip_.empty()) {
        feed_text((char)c);
      }
      break;
    case Mode::Tag:
      if (tag_.empty() && !isalpha(c) && c != '/' && c != '!' && c != '?') {
        // "a < b": not a tag after all.
        mode_ = Mode::Text;
        if (skip_.empty()) feed_text('<');
        write(c);  // handle this character as normal text
        return full_ ? 0 : 1;
      }
      if (c == '>') {
        mode_ = Mode::Text;
        handle_tag();
        break;
      }
      if (c == '<' && !skip_.empty()) {  // "if (a<b)" in a script: restart
        tag_.clear();
        break;
      }
      if (tag_.size() < 2048) tag_ += (char)c;
      if (tag_ == "!--") {
        mode_ = Mode::Comment;
        comment_dashes_ = 0;
      }
      break;
    case Mode::Entity:
      if (c == ';') {
        mode_ = Mode::Text;
        handle_entity();
      } else if ((isalnum(c) || c == '#') && entity_.size() < 12) {
        entity_ += (char)c;
      } else {
        // No ';': browsers still accept known names like "&copy NPR".
        // Otherwise show what we held back. Then handle this character.
        mode_ = Mode::Text;
        if (!decode_entity()) {
          feed_text('&');
          for (char e : entity_) feed_text(e);
        }
        write(c);
        return 1;
      }
      break;
    case Mode::Comment:
      if (c == '-') {
        comment_dashes_++;
      } else {
        if (c == '>' && comment_dashes_ >= 2) mode_ = Mode::Text;
        comment_dashes_ = 0;
      }
      break;
  }
  return full_ ? 0 : 1;
}

// ------------------------------------------------------------------ wrapping
static size_t cp_len(unsigned char c) {
  if (c >= 0xF0) return 4;
  if (c >= 0xE0) return 3;
  if (c >= 0xC0) return 2;
  return 1;
}

static void wrap_paragraph(const char* t, size_t ps, size_t pe, int width,
                           std::vector<Line>& lines) {
  uint8_t heading = 0;
  if (ps < pe && t[ps] == kHeading) {
    heading = 1;
    ps++;
  }
  if (ps >= pe) {
    lines.push_back({(uint32_t)ps, 0, 0, heading});
    return;
  }
  // Continuation lines line up with the text after "  * " or leading spaces.
  size_t lead = 0;
  while (ps + lead < pe && t[ps + lead] == ' ') lead++;
  if (ps + lead + 1 < pe && t[ps + lead] == '*' && t[ps + lead + 1] == ' ') lead += 2;
  if ((int)lead > width / 2) lead = 0;

  size_t pos = ps;
  bool first = true;
  while (pos < pe) {
    int avail = width - (first ? 0 : (int)lead);
    size_t i = pos, last_space = 0;
    int w = 0;
    while (i < pe && w < avail) {
      if (t[i] == ' ' && i > pos && (!first || i > ps + lead)) last_space = i;
      i += cp_len((unsigned char)t[i]);
      w++;
    }
    if (i > pe) i = pe;
    size_t end, next;
    if (i >= pe) {
      end = next = pe;
    } else if (t[i] == ' ') {  // the break falls exactly on a space
      end = i;
      next = i + 1;
    } else if (last_space) {
      end = last_space;
      next = last_space + 1;
    } else {  // one very long word: cut it
      end = next = i;
    }
    lines.push_back({(uint32_t)pos, (uint16_t)(end - pos), (uint8_t)(first ? 0 : lead), heading});
    pos = next;
    while (!first && pos < pe && t[pos] == ' ') pos++;
    first = false;
  }
}

void wrap(const char* text, size_t n, int width, std::vector<Line>& lines) {
  if (width < 20) width = 20;
  if (width > 250) width = 250;
  size_t start = 0;
  while (start < n) {
    size_t nl = start;
    while (nl < n && text[nl] != '\n') nl++;
    wrap_paragraph(text, start, nl, width, lines);
    start = nl + 1;
  }
  while (!lines.empty() && lines.back().len == 0) lines.pop_back();  // no trailing blanks
}

}  // namespace html
