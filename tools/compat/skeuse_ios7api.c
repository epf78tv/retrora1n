#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dlfcn.h>
#include <stdint.h>
#include <mach-o/dyld.h>

typedef void *id; typedef void *SEL; typedef void *Class; typedef void *Method;
static void *(*p_getClass)(const char *);
static SEL (*p_sel)(const char *);
static void *(*p_msg)(void);
static void (*p_msg_stret)(void);
static int (*p_addMethod)(Class, SEL, void *, const char *);
static Method (*p_getInst)(Class, SEL);
extern const char *getprogname(void);

static int sk_off(const char *path) { return access(path, F_OK) == 0; }

static unsigned long imp_beginBGTaskWithName(id self, SEL cmd, id name, void *handler) {
    (void)cmd; (void)name;
    return ((unsigned long (*)(id, SEL, void *))(void *)p_msg)(self, p_sel("beginBackgroundTaskWithExpirationHandler:"), handler);
}
struct sk_range { uint32_t loc, len; };
static unsigned char imp_containsString(id self, SEL cmd, id str) {
    (void)cmd;
    if (!str || !p_msg_stret) return 0;
    struct sk_range r = { 0x7fffffffU, 0 };
    ((void (*)(struct sk_range *, id, SEL, id))p_msg_stret)(&r, self, p_sel("rangeOfString:"), str);
    return (r.loc != 0x7fffffffU && r.len != 0) ? 1 : 0;
}
static struct { const char *cls, *sel, *types; void *imp; const char *needs; } g_shims[] = {
    { "UIApplication", "beginBackgroundTaskWithName:expirationHandler:", "I@:@@?", (void *)imp_beginBGTaskWithName,
      "beginBackgroundTaskWithExpirationHandler:" },
    { "NSString", "containsString:", "c@:@", (void *)imp_containsString, "rangeOfString:" },
};
static int g_done[sizeof g_shims / sizeof g_shims[0]];

static void sk_install(void) {
    if (!p_getClass || !p_sel || !p_addMethod || !p_getInst || !p_msg) return;
    for (unsigned i = 0; i < sizeof g_shims / sizeof g_shims[0]; i++) {
        if (g_done[i]) continue;
        Class c = p_getClass(g_shims[i].cls);
        if (!c) continue;
        g_done[i] = 1;
        if (p_getInst(c, p_sel(g_shims[i].sel))) continue;
        if (!p_getInst(c, p_sel(g_shims[i].needs))) continue;
        p_addMethod(c, p_sel(g_shims[i].sel), g_shims[i].imp, g_shims[i].types);
    }
}
static void sk_add_image(const struct mach_header *mh, intptr_t slide) { (void)mh; (void)slide; sk_install(); }

__attribute__((constructor))
static void skeuse_ios7api_init(void) {
    extern int skeuse_enh_disabled(const char *key, const char *tmp_off);
    if (skeuse_enh_disabled("ios7api", "/private/var/tmp/skeuse_no_ios7api")) return;
    p_getClass = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "objc_getClass");
    p_sel = (SEL (*)(const char *))dlsym(RTLD_DEFAULT, "sel_registerName");
    p_msg = (void *(*)(void))dlsym(RTLD_DEFAULT, "objc_msgSend");
    p_msg_stret = (void (*)(void))dlsym(RTLD_DEFAULT, "objc_msgSend_stret");
    p_addMethod = (int (*)(Class, SEL, void *, const char *))dlsym(RTLD_DEFAULT, "class_addMethod");
    p_getInst = (Method (*)(Class, SEL))dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
    sk_install();
    _dyld_register_func_for_add_image(sk_add_image);
}

extern void objc_exception_throw(id exc) __attribute__((weak_import, noreturn));

static void sk_log_line(const char *line) {
    char path[512]; const char *paths[3]; int n = 0;
    const char *t = getenv("TMPDIR");
    if (t && *t) { snprintf(path, sizeof path, "%s%s", t, (t[strlen(t) - 1] == '/') ? "skeuse_exc.log" : "/skeuse_exc.log"); paths[n++] = path; }
    paths[n++] = "/private/var/tmp/skeuse_exc.log";
    int (*op)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
    long (*wr)(int, const void *, unsigned long) = (long (*)(int, const void *, unsigned long))dlsym(RTLD_DEFAULT, "write");
    if (!op || !wr) return;
    for (int i = 0; i < n; i++) {
        int fd = op(paths[i], 0x0209 , 0666);
        if (fd >= 0) { wr(fd, line, strlen(line)); close(fd); }
    }
}
static const char *sk_str(id obj, const char *selname) {
    if (!obj || !p_msg || !p_sel) return "";
    id s = ((id (*)(id, SEL))(void *)p_msg)(obj, p_sel(selname));
    if (!s) return "";
    const char *u = ((const char *(*)(id, SEL))(void *)p_msg)(s, p_sel("UTF8String"));
    return u ? u : "";
}
static void my_objc_exception_throw(id exc) {
    static int busy;
    if (!busy && !sk_off("/private/var/tmp/skeuse_no_exclog")) {
        busy = 1;
        char line[900];
        const char *nm = sk_str(exc, "name"), *rs = sk_str(exc, "reason");
        snprintf(line, sizeof line, "%s pid=%d EXC name=%.120s reason=%.600s\n", getprogname() ? getprogname() : "?", (int)getpid(), nm, rs);
        sk_log_line(line);
        busy = 0;
    }
    objc_exception_throw(exc);
}
__attribute__((used)) static const struct { const void *r, *o; } _ip_exc
    __attribute__((section("__DATA,__interpose"))) = { (const void *)my_objc_exception_throw, (const void *)objc_exception_throw };
