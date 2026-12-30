#!/usr/bin/env bash
# tools/ans13_jit_check.sh - verify console JIT parity on real ARM64 hardware (docs/planning/plan_CONSOLE_JIT.md Stage 6).
#
# Never deletes directories. Uses an empty fallback allowlist (/dev/null) so ANY fallback to the interpreter fails,
# and exits non-zero on any DIFF, FALLBACK, TRAP, or ERROR.
#
# Usage:
#   tools/ans13_jit_check.sh --host USER@HOST --build DIR [--remote-dir DIR] [--ticks N] [--level L] [--with-lang]
#   tools/ans13_jit_check.sh --local --build DIR [--ticks N] [--level L] [--carts DIR] [--with-lang]
#
# Defaults:
#   --remote-dir  /storage/roms/ports/emberpocket_test  (avoids RAM-backed /tmp on RK3326 handhelds)
#   --ticks       1800
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HOST=""
BUILD_DIR=""
REMOTE_DIR="/storage/roms/ports/emberpocket_test"
CARTS_DIR="$REPO_ROOT/console/carts"
TICKS=1800
LEVEL=""
LOCAL=0
WITH_LANG=0

usage() { sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; }

while [ $# -gt 0 ]; do
    case "$1" in
        --host) HOST="${2:-}"; shift 2 ;;
        --build) BUILD_DIR="${2:-}"; shift 2 ;;
        --remote-dir) REMOTE_DIR="${2:-}"; shift 2 ;;
        --carts) CARTS_DIR="${2:-}"; shift 2 ;;
        --ticks) TICKS="${2:-}"; shift 2 ;;
        --level) LEVEL="${2:-}"; shift 2 ;;
        --local) LOCAL=1; shift ;;
        --with-lang) WITH_LANG=1; shift ;;
        --help|-h) usage; exit 0 ;;
        *) echo "error: unknown argument '$1'" >&2; usage >&2; exit 2 ;;
    esac
done

case "$TICKS" in ''|*[!0-9]*) echo "error: --ticks must be a positive integer" >&2; exit 2 ;; esac
[ "$TICKS" -gt 0 ] || { echo "error: --ticks must be a positive integer" >&2; exit 2; }
[ -n "$BUILD_DIR" ] && [ -d "$BUILD_DIR" ] || { echo "error: --build DIR must exist" >&2; exit 2; }
[ -x "$BUILD_DIR/console_run" ] || { echo "error: missing executable $BUILD_DIR/console_run" >&2; exit 2; }
[ -d "$CARTS_DIR" ] || { echo "error: missing carts directory $CARTS_DIR" >&2; exit 2; }
[ -f "$REPO_ROOT/tools/perf/cart_cmp.sh" ] && [ -f "$REPO_ROOT/tools/perf/input.txt" ] || {
    echo "error: missing tools/perf/cart_cmp.sh or input.txt" >&2; exit 2;
}

LVL_ARGS=()
[ -n "$LEVEL" ] && LVL_ARGS=(-L "$LEVEL")

rc=0
if [ "$LOCAL" -eq 1 ]; then
    echo "ans13_jit_check: running cart_cmp.sh locally (no fallback allowed)"
    bash "$REPO_ROOT/tools/perf/cart_cmp.sh" -n "$TICKS" -a aarch64 -l /dev/null -i "$REPO_ROOT/tools/perf/input.txt" ${LVL_ARGS[@]+"${LVL_ARGS[@]}"} "$BUILD_DIR/console_run" "$CARTS_DIR" || rc=1
    if [ "$WITH_LANG" -eq 1 ]; then
        bash "$REPO_ROOT/tools/ans13_lang_suite.sh" --local --build "$BUILD_DIR" --repo "$REPO_ROOT" || rc=1
    fi
    exit "$rc"
fi

[ -n "$HOST" ] || { echo "error: pass --host USER@HOST or --local" >&2; usage >&2; exit 2; }
case "$REMOTE_DIR" in
    /*) ;;
    *) echo "error: --remote-dir must be an absolute path" >&2; exit 2 ;;
esac
case "$REMOTE_DIR" in
    *[\'\"\\\;\$\`\|\&\<\>\(\)\ \	]*) echo "error: --remote-dir contains disallowed characters" >&2; exit 2 ;;
esac
case "$LEVEL" in
    *[\'\"\\\;\$\`\|\&\<\>\(\)]*) echo "error: --level contains disallowed characters" >&2; exit 2 ;;
esac

echo "ans13_jit_check: staging to $HOST:$REMOTE_DIR"
ssh -o BatchMode=yes "$HOST" "mkdir -p '$REMOTE_DIR/build' '$REMOTE_DIR/perf' '$REMOTE_DIR/carts'"

echo "ans13_jit_check: copying console_run"
ssh -o BatchMode=yes "$HOST" "cat > '$REMOTE_DIR/build/console_run.part' && chmod 755 '$REMOTE_DIR/build/console_run.part' && mv -f '$REMOTE_DIR/build/console_run.part' '$REMOTE_DIR/build/console_run'" < "$BUILD_DIR/console_run"

echo "ans13_jit_check: copying tools/perf and carts"
tar -C "$REPO_ROOT/tools/perf" -czf - cart_cmp.sh input.txt | ssh -o BatchMode=yes "$HOST" "tar -xzf - -C '$REMOTE_DIR/perf'"
tar -C "$CARTS_DIR" -czf - . | ssh -o BatchMode=yes "$HOST" "tar -xzf - -C '$REMOTE_DIR/carts'"

lvl_flag=""
[ -n "$LEVEL" ] && lvl_flag="-L '$LEVEL'"
echo "ans13_jit_check: running cart_cmp.sh on $HOST (no fallback allowed)"
ssh -o BatchMode=yes "$HOST" "chmod 755 '$REMOTE_DIR/perf/cart_cmp.sh' && nice -n 5 bash '$REMOTE_DIR/perf/cart_cmp.sh' -n '$TICKS' -a aarch64 -l /dev/null -i '$REMOTE_DIR/perf/input.txt' $lvl_flag '$REMOTE_DIR/build/console_run' '$REMOTE_DIR/carts'" || rc=1

if [ "$WITH_LANG" -eq 1 ]; then
    bash "$REPO_ROOT/tools/ans13_lang_suite.sh" --host "$HOST" --build "$BUILD_DIR" --remote-dir "$REMOTE_DIR" --repo "$REPO_ROOT" || rc=1
fi

exit "$rc"
