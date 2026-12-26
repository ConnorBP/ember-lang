#!/usr/bin/env python3
"""Random programs against a model (growable lists, typed containers phase 2).

Each program does a few hundred random list operations on a global list, a local list and a copy, folds the
state into a checksum after every step, and compares the final length and checksum with what this script's model
computed. A program returns 0 when they agree. Every program is run on the interpreter and the JIT, with no passes
and with the default passes, under guard pages (EMBER_LIST_GUARD=1); the programs of kinds text and tval (maps with texts as values) also through ember_cli on the JIT at
levels 1 and 2 (LIST_MODEL_NEED_LEVELS=1 makes a missing ember_cli a failure).

usage: run_list_model.py BUILD_DIR [SEED [COUNT [OPS [list|map|text|tval|both]]]]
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
        k = rng.randrange(14)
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
        elif k == 12:   # resize: a shorter list drops the end, a longer one gets zeros (also where older elements were)
            nn = rng.randrange(0, n + 7)
            xs = xs[:nn] + [0] * (nn - n) if nn > n else xs[:nn]
            lines.append(f"    resize(xs, {nn});")
        elif k == 13:   # the pair walk: index and element; the length is re-read every round, so a body that pushes or pops is followed
            var = rng.randrange(3)
            i = 0
            if var == 0:
                lines.append("    for (i, x in xs) { h = h * 31 + i * 3 + x; }")
                while i < len(xs): h = wrap(h * 31 + i * 3 + xs[i]); i += 1
            elif var == 1:
                lines.append("    for (i, x in xs) { if (i < 4) { push(xs, x + 1); } h = h * 31 + i * 3 + x; }")
                while i < len(xs):
                    x = xs[i]
                    if i < 4: xs.append(wrap(x + 1))
                    h = wrap(h * 31 + i * 3 + x); i += 1
            else:
                lines.append("    for (i, x in xs) { if (i == 1 && len(xs) > 3) { pop(xs); } h = h * 31 + i * 3 + x; }")
                while i < len(xs):
                    x = xs[i]
                    if i == 1 and len(xs) > 3: xs.pop()
                    h = wrap(h * 31 + i * 3 + x); i += 1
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
    snap_k, snap_v = [], []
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
        c = rng.randrange(18)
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
        elif c == 16:   # the pair walk: key and a copy of the value; a key put in during the walk is visited, a removed one is not
            var = rng.randrange(3)
            if var == 0:
                for kk, vv in m: h = wrap(h * 31 + kk * 5 + vv)
                lines.append("    for (k, v in m) { h = h * 31 + (k as i64) * 5 + v; }")
            elif var == 1:
                nk = 40000 + rng.randrange(20000)
                lines.append(f"    for (k, v in m) {{ if (k < 20 && !has(m, {nk} + k)) {{ m[{nk} + k] = v + 1; }} h = h * 31 + (k as i64) * 5 + v; }}")
                i = 0
                while i < len(m):
                    kk, vv = m[i]
                    if kk < 20 and find(nk + kk) < 0: m.append([nk + kk, wrap(vv + 1)])
                    h = wrap(h * 31 + kk * 5 + vv); i += 1
            else:
                lines.append("    for (k, v in m) { if (k == 3 && len(m) > 2) { remove(m, 3); } h = h * 31 + (k as i64) * 5 + v; }")
                i = 0
                while i < len(m):
                    kk, vv = m[i]
                    if kk == 3 and len(m) > 2:
                        j = find(3); del m[j]
                    h = wrap(h * 31 + kk * 5 + vv); i += 1
        elif c == 17:   # keys(m) and values(m) into lists: a snapshot, the map changes on
            snap_k = [kv[0] for kv in m]; snap_v = [kv[1] for kv in m]
            lines.append("    ks = keys(m);")
            lines.append("    vs = values(m);")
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
    src = ["global m: map[u16]i64;", "global mc: map[u16]i64;", "global ks: u16[..];", "global vs: i64[..];", "global h: i64;"] + [f"global z{z}: map[u16]i64;" for z in range(6)] + [""]
    nparts = (len(lines) + 49) // 50
    for kk in range(nparts):
        src += [f"fn part{kk}() {{"] + lines[kk * 50:(kk + 1) * 50] + ["}", ""]
    ordh = 0
    for k, v in m: ordh = wrap(ordh * 31 + k + v * 3)
    mcs = 0
    for k, v in mc: mcs = wrap(mcs * 17 + k - v)
    snapsum = 0
    for k, v in zip(snap_k, snap_v): snapsum = wrap(snapsum * 31 + k + v * 3)
    src += ["fn run() -> i64 {", "    let loc: map[u16]i64;", "    loc[1] = 1;"]
    src += [f"    part{kk}();" for kk in range(nparts)]
    src += ["    let mut s: i64 = 0;"] + extra + ["    let zs: i64 = s;", "    let mut ord: i64 = 0;", "    for (k in m) { ord = ord * 31 + (k as i64) + m[k] * 3; }",
            "    let mut cs: i64 = 0;", "    for (k in mc) { cs = cs * 17 + (k as i64) - mc[k]; }",
            "    let mut sn: i64 = 0;", "    for (i, k in ks) { sn = sn * 31 + (k as i64) + vs[i] * 3; }",
            f"    if (len(ks) != {len(snap_k)} || len(vs) != {len(snap_v)}) {{ return 8; }}",
            f"    if (sn != {snapsum}) {{ return 9; }}",
            f"    if (len(m) != {len(m)}) {{ return 1; }}",
            f"    if (len(mc) != {len(mc)}) {{ return 2; }}",
            f"    if (h != {h}) {{ return 3; }}",
            f"    if (ord != {ordh}) {{ return 4; }}",
            f"    if (cs != {mcs}) {{ return 5; }}",
            f"    if (zs != {zsum}) {{ return 6; }}",
            "    if (len(loc) != 1) { return 7; }",
            "    return 0;", "}", "", "fn main() -> i64 { return run(); }", ""]
    return "\n".join(src)

def _mix(z):
    z = (z + 0x9E3779B97F4A7C15) & MASK
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK
    return z ^ (z >> 31)

def _unmix(z):
    z ^= (z >> 31) ^ (z >> 62)
    z = (z * 0x319642b2d24d8ec3) & MASK
    z ^= (z >> 27) ^ (z >> 54)
    z = (z * 0x96de1b173f119089) & MASK
    z ^= (z >> 30) ^ (z >> 60)
    return (z - 0x9E3779B97F4A7C15) & MASK

def full_collisions(rng, n, target):
    """n texts of 16 bytes with the same 64-bit hash `target`: the second word is chosen to bring the second round of the mix to it."""
    out = []
    for _ in range(n):
        w1 = rng.getrandbits(64)
        w2 = _unmix(target) ^ _mix(16 ^ w1)
        out.append(w1.to_bytes(8, "little") + w2.to_bytes(8, "little"))
    return out

def text_hash(b):
    """The hash of the store for a text: n, then every 8 bytes (little end first, the last filled with zeros) through mix."""
    h = len(b)
    for i in range(0, len(b), 8):
        h = _mix(h ^ int.from_bytes(b[i:i + 8], "little"))
    if not b: h = _mix(h)
    return h

def gen_text(rng, ops):
    """Random operations on a global map with words as keys (map[string]i64) and a copy of it, against a vector of [key, value] pairs in
    insertion order. The keys are short, empty, of 8 and 9 bytes, long (up to 255), and 24 of them share the low 5 bits of their hash."""
    letters = "abcdefghijklmnopqrstuvwxyz"
    pool = [b"", b"a", b"abcdefgh", b"abcdefghi", b"Romi", b"romi", b"x" * 255, b"y" * 200, b"z" * 17]
    pool += [bytes(rng.choice(letters.encode()) for _ in range(rng.randrange(1, 30))) for _ in range(30)]
    clus = []
    while len(clus) < 24:
        cand = bytes(rng.choice(letters.encode()) for _ in range(rng.randrange(3, 12)))
        if text_hash(cand) & 31 == 5 and cand not in clus: clus.append(cand)
    pool += clus
    pool += full_collisions(rng, 6, rng.getrandbits(64))    # one 64-bit hash, 16 bytes each, arbitrary bytes: an equal hash is not an equal text
    m, mc = [], []
    h = 0
    lines = []
    def lit(k):   # letters as they are, every other byte as \\xNN
        return '"' + "".join(chr(c) if 97 <= c <= 122 or 65 <= c <= 90 else "\\x%02x" % c for c in k) + '"'
    def find(k):
        for i, kv in enumerate(m):
            if kv[0] == k: return i
        return -1
    def rkey(): return rng.choice(pool) if rng.randrange(5) else bytes(rng.choice(letters.encode()) for _ in range(rng.randrange(0, 6)))
    def fold():
        nonlocal h
        h = wrap(h * 31 + len(m) * 7 + len(mc))
        lines.append("    h = h * 31 + len(m) * 7 + len(mc);")
    for step in range(ops):
        c = rng.randrange(16)
        k = rkey()
        v = rng.randrange(-1000, 1000)
        if c <= 5:
            i = find(k)
            if i >= 0: m[i][1] = v
            else: m.append([k, v])
            lines.append(f"    m[{lit(k)}] = {v};")
        elif c == 6:
            i = find(k)
            if i >= 0: m[i][1] = wrap(m[i][1] + v)
            lines.append(f"    if (has(m, {lit(k)})) {{ m[{lit(k)}] += {v}; }}")
        elif c in (7, 8):
            i = find(k)
            if i >= 0: del m[i]
            lines.append(f"    remove(m, {lit(k)});")
        elif c == 9:
            i = find(k)
            h = wrap(h * 31 + (m[i][1] if i >= 0 else 77))
            lines.append(f"    h = h * 31 + get(m, {lit(k)}, 77);")
        elif c == 10:
            h = wrap(h * 31 + (1 if find(k) >= 0 else 0))
            lines.append(f"    h = h * 31 + (has(m, {lit(k)}) ? 1 : 0);")
        elif c == 11:
            mc = [[kk, vv] for kk, vv in m]; lines.append("    mc = m;")
        elif c == 12 and rng.randrange(8) == 0:
            m = []; lines.append("    clear(m);")
        elif c == 13:
            lines.append(f"    reserve(m, {rng.randrange(0, 150)});")
        elif c == 14:
            for kk, vv in m: h = wrap(h * 31 + len(kk) * 3 + (kk[0] if kk else 0) + vv)
            lines.append("    for (k in m) { h = h * 31 + len(k) * 3 + (len(k) > 0 ? k[0] as i64 : 0) + m[k]; }")
            continue
        elif rng.randrange(4) == 0:
            # two reads of one map in one expression, the second with a read as its default (each must give its own entry)
            k2, k3 = rkey(), rkey()
            i, i2, i3 = find(k), find(k2), find(k3)
            h = wrap(h * 31 + (m[i][1] if i >= 0 else 7) + (m[i2][1] if i2 >= 0 else (m[i3][1] if i3 >= 0 else 9)) * 3)
            lines.append(f"    h = h * 31 + get(m, {lit(k)}, 7) + get(m, {lit(k2)}, get(m, {lit(k3)}, 9)) * 3;")
            continue
        elif rng.randrange(3) == 0:
            # a key built at run time in a buffer that is used again at once: the map has its own copy of the letters
            n = rng.randrange(1, 400)
            kb = b"k" + str(n).encode() + b"_" * (n % 37)
            i = find(kb)
            if i >= 0: m[i][1] = v
            else: m.append([kb, v])
            lines.append(f"    key({n}); m[buf[..]] = {v}; clear(buf);")
        elif rng.randrange(2) == 0:
            # removing the key of the round while walking: the walk goes by position, so the entry that moves up is passed over
            d = rng.randrange(2, 5)
            i = 0
            while i < len(m):
                if m[i][1] % d == 0: del m[i]
                i += 1
            lines.append(f"    for (k in m) {{ if (m[k] % {d} == 0) {{ remove(m, k); }} }}")
        else:
            i = find(k)
            if i >= 0: m[i][1] = v
            else: m.append([k, v])
            lines.append(f"    m[{lit(k)}] = {v};")
        fold()
    src = ["global m: map[string]i64;", "global mc: map[string]i64;", "global h: i64;", "global buf: u8[..64];",
           "fn key(n: i64) {", "    clear(buf); push(buf, 'k');", "    let mut d: i64 = 1; while (d * 10 <= n) { d = d * 10; }",
           "    let mut v: i64 = n; while (d > 0) { push(buf, (48 + v / d) as u8); v = v % d; d = d / 10; }",
           "    for (let mut j: i64 = 0; j < n % 37; j += 1) { push(buf, '_'); }", "}", ""]
    nparts = (len(lines) + 49) // 50
    for kk in range(nparts):
        src += [f"fn part{kk}() {{"] + lines[kk * 50:(kk + 1) * 50] + ["}", ""]
    ordh = 0
    for kk, vv in m: ordh = wrap(ordh * 31 + len(kk) + (kk[0] if kk else 0) + vv * 3)
    mcs = 0
    for kk, vv in mc: mcs = wrap(mcs * 17 + len(kk) - vv)
    src += ["fn run() -> i64 {", "    let loc: map[string]i64;", "    loc[\"one\"] = 1;"]
    src += [f"    part{kk}();" for kk in range(nparts)]
    src += ["    let mut ord: i64 = 0;", "    for (k in m) { ord = ord * 31 + len(k) + (len(k) > 0 ? k[0] as i64 : 0) + m[k] * 3; }",
            "    let mut cs: i64 = 0;", "    for (k in mc) { cs = cs * 17 + len(k) - mc[k]; }",
            f"    if (len(m) != {len(m)}) {{ return 1; }}",
            f"    if (len(mc) != {len(mc)}) {{ return 2; }}",
            f"    if (h != {h}) {{ return 3; }}",
            f"    if (ord != {ordh}) {{ return 4; }}",
            f"    if (cs != {mcs}) {{ return 5; }}",
            "    if (len(loc) != 1) { return 7; }",
            "    return 0;", "}", "", "fn main() -> i64 { return run(); }", ""]
    return "\n".join(src)

def gen_tval(rng, ops):
    """Random operations on a map with words as keys and texts as values (map[string]string), a map of numbers to texts (map[i64]string) and
    a copy of each, against vectors of [key, text] pairs in insertion order. Texts are empty, short, of 8 and 9 bytes and long (up to 300): from
    literals, from a buffer that is used again at once (`fill`), from the text of another entry of the same map, and rewritten again and again."""
    letters = "abcdefghijklmnopqrstuvwxyz"
    kpool = [b"", b"a", b"abcdefgh", b"Romi", b"romi"] + [bytes(rng.choice(letters.encode()) for _ in range(rng.randrange(1, 20))) for _ in range(12)]
    npool = list(range(-3, 12)) + [1000, -1000]
    def lit(k):
        return '"' + "".join(chr(c) if 97 <= c <= 122 or 65 <= c <= 90 else "\\x%02x" % c for c in k) + '"'
    M = {"m": [], "mc": [], "nm": [], "nmc": []}
    isword = {"m": True, "mc": True, "nm": False, "nmc": False}
    h = 0
    lines = []
    def key(name, k): return lit(k) if isword[name] else str(k)
    def pick(name): return rng.choice(kpool) if isword[name] else rng.choice(npool)
    def find(name, k):
        for i, kv in enumerate(M[name]):
            if kv[0] == k: return i
        return -1
    def filled(n, seed): return bytes(97 + (seed * 7 + i * 3) % 26 for i in range(n))
    def ft(t): return len(t) * 131 + (t[0] if t else 5) * 17 + (t[-1] if t else 3) + sum(t) % 1009
    def fold():
        nonlocal h
        h = wrap(h * 31 + len(M["m"]) * 7 + len(M["nm"]) * 3 + len(M["mc"]) + len(M["nmc"]) * 5)
        lines.append("    h = h * 31 + len(m) * 7 + len(nm) * 3 + len(mc) + len(nmc) * 5;")
    def setv(name, k, t):
        i = find(name, k)
        if i >= 0: M[name][i][1] = t
        else: M[name].append([k, t])
    for step in range(ops):
        name = rng.choice(["m", "nm"])
        cp = name + "c"
        k = pick(name)
        c = rng.randrange(15)
        if c <= 2:
            t = rng.choice([b"", b"x", b"hello", b"abcdefgh", b"abcdefghi", b"Romi was here"])
            setv(name, k, t); lines.append(f"    {name}[{key(name, k)}] = {lit(t)};")
        elif c <= 5:
            n = rng.choice([0, 1, 7, 8, 9, 15, 16, 17, 40, 100, 255, 256, 300]); seed = rng.randrange(26)
            setv(name, k, filled(n, seed)); lines.append(f"    fill({n}, {seed}); {name}[{key(name, k)}] = buf[..]; clear(buf);")
        elif c == 6:
            i = find(name, k)
            h = wrap(h * 31 + (ft(M[name][i][1]) if i >= 0 else 77))
            lines.append(f"    h = h * 31 + (has({name}, {key(name, k)}) ? ft({name}[{key(name, k)}]) : 77);")
        elif c == 7:
            i = find(name, k)
            h = wrap(h * 31 + (ft(M[name][i][1]) if i >= 0 else ft(b"dflt")))
            lines.append(f"    h = h * 31 + ft(get({name}, {key(name, k)}, \"dflt\"));")
        elif c == 8:
            i = find(name, k)
            if i >= 0: del M[name][i]
            lines.append(f"    remove({name}, {key(name, k)});")
        elif c == 9:
            # the text of another entry of the same map: the new text is read from the letters it is written into
            k2 = pick(name); i2 = find(name, k2)
            if i2 >= 0: setv(name, k, M[name][i2][1])
            lines.append(f"    if (has({name}, {key(name, k2)})) {{ {name}[{key(name, k)}] = {name}[{key(name, k2)}]; }}")
        elif c == 10:
            M[cp] = [[kk, tt] for kk, tt in M[name]]; lines.append(f"    {cp} = {name};")
        elif c == 11 and rng.randrange(6) == 0:
            M[name] = []; lines.append(f"    clear({name});")
        elif c == 12:
            lines.append(f"    reserve({name}, {rng.randrange(0, 120)});")
        elif c == 13:
            for kk, tt in M[name]: h = wrap(h * 31 + ft(tt))
            lines.append(f"    for (k in {name}) {{ h = h * 31 + ft({name}[k]); }}")
            continue
        else:
            # the same entry rewritten again and again (the free letters are reused)
            reps = rng.randrange(2, 9); n = rng.choice([30, 64, 200]); seed = rng.randrange(26)
            for r in range(reps): setv(name, k, filled(n + r, seed + r))
            lines.append(f"    for (let mut r: i64 = 0; r < {reps}; r += 1) {{ fill({n} + r, {seed} + r); {name}[{key(name, k)}] = buf[..]; clear(buf); }}")
        fold()
    src = ["global m: map[string]string;", "global mc: map[string]string;", "global nm: map[i64]string;", "global nmc: map[i64]string;",
           "global h: i64;", "global buf: u8[..320];",
           "fn fill(n: i64, seed: i64) { clear(buf); for (let mut i: i64 = 0; i < n; i += 1) { push(buf, 97 + ((seed * 7 + i * 3) % 26) as u8); } }",
           "fn ft(t: u8[]) -> i64 { let mut s: i64 = 0; for (c in t) { s += c as i64; } return len(t) * 131 + (len(t) > 0 ? t[0] as i64 : 5) * 17 + (len(t) > 0 ? t[len(t) - 1] as i64 : 3) + s % 1009; }", ""]
    nparts = (len(lines) + 49) // 50
    for kk in range(nparts):
        src += [f"fn part{kk}() {{"] + lines[kk * 50:(kk + 1) * 50] + ["}", ""]
    chk = lambda name: 0
    def walk(name):
        r = 0
        for kk, tt in M[name]: r = wrap(r * 31 + ft(tt))
        return r
    src += ["fn run() -> i64 {"]
    src += [f"    part{kk}();" for kk in range(nparts)]
    src += ["    let mut a: i64 = 0; let mut b: i64 = 0; let mut c: i64 = 0; let mut d: i64 = 0;",
            "    for (k in m) { a = a * 31 + ft(m[k]); }", "    for (k in nm) { b = b * 31 + ft(nm[k]); }",
            "    for (k in mc) { c = c * 31 + ft(mc[k]); }", "    for (k in nmc) { d = d * 31 + ft(nmc[k]); }",
            f"    if (len(m) != {len(M['m'])} || len(nm) != {len(M['nm'])} || len(mc) != {len(M['mc'])} || len(nmc) != {len(M['nmc'])}) {{ return 1; }}",
            f"    if (h != {h}) {{ return 2; }}",
            f"    if (a != {walk('m')}) {{ return 3; }}", f"    if (b != {walk('nm')}) {{ return 4; }}",
            f"    if (c != {walk('mc')}) {{ return 5; }}", f"    if (d != {walk('nmc')}) {{ return 6; }}",
            "    return 0;", "}", "", "fn main() -> i64 { return run(); }", ""]
    return "\n".join(src)


def main():
    if len(sys.argv) < 2:
        print(__doc__); return 2
    build = sys.argv[1]
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    ops = int(sys.argv[4]) if len(sys.argv) > 4 else 300
    kinds = (sys.argv[5] if len(sys.argv) > 5 else "both").split(",")   # list, map, text, or both (all three)
    fault = os.environ.get("LIST_MODEL_FAULT")      # a control: the runner with the store's fault compiled in; the run must fail
    runner = os.path.join(build, "backend_conf_runner_lf" if fault else "backend_conf_runner")
    env = dict(os.environ, EMBER_LIST_GUARD="1")
    if fault: env["EMBER_LIST_FAULT"] = fault
    fails = 0
    runs = 0
    no_cli = False
    with tempfile.TemporaryDirectory() as td:
        for p in range(count):
            for kind in ("list", "map", "text", "tval"):
                if "both" not in kinds and kind not in kinds: continue
                if kind == "tval" and "tval" not in kinds: continue    # the maps of texts are asked for by name (they take longer)
                rng = random.Random(seed * 100003 + p + {"list": 0, "map": 7919, "text": 15877, "tval": 31963}[kind])
                src = {"list": gen, "map": gen_map, "text": gen_text, "tval": gen_tval}[kind](rng, ops)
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
                # the native JIT at its other code generation levels (the runner above compiles at the default one): the program checks
                # itself against the model and returns 0, which is ember_cli's exit status
                cli = os.path.join(build, "ember_cli.exe" if os.name == "nt" else "ember_cli")
                if kind not in ("text", "tval"): continue     # the lists and the maps of numbers run at the default level only (time)
                if not fault and not os.path.exists(cli):
                    if not no_cli: print(f"list_model: no {cli}: the JIT levels 1 and 2 are NOT run")
                    no_cli = True
                    if os.environ.get("LIST_MODEL_NEED_LEVELS"): fails += 1
                if not fault and os.path.exists(cli):
                    for level in ("1", "2"):
                        r = subprocess.run([cli, "run", f, "--jit-level", level], env=env, capture_output=True, text=True)
                        runs += 1
                        if r.returncode != 0:
                            fails += 1
                            keep = os.path.join(tempfile.gettempdir(), f"list_model_fail_{seed}_{p}_{kind}.ember")
                            open(keep, "w").write(src)
                            print(f"FAIL: seed {seed} program {p} {kind} --jit-level {level}: exit {r.returncode} {(r.stdout + r.stderr).strip()[:300]} (kept {keep})")
    print(f"list_model: {count} programs of {ops} operations, {runs} runs, {fails} failure(s)")
    return 1 if fails else 0

sys.exit(main())
