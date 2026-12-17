#include "server.h"

#include "../vfs/vfs.h"

namespace web {

namespace {

struct Type {
  const char* ext;
  const char* mime;
};

const Type kTypes[] = {
    {".html", "text/html"},   {".htm", "text/html"},   {".css", "text/css"},
    {".js", "text/javascript"}, {".json", "application/json"}, {".txt", "text/plain"},
    {".png", "image/png"},    {".jpg", "image/jpeg"},  {".jpeg", "image/jpeg"},
    {".gif", "image/gif"},    {".svg", "image/svg+xml"}, {".ico", "image/x-icon"},
    {".webp", "image/webp"},  {".xml", "application/xml"}, {".pdf", "application/pdf"},
    {".wasm", "application/wasm"}, {".mp3", "audio/mpeg"}, {".wav", "audio/wav"},
};

const char* mime_for(const String& path) {
  int dot = path.lastIndexOf('.');
  if (dot >= 0) {
    String ext = path.substring(dot);
    ext.toLowerCase();
    for (auto& t : kTypes)
      if (ext == t.ext) return t.mime;
  }
  return "application/octet-stream";
}

// Reject anything that could climb out of the served folder. The URL path is
// already decoded by WebServer; we only accept plain, safe segments.
bool safe_path(const String& uri) {
  if (uri.indexOf("..") >= 0) return false;
  for (size_t i = 0; i < uri.length(); i++) {
    char c = uri[i];
    if (c == '\\' || c == ':' || (uint8_t)c < 0x20) return false;
  }
  return true;
}

String html_escape(const String& s) {
  String out;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else out += c;
  }
  return out;
}

}  // namespace

Server& server() {
  static Server s;
  return s;
}

String Server::url() const {
  String u = "http://";
  u += WiFi.localIP().toString();
  if (port_ != 80) u += ":" + String(port_);
  return u + "/";
}

bool Server::start(const String& root, uint16_t port, String& err) {
  if (running_) {
    err = "httpd is already running (use `httpd stop` first)";
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    err = "no network connection";
    return false;
  }
  if (!vfs::exists(root) || !vfs::is_dir(root)) {
    err = "folder not found: " + root;
    return false;
  }
  http_ = new HttpServer(port);
  if (!http_) {
    err = "out of memory";
    return false;
  }
  root_ = root;
  port_ = port;
  hits_ = 0;
  http_->onNotFound([this]() { handle(); });
  http_->begin();
  running_ = true;
  return true;
}

void Server::stop() {
  if (http_) {
    http_->stop();
    delete http_;
    http_ = nullptr;
  }
  running_ = false;
}

void Server::loop() {
  if (running_ && http_) http_->handleClient();
}

void Server::handle() {
  HttpServer& s = *http_;
  if (s.method() != HTTP_GET && s.method() != HTTP_HEAD) {
    s.send(405, "text/plain", "405 Method Not Allowed\n");
    return;
  }
  String uri = s.uri();
  int q = uri.indexOf('?');
  if (q >= 0) uri = uri.substring(0, q);
  if (!uri.startsWith("/")) uri = "/" + uri;
  if (!safe_path(uri)) {
    s.send(400, "text/plain", "400 Bad Request\n");
    return;
  }
  hits_++;
  String path = root_;
  if (uri != "/") path += uri;
  while (path.length() > 1 && path.endsWith("/")) path = path.substring(0, path.length() - 1);

  if (vfs::is_dir(path)) {
    String index = path + "/index.html";
    if (vfs::exists(index) && !vfs::is_dir(index)) {
      path = index;
    } else {
      // No index: show a simple listing of the folder.
      std::vector<vfs::Entry> entries;
      const char* e = nullptr;
      String body = "<!doctype html><meta charset=utf-8><title>Index of " + html_escape(uri) +
                    "</title><h1>Index of " + html_escape(uri) + "</h1><ul>";
      if (uri != "/") body += "<li><a href=\"../\">../</a></li>";
      if (vfs::list(path, entries, &e)) {
        for (auto& it : entries) {
          String name = html_escape(it.name) + (it.dir ? "/" : "");
          body += "<li><a href=\"" + html_escape(it.name) + (it.dir ? "/" : "") + "\">" + name +
                  "</a></li>";
        }
      }
      body += "</ul><hr><small>MiniLinux httpd</small>";
      s.send(200, "text/html", body);
      return;
    }
  }

  File f = vfs::open(path, "r");
  if (!f || f.isDirectory()) {
    if (f) f.close();
    s.send(404, "text/html",
           "<!doctype html><meta charset=utf-8><title>404</title><h1>404 Not Found</h1>"
           "<p>" + html_escape(uri) + " is not here.</p><hr><small>MiniLinux httpd</small>");
    return;
  }
  s.streamFile(f, mime_for(path));
  f.close();
}

}  // namespace web
