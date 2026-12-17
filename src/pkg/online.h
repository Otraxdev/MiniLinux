#pragma once
// Online packages: the signed package list from the MiniLinux website, and the Python
// packages installed from it. See docs/superpowers/specs/2026-12-17-online-packages-design.md.
#include <Arduino.h>

#include "../shell/context.h"
#include "index.h"

#ifndef MINILINUX_APT_URL
#define MINILINUX_APT_URL "https://otraxdev.github.io/MiniLinux/packages/"
#endif

namespace pkg {
namespace online {

void begin();  // read installed online packages and their commands

// Downloads index.txt + index.txt.sig, checks the signature and serial, saves both.
// Prints progress and errors. On failure the saved list is left as it was.
bool update(Context& ctx);
// Loads the saved list, checking its signature again. false + *err if there is none.
bool load(Index& out, String* err);
// Like load, but runs update first when no list has been saved yet.
bool ensure(Context& ctx, Index& out);

bool install(Context& ctx, const OnlinePackage& p);  // python packages only
bool remove(Context& ctx, const char* name);
bool is_installed(const char* name);
String installed_version(const char* name);
void installed_names(std::vector<String>& out);

const Command* find_command(const char* name);
int complete(const char* prefix, size_t len, const char** out, int max);

#ifdef MINILINUX_APT_TEST
void set_url(const String& url);  // test build only
#endif
const String& url();

}  // namespace online
}  // namespace pkg
