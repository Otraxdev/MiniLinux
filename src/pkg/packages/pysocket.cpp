#include "pysocket.h"

#include <errno.h>
#include <fcntl.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <string.h>

#include <atomic>

#include "port/mlpy.h"

namespace {

// The Python program gets at most this many sockets (also limited by pysock::kBudget,
// shared with WebAssembly containers).
constexpr int kMaxSockets = 8;
std::atomic<int> g_in_use{0};
int g_fd[kMaxSockets] = {-1, -1, -1, -1, -1, -1, -1, -1};
std::vector<pyrun::Port> g_ports;

int fd_of(int h) { return (h >= 0 && h < kMaxSockets) ? g_fd[h] : -1; }

// Stores fd (already counted with pysock::reserve) in a free slot; -1 if none.
int take_slot(int fd) {
  for (int h = 0; h < kMaxSockets; h++)
    if (g_fd[h] < 0) {
      g_fd[h] = fd;
      return h;
    }
  return -1;
}

void close_fd(int fd) {
  close(fd);
  pysock::release();
}

int neg_errno() { return -(errno ? errno : EIO); }

void non_blocking(int fd) {
  int fl = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

// A container's port -> the board's port it was published on (docker -p 8080:80).
int board_port(int port) {
  for (auto& p : g_ports)
    if (p.container == port) return p.host;
  return port;
}

int resolve(const char* host, struct in_addr* out) {
  if (inet_aton(host, out)) return 0;
  if (!strcmp(host, "localhost")) {
    out->s_addr = htonl(INADDR_LOOPBACK);
    return 0;
  }
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo* res = nullptr;
  if (getaddrinfo(host, nullptr, &hints, &res) != 0 || !res) return -ENOENT;  // name not found
  *out = ((struct sockaddr_in*)res->ai_addr)->sin_addr;
  freeaddrinfo(res);
  return 0;
}

}  // namespace

namespace pysock {

void begin(const std::vector<pyrun::Port>& ports) {
  close_all();
  g_ports = ports;
}

void close_all() {
  for (int h = 0; h < kMaxSockets; h++)
    if (g_fd[h] >= 0) {
      close_fd(g_fd[h]);
      g_fd[h] = -1;
    }
}

bool reserve() {
  int n = g_in_use.load();
  while (n < kBudget)
    if (g_in_use.compare_exchange_weak(n, n + 1)) return true;
  return false;
}

void release() {
  if (g_in_use.fetch_sub(1) <= 0) g_in_use.store(0);
}

int open_count() {
  int n = 0;
  for (int h = 0; h < kMaxSockets; h++)
    if (g_fd[h] >= 0) n++;
  return n;
}

}  // namespace pysock

extern "C" {

int mlpy_host_sock_open(void) {
  if (!pysock::reserve()) return -EMFILE;
  int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0) {
    int e = neg_errno();
    pysock::release();
    return e;
  }
  int h = take_slot(fd);
  if (h < 0) {
    close_fd(fd);
    return -EMFILE;
  }
  int on = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  non_blocking(fd);
  return h;
}

int mlpy_host_sock_bind(int h, const char* host, int port) {
  int fd = fd_of(h);
  if (fd < 0) return -EBADF;
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(board_port(port));
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (host && strcmp(host, "0.0.0.0")) {
    int r = resolve(host, &a.sin_addr);
    if (r < 0) return r;
  }
  return bind(fd, (struct sockaddr*)&a, sizeof(a)) == 0 ? 0 : neg_errno();
}

int mlpy_host_sock_listen(int h, int backlog) {
  int fd = fd_of(h);
  if (fd < 0) return -EBADF;
  return listen(fd, backlog > 8 ? 8 : backlog) == 0 ? 0 : neg_errno();
}

int mlpy_host_sock_accept(int h, char* ip, size_t ip_size, int* port) {
  int fd = fd_of(h);
  if (fd < 0) return -EBADF;
  struct sockaddr_in a;
  socklen_t len = sizeof(a);
  int c = accept(fd, (struct sockaddr*)&a, &len);
  if (c < 0) return (errno == EWOULDBLOCK || errno == EAGAIN) ? -EAGAIN : neg_errno();
  if (!pysock::reserve()) {
    close(c);  // too many sockets open: this visitor's connection is dropped
    return -EMFILE;
  }
  int nh = take_slot(c);
  if (nh < 0) {
    close_fd(c);
    return -EMFILE;
  }
  non_blocking(c);
  inet_ntoa_r(a.sin_addr, ip, ip_size);
  *port = ntohs(a.sin_port);
  return nh;
}

int mlpy_host_sock_connect(int h, const char* host, int port) {
  int fd = fd_of(h);
  if (fd < 0) return -EBADF;
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  int r = resolve(host, &a.sin_addr);
  if (r < 0) return r;
  if (connect(fd, (struct sockaddr*)&a, sizeof(a)) == 0) return 0;
  return errno == EINPROGRESS ? -EINPROGRESS : neg_errno();
}

int mlpy_host_sock_error(int h) {
  int fd = fd_of(h);
  if (fd < 0) return -EBADF;
  int err = 0;
  socklen_t len = sizeof(err);
  getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
  return -err;
}

int mlpy_host_sock_send(int h, const void* buf, size_t n) {
  int fd = fd_of(h);
  if (fd < 0) return -EBADF;
  if (n == 0) return 0;
  int r = send(fd, buf, n, 0);
  if (r >= 0) return r;
  return (errno == EWOULDBLOCK || errno == EAGAIN) ? -EAGAIN : neg_errno();
}

int mlpy_host_sock_recv(int h, void* buf, size_t n) {
  int fd = fd_of(h);
  if (fd < 0) return -EBADF;
  if (n == 0) return 0;
  int r = recv(fd, buf, n, 0);
  if (r >= 0) return r;
  return (errno == EWOULDBLOCK || errno == EAGAIN) ? -EAGAIN : neg_errno();
}

int mlpy_host_sock_wait(int h, int want_write, int ms) {
  int fd = fd_of(h);
  if (fd < 0) return -EBADF;
  fd_set rd, wr, ex;
  FD_ZERO(&rd);
  FD_ZERO(&wr);
  FD_ZERO(&ex);
  FD_SET(fd, want_write ? &wr : &rd);
  FD_SET(fd, &ex);
  struct timeval tv = {ms / 1000, (ms % 1000) * 1000};
  int r = select(fd + 1, &rd, &wr, &ex, &tv);
  if (r < 0) return neg_errno();
  return r > 0 ? 1 : 0;
}

void mlpy_host_sock_nodelay(int h, int on) {
  int fd = fd_of(h);
  if (fd >= 0) setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
}

void mlpy_host_sock_close(int h) {
  int fd = fd_of(h);
  if (fd < 0) return;
  close_fd(fd);
  g_fd[h] = -1;
}

int mlpy_host_resolve(const char* host, char* ip, size_t ip_size) {
  struct in_addr a;
  int r = resolve(host, &a);
  if (r < 0) return r;
  inet_ntoa_r(a, ip, ip_size);
  return 0;
}

}  // extern "C"
