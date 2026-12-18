// docker: MiniLinux's own small container tool, in the spirit of Docker. Not the real
// Docker: that needs the Linux kernel and far more memory than an ESP32 has.
//
// An image is a folder of files plus the command to run: a Python program, or a
// WebAssembly (.wasm) program, which can come from Docker Hub (docker pull, registry.cpp).
// A container is a copy of that folder that its program sees as "/", with its own
// environment variables and a log. Containers run attached to the terminal or in the
// background (-d). One Python container runs at a time (MicroPython has one interpreter);
// up to wasmrun::kMaxRunning WebAssembly containers run beside it, each in its own task.
//
//   /var/lib/docker/images/<name:tag>/{config,rootfs/}   ("user/app" is stored as "user+app")
//   /var/lib/docker/containers/<name>/{config,rootfs/,log,log.old}
#include <Arduino.h>
#include <WiFi.h>
#include <esp_random.h>
#include <string.h>
#include <time.h>

#include <string>
#include <utility>
#include <vector>

#include "../../hal/board.h"
#include "../../shell/session.h"
#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "../apt.h"
#include "dockerfile.h"
#include "list.h"
#include "oci.h"
#include "pyrun.h"
#include "registry.h"
#include "wasm.h"

namespace {

namespace df = dockerfile;

const char kVersion[] = "1.2";
const char kImages[] = "/var/lib/docker/images";
const char kContainers[] = "/var/lib/docker/containers";
const char kTmp[] = "/var/lib/docker/tmp";
constexpr size_t kSpareBytes = 32 * 1024;           // keep this much of the filesystem free
constexpr uint32_t kAttachedMemory = 64 * 1024;     // Python heap, attached
constexpr uint32_t kBackgroundMemory = 48 * 1024;   // in the background: leave more for the shell
constexpr uint32_t kStopTimeoutMs = 10000;
constexpr size_t kMaxDockerfile = 16 * 1024;

using Env = std::vector<std::pair<String, String>>;

String S(const std::string& s) { return String(s.c_str()); }
std::string D(const String& s) { return std::string(s.c_str()); }

// ------------------------------------------------------------------ records
struct Image {
  String ref;  // name:tag
  String id;
  std::vector<String> entrypoint, cmd;
  String workdir = "/";
  Env env;
  uint32_t created = 0;  // seconds since 1970, 0 if the clock wasn't set
};

struct Container {
  String name, id, image;
  std::vector<String> cmd;  // the full command: python app.py ...
  String workdir = "/";
  Env env;
  std::vector<pyrun::Mount> mounts;
  std::vector<pyrun::Port> ports;  // -p
  bool restart_always = false;
  bool auto_remove = false;
  uint32_t memory = 0;  // 0 = default
  uint32_t created = 0;
  String state = "created";  // created | running | exited
  int exit_code = 0;
  uint32_t finished = 0;
};

String image_dir(const String& ref) {
  String d = ref;
  d.replace("/", "+");  // wasmedge/example-wasi:latest -> wasmedge+example-wasi:latest
  return String(kImages) + "/" + d;
}

// An image name as docker takes it: "app", "app:1.0", "user/app", "docker.io/user/app:v2".
bool parse_name(const String& q, std::string& name, std::string& tag, std::string& err) {
  oci::Ref r;
  if (!oci::parse_ref(D(q), r, err)) return false;
  name = r.name();
  tag = r.tag;
  return true;
}

// The container's program: Python or a .wasm file. False with err when it is neither.
bool check_command(const std::vector<String>& cmd, std::string& err) {
  std::vector<std::string> c, args;
  for (auto& a : cmd) c.push_back(D(a));
  return df::wasm_args(c, args) || df::python_args(c, args, err);
}
String container_dir(const String& name) { return String(kContainers) + "/" + name; }

uint32_t now_epoch() {
  time_t t = time(nullptr);
  return t > 1600000000 ? (uint32_t)t : 0;  // 0: the board's clock is not set
}

// Values are stored one per line: escape newlines and backslashes.
String esc(const String& v) {
  String o;
  for (size_t i = 0; i < v.length(); i++) {
    char c = v[i];
    if (c == '\\') o += "\\\\";
    else if (c == '\n') o += "\\n";
    else if (c == '\r') o += "\\r";
    else o += c;
  }
  return o;
}

String unesc(const String& v) {
  String o;
  for (size_t i = 0; i < v.length(); i++) {
    char c = v[i];
    if (c == '\\' && i + 1 < v.length()) {
      char n = v[++i];
      o += n == 'n' ? '\n' : n == 'r' ? '\r' : n;
    } else {
      o += c;
    }
  }
  return o;
}

String read_file(const String& path) {
  File f = vfs::open(path, "r");
  if (!f) return String();
  String s = f.readString();
  f.close();
  return s;
}

// Calls fn(key, value) for each "key value" line.
template <typename F>
void for_lines(const String& text, F fn) {
  int pos = 0;
  while (pos < (int)text.length()) {
    int nl = text.indexOf('\n', pos);
    if (nl < 0) nl = text.length();
    String line = text.substring(pos, nl);
    pos = nl + 1;
    int sp = line.indexOf(' ');
    String key = sp < 0 ? line : line.substring(0, sp);
    String value = sp < 0 ? String() : unesc(line.substring(sp + 1));
    if (key.length()) fn(key, value);
  }
}

void add_env(Env& env, const String& k, const String& v) {
  for (auto& e : env)
    if (e.first == k) {
      e.second = v;
      return;
    }
  env.push_back({k, v});
}

bool save_image(const String& dir, const Image& im) {
  String t = "ref " + esc(im.ref) + "\nid " + im.id + "\nworkdir " + esc(im.workdir) +
             "\ncreated " + String(im.created) + "\n";
  for (auto& a : im.entrypoint) t += "entrypoint " + esc(a) + "\n";
  for (auto& a : im.cmd) t += "cmd " + esc(a) + "\n";
  for (auto& e : im.env) t += "env " + esc(e.first + "=" + e.second) + "\n";
  return vfs::write_text(dir + "/config", t.c_str());
}

bool load_image(const String& ref, Image& im) {
  String text = read_file(image_dir(ref) + "/config");
  if (!text.length()) return false;
  im = Image();
  for_lines(text, [&](const String& k, const String& v) {
    if (k == "ref") im.ref = v;
    else if (k == "id") im.id = v;
    else if (k == "workdir") im.workdir = v;
    else if (k == "created") im.created = (uint32_t)v.toInt();
    else if (k == "entrypoint") im.entrypoint.push_back(v);
    else if (k == "cmd") im.cmd.push_back(v);
    else if (k == "env") {
      int eq = v.indexOf('=');
      if (eq > 0) add_env(im.env, v.substring(0, eq), v.substring(eq + 1));
    }
  });
  return im.ref.length() > 0;
}

bool save_container(const Container& c) {
  String t = "name " + esc(c.name) + "\nid " + c.id + "\nimage " + esc(c.image) + "\nworkdir " +
             esc(c.workdir) + "\nrestart " + (c.restart_always ? "always" : "no") + "\nrm " +
             (c.auto_remove ? "1" : "0") + "\nmemory " + String(c.memory) + "\ncreated " +
             String(c.created) + "\nstate " + c.state + "\nexit " + String(c.exit_code) +
             "\nfinished " + String(c.finished) + "\n";
  for (auto& a : c.cmd) t += "cmd " + esc(a) + "\n";
  for (auto& e : c.env) t += "env " + esc(e.first + "=" + e.second) + "\n";
  for (auto& m : c.mounts) t += "mount " + esc(m.source + ":" + m.target) + "\n";
  for (auto& p : c.ports) t += "port " + String(p.host) + ":" + String(p.container) + "\n";
  return vfs::write_text(container_dir(c.name) + "/config", t.c_str());
}

bool load_container(const String& name, Container& c) {
  String text = read_file(container_dir(name) + "/config");
  if (!text.length()) return false;
  c = Container();
  for_lines(text, [&](const String& k, const String& v) {
    if (k == "name") c.name = v;
    else if (k == "id") c.id = v;
    else if (k == "image") c.image = v;
    else if (k == "workdir") c.workdir = v;
    else if (k == "restart") c.restart_always = v == "always";
    else if (k == "rm") c.auto_remove = v == "1";
    else if (k == "memory") c.memory = (uint32_t)v.toInt();
    else if (k == "created") c.created = (uint32_t)v.toInt();
    else if (k == "state") c.state = v;
    else if (k == "exit") c.exit_code = v.toInt();
    else if (k == "finished") c.finished = (uint32_t)v.toInt();
    else if (k == "cmd") c.cmd.push_back(v);
    else if (k == "env") {
      int eq = v.indexOf('=');
      if (eq > 0) add_env(c.env, v.substring(0, eq), v.substring(eq + 1));
    } else if (k == "mount") {
      int colon = v.indexOf(':');
      if (colon > 0) c.mounts.push_back({v.substring(0, colon), v.substring(colon + 1)});
    } else if (k == "port") {
      int colon = v.indexOf(':');
      if (colon > 0)
        c.ports.push_back({(uint16_t)v.substring(0, colon).toInt(), (uint16_t)v.substring(colon + 1).toInt()});
    }
  });
  return c.name.length() > 0;
}

void list_names(const char* dir, std::vector<String>& out) {
  std::vector<vfs::Entry> entries;
  const char* err;
  if (!vfs::list(dir, entries, &err)) return;
  for (auto& e : entries)
    if (e.dir) out.push_back(e.name);
}

void all_containers(std::vector<Container>& out) {
  std::vector<String> names;
  list_names(kContainers, names);
  for (auto& n : names) {
    Container c;
    if (load_container(n, c)) out.push_back(c);
  }
}

void all_images(std::vector<Image>& out) {
  std::vector<String> refs;
  list_names(kImages, refs);
  for (auto& r : refs) {
    Image im;
    if (load_image(r, im)) out.push_back(im);
  }
}

// ------------------------------------------------------------------ files
void make_dirs(const String& path) {
  String cur;
  const char* err;
  int i = 1;
  while (i <= (int)path.length()) {
    int j = path.indexOf('/', i);
    if (j < 0) j = path.length();
    cur = path.substring(0, j);
    if (cur.length() && !vfs::exists(cur)) vfs::make_dir(cur, &err);
    i = j + 1;
  }
}

size_t tree_size(const String& path) {
  if (!vfs::is_dir(path)) return vfs::file_size(path);
  size_t total = 0;
  std::vector<vfs::Entry> entries;
  const char* err;
  if (!vfs::list(path, entries, &err)) return 0;
  for (auto& e : entries) total += e.dir ? tree_size(vfs::join(path, e.name)) : e.size;
  return total;
}

size_t fs_free() {
  size_t total = hal::fs_total(), used = hal::fs_used();
  return total > used ? total - used : 0;
}

bool copy_file(const String& from, const String& to) {
  File in = vfs::open(from, "r");
  if (!in) return false;
  File out = vfs::open(to, "w");
  if (!out) {
    in.close();
    return false;
  }
  uint8_t buf[256];
  bool ok = true;
  for (;;) {
    int n = in.read(buf, sizeof(buf));
    if (n <= 0) break;
    if (out.write(buf, n) != (size_t)n) {
      ok = false;
      break;
    }
  }
  in.close();
  out.close();
  return ok;
}

// Copies the contents of folder `from` into folder `to` (created if needed).
bool copy_tree(const String& from, const String& to) {
  make_dirs(to);
  std::vector<vfs::Entry> entries;
  const char* err;
  if (!vfs::list(from, entries, &err)) return false;
  for (auto& e : entries) {
    String a = vfs::join(from, e.name), b = vfs::join(to, e.name);
    if (e.dir ? !copy_tree(a, b) : !copy_file(a, b)) return false;
  }
  return true;
}

bool remove_path(const String& path) {
  const char* err = nullptr;
  if (!vfs::exists(path)) return true;
  return vfs::is_dir(path) ? vfs::remove_tree(path, &err) : vfs::remove_file(path, &err);
}

// Prints a log or file: bare \n becomes \r\n for the terminal.
void print_text(Tty& o, const char* s, size_t n, char& prev) {
  for (size_t i = 0; i < n; i++) {
    if (s[i] == '\n' && prev != '\r') o.write((uint8_t)'\r');
    o.write((uint8_t)s[i]);
    prev = s[i];
  }
}

// ------------------------------------------------------------------ formatting
String human_size(size_t b) {  // Docker uses SI units: kB, MB
  char buf[16];
  if (b < 1000) snprintf(buf, sizeof(buf), "%uB", (unsigned)b);
  else if (b < 1000000) snprintf(buf, sizeof(buf), "%.3gkB", b / 1000.0);
  else snprintf(buf, sizeof(buf), "%.3gMB", b / 1000000.0);
  return buf;
}

String duration(uint32_t s) {
  if (s < 1) return "Less than a second";
  if (s < 60) return String(s) + " seconds";
  if (s < 120) return "About a minute";
  if (s < 3600) return String(s / 60) + " minutes";
  if (s < 7200) return "About an hour";
  if (s < 2 * 86400) return String(s / 3600) + " hours";
  return String(s / 86400) + " days";
}

String ago(uint32_t epoch) {
  uint32_t now = now_epoch();
  if (!epoch || !now || now < epoch) return "";
  return duration(now - epoch) + " ago";
}

String cmd_text(const std::vector<String>& cmd) {
  String s;
  for (auto& a : cmd) s += (s.length() ? " " : "") + a;
  return s.length() ? s : String("python");
}

String cell(const String& s, size_t width) {
  String o = s.length() > width ? s.substring(0, width - 1) + "~" : s;
  while (o.length() < width) o += ' ';
  return o;
}

// ------------------------------------------------------------------ state
// Brings saved states up to date: a container marked running whose program has ended
// (or that was running when the board restarted) becomes exited.
void sync_state() {
  std::vector<Container> list;
  all_containers(list);
  bool bg = pyrun::background_running();
  for (auto& c : list) {
    if (c.state != "running") continue;
    if (bg && c.name == pyrun::background_owner()) continue;
    if (pyrun::busy() && !bg && c.name == pyrun::busy_owner()) continue;  // attached elsewhere
    if (wasmrun::running(c.name)) continue;
    c.state = "exited";
    int wasm_status = wasmrun::last_status(c.name);
    if (wasm_status >= 0)
      c.exit_code = wasm_status;
    else
      c.exit_code = (!bg && c.name == pyrun::background_last_owner()) ? pyrun::background_last_status()
                                                                     : 255;  // board restarted
    c.finished = now_epoch();
    if (c.auto_remove) {
      remove_path(container_dir(c.name));
      continue;
    }
    save_container(c);
  }
}

bool is_running(const Container& c) {
  return (pyrun::background_running() && c.name == pyrun::background_owner()) ||
         (pyrun::busy() && c.name == pyrun::busy_owner()) || wasmrun::running(c.name);
}

String status_text(const Container& c) {
  if (wasmrun::running(c.name)) {
    if (wasmrun::attached(c.name)) return "Up (attached)";
    return "Up " + duration((millis() - wasmrun::started_ms(c.name)) / 1000);
  }
  if (is_running(c)) {
    if (pyrun::background_running() && c.name == pyrun::background_owner())
      return "Up " + duration((millis() - pyrun::background_started_ms()) / 1000);
    return "Up (attached)";
  }
  if (c.state == "created") return "Created";
  String s = "Exited (" + String(c.exit_code) + ")";
  String when = ago(c.finished);
  return when.length() ? s + " " + when : s;
}

// A container by name, or by a unique start of its id.
bool find_container(const String& q, Container& out, String* err) {
  if (load_container(q, out)) return true;
  std::vector<Container> list;
  all_containers(list);
  int found = 0;
  for (auto& c : list)
    if (q.length() >= 1 && c.id.startsWith(q)) {
      out = c;
      found++;
    }
  if (found == 1) return true;
  *err = found ? "multiple containers match '" + q + "'" : "No such container: " + q;
  return false;
}

bool find_image(const String& q, Image& out, String* err) {
  std::string name, tag, e;
  if (parse_name(q, name, tag, e) && load_image(S(df::image_ref(name, tag)), out))
    return true;
  std::vector<Image> list;
  all_images(list);
  for (auto& im : list)
    if (im.id.startsWith(q)) {
      out = im;
      return true;
    }
  *err = "No such image: " + q;
  return false;
}

// ------------------------------------------------------------------ built-in images
const char kHelloPy[] =
    "print('''\n"
    "Hello from a MiniLinux container!\n"
    "\n"
    "What just happened:\n"
    " 1. docker looked for the image \"hello-world\" on this board.\n"
    " 2. It unpacked the built-in hello-world image (no download needed).\n"
    " 3. It created a container: a folder of its own that this program sees as \"/\".\n"
    " 4. It ran this Python program inside it and showed you its output.\n"
    "\n"
    "Next steps:\n"
    " docker run -it python              a Python prompt in a container\n"
    " docker run -d -p 8080:80 hello-web  a web server: open http://<board>:8080\n"
    " docker ps -a                       list your containers\n"
    " docker build -t myapp .            build an image from a Dockerfile\n"
    " docker run -d --name app myapp     run it in the background\n"
    " docker logs -f app                 watch what it prints\n"
    "\n"
    "Read more: help docker, or the MiniLinux README.\n"
    "''')\n";

const char kWebServerPy[] =
    "# hello-web: a small web server for the files in /www (index.html for a folder).\n"
    "# docker run -d -p 8080:80 hello-web       then open http://<board>:8080\n"
    "# docker run -d -p 80:80 -v /root/site:/www hello-web    serves your own files\n"
    "import os\n"
    "import socket\n"
    "\n"
    "import env\n"
    "\n"
    "PORT = int(env.get('PORT', '80'))\n"
    "ROOT = '/www'\n"
    "TYPES = {'html': 'text/html', 'htm': 'text/html', 'css': 'text/css', 'txt': 'text/plain',\n"
    "         'js': 'text/javascript', 'json': 'application/json', 'svg': 'image/svg+xml',\n"
    "         'png': 'image/png', 'jpg': 'image/jpeg', 'jpeg': 'image/jpeg', 'gif': 'image/gif',\n"
    "         'ico': 'image/x-icon'}\n"
    "\n"
    "\n"
    "def head(c, status, ctype, length):\n"
    "    c.sendall(('HTTP/1.0 %s\\r\\nContent-Type: %s\\r\\nContent-Length: %d\\r\\n'\n"
    "               'Connection: close\\r\\n\\r\\n' % (status, ctype, length)).encode())\n"
    "\n"
    "\n"
    "def page(c, status, text):\n"
    "    body = ('<!doctype html><title>%s</title><h1>%s</h1>' % (status, text)).encode()\n"
    "    head(c, status, 'text/html', len(body))\n"
    "    c.sendall(body)\n"
    "    return status\n"
    "\n"
    "\n"
    "def serve(c):\n"
    "    parts = c.readline().decode().split()\n"
    "    while True:  # the request's headers: not needed here\n"
    "        line = c.readline()\n"
    "        if not line or line == b'\\r\\n':\n"
    "            break\n"
    "    if len(parts) < 2:\n"
    "        return page(c, '400 Bad Request', 'Bad request')\n"
    "    method, path = parts[0], parts[1].split('?')[0]\n"
    "    if method not in ('GET', 'HEAD'):\n"
    "        return page(c, '405 Method Not Allowed', 'Only GET is supported')\n"
    "    if '..' in path or not path.startswith('/'):\n"
    "        return page(c, '400 Bad Request', 'Bad path')\n"
    "    try:\n"
    "        st = os.stat(ROOT + path)\n"
    "        if st[0] & 0x4000:  # a folder\n"
    "            path = path.rstrip('/') + '/index.html'\n"
    "            st = os.stat(ROOT + path)\n"
    "    except OSError:\n"
    "        return page(c, '404 Not Found', 'Not found: ' + path)\n"
    "    head(c, '200 OK', TYPES.get(path.rsplit('.', 1)[-1].lower(), 'application/octet-stream'), st[6])\n"
    "    if method == 'GET':\n"
    "        with open(ROOT + path, 'rb') as f:\n"
    "            while True:\n"
    "                chunk = f.read(512)\n"
    "                if not chunk:\n"
    "                    break\n"
    "                c.sendall(chunk)\n"
    "    return '200 OK'\n"
    "\n"
    "\n"
    "s = socket.socket()\n"
    "s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)\n"
    "s.bind(('0.0.0.0', PORT))\n"
    "s.listen(2)\n"
    "print('hello-web: serving %s on port %d' % (ROOT, PORT))\n"
    "while True:\n"
    "    c, addr = s.accept()\n"
    "    c.settimeout(10)\n"
    "    try:\n"
    "        print(addr[0], serve(c))\n"
    "    except OSError as e:\n"
    "        print(addr[0], 'error', e)\n"
    "    c.close()\n";

const char kWebIndex[] =
    "<!doctype html>\n"
    "<html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\">\n"
    "<title>hello-web</title>\n"
    "<style>body{font-family:system-ui,sans-serif;max-width:40em;margin:2em auto;padding:0 1em;line-height:1.5}\n"
    "code{background:#eee;padding:0 .3em;border-radius:3px}</style></head>\n"
    "<body>\n"
    "<h1>Hello from a container on an ESP32!</h1>\n"
    "<p>This page comes from a Python web server running in a MiniLinux docker container,\n"
    "on a microcontroller with less than 1 MB of RAM.</p>\n"
    "<p>Serve your own site: put an <code>index.html</code> in <code>/root/site</code> on the board, then</p>\n"
    "<p><code>docker run -d -p 80:80 -v /root/site:/www hello-web</code></p>\n"
    "</body></html>\n";

struct Builtin {
  const char* name;
  const char* summary;
};
const Builtin kBuiltins[] = {
    {"hello-world", "prints a greeting and explains what docker did"},
    {"python", "MicroPython 1.29: the >>> prompt, or a base for your own images (FROM python)"},
    {"hello-web", "a small web server for /www: docker run -d -p 8080:80 hello-web"},
};

const Builtin* builtin_image(const std::string& name) {
  for (auto& b : kBuiltins)
    if (name == b.name) return &b;
  return nullptr;
}

String new_id() { return S(df::random_id(esp_random(), esp_random())); }

// Unpacks a built-in image under name:tag. Any tag is accepted for these.
bool pull_builtin(Tty& o, const std::string& name, const std::string& tag) {
  String ref = S(df::image_ref(name, tag));
  String dir = image_dir(ref);
  remove_path(dir);
  make_dirs(dir + "/rootfs");
  Image im;
  im.ref = ref;
  im.id = new_id();
  im.created = now_epoch();
  im.env.push_back({"PATH", "/usr/local/bin:/usr/bin:/bin"});
  if (name == "hello-world") {
    if (!vfs::write_text(dir + "/rootfs/hello.py", kHelloPy)) {
      o.print("Error: could not write the image (filesystem full?)\r\n");
      return false;
    }
    im.cmd = {"python", "/hello.py"};
  } else if (name == "hello-web") {
    make_dirs(dir + "/rootfs/app");
    make_dirs(dir + "/rootfs/www");
    if (!vfs::write_text(dir + "/rootfs/app/server.py", kWebServerPy) ||
        !vfs::write_text(dir + "/rootfs/www/index.html", kWebIndex)) {
      o.print("Error: could not write the image (filesystem full?)\r\n");
      remove_path(dir);
      return false;
    }
    im.cmd = {"python", "/app/server.py"};
    im.env.push_back({"PORT", "80"});
  } else {  // python: an empty folder and the >>> prompt
    im.cmd = {"python3"};
    im.env.push_back({"PYTHON_VERSION", "1.29.0 (MicroPython)"});
  }
  if (!save_image(dir, im)) {
    o.print("Error: could not write the image (filesystem full?)\r\n");
    remove_path(dir);
    return false;
  }
  o.printf("%s: Pulling from library/%s\r\n%s: Pull complete\r\nDigest: built-in\r\n"
           "Status: Downloaded newer image for %s\r\n",
           tag.c_str(), name.c_str(), im.id.c_str(), ref.c_str());
  return true;
}

// Downloads a WebAssembly image from Docker Hub. Prints what happens.
bool pull_remote(Context& ctx, const std::string& name, const std::string& tag) {
  Tty& o = ctx.out;
  oci::Ref ref;
  std::string perr;
  if (!oci::parse_ref(name + ":" + tag, ref, perr)) {
    o.printf("docker: %s\r\n", perr.c_str());
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("docker: no network connection: connect to Wi-Fi first (wifi connect ...)\r\n");
    return false;
  }
  String work = String(kTmp) + "/pull-" + new_id();
  make_dirs(work + "/rootfs");
  size_t free_bytes = fs_free();
  size_t space = free_bytes > kSpareBytes ? free_bytes - kSpareBytes : 0;
  registry::Pulled p;
  String err;
  if (!registry::pull(ctx, ref, work + "/rootfs", space, p, &err)) {
    o.printf("%s\r\n", err.c_str());
    remove_path(work);
    return false;
  }
  Image im;
  im.ref = S(ref.full());
  im.id = p.config_id;
  im.created = now_epoch();
  im.entrypoint = p.entrypoint;
  im.cmd = p.cmd;
  im.workdir = p.workdir;
  for (auto& e : p.env) {
    int eq = e.indexOf('=');
    if (eq > 0) add_env(im.env, e.substring(0, eq), e.substring(eq + 1));
  }
  std::vector<String> cmd = im.entrypoint;
  for (auto& a : im.cmd) cmd.push_back(a);
  std::string cerr;
  if ((cmd.empty() || !check_command(cmd, cerr)) && p.wasm.size() == 1) {
    // No command, or one for another runtime's options: run the image's only program.
    im.entrypoint.clear();
    im.cmd = {p.wasm[0].path};
  }
  if (!save_image(work, im)) {
    o.print("docker: could not save the image (filesystem full?)\r\n");
    remove_path(work);
    return false;
  }
  String dest = image_dir(im.ref);
  const char* e = nullptr;
  make_dirs(kImages);
  remove_path(dest);
  if (!vfs::rename(work, dest, &e)) {
    o.printf("docker: could not save the image: %s\r\n", e ? e : "rename failed");
    remove_path(work);
    return false;
  }
  o.printf("Digest: %s\r\nStatus: Downloaded newer image for %s\r\n", p.digest.c_str(), im.ref.c_str());
  size_t have = wasm_memory_available();
  for (auto& w : p.wasm) {
    size_t need = w.pages > 0 ? (size_t)w.pages * 65536 : 0;
    if (need + 32 * 1024 > have)
      o.printf("Note: %s needs %u KB of memory at start; this board has %u KB free for\r\n"
               "WebAssembly, so it won't run here.%s\r\n",
               w.path.c_str(), (unsigned)(need / 1024), (unsigned)(have / 1024),
               wasm_board_has_psram() ? "" : " An ESP32-S3 with PSRAM runs it.");
  }
  return true;
}

// Gets image name:tag: a built-in one is unpacked, any other comes from Docker Hub.
bool pull_image(Context& ctx, const std::string& name, const std::string& tag) {
  if (builtin_image(name)) return pull_builtin(ctx.out, name, tag);
  return pull_remote(ctx, name, tag);
}

// Makes sure image `q` is on the board, getting it if it is missing.
bool ensure_image(Context& ctx, const String& q, Image& out) {
  Tty& o = ctx.out;
  std::string name, tag, err;
  if (!parse_name(q, name, tag, err)) {
    o.printf("docker: %s\r\n", err.c_str());
    return false;
  }
  if (load_image(S(df::image_ref(name, tag)), out)) return true;
  String e;
  if (find_image(q, out, &e)) return true;  // an image id
  o.printf("Unable to find image '%s' locally\r\n", df::image_ref(name, tag).c_str());
  return pull_image(ctx, name, tag) && load_image(S(df::image_ref(name, tag)), out);
}

// ------------------------------------------------------------------ run / start
// What the container's program sees: env.py and /etc/environment with its variables.
bool write_env_files(const Container& c) {
  String root = container_dir(c.name) + "/rootfs";
  make_dirs(root + "/etc");
  make_dirs(root + "/lib");
  String etc, py = "# Written by docker: this container's environment variables.\n"
                   "# import env; env.get('NAME', 'default') or env.environ['NAME']\n"
                   "environ = {\n";
  for (auto& e : c.env) {
    etc += e.first + "=" + e.second + "\n";
    String v;  // a Python string literal
    for (size_t i = 0; i < e.second.length(); i++) {
      char ch = e.second[i];
      if (ch == '\\' || ch == '\'') v += '\\';
      if (ch == '\n') {
        v += "\\n";
        continue;
      }
      v += ch;
    }
    py += "    '" + e.first + "': '" + v + "',\n";
  }
  py += "}\n\n\ndef get(name, default=None):\n    return environ.get(name, default)\n\n\n"
        "getenv = get\n";
  return vfs::write_text(root + "/etc/environment", etc.c_str()) &&
         vfs::write_text(root + "/lib/env.py", py.c_str());
}

pyrun::Job make_job(const Container& c) {
  pyrun::Job job;
  std::vector<std::string> cmd, args;
  for (auto& a : c.cmd) cmd.push_back(D(a));
  std::string err;
  job.sandbox.root = container_dir(c.name) + "/rootfs";
  if (df::wasm_args(cmd, args)) {
    args[0] = df::join_path(D(c.workdir), args[0]);  // the program, inside the container
    job.wasm = job.sandbox.root + S(args[0]);
    for (auto& e : c.env) job.env.push_back(e.first + "=" + e.second);
  } else {
    df::python_args(cmd, args, err);  // checked when the container was made
  }
  for (auto& a : args) job.args.push_back(S(a));
  job.cwd = c.workdir;
  job.sandbox.mounts = c.mounts;
  job.ports = c.ports;
  job.log_path = container_dir(c.name) + "/log";
  job.owner = c.name;
  return job;
}

// True for a container whose program is WebAssembly (runs in wasmrun, not pyrun).
bool is_wasm(const Container& c) {
  std::vector<std::string> cmd, args;
  for (auto& a : c.cmd) cmd.push_back(D(a));
  return df::wasm_args(cmd, args);
}

// Is there room to start c? WebAssembly containers check in wasmrun (several at once);
// a Python container needs the one interpreter.
bool can_start(Tty& o, const Container& c) {
  if (is_wasm(c)) return true;
  if (!pyrun::busy()) return true;
  if (pyrun::background_running())
    o.printf("docker: Python container '%s' is already running. One Python container runs at a\r\n"
             "time (WebAssembly ones run beside it): docker stop %s first.\r\n",
             pyrun::background_owner().c_str(), pyrun::background_owner().c_str());
  else
    o.print("docker: Python is in use in another session; try again when it ends.\r\n");
  return false;
}

// Runs a container on this terminal until its program ends. Returns its exit status.
int start_attached(Context& ctx, Container& c) {
  pyrun::Job job = make_job(c);
  job.max_heap = c.memory ? c.memory : kAttachedMemory;
  c.state = "running";
  save_container(c);
  String err;
  int status = is_wasm(c) ? wasmrun::run_attached(ctx, job, &err) : pyrun::run_attached(ctx, job, &err);
  if (status < 0) {
    ctx.out.printf("docker: could not start container %s: %s\r\n", c.name.c_str(), err.c_str());
    c.state = "exited";
    c.exit_code = 127;
  } else {
    c.state = "exited";
    c.exit_code = status;
  }
  c.finished = now_epoch();
  if (c.auto_remove) {
    remove_path(container_dir(c.name));
  } else {
    save_container(c);
  }
  return status < 0 ? 125 : status;
}

bool start_background(Tty& o, Container& c) {
  pyrun::Job job = make_job(c);
  if (job.args.empty() && !is_wasm(c)) {
    o.printf("docker: container %s runs the >>> prompt, which needs a terminal: use -it, not -d\r\n",
             c.name.c_str());
    return false;
  }
  job.max_heap = c.memory ? c.memory : kBackgroundMemory;
  String err;
  bool ok = is_wasm(c) ? wasmrun::start_background(job, &err) : pyrun::start_background(job, &err);
  if (!ok) {
    o.printf("docker: could not start container %s: %s\r\n", c.name.c_str(), err.c_str());
    return false;
  }
  c.state = "running";
  save_container(c);
  return true;
}

// ------------------------------------------------------------------ commands
void usage(Tty& o) {
  o.print(
      "Usage:  docker COMMAND\r\n\r\n"
      "MiniLinux's own small container tool. Containers run Python or WebAssembly (.wasm)\r\n"
      "programs, each in a folder of its own. One Python container runs at a time; up to\r\n"
      "4 WebAssembly containers run beside it.\r\n\r\n"
      "Commands:\r\n"
      "  run [OPTIONS] IMAGE [CMD...]   create a container and start it\r\n"
      "      -d  in the background     -it  attached (the default; Ctrl-C stops it)\r\n"
      "      --name NAME   -e KEY=VALUE   -v /host/dir:/dir   -w /dir   --rm\r\n"
      "      --restart always (start again at boot)   -m 32k (Python memory)\r\n"
      "      -p 8080:80   the program's port 80 answers on the board's port 8080\r\n"
      "  ps [-a] [-q]                   list running (all) containers\r\n"
      "  start [-a] NAME | stop NAME | restart NAME\r\n"
      "  logs [-f] [--tail N] NAME      what a container printed\r\n"
      "  rm [-f] NAME...                remove containers\r\n"
      "  build -t NAME[:TAG] [-f FILE] [DIR]   build an image from a Dockerfile\r\n"
      "  images | pull IMAGE | rmi [-f] IMAGE...\r\n"
      "      pull gets WebAssembly images (platform wasi/wasm) from Docker Hub; Linux images\r\n"
      "      can't run on an ESP32. Big ones need an ESP32-S3 with PSRAM.\r\n"
      "  container prune | image prune  remove stopped containers / unused images\r\n"
      "  info | version\r\n\r\n"
      "Built-in images: hello-world, python, hello-web. Try: docker run hello-world\r\n"
      "From Docker Hub: docker run secondstate/rust-example-hello\r\n");
}

int cmd_ps(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  bool all = false, quiet = false;
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "-a") || !strcmp(argv[i], "--all")) all = true;
    else if (!strcmp(argv[i], "-q") || !strcmp(argv[i], "--quiet")) quiet = true;
    else if (!strcmp(argv[i], "-aq") || !strcmp(argv[i], "-qa")) all = quiet = true;
    else {
      o.printf("docker ps: unknown option %s\r\n", argv[i]);
      return 2;
    }
  }
  std::vector<Container> list;
  all_containers(list);
  if (!quiet)
    o.print("CONTAINER ID   IMAGE          COMMAND                CREATED          STATUS                  PORTS                  NAMES\r\n");
  for (auto& c : list) {
    if (!all && !is_running(c)) continue;
    if (quiet) {
      o.printf("%s\r\n", c.id.c_str());
      continue;
    }
    String created = ago(c.created), ports;
    for (auto& p : c.ports)
      ports += (ports.length() ? ", " : "") + String("0.0.0.0:") + p.host + "->" + p.container + "/tcp";
    o.printf("%s   %s %s %s %s %s %s\r\n", c.id.c_str(), cell(c.image, 14).c_str(),
             cell("\"" + cmd_text(c.cmd) + "\"", 22).c_str(),
             cell(created.length() ? created : String("-"), 16).c_str(), cell(status_text(c), 23).c_str(),
             cell(ports, 22).c_str(), c.name.c_str());
  }
  return 0;
}

int cmd_images(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  bool quiet = argc > 2 && !strcmp(argv[2], "-q");
  std::vector<Image> list;
  all_images(list);
  if (!quiet) o.print("REPOSITORY     TAG        IMAGE ID       CREATED          SIZE\r\n");
  for (auto& im : list) {
    if (quiet) {
      o.printf("%s\r\n", im.id.c_str());
      continue;
    }
    int colon = im.ref.lastIndexOf(':');
    String created = ago(im.created);
    o.printf("%s %s %s   %s %s\r\n", cell(im.ref.substring(0, colon), 14).c_str(),
             cell(im.ref.substring(colon + 1), 10).c_str(), im.id.c_str(),
             cell(created.length() ? created : String("-"), 16).c_str(),
             human_size(tree_size(image_dir(im.ref) + "/rootfs")).c_str());
  }
  return 0;
}

int cmd_pull(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  if (argc < 3) {
    o.print("Usage: docker pull IMAGE   (hello-world, python, or a WebAssembly image from\r\n"
            "Docker Hub, e.g. secondstate/rust-example-hello)\r\n");
    return 2;
  }
  std::string name, tag, err;
  if (!parse_name(argv[2], name, tag, err)) {
    o.printf("docker: %s\r\n", err.c_str());
    return 1;
  }
  sync_state();
  return pull_image(ctx, name, tag) ? 0 : 1;
}

// Creates a container from parsed run options. Prints errors.
struct RunOptions {
  bool detach = false, interactive = false, auto_remove = false, restart_always = false;
  String name, workdir;
  Env env;
  std::vector<pyrun::Mount> mounts;
  std::vector<pyrun::Port> ports;
  uint32_t memory = 0;
  String image;
  std::vector<String> cmd;  // overrides the image's CMD
};

bool parse_run(Tty& o, int argc, char** argv, int first, RunOptions& r) {
  int i = first;
  auto value = [&](const char* opt, String& out) -> bool {
    const char* a = argv[i];
    size_t n = strlen(opt);
    if (!strncmp(a, opt, n) && a[n] == '=') {  // --name=web
      out = a + n + 1;
      return true;
    }
    if (i + 1 >= argc) {
      o.printf("docker: flag needs an argument: %s\r\n", opt);
      return false;
    }
    out = argv[++i];
    return true;
  };
  auto is = [&](const char* a, const char* s, const char* l) {
    size_t n = l ? strlen(l) : 0;
    return !strcmp(a, s) || (l && (!strcmp(a, l) || (!strncmp(a, l, n) && a[n] == '=')));
  };
  for (; i < argc; i++) {
    const char* a = argv[i];
    if (a[0] != '-') break;
    String v;
    std::string err, k, val, src, dst;
    if (!strcmp(a, "--rm")) {
      r.auto_remove = true;
    } else if (!strcmp(a, "--detach")) {
      r.detach = true;
    } else if (!strcmp(a, "--interactive") || !strcmp(a, "--tty")) {
      r.interactive = true;
    } else if (is(a, "", "--name")) {
      if (!value("--name", v)) return false;
      if (!df::valid_container_name(D(v))) {
        o.printf("docker: invalid container name \"%s\" (letters, digits, . _ -)\r\n", v.c_str());
        return false;
      }
      r.name = v;
    } else if (is(a, "-e", "--env")) {
      if (!value(a[1] == 'e' ? "-e" : "--env", v)) return false;
      if (!df::parse_env(D(v), k, val, err)) {
        o.printf("docker: %s\r\n", err.c_str());
        return false;
      }
      add_env(r.env, S(k), S(val));
    } else if (is(a, "-v", "--volume")) {
      if (!value(a[1] == 'v' ? "-v" : "--volume", v)) return false;
      if (!df::parse_volume(D(v), src, dst, err)) {
        o.printf("docker: %s\r\n", err.c_str());
        return false;
      }
      if (!vfs::is_dir(S(src))) {
        o.printf("docker: volume folder %s does not exist (mkdir it first)\r\n", src.c_str());
        return false;
      }
      if (S(src).startsWith(String(kContainers)) || S(src).startsWith(String(kImages))) {
        o.print("docker: can't use docker's own folders as a volume\r\n");
        return false;
      }
      r.mounts.push_back({S(src), S(dst)});
    } else if (is(a, "-w", "--workdir")) {
      if (!value(a[1] == 'w' ? "-w" : "--workdir", v)) return false;
      if (!v.startsWith("/")) {
        o.print("docker: the working directory must be an absolute path\r\n");
        return false;
      }
      r.workdir = S(df::join_path("/", D(v)));
    } else if (is(a, "", "--restart")) {
      if (!value("--restart", v)) return false;
      if (v == "always" || v == "unless-stopped") r.restart_always = true;
      else if (v != "no") {
        o.printf("docker: --restart %s is not supported (use always or no)\r\n", v.c_str());
        return false;
      }
    } else if (is(a, "-m", "--memory")) {
      if (!value(a[1] == 'm' ? "-m" : "--memory", v)) return false;
      uint32_t bytes;
      if (!df::parse_size(D(v), bytes) || bytes < 16 * 1024 || bytes > 64 * 1024) {
        o.print("docker: --memory must be between 16k and 64k on this board\r\n");
        return false;
      }
      r.memory = bytes;
    } else if (is(a, "-p", "--publish")) {
      if (!value(a[1] == 'p' ? "-p" : "--publish", v)) return false;
      uint16_t host, container;
      if (!df::parse_port(D(v), host, container, err)) {
        o.printf("docker: %s\r\n", err.c_str());
        return false;
      }
      for (auto& p : r.ports)
        if (p.host == host || p.container == container) {
          o.printf("docker: port %u is published twice\r\n", host == p.host ? host : container);
          return false;
        }
      r.ports.push_back({host, container});
    } else if (a[1] != '-' && strspn(a + 1, "dit") == strlen(a + 1) && a[1]) {  // -d -it -dit
      if (strchr(a, 'd')) r.detach = true;
      if (strchr(a, 'i') || strchr(a, 't')) r.interactive = true;
    } else {
      o.printf("docker: unknown flag: %s (see docker help)\r\n", a);
      return false;
    }
  }
  if (i >= argc) {
    o.print("docker: \"docker run\" requires at least 1 argument: docker run [OPTIONS] IMAGE [CMD...]\r\n");
    return false;
  }
  if (r.detach && r.auto_remove && r.restart_always) {
    o.print("docker: --restart always and --rm can't be used together\r\n");
    return false;
  }
  r.image = argv[i++];
  for (; i < argc; i++) r.cmd.push_back(argv[i]);
  return true;
}

String unique_name() {
  for (int tries = 0; tries < 50; tries++) {
    String n = S(df::random_name(esp_random(), esp_random()));
    if (!vfs::exists(container_dir(n))) return n;
  }
  return "container_" + new_id();
}

bool create_container(Context& ctx, const RunOptions& r, Container& c) {
  Tty& o = ctx.out;
  Image im;
  if (!ensure_image(ctx, r.image, im)) return false;
  c = Container();
  c.name = r.name.length() ? r.name : unique_name();
  if (vfs::exists(container_dir(c.name))) {
    o.printf("docker: the container name \"%s\" is already in use. Remove it (docker rm %s) or\r\n"
             "choose another name.\r\n",
             c.name.c_str(), c.name.c_str());
    return false;
  }
  c.id = new_id();
  c.image = im.ref;
  c.cmd = im.entrypoint;
  for (auto& a : (r.cmd.empty() ? im.cmd : r.cmd)) c.cmd.push_back(a);
  std::string err;
  if (!check_command(c.cmd, err)) {
    o.printf("docker: %s\r\n", err.c_str());
    return false;
  }
  c.workdir = r.workdir.length() ? r.workdir : im.workdir;
  c.env = im.env;
  add_env(c.env, "HOSTNAME", c.id);
  for (auto& e : r.env) add_env(c.env, e.first, e.second);
  c.mounts = r.mounts;
  c.ports = r.ports;
  c.restart_always = r.restart_always;
  c.auto_remove = r.auto_remove;
  c.memory = r.memory;
  c.created = now_epoch();

  String src = image_dir(im.ref) + "/rootfs", dir = container_dir(c.name);
  size_t need = tree_size(src) + 1024;
  if (need + kSpareBytes > fs_free()) {
    o.printf("docker: not enough space for the container: needs %u KB, %u KB free\r\n",
             (unsigned)((need + 1023) / 1024), (unsigned)(fs_free() / 1024));
    return false;
  }
  if (!copy_tree(src, dir + "/rootfs") || !write_env_files(c) || !save_container(c)) {
    o.print("docker: could not create the container (filesystem full?)\r\n");
    remove_path(dir);
    return false;
  }
  make_dirs(dir + "/rootfs" + (c.workdir == "/" ? String() : c.workdir));
  return true;
}

int cmd_run(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  RunOptions r;
  if (!parse_run(o, argc, argv, 2, r)) return 125;
  sync_state();
  Container c;
  if (!create_container(ctx, r, c)) return 125;
  if (!can_start(o, c)) {
    remove_path(container_dir(c.name));  // never started: don't leave it behind
    return 125;
  }
  if (!r.detach) return start_attached(ctx, c);
  if (!start_background(o, c)) return 125;
  o.printf("%s\r\n", c.id.c_str());
  return 0;
}

int cmd_start(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  bool attach = false;
  String q;
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "-a") || !strcmp(argv[i], "--attach") || !strcmp(argv[i], "-ai") ||
        !strcmp(argv[i], "-i"))
      attach = true;
    else if (!q.length())
      q = argv[i];
  }
  if (!q.length()) {
    o.print("Usage: docker start [-a] CONTAINER\r\n");
    return 2;
  }
  sync_state();
  Container c;
  String err;
  if (!find_container(q, c, &err)) {
    o.printf("Error: %s\r\n", err.c_str());
    return 1;
  }
  if (is_running(c)) {
    o.printf("%s\r\n", c.name.c_str());  // already running: like Docker, nothing to do
    return 0;
  }
  if (!can_start(o, c)) return 1;
  if (attach) return start_attached(ctx, c);
  if (!start_background(o, c)) return 1;
  o.printf("%s\r\n", c.name.c_str());
  return 0;
}

bool stop_one(Tty& o, Container& c) {
  if (!is_running(c)) return true;
  if (wasmrun::running(c.name)) {
    if (wasmrun::attached(c.name)) {
      o.printf("Error: container %s is attached to a terminal; press Ctrl-C there\r\n", c.name.c_str());
      return false;
    }
    if (!wasmrun::stop(c.name, kStopTimeoutMs)) {
      o.printf("Error: container %s did not stop within %u seconds\r\n", c.name.c_str(),
               (unsigned)(kStopTimeoutMs / 1000));
      return false;
    }
    sync_state();
    return true;
  }
  if (!pyrun::background_running() || c.name != pyrun::background_owner()) {
    o.printf("Error: container %s is attached to another session; press Ctrl-C there\r\n",
             c.name.c_str());
    return false;
  }
  if (!pyrun::stop_background(kStopTimeoutMs)) {
    o.printf("Error: container %s did not stop within %u seconds\r\n", c.name.c_str(),
             (unsigned)(kStopTimeoutMs / 1000));
    return false;
  }
  sync_state();
  return true;
}

int cmd_stop(Context& ctx, int argc, char** argv, bool restart) {
  Tty& o = ctx.out;
  if (argc < 3) {
    o.printf("Usage: docker %s CONTAINER\r\n", restart ? "restart" : "stop");
    return 2;
  }
  sync_state();
  int rc = 0;
  for (int i = 2; i < argc; i++) {
    if (argv[i][0] == '-') continue;  // -t N: ignored
    Container c;
    String err;
    if (!find_container(argv[i], c, &err)) {
      o.printf("Error: %s\r\n", err.c_str());
      rc = 1;
      continue;
    }
    if (!stop_one(o, c)) {
      rc = 1;
      continue;
    }
    if (restart) {
      if (!load_container(c.name, c) || !can_start(o, c) || !start_background(o, c)) {
        rc = 1;
        continue;
      }
    }
    o.printf("%s\r\n", argv[i]);
  }
  return rc;
}

int cmd_rm(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  bool force = false;
  int rc = 0, n = 0;
  for (int i = 2; i < argc; i++)
    if (!strcmp(argv[i], "-f") || !strcmp(argv[i], "--force")) force = true;
  sync_state();
  for (int i = 2; i < argc; i++) {
    if (argv[i][0] == '-') continue;
    n++;
    Container c;
    String err;
    if (!find_container(argv[i], c, &err)) {
      o.printf("Error: %s\r\n", err.c_str());
      rc = 1;
      continue;
    }
    if (is_running(c)) {
      if (!force) {
        o.printf("Error: container %s is running: stop it first or use docker rm -f\r\n",
                 c.name.c_str());
        rc = 1;
        continue;
      }
      if (!stop_one(o, c)) {
        rc = 1;
        continue;
      }
    }
    if (!remove_path(container_dir(c.name))) {
      o.printf("Error: could not remove %s\r\n", c.name.c_str());
      rc = 1;
      continue;
    }
    o.printf("%s\r\n", argv[i]);
  }
  if (!n) {
    o.print("Usage: docker rm [-f] CONTAINER...\r\n");
    return 2;
  }
  return rc;
}

// Prints the end of the log: the last `tail` lines (or all with tail < 0).
void print_log(Tty& o, const String& dir, long tail) {
  String text = read_file(dir + "/log.old") + read_file(dir + "/log");
  int start = 0;
  if (tail == 0) {
    start = text.length();
  } else if (tail > 0) {
    int end = text.length();
    if (end > 0 && text[end - 1] == '\n') end--;
    long lines = 0;
    for (int i = end - 1; i >= 0; i--)
      if (text[i] == '\n' && ++lines == tail) {
        start = i + 1;
        break;
      }
  }
  char prev = 0;
  print_text(o, text.c_str() + start, text.length() - start, prev);
}

int cmd_logs(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  bool follow = false;
  long tail = -1;
  String q;
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "-f") || !strcmp(argv[i], "--follow")) follow = true;
    else if ((!strcmp(argv[i], "--tail") || !strcmp(argv[i], "-n")) && i + 1 < argc) {
      String t = argv[++i];
      tail = t == "all" ? -1 : t.toInt();
    } else if (!strncmp(argv[i], "--tail=", 7)) {
      tail = !strcmp(argv[i] + 7, "all") ? -1 : atol(argv[i] + 7);
    } else if (!q.length()) q = argv[i];
  }
  if (!q.length()) {
    o.print("Usage: docker logs [-f] [--tail N] CONTAINER\r\n");
    return 2;
  }
  sync_state();
  Container c;
  String err;
  if (!find_container(q, c, &err)) {
    o.printf("Error: %s\r\n", err.c_str());
    return 1;
  }
  String dir = container_dir(c.name);
  print_log(o, dir, tail);
  if (!follow) return 0;

  // Follow: print what is added to the log until Ctrl-C or the container stops.
  String path = dir + "/log";
  size_t offset = vfs::exists(path) ? vfs::file_size(path) : 0;
  char prev = 0;
  for (;;) {
    bool running = is_running(c);
    File f = vfs::open(path, "r");
    if (f) {
      size_t size = f.size();
      if (size < offset) offset = 0;  // rotated to log.old: start the new file from the top
      if (size > offset && f.seek(offset)) {
        char buf[128];
        int n;
        while ((n = f.read((uint8_t*)buf, sizeof(buf))) > 0) {
          print_text(o, buf, n, prev);
          offset += n;
        }
      }
      f.close();
    }
    if (!running) break;
    int k = term::read_key(ctx.term, 500);
    if (k == term::ctrl('c') || k == term::kGone || k == 'q') break;
  }
  return 0;
}

// ---- build
// COPY/ADD SRC... DEST inside the build. Sources are relative to the build folder and stay in it.
bool copy_step(Tty& o, const String& context, const String& rootfs, const String& workdir,
               std::vector<std::string> args) {
  std::vector<std::string> srcs;
  for (auto& a : args)
    if (a.rfind("--", 0) != 0) srcs.push_back(a);  // --chown=... and friends: no users here
  if (srcs.size() < 2) {
    o.print("Error: COPY needs a source and a destination: COPY app.py /app/\r\n");
    return false;
  }
  std::string dest_arg = srcs.back();
  srcs.pop_back();
  if (dest_arg.empty()) {
    o.print("Error: COPY needs a destination\r\n");
    return false;
  }
  String dest = S(df::join_path(D(workdir), dest_arg));
  String dest_real = dest == "/" ? rootfs : rootfs + dest;
  bool dest_is_dir = srcs.size() > 1 || dest_arg.back() == '/' || vfs::is_dir(dest_real);

  // Expand a * in the last part of a source ("*.py").
  std::vector<String> files;
  for (auto& s : srcs) {
    if (s.find("://") != std::string::npos) {
      o.print("Error: ADD from a URL is not supported; download the file first (wget)\r\n");
      return false;
    }
    String rel = S(df::join_path("/", s));
    int star = rel.indexOf('*');
    if (star < 0) {
      if (!vfs::exists(context + (rel == "/" ? String() : rel))) {
        o.printf("Error: COPY failed: file not found in build context: %s\r\n", s.c_str());
        return false;
      }
      files.push_back(rel);
      continue;
    }
    int slash = rel.lastIndexOf('/');
    if (star < slash) {
      o.printf("Error: COPY %s: * is only supported in the file name\r\n", s.c_str());
      return false;
    }
    String folder = rel.substring(0, slash), pattern = rel.substring(slash + 1);
    int st = pattern.indexOf('*');
    String pre = pattern.substring(0, st), post = pattern.substring(st + 1);
    std::vector<vfs::Entry> entries;
    const char* err;
    if (vfs::list(context + folder, entries, &err))
      for (auto& e : entries)
        if (e.name.length() >= pre.length() + post.length() && e.name.startsWith(pre) &&
            e.name.endsWith(post))
          files.push_back(folder + "/" + e.name);
    dest_is_dir = true;
  }
  if (files.empty()) {
    o.print("Error: COPY failed: no source files were specified\r\n");
    return false;
  }
  for (auto& rel : files) {
    String from = context + (rel == "/" ? String() : rel);
    if (vfs::is_dir(from)) {  // a folder: its contents go into DEST
      if (!copy_tree(from, dest_real)) return false;
      continue;
    }
    String to = dest_is_dir ? dest_real + "/" + vfs::basename(rel) : dest_real;
    int slash = to.lastIndexOf('/');
    make_dirs(to.substring(0, slash));
    if (!copy_file(from, to)) {
      o.printf("Error: COPY failed: could not write %s\r\n", to.c_str());
      return false;
    }
  }
  return true;
}

int cmd_build(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  String tag_arg, file_arg, dir_arg;
  for (int i = 2; i < argc; i++) {
    if ((!strcmp(argv[i], "-t") || !strcmp(argv[i], "--tag")) && i + 1 < argc) tag_arg = argv[++i];
    else if (!strncmp(argv[i], "--tag=", 6)) tag_arg = argv[i] + 6;
    else if ((!strcmp(argv[i], "-f") || !strcmp(argv[i], "--file")) && i + 1 < argc) file_arg = argv[++i];
    else if (!strcmp(argv[i], "-q") || !strcmp(argv[i], "--no-cache")) continue;
    else if (argv[i][0] == '-') {
      o.printf("docker build: unknown flag %s\r\n", argv[i]);
      return 2;
    } else dir_arg = argv[i];
  }
  if (!tag_arg.length()) {
    o.print("Usage: docker build -t NAME[:TAG] [-f Dockerfile] [DIR]   (DIR defaults to .)\r\n");
    return 2;
  }
  std::string name, tag, err;
  if (!parse_name(tag_arg, name, tag, err)) {
    o.printf("docker build: %s\r\n", err.c_str());
    return 1;
  }
  String context = vfs::resolve(ctx.session.cwd(), dir_arg.length() ? dir_arg.c_str() : ".");
  if (!vfs::is_dir(context)) {
    o.printf("docker build: %s is not a folder\r\n", context.c_str());
    return 1;
  }
  String file = file_arg.length() ? vfs::resolve(ctx.session.cwd(), file_arg.c_str())
                                  : vfs::join(context, "Dockerfile");
  if (!vfs::exists(file) || vfs::is_dir(file)) {
    o.printf("docker build: no Dockerfile at %s\r\n", file.c_str());
    return 1;
  }
  if (vfs::file_size(file) > kMaxDockerfile) {
    o.print("docker build: the Dockerfile is too big (16 KB at most)\r\n");
    return 1;
  }
  if (context == "/" || context.startsWith("/var/lib/docker")) {
    o.print("docker build: build from a project folder, e.g. /root/myapp\r\n");
    return 1;
  }
  std::vector<df::Instruction> steps;
  if (!df::parse(D(read_file(file)), steps, err)) {
    o.printf("docker build: Dockerfile %s\r\n", err.c_str());
    return 1;
  }
  size_t ctx_size = tree_size(context);
  if (ctx_size + kSpareBytes > fs_free()) {
    o.printf("docker build: not enough space: the build folder is %u KB, %u KB free\r\n",
             (unsigned)(ctx_size / 1024), (unsigned)(fs_free() / 1024));
    return 1;
  }
  o.printf("Sending build context to Docker daemon  %s\r\n", human_size(ctx_size).c_str());

  String work = String(kTmp) + "/build-" + new_id();
  String rootfs = work + "/rootfs";
  make_dirs(rootfs);
  Image im;
  im.ref = S(df::image_ref(name, tag));
  im.id = new_id();
  im.created = now_epoch();
  bool have_from = false, ok = true;
  int n = 0;
  for (auto& s : steps) {
    n++;
    o.printf("Step %d/%u : %s\r\n", n, (unsigned)steps.size(), s.text.c_str());
    const std::string& op = s.op;
    if (op == "ARG" && !have_from) continue;
    if (op != "FROM" && !have_from) {
      o.print("Error: the Dockerfile must start with FROM (e.g. FROM python)\r\n");
      ok = false;
      break;
    }
    if (op == "FROM") {
      if (have_from) {
        o.print("Error: multi-stage builds (a second FROM) are not supported\r\n");
        ok = false;
        break;
      }
      have_from = true;
      if (s.args.empty()) {
        o.print("Error: FROM needs an image\r\n");
        ok = false;
        break;
      }
      std::string bname, btag;
      if (s.args[0] == "scratch") {
        im.cmd.clear();
      } else if (!parse_name(S(s.args[0]), bname, btag, err)) {
        o.printf("Error: %s\r\n", err.c_str());
        ok = false;
        break;
      } else {
        // python:3.12-slim and the like all mean the built-in python image.
        if (bname == "micropython" || bname == "pypy") bname = "python";
        Image base;
        bool found = load_image(S(df::image_ref(bname, btag)), base);
        if (!found && bname == "python") found = ensure_image(ctx, "python", base);
        // Other images come from Docker Hub (WebAssembly ones; Linux ones are refused there).
        if (!found && bname != "python") found = ensure_image(ctx, S(df::image_ref(bname, btag)), base);
        if (!found) {
          o.printf("Error: base image %s not available. Use FROM python, FROM scratch, one of\r\n"
                   "your own images (docker images) or a WebAssembly image from Docker Hub.\r\n",
                   s.args[0].c_str());
          ok = false;
          break;
        }
        if (!copy_tree(image_dir(base.ref) + "/rootfs", rootfs)) {
          ok = false;
          break;
        }
        im.entrypoint = base.entrypoint;
        im.cmd = base.cmd;
        im.workdir = base.workdir;
        im.env = base.env;
        o.printf(" ---> %s\r\n", base.id.c_str());
        continue;
      }
    } else if (op == "COPY" || op == "ADD") {
      if (!copy_step(o, context, rootfs, im.workdir, s.args)) {
        ok = false;
        break;
      }
    } else if (op == "WORKDIR") {
      if (s.args.size() != 1) {
        o.print("Error: WORKDIR needs one folder\r\n");
        ok = false;
        break;
      }
      im.workdir = S(df::join_path(D(im.workdir), s.args[0]));
      make_dirs(rootfs + im.workdir);
    } else if (op == "ENV") {
      for (size_t k = 0; k + 1 < s.args.size(); k += 2) add_env(im.env, S(s.args[k]), S(s.args[k + 1]));
    } else if (op == "CMD" || op == "ENTRYPOINT") {
      std::vector<String>& target = op == "CMD" ? im.cmd : im.entrypoint;
      target.clear();
      for (auto& a : s.args) target.push_back(S(a));
    } else if (op == "RUN") {
      o.print(" ---> Skipped: RUN is not supported (there is no shell inside images).\r\n"
              "      Put the files the program needs in the build folder and COPY them.\r\n");
      continue;
    } else if (op == "EXPOSE") {
      o.print(" ---> Noted: publish the port when you run it, e.g. docker run -p 8080:80\r\n");
      continue;
    } else if (op == "LABEL" || op == "ARG" || op == "USER" || op == "VOLUME" || op == "MAINTAINER" ||
               op == "STOPSIGNAL" || op == "HEALTHCHECK" || op == "SHELL" || op == "ONBUILD") {
      o.print(" ---> Ignored on MiniLinux\r\n");
      continue;
    } else {
      o.printf("Error: unknown instruction: %s\r\n", op.c_str());
      ok = false;
      break;
    }
    o.print(" ---> Done\r\n");
  }
  if (ok && !have_from) {
    o.print("Error: the Dockerfile has no FROM\r\n");
    ok = false;
  }
  if (ok) {  // check the command now rather than at docker run
    std::vector<String> cmd = im.entrypoint;
    for (auto& a : im.cmd) cmd.push_back(a);
    if (cmd.empty()) {
      o.print("Error: the image has no command: add CMD [\"python\", \"app.py\"] (or [\"/app.wasm\"])\r\n");
      ok = false;
    } else if (!check_command(cmd, err)) {
      o.printf("Error: %s\r\n", err.c_str());
      ok = false;
    }
  }
  if (ok && !save_image(work, im)) {
    o.print("Error: could not save the image (filesystem full?)\r\n");
    ok = false;
  }
  if (ok) {
    String dest = image_dir(im.ref);
    const char* e = nullptr;
    make_dirs(kImages);
    remove_path(dest);  // a rebuild replaces the old image (containers keep their copy)
    if (!vfs::rename(work, dest, &e)) {
      o.printf("Error: could not save the image: %s\r\n", e ? e : "rename failed");
      ok = false;
    }
  }
  if (!ok) {
    remove_path(work);
    return 1;
  }
  o.printf("Successfully built %s\r\nSuccessfully tagged %s\r\n", im.id.c_str(), im.ref.c_str());
  return 0;
}

int cmd_rmi(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  bool force = false;
  int rc = 0, n = 0;
  for (int i = 2; i < argc; i++)
    if (!strcmp(argv[i], "-f") || !strcmp(argv[i], "--force")) force = true;
  std::vector<Container> containers;
  all_containers(containers);
  for (int i = 2; i < argc; i++) {
    if (argv[i][0] == '-') continue;
    n++;
    Image im;
    String err;
    if (!find_image(argv[i], im, &err)) {
      o.printf("Error: %s\r\n", err.c_str());
      rc = 1;
      continue;
    }
    String user;
    for (auto& c : containers)
      if (c.image == im.ref) user = c.name;
    if (user.length() && !force) {
      o.printf("Error: image %s is used by container %s (docker rm %s first, or rmi -f)\r\n",
               im.ref.c_str(), user.c_str(), user.c_str());
      rc = 1;
      continue;
    }
    remove_path(image_dir(im.ref));
    o.printf("Untagged: %s\r\nDeleted: %s\r\n", im.ref.c_str(), im.id.c_str());
  }
  if (!n) {
    o.print("Usage: docker rmi [-f] IMAGE...\r\n");
    return 2;
  }
  return rc;
}

int cmd_prune(Context& ctx, bool images) {
  Tty& o = ctx.out;
  sync_state();
  std::vector<Container> containers;
  all_containers(containers);
  size_t freed = 0;
  int n = 0;
  if (!images) {
    o.print("Deleted Containers:\r\n");
    for (auto& c : containers) {
      if (is_running(c)) continue;
      freed += tree_size(container_dir(c.name));
      remove_path(container_dir(c.name));
      o.printf("%s\r\n", c.id.c_str());
      n++;
    }
  } else {
    std::vector<Image> list;
    all_images(list);
    o.print("Deleted Images:\r\n");
    for (auto& im : list) {
      bool used = false;
      for (auto& c : containers)
        if (c.image == im.ref) used = true;
      if (used) continue;
      freed += tree_size(image_dir(im.ref));
      remove_path(image_dir(im.ref));
      o.printf("untagged: %s\r\n", im.ref.c_str());
      n++;
    }
  }
  o.printf("\r\nTotal reclaimed space: %s\r\n", human_size(freed).c_str());
  return 0;
}

int cmd_info(Context& ctx) {
  Tty& o = ctx.out;
  sync_state();
  std::vector<Container> containers;
  all_containers(containers);
  std::vector<Image> images;
  all_images(images);
  int running = 0;
  for (auto& c : containers)
    if (is_running(c)) running++;
  o.printf("Client: MiniLinux docker %s\r\n\r\nServer:\r\n"
           " Containers: %u\r\n  Running: %d\r\n  Stopped: %u\r\n Images: %u\r\n"
           " Runtimes: MicroPython 1.29, WebAssembly (WAMR 2.4.1 interpreter, WASI preview 1)\r\n"
           "  1 Python container + up to %d WebAssembly containers at once (%d running);\r\n"
           "  WebAssembly memory free: %u KB%s\r\n"
           " Isolation: own folder as /, own environment and log (no kernel namespaces)\r\n"
           " Operating System: MiniLinux on %s\r\n Docker Root Dir: /var/lib/docker\r\n"
           " Storage free: %u KB\r\n Memory free: %u KB\r\n",
           kVersion, (unsigned)containers.size(), running, (unsigned)(containers.size() - running),
           (unsigned)images.size(), wasmrun::kMaxRunning, wasmrun::running_count(),
           (unsigned)(wasm_memory_available() / 1024),
           wasm_board_has_psram() ? " (PSRAM)" : "", hal::chip_model(), (unsigned)(fs_free() / 1024),
           (unsigned)(hal::heap_free() / 1024));
  return 0;
}

}  // namespace

int cmd_docker(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  if (argc < 2 || !strcmp(argv[1], "help") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) {
    usage(o);
    return argc < 2 ? 1 : 0;
  }
  const char* sub = argv[1];
  // "docker container ls" and "docker image ls" style aliases
  if ((!strcmp(sub, "container") || !strcmp(sub, "image")) && argc >= 3) {
    bool image = sub[0] == 'i';
    const char* what = argv[2];
    if (!strcmp(what, "prune")) return cmd_prune(ctx, image);
    if (!strcmp(what, "ls") || !strcmp(what, "list")) {
      if (image) return cmd_images(ctx, argc - 1, argv + 1);
      return cmd_ps(ctx, argc - 1, argv + 1);
    }
    if (!strcmp(what, "rm")) return image ? cmd_rmi(ctx, argc - 1, argv + 1) : cmd_rm(ctx, argc - 1, argv + 1);
    argv++;
    argc--;
    sub = argv[1];
  }
  if (!strcmp(sub, "run")) return cmd_run(ctx, argc, argv);
  if (!strcmp(sub, "ps")) return cmd_ps(ctx, argc, argv);
  if (!strcmp(sub, "start")) return cmd_start(ctx, argc, argv);
  if (!strcmp(sub, "stop")) return cmd_stop(ctx, argc, argv, false);
  if (!strcmp(sub, "restart")) return cmd_stop(ctx, argc, argv, true);
  if (!strcmp(sub, "rm")) return cmd_rm(ctx, argc, argv);
  if (!strcmp(sub, "logs")) return cmd_logs(ctx, argc, argv);
  if (!strcmp(sub, "build")) return cmd_build(ctx, argc, argv);
  if (!strcmp(sub, "images")) return cmd_images(ctx, argc, argv);
  if (!strcmp(sub, "pull")) return cmd_pull(ctx, argc, argv);
  if (!strcmp(sub, "rmi")) return cmd_rmi(ctx, argc, argv);
  if (!strcmp(sub, "info")) return cmd_info(ctx);
  if (!strcmp(sub, "version") || !strcmp(sub, "--version") || !strcmp(sub, "-v")) {
    o.printf("Docker version %s (MiniLinux's own; runs MicroPython and WebAssembly containers)\r\n", kVersion);
    return 0;
  }
  if (!strcmp(sub, "exec") || !strcmp(sub, "attach") || !strcmp(sub, "commit") ||
      !strcmp(sub, "push") || !strcmp(sub, "compose") || !strcmp(sub, "network")) {
    o.printf("docker: '%s' is not supported on MiniLinux (see docker help)\r\n", sub);
    return 1;
  }
  o.printf("docker: '%s' is not a docker command.\r\nSee 'docker help'.\r\n", sub);
  return 1;
}

// At boot: containers that were running are marked exited, then those with --restart always
// start again in the background: every WebAssembly one, and the first Python one.
void docker_boot() {
  const pkg::Package* p = pkg::find("docker");
  if (!p || !pkg::installed(p) || !vfs::exists(kContainers)) return;
  sync_state();
  std::vector<Container> list;
  all_containers(list);
  bool python_started = false;
  for (auto& c : list) {
    if (!c.restart_always) continue;
    bool wasm = is_wasm(c);
    if (!wasm && python_started) continue;  // one Python container at a time
    StreamTty quiet(Serial);  // messages go to the serial console only
    if (start_background(quiet, c)) {
      Serial.printf("[docker] started container %s (--restart always)\r\n", c.name.c_str());
      if (!wasm) python_started = true;
    }
  }
}
