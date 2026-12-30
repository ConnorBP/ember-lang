#!/usr/bin/env bash
# check_no_jit.sh <path/to/libember.a>
# Build-level proof that an EMBER_NO_JIT libember archive contains no executable-
# memory, W^X, icache, or JIT-thunk symbol references (GA-IOS-01).
set -euo pipefail

if [ $# -ne 1 ]; then
    echo "usage: $0 <path/to/libember.a>" >&2
    exit 2
fi

LIB="$1"
if [ ! -f "$LIB" ]; then
    echo "check_no_jit: missing archive: $LIB" >&2
    exit 2
fi

NM_BIN="${NM:-nm}"
SYMS="$("$NM_BIN" -u "$LIB" 2>/dev/null; "$NM_BIN" --defined-only "$LIB" 2>/dev/null)"

BAD=$(printf '%s\n' "$SYMS" | grep -E '\b(mmap|mprotect|munmap|VirtualAlloc|VirtualProtect|VirtualFree|pthread_jit_write_protect_np|sys_icache_invalidate|MAP_JIT|ember_call_void_thunk|ember_call_i64_thunk|ember_call_i64_i64_thunk|ember_keyed_void_thunk|ember_keyed_i64_thunk|ember_keyed_i64_i64_thunk)\b' || true)

if [ -n "$BAD" ]; then
    echo "check_no_jit: FAIL ($LIB references forbidden JIT/exec-memory symbols):" >&2
    printf '%s\n' "$BAD" >&2
    exit 1
fi

echo "check_no_jit: PASS ($LIB)"
