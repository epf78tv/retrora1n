#include <stdint.h>
#include <string.h>
#include <dlfcn.h>
#include <unistd.h>
#include <syslog.h>
#include <mach-o/dyld.h>
#include <CoreFoundation/CoreFoundation.h>

#define OFF_PATH "/private/var/tmp/skeuse_no_appstore"

typedef void *id;
typedef void *SEL;
typedef void *Class;
typedef void *Method;
typedef void *Ivar;
typedef void (*IMP)(void);
typedef signed char BOOL_;

static struct {
    Class (*getClass)(const char *);
    SEL (*sel)(const char *);
    Method (*inst)(Class, SEL);
    IMP (*getImp)(Method);
    IMP (*setImp)(Method, IMP);
    Class (*allocPair)(Class, const char *, size_t);
    void (*regPair)(Class);
    BOOL_ (*addMethod)(Class, SEL, IMP, const char *);
    Class (*metaClass)(const char *);
    Ivar (*getIvar)(Class, const char *);
    ptrdiff_t (*ivarOffset)(Ivar);
    void *msg;
    int (*trustEval)(void *, uint32_t *);
    int (*trustSetDate)(void *, CFDateRef);
    unsigned char *(*sha256)(const void *, uint32_t, unsigned char *);
} R;

static struct {
    Boolean (*Equal)(CFTypeRef, CFTypeRef);
    CFComparisonResult (*StringCompare)(CFStringRef, CFStringRef, CFStringCompareFlags);
    CFMutableStringRef (*StringCreateMutableCopy)(CFAllocatorRef, CFIndex, CFStringRef);
    CFStringRef (*StringCreateWithFormat)(CFAllocatorRef, CFDictionaryRef, CFStringRef, ...);
    CFRange (*StringFind)(CFStringRef, CFStringRef, CFStringCompareFlags);
    CFIndex (*StringGetLength)(CFStringRef);
    UniChar (*StringGetCharacterAtIndex)(CFStringRef, CFIndex);
    void (*StringReplace)(CFMutableStringRef, CFRange, CFStringRef);
    CFTypeID (*StringGetTypeID)(void);
    CFStringRef (*StringCreateWithCString)(CFAllocatorRef, const char *, CFStringEncoding);
    CFURLRef (*URLCreateWithString)(CFAllocatorRef, CFStringRef, CFURLRef);
    CFTypeID (*ArrayGetTypeID)(void);
    CFIndex (*ArrayGetCount)(CFArrayRef);
    const void *(*ArrayGetValueAtIndex)(CFArrayRef, CFIndex);
    CFArrayRef (*ArrayCreate)(CFAllocatorRef, const void **, CFIndex, const CFArrayCallBacks *);
    CFTypeID (*DataGetTypeID)(void);
    CFIndex (*DataGetLength)(CFDataRef);
    const UInt8 *(*DataGetBytePtr)(CFDataRef);
    CFDataRef (*DataCreateWithBytesNoCopy)(CFAllocatorRef, const UInt8 *, CFIndex, CFAllocatorRef);
    CFDateRef (*DateCreate)(CFAllocatorRef, CFAbsoluteTime);
    const CFArrayCallBacks *ArrayCallBacks;
    CFAllocatorRef AllocatorNull;
} C;

enum {
    S_SF22, S_SF16, S_AX, S_PHOBOS, S_INIT, S_BAGXML, S_MZINIT, S_AUTH, S_SEARCHKEY, S_MZSTORE, S_MZSEARCH,
    S_SLASHFMT, S_BUY, S_POST, S_CT, S_FORM, S_SFHDR, S_DV6, S_DV7, S_SEARCHHOST, S_URLERR, S_COUNT
};
static const char *const kStr[S_COUNT] = {
    ",22", ",16", "://ax.init.itunes.apple.com/", "://phobos.apple.com/", "://init.itunes.apple.com/",
    "/bag.xml", "/WebObjects/MZInit.woa/", "authenticateAccount", "p2-panda-search", "/MZStore.woa/wa/search",
    "/MZSearch.woa/wa/search", "%@/", "/buyProduct", "POST", "Content-Type", "application/x-www-form-urlencoded",
    "X-Apple-Store-Front", "dv6-storefront-p6bootstrap.js", "dv7-storefront-p7bootstrap.js",
    "://search.itunes.apple.com/", "NSURLErrorDomain",
};
static CFStringRef S[S_COUNT];

static const uint8_t kBagCert[] = {
#include "skeuse_bag_cert.inc"
};
static const uint8_t kBagCertSHA256[32] = {
    0xab, 0xb1, 0xce, 0x9e, 0xca, 0xc0, 0x1e, 0x2c, 0x17, 0x1b, 0x18, 0x97, 0x97, 0x8c, 0xdd, 0xa8,
    0x50, 0x11, 0xe3, 0xb1, 0x94, 0xf6, 0x82, 0x07, 0x03, 0x31, 0x5b, 0xe3, 0x0e, 0x2f, 0xe7, 0x72 };
static const uint8_t kMangledSHA256[32] = {
    0xc5, 0xb5, 0x11, 0x10, 0xc9, 0x49, 0xbf, 0x24, 0x51, 0x9c, 0x1a, 0x81, 0x67, 0x7a, 0x79, 0x2e,
    0xe3, 0xaf, 0x71, 0x2d, 0x3f, 0x91, 0x3e, 0x06, 0xcc, 0xab, 0xb0, 0x96, 0x5b, 0x69, 0x1b, 0x29 };
#define MANGLED_LEN 1263
static CFDateRef g_bag_date;

#define SELN(s) R.sel(s)
#define MSG0(r, o, s) ((r (*)(id, SEL))R.msg)((o), SELN(s))
#define MSG1(r, o, s, t1, a1) ((r (*)(id, SEL, t1))R.msg)((o), SELN(s), (a1))
#define MSG2(r, o, s, t1, a1, t2, a2) ((r (*)(id, SEL, t1, t2))R.msg)((o), SELN(s), (a1), (a2))

static int is_str(CFTypeRef s) { return s && CFGetTypeID(s) == C.StringGetTypeID(); }
static id autorel(CFTypeRef o) { return o ? MSG0(id, (id)o, "autorelease") : NULL; }

static CFStringRef str_replace_c(CFStringRef s, CFStringRef from, CFStringRef to, CFStringCompareFlags fl) {
    if (!is_str(s)) return NULL;
    CFRange r = C.StringFind(s, from, fl);
    if (r.location == kCFNotFound) return NULL;
    CFMutableStringRef m = C.StringCreateMutableCopy(NULL, 0, s);
    if (m) C.StringReplace(m, r, to);
    return m;
}

static CFStringRef fix_storefront_c(CFStringRef s) {
    if (!is_str(s)) return NULL;
    CFRange r = C.StringFind(s, S[S_SF22], 0);
    if (r.location == kCFNotFound) return NULL;
    CFIndex end = r.location + 3;
    if (end < C.StringGetLength(s)) {
        UniChar c = C.StringGetCharacterAtIndex(s, end);
        if (c >= '0' && c <= '9') return NULL;
    }
    CFMutableStringRef m = C.StringCreateMutableCopy(NULL, 0, s);
    if (m) C.StringReplace(m, CFRangeMake(r.location, 3), S[S_SF16]);
    return m;
}

static CFStringRef url_string(id url) { return url ? (CFStringRef)MSG0(id, url, "absoluteString") : NULL; }

static CFStringRef fix_host_c(CFStringRef s) {
    if (!is_str(s)) return NULL;
    const int dead[] = { S_AX, S_PHOBOS };
    for (unsigned i = 0; i < 2; i++) {
        if (C.StringFind(s, S[dead[i]], kCFCompareCaseInsensitive).location == kCFNotFound) continue;
        if (C.StringFind(s, S[S_BAGXML], 0).location == kCFNotFound &&
            C.StringFind(s, S[S_MZINIT], 0).location == kCFNotFound) return NULL;
        return str_replace_c(s, S[dead[i]], S[S_INIT], kCFCompareCaseInsensitive);
    }
    return NULL;
}

static CFStringRef fix_bag_value_c(CFStringRef key, CFStringRef v) {
    if (!is_str(key) || !is_str(v)) return NULL;
    if (C.Equal(key, S[S_AUTH])) {
        CFIndex n = C.StringGetLength(v);
        if (n && C.StringGetCharacterAtIndex(v, n - 1) != '/') return C.StringCreateWithFormat(NULL, NULL, S[S_SLASHFMT], v);
    } else if (C.Equal(key, S[S_SEARCHKEY])) {
        return str_replace_c(v, S[S_MZSTORE], S[S_MZSEARCH], 0);
    }
    return NULL;
}

static id (*o_bag_value)(id, SEL, CFStringRef);
static id w_bag_value(id self, SEL _cmd, CFStringRef key) {
    id v = o_bag_value(self, _cmd, key);
    CFStringRef f = fix_bag_value_c(key, (CFStringRef)v);
    return f ? autorel(f) : v;
}
static id (*o_bag_url)(id, SEL, CFStringRef);
static id w_bag_url(id self, SEL _cmd, CFStringRef key) {
    id u = o_bag_url(self, _cmd, key);
    CFStringRef f = fix_bag_value_c(key, url_string(u));
    if (!f) return u;
    CFURLRef nu = C.URLCreateWithString(NULL, f, NULL);
    CFRelease(f);
    return nu ? autorel(nu) : u;
}

static id (*o_urlop_req)(id, SEL, id);
static id w_urlop_req(id self, SEL _cmd, id url) {
    CFStringRef f = fix_host_c(url_string(url));
    CFURLRef nu = f ? C.URLCreateWithString(NULL, f, NULL) : NULL;
    if (f) CFRelease(f);
    id req = o_urlop_req(self, _cmd, nu ? (id)nu : url);
    if (nu) CFRelease(nu);
    return req;
}
static id (*o_storeop_req)(id, SEL, id);
static id w_storeop_req(id self, SEL _cmd, id url) {
    id req = o_storeop_req(self, _cmd, url);
    CFStringRef s = url_string(url);
    if (req && is_str(s) && C.StringFind(s, S[S_BUY], 0).location != kCFNotFound) {
        CFStringRef method = (CFStringRef)MSG0(id, req, "HTTPMethod");
        id ct = MSG1(id, req, "valueForHTTPHeaderField:", CFStringRef, S[S_CT]);
        if (is_str(method) && C.Equal(method, S[S_POST]) && !ct &&
            MSG1(BOOL_, req, "respondsToSelector:", SEL, SELN("setValue:forHTTPHeaderField:")))
            MSG2(void, req, "setValue:forHTTPHeaderField:", CFStringRef, S[S_FORM], CFStringRef, S[S_CT]);
    }
    return req;
}

static id (*o_dev_sf)(id, SEL);
static id w_dev_sf(id self, SEL _cmd) {
    id v = o_dev_sf(self, _cmd);
    CFStringRef f = fix_storefront_c((CFStringRef)v);
    return f ? autorel(f) : v;
}
static id (*o_acct_sf)(id, SEL);
static id w_acct_sf(id self, SEL _cmd) {
    id v = o_acct_sf(self, _cmd);
    CFStringRef f = fix_storefront_c((CFStringRef)v);
    return f ? autorel(f) : v;
}
static int is_sf_header(CFStringRef field) {
    return is_str(field) && C.StringCompare(field, S[S_SFHDR], kCFCompareCaseInsensitive) == kCFCompareEqualTo;
}
static void (*o_set_hdr)(id, SEL, CFStringRef, CFStringRef);
static void w_set_hdr(id self, SEL _cmd, CFStringRef value, CFStringRef field) {
    CFStringRef f = is_sf_header(field) ? fix_storefront_c(value) : NULL;
    o_set_hdr(self, _cmd, f ? f : value, field);
    if (f) CFRelease(f);
}
static void (*o_add_hdr)(id, SEL, CFStringRef, CFStringRef);
static void w_add_hdr(id self, SEL _cmd, CFStringRef value, CFStringRef field) {
    CFStringRef f = is_sf_header(field) ? fix_storefront_c(value) : NULL;
    o_add_hdr(self, _cmd, f ? f : value, field);
    if (f) CFRelease(f);
}

static BOOL_ (*o_ev)(id, SEL, void *);
static BOOL_ w_ev(id self, SEL _cmd, void *trust) {
    (void)self; (void)_cmd;
    uint32_t result = 0;
    if (!trust || !R.trustEval || R.trustEval(trust, &result)) return 0;
    return result == 1 || result == 4;
}

static BOOL_ (*o_caps)(id, SEL, id, id *);
static BOOL_ w_caps(id self, SEL _cmd, id caps, id *mismatches) {
    (void)self; (void)_cmd; (void)caps;
    if (mismatches) *mismatches = NULL;
    return 1;
}

static int is_bag_cert(CFTypeRef d) {
    if (!d || CFGetTypeID(d) != C.DataGetTypeID()) return 0;
    CFIndex n = C.DataGetLength((CFDataRef)d);
    if (n != (CFIndex)sizeof kBagCert && n != MANGLED_LEN) return 0;
    const UInt8 *p = C.DataGetBytePtr((CFDataRef)d);
    if (!p) return 0;
    unsigned char h[32];
    R.sha256(p, (uint32_t)n, h);
    return !memcmp(h, n == MANGLED_LEN ? kMangledSHA256 : kBagCertSHA256, 32);
}
static void (*o_set_cert)(id, SEL, CFArrayRef);
static void w_set_cert(id self, SEL _cmd, CFArrayRef certs) {
    if (!certs || CFGetTypeID(certs) != C.ArrayGetTypeID() || C.ArrayGetCount(certs) != 1 ||
        !is_bag_cert(C.ArrayGetValueAtIndex(certs, 0))) {
        o_set_cert(self, _cmd, certs);
        return;
    }
    CFDataRef pin = C.DataCreateWithBytesNoCopy(NULL, kBagCert, sizeof kBagCert, C.AllocatorNull);
    CFArrayRef arr = pin ? C.ArrayCreate(NULL, (const void **)&pin, 1, C.ArrayCallBacks) : NULL;
    o_set_cert(self, _cmd, arr ? arr : certs);
    if (arr) CFRelease(arr);
    if (pin) CFRelease(pin);
    Ivar iv = R.getIvar(R.getClass("ISCertificate"), "_trust");
    void *trust = iv ? *(void **)((char *)self + R.ivarOffset(iv)) : NULL;
    if (arr && trust) R.trustSetDate(trust, g_bag_date);
}

static int js_wants(id request) {
    CFStringRef s = url_string(request ? MSG0(id, request, "URL") : NULL);
    if (!is_str(s) || C.StringFind(s, S[S_DV6], 0).location == kCFNotFound) return 0;
    return C.StringFind(s, S[S_SEARCHHOST], kCFCompareCaseInsensitive).location == kCFNotFound;
}
static BOOL_ p_canInit(id cls, SEL _cmd, id request) { (void)cls; (void)_cmd; return (BOOL_)js_wants(request); }
static id p_canonical(id cls, SEL _cmd, id request) { (void)cls; (void)_cmd; return request; }
static void p_start(id self, SEL _cmd) {
    (void)_cmd;
    id req = MSG0(id, self, "request");
    id client = MSG0(id, self, "client");
    id oldurl = MSG0(id, req, "URL");
    CFStringRef f = str_replace_c(url_string(oldurl), S[S_DV6], S[S_DV7], 0);
    CFURLRef nurl = f ? C.URLCreateWithString(NULL, f, NULL) : NULL;
    if (f) CFRelease(f);
    if (!nurl) {
        id err = ((id (*)(id, SEL, CFStringRef, long, id))R.msg)(R.getClass("NSError"),
                     SELN("errorWithDomain:code:userInfo:"), S[S_URLERR], -1000 , NULL);
        MSG2(void, client, "URLProtocol:didFailWithError:", id, self, id, err);
        return;
    }
    id nreq = autorel(MSG0(id, req, "mutableCopy"));
    MSG1(void, nreq, "setURL:", id, (id)nurl);
    CFRelease(nurl);
    id resp = MSG0(id, R.getClass("NSURLResponse"), "alloc");
    resp = autorel(((id (*)(id, SEL, id, id, long, id))R.msg)(resp,
               SELN("initWithURL:MIMEType:expectedContentLength:textEncodingName:"), oldurl, NULL, 0, NULL));

    ((void (*)(id, SEL, id, id, id))R.msg)(client, SELN("URLProtocol:wasRedirectedToRequest:redirectResponse:"),
                                          self, nreq, resp);
}
static void p_stop(id self, SEL _cmd) { (void)self; (void)_cmd; }

static int g_done_store, g_done_proto, g_is_ui;

static int hook(const char *cls, const char *sel, IMP w, void *orig) {
    Class c = R.getClass(cls);
    Method m = c ? R.inst(c, SELN(sel)) : NULL;
    if (!m) return 0;
    *(IMP *)orig = R.getImp(m);
    R.setImp(m, w);
    return 1;
}

static void try_install(void) {
    if (!R.trustEval) *(void **)&R.trustEval = dlsym(RTLD_DEFAULT, "SecTrustEvaluate");
    if (!R.trustSetDate) *(void **)&R.trustSetDate = dlsym(RTLD_DEFAULT, "SecTrustSetVerifyDate");
    if (!R.sha256) *(void **)&R.sha256 = dlsym(RTLD_DEFAULT, "CC_SHA256");
    if (!g_done_store && R.getClass("ISURLBag") && R.getClass("SSDevice") && R.trustEval) {
        int n = 0;
        n += hook("ISURLBag", "valueForKey:", (IMP)w_bag_value, &o_bag_value);
        n += hook("ISURLBag", "urlForKey:", (IMP)w_bag_url, &o_bag_url);
        n += hook("ISURLOperation", "newRequestWithURL:", (IMP)w_urlop_req, &o_urlop_req);
        n += hook("ISStoreURLOperation", "newRequestWithURL:", (IMP)w_storeop_req, &o_storeop_req);
        n += hook("SSDevice", "storeFrontIdentifier", (IMP)w_dev_sf, &o_dev_sf);
        n += hook("SSAccount", "storeFrontIdentifier", (IMP)w_acct_sf, &o_acct_sf);
        n += hook("NSMutableURLRequest", "setValue:forHTTPHeaderField:", (IMP)w_set_hdr, &o_set_hdr);
        n += hook("NSMutableURLRequest", "addValue:forHTTPHeaderField:", (IMP)w_add_hdr, &o_add_hdr);
        n += hook("ISURLOperation", "_isTrustExtendedValidation:", (IMP)w_ev, &o_ev);
        n += hook("ISDevice", "checkCapabilities:withMismatches:", (IMP)w_caps, &o_caps);
        if (R.trustSetDate && R.sha256 && g_bag_date)
            n += hook("ISCertificate", "setCertificateData:", (IMP)w_set_cert, &o_set_cert);
        g_done_store = 1;
        syslog(LOG_NOTICE, "skeuse_appstore: %d of 11 store hooks installed", n);
    }
    if (g_is_ui && !g_done_proto && R.getClass("NSURLProtocol")) {
        Class base = R.getClass("NSURLProtocol");
        Class c = R.allocPair(base, "SkeuSEStorefrontProtocol", 0);
        if (c) {
            R.addMethod(c, SELN("startLoading"), (IMP)p_start, "v@:");
            R.addMethod(c, SELN("stopLoading"), (IMP)p_stop, "v@:");
            R.regPair(c);
            Class meta = R.metaClass("SkeuSEStorefrontProtocol");
            if (meta) {
                R.addMethod(meta, SELN("canInitWithRequest:"), (IMP)p_canInit, "c@:@");
                R.addMethod(meta, SELN("canonicalRequestForRequest:"), (IMP)p_canonical, "@@:@");
                MSG1(BOOL_, base, "registerClass:", Class, c);
                syslog(LOG_NOTICE, "skeuse_appstore: storefront JS protocol registered");
            }
        }
        g_done_proto = 1;
    }
}

static void on_add_image(const struct mach_header *mh, intptr_t slide) {
    (void)mh; (void)slide;
    if (!g_done_store || (g_is_ui && !g_done_proto)) try_install();
}

__attribute__((constructor))
static void skeuse_appstore_init(void) {
    const char *(*getprogname_)(void) = (const char *(*)(void))dlsym(RTLD_DEFAULT, "getprogname");
    const char *me = getprogname_ ? getprogname_() : NULL;
    if (!me) return;
    int ui = !strcmp(me, "AppStore") || !strcmp(me, "MobileStore");
    if (!ui && strcmp(me, "itunesstored")) return;
    int (*open_)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
    if (!open_) return;
    extern int skeuse_enh_disabled(const char *key, const char *tmp_off);
    if (skeuse_enh_disabled("appstore", OFF_PATH)) return;

    static const struct { void **p; const char *n; } sym[] = {
        { (void **)&R.getClass, "objc_getClass" }, { (void **)&R.sel, "sel_registerName" },
        { (void **)&R.inst, "class_getInstanceMethod" }, { (void **)&R.setImp, "method_setImplementation" },
        { (void **)&R.getImp, "method_getImplementation" },
        { (void **)&R.allocPair, "objc_allocateClassPair" }, { (void **)&R.regPair, "objc_registerClassPair" },
        { (void **)&R.addMethod, "class_addMethod" }, { (void **)&R.metaClass, "objc_getMetaClass" },
        { (void **)&R.getIvar, "class_getInstanceVariable" }, { (void **)&R.ivarOffset, "ivar_getOffset" },
        { (void **)&R.msg, "objc_msgSend" },
        { (void **)&C.Equal, "CFEqual" }, { (void **)&C.StringCompare, "CFStringCompare" },
        { (void **)&C.StringCreateMutableCopy, "CFStringCreateMutableCopy" },
        { (void **)&C.StringCreateWithFormat, "CFStringCreateWithFormat" }, { (void **)&C.StringFind, "CFStringFind" },
        { (void **)&C.StringGetLength, "CFStringGetLength" },
        { (void **)&C.StringGetCharacterAtIndex, "CFStringGetCharacterAtIndex" },
        { (void **)&C.StringReplace, "CFStringReplace" }, { (void **)&C.StringGetTypeID, "CFStringGetTypeID" },
        { (void **)&C.StringCreateWithCString, "CFStringCreateWithCString" },
        { (void **)&C.URLCreateWithString, "CFURLCreateWithString" },
        { (void **)&C.ArrayGetTypeID, "CFArrayGetTypeID" }, { (void **)&C.ArrayGetCount, "CFArrayGetCount" },
        { (void **)&C.ArrayGetValueAtIndex, "CFArrayGetValueAtIndex" }, { (void **)&C.ArrayCreate, "CFArrayCreate" },
        { (void **)&C.DataGetTypeID, "CFDataGetTypeID" }, { (void **)&C.DataGetLength, "CFDataGetLength" },
        { (void **)&C.DataGetBytePtr, "CFDataGetBytePtr" },
        { (void **)&C.DataCreateWithBytesNoCopy, "CFDataCreateWithBytesNoCopy" },
        { (void **)&C.DateCreate, "CFDateCreate" }, { (void **)&C.ArrayCallBacks, "kCFTypeArrayCallBacks" },
    };
    for (unsigned i = 0; i < sizeof sym / sizeof *sym; i++)
        if (!(*sym[i].p = dlsym(RTLD_DEFAULT, sym[i].n))) return;
    CFAllocatorRef *anull = (CFAllocatorRef *)dlsym(RTLD_DEFAULT, "kCFAllocatorNull");
    if (!anull) return;
    C.AllocatorNull = *anull;
    for (int i = 0; i < S_COUNT; i++)
        if (!(S[i] = C.StringCreateWithCString(NULL, kStr[i], kCFStringEncodingUTF8))) return;
    g_bag_date = C.DateCreate(NULL, 504921600.0);
    g_is_ui = ui;
    try_install();
    _dyld_register_func_for_add_image(on_add_image);
}
