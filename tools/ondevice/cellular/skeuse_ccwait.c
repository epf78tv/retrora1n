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
#include <mach/mach.h>
#include <notify.h>
#include <unistd.h>
#include <stdint.h>
#include <string.h>

extern mach_port_t bootstrap_port;
extern kern_return_t bootstrap_look_up(mach_port_t, const char *, mach_port_t *);

// HideUntilCheckIn keeps this endpoint hidden until CommCenter checks in.
static int sms_ready(void) {
    mach_port_t port = MACH_PORT_NULL;
    if (bootstrap_look_up(bootstrap_port, "com.apple.commcenter.xpc", &port) ||
        !MACH_PORT_VALID(port)) return 1;
    mach_port_deallocate(mach_task_self(), port);
    return 0;
}

static int read_state(int token, uint64_t expected) {
    uint64_t state;
    return notify_get_state(token, &state) == NOTIFY_STATUS_OK && state == expected;
}

// Wait outside the modem job so launchd never advertises an idle server.
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--sms-ready")) return sms_ready();
    int started, locked = 0;
    int unlock = argc == 2 && !strcmp(argv[1], "--unlocked");
    if (argc != 1 && !unlock) return 2;
    if (notify_register_check("com.apple.springboard.finishedstartup", &started)) return 1;
    if (unlock && notify_register_check("com.apple.springboard.lockstate", &locked)) {
        notify_cancel(started);
        return 1;
    }
    int ready = 0;
    for (unsigned i = 0; unlock || i < 120; i++) {
        ready = read_state(started, 1) && (!unlock || read_state(locked, 0));
        if (ready) break;
        sleep(1);
    }
    notify_cancel(started);
    if (unlock) notify_cancel(locked);
    return ready ? 0 : 1;
}
