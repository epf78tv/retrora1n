#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <dlfcn.h>
#include <unistd.h>

#define FLAG_PATH     "/private/var/tmp/skeuse_prof"
#define OUT_DIR       "/private/var/tmp"
#define PROF_SECONDS  120
#define PERIOD_US     40000
#define MAX_FRAMES    40
#define MAX_THREADS   96
#define NENT          65536

typedef unsigned int mport_t;
typedef int kret_t;

static struct {
    mport_t *task_self;
    kret_t (*task_threads)(mport_t, mport_t **, unsigned *);
    kret_t (*thread_suspend)(mport_t);
    kret_t (*thread_resume)(mport_t);
    kret_t (*thread_get_state)(mport_t, int, uint32_t *, unsigned *);
    kret_t (*thread_info)(mport_t, int, int *, unsigned *);
    kret_t (*vm_read_overwrite)(mport_t, uint32_t, uint32_t, uint32_t, uint32_t *);
    kret_t (*vm_deallocate)(mport_t, uint32_t, uint32_t);
    kret_t (*mach_port_deallocate)(mport_t, mport_t);
    mport_t (*mach_thread_self)(void);
    uint64_t (*mach_absolute_time)(void);
    kret_t (*mach_timebase_info)(uint32_t *);
    void *(*pthread_from_mach_thread_np)(mport_t);
    int (*pthread_getname_np)(void *, char *, size_t);
    int (*pthread_create)(void **, const void *, void *(*)(void *), void *);
    int (*pthread_detach)(void *);
    int (*open)(const char *, int, ...);
    int (*rename)(const char *, const char *);
    int (*getpid)(void);
    const char *(*getprogname)(void);
    int (*snprintf)(char *, size_t, const char *, ...);
    int (*dladdr)(const void *, Dl_info *);
    int (*usleep)(unsigned);
    void (*qsort)(void *, size_t, size_t, int (*)(const void *, const void *));
} S;

volatile int skeuse_prof_on;
static struct { volatile uint64_t n __attribute__((aligned(8))), ticks __attribute__((aligned(8))),
    amount __attribute__((aligned(8))), max_ticks __attribute__((aligned(8))); } g_ctr[4] __attribute__((aligned(8)));
static const char *const k_ctr_name[4] = {
    "MTLCompiler round trips (skeuse_mtlcd)", "glTexImage2D", "glTexSubImage2D", "row-bytes repacks (bytes copied)"
};
uint64_t skeuse_prof_now(void) { return skeuse_prof_on ? S.mach_absolute_time() : 0; }
void skeuse_prof_add(int i, uint64_t t0, uint64_t amount) {
    if (!skeuse_prof_on || i < 0 || i > 3) return;
    uint64_t dt = t0 ? S.mach_absolute_time() - t0 : 0;
    __sync_fetch_and_add(&g_ctr[i].n, 1ULL);
    __sync_fetch_and_add(&g_ctr[i].ticks, dt);
    __sync_fetch_and_add(&g_ctr[i].amount, amount);
    if (dt > g_ctr[i].max_ticks) g_ctr[i].max_ticks = dt;
}

static struct { mport_t port; uint32_t samples, running, cpu_permille_sum; char name[48]; } g_thr[MAX_THREADS];
static int g_nthr;
static struct { uint32_t addr; uint16_t thr; uint8_t kind; uint8_t used; uint32_t count; } g_ent[NENT];
static uint32_t g_total_samples, g_dropped;

static int thr_slot(mport_t port) {
    for (int i = 0; i < g_nthr; i++) if (g_thr[i].port == port) return i;
    if (g_nthr == MAX_THREADS) return -1;
    g_thr[g_nthr].port = port;
    void *pt = S.pthread_from_mach_thread_np ? S.pthread_from_mach_thread_np(port) : NULL;
    if (pt && S.pthread_getname_np) S.pthread_getname_np(pt, g_thr[g_nthr].name, sizeof g_thr[g_nthr].name);
    return g_nthr++;
}

static void bump(int thr, int kind, uint32_t addr) {
    uint32_t h = (addr * 2654435761u) ^ ((uint32_t)thr << 20) ^ ((uint32_t)kind << 30);
    for (uint32_t i = 0; i < 64; i++) {
        uint32_t k = (h + i) & (NENT - 1);
        if (!g_ent[k].used) { g_ent[k].used = 1; g_ent[k].addr = addr; g_ent[k].thr = (uint16_t)thr; g_ent[k].kind = (uint8_t)kind; }
        if (g_ent[k].addr == addr && g_ent[k].thr == thr && g_ent[k].kind == kind) { g_ent[k].count++; return; }
    }
    g_dropped++;
}

static void sample_thread(mport_t th) {
    int slot = thr_slot(th);
    if (slot < 0) return;
    int bi[10]; unsigned bic = 10;
    int running = 0, cpu = 0;
    if (S.thread_info(th, 3, bi, &bic) == 0) { running = (bi[6] == 1); cpu = bi[4]; }
    uint32_t st[17]; unsigned stc = 17;
    uint32_t frames[MAX_FRAMES]; int nf = 0;
    if (S.thread_suspend(th) != 0) return;
    if (S.thread_get_state(th, 1 , st, &stc) == 0) {
        frames[nf++] = st[15];
        frames[nf++] = st[14];
        uint32_t fp = st[7];
        while (nf < MAX_FRAMES && fp && !(fp & 3)) {
            uint32_t fr[2], got = 0;
            if (S.vm_read_overwrite(*S.task_self, fp, 8, (uint32_t)(uintptr_t)fr, &got) || got != 8) break;
            if (fr[1]) frames[nf++] = fr[1];
            if (fr[0] <= fp) break;
            fp = fr[0];
        }
    }
    S.thread_resume(th);
    if (!nf) return;
    g_thr[slot].samples++;
    g_thr[slot].running += (uint32_t)running;
    g_thr[slot].cpu_permille_sum += (uint32_t)cpu;
    bump(slot, 0, frames[0] & ~1u);
    for (int i = 0; i < nf; i++) {
        uint32_t a = frames[i] & ~1u; int seen = 0;
        for (int j = 0; j < i; j++) if ((frames[j] & ~1u) == a) { seen = 1; break; }
        if (!seen && a) bump(slot, 1, a);
    }
}

static char g_buf[256 << 10];
static size_t g_len;
#define OUT(...) do { if (g_len < sizeof g_buf - 512) g_len += (size_t)S.snprintf(g_buf + g_len, sizeof g_buf - g_len, __VA_ARGS__); } while (0)

static int by_count(const void *a, const void *b) {
    uint32_t ca = g_ent[*(const uint32_t *)a].count, cb = g_ent[*(const uint32_t *)b].count;
    return ca < cb ? 1 : ca > cb ? -1 : 0;
}

static double td(uint64_t x) { return (double)(uint32_t)(x >> 32) * 4294967296.0 + (double)(uint32_t)x; }

static void sym(uint32_t a) {
    Dl_info di;
    if (S.dladdr((void *)(uintptr_t)a, &di) && di.dli_fname) {
        const char *b = di.dli_fname;
        for (const char *q = b; *q; q++) if (*q == '/') b = q + 1;
        OUT("%s+0x%x", b, (unsigned)(a - (uint32_t)(uintptr_t)di.dli_fbase));
        if (di.dli_sname) OUT("  %s+0x%x", di.dli_sname, (unsigned)(a - ((uint32_t)(uintptr_t)di.dli_saddr & ~1u)));
    } else OUT("0x%08x", (unsigned)a);
}

static void report(uint64_t t_start, int final) {
    static uint32_t idx[NENT];
    uint32_t tb[2] = { 1, 1 }; S.mach_timebase_info(tb);
    double tick_ms = (double)tb[0] / tb[1] / 1e6;
    g_len = 0;
    OUT("skeuse_prof %s[%d]  %.1f s  %u sample rounds  %s  (dropped %u)\n\n", S.getprogname(), S.getpid(),
        td(S.mach_absolute_time() - t_start) * tick_ms / 1000.0, (unsigned)g_total_samples,
        final ? "FINAL" : "partial", (unsigned)g_dropped);
    for (int i = 0; i < 4; i++)
        OUT("%-40s n=%llu  total %.0f ms  avg %.2f ms  max %.1f ms  amount %llu\n", k_ctr_name[i],
            (unsigned long long)g_ctr[i].n, td(g_ctr[i].ticks) * tick_ms,
            g_ctr[i].n ? td(g_ctr[i].ticks) * tick_ms / td(g_ctr[i].n) : 0.0, td(g_ctr[i].max_ticks) * tick_ms,
            (unsigned long long)g_ctr[i].amount);
    OUT("\nthreads (running = sampled in TH_STATE_RUNNING):\n");
    for (int t = 0; t < g_nthr; t++)
        OUT("  T%-2d port 0x%x  samples %u  running %u%%  avg cpu %.1f%%  '%s'\n", t, g_thr[t].port, g_thr[t].samples,
            g_thr[t].samples ? 100 * g_thr[t].running / g_thr[t].samples : 0,
            g_thr[t].samples ? g_thr[t].cpu_permille_sum / 10.0 / g_thr[t].samples : 0.0, g_thr[t].name);
    for (int t = 0; t < g_nthr; t++) {
        if (!g_thr[t].samples) continue;
        for (int kind = 0; kind < 2; kind++) {
            uint32_t n = 0;
            for (uint32_t k = 0; k < NENT; k++) if (g_ent[k].used && g_ent[k].thr == t && g_ent[k].kind == kind) idx[n++] = k;
            S.qsort(idx, n, sizeof idx[0], by_count);
            uint32_t lim = kind ? 45 : 15;
            OUT("\n== T%d '%s' %s (of %u) ==\n", t, g_thr[t].name, kind ? "inclusive frames" : "leaf pc", g_thr[t].samples);
            for (uint32_t i = 0; i < n && i < lim; i++) {
                if (g_ent[idx[i]].count * 50 < g_thr[t].samples && i >= 5) break;
                OUT("%6u %3u%%  ", (unsigned)g_ent[idx[i]].count, (unsigned)(100 * g_ent[idx[i]].count / g_thr[t].samples));
                sym(g_ent[idx[i]].addr); OUT("\n");
            }
        }
    }
    char path[128], tmp[136];
    S.snprintf(path, sizeof path, OUT_DIR "/skeuse_prof.%s.%d.txt", S.getprogname(), S.getpid());
    S.snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = S.open(tmp, 0x601 , 0644);
    if (fd < 0) return;
    write(fd, g_buf, g_len);
    close(fd);
    S.rename(tmp, path);
}

static void *prof_main(void *arg) {
    (void)arg;
    mport_t self = S.mach_thread_self();
    uint64_t t0 = S.mach_absolute_time(), last = t0;
    uint32_t tb[2] = { 1, 1 }; S.mach_timebase_info(tb);
    double ticks_per_s = 1e9 * tb[1] / tb[0];
    while (td(S.mach_absolute_time() - t0) < PROF_SECONDS * ticks_per_s) {
        mport_t *list = NULL; unsigned n = 0;
        if (S.task_threads(*S.task_self, &list, &n) == 0) {
            for (unsigned i = 0; i < n; i++) {
                if (list[i] != self) sample_thread(list[i]);
            }
            for (unsigned i = 0; i < n; i++) S.mach_port_deallocate(*S.task_self, list[i]);
            S.vm_deallocate(*S.task_self, (uint32_t)(uintptr_t)list, n * sizeof *list);
            g_total_samples++;
        }
        if (td(S.mach_absolute_time() - last) > 10 * ticks_per_s) { report(t0, 0); last = S.mach_absolute_time(); }
        S.usleep(PERIOD_US);
    }
    report(t0, 1);
    skeuse_prof_on = 0;
    return NULL;
}

__attribute__((constructor))
static void skeuse_prof_init(void) {
#define L(f, n) if (!(*(void **)&S.f = dlsym(RTLD_DEFAULT, n))) return
    L(open, "open"); L(getprogname, "getprogname");
    int fd = S.open(FLAG_PATH, 0);
    if (fd < 0) return;
    char want[256]; ssize_t n = read(fd, want, sizeof want - 1);
    close(fd);
    want[n > 0 ? n : 0] = 0;
    const char *me = S.getprogname();
    if (!me || !strstr(want[0] > ' ' ? want : "backboardd", me)) return;
    L(task_self, "mach_task_self_"); L(task_threads, "task_threads"); L(thread_suspend, "thread_suspend");
    L(thread_resume, "thread_resume"); L(thread_get_state, "thread_get_state"); L(thread_info, "thread_info");
    L(vm_read_overwrite, "vm_read_overwrite"); L(vm_deallocate, "vm_deallocate");
    L(mach_port_deallocate, "mach_port_deallocate"); L(mach_thread_self, "mach_thread_self");
    L(mach_absolute_time, "mach_absolute_time"); L(mach_timebase_info, "mach_timebase_info");
    L(pthread_create, "pthread_create"); L(pthread_detach, "pthread_detach"); L(rename, "rename");
    L(getpid, "getpid"); L(snprintf, "snprintf"); L(dladdr, "dladdr"); L(usleep, "usleep"); L(qsort, "qsort");
#undef L
    *(void **)&S.pthread_from_mach_thread_np = dlsym(RTLD_DEFAULT, "pthread_from_mach_thread_np");
    *(void **)&S.pthread_getname_np = dlsym(RTLD_DEFAULT, "pthread_getname_np");
    skeuse_prof_on = 1;
    void *t;
    if (S.pthread_create(&t, NULL, prof_main, NULL) == 0) S.pthread_detach(t); else skeuse_prof_on = 0;
}
