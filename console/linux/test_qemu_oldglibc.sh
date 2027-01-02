#!/usr/bin/env bash
# console/linux/test_qemu_oldglibc.sh - prove the old-firmware (glibc 2.28) Ember Pocket build for the Gaminja ANS13 / RK3326 runs on
# glibc 2.28: static checks of the ELF, then the console tests and the real binary under `qemu-aarch64 -cpu cortex-a35` with ONLY the
# Debian buster sysroot as the guest filesystem (no host arm64 libs can leak in).
#
# Usage:
#   bash console/linux/test_qemu_oldglibc.sh --build-dir build_ans13 [--sysroot DIR] [--host-bin x64/ember_pocket_native] [--zip dist.zip] [--full-headless]
#   bash console/linux/test_qemu_oldglibc.sh --host --build-dir build_x64
#
#   --build-dir DIR   configured with toolchain-aarch64-rk3326-oldglibc.cmake (built here if the binaries are missing)
#   --sysroot DIR     default ~/sysroots/debian-buster-arm64
#   --host-bin BIN    x64 ember_pocket_native of the SAME checkout: its headless frame hashes must equal the aarch64 ones (optional: the
#                     eight expected hashes are pinned in this script and are always checked)
#   --zip FILE        the packaged port (tools/package_ans13.sh): unpacked and run headless
#   --full-headless   also run the console_headless_test golden run under QEMU (about 47 minutes; progress every 5 minutes). Every failing
#                     check must be one of the two known wall-clock limits (see PIN_WALLCLOCK below), and the summary must agree.
#                     Without it step 6 is skipped and the script says so.
#   --host            the rehearsal on this machine: --build-dir is a build for THIS machine (with the console and SDL2), and steps 2 to 4 run
#                     its programs directly: no QEMU, no sysroot, no ELF checks, no old-glibc self-test. It keeps the values pinned below
#                     (frame hashes, the window layout, the launcher's order) true on every pull request, so that the weekly QEMU run
#                     fails only for a reason of the old-glibc build. Ends with "test_qemu_oldglibc: PASS (host rehearsal ...)".
# The default run (steps 1-5) takes a few minutes and ends with "test_qemu_oldglibc: PASS (steps 1-5; step 6 skipped)".
#
# This script creates scratch under mktemp -d and never deletes anything (no recursive removal); scratch is /tmp, the path is printed.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD_DIR=""; SYSROOT="$HOME/sysroots/debian-buster-arm64"; HOST_BIN=""; ZIP=""; FULL_HT=0; HOST=0
while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir) BUILD_DIR="${2:-}"; shift 2 ;;
        --sysroot) SYSROOT="${2:-}"; shift 2 ;;
        --host-bin) HOST_BIN="${2:-}"; shift 2 ;;
        --zip) ZIP="${2:-}"; shift 2 ;;
        --full-headless) FULL_HT=1; shift ;;
        --host) HOST=1; shift ;;
        --skip-headless-test) shift ;;   # old spelling: step 6 is skipped by default now
        --help|-h) sed -n '2,24p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "error: unknown argument '$1'" >&2; exit 2 ;;
    esac
done
[ -n "$BUILD_DIR" ] || { echo "error: --build-dir is required" >&2; exit 2; }
case "$BUILD_DIR" in /*) ;; *) BUILD_DIR="$PWD/$BUILD_DIR" ;; esac
if [ "$HOST" = 0 ]; then
    [ -d "$SYSROOT/lib/aarch64-linux-gnu" ] || { echo "error: no sysroot at $SYSROOT" >&2; exit 1; }
    command -v qemu-aarch64 >/dev/null || { echo "error: qemu-aarch64 not found" >&2; exit 1; }
fi

NATIVE="$BUILD_DIR/ember_pocket_native"; BOOT="$BUILD_DIR/console_bootloader_test"; HEADLESS="$BUILD_DIR/console_headless_test"
if [ "$HOST" = 1 ]; then   # the rehearsal is a ctest (oldglibc_pins_host): it builds nothing
    { [ -x "$NATIVE" ] && [ -x "$BOOT" ]; } || { echo "error: --host needs ember_pocket_native and console_bootloader_test in $BUILD_DIR" >&2; exit 1; }
elif [ ! -x "$NATIVE" ] || [ ! -x "$BOOT" ] || [ ! -x "$HEADLESS" ]; then
    cmake --build "$BUILD_DIR" -j "$(nproc)" --target ember_pocket_native console_bootloader_test console_headless_test
fi
TMP="$(mktemp -d "${TMPDIR:-/tmp}/ember_oldglibc.XXXXXX")"
echo "scratch: $TMP (kept)"

if [ "$HOST" = 1 ]; then
echo "== [1/6] (host rehearsal: no ELF checks, no QEMU, no old-glibc self-test)"
qemu_q() { "$@"; }
else
echo "== [1/6] ELF checks (glibc <= 2.28, static libstdc++, NEEDED allow-list)"
ALLOWED_NEEDED="libSDL2-2.0.so.0 libm.so.6 libpthread.so.0 libdl.so.2 libc.so.6 ld-linux-aarch64.so.1"
for b in "$NATIVE" "$BOOT" "$HEADLESS"; do
    readelf -h "$b" | grep -qi AArch64 || { echo "FAIL: $b is not AArch64" >&2; exit 1; }
    maxg="$(readelf -V "$b" | grep -oE 'GLIBC_[0-9]+\.[0-9]+(\.[0-9]+)?' | sed 's/GLIBC_//' | sort -V | tail -1)"
    [ "$(printf '%s\n%s\n' 2.28 "$maxg" | sort -V | tail -1)" = "2.28" ] || { echo "FAIL: $b needs GLIBC_$maxg > 2.28" >&2; exit 1; }
    if readelf -V "$b" | grep -qE 'GLIBCXX_|CXXABI_|GCC_[0-9]'; then echo "FAIL: $b needs a shared libstdc++/libgcc_s" >&2; exit 1; fi
    for n in $(readelf -d "$b" | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p'); do
        case " $ALLOWED_NEEDED " in *" $n "*) ;; *) echo "FAIL: $b has unexpected NEEDED $n" >&2; exit 1 ;; esac
    done
    echo "  $(basename "$b"): AArch64, highest GLIBC_$maxg, NEEDED: $(readelf -d "$b" | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p' | tr '\n' ' ')"
done
interp="$(readelf -l "$NATIVE" | sed -n 's/.*Requesting program interpreter: \(.*\)\]/\1/p')"
echo "  interpreter: $interp"

# Stub shared libs for libSDL2's own NEEDED deps (X11, pulse, alsa, wayland ... are not in the sysroot; the device has them), so the
# real SDL2 2.0.9 loads and its dummy video/audio drivers run. Symbols are looked up in libSDL2's undefined set; versions for alsa/pulse.
# shellcheck disable=SC1091
. "$(dirname "$0")/oldglibc_stubs.sh"
STUBS="$TMP/stubs"
make_stubs "$STUBS"
# Guest filesystem = the sysroot only; LD_LIBRARY_PATH pins libc/libm/libSDL2 to it (a plain -L falls back to the HOST's multiarch libs).
# The stub libs carry no symbol versions, so ld.so prints a harmless warning per run: filtered (stderr only).
qemu_q() { "${Q[@]}" "$@" 2> >(grep -v 'no version information available' >&2); }
Q=(qemu-aarch64 -cpu cortex-a35 -L "$SYSROOT" -E "LD_LIBRARY_PATH=$STUBS:$SYSROOT/usr/lib/aarch64-linux-gnu:$SYSROOT/lib/aarch64-linux-gnu")
qemu_ver="$(qemu-aarch64 --version | head -1)"; echo "  emulator: $qemu_ver, -cpu cortex-a35, guest root $SYSROOT"
echo "  guest glibc: $(strings -a "$SYSROOT/lib/aarch64-linux-gnu/libc-2.28.so" | grep -m1 'GNU C Library')"
fi

echo "== [2/6] console_bootloader_test under QEMU"
qemu_q "$BOOT" | tail -2

if [ "$HOST" = 0 ]; then
echo "== [2b] oldglibc_selftest (exceptions via the gcc 8 unwinder, threads, timed waits, arc4random / __libc_single_threaded shims)"
[ -x "$BUILD_DIR/oldglibc_selftest" ] || cmake --build "$BUILD_DIR" --target oldglibc_selftest
qemu_q "$BUILD_DIR/oldglibc_selftest"
fi
echo "== [3/6] ember_pocket_native headless: cart launch frame hashes vs the 12 pinned host values$([ -n "$HOST_BIN" ] && echo " and the live host build")"
# A PRIVATE copy of the carts. The binary arms a boot-watchdog marker (launcher.booting) in the scripts dir while it loads the launcher
# override and clears it after the first good tick; a run that dies in between (here: SDL_Init failing after "BOOT launcher") leaves the
# marker, and the NEXT start renames launcher.ember (and launcher/main.ember) to *.bad as a "bad override" and falls back to the
# embedded launcher. Pointing a test at the checkout therefore renamed tracked files once. Never point a test run at the checkout.
SCRIPTS="$TMP/carts"; cp -r "$REPO_ROOT/console/carts" "$SCRIPTS"
# Frame hashes (fb_fnv after 55 ticks; CAIRNLIGHT after 20, see below) of these runs, taken on the x64 host build of this checkout and equal on aarch64/glibc 2.28
# under QEMU (docs/ROADMAP.md, ANS13 item 8). A cart, core or renderer change that alters a frame must update them here.
declare -A PIN_FNV=([cairnlight]=3fd8cc63 [glasskey_hall]=eea59702 [homefire]=8450cd5a [sunward]=e3568857 [tidewatch]=39def171 [updraft]=160bc352
                    [warmlings]=a902a956 [cinder_run]=603f96d7 [lantern_wall]=a2900070 [ember_pinball]=e122175c [spire_flight]=1713dc4d [steamworks]=e866e123)
# The launcher shows the carts in the order of their file names, four to a row. The buttons that reach one are computed from that order, so
# a new cart does not shift them (ROOM 404 did, unseen: the wrong games were pinned), and every run must end in the cart it names.
ORDER="$(cd "$SCRIPTS" && ls -- *.ember | sed 's/\.ember$//' | grep -v -x launcher | LC_ALL=C sort)"
launch_input() {  # launch_input CART: Down once a row, Right once a column, then A
    local n t=10 out="" i; n="$(echo "$ORDER" | grep -n -x -- "$1" | cut -d: -f1)"; [ -n "$n" ] || { echo "FAIL: no cart $1" >&2; return 1; }
    n=$((n - 1))
    for ((i = 0; i < n / 4; i++)); do out+="$t:8,$((t + 1)):0,"; t=$((t + 4)); done
    for ((i = 0; i < n % 4; i++)); do out+="$t:2,$((t + 1)):0,"; t=$((t + 4)); done
    [ "$n" = 0 ] || t=$((t + 2))
    echo "$out$t:16,$((t + 1)):0"
}
# the start menu begins on the game it started last, and keeps that beside the carts: before each run that steers it by buttons it forgets
first_game() { rm -f -- "$SCRIPTS/launcher.epsav"; }
WHERE="aarch64/glibc2.28"; [ "$HOST" = 1 ] && WHERE="this machine's build"
stale=""
for cart in cairnlight glasskey_hall homefire sunward tidewatch updraft warmlings cinder_run lantern_wall ember_pinball spire_flight steamworks; do
    inp="$(launch_input "$cart")"
    # CAIRNLIGHT is pinned after 20 ticks, not 55: its first screen says MAKING THE LAND, and how far the bar is at a later tick depends on how fast
    # the store answers (the same build gave two pictures at tick 55, about half the runs each). At tick 20 the cart has run three ticks and no land
    # can have been asked for yet: the bar is empty on every machine.
    ticks=55; [ "$cart" = cairnlight ] && ticks=20
    first_game
    arm="$(qemu_q "$NATIVE" --headless --scripts-dir "$SCRIPTS" --saves-dir "$TMP/arm_$cart" --seed 42 --ticks "$ticks" --input "$inp")"
    arm_fnv="$(echo "$arm" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
    [ -n "$arm_fnv" ] || { echo "FAIL: no fb_fnv for $cart" >&2; echo "$arm" >&2; exit 1; }
    echo "$arm" | grep -q "DONE cart=$cart " || { echo "FAIL: the launcher did not start $cart" >&2; echo "$arm" >&2; exit 1; }
    if [ "$arm_fnv" != "${PIN_FNV[$cart]}" ]; then
        echo "FAIL: $cart $WHERE fb_fnv=$arm_fnv, pinned ${PIN_FNV[$cart]}" >&2
        # the rehearsal goes through all twelve, so that one run tells every value to renew
        if [ "$HOST" = 1 ]; then stale="$stale [$cart]=$arm_fnv"; continue; fi
        exit 1
    fi
    if [ -n "$HOST_BIN" ]; then
        host="$("$HOST_BIN" --headless --scripts-dir "$SCRIPTS" --saves-dir "$TMP/host_$cart" --seed 42 --ticks "$ticks" --input "$inp")"
        host_fnv="$(echo "$host" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
        [ "$host_fnv" = "$arm_fnv" ] || { echo "FAIL: $cart host=$host_fnv aarch64=$arm_fnv" >&2; exit 1; }
        echo "  [parity ok] launcher -> $cart: x64 host=$host_fnv == aarch64/glibc2.28=$arm_fnv"
    else
        echo "  [pinned ok] launcher -> $cart: $WHERE fb_fnv=$arm_fnv == the pinned host value (no --host-bin)"
    fi
done

if [ -n "$stale" ]; then
    echo "FAIL: a game's first frames changed. If that was meant, put these into PIN_FNV in $0:$stale" >&2; exit 1
fi
echo "== [4/6] real SDL2 2.0.9 (dummy video/audio) on the 720x720 ANS13 window"
win="$(SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy qemu_q "$NATIVE" --scripts-dir "$SCRIPTS" --saves-dir "$TMP/sdl_sv" --width 720 --height 720 --border handheld --seed 42 --ticks 5 --dump-window-ppm "$TMP/sdl720.ppm" 2>&1)" || { echo "$win" >&2; echo "FAIL: SDL run" >&2; exit 1; }
echo "$win" | grep -E 'WINDOW|warning' || true
echo "$win" | grep -q 'WINDOW border=handheld mode=handheld size=720x720 cells=4 screen=40,104,640,576' || { echo "FAIL: unexpected 720x720 layout" >&2; exit 1; }
first_game; hl="$(qemu_q "$NATIVE" --headless --scripts-dir "$SCRIPTS" --saves-dir "$TMP/hl_sv" --seed 42 --ticks 40 --input "10:8,11:0,14:8,15:0,20:16,21:0")"
first_game; sd="$(SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy qemu_q "$NATIVE" --scripts-dir "$SCRIPTS" --saves-dir "$TMP/sd_sv" --width 720 --height 720 --seed 42 --ticks 40 --input "10:8,11:0,14:8,15:0,20:16,21:0")"
hf="$(echo "$hl" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"; sf="$(echo "$sd" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
[ -n "$hf" ] && [ "$hf" = "$sf" ] || { echo "FAIL: SDL vs headless hash ($sf vs $hf)" >&2; exit 1; }
echo "  [ok] SDL2 window run == headless (fb_fnv=$sf)"
first_game; chord="$(SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy qemu_q "$NATIVE" --scripts-dir "$SCRIPTS" --saves-dir "$TMP/ch_sv" --width 720 --height 720 --seed 42 --ticks 140 --input "10:8,11:0,14:8,15:0,20:16,21:0,40:192,66:0,70:192")"
# two rows down, then A: the ninth game of the launcher's order (a fixed name here went stale when a game was added before it)
chord_cart="$(echo "$ORDER" | sed -n 9p)"
[ "$(echo "$chord" | grep -c 'BOOT launcher')" = 2 ] && echo "$chord" | grep -q "LAUNCH t=20 target=$chord_cart " || { echo "$chord" >&2; echo "FAIL: chord lifecycle" >&2; exit 1; }
ft="$(echo "$chord" | sed -n 's/.*ticks=\([0-9]*\).*/\1/p' | tail -1)"
[ -n "$ft" ] && [ "$ft" -lt 140 ] || { echo "FAIL: Select+Start did not quit (ticks=$ft)" >&2; exit 1; }
echo "  [ok] Select+Start chord: launcher -> $chord_cart -> menu -> quit at tick $ft"
# the synth's rate: the AUDIO line prints the scheduler's own rate, so a scheduler left at its default would show here
aud="$(echo "$win" | grep '^AUDIO ' || true)"
echo "$aud" | grep -q '^AUDIO driver=dummy rate=48000 requested=48000 have=48000 hw=0 source=default ' || { echo "$win" >&2; echo "FAIL: AUDIO line without EMBER_POCKET_AUDIO_RATE (want rate=48000 source=default): $aud" >&2; exit 1; }
aud="$(SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy EMBER_POCKET_AUDIO_RATE=32000 qemu_q "$NATIVE" --scripts-dir "$SCRIPTS" --saves-dir "$TMP/au_sv" --width 720 --height 720 --seed 42 --ticks 5 2>&1 | grep '^AUDIO ' || true)"
echo "$aud" | grep -q '^AUDIO driver=dummy rate=32000 requested=32000 have=32000 hw=0 source=env ' || { echo "FAIL: AUDIO line with EMBER_POCKET_AUDIO_RATE=32000: $aud" >&2; exit 1; }
echo "  [ok] AUDIO line: rate=48000 by default, rate=32000 with EMBER_POCKET_AUDIO_RATE=32000"

if [ "$HOST" = 1 ]; then
    echo "test_qemu_oldglibc: PASS (host rehearsal: steps 2 to 4 on this machine's build, nothing under QEMU)"
    exit 0
fi
if [ -n "$ZIP" ]; then
    echo "== [5/6] packaged zip: unpack and run headless"
    mkdir -p "$TMP/zip"; unzip -q "$ZIP" -d "$TMP/zip"
    out="$(qemu_q "$TMP/zip/emberpocket/ember_pocket_native" --headless --scripts-dir "$TMP/zip/emberpocket/scripts" --saves-dir "$TMP/zip/emberpocket/saves" --seed 42 --ticks 55 --input "10:8,11:0,14:2,15:0,18:2,19:0,22:2,23:0,28:16,29:0")"
    # one row down, three to the right, then A: the eighth game of the zip's own list
    zip_cart="$(cd "$TMP/zip/emberpocket/scripts" && ls -- *.ember | sed 's/\.ember$//' | grep -v -x launcher | LC_ALL=C sort | sed -n 8p)"
    echo "$out" | grep -q "DONE cart=$zip_cart ticks=55 launches=1" || { echo "$out" >&2; echo "FAIL: zip run" >&2; exit 1; }
    echo "  [ok] zip binary ran launcher -> $zip_cart"
else
    echo "== [5/6] (no --zip)"
fi

# The two wall-clock checks of console_headless_test that emulation tends to miss (not behaviour: the same source passes 3361/3361 on the
# x64 host). Matched by their text: any other FAIL line fails the run; missing one of these two is fine.
PIN_WALLCLOCK=("6000-global type-change swap with comments is fast" "the budget trap takes under 200 ms")
# headless_verdict FILE: every "FAIL" line of the saved console_headless_test output must be one of the PIN_WALLCLOCK checks (a quieter host may
# pass either, so neither is required to fail), and the summary "N checks, M failed" must agree with the number of FAIL lines (M = that count).
headless_verdict() {
    local f="$1" fails nfail l w known summary
    fails="$(grep '^FAIL' "$f" || true)"
    nfail="$(printf '%s' "$fails" | grep -c . || true)"
    while IFS= read -r l; do
        [ -n "$l" ] || continue
        known=0
        for w in "${PIN_WALLCLOCK[@]}"; do case "$l" in *"$w"*) known=1 ;; esac; done
        [ "$known" = 1 ] || { echo "FAIL: unexpected failing check: $l" >&2; return 1; }
    done <<< "$fails"
    summary="$(grep -E '^[0-9]+ checks, [0-9]+ failed$' "$f" | tail -1)"
    [ -n "$summary" ] || { echo "FAIL: no '<N> checks, <M> failed' summary line (the run did not finish?)" >&2; return 1; }
    [ "${summary#* checks, }" = "$nfail failed" ] || { echo "FAIL: summary '$summary' disagrees with $nfail FAIL line(s)" >&2; return 1; }
    echo "  [ok] $summary; every failing check is a known wall-clock miss ($nfail of ${#PIN_WALLCLOCK[@]}): emulation can exceed those limits, the x64 host passes 3361/3361"
}
if [ "$FULL_HT" -ne 1 ]; then
    echo "== [6/6] console_headless_test SKIPPED (opt in with --full-headless; about 47 minutes under QEMU)"
    echo "test_qemu_oldglibc: PASS (steps 1-5; step 6 skipped)"
    exit 0
fi
echo "== [6/6] console_headless_test --repo (all carts, bots and the committed golden.txt hashes produced on the host)"
HT_OUT="$TMP/headless_test.txt"
echo "  output: $HT_OUT (kept); progress every 5 minutes"
set +e
"${Q[@]}" "$HEADLESS" --repo "$REPO_ROOT" > "$HT_OUT" 2>"$TMP/headless_test.err" &
ht_pid=$!
ht_t0=$SECONDS
while kill -0 "$ht_pid" 2>/dev/null; do
    sleep 10
    if [ $(( (SECONDS - ht_t0) % 300 )) -lt 10 ]; then echo "  ... running for $(( (SECONDS - ht_t0) / 60 )) min, $(grep -c . "$HT_OUT" 2>/dev/null) lines of output"; fi
done
wait "$ht_pid"; ht_rc=$?
set -e
tail -5 "$HT_OUT"
echo "  finished in $(( (SECONDS - ht_t0) / 60 )) min, exit status $ht_rc"
headless_verdict "$HT_OUT" || exit 1
echo "test_qemu_oldglibc: PASS (steps 1-6; step 6: only known wall-clock misses, if any)"
