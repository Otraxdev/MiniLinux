#pragma once
// docker pull from Docker Hub, for WebAssembly images (platform wasi/wasm): login token,
// manifest, image config, then each layer, unpacked and stripped while it downloads.
// Linux images are refused before their layers are downloaded where the registry says what
// they are, since an ESP32 cannot run them.
#include <Arduino.h>

#include <vector>

#include "../../shell/context.h"
#include "oci.h"

namespace registry {

struct Pulled {
  std::vector<String> entrypoint, cmd, env;  // env: KEY=VALUE
  String workdir;
  String digest;     // the manifest's sha256:..., as docker pull shows it
  String config_id;  // first 12 hex digits of the config digest: docker's image ID
  size_t bytes = 0;  // written to the board
  struct Wasm {
    String path;     // in the image: /hello.wasm
    int64_t pages;   // 64 KB pages of memory it needs at start; -1 if none
  };
  std::vector<Wasm> wasm;
};

// Downloads `ref` into `rootfs` (a real folder that exists). Writes at most `space` bytes.
// Prints progress on ctx.out. On failure returns false with *err (a full sentence or more).
bool pull(Context& ctx, const oci::Ref& ref, const String& rootfs, size_t space, Pulled& out,
          String* err);

}  // namespace registry
