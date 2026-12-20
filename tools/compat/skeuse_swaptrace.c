#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <dlfcn.h>
#include <unistd.h>

struct mach_header;
extern uint32_t _dyld_image_count(void);
extern const struct mach_header *_dyld_get_image_header(uint32_t i);
extern const char *_dyld_get_image_name(uint32_t i);
extern void _dyld_register_func_for_add_image(void (*f)(const struct mach_header *, intptr_t));

#define FLAG_PATH "/private/var/tmp/skeuse_swaptrace"
#define QC_NAME   "/System/Library/Frameworks/QuartzCore.framework/QuartzCore"
#define QC_TEXT   0x32d2c000u
#define NEV       16384

enum { P_BEGIN, P_LAYER, P_END, P_WAIT, P_SWAIT, NP };
static const uint32_t k_ptr[NP] = { 0x39794e00, 0x39794e0c, 0x39794e04, 0x39794e18, 0x39794e14 };
static const uint32_t k_fn[NP]  = { 0x34fdf1a1, 0x34fdf111, 0x34fdf1b9, 0x34fdf201, 0x34fdf1e9 };

#define METAL_NAME  "/System/Library/Frameworks/Metal.framework/Metal"
#define METAL_TEXT  0x1d09c000u
#define METAL_TSIZE 0x55000u
#define METAL_SLOT  0x1d0f81ccu

enum { EV_BEGIN = 1, EV_LAYER = 2, EV_END = 3, EV_WAIT = 4, EV_SUBMIT = 5, EV_GLD = 6,
       EV_SWAIT = 7,
       EV_VSYNC = 8 };
struct ev { uint32_t t_lo, t_hi, kind, a, b, c; };
static struct ev g_ev[NEV];
static volatile uint32_t g_n;
static volatile int g_on;

typedef int (*begin_fn)(void *, int *);
typedef int (*layer_fn)(void *, int, void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                        uint32_t, uint32_t);
typedef int (*end_fn)(void *);
typedef int (*wait_fn)(void *, int, uint32_t, uint32_t, uint32_t);
typedef int (*submit_fn)(void *, uint32_t *);
static struct {
    begin_fn begin; layer_fn layer; end_fn end; wait_fn wait; submit_fn submit;
    uint64_t (*mach_absolute_time)(void);
    int (*mach_timebase_info)(uint32_t *);
    uint32_t (*IOSurfaceGetID)(void *);
    int (*open)(const char *, int, ...);
    int (*getpid)(void);
    int (*snprintf)(char *, size_t, const char *, ...);
    const char *(*getprogname)(void);
    unsigned *task_self;
    int (*vm_protect)(unsigned, uint32_t, uint32_t, int, int);
    uint32_t slide;
} S;

static void dump(void) {
    char path[96];
    S.snprintf(path, sizeof path, "/private/var/tmp/skeuse_swaptrace.%d.bin", S.getpid());
    int fd = S.open(path, 0x701 , 0600);
    if (fd < 0) return;
    uint32_t hdr[8] = { 0x52545753 , 1, 0, 0, NEV, sizeof(struct ev), S.slide, 0 };
    S.mach_timebase_info(&hdr[2]);
    write(fd, hdr, sizeof hdr);
    write(fd, g_ev, sizeof g_ev);
    close(fd);
}

static void rec(uint64_t t, uint32_t kind, uint32_t a, uint32_t b, uint32_t c) {
    if (!g_on) return;
    uint32_t i = __sync_fetch_and_add(&g_n, 1U);
    if (i >= NEV) return;
    struct ev *e = &g_ev[i];
    e->t_lo = (uint32_t)t; e->t_hi = (uint32_t)(t >> 32); e->kind = kind; e->a = a; e->b = b; e->c = c;
    if (i == NEV - 1) { g_on = 0; dump(); }
}

static void obs_begin(uint64_t t, int id, int r) { rec(t, EV_BEGIN, (uint32_t)id, (uint32_t)r, 0); }
static int w_begin(void *fb, int *id) {
    uint64_t t = S.mach_absolute_time();
    int r = S.begin(fb, id);
    rec(t, EV_BEGIN, id ? (uint32_t)*id : 0, (uint32_t)r, 0);
    return r;
}
static int w_layer(void *fb, int layer, void *surf, uint32_t s0, uint32_t s1, uint32_t s2, uint32_t s3, uint32_t d0,
                   uint32_t d1, uint32_t d2, uint32_t d3, uint32_t flags) {
    uint64_t t = S.mach_absolute_time();
    int r = S.layer(fb, layer, surf, s0, s1, s2, s3, d0, d1, d2, d3, flags);
    rec(t, EV_LAYER | ((uint32_t)layer & 0xff) << 8, surf ? S.IOSurfaceGetID(surf) : 0, flags, (uint32_t)r);
    return r;
}
static int w_end(void *fb) {
    static uint32_t nend;
    uint64_t t = S.mach_absolute_time();
    int r = S.end(fb);
    rec(t, EV_END, (uint32_t)r, 0, (uint32_t)(S.mach_absolute_time() - t));
    if (g_on && ++nend % 30 == 0) {
        int fd = S.open(FLAG_PATH ".dump", 0);
        if (fd >= 0) { close(fd); g_on = 0; dump(); }
    }
    return r;
}
typedef int (*swait_fn)(void *, int, uint32_t);
static swait_fn g_swait;
static int w_swait(void *fb, int id, uint32_t flags) {
    uint64_t t = S.mach_absolute_time();
    int r = g_swait(fb, id, flags);
    rec(t, EV_SWAIT | (flags & 0xffU) << 8, (uint32_t)id, (uint32_t)r, (uint32_t)(S.mach_absolute_time() - t));
    return r;
}
static void obs_vsync(uint64_t t, uint64_t cnt, uint64_t ts, int filled) {
    rec(t, EV_VSYNC, (uint32_t)cnt, (uint32_t)filled, (uint32_t)ts);
}
static int w_wait(void *fb, int id, uint32_t tlo, uint32_t thi, uint32_t flags) {
    uint64_t t = S.mach_absolute_time();
    int r = S.wait(fb, id, tlo, thi, flags);
    rec(t, EV_WAIT | (flags & 0x80000000u ? 0x10000u : 0), (uint32_t)id, (uint32_t)r,
        (uint32_t)(S.mach_absolute_time() - t));
    return r;
}

static int w_submit(void *q, uint32_t *args) {
    uint64_t t = S.mach_absolute_time();
    int r = S.submit(q, args);
    rec(t, EV_SUBMIT, args ? args[1] : 0, (uint32_t)r, (uint32_t)(S.mach_absolute_time() - t));
    return r;
}

static const char *const k_gld[] = {
    "gldFlushContext", "gldFlushObject", "gldPresentFramebufferData", "gldFinishContext", "gldWaitForContext",
    "gldTestObject", "gldFinishObject", "gldWaitForObject", "gldUpdateDrawFramebuffer", "gldClearFramebufferData",
    "gldDiscardFramebuffer",
};
#define NGLD (sizeof k_gld / sizeof k_gld[0])
typedef uint32_t (*gld_fn)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static gld_fn g_gld[NGLD];
static uint32_t gld_call(uint32_t w, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5,
                         uint32_t a6, uint32_t a7) {
    uint32_t pend = 0;
    if (w == 0 && a0) {
        pend = (*(volatile uint32_t *)(uintptr_t)(a0 + 0x14) ? 1U : 0U) |
               (*(volatile uint32_t *)(uintptr_t)(a0 + 0x10) ? 2U : 0U);
    }
    uint64_t t = S.mach_absolute_time();
    uint32_t r = g_gld[w](a0, a1, a2, a3, a4, a5, a6, a7);
    rec(t, EV_GLD, w | (a1 & 0xffU) << 8 | pend << 16, r, (uint32_t)(S.mach_absolute_time() - t));
    return r;
}

#define W(i) static uint32_t w_gld##i(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, \
                                     uint32_t a6, uint32_t a7) { return gld_call(i, a0, a1, a2, a3, a4, a5, a6, a7); }
W(0) W(1) W(2) W(3) W(4) W(5) W(6) W(7) W(8) W(9) W(10)
#undef W
static void *const k_gldw[NGLD] = { (void *)w_gld0, (void *)w_gld1, (void *)w_gld2, (void *)w_gld3, (void *)w_gld4,
    (void *)w_gld5, (void *)w_gld6, (void *)w_gld7, (void *)w_gld8, (void *)w_gld9, (void *)w_gld10 };

int skeuse_gld_wrap(const char *name, void *wrapper, void **next);
int skeuse_image_named(const struct mach_header *mh, const char *want);
int skeuse_swapbegin_hooked(void);
extern void (*volatile skeuse_swapbegin_observer)(uint64_t t, int id, int ret);
extern void (*volatile skeuse_vsync_observer)(uint64_t t, uint64_t counter, uint64_t ts, int filled);

static void on_add_image(const struct mach_header *mh, intptr_t slide) {
    static volatile uint32_t done;
    if (done || (uintptr_t)mh != METAL_TEXT + (uintptr_t)slide) return;
    if (!skeuse_image_named(mh, METAL_NAME)) return;
    if (!S.submit) *(void **)&S.submit = dlsym(RTLD_DEFAULT, "IOAccelCommandQueueSubmitCommandBuffers");
    if (!S.submit) return;
    volatile uint32_t *slot = (volatile uint32_t *)(uintptr_t)(METAL_SLOT + (uint32_t)slide);
    uint32_t cur = *slot, lo = METAL_TEXT + (uint32_t)slide;

    if (cur != (uint32_t)(uintptr_t)S.submit && !(cur >= lo && cur < lo + METAL_TSIZE)) return;
    done = 1;
    *slot = (uint32_t)(uintptr_t)w_submit;
}

__attribute__((constructor))
static void skeuse_swaptrace_init(void) {
#define L(f, n) if (!(*(void **)&S.f = dlsym(RTLD_DEFAULT, n))) return
    L(open, "open"); L(getprogname, "getprogname");
    int fd = S.open(FLAG_PATH, 0);
    if (fd < 0) return;
    close(fd);
    const char *me = S.getprogname();
    if (!me || strcmp(me, "backboardd")) return;
    L(mach_absolute_time, "mach_absolute_time"); L(mach_timebase_info, "mach_timebase_info");
    L(IOSurfaceGetID, "IOSurfaceGetID"); L(getpid, "getpid"); L(snprintf, "snprintf");
    L(task_self, "mach_task_self_"); L(vm_protect, "vm_protect");
#undef L
    const struct mach_header *qc = NULL;
    for (uint32_t i = 0, n = _dyld_image_count(); i < n; i++) {
        const char *nm = _dyld_get_image_name(i);
        if (nm && !strcmp(nm, QC_NAME)) { qc = _dyld_get_image_header(i); break; }
    }
    if (!qc) return;
    S.slide = (uint32_t)(uintptr_t)qc - QC_TEXT;
    void **p[NP];
    int begin_by_flush = skeuse_swapbegin_hooked();
    for (int i = 0; i < NP; i++) {
        p[i] = (void **)(uintptr_t)(k_ptr[i] + S.slide);
        if (i == P_BEGIN && begin_by_flush) continue;
        if ((uint32_t)(uintptr_t)*p[i] != k_fn[i] + S.slide) return;
    }

    if (S.vm_protect(*S.task_self, (k_ptr[0] + S.slide) & ~0xfffu, 0x1000, 0, 3 )) return;
    S.layer = (layer_fn)*p[P_LAYER]; S.end = (end_fn)*p[P_END]; S.wait = (wait_fn)*p[P_WAIT];
    for (unsigned i = 0; i < NGLD; i++) skeuse_gld_wrap(k_gld[i], k_gldw[i], (void **)&g_gld[i]);
    g_on = 1;
    if (begin_by_flush) skeuse_swapbegin_observer = obs_begin;
    else { S.begin = (begin_fn)*p[P_BEGIN]; *p[P_BEGIN] = (void *)w_begin; }
    *p[P_LAYER] = (void *)w_layer; *p[P_END] = (void *)w_end; *p[P_WAIT] = (void *)w_wait;
    g_swait = (swait_fn)*p[P_SWAIT]; *p[P_SWAIT] = (void *)w_swait;
    skeuse_vsync_observer = obs_vsync;
    _dyld_register_func_for_add_image(on_add_image);
}
