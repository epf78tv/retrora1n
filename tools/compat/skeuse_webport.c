// SPDX-License-Identifier: GPL-2.0-or-later
// Web Port (me.lululab.wk, tweak WK26): a 32-bit WebKit 7624 for Safari that expects 4 KB pages; this kernel has 16 KB pages.
// In browser processes: report 16 KB pages and shrink madvise/munmap to whole pages, or bmalloc wipes live memory.
// WK26 asks for every UIKit app, but is only loaded where this is active. If its engine does not load, or Safari crashes
// three times in a row, Safari uses the iOS 6 WebKit. Off switch: "WK26" in /private/var/tmp/skeuse_tweaks_skip.
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define PG 0x3fffu
extern const char *getprogname(void);
extern int madvise(void *, size_t, int);
extern int munmap(void *, size_t);
extern int skeuse_tweak_skipped(const char *name);
extern int skeuse_tweaks_strikes(void);
extern int skeuse_enh_disabled(const char *key, const char *tmp_off);

static int g_active;    /* the wrappers below read it from the first malloc on, long before anything can be looked up */
static char g_why[256];

/* First called from this library's constructors, before any tweak is loaded. */
int skeuse_webport_active(void) {
    static int done;
    if (done) return g_active;
    done = 1;
    const char *p = getprogname();
    if (!p || (strcmp(p, "MobileSafari") && strcmp(p, "Web") && strcmp(p, "WebSheet") && strcmp(p, "WebViewService"))) return 0;
    if (access("/Library/MobileSubstrate/DynamicLibraries/WK26.dylib", F_OK) != 0) return 0;
    if (skeuse_tweak_skipped("WK26") || skeuse_enh_disabled("tweaks", "/private/var/tmp/skeuse_no_tweaks")) return 0;
    if (skeuse_tweaks_strikes() >= 3) return 0;
    /* If its engine cannot be mapped, WK26 silently stays on the stock WebKit. Try the smallest library without dependencies. */
    if (!dlopen("/var/wkd/libicu-wk26.dylib", RTLD_LAZY | RTLD_LOCAL)) {
        snprintf(g_why, sizeof g_why, "%s", dlerror());
        return 0;
    }
    return g_active = 1;
}

/* NULL, or why skeuse_tweaks.c must not load this tweak here ("" = as intended, nothing to log). */
const char *skeuse_webport_blocked(const char *tweak) {
    return strcmp(tweak, "WK26") || skeuse_webport_active() ? NULL : g_why;
}

static long wp_sysconf(int name) { return name == 29 /* _SC_PAGESIZE */ && g_active ? 16384 : sysconf(name); }

static int wp_madvise(void *addr, size_t len, int advice) {
    if ((advice == 4 || advice == 5 || advice == 7) && g_active) {      /* DONTNEED, FREE, FREE_REUSABLE */
        uintptr_t s = ((uintptr_t)addr + PG) & ~(uintptr_t)PG, e = ((uintptr_t)addr + len) & ~(uintptr_t)PG;
        return e <= s ? 0 : madvise((void *)s, e - s, advice);
    }
    return madvise(addr, len, advice);
}

static int wp_munmap(void *addr, size_t len) {
    if ((((uintptr_t)addr | len) & PG) && g_active) {
        uintptr_t s = ((uintptr_t)addr + PG) & ~(uintptr_t)PG, e = ((uintptr_t)addr + len) & ~(uintptr_t)PG;
        return e <= s ? 0 : munmap((void *)s, e - s);
    }
    return munmap(addr, len);
}

#ifdef __APPLE__
#define INTERPOSE(rep, orig) __attribute__((used)) static const struct { const void *r, *o; } _ip_##rep \
    __attribute__((section("__DATA,__interpose"))) = { (const void *)rep, (const void *)orig }
INTERPOSE(wp_sysconf, sysconf);
INTERPOSE(wp_madvise, madvise);
INTERPOSE(wp_munmap, munmap);
#endif
