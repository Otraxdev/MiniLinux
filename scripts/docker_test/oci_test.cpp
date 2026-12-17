// Host-side checks for src/pkg/packages/oci.cpp. Built and run by scripts/test_docker.py.
//   oci_test                      unit checks (names, JSON, manifests from fixtures/)
//   oci_test tar FILE.tar OUTDIR  extract the .wasm files of a layer, stripped; print sizes
//   oci_test tgz FILE.tgz OUTDIR  the same for a gzipped layer (as Docker Hub sends them)
//   oci_test gunzip IN.gz OUT     unpack a .gz file with the board's gunzip
#include <stdio.h>

#include <fstream>
#include <sstream>

#ifndef OCI_TEST_NO_GUNZIP  // gunzip needs miniz (the board has it in ROM)
#include "../../src/pkg/packages/gunzip.h"
#endif
#include "../../src/pkg/packages/oci.h"

using namespace oci;

static int failures = 0;
#define CHECK(c)                                                  \
  do {                                                            \
    if (!(c)) {                                                   \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);         \
      failures++;                                                 \
    }                                                             \
  } while (0)

static std::string slurp(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

#ifndef OCI_TEST_NO_GUNZIP
// Unpacks in odd-sized pieces, as from the network. Returns false on an error.
static bool gunzip_all(const std::string& in, std::string& out) {
  Gunzip g;
  g.out = [&](const uint8_t* d, size_t n) {
    out.append((const char*)d, n);
    return true;
  };
  for (size_t i = 0; i < in.size(); i += 777) {
    size_t n = in.size() - i < 777 ? in.size() - i : 777;
    if (!g.feed((const uint8_t*)in.data() + i, n)) {
      printf("gunzip error: %s\n", g.error().c_str());
      return false;
    }
  }
  if (!g.finished()) {
    printf("gunzip error: cut short\n");
    return false;
  }
  return true;
}

#endif

static int tar_mode(const char* tar, const char* outdir, bool gz) {
  std::string data = slurp(tar);
  if (gz) {
#ifdef OCI_TEST_NO_GUNZIP
    printf("built without gunzip\n");
    return 1;
#else
    std::string plain;
    if (!gunzip_all(data, plain)) return 1;
    data.swap(plain);
#endif
  }
  TarReader t;
  WasmStripper* w = nullptr;
  FILE* out = nullptr;
  std::string current;
  t.on_file = [&](const std::string& name, uint64_t) {
    if (name.size() < 5 || name.compare(name.size() - 5, 5, ".wasm")) return false;
    current = name;
    std::string base = name.substr(name.rfind('/') + 1);
    out = fopen((std::string(outdir) + "/" + base).c_str(), "wb");
    w = new WasmStripper();
    w->out = [&](const uint8_t* d, size_t n) { return fwrite(d, 1, n, out) == n; };
    return true;
  };
  t.on_data = [&](const uint8_t* d, size_t n) { return w->feed(d, n); };
  t.on_end = [&]() {
    bool ok = w->finish();
    printf("%s in=%llu out=%llu pages=%lld %s\n", current.c_str(), (unsigned long long)w->bytes_in(),
           (unsigned long long)w->bytes_out(), (long long)w->initial_pages(), ok ? "ok" : w->error().c_str());
    fclose(out);
    delete w;
    return ok;
  };
  for (size_t i = 0; i < data.size(); i += 1000) {  // in pieces, as from the network
    size_t n = data.size() - i < 1000 ? data.size() - i : 1000;
    if (!t.feed((const uint8_t*)data.data() + i, n)) {
      printf("tar error: %s\n", t.error().c_str());
      return 1;
    }
  }
  printf("finished=%d\n", t.finished());
  return 0;
}

int main(int argc, char** argv) {
  if (argc == 4 && std::string(argv[1]) == "tar") return tar_mode(argv[2], argv[3], false);
  if (argc == 4 && std::string(argv[1]) == "tgz") return tar_mode(argv[2], argv[3], true);
#ifndef OCI_TEST_NO_GUNZIP
  if (argc == 4 && std::string(argv[1]) == "gunzip") {
    std::string out;
    if (!gunzip_all(slurp(argv[2]), out)) return 1;
    std::ofstream(argv[3], std::ios::binary) << out;
    return 0;
  }
#endif
  std::string dir = argc > 1 ? argv[1] : "scripts/docker_test/fixtures";
  std::string err;

  Ref r;
  CHECK(parse_ref("nginx", r, err) && r.repo == "library/nginx" && r.tag == "latest" && r.full() == "nginx:latest");
  CHECK(parse_ref("docker.io/library/nginx:1.27-alpine", r, err) && r.repo == "library/nginx" &&
        r.tag == "1.27-alpine" && r.name() == "nginx");
  CHECK(parse_ref("wasmedge/example-wasi", r, err) && r.repo == "wasmedge/example-wasi" &&
        dir_name(r) == "wasmedge+example-wasi:latest");
  CHECK(!parse_ref("ghcr.io/foo/bar", r, err));
  CHECK(!parse_ref("localhost/foo", r, err));
  CHECK(!parse_ref("nginx@sha256:00", r, err));
  CHECK(!parse_ref("Nginx", r, err));
  CHECK(!parse_ref("a/b/c", r, err));
  CHECK(!parse_ref("../x", r, err));
  CHECK(!parse_ref("a:", r, err));
  CHECK(!parse_ref("", r, err));
  CHECK(valid_digest("sha256:5cf93dcbdcd876bd1abadcde4c22b0403ae22486710b8a8eb8d75cb23ea36ce5"));
  CHECK(!valid_digest("sha256:../../etc"));

  Json j;
  CHECK(parse_json("{\"a\":[1,true,null,\"x\\u00e9\\n\"],\"b\":{\"c\":-2.5e1}}", j, err));
  CHECK(j.get("a")->arr.size() == 4 && j.get("a")->arr[3].str == "x\xc3\xa9\n");
  CHECK(j.get("b")->get("c")->num == -25);
  CHECK(!parse_json("{\"a\":}", j, err));
  CHECK(!parse_json("{\"a\":1} x", j, err));
  CHECK(!parse_json(std::string(100, '['), j, err));  // too deep
  CHECK(json_top_string("{\"token\":\"abc\",\"x\":1}", "token") == "abc");

  // nginx: a Linux-only multi-platform image
  Manifest m;
  CHECK(parse_manifest(slurp(dir + "/nginx_index.json"), m, err));
  CHECK(m.is_index && m.manifests.size() >= 4);
  Descriptor d;
  std::string platforms;
  CHECK(!pick_wasm(m, d, platforms));
  CHECK(platforms.find("linux/amd64") != std::string::npos && platforms.find("unknown") == std::string::npos);

  // A made-up index with a wasm entry
  CHECK(parse_manifest("{\"manifests\":[{\"digest\":\"sha256:" + std::string(64, 'a') +
                           "\",\"size\":1,\"platform\":{\"os\":\"linux\",\"architecture\":\"amd64\"}},"
                           "{\"digest\":\"sha256:" + std::string(64, 'b') +
                           "\",\"size\":2,\"platform\":{\"os\":\"wasip1\",\"architecture\":\"wasm\"}}]}",
                       m, err));
  CHECK(pick_wasm(m, d, platforms) && d.digest == "sha256:" + std::string(64, 'b'));

  CHECK(parse_manifest(slurp(dir + "/a_manifest.json"), m, err) && !m.is_index && m.layers.size() == 1);
  CHECK(m.layers[0].size == 522804 && m.config.size == 660);
  CHECK(parse_manifest(slurp(dir + "/b_manifest.json"), m, err) && m.layers.size() == 1);
  CHECK(!parse_manifest("{\"errors\":[{\"code\":\"UNAUTHORIZED\",\"message\":\"authentication required\"}]}", m, err) &&
        err == "authentication required");

  ImageConfig c;
  CHECK(parse_config(slurp(dir + "/a_config.json"), c, err));
  CHECK(c.os == "linux" && c.cmd.size() == 1 && c.cmd[0] == "/wasi_example_main.wasm" && c.entrypoint.empty());
  CHECK(parse_config(slurp(dir + "/b_config.json"), c, err));
  CHECK(c.os == "wasi" && c.arch == "wasm" && c.entrypoint.size() == 1 && c.entrypoint[0] == "/hello.wasm" &&
        c.workdir == "/" && c.env.size() == 1);

  // WasmStripper on a small module: header, custom section, import of memory (2 pages), custom.
  std::string mod("\0asm\1\0\0\0", 8);
  mod += std::string("\0\x05\x03" "dbgX", 7);  // custom section "dbg" + 1 byte
  std::string imp("\x01\x03" "env" "\x06" "memory" "\x02\x00\x02", 15);
  mod += std::string("\x02") + (char)imp.size() + imp;
  mod += std::string("\0\x02\x01" "a", 4);
  WasmStripper w;
  std::string out;
  w.out = [&](const uint8_t* p, size_t n) {
    out.append((const char*)p, n);
    return true;
  };
  for (char ch : mod) CHECK(w.feed((const uint8_t*)&ch, 1));  // byte by byte
  CHECK(w.finish());
  CHECK(out == std::string("\0asm\1\0\0\0", 8) + "\x02" + (char)imp.size() + imp);
  CHECK(w.initial_pages() == 2);
  WasmStripper bad;
  CHECK(!bad.feed((const uint8_t*)"\0asm\x0d\0\x01\0", 8));  // a component
  WasmStripper cut;
  CHECK(cut.feed((const uint8_t*)mod.data(), 12) && !cut.finish());

  if (failures) {
    printf("%d check(s) failed\n", failures);
    return 1;
  }
  printf("all oci checks passed\n");
  return 0;
}
