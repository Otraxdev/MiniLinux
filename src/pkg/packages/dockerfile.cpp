#include "dockerfile.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

namespace dockerfile {
namespace {

std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && isspace((unsigned char)s[a])) a++;
  while (b > a && isspace((unsigned char)s[b - 1])) b--;
  return s.substr(a, b - a);
}

std::string upper(std::string s) {
  for (auto& c : s) c = (char)toupper((unsigned char)c);
  return s;
}

// ["a", "b c"] -> {a, "b c"}. Only JSON strings, as Docker accepts.
bool parse_json_array(const std::string& s, std::vector<std::string>& out, std::string& err) {
  size_t i = 1;  // after '['
  auto skip = [&] {
    while (i < s.size() && isspace((unsigned char)s[i])) i++;
  };
  skip();
  if (i < s.size() && s[i] == ']') return trim(s.substr(i + 1)).empty();
  for (;;) {
    skip();
    if (i >= s.size() || s[i] != '"') {
      err = "expected a \"string\" in the [...] list";
      return false;
    }
    i++;
    std::string word;
    for (;;) {
      if (i >= s.size()) {
        err = "missing closing \" in the [...] list";
        return false;
      }
      char c = s[i++];
      if (c == '"') break;
      if (c == '\\' && i < s.size()) {
        char e = s[i++];
        switch (e) {
          case 'n': word += '\n'; break;
          case 't': word += '\t'; break;
          default: word += e;  // \" \\ \/
        }
      } else {
        word += c;
      }
    }
    out.push_back(word);
    skip();
    if (i < s.size() && s[i] == ',') {
      i++;
      continue;
    }
    if (i < s.size() && s[i] == ']') {
      i++;
      skip();
      if (i != s.size()) {
        err = "unexpected text after ]";
        return false;
      }
      return true;
    }
    err = "expected , or ] in the [...] list";
    return false;
  }
}

bool valid_env_key(const std::string& k) {
  if (k.empty() || isdigit((unsigned char)k[0])) return false;
  for (char c : k)
    if (!isalnum((unsigned char)c) && c != '_') return false;
  return true;
}

bool name_chars(const std::string& s, size_t max) {
  if (s.empty() || s.size() > max || !isalnum((unsigned char)s[0])) return false;
  for (char c : s)
    if (!isalnum((unsigned char)c) && c != '.' && c != '_' && c != '-') return false;
  return true;
}

// The parts of an instruction after its keyword.
bool parse_args(Instruction& ins, const std::string& rest, std::string& err) {
  const std::string& op = ins.op;
  if (op == "CMD" || op == "ENTRYPOINT" || op == "RUN") {
    if (!rest.empty() && rest[0] == '[') return parse_json_array(rest, ins.args, err);
    return split_words(rest, ins.args, err);
  }
  if (op == "ENV") {
    std::vector<std::string> words;
    if (!split_words(rest, words, err)) return false;
    if (words.empty()) {
      err = "ENV needs KEY=VALUE";
      return false;
    }
    if (words[0].find('=') == std::string::npos) {  // old form: ENV KEY some value
      if (!valid_env_key(words[0])) {
        err = "bad variable name '" + words[0] + "'";
        return false;
      }
      size_t sp = rest.find_first_of(" \t");
      std::vector<std::string> value_words;
      if (sp != std::string::npos && !split_words(trim(rest.substr(sp)), value_words, err)) return false;
      std::string v;
      for (size_t i = 0; i < value_words.size(); i++) v += (i ? " " : "") + value_words[i];
      ins.args = {words[0], v};
      return true;
    }
    for (auto& w : words) {
      std::string k, v;
      if (!parse_env(w, k, v, err)) return false;
      ins.args.push_back(k);
      ins.args.push_back(v);
    }
    return true;
  }
  if ((op == "COPY" || op == "ADD") && !rest.empty() && rest[0] == '[')
    return parse_json_array(rest, ins.args, err);
  return split_words(rest, ins.args, err);
}

const char* const kAdjectives[] = {
    "admiring", "brave",   "busy",    "clever",  "cool",     "eager",   "elegant", "epic",
    "focused",  "friendly", "gentle", "happy",   "jolly",    "keen",    "kind",    "lucid",
    "magical",  "nifty",   "quirky",  "relaxed", "serene",   "sharp",   "sleepy",  "tender",
    "trusting", "upbeat",  "vibrant", "wizardly", "youthful", "zealous", "zen",    "bold"};
const char* const kNames[] = {
    "babbage", "bohr",    "curie",   "darwin",   "dijkstra", "einstein", "euler",  "faraday",
    "feynman", "gauss",   "hopper",  "hypatia",  "johnson",  "kepler",   "knuth",  "lamarr",
    "lovelace", "maxwell", "meitner", "newton",  "noether",  "pascal",   "ritchie", "shannon",
    "tesla",   "thompson", "torvalds", "turing", "volta",    "wozniak",  "wu",     "yonath"};

}  // namespace

bool split_words(const std::string& s, std::vector<std::string>& out, std::string& err) {
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && isspace((unsigned char)s[i])) i++;
    if (i >= s.size()) break;
    std::string word;
    while (i < s.size() && !isspace((unsigned char)s[i])) {
      char c = s[i++];
      if (c == '"' || c == '\'') {
        char q = c;
        bool closed = false;
        while (i < s.size()) {
          char d = s[i++];
          if (d == q) {
            closed = true;
            break;
          }
          if (d == '\\' && q == '"' && i < s.size()) d = s[i++];
          word += d;
        }
        if (!closed) {
          err = std::string("missing closing ") + q;
          return false;
        }
      } else if (c == '\\' && i < s.size()) {
        word += s[i++];
      } else {
        word += c;
      }
    }
    out.push_back(word);
  }
  return true;
}

bool parse(const std::string& text, std::vector<Instruction>& out, std::string& err) {
  out.clear();
  std::string logical;  // an instruction, possibly joined from several lines
  int first_line = 0, line_no = 0;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t nl = text.find('\n', pos);
    if (nl == std::string::npos) nl = text.size();
    std::string line = text.substr(pos, nl - pos);
    pos = nl + 1;
    line_no++;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::string t = trim(line);
    if (t.empty() || t[0] == '#') {
      if (pos > text.size() && !logical.empty()) {
        err = "line " + std::to_string(first_line) + ": the last line ends with \\";
        return false;
      }
      continue;
    }
    if (logical.empty()) first_line = line_no;
    bool more = t.back() == '\\';
    if (more) t = trim(t.substr(0, t.size() - 1));
    logical += (logical.empty() ? "" : " ") + t;
    if (more) {
      if (pos > text.size()) {
        err = "line " + std::to_string(first_line) + ": the last line ends with \\";
        return false;
      }
      continue;
    }

    Instruction ins;
    size_t sp = logical.find_first_of(" \t");
    ins.op = upper(logical.substr(0, sp));
    std::string rest = sp == std::string::npos ? "" : trim(logical.substr(sp));
    ins.text = ins.op + (rest.empty() ? "" : " " + rest);
    std::string e;
    if (!parse_args(ins, rest, e)) {
      err = "line " + std::to_string(first_line) + ": " + e;
      return false;
    }
    out.push_back(ins);
    logical.clear();
  }
  if (out.empty()) {
    err = "the Dockerfile is empty";
    return false;
  }
  return true;
}

bool parse_image_ref(const std::string& ref, std::string& name, std::string& tag, std::string& err) {
  if (ref.find('/') != std::string::npos || ref.find('@') != std::string::npos) {
    err = "invalid reference format: only local images such as 'myapp' or 'myapp:1.0' (no registries)";
    return false;
  }
  size_t colon = ref.find(':');
  name = ref.substr(0, colon);
  tag = colon == std::string::npos ? "latest" : ref.substr(colon + 1);
  for (char c : name)
    if (isupper((unsigned char)c)) {
      err = "invalid reference format: repository name must be lowercase";
      return false;
    }
  if (!name_chars(name, 40) || !name_chars(tag, 40)) {
    err = "invalid reference format: '" + ref + "'";
    return false;
  }
  return true;
}

std::string image_ref(const std::string& name, const std::string& tag) { return name + ":" + tag; }

bool valid_container_name(const std::string& s) { return name_chars(s, 40); }

std::string random_name(uint32_t r1, uint32_t r2) {
  return std::string(kAdjectives[r1 % 32]) + "_" + kNames[r2 % 32];
}

std::string random_id(uint32_t r1, uint32_t r2) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%06x%06x", (unsigned)(r1 & 0xffffff), (unsigned)(r2 & 0xffffff));
  return buf;
}

std::string join_path(const std::string& dir, const std::string& path) {
  std::string full = (!path.empty() && path[0] == '/') ? path : dir + "/" + path;
  std::vector<std::string> parts;
  size_t i = 0;
  while (i <= full.size()) {
    size_t j = full.find('/', i);
    if (j == std::string::npos) j = full.size();
    std::string p = full.substr(i, j - i);
    i = j + 1;
    if (p.empty() || p == ".") continue;
    if (p == "..") {
      if (!parts.empty()) parts.pop_back();
      continue;
    }
    parts.push_back(p);
  }
  std::string out;
  for (auto& p : parts) out += "/" + p;
  return out.empty() ? "/" : out;
}

bool parse_volume(const std::string& spec, std::string& source, std::string& target, std::string& err) {
  size_t colon = spec.find(':');
  if (colon == std::string::npos) {
    err = "volume must be HOST_FOLDER:CONTAINER_FOLDER, e.g. -v /root/data:/data";
    return false;
  }
  std::string s = spec.substr(0, colon), t = spec.substr(colon + 1);
  size_t mode = t.find(':');  // ":ro" / ":rw" accepted and ignored
  if (mode != std::string::npos) t = t.substr(0, mode);
  if (s.empty() || s[0] != '/' || t.empty() || t[0] != '/') {
    err = "volume folders must be absolute paths, e.g. -v /root/data:/data";
    return false;
  }
  source = join_path("/", s);
  target = join_path("/", t);
  if (target == "/") {
    err = "can't mount a volume over the container's /";
    return false;
  }
  return true;
}

bool parse_env(const std::string& spec, std::string& key, std::string& value, std::string& err) {
  size_t eq = spec.find('=');
  key = spec.substr(0, eq);
  value = eq == std::string::npos ? "" : spec.substr(eq + 1);
  if (!valid_env_key(key)) {
    err = "bad variable name '" + key + "' (use letters, digits and _)";
    return false;
  }
  if (eq == std::string::npos) {
    err = "environment variable needs a value: " + key + "=VALUE";
    return false;
  }
  return true;
}

bool parse_size(const std::string& s, uint32_t& bytes) {
  if (s.empty() || !isdigit((unsigned char)s[0])) return false;
  char* end;
  unsigned long v = strtoul(s.c_str(), &end, 10);
  std::string unit = upper(end);
  if (unit == "" || unit == "B") {
  } else if (unit == "K" || unit == "KB") {
    v *= 1024;
  } else if (unit == "M" || unit == "MB") {
    v *= 1024 * 1024;
  } else {
    return false;
  }
  if (v > 0xffffffffUL) return false;
  bytes = (uint32_t)v;
  return true;
}

bool python_args(const std::vector<std::string>& cmd, std::vector<std::string>& args, std::string& err) {
  args.clear();
  if (cmd.empty()) return true;  // no CMD: the python image's >>> prompt
  std::string prog = cmd[0];
  size_t slash = prog.rfind('/');
  if (slash != std::string::npos) prog = prog.substr(slash + 1);
  if (prog != "python" && prog != "python3" && prog != "micropython") {
    err = "'" + cmd[0] +
          "': MiniLinux containers run Python or WebAssembly programs (e.g. CMD [\"python\", \"app.py\"] or CMD [\"/app.wasm\"])";
    return false;
  }
  size_t i = 1;
  while (i < cmd.size() && (cmd[i] == "-u" || cmd[i] == "-B" || cmd[i] == "-O" || cmd[i] == "-OO"))
    i++;  // CPython options that change nothing here
  if (i < cmd.size() && cmd[i] == "-m") {
    err = "python -m is not supported; run the script file instead";
    return false;
  }
  if (i < cmd.size() && cmd[i] == "-c" && i + 1 >= cmd.size()) {
    err = "python -c needs some code";
    return false;
  }
  if (i < cmd.size() && cmd[i][0] == '-' && cmd[i] != "-c") {
    err = "python option '" + cmd[i] + "' is not supported";
    return false;
  }
  args.assign(cmd.begin() + i, cmd.end());
  return true;
}

bool wasm_args(const std::vector<std::string>& cmd, std::vector<std::string>& args) {
  args.clear();
  size_t i = 0;
  if (i < cmd.size()) {
    std::string prog = cmd[i];
    size_t slash = prog.rfind('/');
    if (slash != std::string::npos) prog = prog.substr(slash + 1);
    if (prog == "wasmtime" || prog == "wasmedge" || prog == "wasmer" || prog == "iwasm") {
      i++;
      if (i < cmd.size() && cmd[i] == "run") i++;
    }
  }
  if (i >= cmd.size()) return false;
  const std::string& f = cmd[i];
  if (f.size() < 6 || f.compare(f.size() - 5, 5, ".wasm") != 0) return false;
  args.assign(cmd.begin() + i, cmd.end());
  return true;
}

static bool port_number(const std::string& s, uint16_t& out) {
  if (s.empty() || s.size() > 5) return false;
  uint32_t v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
    v = v * 10 + (c - '0');
  }
  if (v < 1 || v > 65535) return false;
  out = (uint16_t)v;
  return true;
}

bool parse_port(const std::string& spec, uint16_t& host, uint16_t& container, std::string& err) {
  std::string s = spec;
  size_t slash = s.find('/');
  if (slash != std::string::npos) {
    std::string proto = s.substr(slash + 1);
    if (proto != "tcp") {
      err = "-p " + spec + ": only tcp ports are supported";
      return false;
    }
    s = s.substr(0, slash);
  }
  std::vector<std::string> parts;
  size_t pos = 0;
  for (;;) {
    size_t c = s.find(':', pos);
    parts.push_back(s.substr(pos, c == std::string::npos ? std::string::npos : c - pos));
    if (c == std::string::npos) break;
    pos = c + 1;
  }
  if (parts.size() == 3) {  // an address: the board has one, so any is the same
    if (parts[0] != "0.0.0.0" && parts[0] != "" && parts[0] != "127.0.0.1") {
      err = "-p " + spec + ": the address must be 0.0.0.0";
      return false;
    }
    parts.erase(parts.begin());
  }
  bool ok = parts.size() == 1 ? port_number(parts[0], host) && port_number(parts[0], container)
          : parts.size() == 2 ? port_number(parts[0], host) && port_number(parts[1], container)
                              : false;
  if (!ok) {
    err = "invalid port \"" + spec + "\": use -p BOARD_PORT:CONTAINER_PORT, e.g. -p 8080:80";
    return false;
  }
  if (host == 22) {
    err = "-p " + spec + ": port 22 is the board's SSH login";
    return false;
  }
  return true;
}

}  // namespace dockerfile
