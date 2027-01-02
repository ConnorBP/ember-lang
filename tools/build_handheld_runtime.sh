#!/usr/bin/env bash
# tools/build_handheld_runtime.sh - build the Ember Pocket program for ArkOS / EmuELEC handhelds (aarch64, glibc 2.28) and write the two files
# the web editor's "Export for handheld" uses:
#   OUT/ember_pocket_arkos   the program
#   OUT/runtime.json         { format, file, size, sha256, version, commit, glibc_max, arch }   (checked by the page before it uses the program)
#
#   tools/build_handheld_runtime.sh --sysroot DIR --out OUT_DIR [--build-dir DIR] [--jobs N] [--version V]
#   tools/build_handheld_runtime.sh --bin ember_pocket_native --out OUT_DIR [--version V]     (an existing build: only checks and writes the files)
#
# The program writes the games' machine code at level 2 when nobody says otherwise (docs/planning/plan_ARM_SPEED.md 4: about twice as fast on these chips as
# level 0, which every other build keeps). `EMBER_JIT_LEVEL=0` in ember.conf goes back; a game that crashed is started at level 0 by itself. The finished
# program is looked at: a build that lost the option is refused. (--bin: another level is only told.)
#
# --sysroot: made by tools/make_oldglibc_sysroot.sh. OUT_DIR must not hold the two files already (this script deletes nothing).
# Needs: cmake, ninja, g++-aarch64-linux-gnu, qemu-user (the build runs the filter compiler under it), python3, readelf.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SYSROOT=""; OUT=""; BUILD=""; FRESH=0; JOBS="$(nproc 2>/dev/null || echo 2)"; VERSION=""; BIN=""
while [ $# -gt 0 ]; do
    case "$1" in
        --sysroot) SYSROOT="${2:-}"; shift 2 ;;
        --out) OUT="${2:-}"; shift 2 ;;
        --build-dir) BUILD="${2:-}"; shift 2 ;;
        --jobs) JOBS="${2:-}"; shift 2 ;;
        --version) VERSION="${2:-}"; shift 2 ;;
        --bin) BIN="${2:-}"; shift 2 ;;
        *) echo "error: unknown argument '$1'" >&2; exit 2 ;;
    esac
done
[ -n "$OUT" ] || { echo "error: --out is required" >&2; exit 2; }
if [ -z "$BIN" ]; then
    [ -d "$SYSROOT/lib/aarch64-linux-gnu" ] || { echo "error: --sysroot must be a buster arm64 sysroot (tools/make_oldglibc_sysroot.sh)" >&2; exit 2; }
    [ -n "$BUILD" ] || BUILD="$ROOT/build_handheld_runtime"
    cmake -G Ninja -S "$ROOT" -B "$BUILD" \
        -DCMAKE_TOOLCHAIN_FILE="$ROOT/console/linux/toolchain-aarch64-rk3326-oldglibc.cmake" -DEMBER_AARCH64_SYSROOT="$SYSROOT" \
        -DCMAKE_BUILD_TYPE=Release -DEMBER_BUILD_VST3=OFF -DEMBER_BUILD_LINUX_CONSOLE=ON -DEMBER_JIT_LEVEL_DEFAULT=2
    cmake --build "$BUILD" -j "$JOBS" --target ember_pocket_native
    BIN="$BUILD/ember_pocket_native"; FRESH=1
fi
[ -f "$BIN" ] || { echo "error: no program at $BIN" >&2; exit 1; }
if [ -z "$VERSION" ]; then VERSION="$(git -C "$ROOT" describe --tags --always 2>/dev/null || echo unknown)"; fi
COMMIT="$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo unknown)"

# the checks: AArch64, glibc 2.28 at most, nothing but the allowed libraries, no shared libstdc++
readelf -h "$BIN" | grep -qi AArch64 || { echo "error: $BIN is not an AArch64 program" >&2; exit 1; }
MAXG="$(readelf -V "$BIN" | grep -oE 'GLIBC_[0-9]+\.[0-9]+(\.[0-9]+)?' | sed 's/GLIBC_//' | sort -V | tail -1)"
[ -n "$MAXG" ] && [ "$(printf '%s\n%s\n' 2.28 "$MAXG" | sort -V | tail -1)" = 2.28 ] || { echo "error: $BIN needs GLIBC_${MAXG:-?} (more than 2.28)" >&2; exit 1; }
if readelf -V "$BIN" | grep -qE 'GLIBCXX_|CXXABI_|GCC_[0-9]'; then echo "error: $BIN needs a shared libstdc++ or libgcc" >&2; exit 1; fi
for n in $(readelf -d "$BIN" | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p'); do
    case " libSDL2-2.0.so.0 libm.so.6 libpthread.so.0 libdl.so.2 libc.so.6 ld-linux-aarch64.so.1 " in *" $n "*) ;; *) echo "error: $BIN needs the library $n" >&2; exit 1 ;; esac
done

# which level does it take by itself? The program reads its default out of this text (src/codegen_level.cpp), so what stands there is what it does.
LEVEL="$( { grep -aoE 'ember-jit-level-default=[0-9]' "$BIN" || true; } | sort -u | tr '\n' ' ')"; LEVEL="${LEVEL% }"
echo "level of the machine code when nobody says otherwise: ${LEVEL#*=}"
if [ "$LEVEL" != "ember-jit-level-default=2" ]; then
    [ "$FRESH" = 1 ] && { echo "error: a handheld program must take level 2 by itself (found: ${LEVEL:-nothing})" >&2; exit 1; }
    echo "note: this program was not built for the handhelds' level (2)" >&2
fi

mkdir -p "$OUT"
[ ! -e "$OUT/ember_pocket_arkos" ] && [ ! -e "$OUT/runtime.json" ] || { echo "error: $OUT already holds a runtime: give a new folder" >&2; exit 1; }
cp "$BIN" "$OUT/ember_pocket_arkos"
python3 -I - "$OUT" "$VERSION" "$COMMIT" "$MAXG" <<'PY'
import hashlib, json, os, sys
out, version, commit, maxg = sys.argv[1:5]
data = open(os.path.join(out, 'ember_pocket_arkos'), 'rb').read()
doc = {'format': 1, 'file': 'ember_pocket_arkos', 'size': len(data), 'sha256': hashlib.sha256(data).hexdigest(),
       'version': version, 'commit': commit, 'glibc_max': maxg, 'arch': 'aarch64'}
with open(os.path.join(out, 'runtime.json'), 'w') as f:
    json.dump(doc, f, indent=2); f.write('\n')
print('runtime: %d bytes, sha256 %s, %s (%s), glibc %s at most' % (len(data), doc['sha256'], version, commit[:10], maxg))
PY
