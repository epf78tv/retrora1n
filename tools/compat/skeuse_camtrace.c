#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

typedef void *id; typedef void *SEL; typedef void *Class; typedef void *Method; typedef void (*IMP)(void);
static id (*o_getClass)(const char *);
static SEL (*o_sel)(const char *);
static Method (*o_inst)(Class, SEL);
static IMP (*o_setImp)(Method, IMP);
static IMP (*o_getImp)(Method);
static id (*o_send)(id, SEL, ...);

static void clog(const char *fmt, const char *a, long b, long c) {
    char t[500]; int n = snprintf(t, sizeof t, "Camera[%d] ", (int)getpid());
    n += snprintf(t + n, sizeof t - n, fmt, a ? a : "", b, c);
    if (n < (int)sizeof t - 1) t[n++] = '\n';
    int fd = open("/private/var/tmp/skeuse_camtrace.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) { write(fd, t, n); close(fd); }
}
static const char *desc(id o) {
    if (!o) return "(nil)";
    id s = o_send(o, o_sel("description"));
    const char *u = s ? (const char *)o_send(s, o_sel("UTF8String")) : NULL;
    return u ? u : "(?)";
}

typedef void (^still_cb)(void *sbuf, id err);
typedef void (*cap_fn)(id, SEL, id, still_cb);
static cap_fn g_orig;

static void my_capture(id self, SEL cmd, id conn, still_cb cb) {
    clog("capture requested: connection=%s", desc(conn), 0, 0);
    if (conn) {
        clog("  enabled=%ld active=%ld", "", (long)(unsigned char)(long)o_send(conn, o_sel("isEnabled")),
             (long)(unsigned char)(long)o_send(conn, o_sel("isActive")));
    }
    still_cb wrapped = ^(void *sbuf, id err) {
        clog("capture completion: buffer=%p", "", (long)sbuf, 0);
        if (err) clog("  ERROR %s", desc(err), 0, 0);
        if (cb) cb(sbuf, err);
    };
    g_orig(self, cmd, conn, cb ? wrapped : cb);
}

__attribute__((constructor))
static void skeuse_camtrace_init(void) {
    const char *n = getprogname();
    if (!n || strcmp(n, "Camera")) return;
    if (access("/private/var/tmp/skeuse_no_camtrace", F_OK) == 0) return;
    *(void **)&o_getClass = dlsym(RTLD_DEFAULT, "objc_getClass");
    *(void **)&o_sel = dlsym(RTLD_DEFAULT, "sel_registerName");
    *(void **)&o_inst = dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
    *(void **)&o_setImp = dlsym(RTLD_DEFAULT, "method_setImplementation");
    *(void **)&o_getImp = dlsym(RTLD_DEFAULT, "method_getImplementation");
    *(void **)&o_send = dlsym(RTLD_DEFAULT, "objc_msgSend");
    if (!o_getClass || !o_sel || !o_inst || !o_setImp || !o_getImp || !o_send) return;
    Class c = o_getClass("AVCaptureStillImageOutput");
    Method m = c ? o_inst(c, o_sel("captureStillImageAsynchronouslyFromConnection:completionHandler:")) : NULL;
    if (!m) { clog("AVCaptureStillImageOutput capture method not found", "", 0, 0); return; }
    g_orig = (cap_fn)o_getImp(m);
    o_setImp(m, (IMP)my_capture);
    clog("camtrace armed", "", 0, 0);
}
