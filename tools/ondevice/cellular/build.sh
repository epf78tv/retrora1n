#!/bin/bash
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
od=$(dirname "$src")
cc=(xcrun clang -target armv7s-apple-ios6.0 -marm -Wall -Wextra -Werror -Wno-incompatible-sysroot)
ld=(xcrun ld -arch armv7s -platform_version ios 6.0 6.0)
libs=("$od"/tbd/{libSystem,CoreFoundation}.tbd)

for n in skeuse_xpc6launch skeuse_ccwait; do
    "${cc[@]}" -O1 -fno-builtin -fno-stack-protector -D_FORTIFY_SOURCE=0 -c "$src/$n.c" -o "$n.o"
    "${ld[@]}" -bind_at_load -e _main -o "$n" "$n.o" "$od/tbd/libSystem.tbd"
done

for f in SkeuseCTShared.m SkeuseCTSignal.c SkeuseCTSMS.c; do
    n=${f%.*}
    "${cc[@]}" -O2 -ffreestanding -fblocks -c "$src/$f" -o "$n.o"
    "${ld[@]}" -dylib -install_name "/Library/MobileSubstrate/DynamicLibraries/$n.dylib" \
        -o "$n.dylib" "$n.o" "$src"/{Foundation,CoreTelephony,libobjc}.tbd "${libs[@]}"
done
"${cc[@]}" -O2 -ffreestanding -fblocks -c "$src/skeuse_data.c" -o skeuse_data.o
"${ld[@]}" -bind_at_load -e _main -o skeuse_data skeuse_data.o "$src/SystemConfiguration.tbd" "${libs[@]}"

shim=libSkeuSECC10Shim.dylib
xcrun clang -target arm64-apple-ios10.0 -O1 -fno-stack-protector -Wall -Wextra -Werror -Wno-incompatible-sysroot \
    -c "$src/cc10_shim.c" -o cc10_shim.o
xcrun ld -arch arm64 -platform_version ios 10.0 10.0 -dylib -not_for_dyld_shared_cache -no_warn_inits \
    -install_name "/usr/lib/$shim" -compatibility_version 1 -current_version 1 -bind_at_load \
    -U __ZN19CBSignUtilityLogger14setLogFunctionEPFvPKcE -U _SecKeyRawVerify \
    -o "$shim" cc10_shim.o "$od"/tbd64/*.tbd

for binary in skeuse_xpc6launch skeuse_ccwait skeuse_data SkeuseCT{Shared,Signal,SMS}.dylib "$shim"; do
    codesign -f -s - "$binary"
    codesign --verify "$binary"
done
cp "$src"/*.plist "$src"/skeuse{_ccstart.sh,-cellular} .
