#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <syslog.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>

static void glrb_log(const char *fmt, unsigned a, unsigned b, unsigned c, unsigned d) {
    static int n; if (n >= 80 || access("/private/var/tmp/skeuse_no_glrblog", F_OK) == 0) return; n++;
    char t[200]; int k = snprintf(t, sizeof t, "pid=%d ", (int)getpid()); k += snprintf(t + k, sizeof t - k, fmt, a, b, c, d);
    if (k < (int)sizeof t - 1) t[k++] = '\n';
    int fd = open("/private/var/tmp/skeuse_glrb.log", O_WRONLY | O_CREAT | O_APPEND, 0666); if (fd >= 0) { write(fd, t, k); close(fd); }
}

struct mach_header;
extern uint32_t _dyld_image_count(void);
extern const struct mach_header *_dyld_get_image_header(uint32_t i);
extern const char *_dyld_get_image_name(uint32_t i);
extern void _dyld_register_func_for_add_image(void (*f)(const struct mach_header *, intptr_t));

#define GL_UNPACK_ALIGNMENT        0x0CF5
#define GL_PACK_ROW_BYTES_APPLE    0x8A15
#define GL_UNPACK_ROW_BYTES_APPLE  0x8A16
#define GL_UNPACK_CLIENT_STORAGE_APPLE 0x85B2

typedef void (*pixel_store_fn)(void *gc, uint32_t pname, int32_t param);
typedef void (*tex_fn)(void *gc, uint32_t target, int32_t level, int32_t a3, int32_t a4, int32_t w, int32_t h,
                       uint32_t format, uint32_t type, const void *pixels);

#define NSTATE 16
static struct { void *gc; int32_t row_bytes; int32_t align; } g_state[NSTATE];
static volatile uint32_t g_lock;
static unsigned g_next;

static void lock(void)   { while (__sync_lock_test_and_set(&g_lock, 1U)) __asm__ volatile("yield"); }
static void unlock(void) { __sync_lock_release(&g_lock); }

static int slot_for(void *gc, int create) {
    for (int i = 0; i < NSTATE; i++) if (g_state[i].gc == gc) return i;
    if (!create) return -1;
    int i = (int)(g_next++ % NSTATE);
    g_state[i].gc = gc; g_state[i].row_bytes = 0; g_state[i].align = 4;
    return i;
}

static void get_state(void *gc, int32_t *rb, int32_t *align) {
    lock();
    int i = slot_for(gc, 0);
    *rb = i < 0 ? 0 : g_state[i].row_bytes;
    *align = i < 0 ? 4 : g_state[i].align;
    unlock();
}

static int bytes_per_pixel(uint32_t format, uint32_t type) {
    int comps;
    switch (format) {
    case 0x1906: case 0x1909: case 0x1903: comps = 1; break;
    case 0x190A: case 0x8227: comps = 2; break;
    case 0x1907: comps = 3; break;
    case 0x1908: case 0x80E1: comps = 4; break;
    case 0x8A1F: return 2;
    default: return 0;
    }
    switch (type) {
    case 0x1401: return comps;
    case 0x8363: case 0x8033: case 0x8034:
    case 0x8365: case 0x8366:
        return 2;
    case 0x8367: return 4;
    case 0x8D61: case 0x140B: return 2 * comps;
    case 0x1406: return 4 * comps;
    default: return 0;
    }
}

extern uint64_t skeuse_prof_now(void);
extern void skeuse_prof_add(int counter, uint64_t t0, uint64_t amount);

static void *repack(void *gc, int32_t w, int32_t h, uint32_t format, uint32_t type, const void *pixels) {
    int32_t rb, align;
    get_state(gc, &rb, &align);
    if (rb <= 0 || !pixels || w <= 0 || h <= 0) return NULL;
    int bpp = bytes_per_pixel(format, type);
    if (!bpp) return NULL;
    size_t packed = (size_t)w * (size_t)bpp;
    size_t dst_rb = (packed + (size_t)align - 1) & ~((size_t)align - 1);
    if ((size_t)rb == dst_rb || (size_t)rb < packed) return NULL;
    if (dst_rb > (64u << 20) / (size_t)h) return NULL;
    uint8_t *dst = malloc(dst_rb * (size_t)h);
    if (!dst) return NULL;
    const uint8_t *src = pixels;
    for (int32_t y = 0; y < h; y++) memcpy(dst + (size_t)y * dst_rb, src + (size_t)y * (size_t)rb, packed);
    skeuse_prof_add(3, 0, dst_rb * (uint64_t)h);
    return dst;
}

static pixel_store_fn g_ps[2];
static tex_fn g_ti[4], g_ts[4];

static void ps_common(pixel_store_fn orig, void *gc, uint32_t pname, int32_t param) {
    if (pname == GL_UNPACK_ROW_BYTES_APPLE || pname == GL_PACK_ROW_BYTES_APPLE) {
        if (pname == GL_UNPACK_ROW_BYTES_APPLE && param >= 0) {
            lock(); g_state[slot_for(gc, 1)].row_bytes = param; unlock();
        }
        return;
    }
    if (pname == GL_UNPACK_CLIENT_STORAGE_APPLE)
        return;

    if (pname == GL_UNPACK_ALIGNMENT && (param == 1 || param == 2 || param == 4 || param == 8)) {
        lock(); g_state[slot_for(gc, 1)].align = param; unlock();
    }
    orig(gc, pname, param);
}

#define PS(n) static void ps##n(void *gc, uint32_t p, int32_t v) { ps_common(g_ps[n], gc, p, v); }
PS(0) PS(1)

static int is_1555(uint32_t f, uint32_t ty) {
    return (ty == 0x8366 && (f == 0x80E1 || f == 0x1908 || f == 0x1907)) || (ty == 0x8034 && f == 0x80E1);
}

static void *expand_1555_rev_to_bgra8(void *gc, int32_t w, int32_t h, int32_t ifmt, const void *pixels) {
    if (!pixels || w <= 0 || h <= 0) return NULL;
    if ((size_t)w > (16u << 20) / (size_t)h) return NULL;
    int32_t rb, align;
    get_state(gc, &rb, &align);
    size_t packed = (size_t)w * 2u;
    size_t src_rb = (rb > 0 && (size_t)rb >= packed)
                        ? (size_t)rb
                        : ((packed + (size_t)align - 1u) & ~((size_t)align - 1u));
    uint8_t *dst = malloc((size_t)w * (size_t)h * 4u);
    if (!dst) return NULL;
    const uint8_t *src = (const uint8_t *)pixels;

    int opaque = (ifmt == 0x1907 );
    if (!opaque) {
        int any_a = 0;
        for (int32_t y = 0; y < h && !any_a; y++) {
            const uint16_t *row = (const uint16_t *)(src + (size_t)y * src_rb);
            for (int32_t x = 0; x < w; x++) {
                if (row[x] & 0x8000u) { any_a = 1; break; }
            }
        }
        if (!any_a) opaque = 1;
    }
    for (int32_t y = 0; y < h; y++) {
        const uint16_t *srow = (const uint16_t *)(src + (size_t)y * src_rb);
        uint8_t *drow = dst + (size_t)y * (size_t)w * 4u;
        for (int32_t x = 0; x < w; x++) {
            uint16_t p = srow[x];
            uint32_t r5 = (p >> 10) & 31u;
            uint32_t g5 = (p >>  5) & 31u;
            uint32_t b5 =  p        & 31u;
            drow[x * 4 + 0] = (uint8_t)((b5 << 3) | (b5 >> 2));
            drow[x * 4 + 1] = (uint8_t)((g5 << 3) | (g5 >> 2));
            drow[x * 4 + 2] = (uint8_t)((r5 << 3) | (r5 >> 2));
            drow[x * 4 + 3] = opaque ? 0xFFu : ((p & 0x8000u) ? 0xFFu : 0x00u);
        }
    }
    return dst;
}

#define TI(n) static void ti##n(void *gc, uint32_t t, int32_t l, int32_t ifmt, int32_t w, int32_t h, \
        uint32_t border, uint32_t f, uint32_t ty, const void *px) { \
    uint64_t t0 = skeuse_prof_now(); \
    void *c = NULL; \
    if (ty != 0x1401) glrb_log("texImage ifmt=%#x f=%#x type=%#x wh=%#x", ifmt, f, ty, (unsigned)w << 16 | (unsigned)h); \
    if (is_1555(f, ty)) { \
        c = expand_1555_rev_to_bgra8(gc, w, h, ifmt, px); \
        if (c || !px) { ifmt = 0x1908; f = 0x80E1; ty = 0x1401; } \
    } else { \
        c = repack(gc, w, h, f, ty, px); \
    } \
    ((void (*)(void *, uint32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t, const void *))g_ti[n]) \
        (gc, t, l, ifmt, w, h, border, f, ty, c ? c : px); \
    free(c); skeuse_prof_add(1, t0, (uint64_t)w * (uint64_t)h); }
#define TS(n) static void ts##n(void *gc, uint32_t t, int32_t l, int32_t x, int32_t y, int32_t w, int32_t h, \
        uint32_t f, uint32_t ty, const void *px) { \
    uint64_t t0 = skeuse_prof_now(); \
    void *c = NULL; \
    if (ty != 0x1401) glrb_log("texSub f=%#x type=%#x wh=%#x %u", f, ty, (unsigned)w << 16 | (unsigned)h, 0); \
    if (is_1555(f, ty)) { \
        c = expand_1555_rev_to_bgra8(gc, w, h, 0x1908, px); \
        if (c || !px) { f = 0x80E1; ty = 0x1401; } \
    } else { \
        c = repack(gc, w, h, f, ty, px); \
    } \
    g_ts[n](gc, t, l, x, y, w, h, f, ty, c ? c : px); \
    free(c); skeuse_prof_add(2, t0, (uint64_t)w * (uint64_t)h); }
TI(0) TI(1) TI(2) TI(3)
TS(0) TS(1) TS(2) TS(3)

static const struct { uint32_t slot_va, fn; void **saved; void *wrapper; } k_sites[] = {
    { 0x2d02c9d0, 0x2cf7abf5, (void **)&g_ps[0], (void *)ps0 },
    { 0x2d02c9cc, 0x2cf5988d, (void **)&g_ps[1], (void *)ps1 },
    { 0x2d02c028, 0x2cf5a3a7, (void **)&g_ti[0], (void *)ti0 },
    { 0x2d02ced0, 0x2cf84d57, (void **)&g_ti[1], (void *)ti1 },
    { 0x2d02ced4, 0x2cf84e53, (void **)&g_ti[2], (void *)ti2 },
    { 0x2d02c02c, 0x2cf84d8d, (void **)&g_ti[3], (void *)ti3 },
    { 0x2d02ced8, 0x2cf8598f, (void **)&g_ts[0], (void *)ts0 },
    { 0x2d02cedc, 0x2cf85b55, (void **)&g_ts[1], (void *)ts1 },
    { 0x2d02c030, 0x2cf5ae4b, (void **)&g_ts[2], (void *)ts2 },
    { 0x2d02c034, 0x2cf859c5, (void **)&g_ts[3], (void *)ts3 },
};
#define GLENGIN1_TEXT_VA 0x2cf48000u

static const uint8_t k_glengin1_uuid[16] = { 0xCC, 0x71, 0x24, 0x95, 0xC7, 0xF5, 0x31, 0x53,
                                             0xB8, 0x34, 0x60, 0xF6, 0x8E, 0xE6, 0x99, 0xCB };

static const uint8_t *image_uuid(const struct mach_header *mh) {
    const uint32_t *h = (const uint32_t *)mh;
    if (h[0] != 0xfeedfaceu) return NULL;
    const uint8_t *lc = (const uint8_t *)mh + 28, *end = lc + h[5];
    for (uint32_t i = 0; i < h[4] && lc + 8 <= end; i++) {
        uint32_t cmd = ((const uint32_t *)lc)[0], size = ((const uint32_t *)lc)[1];
        if (size < 8 || lc + size > end) return NULL;
        if (cmd == 0x1b && size >= 24) return lc + 8;
        lc += size;
    }
    return NULL;
}

static void on_add_image(const struct mach_header *mh, intptr_t slide) {
    static volatile uint32_t done;
    if (done) return;
    const uint8_t *uuid = image_uuid(mh);
    if (!uuid || memcmp(uuid, k_glengin1_uuid, 16) != 0) {

        for (uint32_t i = 0, n = _dyld_image_count(); i < n; i++)
            if (_dyld_get_image_header(i) == mh) {
                const char *name = _dyld_get_image_name(i);
                if (name && strstr(name, "/GLEngin1.bundle/GLEngin1"))
                    syslog(LOG_ERR, "skeuse_gl_rowbytes: %s has a different UUID; not patching", name);
                break;
            }
        return;
    }
    if ((uintptr_t)mh != GLENGIN1_TEXT_VA + (uintptr_t)slide) {
        syslog(LOG_ERR, "skeuse_gl_rowbytes: GLEngin1 header %p != expected (slide %#lx); not patching",
               (void *)mh, (unsigned long)slide);
        return;
    }
    const size_t n = sizeof k_sites / sizeof k_sites[0];
    for (size_t i = 0; i < n; i++) {
        uint32_t cur = *(volatile uint32_t *)(k_sites[i].slot_va + slide);
        if (cur != k_sites[i].fn + (uint32_t)slide) {
            syslog(LOG_ERR, "skeuse_gl_rowbytes: slot %#x holds %#x, expected %#x; GLEngin1 build differs, not patching",
                   k_sites[i].slot_va, cur - (uint32_t)slide, k_sites[i].fn);
            return;
        }
    }
    for (size_t i = 0; i < n; i++) {
        volatile uint32_t *slot = (volatile uint32_t *)(k_sites[i].slot_va + slide);
        *k_sites[i].saved = (void *)(uintptr_t)*slot;
        *slot = (uint32_t)(uintptr_t)k_sites[i].wrapper;
    }
    done = 1;
    syslog(LOG_NOTICE, "skeuse_gl_rowbytes: GL_APPLE_row_bytes enabled in GLEngin1 (%u slots)", (unsigned)n);
    glrb_log("INSTALLED %u slots slide=%#x", (unsigned)n, (unsigned)slide, 0, 0);
}

__attribute__((constructor))
static void skeuse_gl_rowbytes_init(void) {
    _dyld_register_func_for_add_image(on_add_image);
}
