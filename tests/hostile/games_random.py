#!/usr/bin/env python3
"""games_random.py - every bundled game on random input for many ticks: the interpreter against the JIT (plan_ARM_SPEED.md 4.3, point 4).

    games_random.py [--ticks 60000] [--seed 1] [--jobs 2] [--level 2] [--only name,name]
                    --ref CONSOLE_RUN [--ref-runner "qemu-aarch64 ..."] --cand CONSOLE_RUN [--cand-runner "qemu-aarch64 ..."] [CARTDIR]

For every console/carts/*.ember: one reference run (--backend interp, with --ref's binary) and one candidate run (--backend jit --jit-level LEVEL,
with --cand's binary, possibly under qemu). The input is a random script (a new button mask and sticks every 2 to 48 ticks, from the seed and the
game's name). Both print the summary line (ticks, units, audio count, save slot, hash of the last picture), a hash of the picture at every 100th
tick, the audio summary and every trap line; the two outputs must be equal. A candidate that fell back to the interpreter is an error (exit 3
inside console_run). The interpreter's output is the same on every architecture, so the reference may be the native build and the candidate the
AArch64 JIT under qemu (much faster than running the interpreter under qemu). Exit 0 when every game matches.
"""
import argparse
import hashlib
import os
import random
import re
import shlex
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor


def make_input(seed, name, ticks):
    r = random.Random(int(hashlib.sha256(("%d/%s" % (seed, name)).encode()).hexdigest()[:12], 16))
    t, ev = 0, []
    while t < ticks:
        t += r.randint(2, 48)
        mask = r.getrandbits(14) if r.random() < 0.75 else 0
        if r.random() < 0.15:
            ev.append("%d:%d:%d:%d:%d:%d" % (t, mask, r.randint(-127, 127), r.randint(-127, 127), r.randint(-127, 127), r.randint(-127, 127)))
        else:
            ev.append("%d:%d:0:0:0:0" % (t, mask))
    return ",".join(ev)


KEEP = ("ticks=", "TRAP", "dump t=", "audio music=", "load rc=", "sema", "parse", "lex")


def run(runner, binary, cart, ticks, inp, backend, level, work):
    dumps = ",".join(str(k) for k in range(100, ticks + 1, 100))
    audio = os.path.join(work, "audio.bin")
    cmd = shlex.split(runner) + [binary, cart, "--ticks", str(ticks), "--input", inp, "--dump", dumps, "--out", os.path.join(work, "no", "such", "dir"),
                                 "--audio", audio, "--backend", backend]
    if backend == "jit":
        cmd += ["--jit-level", str(level)]
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors="replace")
    lines = [l for l in p.stdout.split("\n") if l.startswith(KEEP)]
    if backend == "jit" and p.returncode != 3:
        # the level that was asked for must be the level that ran (an ignored level would pass as "equal")
        want = level if level in ("0", "1", "2") else "custom"
        if not re.search(r"^backend: jit-[a-z0-9]+ level %s$" % want, p.stderr, re.M):
            lines = ["LEVEL NOT APPLIED: wanted level %s, stderr: %s" % (want, p.stderr.strip()[-200:])]
    return p.returncode, lines, p.stderr


def one(args, cart, work_root):
    name = os.path.basename(cart)[:-6]
    work = tempfile.mkdtemp(prefix=name + ".", dir=work_root)
    inp = make_input(args.seed, name, args.ticks)
    rc1, ref, e1 = run(args.ref_runner, args.ref, cart, args.ticks, inp, "interp", args.level, work)
    rc2, cand, e2 = run(args.cand_runner, args.cand, cart, args.ticks, inp, "jit", args.level, work)
    if rc2 == 3:
        return name, False, "the candidate fell back to the interpreter: " + e2.strip().split("\n")[-1]
    if rc1 not in (0, 70) or rc2 not in (0, 70):
        return name, False, "exit codes %d / %d: %s" % (rc1, rc2, (e1 + e2)[-300:])
    if ref != cand or rc1 != rc2:
        for i, (a, b) in enumerate(zip(ref, cand)):
            if a != b:
                return name, False, "first difference at output line %d:\n    ref : %s\n    cand: %s" % (i, a, b)
        return name, False, "different length: %d / %d lines (exit %d / %d)" % (len(ref), len(cand), rc1, rc2)
    return name, True, ref[-1] if ref else "(no output)"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ticks", type=int, default=60000)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--level", default="2")
    ap.add_argument("--only", default="")
    ap.add_argument("--skip", default="launcher", help="comma list of carts to leave out (the launcher is a menu, not a game)")
    ap.add_argument("--ref", required=True)
    ap.add_argument("--ref-runner", default="")
    ap.add_argument("--cand", required=True)
    ap.add_argument("--cand-runner", default="")
    ap.add_argument("cartdir", nargs="?", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "console", "carts"))
    args = ap.parse_args()
    carts = sorted(os.path.join(args.cartdir, f) for f in os.listdir(args.cartdir) if f.endswith(".ember"))
    if args.only:
        want = set(args.only.split(","))
        carts = [c for c in carts if os.path.basename(c)[:-6] in want]
    skip = set(args.skip.split(","))
    carts = [c for c in carts if os.path.basename(c)[:-6] not in skip]
    work_root = tempfile.mkdtemp(prefix="games_random.")
    bad = 0
    with ThreadPoolExecutor(max_workers=args.jobs) as ex:
        for name, ok, msg in ex.map(lambda c: one(args, c, work_root), carts):
            print("%-14s %s %s" % (name, "MATCH" if ok else "DIFF ", msg), flush=True)
            bad += 0 if ok else 1
    print("games: %d, differences: %d (ticks %d, seed %d, level %s)" % (len(carts), bad, args.ticks, args.seed, args.level))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
