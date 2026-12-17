// Host-side checks for src/pkg/packages/dockerfile.cpp. Built and run by scripts/test_docker.py.
#include <stdio.h>

#include "../../src/pkg/packages/dockerfile.h"

using namespace dockerfile;

static int failures = 0;
#define CHECK(c)                                                  \
  do {                                                            \
    if (!(c)) {                                                   \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);         \
      failures++;                                                 \
    }                                                             \
  } while (0)

typedef std::vector<std::string> V;

int main() {
  std::string err;
  std::vector<Instruction> ins;

  // A typical Dockerfile: comments, continuation, JSON and shell forms, both ENV forms.
  CHECK(parse("# my app\nFROM python:3.12-slim\n\nWORKDIR /app\nCOPY app.py \\\n  util.py ./\n"
              "ENV MODE=fast COLOR=\"dark blue\"\nenv NAME some value\n"
              "CMD [\"python\", \"app.py\", \"--x=\\\"y\\\"\"]\r\n",
              ins, err));
  CHECK(ins.size() == 6);
  CHECK(ins[0].op == "FROM" && ins[0].args == V{"python:3.12-slim"});
  CHECK(ins[2].op == "COPY" && (ins[2].args == V{"app.py", "util.py", "./"}));
  CHECK(ins[2].text == "COPY app.py util.py ./");
  CHECK(ins[3].op == "ENV" && (ins[3].args == V{"MODE", "fast", "COLOR", "dark blue"}));
  CHECK(ins[4].op == "ENV" && (ins[4].args == V{"NAME", "some value"}));
  CHECK(ins[5].op == "CMD" && (ins[5].args == V{"python", "app.py", "--x=\"y\""}));

  CHECK(parse("CMD python main.py 'a b'\n", ins, err) && (ins[0].args == V{"python", "main.py", "a b"}));
  CHECK(!parse("", ins, err));
  CHECK(!parse("# only a comment\n", ins, err));
  CHECK(!parse("FROM python\nCMD [\"python\", \"a.py\"\n", ins, err) && err.find("line 2") == 0);
  CHECK(!parse("FROM python\nCOPY a \\\n", ins, err));
  CHECK(!parse("ENV 1BAD=x\n", ins, err));
  CHECK(!parse("CMD python \"unclosed\n", ins, err));

  // Image names
  std::string n, t;
  CHECK(parse_image_ref("hello-world", n, t, err) && n == "hello-world" && t == "latest");
  CHECK(parse_image_ref("myapp:1.0", n, t, err) && n == "myapp" && t == "1.0");
  CHECK(!parse_image_ref("MyApp", n, t, err));
  CHECK(!parse_image_ref("docker.io/library/python", n, t, err));
  CHECK(!parse_image_ref("a@sha256:00", n, t, err));
  CHECK(!parse_image_ref("", n, t, err));
  CHECK(!parse_image_ref("app:", n, t, err));
  CHECK(!parse_image_ref("../x", n, t, err));
  CHECK(image_ref("a", "b") == "a:b");

  CHECK(valid_container_name("web_1.test-x"));
  CHECK(!valid_container_name("_web"));
  CHECK(!valid_container_name("a/b"));
  CHECK(!valid_container_name(".."));
  CHECK(!valid_container_name(""));

  CHECK(random_name(0, 0) == "admiring_babbage");
  CHECK(random_name(33, 63) == "brave_yonath");
  CHECK(random_id(0xabcdef, 0x123456) == "abcdef123456");
  CHECK(random_id(0xffabcdef, 0x1) == "abcdef000001");

  // Paths never leave "/"
  CHECK(join_path("/app", "x.py") == "/app/x.py");
  CHECK(join_path("/app", "./") == "/app");
  CHECK(join_path("/app", "/etc/") == "/etc");
  CHECK(join_path("/", "../../etc/passwd") == "/etc/passwd");
  CHECK(join_path("/a/b", "../c//d/.") == "/a/c/d");
  CHECK(join_path("/", "") == "/");

  std::string s, d;
  CHECK(parse_volume("/root/data:/data", s, d, err) && s == "/root/data" && d == "/data");
  CHECK(parse_volume("/root/data/:/data:ro", s, d, err) && s == "/root/data" && d == "/data");
  CHECK(!parse_volume("data:/data", s, d, err));
  CHECK(!parse_volume("/root/data", s, d, err));
  CHECK(!parse_volume("/root:/", s, d, err));
  CHECK(!parse_volume("/root:/../", s, d, err));

  std::string k, v;
  CHECK(parse_env("A_1=x=y", k, v, err) && k == "A_1" && v == "x=y");
  CHECK(parse_env("EMPTY=", k, v, err) && v.empty());
  CHECK(!parse_env("NOVALUE", k, v, err));
  CHECK(!parse_env("A-B=1", k, v, err));

  uint32_t b;
  CHECK(parse_size("32k", b) && b == 32768);
  CHECK(parse_size("48KB", b) && b == 49152);
  CHECK(parse_size("20000", b) && b == 20000);
  CHECK(!parse_size("lots", b));
  CHECK(!parse_size("12q", b));

  V a;
  CHECK(python_args(V{"python", "-u", "app.py", "x"}, a, err) && (a == V{"app.py", "x"}));
  CHECK(python_args(V{"/usr/local/bin/python3", "/app/main.py"}, a, err) && (a == V{"/app/main.py"}));
  CHECK(python_args(V{"python3"}, a, err) && a.empty());
  CHECK(wasm_args(V{"/hello.wasm"}, a) && (a == V{"/hello.wasm"}));
  CHECK(wasm_args(V{"wasmedge", "run", "app.wasm", "-v"}, a) && (a == V{"app.wasm", "-v"}));
  CHECK(wasm_args(V{"/usr/bin/wasmtime", "x.wasm"}, a) && (a == V{"x.wasm"}));
  CHECK(!wasm_args(V{"python", "app.py"}, a));
  CHECK(!wasm_args(V{"wasmtime"}, a));
  CHECK(!wasm_args(V{".wasm"}, a));
  {
    uint16_t h = 0, c = 0;
    CHECK(parse_port("8080:80", h, c, err) && h == 8080 && c == 80);
    CHECK(parse_port("80", h, c, err) && h == 80 && c == 80);
    CHECK(parse_port("0.0.0.0:81:8000/tcp", h, c, err) && h == 81 && c == 8000);
    CHECK(!parse_port("8080:80/udp", h, c, err));
    CHECK(!parse_port("22:80", h, c, err));
    CHECK(!parse_port("0:80", h, c, err));
    CHECK(!parse_port("70000:80", h, c, err));
    CHECK(!parse_port("1.2.3.4:80:80", h, c, err));
    CHECK(!parse_port("a:b", h, c, err));
    CHECK(!parse_port("", h, c, err));
  }
  CHECK(python_args(V{}, a, err) && a.empty());
  CHECK(python_args(V{"python", "-c", "print(1)"}, a, err) && (a == V{"-c", "print(1)"}));
  CHECK(!python_args(V{"python", "-c"}, a, err));
  CHECK(!python_args(V{"python", "-m", "http.server"}, a, err));
  CHECK(!python_args(V{"python", "-X", "dev"}, a, err));
  CHECK(!python_args(V{"node", "app.js"}, a, err));
  CHECK(!python_args(V{"sh", "-c", "echo"}, a, err));

  if (failures) {
    printf("%d check(s) failed\n", failures);
    return 1;
  }
  printf("all dockerfile checks passed\n");
  return 0;
}
