#!/usr/bin/env bash
# pocket_backends_e2e.sh BIN REPO - the real ember_pocket_native binary, end to end, on both backends
# (docs/planning/plan_CONSOLE_JIT.md 5.6). This is the coverage the machine-forbidden console/linux/test_headless.sh had for the
# launch/save/frame path, plus the backend choice (trust rule), the JIT quarantine marker and the PERF lines. Every run is
# --headless --no-audio with its own saves dir; nothing here touches the checkout. EMBER_RUNNER ("qemu-aarch64 -L ...") prefixes
# every run for a manual emulated run.
set -u
BIN="${1:?usage: $0 BIN REPO}"; REPO="${2:?usage: $0 BIN REPO}"
RUNNER_ARGS=()
[ -n "${EMBER_RUNNER:-}" ] && read -r -a RUNNER_ARGS <<< "$EMBER_RUNNER"
run() { ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" --headless --no-audio "$@"; }
fail=0
ok() { echo "ok:   $1"; }
bad() { echo "FAIL: $1"; fail=1; }
FIX="$REPO/console/tests/fixtures"
CARTS="$REPO/console/carts"
JITRE='backend: jit-(x64|arm64)'

. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk T pocket_e2e || exit 2

# A 4x4 24-bit BMP icon (the same bytes console/linux/test_headless.sh wrote).
make_icon() {
    printf '\x42\x4d\x66\x00\x00\x00\x00\x00\x00\x00\x36\x00\x00\x00' > "$1"
    printf '\x28\x00\x00\x00\x04\x00\x00\x00\x04\x00\x00\x00\x01\x00\x18\x00' >> "$1"
    printf '\x00\x00\x00\x00\x30\x00\x00\x00\x13\x0b\x00\x00\x13\x0b\x00\x00' >> "$1"
    printf '\x00\x00\x00\x00\x00\x00\x00\x00' >> "$1"
    local i
    for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16; do printf '\x1b\x7b\xf4' >> "$1"; done
}
# new_scripts DIR: a private scripts dir with the e2e launcher, game and icon.
new_scripts() {
    mkdir -p "$1"
    cp "$FIX/pocket_e2e_launcher.ember" "$1/launcher.ember"
    cp "$FIX/pocket_e2e_game.ember" "$1/pocket_e2e_game.ember"
    make_icon "$1/pocket_e2e_game.bmp"
}

# ---- 1. both backends, same results --------------------------------------------------------------------------------------------
new_scripts "$T/s_jit"; new_scripts "$T/s_int"
IN="10:16,11:0"
run --scripts-dir "$T/s_jit" --saves-dir "$T/sv_jit" --seed 42 --ticks 400 --input "$IN" --dump-ppm "$T/jit.ppm" >"$T/jit.out" 2>"$T/jit.err"; rj=$?
run --interp --scripts-dir "$T/s_int" --saves-dir "$T/sv_int" --seed 42 --ticks 400 --input "$IN" --dump-ppm "$T/int.ppm" >"$T/int.out" 2>"$T/int.err"; ri=$?
[ "$rj" = 0 ] && [ "$ri" = 0 ] && ok "launcher -> game, 400 ticks: exit 0 on both backends" || { bad "exit codes jit=$rj interp=$ri"; cat "$T/jit.err" "$T/int.err"; }
for k in 'BOOT launcher' 'CATALOG_OK' 'ICON_OK' 'LAUNCH_REQ' 'LAUNCH t=10 target=pocket_e2e_game' 'BOOT pocket_e2e_game' 'SAVE_WRITTEN' 'DONE cart=pocket_e2e_game'; do
    grep -q "$k" "$T/jit.out" && grep -q "$k" "$T/int.out" || bad "stdout is missing '$k' ($(grep -c "$k" "$T/jit.out") jit, $(grep -c "$k" "$T/int.out") interp)"
done
ok "stdout has the boot, catalog, icon and launch lines on both backends"
cmp -s "$T/jit.out" "$T/int.out" && ok "stdout (BOOT, LAUNCH, DONE with fb_fnv) is identical on both backends" || { bad "stdout differs between the backends"; diff "$T/jit.out" "$T/int.out" | head; }
cmp -s "$T/jit.ppm" "$T/int.ppm" && [ -s "$T/jit.ppm" ] && ok "the dumped PPM is byte-identical on both backends" || bad "the dumped PPM differs between the backends"
sj="$T/s_jit/pocket_e2e_game.epsav"; si="$T/s_int/pocket_e2e_game.epsav"
if [ -s "$sj" ] && cmp -s "$sj" "$si"; then
    [ "$(wc -c < "$sj" | tr -d ' ')" = 276 ] && [ "$(head -c 4 "$sj")" = EPSV ] && ok "the save file is identical on both backends (276 bytes, EPSV)" || bad "the save file is not a 276-byte EPSV file"
else
    bad "the save files differ or are missing"
fi
[ "$(grep -cE "$JITRE" "$T/jit.err")" = 2 ] && ok "the default run logged 'backend: jit-' for both loads (launcher, game)" || { bad "expected two jit lines: $(cat "$T/jit.err")"; }
[ "$(grep -c 'backend: interpreter (--interp)' "$T/int.err")" = 2 ] && ok "--interp logged 'backend: interpreter (--interp)' for both loads" || bad "--interp lines: $(cat "$T/int.err")"

# ---- 2. the environment switch -------------------------------------------------------------------------------------------------
new_scripts "$T/s_env"
e="$(EMBER_POCKET_INTERP=1 run --scripts-dir "$T/s_env" --saves-dir "$T/sv_env" --seed 42 --ticks 5 2>&1 >/dev/null)"
case "$e" in *'backend: interpreter (EMBER_POCKET_INTERP=1)'*) ok "EMBER_POCKET_INTERP=1 selects the interpreter and says why" ;; *) bad "EMBER_POCKET_INTERP=1: $e" ;; esac
e="$(EMBER_POCKET_INTERP=0 run --scripts-dir "$T/s_env" --saves-dir "$T/sv_env" --seed 42 --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE "$JITRE" && ok "EMBER_POCKET_INTERP=0 does not force the interpreter" || bad "EMBER_POCKET_INTERP=0: $e"

# ---- 3. the packaged layout and the trust rule ---------------------------------------------------------------------------------
mkdir -p "$T/pkg"
for c in ridge_run cinder_run last_ember launcher; do cp "$CARTS/$c.ember" "$T/pkg/$c.ember"; done
cp "$FIX/pocket_e2e_comm.ember" "$T/pkg/comm.ember"
printf '%s' '{"comm":{"version":"1.0.0","version_code":1,"official":false}}' > "$T/pkg/.market_meta.json"
for c in ridge_run cinder_run last_ember; do
    e="$(run --scripts-dir "$T/pkg" --saves-dir "$T/sv_pkg" --cart "$c" --seed 42 --ticks 3 2>&1 >/dev/null)"
    echo "$e" | grep -qE "$JITRE" && ok "packaged scripts/: $c runs on the JIT" || bad "packaged $c: $e"
done
e="$(run --scripts-dir "$T/pkg" --saves-dir "$T/sv_pkg" --cart comm --seed 42 --ticks 3 2>&1 >/dev/null)"
case "$e" in *'backend: interpreter (community market cart)'*) ok "a community Market cart runs on the interpreter" ;; *) bad "community cart: $e" ;; esac
# One process: launcher (JIT) -> community cart (interpreter) -> game (JIT again): the sticky preference is reset on every load.
new_scripts "$T/s_trust"
cp "$FIX/pocket_e2e_comm.ember" "$T/s_trust/comm.ember"
printf '%s' '{"comm":{"version":"1.0.0","version_code":1,"official":false}}' > "$T/s_trust/.market_meta.json"
run --scripts-dir "$T/s_trust" --saves-dir "$T/sv_trust" --seed 42 --ticks 60 --input "10:32,11:0" >"$T/trust.out" 2>"$T/trust.err"
seq="$(grep '^backend:' "$T/trust.err" | sed -e 's/backend: jit-.*/jit/' -e 's/backend: interpreter (community market cart)/community/' | tr '\n' ' ')"
[ "$seq" = "jit community jit " ] && ok "launcher (jit) -> community cart (interpreter) -> game (jit) in one process" || bad "backend sequence '$seq': $(cat "$T/trust.err")"
grep -q 'LAUNCH t=10 target=comm' "$T/trust.out" && grep -q 'BOOT pocket_e2e_game' "$T/trust.out" || bad "the trust run did not launch comm and then the game: $(cat "$T/trust.out")"

# A record that says official but keeps no proof (made before the proof existed) is a community record at the start; so is a game in a folder whose record file was damaged and moved aside.
new_scripts "$T/s_old"
cp "$FIX/pocket_e2e_comm.ember" "$T/s_old/old.ember"
printf '%s' '{"old":{"version":"1.0.0","version_code":1,"official":true}}' > "$T/s_old/.market_meta.json"
e="$(run --scripts-dir "$T/s_old" --saves-dir "$T/sv_old" --cart old --seed 42 --ticks 3 2>&1 >/dev/null)"
case "$e" in *'backend: interpreter (community market cart)'*) ok "an older official record without its proof runs on the interpreter" ;; *) bad "older record: $e" ;; esac
new_scripts "$T/s_dmg"
cp "$FIX/pocket_e2e_comm.ember" "$T/s_dmg/lost.ember"
printf '%s\n' 'a record file of this folder was damaged and was moved aside' > "$T/s_dmg/.market_meta.damaged"
e="$(run --scripts-dir "$T/s_dmg" --saves-dir "$T/sv_dmg" --cart lost --seed 42 --ticks 3 2>&1 >/dev/null)"
case "$e" in *'backend: interpreter (community market cart)'*) ok "a game without a record in a folder with a damage marker runs on the interpreter" ;; *) bad "damage marker: $e" ;; esac
# An export made by the page brings its own record file; the handheld's own record file stays, so a community game installed on the handheld is still one after unpacking.
new_scripts "$T/s_exp"
cp "$FIX/pocket_e2e_comm.ember" "$T/s_exp/onhand.ember"
cp "$FIX/pocket_e2e_comm.ember" "$T/s_exp/frompage.ember"
printf '%s' '{"onhand":{"version":"1.0.0","version_code":1,"official":false}}' > "$T/s_exp/.market_meta.json"
printf '%s' '{"frompage":{"version":"1.0.0","version_code":1,"official":false}}' > "$T/s_exp/.market_meta.export.json"
for g in onhand frompage; do
    e="$(run --scripts-dir "$T/s_exp" --saves-dir "$T/sv_exp" --cart "$g" --seed 42 --ticks 3 2>&1 >/dev/null)"
    case "$e" in *'backend: interpreter (community market cart)'*) ok "with an export's record file beside the handheld's own, $g runs on the interpreter" ;; *) bad "two record files, $g: $e" ;; esac
done

# ---- 4. the JIT quarantine marker ----------------------------------------------------------------------------------------------
new_scripts "$T/q"; cp "$FIX/pocket_e2e_hello.ember" "$T/q/hello.ember"
QS="$T/q_saves"; mkdir -p "$QS"
qrun() { run --jit-level 0 --scripts-dir "$T/q" --saves-dir "$QS" --cart hello --seed 42 "$@"; }   # level 0 whatever the build's default is: a crash above it costs the level first (4a)
# start_long: a run that never finishes on its own, until the marker shows up. Sets QPID.
start_long() {
    # exec: $QPID must be the binary itself (a function in the background would run in a subshell that the signal hits instead).
    ( export EMBER_POCKET_JIT_CLEAN_TICKS=100000000
      exec ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" --headless --no-audio --scripts-dir "$T/q" --saves-dir "$QS" --jit-level 0 --cart hello --seed 42 \
          --ticks 100000000 >/dev/null 2>&1 ) &
    QPID=$!
    local i
    for i in $(seq 1 200); do [ -e "$QS/jit.booting" ] && return 0; sleep 0.05; done
    return 1
}
start_long && ok "a JIT run arms jit.booting" || bad "jit.booting never appeared"
kill -TERM "$QPID" 2>/dev/null; wait "$QPID"; rc=$?
[ "$rc" = 0 ] && [ ! -e "$QS/jit.booting" ] && [ ! -e "$QS/jit.crashed" ] && ok "SIGTERM: exit 0, marker removed, no crash record" || bad "SIGTERM: rc=$rc, files: $(ls "$QS")"
start_long || bad "jit.booting never appeared (2)"
kill -SEGV "$QPID" 2>/dev/null; wait "$QPID"; rc=$?
[ "$rc" = 139 ] && [ -e "$QS/jit.crashed" ] && ok "SIGSEGV: the process dies of the signal (139) and jit.crashed exists" || bad "SIGSEGV: rc=$rc, files: $(ls "$QS")"
e="$(qrun --ticks 5 2>&1 >/dev/null)"
case "$e" in *'backend: interpreter (crash with the JIT last time; retrying the JIT next time)'*) ok "after one crash: one interpreter load" ;; *) bad "after one crash: $e" ;; esac
e="$(qrun --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE "$JITRE" && ok "then the JIT again" || bad "after the interpreter load: $e"
start_long || bad "jit.booting never appeared (3)"
kill -SEGV "$QPID" 2>/dev/null; wait "$QPID"
e="$(qrun --ticks 5 2>&1 >/dev/null)"
case "$e" in *'backend: interpreter (quarantined after 2 crashes'*) ok "after two crashes: persistent quarantine" ;; *) bad "after two crashes: $e" ;; esac
e="$(qrun --ticks 5 2>&1 >/dev/null)"
case "$e" in *'backend: interpreter (quarantined after 2 crashes'*) ok "the quarantine persists across starts" ;; *) bad "second start in quarantine: $e" ;; esac
e="$(qrun --jit-retry --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE "$JITRE" && ok "--jit-retry runs the JIT despite the quarantine" || bad "--jit-retry: $e"
qrun --jit-retry --ticks 400 >/dev/null 2>&1
[ ! -e "$QS/jit.booting" ] && ok "a clean 400-tick run leaves no marker" || bad "marker left after a clean run"
e="$(qrun --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE "$JITRE" && ok "a clean run (300 ticks) cleared the quarantine entry" || bad "after the clean run: $e"

# ---- 4a. the code generation level (docs/planning/plan_ARM_SPEED.md 4.1) ---------------------------------------------------------
LS="$T/l_saves"; mkdir -p "$LS"
lrun() { run --scripts-dir "$T/q" --saves-dir "$LS" --cart hello --seed 42 "$@"; }
for lv in 0 1 2; do
    e="$(lrun --jit-level $lv --ticks 5 2>&1 >/dev/null)"
    echo "$e" | grep -qE "backend: jit-(x64|arm64) level $lv\$" && ok "--jit-level $lv: the backend line names level $lv" || bad "--jit-level $lv: $e"
done
e="$(EMBER_JIT_LEVEL=1 lrun --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE 'backend: jit-(x64|arm64) level 1$' && ok "EMBER_JIT_LEVEL=1 selects level 1" || bad "EMBER_JIT_LEVEL=1: $e"
e="$(EMBER_JIT_LEVEL=1 lrun --jit-level 2 --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE 'backend: jit-(x64|arm64) level 2$' && ok "--jit-level beats EMBER_JIT_LEVEL" || bad "flag against variable: $e"
e="$(lrun --jit-level forward,layout --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE 'backend: jit-(x64|arm64) level custom$' && ok "a list of option words is level custom" || bad "option words: $e"
e="$(lrun --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE 'backend: jit-(x64|arm64) level [012]$' && ok "no flag, no variable: the build's default level is named" || bad "default level: $e"
e="$(lrun --jit-level 7 --ticks 5 2>&1 >/dev/null)"; rc=$?
case "$e" in *'error: --jit-level'*) ok "--jit-level 7 is refused with a message" ;; *) bad "--jit-level 7: $e" ;; esac
e="$(EMBER_JIT_LEVEL=samples lrun --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -q 'warning: ignoring EMBER_JIT_LEVEL' && echo "$e" | grep -qE 'backend: jit-(x64|arm64) level 0$' && ok "a bad EMBER_JIT_LEVEL warns and falls back to level 0" || bad "bad variable: $e"
# a crash above level 0: the next load is on the JIT at level 0, whatever --jit-level says; a crash at level 0 is today's
llong() {
    ( export EMBER_POCKET_JIT_CLEAN_TICKS=100000000
      exec ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" --headless --no-audio --scripts-dir "$T/q" --saves-dir "$LS" --cart hello --seed 42 \
          --jit-level 2 --ticks 100000000 >/dev/null 2>&1 ) &
    QPID=$!
    local i
    for i in $(seq 1 200); do [ -e "$LS/jit.booting" ] && return 0; sleep 0.05; done
    return 1
}
llong || bad "jit.booting never appeared (level 2)"
kill -SEGV "$QPID" 2>/dev/null; wait "$QPID"; rc=$?
[ "$rc" = 139 ] && ok "a crash at level 2: the process dies of the signal" || bad "level 2 crash: rc=$rc"
e="$(lrun --jit-level 2 --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE 'backend: jit-(x64|arm64) level 0$' && ok "after a crash at level 2: the JIT at level 0, not the interpreter" || bad "after a level 2 crash: $e"
e="$(lrun --jit-level 2 --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE 'backend: jit-(x64|arm64) level 0$' && ok "and it stays at level 0 on the next start" || bad "second start: $e"
e="$(lrun --jit-level 2 --jit-retry --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE 'backend: jit-(x64|arm64) level 2$' && ok "--jit-retry asks for level 2 again" || bad "--jit-retry level: $e"
e="$(EMBER_JIT_LEVEL=2 lrun --ticks 400 2>&1 >/dev/null)"
e="$(EMBER_JIT_LEVEL=2 lrun --ticks 5 2>&1 >/dev/null)"
echo "$e" | grep -qE 'backend: jit-(x64|arm64) level 0$' && ok "300 clean ticks at level 0 do not lift the move" || bad "after clean ticks: $e"
( export EMBER_POCKET_JIT_CLEAN_TICKS=100000000
  exec ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" --headless --no-audio --scripts-dir "$T/q" --saves-dir "$LS" --jit-level 0 --cart hello --seed 42 \
      --ticks 100000000 >/dev/null 2>&1 ) &
QPID=$!
for i in $(seq 1 200); do [ -e "$LS/jit.booting" ] && break; sleep 0.05; done
kill -SEGV "$QPID" 2>/dev/null; wait "$QPID"
e="$(lrun --ticks 5 2>&1 >/dev/null)"
case "$e" in *'backend: interpreter (crash with the JIT last time; retrying the JIT next time)'*) ok "then a crash at level 0: one interpreter load" ;; *) bad "level 0 crash: $e" ;; esac

# ---- 4b. the packaged launcher runs a fresh copy of the binary at every launch (noexec SD card): strikes must survive it ----------
QC="$T/qc_saves"; mkdir -p "$QC"
CN=0
cbin() {   # a new copy with a new mtime, like the launcher's /dev/shm copy
    CN=$((CN + 1)); mkdir -p "$T/qc_bin.$CN"
    cp "$BIN" "$T/qc_bin.$CN/ember_pocket_native"; touch -d "@$((1700000000 + CN * 100))" "$T/qc_bin.$CN/ember_pocket_native"
    CBIN="$T/qc_bin.$CN/ember_pocket_native"
}
crash_copy() {
    cbin
    ( export EMBER_POCKET_JIT_CLEAN_TICKS=100000000
      exec ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$CBIN" --headless --no-audio --scripts-dir "$T/q" --saves-dir "$QC" --jit-level 0 --cart hello --seed 42 \
          --ticks 100000000 >/dev/null 2>&1 ) &
    QPID=$!
    local i
    for i in $(seq 1 200); do [ -e "$QC/jit.booting" ] && break; sleep 0.05; done
    kill -SEGV "$QPID" 2>/dev/null; wait "$QPID" 2>/dev/null; true
}
crun_copy() { cbin; ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$CBIN" --headless --no-audio --scripts-dir "$T/q" --saves-dir "$QC" --jit-level 0 --cart hello --seed 42 --ticks 5 2>&1 >/dev/null; }
crash_copy; e="$(crun_copy)"
case "$e" in *'crash with the JIT last time'*) ok "copy: one interpreter load after a crash" ;; *) bad "copy, after one crash: $e" ;; esac
e="$(crun_copy)"; echo "$e" | grep -qE "$JITRE" && ok "copy: then the JIT again" || bad "copy, after the interpreter load: $e"
crash_copy; e="$(crun_copy)"
case "$e" in *'quarantined after 2 crashes'*) ok "copy: two crashes across two different copies of the binary quarantine the cart" ;; *) bad "copy, after two crashes: $e" ;; esac

# ---- 4c. the images of the carts (console/native/cart_store.hpp): after a crash, at whatever level, none of them is used again -------
IM="$T/im"; mkdir -p "$IM/scripts" "$IM/saves"
{ cat "$FIX/pocket_e2e_hello.ember"; for i in $(seq 1 700); do echo "// a line of a long text: only a large cart has an image"; done; } > "$IM/scripts/hello.ember"
irun() { EMBER_CART_IMAGES=on EMBER_LOAD_TIMING=1 run --scripts-dir "$IM/scripts" --saves-dir "$IM/saves" --cart hello --seed 42 "$@" 2>&1 >/dev/null | grep 'cart images'; }
images() { find "$IM/cart_images" -name 'ci_*.bin' 2>/dev/null | wc -l | tr -d ' '; }
e="$(irun --jit-level 2 --ticks 400)"
if [ "$(images)" = 0 ]; then
    echo "skip: no image is stored here (no number of the device, or the program has no build number): $e"
else
    for lv in 2 0; do
        irun --jit-level $lv --ticks 400 >/dev/null
        e="$(irun --jit-level $lv --ticks 400)"
        case "$e" in *' taken=1 '*) ok "control: a start after clean runs takes the cart from its image (level $lv)" ;; *) bad "no image was used before the crash (level $lv): $e" ;; esac
        ( export EMBER_POCKET_JIT_CLEAN_TICKS=100000000 EMBER_CART_IMAGES=on
          exec ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" --headless --no-audio --scripts-dir "$IM/scripts" --saves-dir "$IM/saves" --cart hello --seed 42 \
              --jit-level $lv --ticks 100000000 >/dev/null 2>&1 ) &
        QPID=$!
        for i in $(seq 1 200); do [ -e "$IM/saves/jit.booting" ] && break; sleep 0.05; done
        grep -q "^level $lv\$" "$IM/saves/jit.booting" || bad "the marker does not name level $lv: $(cat "$IM/saves/jit.booting")"
        kill -SEGV "$QPID" 2>/dev/null; wait "$QPID"
        [ "$(images)" = 1 ] || bad "the crash itself took the image away (level $lv)"
        e="$(irun --jit-level $lv --ticks 5)"
        case "$e" in *' taken=0 refused=0 made=1'*) ok "after a crash at level $lv the image is forgotten: compiled from the text, and a new one is stored" ;; *) bad "after a crash at level $lv: $e" ;; esac
    done
fi

# ---- 4d. hostile games with the real program: at every level the same message and the same place as on the interpreter, a trap is no crash, the next game runs ------
HS="$T/h_saves"; mkdir -p "$HS"
hrun() { run --scripts-dir "$T/h" --saves-dir "$HS" --seed 42 --ticks 300 "$@"; }
new_scripts "$T/h"
trapped=0; same=0
for c in jit_trap_bounds jit_trap_budget jit_trap_depth jit_trap_div jit_trap_native_budget trap_oob trap_recursion trap_loop trap_rect trap_entry; do
    cp "$FIX/$c.ember" "$T/h/$c.ember"
    want="$(hrun --cart $c --interp 2>&1 >/dev/null)"; wrc=$?
    want="$(printf '%s\n' "$want" | grep -v '^backend:\|^COST')"
    case "$want" in *trap*|*budget*|*recurs*) trapped=$((trapped + 1)) ;; *) bad "control: $c does not end in a trap on the interpreter: $want" ;; esac
    for lv in 0 1 2; do
        got="$(hrun --cart $c --jit-level $lv 2>&1 >/dev/null)"; rc=$?
        printf '%s\n' "$got" | grep -qE "backend: jit-(x64|arm64) level $lv\$" || bad "$c, level $lv: did not run on the JIT at that level: $got"
        got="$(printf '%s\n' "$got" | grep -v '^backend:\|^COST')"
        [ "$rc" = "$wrc" ] && [ "$got" = "$want" ] && same=$((same + 1)) || bad "$c, level $lv: exit $rc (interpreter $wrc), says: $got -- the interpreter says: $want"
        [ ! -e "$HS/jit.booting" ] && [ ! -e "$HS/jit.crashed" ] || bad "$c, level $lv: a trap left a crash marker"
    done
done
[ "$trapped" = 10 ] && [ "$same" = 30 ] && ok "10 hostile games, levels 0, 1 and 2: message, line and column as on the interpreter, no crash marker" || bad "hostile games: $trapped of 10 trapped, $same of 30 the same"
e="$(hrun --cart pocket_e2e_game --jit-level 2 2>&1 >/dev/null)"; rc=$?
[ "$rc" = 0 ] && printf '%s\n' "$e" | grep -qE 'backend: jit-(x64|arm64) level 2$' && ok "after them another game runs at level 2" || bad "a game after the hostile ones: exit $rc, $e"

# ---- 5. PERF -------------------------------------------------------------------------------------------------------------------
new_scripts "$T/p"; cp "$FIX/pocket_e2e_hello.ember" "$T/p/hello.ember"
e="$(EMBER_POCKET_PERF=1 run --scripts-dir "$T/p" --saves-dir "$T/p_sv" --cart hello --seed 42 --ticks 120 2>&1 >/dev/null)"
echo "$e" | grep -qE '^PERF_SUMMARY t=[0-9]+ ticks=120 tick_ms_p50=[0-9]+\.[0-9]{2} tick_ms_p99=[0-9]+\.[0-9]{2} tick_ms_p999=[0-9]+\.[0-9] tick_ms_max=[0-9]+\.[0-9] slow=[0-9]+ backend=jit-(x64|arm64) level=[0-2]$' \
    && ok "PERF_SUMMARY has the documented format with a jit backend and its level" || bad "PERF_SUMMARY: $e"
e="$(EMBER_POCKET_PERF=1 run --interp --scripts-dir "$T/p" --saves-dir "$T/p_sv" --cart hello --seed 42 --ticks 120 2>&1 >/dev/null)"
echo "$e" | grep -qE '^PERF_SUMMARY t=[0-9]+ ticks=120 .* backend=interp$' && ok "PERF_SUMMARY says backend=interp under --interp" || bad "PERF_SUMMARY (interp): $e"
e="$(run --scripts-dir "$T/p" --saves-dir "$T/p_sv" --cart hello --seed 42 --ticks 20 2>&1 >/dev/null)"
case "$e" in *PERF*) bad "PERF lines without EMBER_POCKET_PERF=1: $e" ;; *) ok "no PERF lines unless EMBER_POCKET_PERF=1" ;; esac

# ---- 6. a game that starts a game that starts a game ---------------------------------------------------------------------------
# Two games ask for each other in every tick, save and write to the log: the starts are taken once in sixty ticks (the same on every
# machine: counted in ticks), every one of them writes the save, and the log of the whole chain stays inside one run's limit.
mkdir -p "$T/ch"
LINE="$(printf 'x%.0s' $(seq 1 180))"
for pair in "ping pong" "pong ping"; do
    set -- $pair
    cat > "$T/ch/$1.ember" <<EOF2
global t: i64 = 0;
@on_tick
fn tick() {
    t += 1;
    save(0, load(0) + 1);
    for (let mut i: i64 = 0; i < 40; i += 1) { trace("$LINE"); }
    let n: u8[] = "$2"; cart_launch_name(n);
}
EOF2
done
run --scripts-dir "$T/ch" --saves-dir "$T/ch_sv" --cart ping --seed 42 --ticks 400 >"$T/ch.out" 2>"$T/ch.err"; rc=$?
n="$(grep -c '^LAUNCH t=' "$T/ch.out")"
[ "$rc" = 0 ] && [ "$n" = 7 ] && grep -q '^LAUNCH t=0 target=pong' "$T/ch.out" && grep -q '^LAUNCH t=60 target=ping' "$T/ch.out" && grep -q '^LAUNCH t=360 target=pong' "$T/ch.out" \
    && ok "two games that start each other in every tick: 7 starts in 400 ticks, at ticks 0, 60, ... 360" || bad "game chain: exit $rc, $n starts: $(grep '^LAUNCH' "$T/ch.out" | head -3 | tr '\n' ' ')"
sz="$(wc -c < "$T/ch.out")"
[ "$sz" -gt 1000000 ] && [ "$sz" -lt 1200000 ] && grep -q 'the rest is dropped' "$T/ch.out" && ok "the chain's log stays inside one run's limit ($sz bytes)" || bad "game chain: the log has $sz bytes"
[ -s "$T/ch/ping.epsav" ] && [ -s "$T/ch/pong.epsav" ] && ok "both games of the chain have their saves" || bad "game chain: a save is missing: $(ls "$T/ch")"

[ "$fail" = 0 ] && echo "pocket_backends_e2e: all ok" || echo "pocket_backends_e2e: FAILED"
exit "$fail"
