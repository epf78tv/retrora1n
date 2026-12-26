#!/bin/sh
# Skeuse - iOS 6.1.4 on iPhone SE (1st gen, A9).
# Copyright (C) 2026  KiwiOnGit
# Co-authored (this file): Pavel Bibichenko
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 2 of the License, or
# (at your option) any later version.
PATH=/bin:/usr/bin:/sbin:/usr/sbin
export PATH
job=/usr/libexec/skeuse_cc_service.plist
label=com.apple.CommCenter
waiter=/usr/libexec/skeuse_ccwait
refreshed=no
fallback() {
    "$waiter" --unlocked || exit 1
    if launchctl list "$label" >/dev/null 2>&1; then exit 0; fi
    load_service || exit 1
    observe_startup fallback
    exit 0
}
getpid() {
    launchctl list "${1:-$label}" 2>/dev/null | sed -n 's/.*"PID" = \([0-9][0-9]*\);.*/\1/p'
}
# An early imagent can keep a dead CTMessageCenter even after our SMS
# subscription reconnects. Give launchd one chance to rebuild that process
# before real traffic arrives. Never stop a replacement or wait for coverage.
load_service() {
    sms=/Library/MobileSubstrate/DynamicLibraries/SkeuseCTSMS
    early=
    watching=no
    if [ "$refreshed" = no ] && [ -s "$sms.dylib" ] && [ -s "$sms.plist" ]; then
        watching=yes
        early=$(getpid com.apple.imagent)
    fi
    launchctl load "$job"
}
refresh_sms() {
    [ "$watching" = yes ] || return 0
    # imagent can first appear during modem startup. Remember the first
    # PID only, then revalidate after check-in before signalling it.
    if [ -z "$early" ]; then early=$(getpid com.apple.imagent); fi
    "$waiter" --sms-ready || return 0
    watching=no
    case "$early" in
        ""|0|1|*[!0-9]*) return ;;
    esac
    if [ "$(getpid com.apple.imagent)" = "$early" ] && [ "$(getpid)" = "$pid" ]; then
        echo "CommCenter checked in, refreshing early imagent"
        kill -TERM "$early" && refreshed=yes
    fi
    early=
    watching=no
}
# Share the existing startup window with the unlock fallback. The fallback
# only needs monitoring while an early messaging process is outstanding.
observe_startup() {
    pid=$(getpid)
    i=0
    while [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; do
        if [ "$i" -ge 60 ]; then echo "Startup survived, pid=$pid"; return 0; fi
        refresh_sms
        if [ "$1" = fallback ] && [ "$watching" = no ]; then return 0; fi
        sleep 1
        i=$((i+1))
    done
    return 1
}
# Never touch a job already owned by another launcher.
if launchctl list "$label" >/dev/null 2>&1; then exit 0; fi
"$waiter" || fallback
if launchctl list "$label" >/dev/null 2>&1; then exit 0; fi
echo "SpringBoard ready, loading CommCenter"
load_service || fallback
observe_startup initial && exit 0
echo "Initial launch exited, checking launchd"
current=$(getpid)
if [ -n "$current" ] && kill -0 "$current" 2>/dev/null; then exit 0; fi
launchctl unload "$job" 2>/dev/null
if launchctl list "$label" >/dev/null 2>&1; then echo "Unload failed"; exit 1; fi
echo "Job absent, reverting to first-unlock launcher"
fallback
