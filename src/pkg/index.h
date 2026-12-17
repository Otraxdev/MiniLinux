#pragma once
// The online package list (index.txt), after its signature has been checked.
#include <Arduino.h>
#include <stdint.h>

#include <vector>

namespace pkg {

constexpr size_t kMaxIndexBytes = 32768;
constexpr size_t kMaxFileBytes = 65536;

struct OnlineFile {
  String name;
  size_t size = 0;
  uint8_t sha256[32];
};
struct OnlineCommand {
  String name;
  String file;
};
struct OnlinePackage {
  String name, version, kind, summary;  // kind: "python" or "builtin"
  std::vector<OnlineCommand> commands;
  std::vector<OnlineFile> files;
};
struct Index {
  uint32_t serial = 0;
  std::vector<OnlinePackage> packages;
};

// Parses a package list. Returns false (and says why in *err) for a list that is unusable as
// a whole. A single package that breaks a rule is left out, with a note added to *err.
bool parse_index(const char* text, size_t len, Index& out, String* err);
bool valid_package_name(const char* s);
bool valid_file_name(const char* s);
const OnlinePackage* find_online(const Index& idx, const char* name);

}  // namespace pkg
