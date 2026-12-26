#!/bin/bash
# Installs the third-party Web Port (me.lululab.wk: WebKit 7624 for Safari) over USB. In Cydia its source http://lululab.net/
# can time out with "Host Unreachable", and it lacks the dependency AppList. The packages come from their own sources and are
# checked against the hashes in those package lists; none of them is part of this repository.
# Keep `iproxy 2222 22` running, unlock the iPhone, then: tools/push_webport.sh
set -euo pipefail
cd "$(dirname "$0")/.."
SSH=${SKEUSE_SSH:-"ssh -o UserKnownHostsFile=$HOME/.ssh/known_hosts_retrora1n -o StrictHostKeyChecking=accept-new -o ControlMaster=auto -o ControlPath=/tmp/retrora1n_%C -o ControlPersist=15m -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedAlgorithms=+ssh-rsa -p 2222 root@localhost"}
OUT=out/webport; mkdir -p $OUT
TMP=/private/var/tmp/skeuse_debs
R() { $SSH "export PATH=/usr/sbin:/usr/bin:/sbin:/bin; $1"; }
die() { echo "$*" >&2; exit 1; }
sha() { if command -v shasum >/dev/null; then shasum -a 256; else sha256sum; fi | cut -d' ' -f1; }
md5_() { if command -v md5sum >/dev/null; then md5sum | cut -d' ' -f1; else md5 -q; fi; }
get() { curl -fsSL --connect-timeout 20 --retry 2 -o "$2" "$1"; }
has() { R "dpkg -s $1 2>/dev/null" </dev/null | grep -q '^Status: install ok installed'; }

# fetch BASE_URL PACKAGE_LIST PACKAGE -> $OUT/PACKAGE.deb
fetch() {
  local s f h m
  s=$(LC_ALL=C awk -v RS= -v p="$3" '{ n = split($0, l, "\n"); for (i = 1; i <= n; i++) if (l[i] == "Package: " p) { print; exit } }' "$2" | tr -d '\r')
  f=$(sed -n 's/^Filename: *//p' <<<"$s"); h=$(sed -n 's/^SHA256: *//p' <<<"$s"); m=$(sed -n 's/^MD5sum: *//p' <<<"$s")
  [ -n "$f" ] && [ -n "$h$m" ] || return 1
  get "$1/${f#./}" "$OUT/$3.deb" || return 1
  if [ -n "$h" ]; then [ "$(sha < "$OUT/$3.deb")" = "$h" ]; else [ "$(md5_ < "$OUT/$3.deb")" = "$m" ]; fi || { echo "$3: wrong hash" >&2; return 1; }
  echo "  $3 $(sed -n 's/^Version: *//p' <<<"$s")"
}

R "grep -q libicu-wk26 /usr/lib/libSkeuSECompat.dylib" </dev/null || die "no iPhone, or its image is older than Web Port support (tools/compat/skeuse_webport.c)"
need=() new=()
get https://lululab.net/Packages $OUT/lululab.list || die "cannot reach lululab.net"
if ! has applist; then
  { get http://apt.thebigboss.org/repofiles/cydia/dists/stable/main/binary-iphoneos-arm/Packages.bz2 $OUT/bigboss.bz2 &&
    bunzip2 -c $OUT/bigboss.bz2 > $OUT/bigboss.list && fetch http://apt.thebigboss.org/repofiles/cydia $OUT/bigboss.list applist; } ||
  { get http://rpetri.ch/repo/Packages.bz2 $OUT/rpetrich.bz2 &&
    bunzip2 -c $OUT/rpetrich.bz2 > $OUT/rpetrich.list && fetch http://rpetri.ch/repo $OUT/rpetrich.list applist; } || die "AppList not found; install it in Cydia first"
  need+=(applist)
fi
for p in libssl3 me.lululab.libvlc me.lululab.prefs me.lululab.stbridge me.lululab.wk; do
  has $p || { fetch https://lululab.net $OUT/lululab.list $p || die "$p: download failed"; need+=($p); }
done
if [ ${#need[@]} -gt 0 ]; then
  R "mkdir -p $TMP" </dev/null
  for p in "${need[@]}"; do
    R "cat > $TMP/$p.deb" < "$OUT/$p.deb"
    [ "$(R "cat $TMP/$p.deb" </dev/null | sha)" = "$(sha < "$OUT/$p.deb")" ] || die "$p: upload failed (disk full?)"
    new+=("$TMP/$p.deb")
  done
  R "killall Cydia 2>/dev/null; dpkg -i ${new[*]}; r=\$?; rm -f ${new[*]}; [ \$r = 0 ] || dpkg -r ${need[*]}; exit \$r" </dev/null || die "dpkg failed; removed again"
fi
R "DYLD_INSERT_LIBRARIES=/var/wkd/libicu-wk26.dylib /bin/launchctl list >/dev/null; r=\$?; killall MobileSafari 2>/dev/null; exit \$r" </dev/null ||
  die "Web Port is installed, but its engine does not load; Safari keeps the iOS 6 WebKit"
echo "Web Port is ready: open Safari."
