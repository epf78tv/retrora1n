/*
 * Skeuse - iOS 6.1.4 on iPhone SE (1st gen, A9).
 * Copyright (C) 2026  KiwiOnGit
 * Co-authored (this file): Pavel Bibichenko
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 */
#include "cellular_abi.h"
typedef struct {
    int domain, code;
} CTResult;
typedef CTResult (*Query)(void *, NSString **);
static Query originalQuery, serving, registration;
static CTResult (*copyBundles)(void *, NSArray **);
static NSString *homeBundle(void *conn) {
    if (!copyBundles)
        return nil;
    NSArray *bundles = nil;
    CTResult r = copyBundles(conn, &bundles);
    [bundles autorelease];
    if (r.domain || r.code || ![bundles isKindOfClass:[NSArray class]] || bundles.count != 1)
        return nil;
    NSDictionary *bundle = [bundles objectAtIndex:0];
    if (![bundle isKindOfClass:[NSDictionary class]])
        return nil;
    NSString *ident = [bundle objectForKey:@"CFBundleIdentifier"];
    if (![ident isKindOfClass:[NSString class]] || ![ident hasPrefix:@"com.apple."])
        return nil;
    NSString *part = [ident substringFromIndex:10];
    if (!part.length || part.length > 80 || ![part isEqual:part.lastPathComponent])
        return nil;
    NSString *dir = [NSString stringWithFormat:@"/System/Library/Carrier Bundles/iPhone/%@.bundle", part];
    NSDictionary *info =
        [NSDictionary dictionaryWithContentsOfFile:[dir stringByAppendingPathComponent:@"Info.plist"]];
    return [ident isEqual:[info objectForKey:@"CFBundleIdentifier"]] ? dir : nil;
}
static NSString *homeDirectoryForNetwork(void *conn) {
    NSString *state = nil;
    CTResult r = registration(conn, &state);
    if (r.domain || r.code || ![state isEqual:@"kCTRegistrationStatusRegisteredHome"])
        return nil;
    NSString *matched = homeBundle(conn);
    if (matched)
        return matched;
    NSString *code = nil;
    r = serving(conn, &code);
    [code autorelease];
    if (r.domain || r.code || ![code isKindOfClass:[NSString class]] ||
        (code.length != 5 && code.length != 6))
        return nil;
    for (NSUInteger i = 0; i < code.length; i++) {
        unichar c = [code characterAtIndex:i];
        if (c < '0' || c > '9')
            return nil;
    }
    return [NSString stringWithFormat:@"/System/Library/Carrier Bundles/iPhone/%@", code];
}
static NSString *fallback(void *conn) {
    NSString *path = [homeDirectoryForNetwork(conn) stringByAppendingPathComponent:@"carrier.plist"];
    if (!path)
        return nil;
    NSString *label = [[NSDictionary dictionaryWithContentsOfFile:path] objectForKey:@"CarrierName"];
    return [label isKindOfClass:[NSString class]] && label.length && label.length <= 32 ? label : nil;
}
static CTResult copyServer(void *conn, NSString **out) {
    CTResult r = originalQuery(conn, out);
    if (!r.domain && !r.code && out && ![*out length]) {
        @autoreleasepool {
            NSString *s = fallback(conn);
            if (s) {
                [*out release];
                *out = [s copy];
            }
        }
    }
    return r;
}
typedef CFStringRef (*CopyName)(CFAllocatorRef);
static CopyName full, localized, brief;
static void *(*create)(void *, void (*)(void), void *);
static void event(void) {}
extern mach_port_t bootstrap_port;
extern kern_return_t bootstrap_look_up(mach_port_t, const char *, mach_port_t *);
static void *sharedConnection(void) {
    static void *conn;
    @synchronized([NSProcessInfo class]) {
        if (!conn) {
            mach_port_t service = MACH_PORT_NULL;
            if (bootstrap_look_up(bootstrap_port, "com.apple.commcenter.xpc", &service))
                return NULL;
            mach_port_deallocate(mach_task_self(), service);
            conn = create(NULL, event, NULL);
        }
    }
    return conn;
}

NSString *currentCarrierVersion(void) {
    void *conn = sharedConnection();
    if (!conn || !copyBundles)
        return nil;
    NSString *dir = homeDirectoryForNetwork(conn);
    if (!dir)
        return nil;
    NSDictionary *info =
        [NSDictionary dictionaryWithContentsOfFile:[dir stringByAppendingPathComponent:@"Info.plist"]];
    NSString *ident = [info objectForKey:@"CFBundleIdentifier"];
    if (!ident.length)
        return nil;
    NSArray *list = nil;
    CTResult r = copyBundles(conn, &list);
    [list autorelease];
    if (r.domain || r.code || ![list isKindOfClass:[NSArray class]])
        return nil;
    for (NSDictionary *bundle in list) {
        if (![bundle isKindOfClass:[NSDictionary class]] ||
            ![ident isEqual:[bundle objectForKey:@"CFBundleIdentifier"]])
            continue;
        NSString *version = [bundle objectForKey:@"CFBundleVersion"];
        NSString *name =
            [[NSDictionary dictionaryWithContentsOfFile:[dir stringByAppendingPathComponent:@"carrier.plist"]]
                objectForKey:@"CarrierName"];
        if ([version isKindOfClass:[NSString class]] && version.length &&
            [name isKindOfClass:[NSString class]] && name.length)
            return [NSString stringWithFormat:@"%@ %@", name, version];
    }
    return nil;
}
static id (*nativeVersion)(id, SEL, id);
static id version(id self, SEL cmd, id spec) {
    CFPropertyListRef configured =
        CFPreferencesCopyAppValue(CFSTR("CarrierName"), CFSTR("com.apple.carrier"));
    if (configured)
        CFRelease(configured);
    else {
        NSString *s = currentCarrierVersion();
        if (s)
            return s;
    }
    return nativeVersion(self, cmd, spec);
}
static CFStringRef copy(CopyName fn, CFAllocatorRef alloc) {
    CFStringRef orig = fn(alloc);
    if (orig && CFStringGetLength(orig))
        return orig;
    @autoreleasepool {
        void *conn = sharedConnection();
        if (conn) {
            NSString *label = fallback(conn);
            if (label) {
                CFStringRef replacement = CFStringCreateCopy(alloc, (CFStringRef)label);
                if (replacement) {
                    if (orig)
                        CFRelease(orig);
                    return replacement;
                }
            }
        }
    }
    return orig;
}
#define WRAP(n)                                                                                              \
    static CFStringRef n##Name(CFAllocatorRef a) { return copy(n, a); }
WRAP(full)
WRAP(localized)
WRAP(brief)
static const struct {
    const char *sym;
    void *replacement;
} kRebinds[] = {{"_CTRegistrationCopyOperatorName", fullName},
                {"_CTRegistrationCopyLocalizedOperatorName", localizedName},
                {"_CTRegistrationCopyAbbreviatedOperatorName", briefName},
                {"__CTServerConnectionCopyOperatorName", copyServer}};
static unsigned rebind_image(const struct mach_header *mh, intptr_t slide) {
    const uint8_t *p = (const uint8_t *)mh;
    if (!p || ((const uint32_t *)p)[0] != 0xfeedfaceu)
        return 0; /* 32-bit MH_MAGIC only */
    uint32_t ncmds = ((const uint32_t *)p)[4];
    const uint8_t *c = p + 28;
    const uint32_t *symtab = NULL, *dysym = NULL;
    uint32_t le_vm = 0, le_fo = 0;
    int have_le = 0;
    for (uint32_t i = 0; i < ncmds; i++, c += ((const uint32_t *)c)[1]) {
        const uint32_t *w = (const uint32_t *)c;
        if (w[0] == 2)
            symtab = w; /* LC_SYMTAB */
        else if (w[0] == 0xb)
            dysym = w; /* LC_DYSYMTAB */
        else if (w[0] == 1 && !memcmp(c + 8, "__LINKEDIT", 11)) {
            le_vm = w[6];
            le_fo = w[8];
            have_le = 1;
        }
    }
    if (!symtab || !dysym || !have_le)
        return 0;
    uintptr_t le = (uintptr_t)le_vm + (uintptr_t)slide - le_fo;
    const uint32_t *ind = (const uint32_t *)(le + dysym[14]);
    uint32_t nind = dysym[15], nsyms = symtab[3];
    const uint8_t *nl = (const uint8_t *)(le + symtab[2]);
    const char *str = (const char *)(le + symtab[4]);
    unsigned count = 0;
    c = p + 28;
    for (uint32_t i = 0; i < ncmds; i++, c += ((const uint32_t *)c)[1]) {
        const uint32_t *w = (const uint32_t *)c;
        if (w[0] != 1)
            continue;                                     /* LC_SEGMENT */
        const uint32_t *sec = w + 14;                     /* 56-byte segment_command */
        for (uint32_t k = 0; k < w[12]; k++, sec += 17) { /* 68-byte section */
            uint32_t type = sec[14] & 0xffu;
            if (type != 6u && type != 7u)
                continue; /* NON_LAZY / LAZY_SYMBOL_POINTERS */
            volatile uint32_t *slots = (volatile uint32_t *)((uintptr_t)sec[8] + (uintptr_t)slide);
            for (uint32_t j = 0; j < sec[9] / 4u; j++) {
                uint32_t si = sec[15] + j;
                if (si >= nind)
                    break;
                uint32_t idx = ind[si];
                if ((idx & 0xc0000000u) || idx >= nsyms)
                    continue; /* LOCAL / ABS */
                const char *name = str + *(const uint32_t *)(nl + 12u * idx);
                for (unsigned r = 0; r < sizeof(kRebinds) / sizeof(kRebinds[0]); r++) {
                    if (!strcmp(name, kRebinds[r].sym)) {
                        slots[j] = (uint32_t)(uintptr_t)kRebinds[r].replacement;
                        count++;
                        break;
                    }
                }
            }
        }
    }
    return count;
}
__attribute__((constructor)) static void install(void) {
    if (kCFCoreFoundationVersionNumber >= 800)
        return;
    void *ct =
        dlopen("/System/Library/Frameworks/CoreTelephony.framework/CoreTelephony", RTLD_NOLOAD | RTLD_NOW);
    if (!ct)
        return;
    serving = dlsym(ct, "_CTServerConnectionCopyServingPLMN");
    registration = dlsym(ct, "_CTServerConnectionGetRegistrationStatus");
    originalQuery = dlsym(ct, "_CTServerConnectionCopyOperatorName");
    create = dlsym(ct, "_CTServerConnectionCreate");
    full = dlsym(ct, "CTRegistrationCopyOperatorName");
    localized = dlsym(ct, "CTRegistrationCopyLocalizedOperatorName");
    brief = dlsym(ct, "CTRegistrationCopyAbbreviatedOperatorName");
    if (!serving || !registration || !create || !originalQuery || !full || !localized || !brief)
        return;
    copyBundles = dlsym(ct, "_CTServerConnectionCopyCarrierBundleInfoArray");
    if (!strcmp(getprogname(), "Preferences")) {
        Method m =
            class_getInstanceMethod(objc_getClass("AboutController"), sel_registerName("_carrierVersion:"));
        if (m && !strcmp(method_getTypeEncoding(m), "@12@0:4@8"))
            nativeVersion = (void *)method_setImplementation(m, (IMP)version);
    }
    rebind_image(_dyld_get_image_header(0), _dyld_get_image_vmaddr_slide(0));
}
