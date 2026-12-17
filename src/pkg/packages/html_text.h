#pragma once
// Turns an HTML page into readable text while it downloads (used by lynx).
// Scripts, styles and tags are dropped on the fly, so only the text is kept,
// in one buffer allocated once (no growing/copying on a small heap).
// Links become numbered markers "[n]" and their resolved URLs are collected.
#include <Arduino.h>

#include <string>
#include <vector>

namespace html {

// Start of a heading paragraph in the text (the viewer draws it bold).
constexpr char kHeading = '\x01';

class TextSink : public Print {
 public:
  TextSink(const String& base_url, size_t max_text);
  ~TextSink();
  TextSink(const TextSink&) = delete;
  TextSink& operator=(const TextSink&) = delete;

  size_t write(uint8_t c) override;
  using Print::write;

  const char* data() const { return buf_ ? buf_ : ""; }
  size_t size() const { return len_; }
  char* release();  // hands the text buffer (malloc'd, may be null) to the caller
  const std::vector<String>& links() const { return links_; }
  std::vector<String>& links() { return links_; }
  const String& title() const { return title_; }
  bool truncated() const { return full_; }
  bool binary() const { return binary_; }
  bool no_memory() const { return cap_ == 0; }

 private:
  enum class Mode { Sniff, Text, Tag, Entity, Comment, Plain };

  bool push(char c);
  void feed_text(char c);
  void out_char(char c);
  void out_str(const char* s);
  void out_utf8(uint32_t cp);
  void line_break(int lines);  // 1 = new line, 2 = blank line between blocks
  void handle_tag();
  void handle_entity();
  bool decode_entity();

  String base_;
  char* buf_ = nullptr;
  size_t cap_ = 0;
  size_t len_ = 0;
  std::vector<String> links_;
  String title_;
  Mode mode_ = Mode::Sniff;
  std::string tag_;
  std::string entity_;
  std::string skip_;  // inside <script>/<style>...: the tag name we wait to close
  int comment_dashes_ = 0;
  int pre_ = 0;
  bool in_title_ = false;
  bool pending_space_ = false;
  int newlines_ = 2;  // newlines at the end of the text (start = like after a block)
  bool full_ = false;
  bool binary_ = false;
  size_t sniffed_ = 0;
};

// One display line: a slice of the text plus indentation. 8 bytes each.
struct Line {
  uint32_t off;
  uint16_t len;
  uint8_t indent;
  uint8_t heading;
};

// Word-wraps text into display lines of at most `width` columns (UTF-8 aware).
void wrap(const char* text, size_t n, int width, std::vector<Line>& lines);

}  // namespace html
