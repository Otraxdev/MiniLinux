// Included at the top of extmod/vfs_posix.c and vfs_posix_file.c by the generator.
// ESP-IDF has no current folder, so these wrappers turn Python's paths (relative to
// Python's own cwd, absolute from the MiniLinux root) into /littlefs/... paths.
#pragma once
#include <stddef.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>

int mlpy_open(const char* path, int flags, ...);
int mlpy_stat(const char* path, struct stat* st);
int mlpy_mkdir(const char* path, mode_t mode);
int mlpy_rmdir(const char* path);
int mlpy_unlink(const char* path);
int mlpy_rename(const char* from, const char* to);
DIR* mlpy_opendir(const char* path);
int mlpy_chdir(const char* path);
char* mlpy_getcwd(char* buf, size_t size);

#define open(...) mlpy_open(__VA_ARGS__)
#define stat(p, s) mlpy_stat(p, s)
#define mkdir mlpy_mkdir
#define rmdir mlpy_rmdir
#define unlink mlpy_unlink
#define rename mlpy_rename
#define opendir mlpy_opendir
#define chdir mlpy_chdir
#define getcwd mlpy_getcwd
