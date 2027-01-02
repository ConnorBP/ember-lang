#!/usr/bin/env python3
"""The differential fuzzer (GA-COMP-06): run generated Ember programs on every back end and compare.

  fuzz.py run  --build DIR --seed S --count N [--jobs 3] [--size 3] [--feature a,b] [--out DIR]
               [--a64 "qemu-aarch64 -cpu cortex-a35 /path/backend_conf_runner"] [--seconds T] [--no-shrink]
  fuzz.py file --build DIR FILE                       compare one program (also prints every back end's line)
  fuzz.py shrink --build DIR FILE [--out FILE]        reduce a program that shows a difference

What is compared, per program (entry `main`, which folds everything into an i64):
  * back ends, at one pass setting: the ThinIR interpreter, the native JIT at its levels 0, 1 and 2, the WebAssembly module (the carts' imported-memory
    form) and, when asked for, the AArch64 JIT under qemu. The whole line must be equal: result bits or trap (reason, line,
    column, operands), budget units, and a hash of the globals.
  * pass settings (none, default, the full recipe): result, trap reason and globals must not change.
  * the x86-64 tree-walker (math_matrix_runner): result or trap reason must equal the interpreter's.
A program the WebAssembly emitter refuses (lambdas, say) is compared on the native back ends only, and counted.
Seeds: program i of a run has the seed S+i; `gen.py --seed N` gives the program back. Exit 0 no difference, 1 a difference,
2 a tool or harness failure.
"""
import argparse
import concurrent.futures as cf
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gen as genmod  # noqa: E402

FULL = "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco"
PASS_CONFIGS = ["none", "default", FULL]
TIMEOUT = 30
# The tree-walker's runner has twenty times the budget of the others (math_matrix_runner.cpp, kBudget in backend_conf_runner.cpp), so a program
# that runs out of it there goes on to its result here: about one in a hundred thousand, and no difference (seeds 12073608 and 17062232).
OUT_OF_BUDGET = "budget exceeded"


def find_node():
    n = os.environ.get("NODE") or shutil.which("node")
    if n:
        return n
    import glob
    for c in sorted(glob.glob(os.path.expanduser("~/emsdk/node/*/bin/node"))):
        return c
    return None


class Tools:
    def __init__(self, build, a64=None, node=None, use_tw=True, use_wasm=True, mutant=0, interp_fault=0):
        self.interp_fault = interp_fault   # a deliberate fault in the interpreter's decoder (the control of the feature "hot")
        self.mutant = mutant    # backend_conf_runner_mut --mutant N: an emitter with a deliberate fault (the control of the campaign)
        self.runner = os.path.join(build, "backend_conf_runner_mut" if mutant else "backend_conf_runner")
        self.tw = os.path.join(build, "math_matrix_runner")
        self.a64 = a64.split() if a64 else None
        self.node = node or find_node()
        self.use_tw = use_tw and os.path.exists(self.tw) and not mutant
        self.use_wasm = use_wasm and self.node is not None
        self.local = threading.local()
        self.workers = []
        self.lock = threading.Lock()

    def worker(self):
        w = getattr(self.local, "w", None)
        if w is None or w.poll() is not None:
            w = subprocess.Popen([self.node, os.path.join(HERE, "wasm_worker.cjs")], stdin=subprocess.PIPE,
                                 stdout=subprocess.PIPE, text=True, bufsize=1)
            self.local.w = w
            with self.lock:
                self.workers.append(w)
        return w

    def close(self):
        for w in self.workers:
            try:
                w.stdin.close()
                w.wait(timeout=5)
            except Exception:
                w.kill()

    def wasm_run(self, path, case, depth=0, budget=0):
        import select
        w = self.worker()
        try:
            w.stdin.write(f"{path}\t{case}\t{depth}\t{budget}\n")
            w.stdin.flush()
            ready, _, _ = select.select([w.stdout], [], [], TIMEOUT * 2)
            if not ready:                      # a module that never returns: a finding, and a fresh worker for the next program
                w.kill()
                self.local.w = None
                return "TIMEOUT"
            line = w.stdout.readline().strip()
        except Exception as e:  # a dead worker
            self.local.w = None
            return f"ERROR worker {e}"
        if not line:
            self.local.w = None
            return "ERROR worker died"
        return line


def sh(cmd, timeout=TIMEOUT):
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, errors="replace")
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired:
        return 124, "", "timeout"


def parse_native(text):
    per = {}
    info = {"refused": [], "compile_error": None, "skip": None}
    for line in text.splitlines():
        if line.startswith("COMPILE-ERROR"):
            info["compile_error"] = line[14:]
        elif line.startswith("REFUSED "):
            info["refused"].append(line[8:].split(" :: ")[0])
        elif line.startswith("NATIVE-SKIP"):
            info["skip"] = line[12:]
        elif line.startswith("jit-compile-failed"):
            per["jit"] = "JIT-COMPILE-FAILED " + line
        else:
            m = re.match(r"^(interp|jit[12]?) (\S+) (.*)$", line)
            if m:
                per[m.group(1)] = m.group(3)
    return per, info


# A struct among the globals that holds a slice holds its address, and that is another one on every back end: a program that says so in its first lines
# (gen_far.py) is compared without the hash of the raw bytes of the globals. Its checksum covers every field of them.
ADDRESSES = "// addresses among the globals"


def run_config(tools, path, *a, **k):
    per, info = run_config_raw(tools, path, *a, **k)
    with open(path, encoding="utf-8", errors="replace") as f:
        if ADDRESSES in f.read(400):
            per = {n: re.sub(r" GHASH [0-9a-f]+$", " GHASH 0", v) for n, v in per.items()}
    return per, info


def run_config_raw(tools, path, passes, tmp, tag, depth=0, debug=False, budget=0):
    """One pass setting: interp, jit, wasm (and a64). Returns (dict backend -> text, info)."""
    wasm = os.path.join(tmp, f"{tag}.wasm")
    mut = ["--mutant", str(tools.mutant)] if tools.mutant else []
    mut += ["--interp-fault", str(tools.interp_fault)] if tools.interp_fault else ["--interp-audit"]
    if depth:
        mut += ["--depth", str(depth)]
    if budget:
        mut += ["--budget", str(budget)]
    if debug:
        mut += ["--debug"]
    rc, out, err = sh([tools.runner, "--imported", "--levels", "--passes", passes, "--wasm-out", wasm, "--cases", "main", path] + mut)
    if rc == 124:
        return {"interp": "TIMEOUT", "jit": "TIMEOUT"}, {"refused": [], "compile_error": None, "timeout": True}
    per, info = parse_native(out)
    if info["compile_error"] is not None:
        return {}, info
    if rc != 0:
        per["interp"] = per.get("interp", f"RUNNER-EXIT {rc} " + (err or out)[-120:].replace("\n", " "))
        per.setdefault("jit", f"RUNNER-EXIT {rc}")
        info["runner_failed"] = True
        return per, info
    if tools.use_wasm and not debug and not info["refused"] and os.path.exists(wasm):
        per["wasm"] = tools.wasm_run(wasm, "main", depth, budget)
    if tools.a64:
        rc2, out2, err2 = sh(tools.a64 + ["--levels", "--passes", passes, "--cases", "main"] + (["--depth", str(depth)] if depth else []) + (["--budget", str(budget)] if budget else []) + (["--debug"] if debug else []) + [path], timeout=TIMEOUT * 6)
        p2, i2 = parse_native(out2)
        if rc2 != 0 and "jit" not in p2:
            per["a64-jit"] = f"RUNNER-EXIT {rc2}"
        else:
            for n in p2:
                per["a64-" + n] = p2[n]
    return per, info


def run_tw(tools, path, debug=False):
    rc, out, err = sh([tools.tw, "--backend", "tw", "--all-cases"] + (["--debug"] if debug else []) + [path])
    for line in out.splitlines():
        m = re.match(r"^CASE main (RESULT|TRAP) (.*)$", line)
        if m:
            return f"{m.group(1)} {m.group(2)}"
    if rc == 124:
        return "TIMEOUT"
    if "unknown function" in (err or ""):
        return "NO-OUTPUT unknown function"
    return f"NO-OUTPUT rc={rc} " + (err or "")[-100:].replace("\n", " ")


def split_line(s):
    """'RESULT 0x.. UNITS n GHASH h' -> dict."""
    d = {}
    m = re.match(r"^RESULT (0x[0-9a-f]+) UNITS (\d+) GHASH ([0-9a-f]+)$", s)
    if m:
        return {"kind": "result", "value": m.group(1), "units": m.group(2), "ghash": m.group(3)}
    m = re.match(r"^TRAP (.+?) LOC (\d+:\d+) OPS (\S+) UNITS (\d+) GHASH ([0-9a-f]+)$", s)
    if m:
        return {"kind": "trap", "reason": m.group(1), "loc": m.group(2), "ops": m.group(3), "units": m.group(4), "ghash": m.group(5)}
    return {"kind": "other", "text": s}


def perturb(text):
    """The harness's own control: flip one bit of a result (or turn a trap into a different one)."""
    m = re.search(r"RESULT 0x([0-9a-f]+)", text)
    if m:
        h = m.group(1)
        return text[:m.start(1)] + h[:-1] + format(int(h[-1], 16) ^ 1, "x") + text[m.end(1):]
    m = re.match(r"^RESULT (-?\d+)$", text)
    if m:
        return f"RESULT {int(m.group(1)) + 1}"
    return text.replace("TRAP ", "TRAP x-", 1)


def tw_lacks(line):
    """The program uses something ember_cli does not offer its programs (a native of the test runner, growable lists): nothing to compare."""
    return line.startswith("NO-OUTPUT") and ("unknown function" in line or "growable lists are not available here" in line)


def analyse(tools, path, tmp, configs=PASS_CONFIGS, want_tw=True):
    """Run a program everywhere. Returns dict(status, diffs=[(signature, text)], lines, wasm_refused, first)."""
    res = {"status": "ok", "diffs": [], "lines": {}, "wasm_refused": None, "ran": set()}
    cfgs = {}
    for i, p in enumerate(configs):
        per, info = run_config(tools, path, p, tmp, f"c{i}")
        if info.get("compile_error") is not None:
            res["status"] = "frontend"
            res["reason"] = info["compile_error"]
            return res
        if info.get("timeout"):    # a program that is cut off has not passed
            res["status"] = "diff"
            res["diffs"].append(("harness:runner:TIMEOUT", f"passes={p if len(p) < 20 else 'full'}: the runner did not finish in {TIMEOUT} s"))
            return res
        want = os.environ.get("FUZZ_PERTURB", "")
        if want in ("jit", "jit1", "jit2", "wasm") and want in per:
            per[want] = perturb(per[want])
        if want == "passes" and p == configs[-1] and "interp" in per:
            per["interp"] = perturb(per["interp"])
        if want == "a64" and "a64-jit2" in per:
            per["a64-jit2"] = perturb(per["a64-jit2"])
        cfgs[p] = per
        res.setdefault("ran", set()).update(per)
        if info["refused"]:
            res["wasm_refused"] = sorted(set(info["refused"]))
        res["lines"][p if len(p) < 20 else "full"] = per
    # a lower call-depth limit, the same on every back end (the wasm module takes it from its host): a stack overflow must happen in the
    # same call on all of them
    import zlib
    D = [3, 5, 8, 12][zlib.crc32(open(path, "rb").read()) % 4]
    per, info = run_config(tools, path, "none", tmp, "cd", depth=D)
    if info.get("compile_error") is None and not info.get("timeout"):
        if per.get("wasm") == "wasm SKIPPED" or per.get("wasm", "").endswith("SKIPPED"):
            del per["wasm"]
        cfgs[f"none@depth{D}"] = per
        res["lines"][f"none@depth{D}"] = per
    # a lower instruction budget, the same on every back end: budget exhaustion must trap at the same place, units and globals hash
    if "none" in cfgs and "interp" in cfgs["none"]:
        n0 = split_line(cfgs["none"]["interp"])
        try:
            u0 = int(n0.get("units", 0))
        except ValueError:
            u0 = 0
        if u0 >= 2:
            B = [1, max(1, u0 // 3), max(1, u0 // 2), u0 - 1][zlib.crc32(open(path, "rb").read()) % 4]
            perb, infob = run_config(tools, path, "none", tmp, "cb", budget=B)
            if infob.get("compile_error") is None and not infob.get("timeout"):
                cfgs[f"none@budget{B}"] = perb
                res["lines"][f"none@budget{B}"] = perb
    # checked arithmetic (ember_cli --debug): a signed overflow traps. The wasm emitter refuses it (not compared); the interpreter, the JIT
    # and the tree-walker must trap in the same place, with the same operands
    per, info = run_config(tools, path, "none", tmp, "cdbg", debug=True)
    if info.get("compile_error") is None and not info.get("timeout"):
        per.pop("wasm", None)
        cfgs["none@debug"] = per
        res["lines"]["none@debug"] = per
        if want_tw and tools.use_tw and "interp" in per:
            twd = run_tw(tools, path, debug=True)
            if tw_lacks(twd):
                twd = None
            if twd is not None:
                res["ran"].add("tw-debug")
                res["lines"]["tw-debug"] = twd
                b0 = split_line(per["interp"])
                wantd = (f"RESULT {int(b0['value'], 16) - (1 << 64) if int(b0['value'], 16) >= 1 << 63 else int(b0['value'], 16)}"
                         if b0["kind"] == "result" else f"TRAP {b0.get('reason')}")
                if b0.get("reason") != OUT_OF_BUDGET and twd != wantd and not (twd.startswith("TRAP") and wantd.startswith("TRAP") and b0.get("reason") in twd):
                    res["diffs"].append(("tw-debug:" + ("result" if b0["kind"] == "result" else "trap"), f"debug: interp [{per['interp']}] vs tree-walker [{twd}]"))
    # (1) back ends against each other at every pass setting
    for p, per in cfgs.items():
        pn = p if len(p) < 20 else "full"
        names = [n for n in ("interp", "jit", "jit1", "jit2", "wasm", "a64-interp", "a64-jit", "a64-jit1", "a64-jit2") if n in per]
        ref = names[0] if names else None
        for n in names[1:]:
            if per[n] != per[ref]:
                a, b = split_line(per[ref]), split_line(per[n])
                fields = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
                sig = f"backend:{ref}~{n}:{'/'.join(fields)}"
                res["diffs"].append((sig, f"passes={pn}: {ref} [{per[ref]}] != {n} [{per[n]}]"))
    for p, per in cfgs.items():
        for n, v in per.items():
            if v.startswith(("TIMEOUT", "ERROR", "RUNNER-EXIT", "JIT-COMPILE-FAILED")):
                res["diffs"].append((f"harness:{n}:{v.split()[0]}", f"passes={p if len(p) < 20 else 'full'}: {n} [{v}]"))
    # (2) pass settings against each other (interp)
    base = cfgs.get("none", {}).get("interp")
    if base is not None:
        b0 = split_line(base)
        for p in configs[1:]:
            q = cfgs.get(p, {}).get("interp")
            if q is None:
                continue
            q0 = split_line(q)
            pn = p if len(p) < 20 else "full"
            keys = ["kind", "value", "reason", "ghash"]
            if any(b0.get(k) != q0.get(k) for k in keys):
                fields = sorted(k for k in keys if b0.get(k) != q0.get(k))
                res["diffs"].append((f"passes:none~{pn}:{'/'.join(fields)}", f"interp none [{base}] != interp {pn} [{q}]"))
            elif b0.get("loc") != q0.get("loc"):
                res["diffs"].append((f"passes:none~{pn}:loc", f"interp none [{base}] != interp {pn} [{q}] (place only)"))
    # (3) tree-walker
    if want_tw and tools.use_tw and base is not None:
        tw = run_tw(tools, path)
        if tw_lacks(tw):
            tw = None                  # a math native: math_matrix_runner does not register them, so not run on the tree-walker
        elif not tw.startswith(("NO-OUTPUT", "TIMEOUT")):
            res["ran"].add("tw")
        if tw is None:
            res["lines"]["tw"] = "not run (math native)"
            if res["diffs"]:
                res["status"] = "diff"
            return res
        if os.environ.get("FUZZ_PERTURB") == "tw":
            tw = perturb(tw)
        res["lines"]["tw"] = tw
        b0 = split_line(base)
        want = f"RESULT {int(b0['value'], 16) - (1 << 64) if int(b0['value'], 16) >= 1 << 63 else int(b0['value'], 16)}" if b0["kind"] == "result" \
            else f"TRAP {b0.get('reason')}"
        if tw.startswith("TIMEOUT"):
            res["diffs"].append(("harness:tw:TIMEOUT", "the tree-walker timed out"))
        elif b0.get("reason") != OUT_OF_BUDGET and tw != want and not (tw.startswith("TRAP") and want.startswith("TRAP") and b0.get("reason") in tw):
            res["diffs"].append((f"tw:{'result' if b0['kind'] == 'result' else 'trap'}", f"interp none [{base}] vs tree-walker [{tw}]"))
    if res["diffs"]:
        res["status"] = "diff"
    return res


# ------------------------------------------------------------------------------------------------ shrinking
def balanced_groups(s, open_c="(", close_c=")"):
    """(start, end) of every balanced group, end exclusive."""
    stack, out = [], []
    for i, c in enumerate(s):
        if c == open_c:
            stack.append(i)
        elif c == close_c and stack:
            out.append((stack.pop(), i + 1))
    return out


def candidates(src):
    """Yield smaller variants of a program text, biggest cuts first."""
    lines = src.split("\n")
    n = len(lines)
    # 1. whole top-level items and blocks: a line that opens a block, through its matching close
    def block_end(i):
        depth = lines[i].count("{") - lines[i].count("}")
        if depth <= 0:
            return i
        j = i + 1
        while j < n and depth > 0:
            depth += lines[j].count("{") - lines[j].count("}")
            j += 1
        return j - 1
    for i in range(n):
        if lines[i].lstrip().startswith("//"):
            continue
        e = block_end(i)
        if e > i:
            yield "\n".join(lines[:i] + lines[e + 1:])
    # 2. a block statement replaced by its body
    for i in range(n):
        s = lines[i].strip()
        if re.match(r"^(if|for|while)\b.*\{$", s):
            e = block_end(i)
            if e > i and not lines[e].strip().startswith("} else"):
                yield "\n".join(lines[:i] + lines[i + 1:e] + lines[e + 1:])
    # 3. single lines
    for i in range(n):
        s = lines[i].strip()
        if not s or s.startswith("//") or s.endswith("{") or s.startswith("}"):
            continue
        yield "\n".join(lines[:i] + lines[i + 1:])
    # 4. an expression replaced by one of its operands
    for i in range(n):
        s = lines[i]
        if s.strip().startswith("//"):
            continue
        for (a, b) in sorted(balanced_groups(s), key=lambda g: -(g[1] - g[0])):
            inner = s[a + 1:b - 1]
            kids = [g for g in balanced_groups(inner)]
            top = [g for g in kids if not any(h != g and h[0] <= g[0] and g[1] <= h[1] for h in kids)]
            for (x, y) in top[:3]:
                yield "\n".join(lines[:i] + [s[:a] + inner[x:y] + s[b:]] + lines[i + 1:])
        for m in re.finditer(r"\(?-?\d+ as [iu](?:8|16|32|64)\)?|-?\d+\.\d+f?", s):
            lit = m.group(0)
            if lit not in ("0", "(0 as i8)", "0.0"):
                z = "0.0" if "." in lit else (re.sub(r"-?\d+", "0", lit))
                yield "\n".join(lines[:i] + [s[:m.start()] + z + s[m.end():]] + lines[i + 1:])


def shrink(tools, src, sig_pred, deadline=None, log=None, max_tests=3000):
    """Greedy reduction: keep a candidate if it compiles and still shows a difference with the same signature."""
    tmp = tempfile.mkdtemp(prefix="fzs_")
    tests = 0
    cur = src
    path = os.path.join(tmp, "p.ember")

    def still(text):
        nonlocal tests
        tests += 1
        with open(path, "w") as f:
            f.write(text)
        r = analyse(tools, path, tmp)
        return r["status"] == "diff" and sig_pred(r)

    progress = True
    while progress and tests < max_tests and (deadline is None or time.time() < deadline):
        progress = False
        seen = set()
        for cand in candidates(cur):
            if cand == cur or cand in seen:
                continue
            seen.add(cand)
            if tests >= max_tests or (deadline is not None and time.time() > deadline):
                break
            if still(cand):
                cur = cand
                progress = True
                if log:
                    log(f"  shrink: {len(cur.splitlines())} lines, {len(cur)} bytes, {tests} runs")
                break
    # remove temp files by name (no recursive delete)
    for nme in os.listdir(tmp):
        try:
            os.unlink(os.path.join(tmp, nme))
        except OSError:
            pass
    try:
        os.rmdir(tmp)
    except OSError:
        pass
    return cur


# ------------------------------------------------------------------------------------------------ the run
def one_seed(tools, seed, size, feats, outdir):
    src = genmod.generate(seed, size, feats)
    tmp = tempfile.mkdtemp(prefix="fz_")
    path = os.path.join(tmp, f"fz_{seed}.ember")
    with open(path, "w") as f:
        f.write(src)
    try:
        r = analyse(tools, path, tmp)
    finally:
        for nme in os.listdir(tmp):
            try:
                os.unlink(os.path.join(tmp, nme))
            except OSError:
                pass
        try:
            os.rmdir(tmp)
        except OSError:
            pass
    return seed, src, r


def cmd_run(a):
    tools = Tools(a.build, a.a64, mutant=a.mutant, interp_fault=a.interp_fault)
    feats = [x for x in a.feature.split(",") if x] or None
    outdir = a.out
    os.makedirs(outdir, exist_ok=True)
    stats = {"ok": 0, "frontend": 0, "timeout": 0, "diff": 0, "wasm_refused": 0, "trap": 0}
    ran = {}
    harness_errors = []
    difflog = open(os.path.join(outdir, "diffs.log"), "a")
    sigs = {}
    t0 = time.time()
    print(f"fuzz: seeds {a.seed}..{a.seed + a.count - 1} size {a.size} features {','.join(feats) if feats else 'default'} jobs {a.jobs}", flush=True)
    found = []
    lock = threading.Lock()
    next_seed = [a.seed]
    end_seed = a.seed + a.count

    def worker():
        while True:
            with lock:
                if next_seed[0] >= end_seed or (a.seconds and time.time() - t0 > a.seconds) or (a.stop_after and len(found) >= a.stop_after):
                    return
                s = next_seed[0]
                next_seed[0] += 1
            try:
                seed, src, r = one_seed(tools, s, a.size, feats, outdir)
            except Exception as e:  # a harness bug: report and go on
                with lock:
                    harness_errors.append(s)
                    print(f"HARNESS-ERROR seed {s}: {e}", flush=True)
                continue
            with lock:
                stats[r["status"] if r["status"] in stats else "ok"] += 1
                if r.get("wasm_refused"):
                    stats["wasm_refused"] += 1
                for b in r.get("ran", ()):
                    ran[b] = ran.get(b, 0) + 1
                ln = r["lines"].get("none", {}).get("interp", "")
                if ln.startswith("TRAP"):
                    stats["trap"] += 1
                if r["status"] == "diff":
                    for sig in sorted({sg for sg, _ in r["diffs"]}):
                        sigs.setdefault(sig, []).append(seed)
                    found.append((seed, src, r))
                    print(f"DIFF seed {seed}: " + "; ".join(f"{sg}" for sg, _ in r["diffs"][:3]), flush=True)
                    for sg, tx in r["diffs"]:
                        difflog.write(f"seed {seed} size {a.size} features {a.feature or 'default'} | {sg} | {tx}\n")
                    difflog.flush()
                done = sum(stats[k] for k in ("ok", "frontend", "timeout", "diff"))
                if done % 500 == 0:
                    el = time.time() - t0
                    print(f"  {done} programs, {done / el:.1f}/s, diffs {stats['diff']}, rejected {stats['frontend']}, traps {stats['trap']}, "
                          f"wasm refused {stats['wasm_refused']}", flush=True)

    with cf.ThreadPoolExecutor(a.jobs) as ex:
        futs = [ex.submit(worker) for _ in range(a.jobs)]
        for f in futs:
            f.result()
    tools.close()
    # shrink one program per signature
    summary = []
    done_sig = set()
    for seed, src, r in found:
        key = r["diffs"][0][0]
        if key in done_sig:
            continue
        done_sig.add(key)
        small = src
        if not a.no_shrink:
            want = {sg for sg, _ in r["diffs"]}
            tools2 = Tools(a.build, a.a64)
            small = shrink(tools2, src, lambda rr: bool({sg for sg, _ in rr["diffs"]} & want), deadline=time.time() + a.shrink_seconds,
                           log=lambda m: print(m, flush=True))
            tools2.close()
        name = hashlib.sha256(small.encode()).hexdigest()[:8]
        fn = os.path.join(outdir, f"diff_{seed}_{name}.ember")
        with open(fn, "w") as f:
            f.write(small)
        with open(fn + ".txt", "w") as f:
            f.write(f"seed {seed}\nsignature {key}\n" + "\n".join(t for _, t in r["diffs"]) + "\n")
        summary.append((key, seed, fn, len(small.splitlines())))
        print(f"FOUND {key} seed {seed} -> {fn} ({len(small.splitlines())} lines)", flush=True)
    el = time.time() - t0
    n = sum(stats[k] for k in ("ok", "frontend", "timeout", "diff"))
    print(f"fuzz: {n} programs in {el:.0f}s ({n / max(el, 1):.1f}/s): compared {stats['ok'] + stats['diff']}, rejected by the front end {stats['frontend']}, "
          f"timeouts {stats['timeout']}, ending in a trap {stats['trap']}, wasm refused {stats['wasm_refused']}; "
          f"differences {stats['diff']} in {len(sigs)} kinds", flush=True)
    for sg, seeds in sorted(sigs.items()):
        print(f"  kind {sg}: {len(seeds)} programs, first seeds {seeds[:5]}", flush=True)
    if harness_errors:
        print(f"fuzz: FAIL the harness itself failed on {len(harness_errors)} seeds, first {harness_errors[:5]}", flush=True)
        return 2
    print("fuzz: compared per back end: " + ", ".join(f"{k}={v}" for k, v in sorted(ran.items())), flush=True)
    difflog.close()
    for fl in a.floor:
        k, _, v = fl.partition("=")
        if ran.get(k, 0) < int(v):
            print(f"fuzz: FAIL back end '{k}' compared {ran.get(k, 0)} programs, wanted at least {v}", flush=True)
            return 2
    if a.min_compared and stats["ok"] + stats["diff"] < a.min_compared:
        print(f"fuzz: FAIL only {stats['ok'] + stats['diff']} programs compared, wanted at least {a.min_compared}", flush=True)
        return 2
    if a.max_reject_pct is not None and n and 100.0 * stats["frontend"] / n > a.max_reject_pct:
        print(f"fuzz: FAIL the front end rejected {100.0 * stats['frontend'] / n:.1f}% (limit {a.max_reject_pct}%): the generator is broken", flush=True)
        return 2
    return 1 if stats["diff"] else 0


def cmd_file(a):
    tools = Tools(a.build, a.a64)
    tmp = tempfile.mkdtemp(prefix="fz_")
    r = analyse(tools, a.file, tmp)
    print(json.dumps({k: (sorted(v) if isinstance(v, set) else v) for k, v in r.items()}, indent=1))
    tools.close()
    return 1 if r["status"] == "diff" else 0


def cmd_shrink(a):
    tools = Tools(a.build, a.a64)
    src = open(a.file).read()
    tmp = tempfile.mkdtemp(prefix="fz_")
    p = os.path.join(tmp, "p.ember")
    open(p, "w").write(src)
    r = analyse(tools, p, tmp)
    if r["status"] != "diff":
        print("no difference to shrink")
        return 2
    want = {sg for sg, _ in r["diffs"]}
    small = shrink(tools, src, lambda rr: bool({sg for sg, _ in rr["diffs"]} & want), log=lambda m: print(m, flush=True))
    if a.out:
        open(a.out, "w").write(small)
    else:
        sys.stdout.write(small)
    tools.close()
    return 0


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--build", required=True)
    r.add_argument("--seed", type=int, required=True)
    r.add_argument("--count", type=int, default=100)
    r.add_argument("--jobs", type=int, default=3)
    r.add_argument("--size", type=int, default=3)
    r.add_argument("--feature", default="")
    r.add_argument("--out", default="fuzz_out")
    r.add_argument("--a64", default="")
    r.add_argument("--seconds", type=int, default=0)
    r.add_argument("--no-shrink", action="store_true")
    r.add_argument("--stop-after", type=int, default=0, help="stop after this many programs with a difference (the mutant campaign)")
    r.add_argument("--shrink-seconds", type=int, default=240)
    r.add_argument("--min-compared", type=int, default=0)
    r.add_argument("--mutant", type=int, default=0, help="run against backend_conf_runner_mut with fault N of the wasm emitter (1..27): it must be found")
    r.add_argument("--interp-fault", type=int, default=0, help="run with fault N of the interpreter's decoder (interp_bc::BcFault): it must be found")
    r.add_argument("--floor", action="append", default=[], help="BACKEND=N: at least N programs must have run on that back end")
    r.add_argument("--max-reject-pct", type=float, default=None)
    f = sub.add_parser("file")
    f.add_argument("--build", required=True)
    f.add_argument("--a64", default="")
    f.add_argument("file")
    s = sub.add_parser("shrink")
    s.add_argument("--build", required=True)
    s.add_argument("--a64", default="")
    s.add_argument("--out", default="")
    s.add_argument("file")
    a = ap.parse_args()
    return {"run": cmd_run, "file": cmd_file, "shrink": cmd_shrink}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
