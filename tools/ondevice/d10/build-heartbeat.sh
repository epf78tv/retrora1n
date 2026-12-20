#!/bin/bash
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
sed 's/_signal,/_alarm, _signal,/' "$src/../tbd/libSystem.tbd" > heartbeat.tbd
xcrun clang -target armv7s-apple-ios6.0 -marm -Os -fno-stack-protector -Wall \
    -c "$src/heartbeat.c" -o heartbeat.o
xcrun ld -arch armv7s -platform_version ios 6.0 6.0 -bind_at_load -e _main \
    -o heartbeat heartbeat.o heartbeat.tbd
codesign -f -s - heartbeat
codesign --verify heartbeat
