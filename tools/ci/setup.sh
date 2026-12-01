#!/bin/bash
# tools/ci/setup.sh PART...: what a release build needs that is not in the repo, downloaded, checked and put where
# tools/paths.sh looks for it. For the release workflow (.github/workflows/release.yml) and for a new build machine.
#   zig        Zig 0.17.0                         -> $ORIGIN_BUILD/zig-<host>-0.17.0
#   webos-sdk  the webOS buildroot SDK            -> $ORIGIN_BUILD/sdk/arm-webos-linux-gnueabi_sdk-buildroot
#              (openlgtv/buildroot-nc4 2026.08-webos; the app and the engine use its sysroot only)
#   official   the official Stremio Origin 1.0.0 IPK, unpacked -> $ORIGIN_BUILD/official (data/, ctl/, data.tar.gz,
#              debian-binary), with the DTS converter Origin ships in place of 1.0.0's: libsbdts.so from Origin 3.0.13's
#              IPK, checked against packaging/webos/libsbdts.sha256
# A part already in place is left as it is. Downloads are kept in $ORIGIN_BUILD/dl.
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/../paths.sh"
DL="$ORIGIN_BUILD/dl"; mkdir -p "$DL"
die() { echo "STOPPED: $*" >&2; exit 1; }
sha() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -c1-64; }
fetch() {   # url sha256 file: $DL/file, downloaded once and always checked
  if [ ! -f "$DL/$3" ]; then curl -fsSL --retry 3 -o "$DL/$3.part" "$1"; mv "$DL/$3.part" "$DL/$3"; fi
  [ "$(sha "$DL/$3")" = "$2" ] || { rm -f "$DL/$3"; die "checksum mismatch: $3 ($1)"; }
}
case "$(uname -s)-$(uname -m)" in
  Linux-x86_64) ZIGHOST=x86_64-linux; ZIGSHA=1cbe9df9f27e6b78d14ccbca43b6703a404ef79ef1c463de901d7f088d4e2026;;
  Darwin-arm64) ZIGHOST=aarch64-macos; ZIGSHA=b607e9b9234790a008116ae5bdb71c6243b84b9fb42a53a9e70fde41c06c536a;;
  *) ZIGHOST=""; ZIGSHA="";;
esac

part_zig() {
  local d="$ORIGIN_BUILD/zig-$ZIGHOST-0.17.0"
  [ -n "$ZIGHOST" ] || die "no pinned Zig for $(uname -s)-$(uname -m)"
  [ -x "$d/zig" ] && return 0
  fetch "https://ziglang.org/download/0.17.0/zig-$ZIGHOST-0.17.0.tar.xz" "$ZIGSHA" "zig-$ZIGHOST-0.17.0.tar.xz"
  tar -xJf "$DL/zig-$ZIGHOST-0.17.0.tar.xz" -C "$ORIGIN_BUILD"
  "$d/zig" version
}

part_webos_sdk() {
  local n=arm-webos-linux-gnueabi_sdk-buildroot
  [ -d "$ORIGIN_BUILD/sdk/$n/arm-webos-linux-gnueabi/sysroot/usr/include" ] && return 0
  fetch "https://github.com/openlgtv/buildroot-nc4/releases/download/2026.08-webos/$n-x86_64.tar.gz" \
    2230a6351e5cce6fcb9d4fdcb4697335f223995401ef969c81744aaeb14c5344 "$n-x86_64.tar.gz"
  mkdir -p "$ORIGIN_BUILD/sdk"; tar -xzf "$DL/$n-x86_64.tar.gz" -C "$ORIGIN_BUILD/sdk"
  rm -f "$DL/$n-x86_64.tar.gz"   # (365 MB, and unpacked once)
  for f in usr/lib/libSDL2.so usr/lib/libGLESv2.so usr/lib/libz.so; do
    [ -e "$ORIGIN_BUILD/sdk/$n/arm-webos-linux-gnueabi/sysroot/$f" ] || die "the webOS SDK has no $f"; done
}

part_official() {
  local o="$ORIGIN_BUILD/official" a=usr/palm/applications/tv.stremioorigin.app want t
  want="$(cut -c1-64 "$ROOT/packaging/webos/libsbdts.sha256")"
  if [ -d "$o/data" ] && [ "$(sha "$o/data/$a/libsbdts.so")" = "$want" ]; then return 0; fi
  fetch https://github.com/stremio-origin/webos/releases/download/v1.0.0/tv.stremioorigin.app_1.0.0_arm.ipk \
    949d4eabafb7290258eae8ad9e405e7f8f31f4c030071039258f382ca7769a42 official-1.0.0.ipk
  fetch https://github.com/betterstremio/origin/releases/download/v3.0.13/io.github.betterstremio.origin_3.0.13_arm.ipk \
    51d298b2254ceec40cbb4d4b825286be77a97f46146e30966c3bb7916eacbf13 origin-3.0.13.ipk
  t="$(mktemp -d)"; trap 'rm -rf "$t"' RETURN
  rm -rf "$o"; mkdir -p "$o/ctl" "$o/data" "$t/dts"
  (cd "$o" && ar x "$DL/official-1.0.0.ipk" debian-binary control.tar.gz data.tar.gz)
  tar -xzf "$o/control.tar.gz" -C "$o/ctl"; rm "$o/control.tar.gz"
  tar -xzf "$o/data.tar.gz" -C "$o/data"
  (cd "$t" && ar x "$DL/origin-3.0.13.ipk" data.tar.gz && tar -xzf data.tar.gz -C dts --wildcards '*/libsbdts.so')
  cp "$(find "$t/dts" -name libsbdts.so | head -1)" "$o/data/$a/libsbdts.so"
  [ "$(sha "$o/data/$a/libsbdts.so")" = "$want" ] || die "libsbdts.so from 3.0.13 does not match packaging/webos/libsbdts.sha256"
  echo "official: 1.0.0 unpacked in $o, libsbdts.so $(cut -c1-12 <<<"$want")"
}

[ $# -gt 0 ] || die "usage: tools/ci/setup.sh zig|webos-sdk|official ..."
for p in "$@"; do case "$p" in zig) part_zig;; webos-sdk) part_webos_sdk;; official) part_official;; *) die "unknown part $p";; esac; done
echo SETUP_OK
