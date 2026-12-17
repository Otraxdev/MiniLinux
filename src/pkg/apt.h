#pragma once
// MiniLinux packages. Every package is compiled into the firmware; `apt
// install` switches it on. Installed names live in /var/lib/apt/installed.
// These are MiniLinux's own small re-implementations of well-known tools,
// not Debian binaries.
#include <stddef.h>

#include "../shell/context.h"

namespace pkg {

struct Package {
  const char* name;
  const char* version;
  const char* section;
  const char* summary;
  const char* description;  // may span lines with \n
  const Command* commands;
  size_t command_count;
};

void begin();  // read the installed list
const Package* all(size_t* count);
const Package* find(const char* name);
bool installed(const Package* p);
size_t installed_count();
void install(const Package* p);
void remove(const Package* p);

// Commands provided by installed packages.
const Command* find_command(const char* name);
// Package that would provide this command (installed or not).
const Package* provider(const char* command);
int complete(const char* prefix, size_t len, const char** out, int max);

}  // namespace pkg
