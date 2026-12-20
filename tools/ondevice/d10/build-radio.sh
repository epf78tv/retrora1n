#!/bin/bash
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
xcrun clang -target armv7s-apple-ios6.0 -marm -Os -fno-stack-protector -Wall \
    -c "$src/radio.c" -o radio.o
xcrun ld -arch armv7s -platform_version ios 6.0 6.0 -bind_at_load -e _main \
    -o radio radio.o "$src"/../tbd/{libSystem,CoreFoundation,IOKit}.tbd
codesign -f -s - radio
codesign --verify radio
