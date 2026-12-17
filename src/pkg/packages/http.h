#pragma once
// Shared HTTP/HTTPS download code for curl, wget and lynx.
// HTTPS certificates are checked against ESP-IDF's built-in CA bundle.
#include <Arduino.h>

#include <utility>
#include <vector>

#include "../../shell/context.h"

namespace http {

struct Result {
  int code = -1;          // HTTP status, or negative on failure
  size_t received = 0;    // body bytes handed to the sink
  int total = -1;         // Content-Length, or -1 if unknown
  bool sink_full = false; // the sink stopped accepting data
  String error;           // why it failed (when code <= 0)
  String final_url;       // URL after redirects
  String content_type;
};

using Progress = void (*)(Context&, size_t received, int total);

// Extra request headers ("Authorization", "Accept"). They go only to the URL's own host:
// after a redirect to another host (a registry's download server) they are left out.
using Headers = std::vector<std::pair<String, String>>;

// Downloads `url` into `sink`, following up to 5 redirects (also between
// http and https). Ctrl-C stops it. A sink that returns a short write ends
// the download with sink_full set (the status code is kept). With https_only, a plain http
// URL or a redirect to one is refused before connecting.
Result get(Context& ctx, const String& url, Print& sink, Progress progress = nullptr,
           const char* user_agent = "curl/minilinux-1.0", bool https_only = false,
           const Headers* headers = nullptr);

// "example.com" -> "http://example.com"
String fix_url(const char* u);

// Resolves a link found on page `base`. Returns "" for links we can't follow
// (mailto:, javascript:, #fragment-only ...). Drops any #fragment.
String resolve(const String& base, const String& href);

}  // namespace http
