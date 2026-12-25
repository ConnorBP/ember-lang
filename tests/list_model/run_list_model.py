#!/usr/bin/env python3
"""Random programs against a model (growable lists, typed containers phase 2).

Each program does a few hundred random list operations on a global list, a local list and a copy, folds the
state into a checksum after every step, and compares the final length and checksum with what this script's model
computed. A program returns 0 when they agree. Every program is run on the interpreter and the JIT, with no passes
and with the default passes, under guard pages (EMBER_LIST_GUARD=1).

usage: run_list_model.py BUILD_DIR [SEED [COUNT [OPS [list|map|both]]]]
"""
import os, random, subprocess, sys, tempfile

MASK = (1 << 64) - 1

def wrap(v):
    v &= MASK
    return v - (1 << 64) if v >> 63 else v

def gen(rng, ops):
    xs, ys = [], []
    h = 0
    lines = []
    def fold():
        nonlocal h
        last = xs[-1] if xs else -1
        h = wrap(h * 31 + len(xs) * 7 + last + (ys[0] if ys else 3))
        lines.append("    h = h * 31 + len(xs) * 7 + (len(xs) > 0 ? xs[len(xs) - 1] : -1) + (len(ys) > 0 ? ys[0] : 3);")
    for _ in range(ops):
        k = rng.randrange(12)
        v = rng.randrange(-1000, 1000)
        n = len(xs)
        if k <= 3 or n == 0 and k in (4, 5, 6, 7, 8):
            xs.append(v); lines.append(f"    push(xs, {v});")
        elif k == 4:
            i = rng.randrange(n + 1); xs.insert(i, v); lines.append(f"    insert(xs, {i}, {v});")
        elif k == 5:
            i = rng.randrange(n); del xs[i]; lines.append(f"    remove(xs, {i});")
        elif k == 6:
            i = rng.randrange(n); xs[i] = xs[-1]; xs.pop(); lines.append(f"    remove_swap(xs, {i});")
            if i == n - 1: pass
        elif k == 7:
            xs.pop(); lines.append("    pop(xs);")
        elif k == 8:
            i = rng.randrange(n); xs[i] = v; lines.append(f"    xs[{i}] = {v};")
        elif k == 9:
            ys = list(xs); lines.append("    ys = xs;")
        elif k == 10 and rng.randrange(6) == 0:
            xs = []; lines.append("    clear(xs);")
        elif k == 11 and n > 0 and rng.randrange(2) == 0:
            # a view taken before pushes that may grow the list: it keeps showing the old elements, then it is read
            cnt = rng.randrange(1, 12)
            old = list(xs); vals = [rng.randrange(-1000, 1000) for _ in range(cnt)]
            blk = ["    {", "        let v = xs[..];"] + [f"        push(xs, {x});" for x in vals]
            blk += ["        h = h * 31 + v[0] + v[v.len - 1] + v.len;", "    }"]
            lines.append("\n".join(blk))     # one entry: a part never splits a block
            xs += vals
            h = wrap(h * 31 + old[0] + old[-1] + len(old))
            continue
        elif k == 11:
            m = rng.randrange(0, 200); lines.append(f"    reserve(xs, {m});")
        else:
            xs.append(v); lines.append(f"    push(xs, {v});")
        fold()
    # lists that reserve exactly m elements (a list without memory gets exactly m) and are then filled to the very last slot,
    # by push (variant 0) or by an insert into the last free slot (variant 1): a block that is exactly full
    extra = []
    zsum = 0
    for z in range(6):
        m = rng.randrange(2, 45)
        zl = []
        extra.append(f"    reserve(z{z}, {m});")
        for _ in range(m - (1 if z % 2 else 0)):
            v = rng.randrange(-1000, 1000); zl.append(v); extra.append(f"    push(z{z}, {v});")
        if z % 2:
            i = rng.randrange(len(zl) + 1); v = rng.randrange(-1000, 1000); zl.insert(i, v); extra.append(f"    insert(z{z}, {i}, {v});")
        extra.append(f"    for (x in z{z}) {{ s += x; }}")
        zsum = wrap(zsum + sum(zl))
    # remove_swap model: moves the last into the hole, then drops the last (handled above); sum for the final check
    src = ["global xs: i64[..];", "global ys: i64[..];", "global h: i64;"] + [f"global z{z}: i64[..];" for z in range(6)] + [""]
    nparts = (len(lines) + 49) // 50
    for k in range(nparts):
        src += [f"fn part{k}() {{"] + lines[k * 50:(k + 1) * 50] + ["}", ""]
    src += ["fn run() -> i64 {", "    let loc: i64[..] = [1, 2, 3];"]
    src += [f"    part{k}();" for k in range(nparts)]
    src += ["    let mut s: i64 = 0;"] + extra + ["    let zs: i64 = s;", "    s = 0;", "    for (x in xs) { s += x; }",
            f"    if (len(xs) != {len(xs)}) {{ return 1; }}",
            f"    if (len(ys) != {len(ys)}) {{ return 2; }}",
            f"    if (h != {h}) {{ return 3; }}",
            f"    if (s != {wrap(sum(xs))}) {{ return 4; }}",
            f"    if (zs != {zsum}) {{ return 6; }}",
            "    if (len(loc) != 3) { return 5; }",
            "    return 0;", "}", "", "fn main() -> i64 { return run(); }", ""]
    return "\n".join(src)

def gen_map(rng, ops):
    """Random operations on a global map (keys u16, values i64) and a copy of it, against a vector of [key, value] pairs in insertion order."""
    m = []          # [[key, value], ...]
    mc = []
    h = 0
    lines = []
    def find(k):
        for i, kv in enumerate(m):
            if kv[0] == k: return i
        return -1
    def rkey():
        return rng.randrange(0, 40) if rng.randrange(4) else rng.randrange(0, 65536)
    def fold():
        nonlocal h
        h = wrap(h * 31 + len(m) * 7 + len(mc))
        lines.append("    h = h * 31 + len(m) * 7 + len(mc);")
    def fold_all():
        nonlocal h
        for k, v in m: h = wrap(h * 31 + k * 3 + v)
        lines.append("    for (k in m) { h = h * 31 + (k as i64) * 3 + m[k]; }")
    for step in range(ops):
        c = rng.randrange(16)
        k = rkey()
        v = rng.randrange(-1000, 1000)
        if c <= 5:
            i = find(k)
            if i >= 0: m[i][1] = v
            else: m.append([k, v])
            lines.append(f"    m[{k}] = {v};")
        elif c == 6:
            i = find(k)
            if i >= 0: m[i][1] = wrap(m[i][1] + v)
            lines.append(f"    if (has(m, {k})) {{ m[{k}] += {v}; }}")
        elif c in (7, 8):
            i = find(k)
            if i >= 0: del m[i]
            lines.append(f"    remove(m, {k});")
        elif c == 9:
            i = find(k)
            g = m[i][1] if i >= 0 else 77
            h = wrap(h * 31 + g)
            lines.append(f"    h = h * 31 + get(m, {k}, 77);")
        elif c == 10:
            h = wrap(h * 31 + (1 if find(k) >= 0 else 0))
            lines.append(f"    h = h * 31 + (has(m, {k}) ? 1 : 0);")
        elif c == 11:
            mc = [list(kv) for kv in m]; lines.append("    mc = m;")
        elif c == 12 and rng.randrange(8) == 0:
            m = []; lines.append("    clear(m);")
        elif c == 13:
            n = rng.randrange(0, 150); lines.append(f"    reserve(m, {n});")
        elif c == 14:
            fold_all(); continue
        else:
            i = find(k)
            if i >= 0: m[i][1] = v
            else: m.append([k, v])
            lines.append(f"    m[{k}] = {v};")
        fold()
    # maps that reserve exactly n entries and are filled to the very last slot (a block that is exactly full), then one more key
    extra = []
    zsum = 0
    for z in range(6):
        n = rng.randrange(2, 45)
        zm = {}
        extra.append(f"    reserve(z{z}, {n});")
        keys = rng.sample(range(0, 5000), n + 1)
        for key in keys[:n]:
            val = rng.randrange(-1000, 1000); zm[key] = val; extra.append(f"    z{z}[{key}] = {val};")
        extra.append(f"    for (k in z{z}) {{ s += z{z}[k] * 3 + (k as i64); }}")
        zsum = wrap(zsum + sum(v * 3 + k for k, v in zm.items()))
        if z % 2:
            val = rng.randrange(-1000, 1000); zm[keys[n]] = val; extra.append(f"    z{z}[{keys[n]}] = {val};")
            extra.append(f"    for (k in z{z}) {{ s += z{z}[k]; }}")
            zsum = wrap(zsum + sum(zm.values()))
    src = ["global m: map[u16]i64;", "global mc: map[u16]i64;", "global h: i64;"] + [f"global z{z}: map[u16]i64;" for z in range(6)] + [""]
    nparts = (len(lines) + 49) // 50
    for kk in range(nparts):
        src += [f"fn part{kk}() {{"] + lines[kk * 50:(kk + 1) * 50] + ["}", ""]
    ordh = 0
    for k, v in m: ordh = wrap(ordh * 31 + k + v * 3)
    mcs = 0
    for k, v in mc: mcs = wrap(mcs * 17 + k - v)
    src += ["fn run() -> i64 {", "    let loc: map[u16]i64;", "    loc[1] = 1;"]
    src += [f"    part{kk}();" for kk in range(nparts)]
    src += ["    let mut s: i64 = 0;"] + extra + ["    let zs: i64 = s;", "    let mut ord: i64 = 0;", "    for (k in m) { ord = ord * 31 + (k as i64) + m[k] * 3; }",
            "    let mut cs: i64 = 0;", "    for (k in mc) { cs = cs * 17 + (k as i64) - mc[k]; }",
            f"    if (len(m) != {len(m)}) {{ return 1; }}",
            f"    if (len(mc) != {len(mc)}) {{ return 2; }}",
            f"    if (h != {h}) {{ return 3; }}",
            f"    if (ord != {ordh}) {{ return 4; }}",
            f"    if (cs != {mcs}) {{ return 5; }}",
            f"    if (zs != {zsum}) {{ return 6; }}",
            "    if (len(loc) != 1) { return 7; }",
            "    return 0;", "}", "", "fn main() -> i64 { return run(); }", ""]
    return "\n".join(src)

def main():
    if len(sys.argv) < 2:
        print(__doc__); return 2
    build = sys.argv[1]
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    ops = int(sys.argv[4]) if len(sys.argv) > 4 else 300
    kinds = (sys.argv[5] if len(sys.argv) > 5 else "both").split(",")   # list, map, or both
    fault = os.environ.get("LIST_MODEL_FAULT")      # a control: the runner with the store's fault compiled in; the run must fail
    runner = os.path.join(build, "backend_conf_runner_lf" if fault else "backend_conf_runner")
    env = dict(os.environ, EMBER_LIST_GUARD="1")
    if fault: env["EMBER_LIST_FAULT"] = fault
    fails = 0
    runs = 0
    with tempfile.TemporaryDirectory() as td:
        for p in range(count):
            for kind in ("list", "map"):
                if "both" not in kinds and kind not in kinds: continue
                rng = random.Random(seed * 100003 + p + (0 if kind == "list" else 7919))
                src = (gen if kind == "list" else gen_map)(rng, ops)
                f = os.path.join(td, f"m{p}{kind}.ember")
                open(f, "w").write(src)
                for flags in ([], ["--passes", "none"], ["--passes", "default"], ["--passes", "constprop,cse,dce,licm"]):
                    # backend_conf_runner runs `main` on the interpreter and on the JIT and prints one result line each
                    r = subprocess.run([runner] + flags + [f], env=env, capture_output=True, text=True)
                    runs += 1
                    res = [l.split(None, 1)[1] for l in r.stdout.splitlines() if l.startswith(("interp main", "jit main"))]
                    bad = r.returncode != 0 or len(res) != 2 or res[0] != res[1]     # same result, units and globals hash on both
                    ok_val = all(l.startswith("main RESULT 0x0000000000000000 ") for l in res)
                    if bad or not ok_val:
                        fails += 1
                        keep = os.path.join(tempfile.gettempdir(), f"list_model_fail_{seed}_{p}_{kind}.ember")
                        open(keep, "w").write(src)
                        print(f"FAIL: seed {seed} program {p} {kind} {' '.join(flags)}: exit {r.returncode} {r.stdout.strip()[:300]} (kept {keep})")
    print(f"list_model: {count} programs of {ops} operations, {runs} runs, {fails} failure(s)")
    return 1 if fails else 0

sys.exit(main())
