#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <dlfcn.h>
#include <unistd.h>
#include <syslog.h>
#include <pthread.h>
#include <mach-o/dyld.h>
#include <CoreFoundation/CoreFoundation.h>

typedef void *id;
typedef void *SEL;
typedef void *Class;
typedef signed char BOOL_;

static struct {
    Class (*getClass)(const char *);
    SEL (*sel)(const char *);
    Class (*allocPair)(Class, const char *, size_t);
    void (*regPair)(Class);
    BOOL_ (*addMethod)(Class, SEL, void *, const char *);
    Class (*metaClass)(const char *);
    void *msg;
    void *(*poolPush)(void);
    void (*poolPop)(void *);
    void (*asyncF)(void *, void *, void (*)(void *));
    void *(*globalQ)(long, unsigned long);
    int (*vsnp)(char *, size_t, const char *, va_list);
    double (*strtod_)(const char *, char **);
    long (*strtol_)(const char *, char **, int);
} R;

static struct {
    CFStringRef (*StrCreate)(CFAllocatorRef, const char *, CFStringEncoding);
    Boolean (*StrGetC)(CFStringRef, char *, CFIndex, CFStringEncoding);
    CFTypeID (*StrType)(void), (*NumType)(void), (*DictType)(void), (*ArrType)(void), (*DataType)(void);
    const void *(*DictGet)(CFDictionaryRef, const void *);
    CFIndex (*ArrCount)(CFArrayRef);
    const void *(*ArrGet)(CFArrayRef, CFIndex);
    Boolean (*NumGet)(CFNumberRef, CFNumberType, void *);
    CFURLRef (*URLCreate)(CFAllocatorRef, CFStringRef, CFURLRef);
    CFStringRef (*URLHost)(CFURLRef);
    CFStringRef (*URLPath)(CFURLRef);
    CFStringRef (*URLQuery)(CFURLRef, CFStringRef);
    CFStringRef (*Unescape)(CFAllocatorRef, CFStringRef, CFStringRef, CFStringEncoding);
    CFStringRef (*Escape)(CFAllocatorRef, CFStringRef, CFStringRef, CFStringRef, CFStringEncoding);
    CFDataRef (*DataCreate)(CFAllocatorRef, const UInt8 *, CFIndex);
    CFIndex (*DataLen)(CFDataRef);
    const UInt8 *(*DataPtr)(CFDataRef);
    CFMutableDictionaryRef (*MDictCreate)(CFAllocatorRef, CFIndex, const CFDictionaryKeyCallBacks *, const CFDictionaryValueCallBacks *);
    CFMutableDictionaryRef (*MDictCopy)(CFAllocatorRef, CFIndex, CFDictionaryRef);
    void (*DictSet)(CFMutableDictionaryRef, const void *, const void *);
    CFNumberRef (*NumCreate)(CFAllocatorRef, CFNumberType, const void *);
    CFComparisonResult (*StrCmp)(CFStringRef, CFStringRef, CFStringCompareFlags);
    const CFDictionaryKeyCallBacks *DKeyCB;
    const CFDictionaryValueCallBacks *DValCB;
} C;

#define SELN(s) R.sel(s)
#define MSG0(r, o, s) ((r (*)(id, SEL))R.msg)((o), SELN(s))
#define MSG1(r, o, s, t1, a1) ((r (*)(id, SEL, t1))R.msg)((o), SELN(s), (a1))
#define MSG2(r, o, s, t1, a1, t2, a2) ((r (*)(id, SEL, t1, t2))R.msg)((o), SELN(s), (a1), (a2))
#define MSG3(r, o, s, t1, a1, t2, a2, t3, a3) ((r (*)(id, SEL, t1, t2, t3))R.msg)((o), SELN(s), (a1), (a2), (a3))
#define MSG4(r, o, s, t1, a1, t2, a2, t3, a3, t4, a4) \
    ((r (*)(id, SEL, t1, t2, t3, t4))R.msg)((o), SELN(s), (a1), (a2), (a3), (a4))

static CFStringRef NS_EMPTY, NS_HTTP11, NS_ESC, NS_CT, NS_XML, NS_ERRDOM, NS_UA, NS_UAVAL;
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;

typedef struct { char *p; size_t n, cap; int bad; } buf_t;

static void bput(buf_t *b, const char *fmt, ...) {
    if (b->bad) return;
    for (;;) {
        va_list ap;
        va_start(ap, fmt);
        int k = R.vsnp(b->p ? b->p + b->n : NULL, b->p ? b->cap - b->n : 0, fmt, ap);
        va_end(ap);
        if (k < 0) { b->bad = 1; return; }
        if (b->p && b->n + (size_t)k < b->cap) { b->n += (size_t)k; return; }
        size_t nc = (b->cap ? b->cap * 2 : 4096) + (size_t)k;
        char *np = malloc(nc);
        if (!np) { b->bad = 1; return; }
        if (b->p) { memcpy(np, b->p, b->n); free(b->p); }
        b->p = np; b->cap = nc;
    }
}

__attribute__((unused)) static void bput_xml(buf_t *b, const char *s) {
    for (; s && *s; s++) {
        switch (*s) {
        case '&': bput(b, "&amp;"); break;
        case '<': bput(b, "&lt;"); break;
        case '>': bput(b, "&gt;"); break;
        case '"': bput(b, "&quot;"); break;
        case '\'': bput(b, "&apos;"); break;
        default: bput(b, "%c", *s);
        }
    }
}

__attribute__((unused)) static const void *jget(const void *d, const char *key) {
    if (!d || CFGetTypeID(d) != C.DictType()) return NULL;
    CFStringRef k = C.StrCreate(NULL, key, kCFStringEncodingUTF8);
    if (!k) return NULL;
    const void *v = C.DictGet(d, k);
    CFRelease(k);
    return v;
}
__attribute__((unused)) static const void *jidx(const void *a, CFIndex i) {
    if (!a || CFGetTypeID(a) != C.ArrType() || i < 0 || i >= C.ArrCount(a)) return NULL;
    return C.ArrGet(a, i);
}
__attribute__((unused)) static CFIndex jcount(const void *a) { return a && CFGetTypeID(a) == C.ArrType() ? C.ArrCount(a) : 0; }
__attribute__((unused)) static int jnum(const void *n, double *out) {
    if (!n || CFGetTypeID(n) != C.NumType()) return 0;
    return C.NumGet(n, kCFNumberDoubleType, out);
}
__attribute__((unused)) static int jstr(const void *s, char *out, size_t cap) {
    out[0] = 0;
    if (!s || CFGetTypeID(s) != C.StrType()) return 0;
    return C.StrGetC(s, out, (CFIndex)cap, kCFStringEncodingUTF8);
}

static int np_tlsd_beacon(const char *url, long *st, long *er, CFDataRef *od);
static void np_trace(const char *tag, const char *arg) {
    static const char *const paths[] = { "/private/var/tmp/skeuse_np.log", "/tmp/skeuse_np.log",
        "/private/var/mobile/Library/Caches/com.victorlobe.veteris/skeuse_np.log",
        "/private/var/mobile/Applications/D09A179B-3967-4A45-9CBA-14E21F6402D9/tmp/skeuse_np.log", NULL };
    int (*op)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
    long (*wr)(int, const void *, unsigned long) = (long (*)(int, const void *, unsigned long))dlsym(RTLD_DEFAULT, "write");
    const char *(*gp)(void) = (const char *(*)(void))dlsym(RTLD_DEFAULT, "getprogname");
    if (!op || !wr) return;
    char line[420]; unsigned n = 0;
    const char *parts[4] = { gp ? gp() : "?", " ", tag, arg };
    for (int i = 0; i < 4; i++) for (const char *q = parts[i]; q && *q && n < sizeof line - 2; q++) line[n++] = *q;
    line[n++] = '\n';
    line[n] = 0;
    for (int i = 0; paths[i]; i++) { int fd = op(paths[i], 0x0209 , 0666);
        if (fd >= 0) { wr(fd, line, n); close(fd); return; } }
    char *(*ge)(const char *) = (char *(*)(const char *))dlsym(RTLD_DEFAULT, "getenv");
    const char *td = ge ? ge("TMPDIR") : NULL;
    if (td && *td) {
        char tp[256];
        snprintf(tp, sizeof tp, "%.220s/skeuse_np.log", td);
        int fd = op(tp, 0x0209, 0666);
        if (fd >= 0) { wr(fd, line, n); close(fd); return; }
    }

    if (gp && strcmp(gp(), "Weather") == 0) {
        char url[200], lab[100]; unsigned k = 0;
        for (const char *q = line; *q && *q != '\n' && k < sizeof lab - 1; q++) lab[k++] = ((*q >= 'a' && *q <= 'z') || (*q >= '0' && *q <= '9')) ? *q : ((*q >= 'A' && *q <= 'Z') ? *q + 32 : '-');
        lab[k] = 0;
        snprintf(url, sizeof url, "https://%.60s.skeuse-trace.invalid/", lab);
        long st, er; CFDataRef od = NULL;
        np_tlsd_beacon(url, &st, &er, &od);
        if (od) CFRelease(od);
    }
}

static int tlsd_get(const char *url, const char *ua, long *status, long *err, CFDataRef *out) {
    int (*sk)(int, int, int) = (int (*)(int, int, int))dlsym(RTLD_DEFAULT, "socket");
    int (*cn)(int, const void *, unsigned) = (int (*)(int, const void *, unsigned))dlsym(RTLD_DEFAULT, "connect");
    long (*rd)(int, void *, unsigned long) = (long (*)(int, void *, unsigned long))dlsym(RTLD_DEFAULT, "read");
    long (*wr)(int, const void *, unsigned long) = (long (*)(int, const void *, unsigned long))dlsym(RTLD_DEFAULT, "write");
    int (*so)(int, int, int, const void *, unsigned) = (int (*)(int, int, int, const void *, unsigned))dlsym(RTLD_DEFAULT, "setsockopt");
    *status = -1; *err = 0; *out = NULL;
    if (!sk || !cn || !rd || !wr || !so) return 0;
    int fd = sk(1 , 1 , 0);
    if (fd < 0) return 0;
    struct { uint8_t len, fam; char path[104]; } sa;
    memset(&sa, 0, sizeof sa); sa.len = sizeof sa; sa.fam = 1;
    memcpy(sa.path, "/private/var/tmp/skeuse_tlsd.sock", 34);
    struct { long s, u; } tv = { strcmp(ua, "skeuse-trace") == 0 ? 2 : 35, 0 };
    so(fd, 0xffff, 0x1006 , &tv, 8); so(fd, 0xffff, 0x1005 , &tv, 8);
    int one = 1; so(fd, 0xffff, 0x1022 , &one, 4);
    if (cn(fd, &sa, sizeof sa) != 0) {
        close(fd);
        fd = sk(2 , 1, 0);
        if (fd < 0) return 0;
        struct { uint8_t len, fam; uint16_t port; uint32_t addr; char z[8]; } ia;
        memset(&ia, 0, sizeof ia); ia.len = sizeof ia; ia.fam = 2; ia.port = (uint16_t)((19480 >> 8) | ((19480 & 255) << 8)); ia.addr = 0x0100007fu;
        so(fd, 0xffff, 0x1006, &tv, 8); so(fd, 0xffff, 0x1005, &tv, 8); so(fd, 0xffff, 0x1022, &one, 4);
        if (cn(fd, &ia, sizeof ia) != 0) { close(fd); return 0; }
    }
    uint32_t ul = (uint32_t)strlen(url), al = (uint32_t)strlen(ua), h[4] = { 0x51534c54u, ul, al, 20000 };
    char *buf = malloc(16 + ul + al);
    if (!buf) { close(fd); return 1; }
    memcpy(buf, h, 16); memcpy(buf + 16, url, ul); memcpy(buf + 16 + ul, ua, al);
    long done = 0, total = 16 + ul + al;
    while (done < total) { long r = wr(fd, buf + done, total - done); if (r <= 0) break; done += r; }
    free(buf);
    uint32_t rh[4]; long got = 0;
    if (done == total) while (got < 16) { long r = rd(fd, (char *)rh + got, 16 - got); if (r <= 0) break; got += r; }
    if (got == 16 && rh[0] == 0x52534c54u) {
        *status = (int32_t)rh[1]; *err = (int32_t)rh[2];
        if (rh[3] && rh[3] <= (4u << 20)) {
            char *b = malloc(rh[3]); long g = 0;
            while (b && g < (long)rh[3]) { long r = rd(fd, b + g, rh[3] - g); if (r <= 0) break; g += r; }
            if (b && g == (long)rh[3]) *out = C.DataCreate(NULL, (const uint8_t *)b, (CFIndex)g);
            free(b);
        }
    }
    close(fd);
    return 1;
}
static int np_tlsd_beacon(const char *url, long *st, long *er, CFDataRef *od) { return tlsd_get(url, "skeuse-trace", st, er, od); }

__attribute__((unused)) static CFTypeRef fetch_json(const char *url, int browser_ua) {
    { long st, er; CFDataRef d;
      if (tlsd_get(url, browser_ua ? "Mozilla/5.0 (iPhone; CPU iPhone OS 6_1_4 like Mac OS X)" : "", &st, &er, &d)) {
          if (st == 200 && d) {
              id o = MSG3(id, R.getClass("NSJSONSerialization"), "JSONObjectWithData:options:error:", id, (id)d,
                          unsigned long, 0, id *, NULL);
              CFRelease(d);
              return o ? (CFTypeRef)MSG0(id, o, "retain") : NULL;
          }
          if (d) CFRelease(d);
          { char eb[40]; int n = 0; long v = st < 0 ? -st : st; char t[16]; int k = 0;
            eb[n++]='t'; eb[n++]='l'; eb[n++]='s'; eb[n++]='d'; eb[n++]=' '; eb[n++]='h'; eb[n++]='=';
            if (st < 0) eb[n++]='-'; do { t[k++] = '0' + v % 10; v /= 10; } while (v); while (k) eb[n++] = t[--k];
            eb[n++]=' '; eb[n++]='e'; eb[n++]='='; v = er < 0 ? -er : er; if (er < 0) eb[n++]='-';
            do { t[k++] = '0' + v % 10; v /= 10; } while (v); while (k) eb[n++] = t[--k]; eb[n++]=' '; eb[n]=0;
            np_trace(eb, url); }
          return NULL;
      } }
    CFStringRef us = C.StrCreate(NULL, url, kCFStringEncodingUTF8);
    CFURLRef u = us ? C.URLCreate(NULL, us, NULL) : NULL;
    if (us) CFRelease(us);
    if (!u) return NULL;
    id req = ((id (*)(id, SEL, id, unsigned long, double))R.msg)(R.getClass("NSMutableURLRequest"),
                 SELN("requestWithURL:cachePolicy:timeoutInterval:"), (id)u, 1 , 20.0);
    CFRelease(u);
    if (req && browser_ua) MSG2(void, req, "setValue:forHTTPHeaderField:", id, (id)NS_UAVAL, id, (id)NS_UA);
    id resp = NULL, err = NULL;
    id data = req ? MSG3(id, R.getClass("NSURLConnection"), "sendSynchronousRequest:returningResponse:error:",
                         id, req, id *, &resp, id *, &err) : NULL;
    if (!data || !resp || !MSG1(BOOL_, resp, "respondsToSelector:", SEL, SELN("statusCode")) ||
        MSG0(long, resp, "statusCode") != 200) {
        syslog(LOG_NOTICE, NP_NAME ": fetch failed (%s)", url); { char eb[48]; long ec = err ? MSG0(long, err, "code") : 0, st = (resp && MSG1(BOOL_, resp, "respondsToSelector:", SEL, SELN("statusCode"))) ? MSG0(long, resp, "statusCode") : 0;
            int n = 0; eb[n++]='e'; eb[n++]='='; { long v = ec < 0 ? -ec : ec; char t[16]; int k = 0; do { t[k++] = '0' + v % 10; v /= 10; } while (v); if (ec < 0) eb[n++]='-'; while (k) eb[n++] = t[--k]; }
            eb[n++]=' '; eb[n++]='h'; eb[n++]='='; { long v = st; char t[16]; int k = 0; do { t[k++] = '0' + v % 10; v /= 10; } while (v); while (k) eb[n++] = t[--k]; }
            eb[n++]=' '; eb[n]=0; np_trace(eb, url); }
        return NULL;
    }
    id obj = MSG3(id, R.getClass("NSJSONSerialization"), "JSONObjectWithData:options:error:", id, data,
                  unsigned long, 0, id *, NULL);
    return obj ? (CFTypeRef)MSG0(id, obj, "retain") : NULL;
}

__attribute__((unused)) static void url_escape(const char *in, char *out, size_t cap) {
    out[0] = 0;
    CFStringRef s = C.StrCreate(NULL, in, kCFStringEncodingUTF8);
    CFStringRef e = s ? C.Escape(NULL, s, NULL, NS_ESC, kCFStringEncodingUTF8) : NULL;
    if (e) { C.StrGetC(e, out, (CFIndex)cap, kCFStringEncodingUTF8); CFRelease(e); }
    if (s) CFRelease(s);
}

__attribute__((unused)) static int np_url_is(id request, CFStringRef host, CFStringRef path) {
    id url = request ? MSG0(id, request, "URL") : NULL;
    if (!url) return 0;
    CFStringRef h = C.URLHost(url), p = h ? C.URLPath(url) : NULL;
    int ok = h && p && C.StrCmp(h, host, kCFCompareCaseInsensitive) == kCFCompareEqualTo &&
             C.StrCmp(p, path, 0) == kCFCompareEqualTo;
    if (h) CFRelease(h);
    if (p) CFRelease(p);
    return ok;
}

__attribute__((unused)) static char *np_query_param(id request, const char *name) {
    id url = request ? MSG0(id, request, "URL") : NULL;
    CFStringRef raw = url ? C.URLQuery(url, NULL) : NULL;
    char *out = NULL;
    size_t nl = strlen(name);
    if (raw) {
        char tmp[8192];
        if (C.StrGetC(raw, tmp, sizeof tmp, kCFStringEncodingUTF8)) {
            const char *s = tmp;
            while (s && *s && !(strncmp(s, name, nl) == 0 && s[nl] == '=')) { s = strstr(s, "&"); if (s) s++; }
            if (s && *s) {
                char *v = strdup(s + nl + 1), *amp = v ? strstr(v, "&") : NULL;
                if (amp) *amp = 0;
                for (char *c = v; c && *c; c++) if (*c == '+') *c = ' ';
                CFStringRef e = v ? C.StrCreate(NULL, v, kCFStringEncodingUTF8) : NULL;
                CFStringRef d = e ? C.Unescape(NULL, e, NS_EMPTY, kCFStringEncodingUTF8) : NULL;
                if (d) {
                    out = malloc(8192);
                    if (out && !C.StrGetC(d, out, 8192, kCFStringEncodingUTF8)) { free(out); out = NULL; }
                    CFRelease(d);
                }
                if (e) CFRelease(e);
                free(v);
            }
        }
        CFRelease(raw);
    }
    return out;
}

__attribute__((unused)) static char *np_body(id request, size_t max) {
    id d = request ? MSG0(id, request, "HTTPBody") : NULL;
    if (!d || CFGetTypeID(d) != C.DataType()) return NULL;
    CFIndex n = C.DataLen(d);
    if (n <= 0 || (size_t)n > max) return NULL;
    char *s = malloc((size_t)n + 1);
    if (!s) return NULL;
    memcpy(s, C.DataPtr(d), (size_t)n);
    s[n] = 0;
    return s;
}

static int np_match(id request);
static char *np_extract(id request);
static int np_answer(const char *in, buf_t *out);

static BOOL_ p_canInit(id cls, SEL _cmd, id request) { (void)cls; (void)_cmd; int m = np_match(request); if (m) np_trace("matched-request ", NP_NAME); return (BOOL_)m; }
static id p_canonical(id cls, SEL _cmd, id request) { (void)cls; (void)_cmd; return request; }

static void *g_pending[64];
static int pending_add(void *p) {
    for (unsigned i = 0; i < 64; i++) if (!g_pending[i]) { g_pending[i] = p; return 1; }
    return 0;
}
static int pending_has(void *p) {
    for (unsigned i = 0; i < 64; i++) if (g_pending[i] == p) return 1;
    return 0;
}
static int pending_take(void *p) {
    for (unsigned i = 0; i < 64; i++) if (g_pending[i] == p) { g_pending[i] = NULL; return 1; }
    return 0;
}

typedef struct { id proto; id thread; char *in; } job_t;

static int np_live(id self) {
    pthread_mutex_lock(&g_mtx);
    int live = pending_has(self);
    pthread_mutex_unlock(&g_mtx);
    return live;
}

static void p_deliver(id self, SEL _cmd, id data) {
    (void)_cmd;
    if (np_live(self)) {
        id client = MSG0(id, self, "client");
        id url = MSG0(id, MSG0(id, self, "request"), "URL");
        if (data) {
            const void *keys[1] = { NS_CT }, *vals[1] = { NS_XML };
            CFDictionaryRef hdr = CFDictionaryCreate(NULL, keys, vals, 1, C.DKeyCB, C.DValCB);
            id resp = MSG0(id, R.getClass("NSHTTPURLResponse"), "alloc");
            resp = MSG4(id, resp, "initWithURL:statusCode:HTTPVersion:headerFields:", id, url, long, 200, id,
                        (id)NS_HTTP11, id, (id)hdr);
            if (hdr) CFRelease(hdr);
            MSG3(void, client, "URLProtocol:didReceiveResponse:cacheStoragePolicy:", id, self, id, resp,
                 unsigned long, 2 );
            if (np_live(self)) MSG2(void, client, "URLProtocol:didLoadData:", id, self, id, data);
            if (np_live(self)) MSG1(void, client, "URLProtocolDidFinishLoading:", id, self);
            if (resp) MSG0(void, resp, "release");
        } else {
            id err = ((id (*)(id, SEL, CFStringRef, long, id))R.msg)(R.getClass("NSError"),
                         SELN("errorWithDomain:code:userInfo:"), NS_ERRDOM, -1004 , NULL);
            MSG2(void, client, "URLProtocol:didFailWithError:", id, self, id, err);
        }
        pthread_mutex_lock(&g_mtx);
        pending_take(self);
        pthread_mutex_unlock(&g_mtx);
    }
    MSG0(void, self, "release");
}

static void job_run(void *ctx) {
    job_t *j = ctx;
    void *pool = R.poolPush();
    buf_t out = { 0 };
    id data = NULL;
    if (np_answer(j->in, &out) && out.p && !out.bad)
        data = (id)C.DataCreate(NULL, (const UInt8 *)out.p, (CFIndex)out.n);
    free(out.p);
    MSG4(void, j->proto, "performSelector:onThread:withObject:waitUntilDone:", SEL, SELN("skeuseDeliver:"), id,
         j->thread, id, data, BOOL_, 0);
    if (data) CFRelease(data);
    MSG0(void, j->thread, "release");
    free(j->in);
    free(j);
    R.poolPop(pool);
}

static void p_start(id self, SEL _cmd) {
    (void)_cmd;
    char *in = np_extract(MSG0(id, self, "request"));
    job_t *j = in ? calloc(1, sizeof *j) : NULL;
    pthread_mutex_lock(&g_mtx);
    int added = pending_add(self);
    pthread_mutex_unlock(&g_mtx);
    if (!j || !added) {
        free(in);
        free(j);
        if (!added) {
            pthread_mutex_lock(&g_mtx);
            added = pending_add(self);
            pthread_mutex_unlock(&g_mtx);
            if (!added) return;
        }
        MSG0(id, self, "retain");
        p_deliver(self, NULL, NULL);
        return;
    }
    j->proto = MSG0(id, self, "retain");
    j->thread = MSG0(id, MSG0(id, R.getClass("NSThread"), "currentThread"), "retain");
    j->in = in;
    R.asyncF(R.globalQ(0, 0), j, job_run);
}

static void p_stop(id self, SEL _cmd) {
    (void)_cmd;
    pthread_mutex_lock(&g_mtx);
    pending_take(self);
    pthread_mutex_unlock(&g_mtx);
}

static int g_np_done;

static void np_try_install(void) {
    if (g_np_done || !R.getClass("NSURLProtocol") || !R.getClass("NSJSONSerialization")) return;
    g_np_done = 1;
    Class base = R.getClass("NSURLProtocol");
    Class c = R.allocPair(base, NP_CLASS, 0);
    if (!c) return;
    R.addMethod(c, SELN("startLoading"), (void *)p_start, "v@:");
    R.addMethod(c, SELN("stopLoading"), (void *)p_stop, "v@:");
    R.addMethod(c, SELN("skeuseDeliver:"), (void *)p_deliver, "v@:@");
    R.regPair(c);
    Class meta = R.metaClass(NP_CLASS);
    if (!meta) return;
    R.addMethod(meta, SELN("canInitWithRequest:"), (void *)p_canInit, "c@:@");
    R.addMethod(meta, SELN("canonicalRequestForRequest:"), (void *)p_canonical, "@@:@");
    MSG1(BOOL_, base, "registerClass:", Class, c);
    syslog(LOG_NOTICE, NP_NAME ": " NP_CLASS " registered"); np_trace("registered ", NP_CLASS);
}

static void np_on_add_image(const struct mach_header *mh, intptr_t slide) {
    (void)mh; (void)slide;
    if (!g_np_done) np_try_install();
}

static int np_setup(const char *const *procs, const char *off_path) {
    const char *(*getprogname_)(void) = (const char *(*)(void))dlsym(RTLD_DEFAULT, "getprogname");
    const char *me = getprogname_ ? getprogname_() : NULL;
    int want = 0;
    for (; me && *procs; procs++) if (!strcmp(me, *procs)) want = 1;
    if (!want) return 0;
    np_trace("np_setup-proc-match ", NP_NAME);
    int (*open_)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
    if (!open_) return 0;
    extern int skeuse_enh_disabled(const char *key, const char *tmp_off);
    const char *enh_key = !strncmp(NP_NAME, "skeuse_", 7) ? &NP_NAME[7] : NP_NAME;
    if (skeuse_enh_disabled(enh_key, off_path)) return 0;

    static const struct { void **p; const char *n; } sym[] = {
        { (void **)&R.getClass, "objc_getClass" }, { (void **)&R.sel, "sel_registerName" },
        { (void **)&R.allocPair, "objc_allocateClassPair" }, { (void **)&R.regPair, "objc_registerClassPair" },
        { (void **)&R.addMethod, "class_addMethod" }, { (void **)&R.metaClass, "objc_getMetaClass" },
        { (void **)&R.msg, "objc_msgSend" }, { (void **)&R.poolPush, "objc_autoreleasePoolPush" },
        { (void **)&R.poolPop, "objc_autoreleasePoolPop" }, { (void **)&R.asyncF, "dispatch_async_f" },
        { (void **)&R.globalQ, "dispatch_get_global_queue" }, { (void **)&R.vsnp, "vsnprintf" },
        { (void **)&R.strtod_, "strtod" }, { (void **)&R.strtol_, "strtol" },
        { (void **)&C.StrCreate, "CFStringCreateWithCString" }, { (void **)&C.StrGetC, "CFStringGetCString" },
        { (void **)&C.StrType, "CFStringGetTypeID" }, { (void **)&C.NumType, "CFNumberGetTypeID" },
        { (void **)&C.DictType, "CFDictionaryGetTypeID" }, { (void **)&C.ArrType, "CFArrayGetTypeID" },
        { (void **)&C.DataType, "CFDataGetTypeID" },
        { (void **)&C.DictGet, "CFDictionaryGetValue" }, { (void **)&C.ArrCount, "CFArrayGetCount" },
        { (void **)&C.ArrGet, "CFArrayGetValueAtIndex" }, { (void **)&C.NumGet, "CFNumberGetValue" },
        { (void **)&C.URLCreate, "CFURLCreateWithString" }, { (void **)&C.URLHost, "CFURLCopyHostName" },
        { (void **)&C.URLPath, "CFURLCopyPath" }, { (void **)&C.URLQuery, "CFURLCopyQueryString" },
        { (void **)&C.Unescape, "CFURLCreateStringByReplacingPercentEscapesUsingEncoding" },
        { (void **)&C.Escape, "CFURLCreateStringByAddingPercentEscapes" }, { (void **)&C.DataCreate, "CFDataCreate" },
        { (void **)&C.DataLen, "CFDataGetLength" }, { (void **)&C.DataPtr, "CFDataGetBytePtr" },
        { (void **)&C.MDictCreate, "CFDictionaryCreateMutable" }, { (void **)&C.MDictCopy, "CFDictionaryCreateMutableCopy" },
        { (void **)&C.DictSet, "CFDictionarySetValue" }, { (void **)&C.NumCreate, "CFNumberCreate" },
        { (void **)&C.StrCmp, "CFStringCompare" }, { (void **)&C.DKeyCB, "kCFTypeDictionaryKeyCallBacks" },
        { (void **)&C.DValCB, "kCFTypeDictionaryValueCallBacks" },
    };
    for (unsigned i = 0; i < sizeof sym / sizeof *sym; i++)
        if (!(*sym[i].p = dlsym(RTLD_DEFAULT, sym[i].n))) {
            syslog(LOG_NOTICE, NP_NAME ": missing %s, staying off", sym[i].n);
            return 0;
        }
    static const struct { CFStringRef *s; const char *v; } str[] = {
        { &NS_EMPTY, "" }, { &NS_HTTP11, "HTTP/1.1" }, { &NS_ESC, "!*'();:@&=+$,/?%#[] \"<>" }, { &NS_CT, "Content-Type" },
        { &NS_XML, "text/xml; charset=utf-8" }, { &NS_ERRDOM, "NSURLErrorDomain" }, { &NS_UA, "User-Agent" },
        { &NS_UAVAL, "Mozilla/5.0 (iPhone; CPU iPhone OS 6_1_4 like Mac OS X)" },
    };
    for (unsigned i = 0; i < sizeof str / sizeof *str; i++)
        if (!(*str[i].s = C.StrCreate(NULL, str[i].v, kCFStringEncodingUTF8))) return 0;
    return 1;
}

static void np_start(void) {
    np_try_install();
    _dyld_register_func_for_add_image(np_on_add_image);
}
