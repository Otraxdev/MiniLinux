// ESP-IDF has <sys/poll.h> but no <poll.h> (vfs_posix_file.c is patched to include this).
#pragma once
#if __has_include(<sys/poll.h>)
#include <sys/poll.h>
#else  // bare toolchain, used only while collecting qstrs
struct pollfd { int fd; short events; short revents; };
#define POLLIN 1
#define POLLOUT 4
#define POLLERR 8
#define POLLHUP 16
int poll(struct pollfd *fds, unsigned int nfds, int timeout);
#endif
