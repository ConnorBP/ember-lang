#!/usr/bin/env python3
"""Random programs under every setting of the JIT (tools/fuzz/README.md, "Settings of the JIT").

  jit_fuzz.py run --build DIR [--kind loop,agg,gc,gen,far] [--seed S] [--count N | --minutes M] [--jobs J] [--out DIR]
                  [--emulator "qemu-aarch64 ..."] [--wasm] [--mutant N] [--stop]
  jit_fuzz.py fixed --build DIR       the fixed seeds of ctest jit_fuzz_fixed
  jit_fuzz.py controls --build DIR    each deliberate fault of jit_runner_mut must be found within a fixed number of programs

Kinds, each a generator of its own:
  loop  gen_loop.py  loops over a few variables and parameters: what a register allocator and the fused code of levels 1 and 2 meet
  agg   gen_agg.py   structs, fixed arrays and payload enums passed, returned, assigned, thrown and chosen by value; a model in Python
  gc    gen_gc.py    pointers in variables, globals, structs and arguments whose neighbours collect, deletes; a model in Python
  gen   gen.py       the programs of fuzz.py, here with register allocation at every level too

jit_runner compiles a program for each setting (levels 0, 1, 2 with and without register allocation, the tree-walking generator) and
each pass recipe and compares with the interpreter; with --wasm the module of the WebAssembly emitter is compared as well.
Exit 0: no difference, 1: a difference (the programs are in --out), 2: the harness failed or compared too little.
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True
sys.path.insert(0, HERE)
import gen  # noqa: E402
import gen_agg  # noqa: E402
import gen_gc  # noqa: E402
import gen_loop  # noqa: E402

KINDS = ("loop", "agg", "gc", "gen", "far")
BATCH = 10
TIMEOUT = 600

# The fixed seeds: programs of each kind. The floors say how much must really have been compared.
FIXED = (("loop", 1, 120), ("agg", 1, 50), ("gc", 1, 60), ("gen", 900001, 40), ("far", 1, 40))
# (fault of jit_runner_mut, kind, seed, programs within which it must be found)
CONTROLS = ((1, "loop", 1, 60), (2, "agg", 1, 30), (3, "agg", 1, 60), (4, "gc", 1, 60))


def source(kind, seed):
    if kind == "far":
        return gen.generate(seed, 1, ["far"])      # short ones: a dozen builds each, with the optimiser
    if kind == "loop":
        return gen_loop.generate(seed)
    if kind == "agg":
        return gen_agg.generate(seed)
    if kind == "gc":
        return gen_gc.generate(seed)
    return gen.generate(seed, 3 if seed % 4 else 6)


class Totals:
    def __init__(self):
        self.programs = self.ran = self.trapped = self.refused = self.functions = self.allocated = self.wasm = 0
        self.found = []      # (kind of difference, program kind, seed, text)

    def add(self, other):
        for k in ("programs", "ran", "trapped", "refused", "functions", "allocated", "wasm"):
            setattr(self, k, getattr(self, k) + getattr(other, k))
        self.found += other.found


def run_batch(opts, kind, seeds, tmp):
    """Writes the programs of `seeds`, runs them, goes on behind a program that crashed the runner."""
    t = Totals()
    d = tempfile.mkdtemp(prefix=f"{kind}_{seeds[0]}_", dir=tmp)
    seed_of = {}
    for s in seeds:
        try:
            src = source(kind, s)
        except RecursionError:
            src = None
        if src:
            p = os.path.join(d, f"{kind}_{s}.ember")
            with open(p, "w") as f:
                f.write(src)
            seed_of[p] = s
    t.programs = len(seed_of)
    todo = list(seed_of)
    while todo:
        cmd = opts.emulator.split() if opts.emulator else []
        cmd.append(os.path.join(opts.build, "jit_runner_mut" if opts.mutant else "jit_runner"))
        if opts.mutant:
            cmd += ["--mutant", str(opts.mutant)]
        try:
            r = subprocess.run(cmd + todo, capture_output=True, text=True, errors="replace", timeout=TIMEOUT * (8 if opts.emulator else 1))
            out, rc, err = r.stdout, r.returncode, r.stderr
        except subprocess.TimeoutExpired:
            out, rc, err = "", 124, "timeout"
        lines = out.splitlines()
        crashed = None
        for i, line in enumerate(lines):
            m = re.match(r"(DIFF|MODEL|JITFAIL|CRASH sig=\d+) (\S+\.ember)(.*)", line)
            if m and m.group(2) in seed_of:
                text = "\n".join([line] + [x for x in lines[i + 1:i + 3] if x.startswith("   ")])
                t.found.append((m.group(1).split()[0], kind, seed_of[m.group(2)], text))
                if m.group(1).startswith("CRASH"):
                    crashed = m.group(2)
            m = re.match(r"SUM files=\d+ ran=(\d+) trapped=(\d+) refused=(\d+) functions=(\d+) allocated=(\d+)", line)
            if m:
                t.ran += int(m.group(1)); t.trapped += int(m.group(2)); t.refused += int(m.group(3))
                t.functions += int(m.group(4)); t.allocated += int(m.group(5))
        if crashed:
            todo = todo[todo.index(crashed) + 1:]
            continue
        if rc not in (0, 1):
            t.found.append(("RUNNER", kind, seed_of[todo[0]], f"the runner ended with {rc}: {err[-300:]}"))
        break
    if opts.wasm and kind != "gc":
        run_wasm(opts, kind, seed_of, d, t)
    for p, s in seed_of.items():
        if opts.out and any(f[2] == s for f in t.found):
            os.makedirs(opts.out, exist_ok=True)
            shutil.copy(p, opts.out)
            with open(os.path.join(opts.out, os.path.basename(p) + ".txt"), "w") as f:
                f.write("\n".join(x[3] for x in t.found if x[2] == s) + "\n")
        os.remove(p)
    for f in os.listdir(d):
        os.remove(os.path.join(d, f))
    os.rmdir(d)
    return t


def run_wasm(opts, kind, seed_of, d, t):
    import fuzz
    tools = opts.tools
    for p, s in seed_of.items():
        for passes in ("none", "default", fuzz.FULL):
            per, info = fuzz.run_config(tools, p, passes, d, "w")
            if info.get("compile_error") or info["refused"] or "wasm" not in per:
                continue
            t.wasm += 1
            if per["wasm"] != per.get("interp"):
                t.found.append(("WASM", kind, s, f"passes={passes}\n   interp {per.get('interp')}\n   wasm   {per['wasm']}"))


def campaign(opts, kinds, seed, count, minutes=0, jobs=3, quiet=False):
    """`count` programs of each kind from `seed` on, or as many as `minutes` allow."""
    t = Totals()
    t0 = time.time()
    if opts.wasm:
        import fuzz
        opts.tools = fuzz.Tools(opts.build, use_tw=False)
    tmp = tempfile.mkdtemp(prefix="jit_fuzz_")
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        nxt, running = 0, set()
        while True:
            while len(running) < jobs and not (opts.stop and t.found):
                if (minutes and time.time() - t0 > minutes * 60) or (not minutes and nxt * BATCH >= count * len(kinds)):
                    break
                k, n = kinds[nxt % len(kinds)], nxt // len(kinds)
                size = BATCH if minutes else min(BATCH, count - n * BATCH)
                nxt += 1
                if size > 0:
                    running.add(ex.submit(run_batch, opts, k, [seed + n * BATCH + i for i in range(size)], tmp))
            if not running:
                break
            done, running = concurrent.futures.wait(running, return_when=concurrent.futures.FIRST_COMPLETED)
            for f in done:
                t.add(f.result())
    os.rmdir(tmp)
    if opts.wasm:
        opts.tools.close()
    if not quiet:
        seen = {}
        for what, kind, s, text in t.found:
            key = (what, kind, re.sub(r".*setting=", "", text.split("\n")[0]))
            seen[key] = seen.get(key, 0) + 1
            if seen[key] <= 2:
                print(f"{what} {kind} seed {s}\n{text}", flush=True)
        print(f"jit_fuzz: {','.join(kinds)} seed {seed}: {t.programs} programs, {t.ran} builds ({t.trapped} trapped, {t.refused} refused), "
              f"{t.allocated} of {t.functions} functions changed by register allocation"
              + (f", {t.wasm} wasm runs" if opts.wasm else "") + f", {len(t.found)} differences, {int(time.time() - t0)} s", flush=True)
    return t


def enough(t, kind, count):
    """Was anything compared? A generator or an allocator that stops working must not pass."""
    per = 6   # builds of one program: four recipes, checked arithmetic, a low call depth
    ok = t.programs >= count * 0.95 and t.refused <= 0.03 * per * t.programs and t.ran >= 0.9 * per * t.programs
    return ok and t.allocated >= 0.2 * t.functions


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("mode", choices=("run", "fixed", "controls"))
    a.add_argument("--build", required=True)
    a.add_argument("--kind", default="loop,agg,gc,gen,far")
    a.add_argument("--seed", type=int, default=1)
    a.add_argument("--count", type=int, default=100)
    a.add_argument("--minutes", type=float, default=0)
    a.add_argument("--jobs", type=int, default=3)
    a.add_argument("--out", default="")
    a.add_argument("--emulator", default="")
    a.add_argument("--wasm", action="store_true")
    a.add_argument("--mutant", type=int, default=0)
    a.add_argument("--stop", action="store_true", help="stop at the first difference")
    opts = a.parse_args()
    opts.tools = None
    if opts.mode == "run":
        kinds = opts.kind.split(",")
        if any(k not in KINDS for k in kinds):
            a.error(f"--kind: {', '.join(KINDS)}")
        t = campaign(opts, kinds, opts.seed, opts.count, opts.minutes, opts.jobs)
        return 1 if t.found else 0 if t.ran else 2
    fail = 0
    if opts.mode == "fixed":
        for kind, seed, count in FIXED:
            t = campaign(opts, [kind], seed, count, 0, opts.jobs)
            if t.found:
                fail = 1
            elif not enough(t, kind, count):
                print(f"jit_fuzz: FAIL {kind}: too little was compared")
                fail = fail or 2
        return fail
    opts.stop = True
    for fault, kind, seed, count in CONTROLS:
        opts.mutant = fault
        t = campaign(opts, [kind], seed, count, 0, opts.jobs, quiet=True)
        if t.found:
            print(f"jit_fuzz: ok fault {fault} is found by {kind} after at most {t.programs} programs ({t.found[0][0]}, seed {t.found[0][2]})")
        else:
            print(f"jit_fuzz: FAIL fault {fault} is not found by {t.programs} programs of {kind}")
            fail = 1
    return fail


if __name__ == "__main__":
    sys.exit(main())
