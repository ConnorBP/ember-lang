#!/usr/bin/env python3
"""prof_symbolize.py - turn a console_run --prof FILE into a per-function profile.

  prof_symbolize.py FILE CONSOLE_RUN_BINARY [NM_TOOL [TOP_N]]

FILE has three sections written by console_run: MAPS (/proc/self/maps), JIT ("ADDR_HEX SIZE NAME" per JIT function
of the cart) and PCS (one sampled program counter per line, hex). JIT functions are named from the JIT section,
host code from the binary's symbols (nm; use the cross nm for an AArch64 binary), shared libraries by file name.
Prints the share per category (JIT code, interpreter, console natives/device, other host code, libraries) and the
top symbols.
"""
import bisect
import collections
import subprocess
import sys


def short_name(name):
    """Drop only the trailing parameter list of a demangled C++ name: from the last ')' (after a trailing ' const', '&' or
    '&&') back to its balanced '('. Keeps '(anonymous namespace)', 'operator()' and lambda names, which a plain
    split('(') would cut."""
    s = name.rstrip()
    while True:
        t = s.rstrip()
        for suffix in (' const', '&&', '&', ' volatile', ' noexcept'):
            if t.endswith(suffix):
                t = t[:-len(suffix)].rstrip()
                break
        else:
            s = t
            break
        s = t
    if not s.endswith(')'):
        return name
    depth = 0
    for i in range(len(s) - 1, -1, -1):
        if s[i] == ')':
            depth += 1
        elif s[i] == '(':
            depth -= 1
            if depth == 0:
                head = s[:i].rstrip()
                return head if head else name
    return name


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    prof, binpath = sys.argv[1], sys.argv[2]
    nmtool = sys.argv[3] if len(sys.argv) > 3 else 'nm'
    top_n = int(sys.argv[4]) if len(sys.argv) > 4 else 25
    lines = open(prof).read().split('\n')
    i_maps, i_jit, i_pcs = lines.index('MAPS'), lines.index('JIT'), lines.index('PCS')
    maps = []
    for l in lines[i_maps + 1:i_jit]:
        p = l.split()
        if len(p) < 5:
            continue
        a, b = [int(x, 16) for x in p[0].split('-')]
        maps.append((a, b, int(p[2], 16), p[5] if len(p) > 5 else '[anon]'))
    jit = []
    for l in lines[i_jit + 1:i_pcs]:
        p = l.split()
        if len(p) >= 3:
            jit.append((int(p[0], 16), int(p[1]), p[2]))
    pcs = [int(x, 16) for x in lines[i_pcs + 1:] if x.strip()]
    base_name = binpath.split('/')[-1]
    exe = [m for m in maps if m[3].endswith(base_name)]
    base = min((m[0] - m[2] for m in exe), default=0)
    syms = []
    out = subprocess.run([nmtool, '-C', '--defined-only', '-n', binpath], capture_output=True, text=True).stdout
    for l in out.splitlines():
        p = l.split(' ', 2)
        if len(p) < 3 or p[1] not in 'tTwW':
            continue
        syms.append((int(p[0], 16), p[2]))
    syms.sort()
    saddr = [s[0] for s in syms]
    cnt, cat = collections.Counter(), collections.Counter()
    for pc in pcs:
        hit = next((name for a, n, name in jit if a <= pc < a + n), None)
        if hit:
            cnt['JIT ' + hit] += 1
            cat['JIT code'] += 1
            continue
        m = next((m for m in maps if m[0] <= pc < m[1]), None)
        if m is None:
            cnt['?'] += 1
            cat['?'] += 1
        elif m[3].endswith(base_name):
            k = bisect.bisect_right(saddr, pc - base) - 1
            name = syms[k][1] if k >= 0 else '?'
            cnt[short_name(name)] += 1
            if 'interpret' in name or 'InterpCtx' in name or 'thin_interp' in name or 'call_native_typed' in name:
                cat['interpreter'] += 1
            elif 'console' in name:
                cat['console natives/device'] += 1
            else:
                cat['other host code'] += 1
        else:
            nm = m[3].split('/')[-1]
            cnt['lib:' + nm] += 1
            cat['lib:' + nm] += 1
    tot = max(len(pcs), 1)
    print('samples', len(pcs))
    for k, v in cat.most_common():
        print(f'  {100 * v / tot:5.1f}%  {k}')
    print('top symbols:')
    for k, v in cnt.most_common(top_n):
        print(f'  {100 * v / tot:5.1f}%  {k[:110]}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
