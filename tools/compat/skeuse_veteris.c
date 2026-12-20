#define NP_NAME   "skeuse_veteris"
#define NP_CLASS  "SkeuSEVeterisProtocol"
#include "skeuse_netproto.h"

static int np_match(id request) {
    id url = request ? MSG0(id, request, "URL") : NULL;
    if (!url) return 0;
    CFStringRef h = C.URLHost(url), p = h ? C.URLPath(url) : NULL;
    char hb[160] = "?", pb[200] = "";
    if (h) C.StrGetC(h, hb, sizeof hb, kCFStringEncodingUTF8);
    if (p) C.StrGetC(p, pb, sizeof pb, kCFStringEncodingUTF8);
    char t[380]; unsigned n = 0;
    for (const char *q = hb; *q && n < 200; q++) t[n++] = *q;
    for (const char *q = pb; *q && n < sizeof t - 1; q++) t[n++] = *q;
    t[n] = 0;
    np_trace("veteris-request ", t);
    if (h) CFRelease(h);
    if (p) CFRelease(p);
    return 0;
}
static char *np_extract(id request) { (void)request; return NULL; }
static int np_answer(const char *in, buf_t *out) { (void)in; (void)out; return 0; }

__attribute__((constructor))
static void skeuse_veteris_init(void) {
    static const char *const procs[] = { "Veteris", NULL };
    if (!np_setup(procs, "/private/var/tmp/skeuse_no_veteris")) return;
    np_start();
}

#include <sys/socket.h>
#include <netdb.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>

static int is_vet(void) {
    static int v = -1;
    if (v < 0) { const char *n = getprogname(); v = n && !strcmp(n, "Veteris"); }
    return v;
}
static void vnum(const char *tag, const char *a, long r, long e) {
    char t[300]; snprintf(t, sizeof t, "%s ret=%ld errno=%ld", a ? a : "", r, e);
    np_trace(tag, t);
}
static int my_getaddrinfo(const char *host, const char *svc, const struct addrinfo *h, struct addrinfo **res) {
    int r = getaddrinfo(host, svc, h, res);
    if (is_vet()) { char t[200]; snprintf(t, sizeof t, "%s:%s", host ? host : "-", svc ? svc : "-"); vnum("vet-gai ", t, r, 0); }
    return r;
}
static unsigned char g_p80[256];
static void note_resp(int fd, const void *b, long n) {
    if (!is_vet() || fd < 0 || fd > 255 || !g_p80[fd] || n <= 0) return;
    char t[330]; unsigned k = 0; const unsigned char *c = b; long i = 0;
    t[k++] = 'P'; t[k++] = ' ';
    for (long j = 0; j + 3 < n; j++) if (c[j] == 13 && c[j+1] == 10 && c[j+2] == 13 && c[j+3] == 10) { i = j + 4; break; }
    if (i) { for (long j = 0; j + 1 < i && k < 90; j++) if (c[j] == 'C' && c[j+1] == 'o') { while (j < i && c[j] != 13 && k < 90) t[k++] = c[j++]; t[k++] = '|'; break; } }
    t[k++] = 'B'; t[k++] = ' ';
    for (; i < n && k < sizeof t - 1; i++) t[k++] = (c[i] >= 32 && c[i] < 127) ? c[i] : '.';
    t[k] = 0; g_p80[fd] = 0; np_trace("vet-first-bytes ", t);
}
static long my_recv(int fd, void *b, unsigned long len, int fl) {
    long r = recv(fd, b, len, fl); int e = errno; if (r > 0) note_resp(fd, b, r); errno = e; return r;
}
static long my_read(int fd, void *b, unsigned long len) {
    long r = read(fd, b, len); int e = errno; if (r > 0) note_resp(fd, b, r); errno = e; return r;
}
static int my_connect(int fd, const struct sockaddr *sa, socklen_t len) {
    int r = connect(fd, sa, len), e = errno;
    if (is_vet() && sa && sa->sa_family == AF_INET) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)sa; char ip[32];
        inet_ntop(AF_INET, &in->sin_addr, ip, sizeof ip);
        char t[100]; snprintf(t, sizeof t, "%s:%d", ip, ntohs(in->sin_port)); vnum("vet-connect ", t, r, e);
        unsigned pt = ntohs(in->sin_port); if (pt == 80 || pt == 443) g_p80[fd & 255] = pt == 443 ? 2 : 1;
    }
    errno = e; return r;
}
#define INTERPOSE(rep, orig) __attribute__((used)) static const struct { const void *r, *o; } _ip_##rep \
    __attribute__((section("__DATA,__interpose"))) = { (const void *)rep, (const void *)orig }
INTERPOSE(my_getaddrinfo, getaddrinfo);
INTERPOSE(my_connect, connect);
INTERPOSE(my_recv, recv);
INTERPOSE(my_read, read);

#include <dlfcn.h>
__attribute__((constructor))
static void skeuse_veteris_tweaks(void) {
    if (!is_vet()) return;
    int (*op)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
    if (op) { int fd = op("/private/var/tmp/skeuse_no_veteris_tweaks", 0); if (fd >= 0) { close(fd); return; } }
    setenv("CFLOG_FORCE_STDERR", "1", 1);
    if (op) { int fd = op("/private/var/tmp/skeuse_veteris_stderr.log", 0x0209, 0666); if (fd >= 0) { dup2(fd, 2); close(fd); } }
    static const char *const libs[] = { "/Library/MobileSubstrate/MobileSubstrate.dylib",
        "/Library/MobileSubstrate/DynamicLibraries/VeterisAuth.dylib",
        "/Library/MobileSubstrate/DynamicLibraries/VeterisHelper.dylib", NULL };
    for (int i = 0; libs[i]; i++) {
        void *h = dlopen(libs[i], RTLD_NOW | RTLD_GLOBAL);
        const char *er = h ? "ok" : dlerror();
        char t[330]; snprintf(t, sizeof t, "%s %s", libs[i] + 1, er ? er : "?");
        np_trace("vet-tweak ", t);
    }
}

__asm__(".section __TEXT,__skeuse_tr,regular,pure_instructions\n.p2align 12\n.globl _skeuse_tramp_pool\n_skeuse_tramp_pool:\n.space 4096\n.text\n");
extern unsigned char skeuse_tramp_pool[4096];
static unsigned g_tramp_used;
static int ms_prologue_ok(const unsigned char *b) {
    unsigned h0 = b[0] | (b[1] << 8), h1 = b[2] | (b[3] << 8);
    int ok0 = ((h0 & 0xFE00) == 0xB400)  || ((h0 & 0xFF00) == 0xAF00 && 1)  ||
              ((h0 & 0xFF00) == 0x4600)  || ((h0 & 0xFF80) == 0xB080)  || h0 == 0xE92D;
    if (!ok0) return 0;
    if (h0 == 0xE92D) return 1;
    if ((h1 & 0xFE00) == 0xB400 || (h1 & 0xFF00) == 0xAF00 || (h1 & 0xFF00) == 0x4600 || (h1 & 0xFF80) == 0xB080 || h1 == 0xE92D) return 1;
    return 0;
}
static void ms_my_hook(void *target, void *repl, void **old) {
    char t[220];
    int (*vp)(unsigned, unsigned long, unsigned long, int, int) = (int (*)(unsigned, unsigned long, unsigned long, int, int))dlsym(RTLD_DEFAULT, "vm_protect");
    unsigned *tsk = (unsigned *)dlsym(RTLD_DEFAULT, "mach_task_self_");
    void *(*mm)(void *, unsigned long, int, int, int, long) = (void *(*)(void *, unsigned long, int, int, int, long))dlsym(RTLD_DEFAULT, "mmap");
    if (old) *old = NULL;
    unsigned long a = (unsigned long)target;
    if (!(a & 1) || (a & 3) != 1 || !vp || !tsk || !mm) { snprintf(t, sizeof t, "target %p unsupported (thumb/4-aligned required)", target); np_trace("ms-hook ", t); return; }
    unsigned char *f = (unsigned char *)(a & ~1UL);
    if (!ms_prologue_ok(f) || !ms_prologue_ok(f + 4)) {
        snprintf(t, sizeof t, "target %p prologue %02x%02x%02x%02x %02x%02x%02x%02x not relocatable", target, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7]);
        np_trace("ms-hook ", t); return;
    }
    if (g_tramp_used + 16 > sizeof skeuse_tramp_pool) { np_trace("ms-hook ", "trampoline pool full"); return; }
    unsigned char *tr = skeuse_tramp_pool + g_tramp_used;
    if (vp(*tsk, (unsigned long)skeuse_tramp_pool, 0x1000, 0, 0x7 | 0x10)) { np_trace("ms-hook ", "pool vm_protect failed"); return; }
    g_tramp_used += 16;
    for (int i = 0; i < 8; i++) tr[i] = f[i];
    tr[8] = 0xDF; tr[9] = 0xF8; tr[10] = 0x00; tr[11] = 0xF0;
    unsigned back = (unsigned)(a + 8);
    tr[12] = back; tr[13] = back >> 8; tr[14] = back >> 16; tr[15] = back >> 24;
    vp(*tsk, (unsigned long)skeuse_tramp_pool, 0x1000, 0, 0x5);
    void (*ic)(void *, unsigned long) = (void (*)(void *, unsigned long))dlsym(RTLD_DEFAULT, "sys_icache_invalidate");
    if (ic) ic(tr, 16);
    unsigned long pg = (unsigned long)f & ~0xfffUL;
    int r1 = vp(*tsk, pg, 0x2000, 0, 0x7 | 0x10);
    if (r1) { snprintf(t, sizeof t, "vm_protect failed %d", r1); np_trace("ms-hook ", t); return; }
    f[0] = 0xDF; f[1] = 0xF8; f[2] = 0x00; f[3] = 0xF0;
    unsigned r = (unsigned)repl;
    f[4] = r; f[5] = r >> 8; f[6] = r >> 16; f[7] = r >> 24;
    vp(*tsk, pg, 0x2000, 0, 0x5);
    if (ic) ic(f, 8);
    if (old) *old = (void *)((unsigned long)tr | 1u);
    snprintf(t, sizeof t, "hooked %p -> %p, orig tramp %p", target, repl, (void *)tr);
    np_trace("ms-hook ", t);
}
static void ms_patch_msh(void) {

    unsigned long m = (unsigned long)dlsym(RTLD_DEFAULT, "MSHookFunction");
    int (*vp)(unsigned, unsigned long, unsigned long, int, int) = (int (*)(unsigned, unsigned long, unsigned long, int, int))dlsym(RTLD_DEFAULT, "vm_protect");
    unsigned *tsk = (unsigned *)dlsym(RTLD_DEFAULT, "mach_task_self_");
    void (*ic)(void *, unsigned long) = (void (*)(void *, unsigned long))dlsym(RTLD_DEFAULT, "sys_icache_invalidate");
    char t[160];
    if (!m || !vp || !tsk) { np_trace("ms-patch ", "MSHookFunction not found"); return; }
    unsigned char *f = (unsigned char *)(m & ~1UL);
    unsigned long pg = (unsigned long)f & ~0xfffUL;
    if (vp(*tsk, pg, 0x2000, 0, 0x7 | 0x10)) { np_trace("ms-patch ", "vm_protect failed"); return; }
    unsigned r = (unsigned)(unsigned long)ms_my_hook;
    if (m & 1) {
        f[0] = 0xDF; f[1] = 0xF8; f[2] = 0x00; f[3] = 0xF0;
        f[4] = r; f[5] = r >> 8; f[6] = r >> 16; f[7] = r >> 24;
    } else {
        f[0] = 0x04; f[1] = 0xF0; f[2] = 0x1F; f[3] = 0xE5;
        f[4] = r; f[5] = r >> 8; f[6] = r >> 16; f[7] = r >> 24;
    }
    vp(*tsk, pg, 0x2000, 0, 0x5);
    if (ic) ic(f, 8);
    snprintf(t, sizeof t, "MSHookFunction@%p (%s) redirected", (void *)m, (m & 1) ? "thumb" : "arm");
    np_trace("ms-patch ", t);
}
#ifdef SKEUSE_EXT_MSHOOK
void skeuse_ms_patch_msh7(void);
void skeuse_ms_patch_msh(void) { skeuse_ms_patch_msh7(); }
#else
void skeuse_ms_patch_msh(void) {
    static int done;
    if (!done) { done = 1; ms_patch_msh(); }
}
#endif
__attribute__((constructor))
static void skeuse_installd_tweaks(void) {
    const char *n = getprogname();
    if (!n || strcmp(n, "installd")) return;
    int (*op)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
    if (op) { int fd = op("/private/var/tmp/skeuse_no_appsync", 0); if (fd >= 0) { close(fd); return; } }
    setenv("CFLOG_FORCE_STDERR", "1", 1);
    if (op) { int fd = op("/private/var/tmp/skeuse_installd_stderr.log", 0x0209, 0666); if (fd >= 0) { dup2(fd, 2); close(fd); } }

    static const char *const libs[] = { "/Library/Frameworks/CydiaSubstrate.framework/CydiaSubstrate",
        "/Library/MobileSubstrate/MobileSubstrate.dylib",
        "/Library/MobileSubstrate/DynamicLibraries/AppSyncUnified-installd.dylib", NULL };
    for (int i = 0; libs[i]; i++) {
        void *h = dlopen(libs[i], RTLD_NOW | RTLD_GLOBAL);
        const char *er = h ? "ok" : dlerror();
        char t[330]; snprintf(t, sizeof t, "%s %s", libs[i] + 1, er ? er : "?");
        np_trace("installd-tweak ", t);
        if (i == 0 && h) skeuse_ms_patch_msh();
    }
}

#include <mach/mach.h>
static int g_cpufix = -1;
static int cpufix_on(void) {
    if (g_cpufix < 0) {
        const char *n = getprogname();
        g_cpufix = n && !strcmp(n, "installd");
        if (g_cpufix) {
            int (*op)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
            if (op) { int fd = op("/private/var/tmp/skeuse_no_cpufix", 0); if (fd >= 0) { close(fd); g_cpufix = 0; } }
        }
    }
    return g_cpufix;
}
static kern_return_t my_host_info(host_t h, host_flavor_t fl, host_info_t info, mach_msg_type_number_t *cnt) {
    kern_return_t r = host_info(h, fl, info, cnt);
    if (r == 0 && fl == 1  && cpufix_on() && cnt && *cnt >= 6) {
        integer_t *w = (integer_t *)info;
        if (w[3] != 12 || w[4] != 11) { char t[80]; snprintf(t, sizeof t, "was type=%x sub=%d -> 12/11", w[3], w[4]); np_trace("cpufix ", t); }
        w[3] = 12; w[4] = 11;
    }
    return r;
}
INTERPOSE(my_host_info, host_info);
