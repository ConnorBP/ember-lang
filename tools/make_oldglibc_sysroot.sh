#!/usr/bin/env bash
# tools/make_oldglibc_sysroot.sh - make the Debian 10 (buster, glibc 2.28) arm64 sysroot that console/linux/toolchain-aarch64-rk3326-oldglibc.cmake
# builds the handheld program against, from the archived Debian packages. Every package is checked against a SHA256 pinned below
# (taken from the signed Packages file of archive.debian.org, 2026-12-20) before anything is unpacked; nothing from them is executed.
#
#   tools/make_oldglibc_sysroot.sh SYSROOT_DIR [--debs-dir DIR]
#
# SYSROOT_DIR must not exist or must be empty (this script deletes nothing). --debs-dir: where the packages are (downloaded there when missing;
# default: a mktemp -d folder). Needs curl (unless the packages are there), dpkg-deb, python3, sha256sum.
set -euo pipefail
[ $# -ge 1 ] || { sed -n '2,9p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2; }
SYSROOT="$1"; shift
DEBS=""
while [ $# -gt 0 ]; do
    case "$1" in --debs-dir) DEBS="${2:-}"; shift 2 ;; *) echo "error: unknown argument '$1'" >&2; exit 2 ;; esac
done
MIRROR="${EMBER_DEBIAN_MIRROR:-https://archive.debian.org/debian}"
# file name | pool path | sha256
PKGS=(
"libc6_2.28-10+deb10u1_arm64.deb|pool/main/g/glibc|09f5e92b1527cdc06b757499bb4d97ddf1b064fc3d163f978e5de18b131cd330"
"libc6-dev_2.28-10+deb10u1_arm64.deb|pool/main/g/glibc|04097716018288cef8b82339faa1a9847838b89f39574b5b169f4657da8bf269"
"linux-libc-dev_4.19.249-2_arm64.deb|pool/main/l/linux|e9a92d71d62655f673433c345a03fecaa4292f93c6572b28fd3d16dcfd1cc7f6"
"libgcc1_8.3.0-6_arm64.deb|pool/main/g/gcc-8|2851ac25d12958586c035de5ec4f2fc17272dec48f776dd0dd24c62f62674fd9"
"gcc-8-base_8.3.0-6_arm64.deb|pool/main/g/gcc-8|41456860e929beec8ead5282cf6891db8fe213af86d46967e77f9b13b1c44bf2"
"libsdl2-2.0-0_2.0.9+dfsg1-1_arm64.deb|pool/main/libs/libsdl2|9b6095f134e3d65edd789ffc44a5ea727ebf6b30e5bc84af5068769f5499027f"
"libsdl2-dev_2.0.9+dfsg1-1_arm64.deb|pool/main/libs/libsdl2|f234435019e3178c4f89afe7fd2f38d098a016d0c2aafbadeaf87e8743839098"
"libgcc-8-dev_8.3.0-6_arm64.deb|pool/main/g/gcc-8|d8385c0106d4ac559ada75b162aecb9d507a67da3ac8742eb32258f501d07c7e"
)
if [ -e "$SYSROOT" ] && { [ ! -d "$SYSROOT" ] || [ -n "$(ls -A "$SYSROOT")" ]; }; then
    echo "error: '$SYSROOT' exists and is not an empty folder" >&2; exit 1
fi
[ -n "$DEBS" ] || DEBS="$(mktemp -d "${TMPDIR:-/tmp}/ember_buster_debs.XXXXXX")"
mkdir -p "$DEBS" "$SYSROOT"
for e in "${PKGS[@]}"; do
    IFS='|' read -r name dir sum <<< "$e"
    if [ ! -f "$DEBS/$name" ]; then
        curl -fsSL --retry 5 --retry-delay 3 -o "$DEBS/$name.part" "$MIRROR/$dir/$name"
        mv "$DEBS/$name.part" "$DEBS/$name"
    fi
    got="$(sha256sum "$DEBS/$name" | cut -d' ' -f1)"
    [ "$got" = "$sum" ] || { echo "error: $name has SHA256 $got, pinned $sum: refusing it" >&2; exit 1; }
done
echo "all ${#PKGS[@]} packages match their pinned SHA256"
# libgcc-8-dev gives ONLY its unwinder (the build machine's own libgcc.a stays); the rest are unpacked whole
GCC8="$(mktemp -d "${TMPDIR:-/tmp}/ember_gcc8.XXXXXX")"
for e in "${PKGS[@]}"; do
    IFS='|' read -r name _ _ <<< "$e"
    case "$name" in
        libgcc-8-dev_*) dpkg-deb -x "$DEBS/$name" "$GCC8" ;;
        *) dpkg-deb -x "$DEBS/$name" "$SYSROOT" ;;
    esac
done
mkdir -p "$SYSROOT/usr/lib/ember-gcc8-eh"
cp "$GCC8/usr/lib/gcc/aarch64-linux-gnu/8/libgcc_eh.a" "$SYSROOT/usr/lib/ember-gcc8-eh/libgcc_eh.a"
# absolute symlinks that point inside the tree become relative ones (the cross linker would follow them out of the sysroot otherwise)
python3 -I - "$SYSROOT" <<'PY'
import os, sys
root = os.path.abspath(sys.argv[1]); n = 0
for dp, dns, fns in os.walk(root):
    for name in dns + fns:
        p = os.path.join(dp, name)
        if os.path.islink(p):
            t = os.readlink(p)
            if os.path.isabs(t):
                dest = os.path.join(root, t.lstrip('/'))
                os.remove(p)
                os.symlink(os.path.relpath(dest, dp), p); n += 1
print('made %d absolute links relative' % n)
PY
[ -f "$SYSROOT/usr/include/stdio.h" ] && [ -f "$SYSROOT/lib/aarch64-linux-gnu/libc.so.6" ] && [ -f "$SYSROOT/usr/lib/ember-gcc8-eh/libgcc_eh.a" ] || { echo "error: the sysroot is incomplete" >&2; exit 1; }
if find "$SYSROOT" -xtype l | grep -q .; then echo "error: the sysroot holds broken links" >&2; find "$SYSROOT" -xtype l | head >&2; exit 1; fi
echo "sysroot ready: $SYSROOT"
