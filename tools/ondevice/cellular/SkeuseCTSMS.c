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

typedef void *xpc_object_t;

#ifdef SKEUSE_SMS_DEBUG
enum {
    O_WRONLY = 0x0001,
    O_NONBLOCK = 0x0004,
    O_APPEND = 0x0008,
    O_NOFOLLOW = 0x0100,
    O_CREAT = 0x0200,
};

extern int open(const char *, int, ...);
extern int close(int);
extern int write(int, const void *, unsigned long);
extern int getpid(void);
extern int snprintf(char *, unsigned long, const char *, ...);

#endif

/* Match by event, never by an offset across unrelated wire IDs. */
static const int events[] = { 32, 33, 34, 24, 30, 31 };
enum { EVENT_COUNT = sizeof(events) / sizeof(events[0]) };

static const char *names[EVENT_COUNT] = {
    "kCTMessageSentNotification",
    "kCTMessageSendErrorNotification",
    "kCTMessageSendProgressNotification",
    "kCTSMSMessageReceivedNotification",
    "kCTMessageReceivedNotification",
    "kCTMessageReceiveDeferredNotification",
};

static CFStringRef outputs[EVENT_COUNT];
static CFStringRef messageID;

static int index_for(int64_t id)
{
    for (int i = 0; i < EVENT_COUNT; ++i) {
        if (events[i] == id)
            return i;
    }

    return -1;
}

static int prepare(void)
{
    void *lib = dlopen(
        "/System/Library/Frameworks/CoreTelephony.framework/CoreTelephony",
        RTLD_NOW | RTLD_NOLOAD);
    if (!lib)
        return 1;

    CFStringRef *key = dlsym(lib, "kCTMessageIdKey");
    if (!key || !*key)
        return 2;
    messageID = *key;

    for (int i = 0; i < EVENT_COUNT; ++i) {
        key = dlsym(lib, names[i]);
        if (!key || !*key)
            return 3;
        outputs[i] = *key;
    }

    return 0;
}

#ifdef SKEUSE_SMS_DEBUG
static void trace(const char *state, int event)
{
    int fd = open("/var/mobile/Library/Logs/SkeuseCTSMS.log",
                  O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_NONBLOCK,
                  0600);
    if (fd < 0)
        return;

    char line[96];
    int n = snprintf(line, sizeof(line), "%d %s %d\n", getpid(), state, event);
    if (n > 0 && n < (int)sizeof(line))
        (void)write(fd, line, n);
    close(fd);
}
#else
#define trace(state, event) ((void)0)
#endif

static void deliver(int64_t event, CFDictionaryRef fields)
{
    int idx = index_for(event);
    if (idx < 0)
        return;

    if (!fields || CFGetTypeID(fields) != CFDictionaryGetTypeID()) {
        trace("no-dictionary", (int)event);
        return;
    }

    CFTypeRef value = CFDictionaryGetValue(fields, messageID);
    if (!value) {
        trace("missing-id", (int)event);
        return;
    }

    if (CFGetTypeID(value) != CFNumberGetTypeID() || CFNumberIsFloatType(value)) {
        trace("unexpected-id-type", (int)event);
        return;
    }

    CFNotificationCenterPostNotification(CFNotificationCenterGetLocalCenter(),
                                         outputs[idx], NULL, fields, true);
    trace("posted", (int)event);
}

static xpc_object_t active;
static dispatch_queue_t queue;

static int subscribe(void)
{
    CFTypeRef (*decode)(xpc_object_t) =
        dlsym(RTLD_DEFAULT, "_CFXPCCreateCFObjectFromXPCObject");
    if (!decode)
        return 4;

    void *libsystem = dlopen("/usr/lib/libSystem.B.dylib", RTLD_NOW);

    xpc_object_t (*connection_create)(const char *, void *, unsigned long long) =
        dlsym(libsystem, "xpc_connection_create_mach_service");
    void (*connection_set_event_handler)(xpc_object_t, void *) =
        dlsym(libsystem, "xpc_connection_set_event_handler");
    void (*connection_resume)(xpc_object_t) =
        dlsym(libsystem, "xpc_connection_resume");
    xpc_object_t (*dictionary_create)(void *, void *, unsigned long) =
        dlsym(libsystem, "xpc_dictionary_create");
    void (*dictionary_set_string)(xpc_object_t, const char *, const char *) =
        dlsym(libsystem, "xpc_dictionary_set_string");
    void (*dictionary_set_int64)(xpc_object_t, const char *, int64_t) =
        dlsym(libsystem, "xpc_dictionary_set_int64");
    int64_t (*dictionary_get_int64)(xpc_object_t, const char *) =
        dlsym(libsystem, "xpc_dictionary_get_int64");
    xpc_object_t (*dictionary_get_value)(xpc_object_t, const char *) =
        dlsym(libsystem, "xpc_dictionary_get_value");
    xpc_object_t (*get_type)(xpc_object_t) =
        dlsym(libsystem, "xpc_get_type");
    void (*connection_send_message)(xpc_object_t, xpc_object_t) =
        dlsym(libsystem, "xpc_connection_send_message");
    void (*release)(xpc_object_t) = dlsym(libsystem, "xpc_release");
    void (*connection_cancel)(xpc_object_t) =
        dlsym(libsystem, "xpc_connection_cancel");

    if (!connection_create || !connection_set_event_handler || !connection_resume ||
        !dictionary_create || !dictionary_set_string || !dictionary_set_int64 ||
        !dictionary_get_int64 || !dictionary_get_value || !get_type ||
        !connection_send_message || !release || !connection_cancel)
        return 2;

    xpc_object_t tmp = dictionary_create(NULL, NULL, 0);
    if (!tmp)
        return 3;
    xpc_object_t dictionary_type = get_type(tmp);
    release(tmp);

    xpc_object_t connection =
        connection_create("com.apple.commcenter.xpc", queue, 0);
    if (!connection)
        return 3;
    active = connection;

    connection_set_event_handler(connection, ^(xpc_object_t event) {
        if (active != connection)
            return;

        if (get_type(event) != dictionary_type) {
            trace("disconnect", 0);
            active = NULL;
            connection_cancel(connection);
            release(connection);
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), queue, ^{
                if (!active)
                    subscribe();
            });
            return;
        }

        int64_t id = dictionary_get_int64(event, "kNotificationEvent");
        if (index_for(id) < 0)
            return;

        trace("received", (int)id);
        xpc_object_t data = dictionary_get_value(event, "kNotificationDict");
        CFTypeRef fields = data && get_type(data) == dictionary_type ? decode(data) : NULL;
        dispatch_async(dispatch_get_main_queue(), ^{
            deliver(id, fields);
            if (fields)
                CFRelease(fields);
        });
    });

    connection_resume(connection);

    for (int i = 0; i < EVENT_COUNT; i++) {
        xpc_object_t message = dictionary_create(NULL, NULL, 0);
        dictionary_set_string(message, "kRequest", "kRegisterNotification");
        dictionary_set_int64(message, "kEvent", events[i]);
        connection_send_message(connection, message);
        release(message);
    }

    trace("subscribed-requests", EVENT_COUNT);
    return 0;
}

__attribute__((constructor)) static void start(void)
{
    const char *process = getprogname();
    if (kCFCoreFoundationVersionNumber >= 800 || !process || strcmp(process, "imagent"))
        return;

    int rc = prepare();
    if (rc) {
        trace("prepare-error", rc);
        return;
    }

    queue = dispatch_queue_create("org.skeuse.sms", NULL);
    if (queue) {
        dispatch_async(queue, ^{
            int rc = subscribe();
            if (rc)
                trace("subscribe-error", rc);
        });
    }
}
