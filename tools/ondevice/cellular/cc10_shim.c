/*
 * Skeuse - iOS 6.1.4 on iPhone SE (1st gen, A9).
 * Copyright (C) 2026  KiwiOnGit
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 */

/* libSkeuSECC10Shim: loaded into the iOS 10.2.1 CommCenter (skeuse_commcenter10, dyld64).
 * os_log goes nowhere under iOS 6, and the 32-bit ReportCrash can't read arm64 crashes:
 * this decodes os_log calls to /var/tmp/cc10.log and writes a backtrace there on a fatal signal. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/ucontext.h>

#define LOG_PATH "/private/var/tmp/cc10.log"
#define DYLD_INTERPOSE(_r, _e) \
    __attribute__((used)) static struct { const void *r; const void *e; } _interpose_##_e \
    __attribute__((section("__DATA,__interpose"))) = { (const void *)&_r, (const void *)&_e };

static int g_fd = -1;

static void out(const char *s, size_t n) {
    if (g_fd < 0) return;
    if (write(g_fd, s, n) > 0 && lseek(g_fd, 0, SEEK_CUR) > (16 << 20)) {  /* keep <= 2 x 16 MB */
        rename(LOG_PATH, LOG_PATH ".old");
        int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644), old = g_fd;
        g_fd = fd;
        close(old);
    }
}

static void outf(const char *fmt, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) out(b, (size_t)n < sizeof b ? (size_t)n : sizeof b - 1);
}

/* --- os_log --- */
typedef const void *CFTypeRef;
extern void _os_log_impl(void *dso, void *log, uint8_t type, const char *fmt, uint8_t *buf, uint32_t size);

static void obj_desc(const void *o, char *d, size_t cap) {
    static CFTypeRef (*copyDesc)(CFTypeRef);
    static int (*getC)(CFTypeRef, char *, long, uint32_t);
    static void (*rel)(CFTypeRef);
    if (!copyDesc) {
        copyDesc = (CFTypeRef (*)(CFTypeRef))dlsym(RTLD_DEFAULT, "CFCopyDescription");
        getC = (int (*)(CFTypeRef, char *, long, uint32_t))dlsym(RTLD_DEFAULT, "CFStringGetCString");
        rel = (void (*)(CFTypeRef))dlsym(RTLD_DEFAULT, "CFRelease");
    }
    snprintf(d, cap, "%p", o);
    if (!o || !copyDesc || !getC || !rel) return;
    CFTypeRef s = copyDesc(o);
    if (s) { if (!getC(s, d, (long)cap, 0x08000100)) snprintf(d, cap, "%p", o); rel(s); }
}

/* buf: [flags][count] then per arg [desc: type<<4 | flags][size][data] */
static void render(const char *tag, const char *fmt, const uint8_t *buf, uint32_t size) {
    char line[2048];
    size_t L = 0;
    const uint8_t *p = buf ? buf + 2 : 0, *end = buf ? buf + size : 0;
    int n = (buf && size >= 2) ? buf[1] : 0;
    L += (size_t)snprintf(line, sizeof line, "%s ", tag);
    for (const char *f = fmt ? fmt : "(null)"; *f && L < sizeof line - 64; f++) {
        if (*f != '%') { line[L++] = *f; continue; }
        if (f[1] == '%') { line[L++] = '%'; f++; continue; }
        f++;
        if (*f == '{') { while (*f && *f != '}') f++; if (*f) f++; }
        while (*f && strchr("-+ #0123456789.*hlqjztL", *f)) f++;
        char conv = *f ? *f : 's';
        if (!*f) f--;
        if (n <= 0 || !p || p + 2 > end) { L += (size_t)snprintf(line + L, sizeof line - L, "<?>"); continue; }
        uint8_t desc = p[0], sz = p[1];
        const uint8_t *d = p + 2;
        p += 2 + sz; n--;
        if (p > end) break;
        uint64_t v = 0;
        memcpy(&v, d, sz > 8 ? 8 : sz);
        char tmp[512];
        int type = desc >> 4;
        if (type == 2 && v)               snprintf(tmp, sizeof tmp, "%s", (const char *)(uintptr_t)v);
        else if (type == 4)               obj_desc((const void *)(uintptr_t)v, tmp, sizeof tmp);
        else if (conv == 'x' || conv == 'X' || conv == 'p') snprintf(tmp, sizeof tmp, "0x%llx", (unsigned long long)v);
        else if (conv == 'u')             snprintf(tmp, sizeof tmp, "%llu", (unsigned long long)v);
        else if (sz == 4)                 snprintf(tmp, sizeof tmp, "%d", (int32_t)v);
        else                              snprintf(tmp, sizeof tmp, "%lld", (long long)v);
        L += (size_t)snprintf(line + L, sizeof line - L, "%s", tmp);
        if (L >= sizeof line - 2) L = sizeof line - 2;
    }
    line[L++] = '\n';
    out(line, L);
}

static __thread int g_in_log;  /* CF description calls can log themselves */
static void my_os_log_impl(void *dso, void *log, uint8_t type, const char *fmt, uint8_t *buf, uint32_t size) {
    (void)dso; (void)log;
    if (g_in_log) return;
    g_in_log = 1;
    render(type == 0x10 ? "E" : type == 0x11 ? "F" : type == 2 ? "D" : type == 1 ? "i" : "I", fmt, buf, size);
    g_in_log = 0;
}
/* info/debug are off without logd: enable everything so ABM/baseband logging shows up */
extern _Bool os_log_type_enabled(void *log, uint8_t type);
static _Bool my_os_log_type_enabled(void *log, uint8_t type) { (void)log; (void)type; return 1; }
DYLD_INTERPOSE(my_os_log_type_enabled, os_log_type_enabled)

/* --- notify: log each result; a failed registration gets a placeholder token (no deliveries) --- */
typedef void *dispatch_queue_t;
extern uint32_t notify_register_dispatch(const char *name, int *tok, dispatch_queue_t q, void *handler);
extern uint32_t notify_register_check(const char *name, int *tok);
extern uint32_t notify_register_mach_port(const char *name, uint32_t *port, int flags, int *tok);
extern uint32_t notify_post(const char *name);
static int g_fake_tok = 0x7f000000;

static uint32_t my_notify_register_dispatch(const char *name, int *tok, dispatch_queue_t q, void *h) {
    uint32_t st = notify_register_dispatch(name, tok, q, h);
    outf("N register_dispatch %s -> %u%s\n", name, st, st ? " FALLBACK" : "");
    if (st && tok) { *tok = __sync_add_and_fetch(&g_fake_tok, 1); st = 0; }
    return st;
}
static uint32_t my_notify_register_check(const char *name, int *tok) {
    uint32_t st = notify_register_check(name, tok);
    outf("N register_check %s -> %u%s\n", name, st, st ? " FALLBACK" : "");
    if (st && tok) { *tok = __sync_add_and_fetch(&g_fake_tok, 1); st = 0; }
    return st;
}
static uint32_t my_notify_register_mach_port(const char *name, uint32_t *port, int flags, int *tok) {
    uint32_t st = notify_register_mach_port(name, port, flags, tok);
    outf("N register_mach_port %s -> %u\n", name, st);
    return st;
}
static uint32_t my_notify_post(const char *name) {
    uint32_t st = notify_post(name);
    outf("N post %s -> %u\n", name, st);
    return st;
}
DYLD_INTERPOSE(my_notify_register_dispatch, notify_register_dispatch)
DYLD_INTERPOSE(my_notify_register_check, notify_register_check)
DYLD_INTERPOSE(my_notify_register_mach_port, notify_register_mach_port)
DYLD_INTERPOSE(my_notify_post, notify_post)

#ifndef LOG_ONLY  /* -DLOG_ONLY (libSkeuSELog10): just the os_log capture, for other iOS 10 daemons */
/* --- carrier bundle signature check: log what CarrierBundleUtilities reports --- */
typedef void (*cb_log_fn)(const char *);
extern void _ZN19CBSignUtilityLogger14setLogFunctionEPFvPKcE(void *self, cb_log_fn fn);
extern int SecKeyRawVerify(const void *key, uint32_t pad, const uint8_t *signed_data, size_t signed_len,
                           const uint8_t *sig, size_t sig_len);
static void cb_log(const char *m) { outf("CB %s\n", m ? m : "(null)"); }
static void my_cb_set_log(void *self, cb_log_fn fn) {
    (void)fn;
    _ZN19CBSignUtilityLogger14setLogFunctionEPFvPKcE(self, cb_log);
}
static int my_SecKeyRawVerify(const void *key, uint32_t pad, const uint8_t *d, size_t dl, const uint8_t *sg, size_t sl) {
    int st = SecKeyRawVerify(key, pad, d, dl, sg, sl);
    outf("CB SecKeyRawVerify pad=%u dlen=%zu siglen=%zu -> %d\n", pad, dl, sl, st);
    return st;
}
DYLD_INTERPOSE(my_cb_set_log, _ZN19CBSignUtilityLogger14setLogFunctionEPFvPKcE)
DYLD_INTERPOSE(my_SecKeyRawVerify, SecKeyRawVerify)

/* --- iOS 6 CoreTelephony -> iOS 10 CommCenter request names (kRequest values) --- */
extern const char *xpc_string_get_string_ptr(void *str);
static const char *req_map[][2] = {
    { "kPostponemenGetStatus",    "kPostponementGetStatus" },   /* iOS 6 typo */
    { "kPostponementIssueTicket", "kPostponementSetTicket" },
};
static const char *my_xpc_string_get_string_ptr(void *str) {
    const char *v = xpc_string_get_string_ptr(str);
    if (!v || v[0] != 'k') return v;
    for (unsigned i = 0; i < sizeof req_map / sizeof req_map[0]; i++)
        if (!strcmp(v, req_map[i][0])) { outf("R %s -> %s\n", v, req_map[i][1]); return req_map[i][1]; }
    return v;
}
DYLD_INTERPOSE(my_xpc_string_get_string_ptr, xpc_string_get_string_ptr)

#endif

/* --- crash --- */
static void sym(const char *what, uint64_t a) {
    Dl_info i;
    if (a && dladdr((const void *)(uintptr_t)a, &i) && i.dli_fname) {
        const char *b = strrchr(i.dli_fname, '/');
        outf("  %s 0x%llx %s`%s+0x%llx (base 0x%llx)\n", what, (unsigned long long)a, b ? b + 1 : i.dli_fname,
             i.dli_sname ? i.dli_sname : "?", (unsigned long long)(a - (uint64_t)(uintptr_t)(i.dli_saddr ? i.dli_saddr : i.dli_fbase)),
             (unsigned long long)(uintptr_t)i.dli_fbase);
    } else {
        outf("  %s 0x%llx\n", what, (unsigned long long)a);
    }
}

static void crash(int sig, siginfo_t *si, void *ctx) {
    ucontext_t *uc = (ucontext_t *)ctx;
    outf("CRASH sig=%d addr=%p thread=%p\n", sig, si ? si->si_addr : 0, (void *)pthread_self());
    if (uc && uc->uc_mcontext) {
        struct __darwin_arm_thread_state64 *ts = &uc->uc_mcontext->__ss;
        sym("pc", ts->__pc);
        sym("lr", ts->__lr);
        for (int r = 0; r < 4; r++) outf("  x%d=0x%llx\n", r, (unsigned long long)ts->__x[r]);
        uint64_t *fp = (uint64_t *)(uintptr_t)ts->__fp;
        for (int k = 0; k < 40 && fp && ((uintptr_t)fp & 7) == 0; k++) {
            sym("bt", fp[1]);
            uint64_t *nx = (uint64_t *)(uintptr_t)fp[0];
            if (nx <= fp) break;
            fp = nx;
        }
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

/* Write code in a shared-cache page (private copy of the page). */
extern int vm_protect(uint32_t task, uint64_t addr, uint64_t size, int set_max, int prot);
extern uint32_t mach_task_self_;
extern void sys_icache_invalidate(void *start, size_t len);
static int poke(uint8_t *f, const void *bytes, size_t n) {
    uint64_t pg = (uint64_t)(uintptr_t)f & ~0x3fffULL;
    size_t len = ((uint64_t)(uintptr_t)f + n > pg + 0x4000) ? 0x8000 : 0x4000;
    int kr = vm_protect(mach_task_self_, pg, len, 0, 0x1 | 0x2 | 0x10 /* R|W|COPY */);
    if (kr) return kr;
    memcpy(f, bytes, n);
    vm_protect(mach_task_self_, pg, len, 0, 0x1 | 0x4 /* R|X */);
    sys_icache_invalidate(f, n);
    return 0;
}

#ifndef LOG_ONLY
extern const void *_dyld_get_image_header(uint32_t image_index);

static void patch_main(uint64_t offset, const char *name,
                       const uint8_t *old, const uint8_t *new_, size_t n) {
    uint8_t *f = (uint8_t *)(uintptr_t)_dyld_get_image_header(0) + offset;
    if (memcmp(f, old, n)) {
        outf("GATE %s: original bytes mismatch\n", name);
        return;
    }
    outf("GATE %s: poke -> %d\n", name, poke(f, new_, n));
}

static void radio_stability(void) {
    static const uint8_t bt1_old[] = { 0x00, 0xf1, 0x44, 0xf9 };
    static const uint8_t bt2_old[] = { 0x20, 0xf3, 0x44, 0xf9 };
    static const uint8_t bt_new[] = { 0xe0, 0x03, 0x1f, 0xaa };
    static const uint8_t rat_old[] = { 0x42, 0x40, 0x36, 0x91 };
    static const uint8_t rat_new[] = { 0x42, 0x40, 0x34, 0x91 };
    static const uint8_t wd_old[] = { 0xfd, 0x7b, 0xbf, 0xa9 };
    static const uint8_t wd_new[] = { 0xc0, 0x03, 0x5f, 0xd6 };
    patch_main(0x5c1ebc, "bluetooth-1", bt1_old, bt_new, 4);
    patch_main(0x5c3c60, "bluetooth-2", bt2_old, bt_new, 4);
    patch_main(0x5c3c88, "bluetooth-3", bt2_old, bt_new, 4);
    patch_main(0x7de478, "rat-1", rat_old, rat_new, 4);
    patch_main(0x7e261c, "rat-2", rat_old, rat_new, 4);
    patch_main(0x26750c, "watchdog", wd_old, wd_new, 4);
}
#endif

/* Interposing misses calls made inside the shared cache (ABM, ctu loggers). Redirect _os_log_impl itself:
 * "ldr x16, #8; br x16; .quad my_os_log_impl" over its entry. */
static void hook_os_log_impl(void) {
    void *h = dlopen("/usr/lib/system/libsystem_trace.dylib", RTLD_NOW | RTLD_NOLOAD);
    uint8_t *f = h ? (uint8_t *)dlsym(h, "_os_log_impl") : 0;
    uint32_t tramp[4] = { 0x58000050 /* ldr x16, #8 */, 0xd61f0200 /* br x16 */ };
    uint64_t tgt = (uint64_t)(uintptr_t)&my_os_log_impl;
    memcpy(&tramp[2], &tgt, 8);
    outf("--- os_log hook: %p -> %d\n", f, f ? poke(f, tramp, 16) : -1);
}

/* Until the boot maps a cache patched by tools/patch_dsc64_xpc6.py: same libxpc wire-version fix in memory. */
static void xpc_accept_v3(void) {
    void *h = dlopen("/usr/lib/system/libxpc.dylib", RTLD_NOW | RTLD_NOLOAD);
    uint8_t *ref = h ? (uint8_t *)dlsym(h, "xpc_dictionary_set_date") : 0;  /* 0x18075200c unslid */
    if (!ref) return;
    uint8_t *f = ref - 0x18075200cULL + 0x1807469b4ULL;
    static const uint8_t old[4] = { 0x80, 0x09, 0x45, 0x7a }, new_[4] = { 0x80, 0x01, 0x4c, 0x7a };
    if (memcmp(f, old, 4)) return;
    outf("--- xpc wire v3: poke -> %d\n", poke(f, new_, 4));
}

__attribute__((constructor)) static void cc10_init(void) {
    const char *lp = getenv("SKEUSE_SHIM_LOG");
    g_fd = open(lp ? lp : LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    outf("--- cc10 start pid=%d\n", getpid());
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    int sigs[] = { SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGTRAP, SIGFPE };
    for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, 0);
    hook_os_log_impl();
    xpc_accept_v3();
#ifndef LOG_ONLY
    radio_stability();
#endif
}
