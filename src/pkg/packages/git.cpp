// git (lite): clone a public GitHub repository onto the board. It downloads the
// branch as a .tar.gz snapshot (codeload) and unpacks it, reusing the same streaming
// gunzip + tar reader as `docker pull`. This is a snapshot, not a full repository:
// there is no .git history, so commit/push/pull are not available.
#include "../../hal/net_compat.h"  // Arduino network headers first

#include <string.h>

#include <memory>
#include <vector>
#include <string>

#include "../../shell/session.h"
#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "gunzip.h"
#include "http.h"
#include "list.h"
#include "oci.h"

namespace {

std::string ends_lower(const char* s) {
  std::string r = s;
  for (auto& c : r) c = tolower((unsigned char)c);
  return r;
}

// Pulls owner and repo out of the many shapes a GitHub URL takes.
bool parse_github(const char* url, String& owner, String& repo, String& err) {
  std::string u = url;
  // git@github.com:owner/repo.git
  size_t at = u.find("git@github.com:");
  if (at != std::string::npos) u = u.substr(at + strlen("git@github.com:"));
  else {
    for (const char* pre : {"https://github.com/", "http://github.com/", "github.com/"}) {
      if (u.rfind(pre, 0) == 0) {
        u = u.substr(strlen(pre));
        break;
      }
    }
  }
  if (u.size() > 4 && ends_lower(u.c_str() + u.size() - 4) == ".git") u = u.substr(0, u.size() - 4);
  size_t slash = u.find('/');
  if (slash == std::string::npos || slash == 0 || slash + 1 >= u.size()) {
    err = "only public GitHub repos are supported, as owner/repo or a github.com URL";
    return false;
  }
  owner = u.substr(0, slash).c_str();
  std::string rest = u.substr(slash + 1);
  size_t more = rest.find('/');  // drop anything after owner/repo (tree/..., etc.)
  if (more != std::string::npos) rest = rest.substr(0, more);
  repo = rest.c_str();
  return owner.length() && repo.length();
}

// Small Print sink that just collects text (for the tiny default-branch API reply).
class TextSink : public Print {
 public:
  explicit TextSink(size_t limit) : limit_(limit) {}
  std::string text;
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* d, size_t n) override {
    if (text.size() + n > limit_) return 0;
    text.append((const char*)d, n);
    return n;
  }

 private:
  size_t limit_;
};

String default_branch(Context& ctx, const String& owner, const String& repo) {
  TextSink sink(8192);
  String url = "https://api.github.com/repos/" + owner + "/" + repo;
  http::Result r = http::get(ctx, url, sink, nullptr, "git/minilinux-1.0", true);
  if (r.code != 200) return "";
  oci::Json j;
  std::string e;
  if (!oci::parse_json(sink.text, j, e)) return "";
  return j.get_str("default_branch").c_str();
}

// Unpacks the snapshot tarball into `dest`, stripping GitHub's top "repo-branch/" folder.
class CloneSink : public Print {
 public:
  CloneSink(const String& dest, size_t space) : dest_(dest), space_(space) {
    gz_.out = [this](const uint8_t* d, size_t n) { return tar_.feed(d, n); };
    tar_.on_file = [this](const std::string& name, uint64_t) { return open_file(name); };
    tar_.on_data = [this](const uint8_t* d, size_t n) { return put(d, n); };
    tar_.on_end = [this]() { return close_file(); };
  }
  ~CloneSink() {
    if (file_) file_.close();
  }
  bool ready() const { return gz_.ready(); }

  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* d, size_t n) override {
    if (failed_) return 0;
    if (!gz_.feed(d, n) || why_.length()) {
      failed_ = true;
      return 0;
    }
    return n;
  }

  bool ok(String* err) {
    if (failed_ || why_.length()) {
      *err = why_.length() ? why_
             : String(gz_.error().size() ? gz_.error().c_str() : tar_.error().c_str());
      if (!err->length()) *err = "download failed";
      return false;
    }
    if (!gz_.finished()) {
      *err = "the download was cut short";
      return false;
    }
    return true;
  }

  int files = 0;

 private:
  // "repo-main/src/x.c" -> "src/x.c"; the bare top folder is skipped.
  bool open_file(const std::string& name) {
    size_t slash = name.find('/');
    if (slash == std::string::npos) return false;  // the top folder entry itself
    std::string rel = name.substr(slash + 1);
    if (rel.empty() || rel.back() == '/') return false;  // sub-folder entries: made on demand
    if (rel.find("..") != std::string::npos) return false;
    String real = dest_ + "/" + rel.c_str();
    int last = real.lastIndexOf('/');
    if (last > 0) make_dirs(real.substring(0, last));
    file_ = vfs::open(real, "w");
    if (!file_) {
      why_ = String("could not write ") + rel.c_str() + " (filesystem full?)";
      return false;
    }
    files++;
    return true;
  }
  bool put(const uint8_t* d, size_t n) {
    if (!file_) return true;
    written_ += n;
    if (written_ > space_) {
      why_ = "the repository is too big for the board";
      return false;
    }
    if (file_.write(d, n) != n) {
      why_ = "write failed (filesystem full?)";
      return false;
    }
    return true;
  }
  bool close_file() {
    if (file_) file_.close();
    return true;
  }
  void make_dirs(const String& path) {
    for (int i = 1; i < (int)path.length(); i++)
      if (path[i] == '/') {
        String d = path.substring(0, i);
        const char* e;
        if (!vfs::exists(d)) vfs::make_dir(d, &e);
      }
    const char* e;
    if (!vfs::exists(path)) vfs::make_dir(path, &e);
  }

  String dest_;
  size_t space_, written_ = 0;
  oci::Gunzip gz_;
  oci::TarReader tar_;
  File file_;
  String why_;
  bool failed_ = false;
};

int clone(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* url = nullptr;
  const char* dest_arg = nullptr;
  const char* branch = nullptr;
  for (int i = 2; i < argc; i++) {
    if ((!strcmp(argv[i], "-b") || !strcmp(argv[i], "--branch")) && i + 1 < argc) branch = argv[++i];
    else if (argv[i][0] == '-') continue;  // --depth etc.: ignored (always a snapshot)
    else if (!url) url = argv[i];
    else if (!dest_arg) dest_arg = argv[i];
  }
  if (!url) {
    o.print("usage: git clone [-b BRANCH] OWNER/REPO|URL [DIR]\r\n");
    return 2;
  }
  if (WiFi.status() != WL_CONNECTED) {
    o.print("git: no network connection\r\n");
    return 1;
  }
  String owner, repo, err;
  if (!parse_github(url, owner, repo, err)) {
    o.printf("git: %s\r\n", err.c_str());
    return 1;
  }
  String dest = vfs::resolve(ctx.session.cwd(), dest_arg ? dest_arg : repo.c_str());
  if (vfs::exists(dest) && !vfs::is_dir(dest)) {
    o.printf("fatal: destination path '%s' already exists and is not a directory.\r\n",
             dest_arg ? dest_arg : repo.c_str());
    return 128;
  }
  if (vfs::exists(dest)) {
    std::vector<vfs::Entry> list;
    const char* e;
    if (vfs::is_dir(dest) && vfs::list(dest, list, &e) && !list.empty()) {
      o.printf("fatal: destination path '%s' already exists and is not an empty directory.\r\n",
               dest_arg ? dest_arg : repo.c_str());
      return 128;
    }
  }

  o.printf("Cloning into '%s'...\r\n", dest_arg ? dest_arg : repo.c_str());
  String br = branch ? String(branch) : default_branch(ctx, owner, repo);
  // Branches to try, in order, skipping repeats.
  std::vector<String> tries;
  if (br.length()) tries.push_back(br);
  for (const char* b : {"main", "master"})
    if (br != b) tries.push_back(b);

  for (auto& b : tries) {
    CloneSink sink(dest, 8 * 1024 * 1024);
    if (!sink.ready()) {
      o.print("git: not enough memory to unpack the download\r\n");
      return 1;
    }
    String codeload = "https://codeload.github.com/" + owner + "/" + repo + "/tar.gz/refs/heads/" + b;
    http::Result r = http::get(ctx, codeload, sink, nullptr, "git/minilinux-1.0", true);
    if (r.code == 404 || r.code == 400) {
      continue;  // branch not found: try the next guess
    }
    if (r.code != 200) {
      o.printf("git: download failed (HTTP %d%s%s)\r\n", r.code,
               r.error.length() ? ": " : "", r.error.c_str());
      return 1;
    }
    String serr;
    if (!sink.ok(&serr)) {
      o.printf("git: %s\r\n", serr.c_str());
      return 1;
    }
    o.printf("Receiving objects: done, %d file%s (branch %s).\r\n", sink.files,
             sink.files == 1 ? "" : "s", b.c_str());
    o.print("Note: this is a snapshot without .git history (git clone --lite).\r\n");
    return 0;
  }
  o.printf("git: could not find a branch to clone (tried %s). Use -b BRANCH.\r\n",
           br.length() ? br.c_str() : "main/master");
  return 1;
}

}  // namespace

int cmd_git(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  if (argc < 2) {
    o.print("usage: git clone [-b BRANCH] OWNER/REPO|URL [DIR]\r\n"
            "       git version\r\n"
            "MiniLinux git downloads a snapshot of a public GitHub repo (no history).\r\n");
    return 1;
  }
  const char* sub = argv[1];
  if (!strcmp(sub, "clone")) return clone(ctx, argc, argv);
  if (!strcmp(sub, "version") || !strcmp(sub, "--version")) {
    o.print("git version 2.minilinux (snapshot clone only)\r\n");
    return 0;
  }
  if (!strcmp(sub, "pull") || !strcmp(sub, "fetch") || !strcmp(sub, "push") ||
      !strcmp(sub, "commit") || !strcmp(sub, "status") || !strcmp(sub, "init") ||
      !strcmp(sub, "add") || !strcmp(sub, "log")) {
    o.printf("git: '%s' needs a real local repository, which MiniLinux's lite git does not keep.\r\n"
             "It can only `git clone` a snapshot of a public GitHub repo. Re-clone to update.\r\n",
             sub);
    return 1;
  }
  o.printf("git: '%s' is not supported (only clone and version).\r\n", sub);
  return 1;
}
