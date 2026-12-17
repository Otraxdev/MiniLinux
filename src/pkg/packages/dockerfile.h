#pragma once
// The parts of docker that don't touch the board: reading a Dockerfile, image names,
// container names. Plain C++ (no Arduino) so scripts/test_docker.py can test it on a PC.
#include <stdint.h>

#include <string>
#include <utility>
#include <vector>

namespace dockerfile {

// One instruction, e.g. COPY app.py /app/ -> {"COPY", {"app.py", "/app/"}, "COPY app.py /app/"}.
struct Instruction {
  std::string op;                 // upper case: FROM COPY WORKDIR ENV CMD ENTRYPOINT ...
  std::vector<std::string> args;  // ENV: alternating key, value
  std::string text;               // the instruction as written (one line), for "Step 1/5 : ..."
};

// Splits a Dockerfile into instructions: joins lines ending in '\', drops comments and
// blank lines, reads JSON arrays (["python", "app.py"]) and quoted words.
// Returns false with err ("line 3: ...") on something it can't read.
bool parse(const std::string& text, std::vector<Instruction>& out, std::string& err);

// Words of a command line, with "double" / 'single' quotes and backslash escapes.
bool split_words(const std::string& s, std::vector<std::string>& out, std::string& err);

// "python", "hello-world:latest", "myapp:1.0" -> name + tag (default "latest").
// Names: lower-case letters, digits, '.', '_', '-' (up to 40); no registries or digests.
bool parse_image_ref(const std::string& ref, std::string& name, std::string& tag, std::string& err);
std::string image_ref(const std::string& name, const std::string& tag);  // "name:tag"

// Container names: letters, digits, '.', '_', '-', starting with a letter or digit (up to 40).
bool valid_container_name(const std::string& s);

// Docker-style random names ("brave_turing") and 12-hex-digit ids.
std::string random_name(uint32_t r1, uint32_t r2);
std::string random_id(uint32_t r1, uint32_t r2);

// Joins a path to a folder the way a Dockerfile does: absolute stays, relative is under dir.
// Cleans "." and ".." (never above "/") and trailing slashes.
std::string join_path(const std::string& dir, const std::string& path);

// "-v /root/data:/data" -> source /root/data, target /data. Both must be absolute;
// target must not be "/". Returns false with err otherwise.
bool parse_volume(const std::string& spec, std::string& source, std::string& target, std::string& err);

// "-e KEY=VALUE" -> key, value. KEY: letters, digits, '_', not starting with a digit.
bool parse_env(const std::string& spec, std::string& key, std::string& value, std::string& err);

// docker run -p: "8080:80", "0.0.0.0:8080:80", "80" (the same port on both), with an
// optional "/tcp". host = the board's port, container = the program's.
bool parse_port(const std::string& s, uint16_t& host, uint16_t& container, std::string& err);

// "32k", "48K", "65536" -> bytes. false if not a size.
bool parse_size(const std::string& s, uint32_t& bytes);

// The program a container runs: python [-u] FILE [ARGS...] or python (the >>> prompt).
// cmd is ENTRYPOINT + CMD. Returns the script and its args (empty = interactive prompt),
// or false with err when it is not a Python command.
bool python_args(const std::vector<std::string>& cmd, std::vector<std::string>& args, std::string& err);

// A WebAssembly program: ["/app.wasm", ARGS...], also after a runtime's name
// ("wasmtime app.wasm", "wasmedge run app.wasm"). Returns the .wasm path and its args.
bool wasm_args(const std::vector<std::string>& cmd, std::vector<std::string>& args);

}  // namespace dockerfile
