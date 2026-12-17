// The `socket` module for MiniLinux: TCP sockets, enough for web servers and clients.
//   socket(af=AF_INET, type=SOCK_STREAM)  .bind(addr) .listen([n]) .accept() .connect(addr)
//   .send(b) .sendall(b) .write(b) .recv(n) .read([n]) .readinto(buf) .readline()
//   .settimeout(s) .setblocking(flag) .setsockopt(...) .makefile(...) .close()  with-blocks
//   getaddrinfo(host, port)
// IPv4 and TCP only. The network work is done by the mlpy_host_sock_* functions
// (src/pkg/packages/pysocket.cpp), which also map ports for docker -p and close every
// socket the program left open when it ends. Waiting keeps Ctrl-C working.
#include <string.h>

#include "py/mperrno.h"
#include "py/mphal.h"
#include "py/runtime.h"
#include "py/stream.h"
#include "port/mlpy.h"

#define AF_INET (2)
#define SOCK_STREAM (1)
#define SOCK_DGRAM (2)
#define SOL_SOCKET (0xfff)
#define SO_REUSEADDR (0x0004)
#define IPPROTO_TCP (6)
#define TCP_NODELAY (1)

typedef struct {
    mp_obj_base_t base;
    int handle;          // -1 when closed
    mp_int_t timeout_ms;  // -1 = wait for ever, 0 = never wait
} socket_obj_t;

static const mp_obj_type_t socket_type;

static void raise_errno(int err) {
    mp_raise_OSError(err);
}

static void check_open(socket_obj_t *s) {
    if (s->handle < 0) {
        raise_errno(MP_EBADF);
    }
}

// Waits until the socket can read (want_write = 0) or write. Lets Ctrl-C and docker stop
// through, and keeps the board serviced. Returns false when the timeout ran out.
static bool wait_ready(socket_obj_t *s, int want_write) {
    uint64_t start = mlpy_host_ticks_us();
    for (;;) {
        int r = mlpy_host_sock_wait(s->handle, want_write, 20);
        if (r != 0) {
            return true;  // ready, or an error that the next call reports
        }
        mlpy_poll();
        mp_handle_pending(MP_HANDLE_PENDING_CALLBACKS_AND_EXCEPTIONS);
        if (s->timeout_ms >= 0 &&
            (mlpy_host_ticks_us() - start) / 1000 >= (uint64_t)s->timeout_ms) {
            return false;
        }
    }
}

// (host, port) -> host string (NULL for "" = any address) and port number.
static const char *parse_addr(mp_obj_t addr, mp_int_t *port) {
    mp_obj_t *items;
    mp_obj_get_array_fixed_n(addr, 2, &items);
    *port = mp_obj_get_int(items[1]);
    if (*port < 0 || *port > 65535) {
        mp_raise_ValueError(MP_ERROR_TEXT("port must be 0-65535"));
    }
    const char *host = mp_obj_str_get_str(items[0]);
    return host[0] ? host : NULL;
}

static mp_obj_t new_socket(int handle) {
    socket_obj_t *s = mp_obj_malloc_with_finaliser(socket_obj_t, &socket_type);
    s->handle = handle;
    s->timeout_ms = -1;
    return MP_OBJ_FROM_PTR(s);
}

static mp_obj_t socket_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 0, 3, false);
    mp_int_t af = n_args > 0 ? mp_obj_get_int(args[0]) : AF_INET;
    mp_int_t kind = n_args > 1 ? mp_obj_get_int(args[1]) : SOCK_STREAM;
    if (af != AF_INET) {
        mp_raise_ValueError(MP_ERROR_TEXT("only AF_INET (IPv4) is supported"));
    }
    if (kind != SOCK_STREAM) {
        mp_raise_ValueError(MP_ERROR_TEXT("only SOCK_STREAM (TCP) is supported"));
    }
    int h = mlpy_host_sock_open();
    if (h < 0) {
        raise_errno(-h);
    }
    return new_socket(h);
}

static mp_obj_t socket_bind(mp_obj_t self_in, mp_obj_t addr) {
    socket_obj_t *s = MP_OBJ_TO_PTR(self_in);
    check_open(s);
    mp_int_t port;
    const char *host = parse_addr(addr, &port);
    int r = mlpy_host_sock_bind(s->handle, host, (int)port);
    if (r < 0) {
        raise_errno(-r);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(socket_bind_obj, socket_bind);

static mp_obj_t socket_listen(size_t n_args, const mp_obj_t *args) {
    socket_obj_t *s = MP_OBJ_TO_PTR(args[0]);
    check_open(s);
    mp_int_t backlog = n_args > 1 ? mp_obj_get_int(args[1]) : 2;
    int r = mlpy_host_sock_listen(s->handle, backlog < 1 ? 1 : (int)backlog);
    if (r < 0) {
        raise_errno(-r);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(socket_listen_obj, 1, 2, socket_listen);

static mp_obj_t socket_accept(mp_obj_t self_in) {
    socket_obj_t *s = MP_OBJ_TO_PTR(self_in);
    check_open(s);
    char ip[16];
    int port = 0;
    for (;;) {
        int h = mlpy_host_sock_accept(s->handle, ip, sizeof(ip), &port);
        if (h >= 0) {
            mp_obj_t peer[2] = { mp_obj_new_str(ip, strlen(ip)), MP_OBJ_NEW_SMALL_INT(port) };
            mp_obj_t pair[2] = { new_socket(h), mp_obj_new_tuple(2, peer) };
            return mp_obj_new_tuple(2, pair);
        }
        if (h != -MP_EAGAIN || s->timeout_ms == 0) {
            raise_errno(-h);
        }
        if (!wait_ready(s, 0)) {
            raise_errno(MP_ETIMEDOUT);
        }
    }
}
static MP_DEFINE_CONST_FUN_OBJ_1(socket_accept_obj, socket_accept);

static mp_obj_t socket_connect(mp_obj_t self_in, mp_obj_t addr) {
    socket_obj_t *s = MP_OBJ_TO_PTR(self_in);
    check_open(s);
    mp_int_t port;
    const char *host = parse_addr(addr, &port);
    if (!host) {
        mp_raise_ValueError(MP_ERROR_TEXT("connect needs an address"));
    }
    int r = mlpy_host_sock_connect(s->handle, host, (int)port);
    if (r == -MP_EINPROGRESS) {
        if (!wait_ready(s, 1)) {
            raise_errno(MP_ETIMEDOUT);
        }
        r = mlpy_host_sock_error(s->handle);
    }
    if (r < 0) {
        raise_errno(-r);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(socket_connect_obj, socket_connect);

// ---- the stream protocol: read(), readline(), write() and the methods below use it
static mp_uint_t socket_stream_read(mp_obj_t self_in, void *buf, mp_uint_t size, int *errcode) {
    socket_obj_t *s = MP_OBJ_TO_PTR(self_in);
    if (s->handle < 0) {
        *errcode = MP_EBADF;
        return MP_STREAM_ERROR;
    }
    for (;;) {
        int r = mlpy_host_sock_recv(s->handle, buf, size);
        if (r >= 0) {
            return (mp_uint_t)r;
        }
        if (r != -MP_EAGAIN || s->timeout_ms == 0) {
            *errcode = -r;
            return MP_STREAM_ERROR;
        }
        if (!wait_ready(s, 0)) {
            *errcode = MP_ETIMEDOUT;
            return MP_STREAM_ERROR;
        }
    }
}

static mp_uint_t socket_stream_write(mp_obj_t self_in, const void *buf, mp_uint_t size, int *errcode) {
    socket_obj_t *s = MP_OBJ_TO_PTR(self_in);
    if (s->handle < 0) {
        *errcode = MP_EBADF;
        return MP_STREAM_ERROR;
    }
    for (;;) {
        int r = mlpy_host_sock_send(s->handle, buf, size);
        if (r >= 0) {
            return (mp_uint_t)r;
        }
        if (r != -MP_EAGAIN || s->timeout_ms == 0) {
            *errcode = -r;
            return MP_STREAM_ERROR;
        }
        if (!wait_ready(s, 1)) {
            *errcode = MP_ETIMEDOUT;
            return MP_STREAM_ERROR;
        }
    }
}

static mp_uint_t socket_stream_ioctl(mp_obj_t self_in, mp_uint_t request, uintptr_t arg, int *errcode) {
    socket_obj_t *s = MP_OBJ_TO_PTR(self_in);
    if (request == MP_STREAM_CLOSE) {
        if (s->handle >= 0) {
            mlpy_host_sock_close(s->handle);
            s->handle = -1;
        }
        return 0;
    }
    if (request == MP_STREAM_POLL) {
        mp_uint_t ret = 0;
        if (s->handle < 0) {
            return MP_STREAM_POLL_NVAL;
        }
        if ((arg & MP_STREAM_POLL_RD) && mlpy_host_sock_wait(s->handle, 0, 0) != 0) {
            ret |= MP_STREAM_POLL_RD;
        }
        if ((arg & MP_STREAM_POLL_WR) && mlpy_host_sock_wait(s->handle, 1, 0) != 0) {
            ret |= MP_STREAM_POLL_WR;
        }
        return ret;
    }
    *errcode = MP_EINVAL;
    return MP_STREAM_ERROR;
}

static mp_obj_t socket_send(mp_obj_t self_in, mp_obj_t data) {
    mp_buffer_info_t b;
    mp_get_buffer_raise(data, &b, MP_BUFFER_READ);
    int err = 0;
    mp_uint_t n = socket_stream_write(self_in, b.buf, b.len, &err);
    if (n == MP_STREAM_ERROR) {
        raise_errno(err);
    }
    return mp_obj_new_int_from_uint(n);
}
static MP_DEFINE_CONST_FUN_OBJ_2(socket_send_obj, socket_send);

static mp_obj_t socket_sendall(mp_obj_t self_in, mp_obj_t data) {
    mp_buffer_info_t b;
    mp_get_buffer_raise(data, &b, MP_BUFFER_READ);
    const uint8_t *p = b.buf;
    size_t left = b.len;
    while (left > 0) {
        int err = 0;
        mp_uint_t n = socket_stream_write(self_in, p, left, &err);
        if (n == MP_STREAM_ERROR) {
            raise_errno(err);
        }
        p += n;
        left -= n;
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(socket_sendall_obj, socket_sendall);

static mp_obj_t socket_recv(mp_obj_t self_in, mp_obj_t len_in) {
    mp_int_t len = mp_obj_get_int(len_in);
    if (len < 0) {
        mp_raise_ValueError(NULL);
    }
    vstr_t v;
    vstr_init_len(&v, len);
    int err = 0;
    mp_uint_t n = socket_stream_read(self_in, v.buf, len, &err);
    if (n == MP_STREAM_ERROR) {
        vstr_clear(&v);
        raise_errno(err);
    }
    v.len = n;
    return mp_obj_new_bytes_from_vstr(&v);
}
static MP_DEFINE_CONST_FUN_OBJ_2(socket_recv_obj, socket_recv);

static mp_obj_t socket_settimeout(mp_obj_t self_in, mp_obj_t t) {
    socket_obj_t *s = MP_OBJ_TO_PTR(self_in);
    if (t == mp_const_none) {
        s->timeout_ms = -1;
    } else {
        #if MICROPY_PY_BUILTINS_FLOAT
        mp_float_t secs = mp_obj_get_float(t);
        if (secs < 0) {
            mp_raise_ValueError(MP_ERROR_TEXT("timeout can't be negative"));
        }
        s->timeout_ms = (mp_int_t)(secs * 1000);
        #else
        s->timeout_ms = mp_obj_get_int(t) * 1000;
        #endif
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(socket_settimeout_obj, socket_settimeout);

static mp_obj_t socket_setblocking(mp_obj_t self_in, mp_obj_t flag) {
    socket_obj_t *s = MP_OBJ_TO_PTR(self_in);
    s->timeout_ms = mp_obj_is_true(flag) ? -1 : 0;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(socket_setblocking_obj, socket_setblocking);

// SO_REUSEADDR is always on (so a restarted server gets its port back at once);
// TCP_NODELAY is passed on; other options are accepted and ignored.
static mp_obj_t socket_setsockopt(size_t n_args, const mp_obj_t *args) {
    socket_obj_t *s = MP_OBJ_TO_PTR(args[0]);
    check_open(s);
    mp_int_t level = mp_obj_get_int(args[1]), opt = mp_obj_get_int(args[2]);
    if (level == IPPROTO_TCP && opt == TCP_NODELAY) {
        mlpy_host_sock_nodelay(s->handle, mp_obj_is_true(args[3]));
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(socket_setsockopt_obj, 4, 4, socket_setsockopt);

static mp_obj_t socket_makefile(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    return args[0];  // as in MicroPython: the socket itself reads and writes
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(socket_makefile_obj, 1, 3, socket_makefile);

static mp_obj_t socket_fileno(mp_obj_t self_in) {
    socket_obj_t *s = MP_OBJ_TO_PTR(self_in);
    return MP_OBJ_NEW_SMALL_INT(s->handle);
}
static MP_DEFINE_CONST_FUN_OBJ_1(socket_fileno_obj, socket_fileno);

static const mp_rom_map_elem_t socket_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___del__), MP_ROM_PTR(&mp_stream_close_obj) },
    { MP_ROM_QSTR(MP_QSTR___enter__), MP_ROM_PTR(&mp_identity_obj) },
    { MP_ROM_QSTR(MP_QSTR___exit__), MP_ROM_PTR(&mp_stream___exit___obj) },
    { MP_ROM_QSTR(MP_QSTR_close), MP_ROM_PTR(&mp_stream_close_obj) },
    { MP_ROM_QSTR(MP_QSTR_bind), MP_ROM_PTR(&socket_bind_obj) },
    { MP_ROM_QSTR(MP_QSTR_listen), MP_ROM_PTR(&socket_listen_obj) },
    { MP_ROM_QSTR(MP_QSTR_accept), MP_ROM_PTR(&socket_accept_obj) },
    { MP_ROM_QSTR(MP_QSTR_connect), MP_ROM_PTR(&socket_connect_obj) },
    { MP_ROM_QSTR(MP_QSTR_send), MP_ROM_PTR(&socket_send_obj) },
    { MP_ROM_QSTR(MP_QSTR_sendall), MP_ROM_PTR(&socket_sendall_obj) },
    { MP_ROM_QSTR(MP_QSTR_recv), MP_ROM_PTR(&socket_recv_obj) },
    { MP_ROM_QSTR(MP_QSTR_read), MP_ROM_PTR(&mp_stream_read_obj) },
    { MP_ROM_QSTR(MP_QSTR_readinto), MP_ROM_PTR(&mp_stream_readinto_obj) },
    { MP_ROM_QSTR(MP_QSTR_readline), MP_ROM_PTR(&mp_stream_unbuffered_readline_obj) },
    { MP_ROM_QSTR(MP_QSTR_write), MP_ROM_PTR(&mp_stream_write_obj) },
    { MP_ROM_QSTR(MP_QSTR_settimeout), MP_ROM_PTR(&socket_settimeout_obj) },
    { MP_ROM_QSTR(MP_QSTR_setblocking), MP_ROM_PTR(&socket_setblocking_obj) },
    { MP_ROM_QSTR(MP_QSTR_setsockopt), MP_ROM_PTR(&socket_setsockopt_obj) },
    { MP_ROM_QSTR(MP_QSTR_makefile), MP_ROM_PTR(&socket_makefile_obj) },
    { MP_ROM_QSTR(MP_QSTR_fileno), MP_ROM_PTR(&socket_fileno_obj) },
};
static MP_DEFINE_CONST_DICT(socket_locals, socket_locals_table);

static const mp_stream_p_t socket_stream_p = {
    .read = socket_stream_read,
    .write = socket_stream_write,
    .ioctl = socket_stream_ioctl,
};

static MP_DEFINE_CONST_OBJ_TYPE(
    socket_type,
    MP_QSTR_socket,
    MP_TYPE_FLAG_ITER_IS_STREAM,
    make_new, socket_make_new,
    protocol, &socket_stream_p,
    locals_dict, &socket_locals
    );

// getaddrinfo(host, port, af=0, type=0, proto=0, flags=0) -> [(AF_INET, SOCK_STREAM, 6, '', (ip, port))]
static mp_obj_t socket_getaddrinfo(size_t n_args, const mp_obj_t *args) {
    const char *host = mp_obj_str_get_str(args[0]);
    mp_int_t port = mp_obj_get_int(args[1]);
    char ip[16];
    int r = mlpy_host_resolve(host, ip, sizeof(ip));
    if (r < 0) {
        mp_raise_OSError(-r);
    }
    mp_obj_t addr[2] = { mp_obj_new_str(ip, strlen(ip)), MP_OBJ_NEW_SMALL_INT(port) };
    mp_obj_t entry[5] = {
        MP_OBJ_NEW_SMALL_INT(AF_INET), MP_OBJ_NEW_SMALL_INT(SOCK_STREAM), MP_OBJ_NEW_SMALL_INT(IPPROTO_TCP),
        MP_OBJ_NEW_QSTR(MP_QSTR_), mp_obj_new_tuple(2, addr),
    };
    mp_obj_t item = mp_obj_new_tuple(5, entry);
    return mp_obj_new_list(1, &item);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(socket_getaddrinfo_obj, 2, 6, socket_getaddrinfo);

static const mp_rom_map_elem_t socket_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_socket) },
    { MP_ROM_QSTR(MP_QSTR_socket), MP_ROM_PTR(&socket_type) },
    { MP_ROM_QSTR(MP_QSTR_getaddrinfo), MP_ROM_PTR(&socket_getaddrinfo_obj) },
    { MP_ROM_QSTR(MP_QSTR_AF_INET), MP_ROM_INT(AF_INET) },
    { MP_ROM_QSTR(MP_QSTR_SOCK_STREAM), MP_ROM_INT(SOCK_STREAM) },
    { MP_ROM_QSTR(MP_QSTR_SOCK_DGRAM), MP_ROM_INT(SOCK_DGRAM) },
    { MP_ROM_QSTR(MP_QSTR_SOL_SOCKET), MP_ROM_INT(SOL_SOCKET) },
    { MP_ROM_QSTR(MP_QSTR_SO_REUSEADDR), MP_ROM_INT(SO_REUSEADDR) },
    { MP_ROM_QSTR(MP_QSTR_IPPROTO_TCP), MP_ROM_INT(IPPROTO_TCP) },
    { MP_ROM_QSTR(MP_QSTR_TCP_NODELAY), MP_ROM_INT(TCP_NODELAY) },
};
static MP_DEFINE_CONST_DICT(socket_globals, socket_globals_table);

const mp_obj_module_t mlpy_socket_module = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&socket_globals,
};

MP_REGISTER_MODULE(MP_QSTR_socket, mlpy_socket_module);
