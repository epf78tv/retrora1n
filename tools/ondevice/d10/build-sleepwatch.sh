#!/bin/bash
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
xcrun clang -target armv7s-apple-ios6.0 -marm -Os -fno-stack-protector -Wall \
    -c "$src/sleepwatch.c" -o sleepwatch.o
xcrun ld -arch armv7s -platform_version ios 6.0 6.0 -bind_at_load -e _main \
    -o sleepwatch sleepwatch.o "$src/../tbd/libSystem.tbd"
codesign -f -s - sleepwatch
codesign --verify sleepwatch
