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
/* Standalone, opt-in iOS 6 Internet context client. No changes to APNs,
 * radio selection, cellular data preferences or roaming policy. */
#include "cellular_abi.h"
#include "data_retry.h"

typedef CFTypeRef CFArrayRef, CFRunLoopRef, CFRunLoopSourceRef;
typedef void *CFMutableStringRef;
typedef unsigned char Boolean;
typedef long CFIndex;
typedef struct { long location, length; } CFRange;
extern const char kCFTypeArrayCallBacks[];
extern CFTypeRef kCFBooleanTrue;
extern CFStringRef kCFRunLoopDefaultMode;
extern CFArrayRef CFArrayCreate(CFAllocatorRef, const void **, CFIndex, const void *);
extern CFIndex CFArrayGetCount(CFArrayRef);
extern CFTypeRef CFArrayGetValueAtIndex(CFArrayRef, CFIndex);
extern CFMutableStringRef CFStringCreateMutableCopy(CFAllocatorRef, CFIndex, CFStringRef);
extern void CFStringReplace(CFMutableStringRef, CFRange, CFStringRef);
extern Boolean CFNumberGetValue(CFNumberRef, int, void *);
extern CFRunLoopRef CFRunLoopGetCurrent(void);
extern void CFRunLoopAddSource(CFRunLoopRef, CFRunLoopSourceRef, CFStringRef);
extern int CFRunLoopRunInMode(CFStringRef, double, Boolean);
extern double CFAbsoluteTimeGetCurrent(void);
extern int printf(const char *, ...);
extern void (*signal(int, void (*)(int)))(int);
enum { SIGTERM = 15, SIGINT = 2, kCFNumberIntType = 9 };

typedef CFTypeRef Store;
extern Store SCDynamicStoreCreate(CFAllocatorRef, CFStringRef,
    void (*)(Store, CFArrayRef, void *), void *);
extern CFArrayRef SCDynamicStoreCopyKeyList(Store, CFStringRef);
extern CFTypeRef SCDynamicStoreCopyValue(Store, CFStringRef);
extern Boolean SCDynamicStoreSetNotificationKeys(Store, CFArrayRef, CFArrayRef);
extern CFRunLoopSourceRef SCDynamicStoreCreateRunLoopSource(CFAllocatorRef, Store, CFIndex);

typedef void *Obj;
extern Obj xpc_connection_create_mach_service(const char *, void *, uint64_t);
extern void xpc_connection_set_event_handler(Obj, void (^)(Obj));
extern void xpc_connection_resume(Obj);
extern void xpc_connection_send_message(Obj, Obj);
extern Obj xpc_connection_send_message_with_reply_sync(Obj, Obj);
extern Obj xpc_dictionary_create(void *, void *, size_t);
extern void xpc_dictionary_set_string(Obj, const char *, const char *);
extern void xpc_dictionary_set_int64(Obj, const char *, int64_t);
extern const char *xpc_dictionary_get_string(Obj, const char *);
extern Obj xpc_dictionary_get_value(Obj, const char *);
extern int64_t xpc_dictionary_get_int64(Obj, const char *);
extern Obj xpc_get_type(Obj);
extern void xpc_release(Obj);

static Obj client;
static volatile int stop;
static void terminate(int sig) { (void)sig; stop = 1; }
// Wake the run loop. Reconcile all settings together in main.
static void changed(Store s, CFArrayRef keys, void *ctx) {
    (void)s; (void)keys; (void)ctx;
}

static Obj message(const char *request) {
    Obj m = xpc_dictionary_create(NULL, NULL, 0);
    xpc_dictionary_set_string(m, "kRequest", request);
    xpc_dictionary_set_string(m, "kProgName", "skeuse_data");
    return m;
}

static Obj packet(const char *request) {
    Obj m = message(request);
    // This spelling and integer status are part of the CoreTelephony wire format.
    xpc_dictionary_set_int64(m, "kPacketContextIdentifer", 0);

    Obj reply = xpc_connection_send_message_with_reply_sync(client, m);
    if (reply && (xpc_get_type(reply) != xpc_get_type(m) ||
                  xpc_dictionary_get_value(reply, "error"))) {
        xpc_release(reply);
        reply = NULL;
    }
    xpc_release(m);
    return reply;
}

static int connectCT(void) {
    client = xpc_connection_create_mach_service("com.apple.commcenter.xpc", NULL, 0);
    if (!client) return 0;
    xpc_connection_set_event_handler(client, ^(Obj event) { (void)event; });
    xpc_connection_resume(client);
    Obj who = message("kWhois");
    xpc_connection_send_message(client, who);
    xpc_release(who);
    Obj reply = packet("kPacketContextName");
    if (!reply) return 0;
    const char *name = xpc_dictionary_get_string(reply, "kPacketContextName");
    int match = name && !strcmp(name, "pdp_ip0");
    xpc_release(reply);
    return match;
}

static int getActive(int *active) {
    Obj r = packet("kPacketGetActiveById");
    if (!r) return 0;
    Obj value = xpc_dictionary_get_value(r, "kPacketStatus");
    int valid = value && xpc_get_type(value) == dlsym(RTLD_DEFAULT, "_xpc_type_int64");
    *active = xpc_dictionary_get_int64(r, "kPacketStatus") != 0;
    xpc_release(r);
    return valid;
}

// iOS 6 sends this command one-way. Only a subsequent status query
// can confirm that the modem actually activated the context.
static void setActive(int enable) {
    Obj m = message("kPacketSetActiveById");
    xpc_dictionary_set_int64(m, "kPacketContextIdentifer", 0);
    xpc_dictionary_set_int64(m, "kPacketStatus", enable);
    xpc_connection_send_message(client, m);
    xpc_release(m);
}

static int flag(Store store, CFStringRef key, CFStringRef field) {
    CFTypeRef dict = SCDynamicStoreCopyValue(store, key);
    if (!dict) return 0;
    CFTypeRef value = CFGetTypeID(dict) == CFDictionaryGetTypeID() ?
        CFDictionaryGetValue(dict, field) : NULL;
    int n = 0;
    if (value && CFGetTypeID(value) == CFNumberGetTypeID())
        CFNumberGetValue(value, kCFNumberIntType, &n);
    else if (value == kCFBooleanTrue) n = 1;
    CFRelease(dict);
    return n == 1;
}

#define SERVICES CFSTR("State:/Network/Service/[^/]+/com[.]apple[.]CommCenter$")
// A link-local IPv6 address alone does not provide a Wi-Fi route.
static int wifiPrimaryV6(Store store) {
    CFTypeRef state = SCDynamicStoreCopyValue(store, CFSTR("State:/Network/Global/IPv6"));
    if (!state) return 0;
    CFTypeRef iface = CFGetTypeID(state) == CFDictionaryGetTypeID() ?
        CFDictionaryGetValue(state, CFSTR("PrimaryInterface")) : NULL;
    int wifi = iface && CFEqual(iface, CFSTR("en0"));
    CFRelease(state);
    return wifi;
}

static int wanted(Store store) {
    CFTypeRef wifi = SCDynamicStoreCopyValue(store, CFSTR("State:/Network/Interface/en0/IPv4"));
    if (wifi) { CFRelease(wifi); return 0; }
    if (wifiPrimaryV6(store)) return 0;
    CFArrayRef keys = SCDynamicStoreCopyKeyList(store, SERVICES);
    if (!keys) return 0;
    int allowed = 0;
    for (CFIndex i = 0; i < CFArrayGetCount(keys) && !allowed; ++i) {
        CFStringRef key = CFArrayGetValueAtIndex(keys, i);
        CFMutableStringRef setup = CFStringCreateMutableCopy(NULL, 0, key);
        if (!setup) break;
        CFStringReplace(setup, (CFRange){0, 5}, CFSTR("Setup"));
        allowed = flag(store, setup, CFSTR("AllowNetworkAccess")) &&
                  flag(store, key, CFSTR("Available"));
        CFRelease(setup);
    }
    CFRelease(keys);
    return allowed;
}

int main(int argc, char **argv) {
    int check = argc == 2 && !strcmp(argv[1], "--check");
    if (!check && !(argc == 2 && !strcmp(argv[1], "--run"))) return 2;
    signal(SIGTERM, terminate);
    signal(SIGINT, terminate);
    Store store = SCDynamicStoreCreate(NULL, CFSTR("SkeuseData"), changed, NULL);
    if (!store || (check && !connectCT())) return 3;
    if (check) {
        int active = 0;
        if (!getActive(&active)) return 4;
        printf("eligible=%d active=%d\n", wanted(store), active);
        return 0;
    }
    const void *patterns[] = {
        SERVICES,
        CFSTR("Setup:/Network/Service/[^/]+/com[.]apple[.]CommCenter$"),
        CFSTR("State:/Network/Interface/en0/IPv4$"),
        CFSTR("State:/Network/Global/IPv6$"),
        CFSTR("State:/Network/Interface/pdp_ip0/IPv4$")
    };
    CFArrayRef list = CFArrayCreate(NULL, patterns, sizeof(patterns) / sizeof(patterns[0]),
                                    &kCFTypeArrayCallBacks);
    if (!list) return 5;
    Boolean watching = SCDynamicStoreSetNotificationKeys(store, NULL, list);
    CFRelease(list);
    if (!watching) return 5;
    CFRunLoopSourceRef source = SCDynamicStoreCreateRunLoopSource(NULL, store, 0);
    if (!source) return 6;
    CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
    CFRelease(source);
    int owned = 0, rc = 0;
    DataRetry retry = {0};
    while (!stop) {
        int want = wanted(store);
        if (!want) {
            if (owned) setActive(0);
            owned = 0;
            retry = (DataRetry){0};
        } else {
            // launchd can start us before CommCenter has checked in.
            if (!client && !connectCT()) return 3;
            int active = 0;
            if (!getActive(&active)) { rc = 8; break; }
            if (shouldActivate(&retry, active, CFAbsoluteTimeGetCurrent())) {
                setActive(1);
                owned = 1;
            }
        }
        double wait = 5;
        if (retry.delay) {
            double remaining = retry.last + retry.delay - CFAbsoluteTimeGetCurrent();
            if (remaining > 0 && remaining < wait) wait = remaining;
        }
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, wait, true);
    }
    if (owned) setActive(0);
    return rc;
}
