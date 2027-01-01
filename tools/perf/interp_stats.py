#!/usr/bin/env python3
"""interp_stats.py: which instructions the ThinIR interpreter really runs, over the bundled carts.

  interp_stats.py run CONSOLE_RUN OUTDIR [TICKS]   run every cart of console/carts with tools/perf/input.txt on a console_run that was built
                                                   with -DCMAKE_CXX_FLAGS=-DEMBER_INTERP_STATS=1; one file a cart in OUTDIR
  interp_stats.py table OUTDIR [ROWS]              the tables (Markdown) from these files

Every cart has the same weight: a share is the mean over the carts of the share within the cart, so that one cart that computes a lot does not
decide alone. "FALLBACK" instructions are named by the ThinIR operation they stand for (mixed case).
"""
import collections
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CARTS = os.path.join(HERE, '..', '..', 'console', 'carts')


def run(binary, out, ticks):
    os.makedirs(out, exist_ok=True)
    script = open(os.path.join(HERE, 'input.txt')).read().strip()
    for f in sorted(os.listdir(CARTS)):
        if not f.endswith('.ember'):
            continue
        dst = os.path.join(out, f[:-6] + '.txt')
        r = subprocess.run([binary, os.path.join(CARTS, f), '--ticks', str(ticks), '--input', script, '--backend', 'interp', '--quiet'],
                           env=dict(os.environ, EMBER_INTERP_STATS_OUT=dst), capture_output=True, text=True)
        last = [x for x in r.stdout.splitlines() if x.startswith(('ticks=', 'TRAP'))]
        print(f[:-6].ljust(15), r.returncode, ' '.join(last))
        if not os.path.exists(dst):
            sys.exit('no counts: was this console_run built with -DEMBER_INTERP_STATS=1 ?')


def read(path):
    d = {'op': {}, 'pair': {}, 'triple': {}}
    for line in open(path):
        w = line.split()
        if w[0] == 'fn':
            continue   # (which functions were decoded, and how)
        if w[0] == 'calls':
            d['calls'] = [int(x) for x in w[1:]]
        else:
            d[w[0]][tuple(w[1:-1])] = int(w[-1])
    return d


def table(out, rows):
    carts = {f[:-4]: read(os.path.join(out, f)) for f in sorted(os.listdir(out)) if f.endswith('.txt')}
    print('| cart | instructions | calls | instructions a call | blocks a call | registers a call |')
    print('|---|---|---|---|---|---|')
    for n, d in carts.items():
        total = sum(d['op'].values())
        c, b, v, _ = d['calls']
        print(f'| {n} | {total:,} | {c:,} | {total / max(1, c):.0f} | {b / max(1, c):.0f} | {v / max(1, c):.0f} |')
    for kind, title in (('op', 'instruction'), ('pair', 'two in a row'), ('triple', 'three in a row')):
        share = collections.Counter()
        top = {}
        for n, d in carts.items():
            total = sum(d['op'].values())
            for k, x in d[kind].items():
                s = 100.0 * x / total
                share[k] += s / len(carts)
                if s > top.get(k, (0, ''))[0]:
                    top[k] = (s, n)
        print(f'\n| {title} | share, mean of the carts | most |\n|---|---|---|')
        for k, s in share.most_common(rows):
            print(f'| {" ".join(k)} | {s:.2f} % | {top[k][0]:.1f} % ({top[k][1]}) |')


if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    if sys.argv[1] == 'run':
        run(sys.argv[2], sys.argv[3], int(sys.argv[4]) if len(sys.argv) > 4 else 1800)
    elif sys.argv[1] == 'table':
        table(sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 30)
    else:
        sys.exit(__doc__)
