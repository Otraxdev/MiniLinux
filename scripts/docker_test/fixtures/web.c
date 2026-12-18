// Test web server for MiniLinux's WASI: answers N requests on the socket it was given.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char** argv) {
  const char* first = getenv("LISTEN_FDS_FIRST_FD");
  const char* nfds = getenv("LISTEN_FDS");
  if (!first || !nfds) { printf("no listening socket (run with -p)\n"); return 3; }
  int lfd = atoi(first);
  int count = argc > 1 ? atoi(argv[1]) : 3;
  const char* copy = getenv("COPY");
  printf("serving on fd %d (%s socket(s)), %d requests\n", lfd, nfds, count);
  fflush(stdout);
  for (int i = 0; i < count; i++) {
    int c = accept(lfd, NULL, NULL);
    if (c < 0) { perror("accept"); return 4; }
    char buf[512];
    ssize_t n = read(c, buf, sizeof(buf) - 1);
    if (n < 0) { perror("read"); return 5; }
    buf[n] = 0;
    char* sp = strchr(buf, ' ');
    char path[64] = "?";
    if (sp) sscanf(sp + 1, "%63s", path);
    char body[160];
    int blen = snprintf(body, sizeof(body), "hello from wasm%s%s, path %s, request %d\n",
                        copy ? " copy " : "", copy ? copy : "", path, i + 1);
    char head[128];
    int hlen = snprintf(head, sizeof(head), "HTTP/1.0 200 OK\r\nContent-Length: %d\r\n\r\n", blen);
    if (write(c, head, hlen) != hlen) { perror("write"); return 6; }
    if (send(c, body, blen, 0) != blen) { perror("send"); return 7; }
    shutdown(c, SHUT_WR);
    close(c);
    printf("served %s\n", path);
    fflush(stdout);
  }
  FILE* f = fopen("/served.txt", "w");
  if (f) { fprintf(f, "%d\n", count); fclose(f); }
  return 0;
}
