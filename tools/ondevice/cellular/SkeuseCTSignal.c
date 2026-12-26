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

typedef void *xo;
static dispatch_queue_t queue;
static xo active;
static unsigned generation;
static unsigned delay = 1;
static void retry(void);
static unsigned dataGeneration;

// SpringBoard can start before CommCenter. Its shared CT getter can then
// keep returning NULL even after registration and a successful data attach.
static void ignoreEvent(void) {}

static CFDictionaryRef copyCurrentData(void) {
    typedef struct { int domain, code; } Result;
    void *(*create)(void *, void (*)(void), void *) =
        dlsym(RTLD_DEFAULT, "_CTServerConnectionCreate");
    Result (*readData)(void *, int, CFDictionaryRef *) =
        dlsym(RTLD_DEFAULT, "_CTServerConnectionCopyDataStatus");
    if (!create || !readData)
        return NULL;
    void *connection = create(NULL, ignoreEvent, NULL);
    if (!connection)
        return NULL;
    CFDictionaryRef info = NULL;
    Result result = readData(connection, 0, &info);
    CFRelease(connection);
    if (result.domain || result.code) {
        if (info)
            CFRelease(info);
        return NULL;
    }
    return info;
}

// SpringBoard periodically resets the modem type and calls its parser with
// nil to re-read shared CT state. After early startup that lookup can fail
// even while a separate connection reports an active bearer. Keep one
// main-thread snapshot and let the native parser handle all indicator values.
typedef int (*DataParser)(void *, void *, CFDictionaryRef);
static DataParser nativeParser;
static int (*onMainThread)(void);
static CFTypeRef (*retainInfo)(CFTypeRef);
static CFDictionaryRef latestData;

static void clearData(void) {
    if (latestData)
        CFRelease(latestData);
    latestData = NULL;
}

static int parseData(void *manager, void *selector, CFDictionaryRef info) {
    if (onMainThread()) {
        if (!info)
            info = latestData;
        else if (info != latestData) {
            CFDictionaryRef next = retainInfo(info);
            clearData();
            latestData = next;
        }
    }
    return nativeParser(manager, selector, info);
}

static void installParser(void *method) {
    if (nativeParser)
        return;
    const char *(*encoding)(void *) = dlsym(RTLD_DEFAULT, "method_getTypeEncoding");
    DataParser (*replace)(void *, DataParser) = dlsym(RTLD_DEFAULT, "method_setImplementation");
    onMainThread = dlsym(RTLD_DEFAULT, "pthread_main_np");
    retainInfo = dlsym(RTLD_DEFAULT, "CFRetain");
    if (!encoding || !replace || !onMainThread || !retainInfo)
        return;
    const char *types = encoding(method);
    if (types && !strcmp(types, "i12@0:4@8"))
        nativeParser = replace(method, parseData);
}

// Posting the notification alone leaves the cold-start cache empty. Let
// SpringBoard interpret the carrier's indicator and overrides on its UI thread.
static void updateDisplay(CFDictionaryRef info) {
    void *(*getClass)(const char *) = dlsym(RTLD_DEFAULT, "objc_getClass");
    void *(*selector)(const char *) = dlsym(RTLD_DEFAULT, "sel_registerName");
    void *(*instanceMethod)(void *, void *) = dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
    void *(*classMethod)(void *, void *) = dlsym(RTLD_DEFAULT, "class_getClassMethod");
    void *send = dlsym(RTLD_DEFAULT, "objc_msgSend");
    if (!getClass || !selector || !instanceMethod || !classMethod || !send)
        return;
    void *cls = getClass("SBTelephonyManager");
    void *shared = selector("sharedTelephonyManager");
    void *update = selector("_updateModemDataConnectionTypeWithCTInfo:");
    void *post = selector("_postDataConnectionTypeChanged");
    void *type = selector("dataConnectionType");
    if (!cls || !classMethod(cls, shared) || !instanceMethod(cls, update) ||
        !instanceMethod(cls, post) || !instanceMethod(cls, type))
        return;
    void *manager = ((void *(*)(void *, void *))send)(cls, shared);
    if (!manager)
        return;
    installParser(instanceMethod(cls, update));
    ((DataParser)send)(manager, update, info);
    ((void (*)(void *, void *))send)(manager, post);
    // The getter also resolves deferred cellular indicator visibility.
    (void)((int (*)(void *, void *))send)(manager, type);
}

// A data notification can precede the new packet state. Coalesce bursts and
// read the current indicator off the UI thread after the transition settles.
static void refreshData(CFStringRef key, CFDictionaryRef (*copyStatus)(void)) {
    if (!key || !copyStatus)
        return;
    unsigned token = ++dataGeneration;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), queue, ^{
      if (token != dataGeneration)
          return;
      dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), ^{
        CFDictionaryRef info = copyCurrentData();
        // Keep the legacy lookup on the worker even when the fresh read succeeds.
        CFDictionaryRef shared = copyStatus();
        if (!info)
            info = shared;
        else if (shared)
            CFRelease(shared);
        dispatch_async(queue, ^{
          if (token != dataGeneration || !info || CFGetTypeID(info) != CFDictionaryGetTypeID()) {
              if (info)
                  CFRelease(info);
              if (token == dataGeneration)
                  dispatch_async(dispatch_get_main_queue(), ^{ clearData(); });
              return;
          }
          dispatch_async(dispatch_get_main_queue(), ^{
            CFNotificationCenterPostNotification(CFNotificationCenterGetLocalCenter(), key, NULL, info, true);
            updateDisplay(info);
            CFRelease(info);
          });
        });
      });
    });
}

static int subscribe(void) {
    static void *ct, *x;
    if (!ct)
        ct = dlopen("/System/Library/Frameworks/CoreTelephony.framework/CoreTelephony",
                    RTLD_NOLOAD | RTLD_NOW);
    if (!ct)
        return 1;
    CFStringRef *sig = dlsym(ct, "kCTIndicatorsSignalStrengthNotification");
    CFStringRef *cell = dlsym(ct, "kCTRegistrationCellChangedNotification");
    CFStringRef *reg = dlsym(ct, "kCTRegistrationStatusChangedNotification");
    CFStringRef *name = dlsym(ct, "kCTRegistrationOperatorNameChangedNotification");
    CFStringRef *dataStatus = dlsym(ct, "kCTRegistrationDataStatusChangedNotification");
    CFDictionaryRef (*copyData)(void) = dlsym(ct, "CTRegistrationCopyDataStatus");
    CFStringRef *statusKey = dlsym(ct, "kCTRegistrationStatus");
    CFStringRef (*readStatus)(void) = dlsym(ct, "CTRegistrationGetStatus");
    if (!reg || !name || !statusKey || !readStatus || !*reg || !*name || !*statusKey)
        return 1;
    if (!sig || !cell || !*sig || !*cell)
        return 1;
    CFTypeRef (*decode)(xo) = dlsym(RTLD_DEFAULT, "_CFXPCCreateCFObjectFromXPCObject");
    if (!x)
        x = dlopen("/usr/lib/libSystem.B.dylib", RTLD_NOW);
#define FN(type, n, ...)                                                                                     \
    type (*n)(__VA_ARGS__) = dlsym(x, #n);                                                                   \
    if (!n)                                                                                                  \
    return 2
    FN(xo, xpc_connection_create_mach_service, const char *, void *, unsigned long long);
    FN(void, xpc_connection_set_event_handler, xo, void *);
    FN(void, xpc_connection_cancel, xo);
    FN(void, xpc_connection_resume, xo);
    FN(xo, xpc_dictionary_create, void *, void *, unsigned long);
    FN(void, xpc_dictionary_set_string, xo, const char *, const char *);
    FN(void, xpc_dictionary_set_int64, xo, const char *, int64_t);
    FN(int64_t, xpc_dictionary_get_int64, xo, const char *);
    FN(xo, xpc_dictionary_get_value, xo, const char *);
    FN(xo, xpc_get_type, xo);
    FN(void, xpc_connection_send_message, xo, xo);
    FN(void, xpc_release, xo);
    if (!decode)
        return 2;
    xo tmp = xpc_dictionary_create(NULL, NULL, 0);
    if (!tmp)
        return 2;
    xo dict = xpc_get_type(tmp);
    xpc_release(tmp);
    const char *service = "com.apple.commcenter.xpc";

    xo c = xpc_connection_create_mach_service(service, queue, 0);
    if (!c)
        return 3;
    active = c;
    ++generation;
    xpc_connection_set_event_handler(c, ^(xo e) {
      if (active != c)
          return;
      if (xpc_get_type(e) != dict) {
          active = NULL;
          dispatch_async(dispatch_get_main_queue(), ^{ clearData(); });
          ++dataGeneration;
          ++generation;
          xpc_connection_cancel(c);
          xpc_release(c);
          retry();
          return;
      }
      delay = 1;
      int64_t id = xpc_dictionary_get_int64(e, "kNotificationEvent");
      if (id == 47) {
          ++generation;
          // Registration may finish after the route was published at boot.
          refreshData(dataStatus ? *dataStatus : NULL, copyData);
      }
      CFStringRef key;
      switch (id) {
      case 16: key = *sig; break;
      case 43: key = *cell; break;
      case 45: key = *name; break;
      case 47: key = *reg; break;
      case 55:
          refreshData(dataStatus ? *dataStatus : NULL, copyData);
          return;
      default: return;
      }
      if (!key)
          return;
      xo data = xpc_dictionary_get_value(e, "kNotificationDict");
      if (!data || xpc_get_type(data) != dict)
          return;
      CFTypeRef fields = decode(data);
      if (!fields)
          return;
      if (CFGetTypeID(fields) != CFDictionaryGetTypeID()) {
          CFRelease(fields);
          return;
      }
      dispatch_async(dispatch_get_main_queue(), ^{
        CFNotificationCenterPostNotification(CFNotificationCenterGetLocalCenter(), key, NULL,
                                             (CFDictionaryRef)fields, true);
        CFRelease(fields);
      });
    });
    xpc_connection_resume(c);
    xo who = xpc_dictionary_create(NULL, NULL, 0);
    xpc_dictionary_set_string(who, "kRequest", "kWhois");
    xpc_dictionary_set_string(who, "kProgName", "SkeuseCTSignal");
    xpc_connection_send_message(c, who);
    xpc_release(who);
    // iOS 10 wire IDs for signal, cell, registration and operator name.
    // Registration data status is event 55 on iOS 10 and event 48 on iOS 6.
    // Preserve the carrier's indicator and override fields verbatim.
    const int ids[] = {16, 43, 47, 45, 55};
    for (unsigned i = 0; i < sizeof(ids) / sizeof(*ids); i++) {
        xo m = xpc_dictionary_create(NULL, NULL, 0);
        xpc_dictionary_set_string(m, "kRequest", "kRegisterNotification");
        xpc_dictionary_set_int64(m, "kEvent", ids[i]);
        xpc_connection_send_message(c, m);
        xpc_release(m);
    }
    // The packet route can change without a matching registration event.
    // Register once per SpringBoard process, including across CT reconnects.
    static int watching;
    if (!watching && dataStatus && *dataStatus && copyData) {
        int token;
        uint32_t (*watch)(const char *, int *, dispatch_queue_t, void (^)(int)) =
            dlsym(x, "notify_register_dispatch");
        if (watch)
            watching = watch("com.apple.system.config.network_change", &token, queue, ^(int unused) {
              (void)unused;
              refreshData(*dataStatus, copyData);
            }) == 0;
    }
    // Recover an already registered network if check-in raced the subscription.
    unsigned token = generation;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), queue, ^{
      if (token != generation)
          return;
      dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), ^{
        CFStringRef state = readStatus();
        if (!state || !(CFEqual(state, CFSTR("kCTRegistrationStatusRegisteredHome")) ||
                        CFEqual(state, CFSTR("kCTRegistrationStatusRegisteredRoaming"))))
            return;
        CFDictionaryRef info =
            CFDictionaryCreate(NULL, (const void **)statusKey, (const void **)&state, 1,
                               &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        if (!info)
            return;
        dispatch_async(queue, ^{
          if (token != generation) {
              CFRelease(info);
              return;
          }
          // Keep the same ordering when we recover a missed registration.
          refreshData(dataStatus ? *dataStatus : NULL, copyData);
          dispatch_async(dispatch_get_main_queue(), ^{
            CFNotificationCenterPostNotification(CFNotificationCenterGetLocalCenter(), *reg, NULL, info,
                                                 true);
            CFRelease(info);
          });
        });
      });
    });
    return 0;
}
// Only this serial queue owns the connection and the retry timer.
static void retry(void) {
    unsigned seconds = delay;
    if (delay < 8)
        delay *= 2;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, seconds * NSEC_PER_SEC), queue, ^{
      if (!active && subscribe())
          retry();
    });
}
__attribute__((constructor)) static void install(void) {
    if (kCFCoreFoundationVersionNumber >= 800 || strcmp(getprogname(), "SpringBoard"))
        return;
    queue = dispatch_queue_create("org.skeuse.signal", NULL);
    if (queue)
        dispatch_async(queue, ^{
          retry();
        });
}
