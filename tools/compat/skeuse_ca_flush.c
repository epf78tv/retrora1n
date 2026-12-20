#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#include <syslog.h>

struct mach_header;
extern uint32_t _dyld_image_count(void);
extern const struct mach_header *_dyld_get_image_header(uint32_t i);
extern const char *_dyld_get_image_name(uint32_t i);
extern void _dyld_register_func_for_add_image(void (*f)(const struct mach_header *, intptr_t));

#define OFF_PATH  "/private/var/tmp/skeuse_no_caflush"
#define QC_NAME   "/System/Library/Frameworks/QuartzCore.framework/QuartzCore"
#define QC_TEXT   0x32d2c000u
#define BEGIN_PTR 0x39794e00u
#define BEGIN_FN  0x34fdf1a1u
#define VSEN_PTR  0x39794db0u
#define VSEN_FN   0x34fdf239u
#define VSDIS_PTR 0x39794da0u
#define VSDIS_FN  0x34fdf251u
#define FILL_PATH "/private/var/tmp/skeuse_vsyncfill"
#define GFX_NAME  "/System/Library/Frameworks/OpenGLE1.framework/libGFXShar10.dylib"

#define NREG 32
static struct { const char *name; void *wrapper; void **next; } g_reg[NREG];
static unsigned g_nreg;

__attribute__((visibility("hidden")))
int skeuse_gld_wrap(const char *name, void *wrapper, void **next) {
    if (g_nreg >= NREG) return -1;
    g_reg[g_nreg].name = name; g_reg[g_nreg].wrapper = wrapper; g_reg[g_nreg].next = next;
    g_nreg++;
    return 0;
}

__attribute__((visibility("hidden")))
void (*volatile skeuse_swapbegin_observer)(uint64_t t, int id, int ret);

static void *(*g_real_dlsym)(void *, const char *);
static void *volatile g_flush_outer;
static void *w_dlsym(void *h, const char *name) {
    void *r = g_real_dlsym(h, name);
    if (!r || !name || name[0] != 'g') return r;
    for (unsigned i = 0; i < g_nreg; i++)
        if (!strcmp(name, g_reg[i].name)) {
            if (*g_reg[i].next && *g_reg[i].next != r) continue;
            *g_reg[i].next = r;
            r = g_reg[i].wrapper;
        }
    if (!strcmp(name, "gldFlushContext") && !g_flush_outer) g_flush_outer = r;
    return r;
}

__attribute__((visibility("hidden")))
volatile uint32_t *skeuse_import_slot(const struct mach_header *mh, intptr_t slide, const char *sym) {
    const uint8_t *p = (const uint8_t *)mh;
    if (((const uint32_t *)p)[0] != 0xfeedfaceu) return NULL;
    uint32_t ncmds = ((const uint32_t *)p)[4];
    const uint8_t *c = p + 28;
    const uint32_t *symtab = NULL, *dysym = NULL;
    uint32_t le_vm = 0, le_fo = 0; int have_le = 0;
    for (uint32_t i = 0; i < ncmds; i++, c += ((const uint32_t *)c)[1]) {
        const uint32_t *w = (const uint32_t *)c;
        if (w[0] == 2) symtab = w;
        else if (w[0] == 0xb) dysym = w;
        else if (w[0] == 1 && !memcmp(c + 8, "__LINKEDIT", 11)) { le_vm = w[6]; le_fo = w[8]; have_le = 1; }
    }
    if (!symtab || !dysym || !have_le) return NULL;
    uintptr_t le = (uintptr_t)le_vm + (uintptr_t)slide - le_fo;
    const uint32_t *ind = (const uint32_t *)(le + dysym[14]);
    uint32_t nind = dysym[15], nsyms = symtab[3];
    const uint8_t *nl = (const uint8_t *)(le + symtab[2]);
    const char *str = (const char *)(le + symtab[4]);
    c = p + 28;
    for (uint32_t i = 0; i < ncmds; i++, c += ((const uint32_t *)c)[1]) {
        const uint32_t *w = (const uint32_t *)c;
        if (w[0] != 1) continue;
        const uint32_t *sec = w + 14;
        for (uint32_t k = 0; k < w[12]; k++, sec += 17) {
            uint32_t type = sec[14] & 0xff;
            if (type != 6 && type != 7) continue;
            for (uint32_t j = 0; j < sec[9] / 4; j++) {
                uint32_t si = sec[15] + j;
                if (si >= nind) break;
                uint32_t idx = ind[si];
                if (idx & 0xc0000000u || idx >= nsyms) continue;
                if (!strcmp(str + *(const uint32_t *)(nl + 12 * idx), sym))
                    return (volatile uint32_t *)(sec[8] + (uintptr_t)slide + 4 * j);
            }
        }
    }
    return NULL;
}

__attribute__((visibility("hidden")))
int skeuse_image_named(const struct mach_header *mh, const char *want) {
    for (uint32_t i = 0, n = _dyld_image_count(); i < n; i++)
        if (_dyld_get_image_header(i) == mh) {
            const char *nm = _dyld_get_image_name(i);
            return nm && !strcmp(nm, want);
        }
    return 0;
}

static uint32_t text_size(const struct mach_header *mh) {
    const uint8_t *c = (const uint8_t *)mh + 28;
    for (uint32_t i = 0, n = ((const uint32_t *)mh)[4]; i < n; i++, c += ((const uint32_t *)c)[1])
        if (((const uint32_t *)c)[0] == 1 && !memcmp(c + 8, "__TEXT", 7)) return ((const uint32_t *)c)[7];
    return 0;
}

static void on_add_image(const struct mach_header *mh, intptr_t slide) {
    static volatile uint32_t done;
    if (done || !skeuse_image_named(mh, GFX_NAME)) return;
    volatile uint32_t *slot = skeuse_import_slot(mh, slide, "_dlsym");
    if (!slot) { syslog(LOG_ERR, "skeuse_ca_flush: no _dlsym import in libGFXShar10; not hooking"); return; }
    uint32_t cur = *slot, lo = (uint32_t)(uintptr_t)mh;

    if (cur != (uint32_t)(uintptr_t)g_real_dlsym && !(cur >= lo && cur < lo + text_size(mh))) {
        syslog(LOG_ERR, "skeuse_ca_flush: libGFXShar10 dlsym slot holds %#x; not hooking", cur);
        return;
    }
    done = 1;
    *slot = (uint32_t)(uintptr_t)w_dlsym;
}

typedef uint32_t (*gld2_fn)(void *, uint32_t);
typedef uint32_t (*gld1_fn)(void *);
typedef int (*begin_fn)(void *, int *);
static gld2_fn g_update_next;
static gld1_fn g_flush_next;
static begin_fn g_begin;
static void *(*g_pthread_self)(void);
static uint64_t (*g_mach_absolute_time)(void);
static int g_flush_on;

#define NTHR 8
static struct { void *volatile thr; void *volatile ctx; } g_thr[NTHR];

static uint32_t w_update(void *ctx, uint32_t flags) {
    void *me = g_pthread_self();
    for (int i = 0; i < NTHR; i++) {
        void *t = g_thr[i].thr;
        if (t == me || (!t && __sync_bool_compare_and_swap(&g_thr[i].thr, NULL, me))) { g_thr[i].ctx = ctx; break; }
    }
    return g_update_next(ctx, flags);
}
static uint32_t w_flush(void *ctx) { return g_flush_next(ctx); }
static gld1_fn g_destroy_next;
static uint32_t w_destroy(void *ctx) {
    for (int i = 0; i < NTHR; i++)
        __sync_bool_compare_and_swap(&g_thr[i].ctx, ctx, NULL);
    return g_destroy_next(ctx);
}

typedef uint32_t (*gldseti_fn)(void *, uint32_t, const int32_t *);
static gldseti_fn g_seti_next;
static volatile int g_token_seen;
static uint32_t w_seti(void *ctx, uint32_t pname, const int32_t *params) {
    uint32_t r = g_seti_next(ctx, pname, params);
    gld1_fn flush = (gld1_fn)g_flush_outer;
    if (pname == 0x2c1 && ctx && flush && g_flush_next) {
        g_token_seen = 1;
        flush(ctx);
    }
    return r;
}

static int w_begin(void *fb, int *id) {
    gld1_fn flush = (gld1_fn)g_flush_outer;
    if (g_flush_on && !g_token_seen && flush && g_flush_next) {
        void *me = g_pthread_self();
        for (int i = 0; i < NTHR; i++)
            if (g_thr[i].thr == me) {
                void *ctx = g_thr[i].ctx;
                if (ctx) flush(ctx);
                break;
            }
    }
    void (*obs)(uint64_t, int, int) = skeuse_swapbegin_observer;
    uint64_t t = obs ? g_mach_absolute_time() : 0;
    int r = g_begin(fb, id);
    if (obs) obs(t, id ? *id : 0, r);
    return r;
}

typedef void *(*cfrl_current_fn)(void);
typedef void *(*cftimer_create_fn)(void *, double, double, unsigned long, long, void (*)(void *, void *), void *);
typedef void (*cfrl_add_timer_fn)(void *, void *, const void *);
typedef void (*cftimer_set_fn)(void *, double);
typedef double (*cfabs_now_fn)(void);
typedef void (*vscb_fn)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
typedef int (*vsen_fn)(void *, void *, void *);
typedef int (*vsdis_fn)(void *);
#define FILL_MARGIN_US 2000
static struct {
    cfrl_current_fn rl_current; cftimer_create_fn timer_create; cfrl_add_timer_fn add_timer;
    cftimer_set_fn set_fire; cfabs_now_fn abs_now; const void *common_modes;
    const void *(*copy_mode)(void *); void (*release)(const void *);
    const void *last_mode;
    double tick_s;
    vsen_fn enable; vsdis_fn disable; vscb_fn cb;
    void *timer; int on, armed, enabled;
    uint32_t a0, refcon;
    uint64_t last_cnt, next_ts, dur;
    int filled;
} V;

__attribute__((visibility("hidden")))
void (*volatile skeuse_vsync_observer)(uint64_t t, uint64_t counter, uint64_t ts, int filled);

static void deliver(uint64_t cnt, uint64_t ts, uint64_t dur, int filled) {
    V.last_cnt = cnt; V.next_ts = ts + dur; V.dur = dur; V.filled = filled;
    void (*obs)(uint64_t, uint64_t, uint64_t, int) = skeuse_vsync_observer;
    if (obs) obs(g_mach_absolute_time(), cnt, ts, filled);
    V.cb(V.a0, (uint32_t)cnt, (uint32_t)(cnt >> 32), (uint32_t)ts, (uint32_t)(ts >> 32), (uint32_t)dur,
         (uint32_t)(dur >> 32), V.refcon);
}

static void arm(void) {
    if (!V.timer || !V.enabled || V.filled || !V.dur) { V.armed = 0; return; }
    uint64_t now = g_mach_absolute_time();
    double margin = FILL_MARGIN_US * 1e-6;
    uint64_t d = V.next_ts > now ? V.next_ts - now : 0;
    if (d > 0xffffffffu) d = 0xffffffffu;
    double dt = (double)(uint32_t)d * V.tick_s;
    V.set_fire(V.timer, V.abs_now() + dt + margin);
    V.armed = 1;
}

static void on_timer(void *timer, void *info) {
    (void)timer; (void)info;
    if (!V.armed) return;
    V.armed = 0;
    if (!V.enabled || V.filled || !V.dur) return;
    deliver(V.last_cnt + 1, V.next_ts, V.dur, 1);
    arm();
}

#define VSYNC_GRACE_TICKS 30
#define NOGRACE_PATH "/private/var/tmp/skeuse_no_vsyncgrace"
static pthread_mutex_t g_vmtx = PTHREAD_MUTEX_INITIALIZER;
static int (*g_mtx_lock)(pthread_mutex_t *), (*g_mtx_unlock)(pthread_mutex_t *);
static int g_grace_on, g_pend, g_real_on;
static void *g_prim_fb;
static uint32_t g_en_refcon;

static void vlock(void) { g_mtx_lock(&g_vmtx); }
static void vunlock(void) { g_mtx_unlock(&g_vmtx); }

static void w_vscb(uint32_t a0, uint32_t c_lo, uint32_t c_hi, uint32_t t_lo, uint32_t t_hi, uint32_t d_lo,
                   uint32_t d_hi, uint32_t refcon) {
    uint64_t cnt = (uint64_t)c_hi << 32 | c_lo;
    if (g_grace_on) {
        vlock();
        if (g_pend && refcon == g_en_refcon) {
            if (--g_pend == 0) { V.disable(g_prim_fb); g_real_on = 0; }
            vunlock();
            return;
        }
        vunlock();
    }
    V.a0 = a0; V.refcon = refcon;
    if (!V.on) {
        void (*obs)(uint64_t, uint64_t, uint64_t, int) = skeuse_vsync_observer;
        if (obs) obs(g_mach_absolute_time(), cnt, (uint64_t)t_hi << 32 | t_lo, 0);
        V.cb(a0, c_lo, c_hi, t_lo, t_hi, d_lo, d_hi, refcon);
        return;
    }
    if (!V.timer && V.rl_current) {
        V.timer = V.timer_create(NULL, V.abs_now() + 1e9, 1e9, 0, 0, on_timer, NULL);
        if (V.timer) V.add_timer(V.rl_current(), V.timer, V.common_modes);
    }

    if (V.timer && V.copy_mode) {
        void *rl = V.rl_current();
        const void *m = V.copy_mode(rl);
        if (m) {
            if (m != V.last_mode) { V.add_timer(rl, V.timer, m); V.last_mode = m; }
            V.release(m);
        }
    }
    if (V.filled && cnt <= V.last_cnt) { V.filled = 0; arm(); return; }
    deliver(cnt, (uint64_t)t_hi << 32 | t_lo, (uint64_t)d_hi << 32 | d_lo, 0);
    arm();
}

static int w_vsen(void *fb, void *cb, void *refcon) {
    vlock();
    if (!g_prim_fb && fb) g_prim_fb = fb;
    if (fb != g_prim_fb) { int r = V.enable(fb, cb, refcon); vunlock(); return r; }
    if (cb && (!V.cb || V.cb == (vscb_fn)cb)) { V.cb = (vscb_fn)cb; cb = (void *)w_vscb; }
    if (g_pend && cb == (void *)w_vscb && (uint32_t)(uintptr_t)refcon == g_en_refcon) {
        g_pend = 0;
        V.enabled = 1; V.filled = 0; V.dur = 0;
        vunlock();
        return 0;
    }
    if (g_pend) { V.disable(g_prim_fb); g_pend = 0; g_real_on = 0; }
    int r = V.enable(fb, cb, refcon);
    if (!r) {
        g_real_on = 1; g_en_refcon = (uint32_t)(uintptr_t)refcon;
        V.enabled = 1; V.filled = 0; V.dur = 0;
    }
    vunlock();
    return r;
}
static int w_vsdis(void *fb) {
    vlock();
    if (fb != g_prim_fb) { int r = V.disable(fb); vunlock(); return r; }
    V.enabled = 0; V.armed = 0;
    if (g_grace_on && g_real_on) {
        if (!g_pend) g_pend = VSYNC_GRACE_TICKS;
        vunlock();
        return 0;
    }
    int r = V.disable(fb);
    if (!r) g_real_on = 0;
    vunlock();
    return r;
}

__attribute__((visibility("hidden")))
int skeuse_swapbegin_hooked(void) { return g_begin != NULL; }

__attribute__((constructor))
static void skeuse_ca_flush_init(void) {
    const char *(*getprogname_)(void) = (const char *(*)(void))dlsym(RTLD_DEFAULT, "getprogname");
    const char *me = getprogname_ ? getprogname_() : NULL;
    if (!me || strcmp(me, "backboardd")) return;
    *(void **)&g_real_dlsym = dlsym(RTLD_DEFAULT, "dlsym");
    *(void **)&g_pthread_self = dlsym(RTLD_DEFAULT, "pthread_self");
    *(void **)&g_mach_absolute_time = dlsym(RTLD_DEFAULT, "mach_absolute_time");
    int (*vm_protect_)(unsigned, uint32_t, uint32_t, int, int) =
        (int (*)(unsigned, uint32_t, uint32_t, int, int))dlsym(RTLD_DEFAULT, "vm_protect");
    unsigned *task_self = (unsigned *)dlsym(RTLD_DEFAULT, "mach_task_self_");
    int (*open_)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
    if (!g_real_dlsym || !g_pthread_self || !g_mach_absolute_time || !vm_protect_ || !task_self || !open_) return;

    const struct mach_header *qc = NULL;
    for (uint32_t i = 0, n = _dyld_image_count(); i < n; i++) {
        const char *nm = _dyld_get_image_name(i);
        if (nm && !strcmp(nm, QC_NAME)) { qc = _dyld_get_image_header(i); break; }
    }
    if (!qc) return;
    uint32_t slide = (uint32_t)(uintptr_t)qc - QC_TEXT;
    void **p = (void **)(uintptr_t)(BEGIN_PTR + slide);
    if ((uint32_t)(uintptr_t)*p != BEGIN_FN + slide) {
        syslog(LOG_ERR, "skeuse_ca_flush: QuartzCore SwapBegin pointer %p unexpected; not hooking", *p);
        return;
    }
    if (vm_protect_(*task_self, (BEGIN_PTR + slide) & ~0xfffu, 0x1000, 0, 3 )) return;

    int fd = open_(OFF_PATH, 0);
    if (fd >= 0) close(fd);
    g_flush_on = fd < 0;
    if (g_flush_on) {
        skeuse_gld_wrap("gldUpdateDrawFramebuffer", (void *)w_update, (void **)&g_update_next);
        skeuse_gld_wrap("gldFlushContext", (void *)w_flush, (void **)&g_flush_next);
        skeuse_gld_wrap("gldDestroyContext", (void *)w_destroy, (void **)&g_destroy_next);
        skeuse_gld_wrap("gldSetInteger", (void *)w_seti, (void **)&g_seti_next);
    }
    g_begin = (begin_fn)*p;
    *p = (void *)w_begin;

    void **pen = (void **)(uintptr_t)(VSEN_PTR + slide), **pdis = (void **)(uintptr_t)(VSDIS_PTR + slide);
    uint32_t tb[2] = { 0, 0 };
    int (*timebase_)(uint32_t *) = (int (*)(uint32_t *))dlsym(RTLD_DEFAULT, "mach_timebase_info");
    *(void **)&V.rl_current = dlsym(RTLD_DEFAULT, "CFRunLoopGetCurrent");
    *(void **)&V.timer_create = dlsym(RTLD_DEFAULT, "CFRunLoopTimerCreate");
    *(void **)&V.add_timer = dlsym(RTLD_DEFAULT, "CFRunLoopAddTimer");
    *(void **)&V.set_fire = dlsym(RTLD_DEFAULT, "CFRunLoopTimerSetNextFireDate");
    *(void **)&V.abs_now = dlsym(RTLD_DEFAULT, "CFAbsoluteTimeGetCurrent");
    *(void **)&V.copy_mode = dlsym(RTLD_DEFAULT, "CFRunLoopCopyCurrentMode");
    *(void **)&V.release = dlsym(RTLD_DEFAULT, "CFRelease");
    if (!V.release) V.copy_mode = NULL;
    const void *const *modes = (const void *const *)dlsym(RTLD_DEFAULT, "kCFRunLoopCommonModes");
    int fill = open_(FILL_PATH, 0);
    if (fill >= 0) close(fill);
    int nograce = open_(NOGRACE_PATH, 0);
    if (nograce >= 0) close(nograce);
    int fill_ok = fill >= 0 && timebase_ && !timebase_(tb) && tb[1] && modes && V.rl_current && V.timer_create &&
                  V.add_timer && V.set_fire && V.abs_now;
    *(void **)&g_mtx_lock = dlsym(RTLD_DEFAULT, "pthread_mutex_lock");
    *(void **)&g_mtx_unlock = dlsym(RTLD_DEFAULT, "pthread_mutex_unlock");
    if ((fill_ok || nograce < 0) && g_mtx_lock && g_mtx_unlock &&
        (uint32_t)(uintptr_t)*pen == VSEN_FN + slide && (uint32_t)(uintptr_t)*pdis == VSDIS_FN + slide) {
        if (fill_ok) {
            V.tick_s = (double)tb[0] / (double)tb[1] * 1e-9;
            V.common_modes = *modes;
            V.on = 1;
        }
        g_grace_on = nograce < 0;
        V.enable = (vsen_fn)*pen; V.disable = (vsdis_fn)*pdis;
        *pen = (void *)w_vsen; *pdis = (void *)w_vsdis;
    }
    _dyld_register_func_for_add_image(on_add_image);
    syslog(LOG_NOTICE, "skeuse_ca_flush: flush at swap token (SwapBegin fallback) %s, vsync fill %s, vsync grace %s",
           g_flush_on ? "on" : "off", V.on ? "on" : "off", g_grace_on ? "on" : "off");
}
