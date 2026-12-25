#!/usr/bin/env bash
# test_start_thread.sh POCKET_NATIVE REPO - a windowed start loads its first cart on a thread of its own; that thread must give the cart
# what the main thread would: the same backend. The core decides at load time, from the stack of the thread that loads, whether the cart's
# machine code fits, so a loader thread of the default size (2 MiB with glibc under "ulimit -s unlimited") put a large game on the
# interpreter. Also: a first cart that does not compile ends the windowed start with status 2, as a start without the thread does.
# Exit 77 (SKIP) without SDL2, without a JIT on this machine, or where the stack limit cannot be lifted. Nothing is deleted: the few
# small files live in a fresh mktemp -d.
set -u
BIN="${1:?usage: $0 POCKET_NATIVE REPO}"; REPO="${2:?usage: $0 POCKET_NATIVE REPO}"
RUNNER_ARGS=()
[ -n "${EMBER_RUNNER:-}" ] && read -r -a RUNNER_ARGS <<< "$EMBER_RUNNER"
TMP="$(mktemp -d)"; mkdir -p "$TMP/saves" "$TMP/bad"
fail() { echo "FAIL: $*"; exit 1; }
# run <stack limit|-> <overlap 0|1> <cart>: prints the program's output
run() {
  ( [ "$1" = "-" ] || ulimit -s "$1" || exit 99
    SDL_VIDEODRIVER="${VIDEO:-dummy}" SDL_AUDIODRIVER=dummy EMBER_LOAD_OVERLAP="$2" timeout -k 5 120 ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" \
      --scripts-dir "$REPO/console/carts" --saves-dir "$TMP/saves" --cart "$3" --no-audio --ticks 3 --seed 42 2>&1 )
}
backend() { printf '%s\n' "$1" | grep -m1 '^backend: ' | sed 's/ (stack: .*//'; }   # (the numbers of a "does not fit" differ by a few KiB)

out="$(run - 0 cairnlight)"; rc=$?
case "$out" in *"built without SDL2"*|*"SDL2 not available"*|*"requires SDL2"*) echo "SKIP: $out"; exit 77 ;; esac
[ $rc -eq 0 ] || fail "the plain start exited $rc: $out"
want="$(backend "$out")"
case "$want" in "backend: jit-"*) ;; *) echo "SKIP: no JIT here ($want)"; exit 77 ;; esac

out="$(run - 1 cairnlight)"; rc=$?
[ $rc -eq 0 ] || fail "the start with the loader thread exited $rc: $out"
[ "$(backend "$out")" = "$want" ] || fail "loader thread: '$(backend "$out")', the main thread gets '$want'"

( ulimit -s unlimited ) 2>/dev/null || { echo "SKIP: the stack limit cannot be lifted here"; exit 77; }
out="$(run unlimited 0 cairnlight)"; rc=$?
[ $rc -eq 0 ] || fail "unlimited stack, plain start exited $rc: $out"
want_u="$(backend "$out")"
out="$(run unlimited 1 cairnlight)"; rc=$?
[ $rc -eq 0 ] || fail "unlimited stack, start with the loader thread exited $rc: $out"
[ "$(backend "$out")" = "$want_u" ] || fail "unlimited stack limit: the loader thread gives '$(backend "$out")', the main thread '$want_u'"

# a small stack (2 MiB, less than a large game's machine code needs): the interpreter either way, not the JIT from a roomier thread
if ( ulimit -s 2048 ) 2>/dev/null; then
  out="$(run 2048 0 cairnlight)"; rc=$?
  [ $rc -eq 0 ] || fail "2 MiB stack, plain start exited $rc: $out"
  want_s="$(backend "$out")"
  out="$(run 2048 1 cairnlight)"; rc=$?
  [ $rc -eq 0 ] || fail "2 MiB stack, start with the loader thread exited $rc: $out"
  [ "$(backend "$out")" = "$want_s" ] || fail "2 MiB stack limit: the loader thread gives '$(backend "$out")', the main thread '$want_s'"
fi

# a first cart that does not compile: status 2 either way, and the error names the cart
printf 'fn broken( {\n' > "$TMP/bad/bad.ember"
for ov in 0 1; do
  out="$(run - "$ov" "$TMP/bad/bad.ember")"; rc=$?
  [ $rc -eq 2 ] || fail "a broken first cart (overlap=$ov) exited $rc, want 2: $out"
  case "$out" in *"failed to load cart"*) ;; *) fail "a broken first cart (overlap=$ov): no error line: $out" ;; esac
done
# the window cannot be made (no such video driver): a cart that does not load is still 2, a cart that loads says 1 (the window), both with the thread
for ov in 0 1; do
  out="$(VIDEO=no-such-driver run - "$ov" "$TMP/bad/bad.ember")"; rc=$?
  [ $rc -eq 2 ] || fail "a broken first cart and no window (overlap=$ov) exited $rc, want 2: $out"
done
out="$(VIDEO=no-such-driver run - 1 cairnlight)"; rc=$?
[ $rc -ne 0 ] && [ $rc -ne 2 ] || fail "a good cart and no window exited $rc, want a failure that is not 2 (the window's): $out"
echo "PASS: the loader thread gives the first cart the main thread's backend ($want; unlimited stack: $want_u); a broken cart ends with 2, also without a window"
