#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
for f in skeuse_enhancements skeuse_ios7api skeuse_sbfix skeuse_mtpower skeuse_appstore skeuse_ca_flush skeuse_weather skeuse_stocks skeuse_veteris skeuse_tweaks skeuse_camtrace skeuse_maps skeuse_facetime skeuse_model5 skeuse_music libSkeuSE2FA libSkeuSESafari skeuse_compat skeuse_mtlc_client skeuse_gl_rowbytes skeuse_iosurface_align skeuse_prof skeuse_swaptrace skeuse_akslock; do
  xcrun clang -target armv7s-apple-ios6.0 -O1 -marm -fblocks -fno-stack-protector -Wall -c "$f.c" -o "$T/$f.o" 2>&1 | grep -v "incompatible-sysroot\|using sysroot" || true
  [[ -s "$T/$f.o" ]] || { echo "compile failed: $f.c" >&2; exit 1; }
done
xcrun clang -target armv7s-apple-ios6.0 -O1 -marm -fblocks -fno-stack-protector -Wall \
  -c ../ondevice/d10/skeuse_disp_scale.c -o "$T/skeuse_disp_scale.o"
OUT=$1
xcrun ld -arch armv7s -dylib -not_for_dyld_shared_cache -platform_version ios 6.0 6.0 \
  -install_name /usr/lib/libSkeuSECompat.dylib -compatibility_version 1.0 -current_version 1.0 \
  -U _LBGetApplicationDocumentUsageInformation -U _objc_exception_throw \
  -o "$OUT" "$T"/*.o tbd/*.tbd
codesign -f -s - "$OUT"
