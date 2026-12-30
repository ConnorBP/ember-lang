#!/usr/bin/env bash
# tools/ans13_lang_suite.sh - run tests/run_lang_tests.sh with AArch64 binaries (docs/planning/plan_CONSOLE_JIT.md section 6).
#
# Never deletes directories. Uses tar-over-ssh (no scp/sftp required on EmuELEC/ArkOS images).
#
# Usage:
#   tools/ans13_lang_suite.sh --host USER@HOST --build DIR [--remote-dir DIR] [--repo DIR]
#   tools/ans13_lang_suite.sh --local --build DIR [--repo DIR]
#
# Defaults:
#   --remote-dir  /storage/roms/ports/emberpocket_test  (avoids RAM-backed /tmp on RK3326 handhelds)
#   --repo        repository root containing tests/run_lang_tests.sh and tests/lang/
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HOST=""
BUILD_DIR=""
REMOTE_DIR="/storage/roms/ports/emberpocket_test"
LOCAL=0

usage() { sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'; }

while [ $# -gt 0 ]; do
    case "$1" in
        --host) HOST="${2:-}"; shift 2 ;;
        --build) BUILD_DIR="${2:-}"; shift 2 ;;
        --remote-dir) REMOTE_DIR="${2:-}"; shift 2 ;;
        --repo) REPO_ROOT="${2:-}"; shift 2 ;;
        --local) LOCAL=1; shift ;;
        --help|-h) usage; exit 0 ;;
        *) echo "error: unknown argument '$1'" >&2; usage >&2; exit 2 ;;
    esac
done

[ -n "$BUILD_DIR" ] && [ -d "$BUILD_DIR" ] || { echo "error: --build DIR must exist" >&2; exit 2; }
for b in ember_cli ember_check sema_check; do
    [ -x "$BUILD_DIR/$b" ] || { echo "error: missing executable $BUILD_DIR/$b" >&2; exit 2; }
done
[ -f "$REPO_ROOT/tests/run_lang_tests.sh" ] && [ -d "$REPO_ROOT/tests/lang" ] || {
    echo "error: --repo must contain tests/run_lang_tests.sh and tests/lang/" >&2; exit 2;
}

if [ "$LOCAL" -eq 1 ]; then
    echo "ans13_lang_suite: running locally in $REPO_ROOT against $BUILD_DIR"
    (cd "$REPO_ROOT" && bash tests/run_lang_tests.sh "$BUILD_DIR")
    exit $?
fi

[ -n "$HOST" ] || { echo "error: pass --host USER@HOST or --local" >&2; usage >&2; exit 2; }
case "$REMOTE_DIR" in
    /*) ;;
    *) echo "error: --remote-dir must be an absolute path" >&2; exit 2 ;;
esac
case "$REMOTE_DIR" in
    *[\'\"\\\;\$\`\|\&\<\>\(\)\ \	]*) echo "error: --remote-dir contains disallowed characters" >&2; exit 2 ;;
esac

echo "ans13_lang_suite: staging to $HOST:$REMOTE_DIR"
ssh -o BatchMode=yes "$HOST" "mkdir -p '$REMOTE_DIR/build' '$REMOTE_DIR/repo/tests'"

for b in ember_cli ember_check sema_check; do
    echo "ans13_lang_suite: copying $b"
    ssh -o BatchMode=yes "$HOST" "cat > '$REMOTE_DIR/build/$b.part' && chmod 755 '$REMOTE_DIR/build/$b.part' && mv -f '$REMOTE_DIR/build/$b.part' '$REMOTE_DIR/build/$b'" < "$BUILD_DIR/$b"
done

echo "ans13_lang_suite: copying tests/run_lang_tests.sh and tests/lang/"
tar -C "$REPO_ROOT" -czf - tests/run_lang_tests.sh tests/lang | ssh -o BatchMode=yes "$HOST" "tar -xzf - -C '$REMOTE_DIR/repo'"

echo "ans13_lang_suite: running suite on $HOST"
ssh -o BatchMode=yes "$HOST" "cd '$REMOTE_DIR/repo' && nice -n 5 bash tests/run_lang_tests.sh '$REMOTE_DIR/build'"
