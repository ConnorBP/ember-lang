#!/bin/bash
# tools/check_no_fma.sh [--objdump CMD] FILE_OR_DIR...   fail (exit 1) when an AArch64 object file holds a fused multiply-add
# tools/check_no_fma.sh --selftest [--cxx CMD] [--objdump CMD]   prove the check on a function built with and without -ffp-contract=off
#
# Why (docs/planning/plan_ARM_SPEED.md rule 3): games must give the same numbers on every platform, and GCC fuses a*b+c into one rounding on
# AArch64 unless -ffp-contract=off. Run it on our OWN object files (console core, display, sound), never on a finished program: the C library
# in it holds fused instructions (fmla, fmls, fmadd, fmsub, fnmadd, fnmsub) of its own.
# Exit codes: 0 clean (or selftest passed), 1 a fused instruction was found (or the selftest failed), 2 usage or tool missing, 77 selftest
# has no AArch64 compiler on this machine.
set -u
OBJDUMP=""; CXX=""; SELF=0; ARGS=()
while [ $# -gt 0 ]; do
  case "$1" in
    --objdump) OBJDUMP="$2"; shift 2 ;;
    --cxx) CXX="$2"; shift 2 ;;
    --selftest) SELF=1; shift ;;
    *) ARGS+=("$1"); shift ;;
  esac
done
if [ -z "$OBJDUMP" ]; then
  if command -v aarch64-linux-gnu-objdump >/dev/null 2>&1; then OBJDUMP=aarch64-linux-gnu-objdump
  elif [ "$(uname -m)" = aarch64 ] && command -v objdump >/dev/null 2>&1; then OBJDUMP=objdump
  fi
fi
PATTERN='[[:space:]](fmla|fmls|fmadd|fmsub|fnmadd|fnmsub)[[:space:]]'

# check_one FILE: prints the first fused instructions of a file; returns 1 when there are any
check_one() {
  local hits
  hits=$("$OBJDUMP" -d --no-show-raw-insn "$1" 2>/dev/null | grep -E "$PATTERN" | head -3)
  if [ -n "$hits" ]; then echo "FUSED: $1"; echo "$hits"; return 1; fi
  return 0
}

if [ "$SELF" = 1 ]; then
  if [ -z "$CXX" ]; then
    if command -v aarch64-linux-gnu-g++ >/dev/null 2>&1; then CXX=aarch64-linux-gnu-g++
    elif [ "$(uname -m)" = aarch64 ] && command -v g++ >/dev/null 2>&1; then CXX=g++
    fi
  fi
  if [ -z "$CXX" ] || [ -z "$OBJDUMP" ]; then echo "no AArch64 compiler or objdump here: skipped"; exit 77; fi
  T=$(mktemp -d) || exit 2
  trap 'rm -f -- "$T/f.cpp" "$T/on.o" "$T/off.o"; rmdir -- "$T" 2>/dev/null || true' EXIT INT TERM
  cat > "$T/f.cpp" <<'EOC'
#include <arm_neon.h>
float fused_scalar(float a, float b, float c) { return a * b + c; }
float32x4_t fused_vector(float32x4_t a, float32x4_t b, float32x4_t c) { return vaddq_f32(vmulq_f32(a, b), c); }
EOC
  rc=0
  "$CXX" -O2 -ffp-contract=fast -c "$T/f.cpp" -o "$T/on.o" || { echo "selftest: compile failed"; rc=2; }
  "$CXX" -O2 -ffp-contract=off -c "$T/f.cpp" -o "$T/off.o" || { echo "selftest: compile failed"; rc=2; }
  if [ $rc = 0 ]; then
    if check_one "$T/on.o" >/dev/null; then echo "selftest FAILED: a fused multiply-add put in on purpose was not found"; rc=1; fi
    if ! check_one "$T/off.o" >/dev/null; then echo "selftest FAILED: -ffp-contract=off code was reported as fused"; rc=1; fi
  fi
  [ $rc = 0 ] && echo "check_no_fma selftest: ok (found the fused code, passed the plain code)"
  exit $rc
fi

[ -n "$OBJDUMP" ] || { echo "no AArch64 objdump (aarch64-linux-gnu-objdump); use --objdump"; exit 2; }
[ ${#ARGS[@]} -gt 0 ] || { echo "usage: check_no_fma.sh [--objdump CMD] FILE_OR_DIR..."; exit 2; }
files=0; bad=0
while IFS= read -r f; do
  files=$((files + 1))
  check_one "$f" || bad=$((bad + 1))
done < <(find "${ARGS[@]}" -type f -name '*.o' 2>/dev/null | sort)
[ $files -gt 0 ] || { echo "no object files in: ${ARGS[*]}"; exit 2; }
echo "check_no_fma: $files object files, $bad with fused instructions"
[ $bad = 0 ]
