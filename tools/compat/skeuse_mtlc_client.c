#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <dlfcn.h>
#include <sys/socket.h>
#include <sys/un.h>

typedef void *xpc_object_t;
typedef void *dispatch_queue_t;
typedef void (^xpc_handler_t)(xpc_object_t);

extern dispatch_queue_t dispatch_queue_create(const char *label, void *attr);
extern void dispatch_async(dispatch_queue_t q, void (^block)(void));
extern dispatch_queue_t dispatch_get_global_queue(long prio, unsigned long flags);
extern void dispatch_release(void *o);
extern void *_Block_copy(const void *b);
extern void _Block_release(const void *b);

#define MTLC_SERVICE  "com.apple.MTLCompilerService"
#define SOCK_PATH     "/private/var/mobile/Library/Caches/skeuse_mtlcd.sock"
#define MAGIC_REQ     0x514c544du
#define MAGIC_RSP     0x524c544du
#define MAX_BLOB      (64u << 20)

extern uint64_t skeuse_prof_now(void);
extern void skeuse_prof_add(int counter, uint64_t t0, uint64_t amount);

static struct {
    xpc_object_t (*connection_create)(const char *, dispatch_queue_t);
    void (*connection_set_event_handler)(xpc_object_t, xpc_handler_t);
    void (*connection_set_instance)(xpc_object_t, const uint8_t *);
    void (*connection_resume)(xpc_object_t);
    void (*connection_send_message_with_reply)(xpc_object_t, xpc_object_t, dispatch_queue_t, xpc_handler_t);
    void (*connection_cancel)(xpc_object_t);
    void (*release)(xpc_object_t);
    xpc_object_t (*retain)(xpc_object_t);
    xpc_object_t (*dictionary_create)(const char *const *, const xpc_object_t *, size_t);
    void (*dictionary_set_uint64)(xpc_object_t, const char *, uint64_t);
    void (*dictionary_set_string)(xpc_object_t, const char *, const char *);
    void (*dictionary_set_value)(xpc_object_t, const char *, xpc_object_t);
    uint64_t (*dictionary_get_uint64)(xpc_object_t, const char *);
    const char *(*dictionary_get_string)(xpc_object_t, const char *);
    xpc_object_t (*dictionary_get_value)(xpc_object_t, const char *);
    xpc_object_t (*data_create)(const void *, size_t);
    const void *(*data_get_bytes_ptr)(xpc_object_t);
    size_t (*data_get_length)(xpc_object_t);
    xpc_object_t err_interrupted;
} X;
static pthread_once_t x_once = PTHREAD_ONCE_INIT;

static void x_init(void) {
    void *h = dlopen("/usr/lib/libSystem.B.dylib", RTLD_LAZY | RTLD_NOLOAD);
#define R(f, n) *(void **)&X.f = dlsym(h, n)
    R(connection_create, "xpc_connection_create");
    R(connection_set_event_handler, "xpc_connection_set_event_handler");
    R(connection_set_instance, "xpc_connection_set_instance");
    R(connection_resume, "xpc_connection_resume");
    R(connection_send_message_with_reply, "xpc_connection_send_message_with_reply");
    R(connection_cancel, "xpc_connection_cancel");
    R(release, "xpc_release");
    R(retain, "xpc_retain");
    R(dictionary_create, "xpc_dictionary_create");
    R(dictionary_set_uint64, "xpc_dictionary_set_uint64");
    R(dictionary_set_string, "xpc_dictionary_set_string");
    R(dictionary_set_value, "xpc_dictionary_set_value");
    R(dictionary_get_uint64, "xpc_dictionary_get_uint64");
    R(dictionary_get_string, "xpc_dictionary_get_string");
    R(dictionary_get_value, "xpc_dictionary_get_value");
    R(data_create, "xpc_data_create");
    R(data_get_bytes_ptr, "xpc_data_get_bytes_ptr");
    R(data_get_length, "xpc_data_get_length");
    X.err_interrupted = dlsym(h, "_xpc_error_connection_interrupted");
#undef R
}
#define XI() pthread_once(&x_once, x_init)

struct mtlc_conn {
    struct mtlc_conn *next;
    dispatch_queue_t q;
    int fd;
    bool cancelled;
};
static struct mtlc_conn *conns;
static pthread_mutex_t conns_lock = PTHREAD_MUTEX_INITIALIZER;

static struct mtlc_conn *ours(xpc_object_t o) {
    struct mtlc_conn *c;
    pthread_mutex_lock(&conns_lock);
    for (c = conns; c && (void *)c != o; c = c->next) {}
    pthread_mutex_unlock(&conns_lock);
    return c;
}

static int io_full(int fd, void *buf, size_t n, bool wr) {
    uint8_t *p = buf;
    while (n) {
        ssize_t r = wr ? write(fd, p, n) : read(fd, p, n);
        if (r <= 0) { if (r < 0 && errno == EINTR) continue; return -1; }
        p += r; n -= (size_t)r;
    }
    return 0;
}

static int mtlc_connect(void) {
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    strncpy(sa.sun_path, SOCK_PATH, sizeof sa.sun_path - 1);
    int one = 1;

    for (int tries = 0; tries < 100; tries++) {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
        if (connect(fd, (struct sockaddr *)&sa, sizeof sa) == 0) return fd;
        int e = errno;
        close(fd);
        if (e != ENOENT && e != ECONNREFUSED) return -1;
        usleep(100000);
    }
    return -1;
}

static xpc_object_t mtlc_roundtrip(int fd, xpc_object_t msg) {
    const char *path = X.dictionary_get_string(msg, "pluginPath");
    if (!path || !path[0]) {
        path = "/System/Library/PrivateFrameworks/AGXCompilerCore.framework/AGXCompilerCore";
    }
    xpc_object_t td = X.dictionary_get_value(msg, "targetData"), dd = X.dictionary_get_value(msg, "data");
    uint32_t plen = (uint32_t)strlen(path) + 1;
    uint32_t tlen = td ? (uint32_t)X.data_get_length(td) : 0, dlen = dd ? (uint32_t)X.data_get_length(dd) : 0;
    uint32_t h[6] = { MAGIC_REQ, (uint32_t)X.dictionary_get_uint64(msg, "requestType"),
                      (uint32_t)X.dictionary_get_uint64(msg, "threadPriority"), plen, tlen, dlen };
    if (io_full(fd, h, sizeof h, true) || io_full(fd, (void *)path, plen, true) ||
        (tlen && io_full(fd, (void *)X.data_get_bytes_ptr(td), tlen, true)) ||
        (dlen && io_full(fd, (void *)X.data_get_bytes_ptr(dd), dlen, true)))
        return NULL;

    uint32_t rh[4];
    if (io_full(fd, rh, sizeof rh, false) || rh[0] != MAGIC_RSP || rh[2] > MAX_BLOB || rh[3] > MAX_BLOB)
        return NULL;
    char *m = rh[2] ? malloc(rh[2]) : NULL;
    void *d = rh[3] ? malloc(rh[3]) : NULL;
    xpc_object_t r = NULL;
    if ((!rh[2] || m) && (!rh[3] || d) && (!rh[2] || !io_full(fd, m, rh[2], false)) &&
        (!rh[3] || !io_full(fd, d, rh[3], false))) {
        r = X.dictionary_create(NULL, NULL, 0);
        X.dictionary_set_uint64(r, "error", rh[1]);
        if (rh[1]) {
            if (m) { m[rh[2] - 1] = 0; X.dictionary_set_string(r, "errorMessage", m); }
        } else {
            xpc_object_t rd = X.data_create(d, rh[3]);
            X.dictionary_set_value(r, "reply", rd);
            X.release(rd);
        }
    }
    free(m); free(d);
    return r;
}

xpc_object_t xpc_connection_create(const char *name, dispatch_queue_t q) {
    XI();
    if (!name || strcmp(name, MTLC_SERVICE)) return X.connection_create(name, q);
    struct mtlc_conn *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->fd = -1;
    c->q = dispatch_queue_create("com.skeuse.mtlc", NULL);
    pthread_mutex_lock(&conns_lock);
    c->next = conns; conns = c;
    pthread_mutex_unlock(&conns_lock);
    return c;
}

void xpc_connection_set_event_handler(xpc_object_t conn, xpc_handler_t h) {
    XI();
    if (!ours(conn)) X.connection_set_event_handler(conn, h);
}

void xpc_connection_set_instance(xpc_object_t conn, const uint8_t *uuid) {
    XI();
    if (!ours(conn)) X.connection_set_instance(conn, uuid);
}

void xpc_connection_resume(xpc_object_t conn) {
    XI();
    if (!ours(conn)) X.connection_resume(conn);
}

void xpc_connection_send_message_with_reply(xpc_object_t conn, xpc_object_t msg, dispatch_queue_t q,
                                            xpc_handler_t handler) {
    XI();
    struct mtlc_conn *c = ours(conn);
    if (!c) { X.connection_send_message_with_reply(conn, msg, q, handler); return; }
    xpc_handler_t h = _Block_copy(handler);
    X.retain(msg);
    dispatch_queue_t rq = q ? q : dispatch_get_global_queue(0, 0);
    dispatch_async(c->q, ^{
        xpc_object_t r = NULL;
        uint64_t t0 = skeuse_prof_now();
        for (int attempt = 0; attempt < 2 && !r && !c->cancelled; attempt++) {
            if (c->fd < 0) c->fd = mtlc_connect();
            if (c->fd >= 0 && !(r = mtlc_roundtrip(c->fd, msg))) { close(c->fd); c->fd = -1; }
        }
        skeuse_prof_add(0, t0, 0);
        X.release(msg);
        dispatch_async(rq, ^{
            h(r ? r : X.err_interrupted);
            if (r) X.release(r);
            _Block_release(h);
        });
    });
}

void xpc_connection_cancel(xpc_object_t conn) {
    XI();
    struct mtlc_conn *c = ours(conn);
    if (!c) { X.connection_cancel(conn); return; }
    c->cancelled = true;
}

void xpc_release(xpc_object_t o) {
    XI();
    struct mtlc_conn *c = ours(o), **pp;
    if (!c) { X.release(o); return; }
    pthread_mutex_lock(&conns_lock);
    for (pp = &conns; *pp && *pp != c; pp = &(*pp)->next) {}
    if (*pp) *pp = c->next;
    pthread_mutex_unlock(&conns_lock);
    c->cancelled = true;
    dispatch_async(c->q, ^{
        if (c->fd >= 0) close(c->fd);
        dispatch_release(c->q);
        free(c);
    });
}
