#!/bin/bash
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
od=$(dirname "$src")
cc=(xcrun clang -target armv7s-apple-ios6.0 -marm -fno-stack-protector -fno-builtin -D_FORTIFY_SOURCE=0 -Wall)
ld=(xcrun ld -arch armv7s -platform_version ios 6.0 6.0 -bind_at_load)
libs=("$od"/tbd/{libSystem,CoreFoundation}.tbd)

"${cc[@]}" -Os -c "$src/start.c" -o start.o
"${ld[@]}" -e _main -o start start.o "${libs[@]}" "$od/tbd/IOKit.tbd"

for n in Gain Level; do
    "${cc[@]}" -O2 -c "$src/$n.c" -o "$n.o"
done
ca=/System/Library/Frameworks/CoreAudio.framework/CoreAudio
path=/usr/lib/libSkeuseSpeaker.dylib
symbols=$(xcrun dyld_info -imports VirtualAudio | awk '/from CoreAudio/ {print $1}' | paste -sd, -)
[[ "$symbols" == *"_AudioDeviceCreateIOProcID"* ]]
cat > CoreAudio.tbd <<TBD
--- !tapi-tbd
tbd-version: 4
targets: [ armv7s-ios ]
install-name: $ca
exports:
 - targets: [ armv7s-ios ]
   symbols: [ $symbols ]
...
TBD
"${ld[@]}" -e _main -o Level Level.o "${libs[@]}"
"${ld[@]}" -dylib -install_name "$path" -compatibility_version 1 -current_version 1 \
    -o Gain Gain.o -reexport_library CoreAudio.tbd "${libs[@]}"
xcrun install_name_tool -change "$ca" "$path" VirtualAudio
codesign -f -s - --identifier com.apple.skeuse.VirtualAudio VirtualAudio

xcrun clang -target arm64-apple-ios10.0 -O1 -fblocks -fno-stack-protector -Wall \
    -c "$src/h9stream.c" -o h9stream.o
xcrun ld -arch arm64 -platform_version ios 10.0 10.0 -bind_at_load -e _main \
    -o h9stream h9stream.o "$od"/tbd64/*.tbd
"${PYTHON:-python3}" "$od/macho64_relink.py" h9stream
xcrun clang -target armv7s-apple-ios6.0 -O2 -marm -fno-stack-protector -DSKEUSE_D10 \
    -c "$od/h6isp_mediacapture.c" -o bridge.o
xcrun ld -arch armv7s -dylib -platform_version ios 6.0 6.0 \
    -install_name /System/Library/MediaCapture/HDISP.mediacapture \
    -exported_symbol _H6ISPCaptureDeviceCreate -not_for_dyld_shared_cache \
    -undefined dynamic_lookup -o HDISP.mediacapture bridge.o "$od/tbd/libSystem.tbd"
for binary in start Level Gain h9stream HDISP.mediacapture; do
    codesign -f -s - "$binary"
    codesign --verify "$binary"
done

bash "$src/build-heartbeat.sh"
bash "$src/build-radio.sh"
bash "$src/build-sleepwatch.sh"
"${cc[@]}" -O1 -c "$src/skeuse_homebtn.c" -o home.o
"${ld[@]}" -e _main -o skeuse_homebtn home.o "${libs[@]}" "$od/tbd/IOKit.tbd"
codesign -f -s - --entitlements "$src/skeuse_homebtn.ent.plist" skeuse_homebtn
codesign --verify skeuse_homebtn
