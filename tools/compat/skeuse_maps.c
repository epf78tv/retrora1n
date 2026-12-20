#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <dlfcn.h>
#include <unistd.h>
#include <syslog.h>
#include <pthread.h>
#include <mach-o/dyld.h>
#include <CoreFoundation/CoreFoundation.h>

#define OFF_PATH "/private/var/tmp/skeuse_no_maps"

typedef void *id;
typedef void *SEL;
typedef void *Class;
typedef void *Method;
typedef void (*IMP)(void);
typedef signed char BOOL_;

static struct {
    Class (*getClass)(const char *);
    SEL (*sel)(const char *);
    Method (*inst)(Class, SEL);
    IMP (*getImp)(Method);
    IMP (*setImp)(Method, IMP);
    void *msg;
    unsigned char *(*sha256)(const void *, uint32_t, unsigned char *);
    int32_t (*crypt)(uint32_t, uint32_t, uint32_t, const void *, size_t, const void *,
                     const void *, size_t, void *, size_t, size_t *);
    void (*arc4buf)(void *, size_t);
    long (*time_)(long *);
    int (*snp)(char *, size_t, const char *, ...);
} R;

static struct {
    Boolean (*Equal)(CFTypeRef, CFTypeRef);
    CFMutableStringRef (*StrMutCopy)(CFAllocatorRef, CFIndex, CFStringRef);
    CFRange (*StrFind)(CFStringRef, CFStringRef, CFStringCompareFlags);
    void (*StrReplace)(CFMutableStringRef, CFRange, CFStringRef);
    CFTypeID (*StrType)(void);
    CFStringRef (*StrCreate)(CFAllocatorRef, const char *, CFStringEncoding);
    Boolean (*StrGetC)(CFStringRef, char *, CFIndex, CFStringEncoding);
    CFURLRef (*URLCreate)(CFAllocatorRef, CFStringRef, CFURLRef);
    CFTypeID (*ArrType)(void);
    CFIndex (*ArrCount)(CFArrayRef);
    CFArrayRef (*ArrCreate)(CFAllocatorRef, const void **, CFIndex, const CFArrayCallBacks *);
    const CFArrayCallBacks *ArrCB;
    CFTypeID (*DataType)(void);
    CFIndex (*DataLen)(CFDataRef);
    const UInt8 *(*DataPtr)(CFDataRef);
    CFDataRef (*DataCreate)(CFAllocatorRef, const UInt8 *, CFIndex);
} C;

enum {
    S_MANIFEST, S_RESURL,
    S_GSPA19_HTTP, S_GSPA19_HTTPS, S_GSPE19,
    S_GSPA11_HTTP, S_GSPA11_HTTPS, S_GSPE11,
    S_GSPA12_HTTP, S_GSPA12_HTTPS, S_GSPE12,
    S_ALTITUDE, S_TOMTOM, S_TOMTOM_URL,
    S_POI_PIZZA, S_POI_CHINESE, S_POI_REST,
    S_COUNT
};

static const char *const kStr[S_COUNT] = {
    "https://gspe21-ssl.ls.apple.com/config/prod-resources-hidpi-20",
    "https://gspe21-ssl.ls.apple.com/",
    "http://gspa19.ls.apple.com",  "https://gspa19.ls.apple.com",  "https://gspe19-ssl.ls.apple.com",
    "http://gspa11.ls.apple.com",  "https://gspa11.ls.apple.com",  "https://gspe11-ssl.ls.apple.com",
    "http://gspa12.ls.apple.com",  "https://gspa12.ls.apple.com",  "https://gspe12-ssl.ls.apple.com",
    "altitude.xml", "TomTom", "https://www.tomtom.com",
    "POI-Pizza", "POI-ChineseFood-default", "POI-Restaurant",
};
static CFStringRef S[S_COUNT];

#define SELN(s) R.sel(s)
#define MSG0(r, o, s) ((r (*)(id, SEL))R.msg)((o), SELN(s))
#define MSG1(r, o, s, t1, a1) ((r (*)(id, SEL, t1))R.msg)((o), SELN(s), (a1))

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static char g_sid[33];
static int g_sid_ready;

static int is_str(CFTypeRef s) { return s && CFGetTypeID(s) == C.StrType(); }
static id autorel(CFTypeRef o) { return o ? MSG0(id, (id)o, "autorelease") : NULL; }

static CFStringRef rewrite_gspa_c(CFStringRef s) {
    if (!is_str(s)) return NULL;
    static const struct { int from, to; } map[] = {
        { S_GSPA19_HTTP,  S_GSPE19 }, { S_GSPA19_HTTPS, S_GSPE19 },
        { S_GSPA11_HTTP,  S_GSPE11 }, { S_GSPA11_HTTPS, S_GSPE11 },
        { S_GSPA12_HTTP,  S_GSPE12 }, { S_GSPA12_HTTPS, S_GSPE12 },
    };
    for (unsigned i = 0; i < sizeof map / sizeof *map; i++) {
        CFRange r = C.StrFind(s, S[map[i].from], kCFCompareCaseInsensitive);
        if (r.location != kCFNotFound) {
            CFMutableStringRef m = C.StrMutCopy(NULL, 0, s);
            if (m) C.StrReplace(m, r, S[map[i].to]);
            return m;
        }
    }
    return NULL;
}

static size_t b64_pct_encode(const uint8_t *in, size_t len, char *out, size_t cap) {
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = ((uint32_t)in[i]) << 16;
        if (i + 1 < len) v |= ((uint32_t)in[i + 1]) << 8;
        if (i + 2 < len) v |= (uint32_t)in[i + 2];
        char q[4] = {
            b64[(v >> 18) & 63],
            b64[(v >> 12) & 63],
            (i + 1 < len) ? b64[(v >> 6) & 63] : '=',
            (i + 2 < len) ? b64[v & 63] : '=',
        };
        for (int k = 0; k < 4; k++) {
            const char *esc = NULL;
            if (q[k] == '+') esc = "%2B";
            else if (q[k] == '/') esc = "%2F";
            else if (q[k] == '=') esc = "%3D";
            if (esc) {
                if (o + 3 >= cap) return 0;
                out[o++] = esc[0]; out[o++] = esc[1]; out[o++] = esc[2];
            } else {
                if (o + 1 >= cap) return 0;
                out[o++] = q[k];
            }
        }
    }
    if (o < cap) out[o] = 0;
    return o;
}

static void ensure_sid(void) {
    pthread_mutex_lock(&g_mtx);
    if (!g_sid_ready) {
        static const char hex[] = "0123456789abcdef";
        uint8_t rnd[16];
        R.arc4buf(rnd, sizeof rnd);
        for (int i = 0; i < 16; i++) {
            g_sid[i * 2]     = hex[rnd[i] >> 4];
            g_sid[i * 2 + 1] = hex[rnd[i] & 0xf];
        }
        g_sid[32] = 0;
        g_sid_ready = 1;
    }
    pthread_mutex_unlock(&g_mtx);
}

static CFStringRef sign_tile_url_c(CFStringRef url_str) {
    if (!is_str(url_str) || !R.sha256 || !R.crypt || !R.arc4buf || !R.time_ || !R.snp) return NULL;
    char url[2048];
    if (!C.StrGetC(url_str, url, sizeof url, kCFStringEncodingUTF8)) return NULL;
    if (strstr(url, "accessKey=")) return NULL;

    const char *scheme = strstr(url, "://");
    if (!scheme) return NULL;
    const char *path = strchr(scheme + 3, '/');
    if (!path) return NULL;
    if (!strstr(scheme + 3, "gspe") || strstr(scheme + 3, "gspe") > path) return NULL;

    Class mm_cls = R.getClass("GEOResourceManifestManager");
    id mm = mm_cls ? MSG0(id, (id)mm_cls, "sharedManager") : NULL;
    CFStringRef tok_cf = mm ? (CFStringRef)MSG0(id, mm, "authToken") : NULL;
    char tok[256];
    if (!is_str(tok_cf) || !C.StrGetC(tok_cf, tok, sizeof tok, kCFStringEncodingUTF8) || !tok[0])
        return NULL;

    ensure_sid();

    static const char alnum[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    uint8_t rb[16];
    char p3[17];
    R.arc4buf(rb, sizeof rb);
    for (int i = 0; i < 16; i++) p3[i] = alnum[rb[i] % 62];
    p3[16] = 0;

    long ts = R.time_(NULL) + 4200;

    char key_in[512];
    int kn = R.snp(key_in, sizeof key_in, "4cjLaD4jGRwlQ9U%s%s", tok, p3);
    if (kn <= 0 || (size_t)kn >= sizeof key_in) return NULL;
    uint8_t key[32];
    R.sha256(key_in, (uint32_t)kn, key);

    char sep = strchr(path, '?') ? '&' : '?';
    char pt[2304];
    int ptn = R.snp(pt, sizeof pt, "%s%csid=%s%ld%s", path, sep, g_sid, ts, p3);
    if (ptn <= 0 || (size_t)ptn >= sizeof pt) return NULL;

    uint8_t iv[16];
    memset(iv, 0, sizeof iv);
    uint8_t ct[2336];
    size_t ct_len = 0;
    if (R.crypt(0, 0, 1, key, 32, iv, pt, (size_t)ptn, ct, sizeof ct, &ct_len) != 0 || !ct_len)
        return NULL;

    char b64_pct[4096];
    if (!b64_pct_encode(ct, ct_len, b64_pct, sizeof b64_pct)) return NULL;

    char out[6400];
    int on = R.snp(out, sizeof out, "%s%csid=%s&accessKey=%ld_%s_%s", url, sep, g_sid, ts, p3, b64_pct);
    if (on <= 0 || (size_t)on >= sizeof out) return NULL;
    return C.StrCreate(NULL, out, kCFStringEncodingUTF8);
}

static id sign_url_obj(id url) {
    if (!url) return NULL;
    CFStringRef s = (CFStringRef)MSG0(id, url, "absoluteString");
    CFStringRef fixed = rewrite_gspa_c(s);
    CFStringRef signed_s = sign_tile_url_c(fixed ? fixed : s);
    CFStringRef use = signed_s ? signed_s : fixed;
    if (!use) return url;
    CFURLRef nu = C.URLCreate(NULL, use, NULL);
    if (signed_s) CFRelease(signed_s);
    if (fixed) CFRelease(fixed);
    return nu ? autorel(nu) : url;
}

static id sign_url_str(id str) {
    if (!str) return NULL;
    CFStringRef fixed = rewrite_gspa_c((CFStringRef)str);
    CFStringRef signed_s = sign_tile_url_c(fixed ? fixed : (CFStringRef)str);
    if (signed_s) {
        if (fixed) CFRelease(fixed);
        return autorel(signed_s);
    }
    return fixed ? autorel(fixed) : str;
}

static id (*o_manifest_url)(id, SEL);
static id w_manifest_url(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return (id)S[S_MANIFEST];
}

static id (*o_res_url)(id, SEL);
static id w_res_url(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return (id)S[S_RESURL];
}

static id (*o_ts_base)(id, SEL);
static id w_ts_base(id self, SEL _cmd) {
    id v = o_ts_base(self, _cmd);
    CFStringRef f = rewrite_gspa_c((CFStringRef)v);
    return f ? autorel(f) : v;
}

static id (*o_ts_loc)(id, SEL);
static id w_ts_loc(id self, SEL _cmd) {
    id v = o_ts_loc(self, _cmd);
    CFStringRef f = rewrite_gspa_c((CFStringRef)v);
    return f ? autorel(f) : v;
}

static id (*o_ts_multi)(id, SEL);
static id w_ts_multi(id self, SEL _cmd) {
    id v = o_ts_multi(self, _cmd);
    CFStringRef f = rewrite_gspa_c((CFStringRef)v);
    return f ? autorel(f) : v;
}

static id (*o_simple_url)(id, SEL, const void *);
static id w_simple_url(id self, SEL _cmd, const void *key) {
    return sign_url_obj(o_simple_url(self, _cmd, key));
}

static id (*o_simple_loc)(id, SEL, const void *);
static id w_simple_loc(id self, SEL _cmd, const void *key) {
    return sign_url_obj(o_simple_loc(self, _cmd, key));
}

static id (*o_simple3d_url)(id, SEL, const void *);
static id w_simple3d_url(id self, SEL _cmd, const void *key) {
    return sign_url_obj(o_simple3d_url(self, _cmd, key));
}

static id (*o_multi_url)(id, SEL, const void *);
static id w_multi_url(id self, SEL _cmd, const void *key) {
    return sign_url_str(o_multi_url(self, _cmd, key));
}

static id (*o_multi_loc)(id, SEL, const void *);
static id w_multi_loc(id self, SEL _cmd, const void *key) {
    return sign_url_str(o_multi_loc(self, _cmd, key));
}

static id (*o_multi3d_url)(id, SEL, const void *);
static id w_multi3d_url(id self, SEL _cmd, const void *key) {
    return sign_url_str(o_multi3d_url(self, _cmd, key));
}

static CFDataRef patch_altitude_xml_c(CFDataRef in) {
    CFIndex n = C.DataLen(in);
    const UInt8 *src = C.DataPtr(in);
    if (!src || n <= 0 || n > 4 * 1024 * 1024) return NULL;

    char *buf = malloc((size_t)n + 1);
    if (!buf) return NULL;
    memcpy(buf, src, (size_t)n);
    buf[n] = 0;

    size_t out_cap = (size_t)n + (size_t)n / 8 + 64;
    char *out = malloc(out_cap);
    if (!out) { free(buf); return NULL; }

    size_t o = 0;
    const char *p = buf;
    static const char kOld[] = "key=\"USE_APPLE_DG\" value=\"dtm\"";
    static const char kNew[] = "key=\"USE_APPLE_DG\" value=\"true\"";
    size_t old_len = sizeof kOld - 1, new_len = sizeof kNew - 1;
    int changed = 0;

    while (*p) {
        if (!strncmp(p, kOld, old_len) && o + new_len < out_cap) {
            memcpy(out + o, kNew, new_len);
            o += new_len;
            p += old_len;
            changed = 1;
            continue;
        }

        if (!strncmp(p, "<trigger", 8) && (p[8] == ' ' || p[8] == '\t' || p[8] == '>')) {
            const char *gt = strchr(p, '>');
            if (gt) {
                const char *reg = strstr(p, "region=\"");
                if (reg && reg < gt) {
                    const char *d = reg + 8;
                    unsigned val = 0;
                    int digits = 0;
                    while (*d >= '0' && *d <= '9') {
                        if (val < 100000u) val = val * 10u + (unsigned)(*d - '0');
                        d++;
                        digits = 1;
                    }
                    if (digits && val >= 256u) {
                        if (gt > p && gt[-1] == '/') {
                            p = gt + 1;
                        } else {
                            const char *end = strstr(gt + 1, "</trigger>");
                            p = end ? (end + 10) : (gt + 1);
                        }
                        changed = 1;
                        continue;
                    }
                }
            }
        }
        if (o + 1 >= out_cap) break;
        out[o++] = *p++;
    }

    CFDataRef res = changed ? C.DataCreate(NULL, (const UInt8 *)out, (CFIndex)o) : NULL;
    free(out);
    free(buf);
    return res;
}

static id (*o_res_data)(id, SEL, CFStringRef, id);
static id w_res_data(id self, SEL _cmd, CFStringRef name, id bundle) {
    id d = o_res_data(self, _cmd, name, bundle);
    if (!d || !is_str(name) || !C.Equal(name, S[S_ALTITUDE]) || CFGetTypeID(d) != C.DataType())
        return d;
    CFDataRef patched = patch_altitude_xml_c((CFDataRef)d);
    return patched ? autorel(patched) : d;
}

static id g_fb_attr;
static CFArrayRef g_fb_arr;

static void ensure_fb_attr(void) {
    pthread_mutex_lock(&g_mtx);
    if (!g_fb_attr) {
        Class c = R.getClass("GEOAttribution");
        id a = c ? MSG0(id, MSG0(id, (id)c, "alloc"), "init") : NULL;
        if (a) {
            MSG1(void, a, "setName:", CFStringRef, S[S_TOMTOM]);
            MSG1(void, a, "setUrl:", CFStringRef, S[S_TOMTOM_URL]);
            g_fb_attr = a;
            const void *items[1] = { a };
            g_fb_arr = C.ArrCreate(NULL, items, 1, C.ArrCB);
        }
    }
    pthread_mutex_unlock(&g_mtx);
}

static int arr_nonempty(id a) {
    return a && CFGetTypeID(a) == C.ArrType() && C.ArrCount((CFArrayRef)a) > 0;
}

static id (*o_tg_attrs)(id, SEL);
static id w_tg_attrs(id self, SEL _cmd) {
    id a = o_tg_attrs(self, _cmd);
    if (arr_nonempty(a)) return a;
    ensure_fb_attr();
    return g_fb_arr ? (id)g_fb_arr : a;
}

static unsigned int (*o_tg_acnt)(id, SEL);
static unsigned int w_tg_acnt(id self, SEL _cmd) {
    unsigned int n = o_tg_acnt(self, _cmd);
    if (n > 0) return n;
    ensure_fb_attr();
    return g_fb_attr ? 1u : 0u;
}

static id (*o_tg_aidx)(id, SEL, unsigned int);
static id w_tg_aidx(id self, SEL _cmd, unsigned int idx) {
    if (o_tg_acnt && o_tg_acnt(self, SELN("attributionsCount")) == 0) {
        ensure_fb_attr();
        return g_fb_attr;
    }
    return o_tg_aidx(self, _cmd, idx);
}

static id (*o_res_attrs)(id, SEL);
static id w_res_attrs(id self, SEL _cmd) {
    id a = o_res_attrs(self, _cmd);
    if (arr_nonempty(a)) return a;
    ensure_fb_attr();
    return g_fb_arr ? (id)g_fb_arr : a;
}

static unsigned int (*o_res_acnt)(id, SEL);
static unsigned int w_res_acnt(id self, SEL _cmd) {
    unsigned int n = o_res_acnt(self, _cmd);
    if (n > 0) return n;
    ensure_fb_attr();
    return g_fb_attr ? 1u : 0u;
}

static id (*o_res_aidx)(id, SEL, unsigned int);
static id w_res_aidx(id self, SEL _cmd, unsigned int idx) {
    if (o_res_acnt && o_res_acnt(self, SELN("attributionsCount")) == 0) {
        ensure_fb_attr();
        return g_fb_attr;
    }
    return o_res_aidx(self, _cmd, idx);
}

static int (*o_vk_style)(id, SEL, unsigned int);
static int w_vk_style(id self, SEL _cmd, unsigned int layer) {
    int st = o_vk_style(self, _cmd, layer);
    return st == 18 ? 20 : st;
}

static void (*o_vk_icon)(id, SEL, CFStringRef, void *, BOOL_, id);
static void w_vk_icon(id self, SEL _cmd, CFStringRef name, void *style, BOOL_ async, id handler) {
    if (is_str(name) && (C.Equal(name, S[S_POI_PIZZA]) || C.Equal(name, S[S_POI_CHINESE])))
        name = S[S_POI_REST];
    o_vk_icon(self, _cmd, name, style, async, handler);
}

static int g_done_geo, g_done_vk;

static int hook(const char *cls, const char *sel, IMP w, void *orig) {
    Class c = R.getClass(cls);
    Method m = c ? R.inst(c, SELN(sel)) : NULL;
    if (!m) return 0;
    *(IMP *)orig = R.getImp(m);
    R.setImp(m, w);
    return 1;
}

static void try_install(void) {
    if (!R.sha256) *(void **)&R.sha256 = dlsym(RTLD_DEFAULT, "CC_SHA256");
    if (!R.crypt)  *(void **)&R.crypt  = dlsym(RTLD_DEFAULT, "CCCrypt");

    if (!g_done_geo && R.getClass("GEOResourceManifestServerLocalProxy") && R.getClass("GEOActiveTileSet")) {
        int n = 0;
        n += hook("GEOResourceManifestServerLocalProxy", "_manifestURL", (IMP)w_manifest_url, &o_manifest_url);
        n += hook("GEOResources", "resourcesURL", (IMP)w_res_url, &o_res_url);
        n += hook("GEOActiveTileSet", "baseURL", (IMP)w_ts_base, &o_ts_base);
        n += hook("GEOActiveTileSet", "localizationURL", (IMP)w_ts_loc, &o_ts_loc);
        n += hook("GEOActiveTileSet", "multiTileURL", (IMP)w_ts_multi, &o_ts_multi);
        n += hook("GEOVoltaireSimpleTileRequester", "urlForTileKey:", (IMP)w_simple_url, &o_simple_url);
        n += hook("GEOVoltaireSimpleTileRequester", "localizationURLForTileKey:", (IMP)w_simple_loc, &o_simple_loc);
        n += hook("GEOVoltaireSimple3DTileRequester", "urlForTileKey:", (IMP)w_simple3d_url, &o_simple3d_url);
        n += hook("GEOVoltaireMultiTileDownloader", "_urlForTileKey:", (IMP)w_multi_url, &o_multi_url);
        n += hook("GEOVoltaireMultiTileDownloader", "_localizationURLForTileKey:", (IMP)w_multi_loc, &o_multi_loc);
        n += hook("GEOVoltaire3DMultiTileDownloader", "_urlForTileKey:", (IMP)w_multi3d_url, &o_multi3d_url);
        n += hook("GEOResourceManager", "dataForResourceWithName:fallbackBundle:", (IMP)w_res_data, &o_res_data);
        n += hook("GEOActiveTileGroup", "attributions", (IMP)w_tg_attrs, &o_tg_attrs);
        n += hook("GEOActiveTileGroup", "attributionsCount", (IMP)w_tg_acnt, &o_tg_acnt);
        n += hook("GEOActiveTileGroup", "attributionAtIndex:", (IMP)w_tg_aidx, &o_tg_aidx);
        n += hook("GEOResources", "attributions", (IMP)w_res_attrs, &o_res_attrs);
        n += hook("GEOResources", "attributionsCount", (IMP)w_res_acnt, &o_res_acnt);
        n += hook("GEOResources", "attributionAtIndex:", (IMP)w_res_aidx, &o_res_aidx);
        g_done_geo = 1;
        syslog(LOG_NOTICE, "skeuse_maps: %d of 18 GeoServices hooks installed", n);
    }
    if (!g_done_vk && R.getClass("VKMapModel")) {
        int n = 0;
        n += hook("VKMapModel", "tileStyleForMapLayer:", (IMP)w_vk_style, &o_vk_style);
        n += hook("VKIconAtlas", "getIconForName:style:asynchronous:handler:", (IMP)w_vk_icon, &o_vk_icon);
        g_done_vk = 1;
        syslog(LOG_NOTICE, "skeuse_maps: %d of 2 VectorKit hooks installed", n);
    }
}

static void on_add_image(const struct mach_header *mh, intptr_t slide) {
    (void)mh; (void)slide;
    if (!g_done_geo || !g_done_vk) try_install();
}

__attribute__((constructor))
static void skeuse_maps_init(void) {
    const char *(*getprogname_)(void) = (const char *(*)(void))dlsym(RTLD_DEFAULT, "getprogname");
    const char *me = getprogname_ ? getprogname_() : NULL;
    if (!me || (strcmp(me, "Maps") && strcmp(me, "geod"))) return;

    int (*open_)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
    if (!open_) return;
    extern int skeuse_enh_disabled(const char *key, const char *tmp_off);
    if (skeuse_enh_disabled("maps", OFF_PATH)) return;

    static const struct { void **p; const char *n; } sym[] = {
        { (void **)&R.getClass, "objc_getClass" }, { (void **)&R.sel, "sel_registerName" },
        { (void **)&R.inst, "class_getInstanceMethod" }, { (void **)&R.setImp, "method_setImplementation" },
        { (void **)&R.getImp, "method_getImplementation" }, { (void **)&R.msg, "objc_msgSend" },
        { (void **)&R.arc4buf, "arc4random_buf" }, { (void **)&R.time_, "time" },
        { (void **)&R.snp, "snprintf" },
        { (void **)&C.Equal, "CFEqual" }, { (void **)&C.StrMutCopy, "CFStringCreateMutableCopy" },
        { (void **)&C.StrFind, "CFStringFind" }, { (void **)&C.StrReplace, "CFStringReplace" },
        { (void **)&C.StrType, "CFStringGetTypeID" }, { (void **)&C.StrCreate, "CFStringCreateWithCString" },
        { (void **)&C.StrGetC, "CFStringGetCString" }, { (void **)&C.URLCreate, "CFURLCreateWithString" },
        { (void **)&C.ArrType, "CFArrayGetTypeID" }, { (void **)&C.ArrCount, "CFArrayGetCount" },
        { (void **)&C.ArrCreate, "CFArrayCreate" }, { (void **)&C.ArrCB, "kCFTypeArrayCallBacks" },
        { (void **)&C.DataType, "CFDataGetTypeID" }, { (void **)&C.DataLen, "CFDataGetLength" },
        { (void **)&C.DataPtr, "CFDataGetBytePtr" }, { (void **)&C.DataCreate, "CFDataCreate" },
    };
    for (unsigned i = 0; i < sizeof sym / sizeof *sym; i++)
        if (!(*sym[i].p = dlsym(RTLD_DEFAULT, sym[i].n))) {
            syslog(LOG_NOTICE, "skeuse_maps: missing %s, staying off", sym[i].n);
            return;
        }
    for (int i = 0; i < S_COUNT; i++)
        if (!(S[i] = C.StrCreate(NULL, kStr[i], kCFStringEncodingUTF8))) return;

    try_install();
    _dyld_register_func_for_add_image(on_add_image);
}
