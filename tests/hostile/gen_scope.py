#!/usr/bin/env python3
"""gen_scope.py - random programs that crowd list and map statements (walks, pushes, puts, copies, views) into few functions.

The statements of lists and maps share the frame bytes of their temporaries (docs/spec/TYPE_SYSTEM.md 17.6). These programs are
made to catch two live temporaries in one slot: walks nested three deep over lists, number maps, text maps and maps of texts (`map[K]string`: a text put, replaced, copied from an
entry of the same map, read whole and in parts, held while the map takes more), bodies that leave
through break, continue and return, defers that run list statements at such an exit, pushes and copies whose value reads the
walked container, walks in both arms of an `if`, in `switch` and `match` arms and in a `for` step, struct values, references
(`l: T[..]`, `m: map[K]V`), views held while the store grows, and a trap in the middle of all that.

hostile_run compares them with the sharing on and off (`--modes i,ns:i,0,ns:0,1,ns:1,2,ns:2`): result, trap and units.

usage: gen_scope.py --seed S --count N [--first I] [--no-defer] --out FILE      (the file format of gen_hostile.py: one `//@@ name` per program)
"""
import argparse, random

TEXTS = ['"a"', '"bb"', '"ROPE"', '"key4"', '"lantern"', '"a long key of thirty-one bytes."', '""', '"zz9"']


class Gen:
    def __init__(self, rng, defers=True):
        self.rng = rng
        self.defers = defers   # --no-defer: no `defer` (the WebAssembly emitter refuses its cleanup code, and such a program says nothing about it)
        self.n = 0
        self.fns = []          # (name, kind) helper functions made so far
        self.out = []

    def fresh(self, p):
        self.n += 1
        return f"{p}{self.n}"

    # ---- containers -------------------------------------------------------------------------------------------------
    # kind: LI i64 list, LB u8 list, LS struct list, BI bounded i64 list, MU map[u32]i64, MS map[i64]P, MA map[u32]i64[3],
    #       TI map[string]i64, TS map[string]P, VU map[u32]string, VT map[string]string (texts as values)
    DECL = {"LI": "i64[..]", "LB": "u8[..]", "LS": "P[..]", "BI": "i64[..6]", "MU": "map[u32]i64", "MS": "map[i64]P",
            "MA": "map[u32]i64[3]", "TI": "map[string]i64", "TS": "map[string]P", "AI": "i64[5]", "AF": "f64[3]",
            "VU": "map[u32]string", "VT": "map[string]string"}
    INIT = {"AI": " = [3, 1, 4, 1, 5]", "AF": " = [1.5, 2.25, -3.5]"}

    def pick(self, ctx, kinds):
        c = [x for x in ctx["cont"] if x[1] in kinds]
        return self.rng.choice(c) if c else None

    # ---- expressions -------------------------------------------------------------------------------------------------
    def atom(self, ctx):
        r = self.rng
        k = r.randrange(16)
        if k < 3: return str(r.choice([0, 1, 2, 3, 5, 7, 13, 255, 1000, -1, -7]))
        if k < 6 and ctx["ints"]: return r.choice(ctx["ints"])
        if k == 6: return "r"
        if k == 7: return "TK"
        c = r.choice(ctx["cont"])
        name, kind = c
        if k == 8: return f"len({name})"
        if kind in ("LI", "BI"):
            return f"(len({name}) > 0 ? {name}[(({self.simple(ctx)}) & 1023) % len({name})] : 7)"
        if kind == "LB":
            return f"(len({name}) > 0 ? {name}[(({self.simple(ctx)}) & 1023) % len({name})] as i64 : 9)"
        if kind == "LS":
            f = r.choice(["a as i64", "b as i64", "c"])
            return f"(len({name}) > 0 ? {name}[(({self.simple(ctx)}) & 1023) % len({name})].{f} : 11)"
        if kind == "MU":
            key = self.nkey(ctx, kind)
            return r.choice([f"get({name}, {key}, 17)", f"(has({name}, {key}) ? 1 : 0)"])
        if kind == "MS":
            key = self.nkey(ctx, kind)
            f = r.choice(["a as i64", "b as i64", "c"])
            return f"(has({name}, {key}) ? {name}[{key}].{f} : 19)"
        if kind == "MA":
            key = self.nkey(ctx, kind)
            return f"(has({name}, {key}) ? {name}[{key}][{r.randrange(3)}] : 23)"
        if kind == "TI":
            key = self.tkey(ctx)
            return r.choice([f"get({name}, {key}, 29)", f"(has({name}, {key}) ? 1 : 0)"])
        if kind == "TS":
            key = self.tkey(ctx)
            return f"(has({name}, {key}) ? {name}[{key}].c : 31)"
        if kind in ("VU", "VT"):   # a text value: its length, its letters, a part of it
            if r.randrange(2): return f"len({name})"   # half as often: each read keeps a view and a literal in the frame when the sharing is off
            key = self.nkey(ctx, kind) if kind == "VU" else self.tkey(ctx)
            return r.choice([f"len(get({name}, {key}, {r.choice(TEXTS)}))", f"(has({name}, {key}) ? th({name}[{key}]) : 43)",
                             f"th(get({name}, {key}, \"zz\")[{r.choice(['..', '1..', '..1', '0..0'])}])",
                             f"(get({name}, {key}, \"a\") == {self.tkey(ctx)} ? 47 : 53)"])
        if kind == "AI": return f"{name}[{r.randrange(5)}]"
        if kind == "AF": return f"(({name}[{r.randrange(3)}] * 2.5) as i64)"
        return "3"

    def simple(self, ctx):
        r = self.rng
        k = r.randrange(6)
        if k == 0: return str(r.randrange(0, 9))
        if k == 1: return "r"
        if k == 2: return "TK"
        if k == 3 and ctx["ints"]: return r.choice(ctx["ints"])
        return r.choice(["r", "(r >> 3)", "(r + TK)", "(r ^ 5)"])

    def nkey(self, ctx, kind):
        # the key of a number map: a literal or a plain variable (sema wants a key that is cheap to read twice)
        r = self.rng
        if kind == "MS": return r.choice(["kq", "kq", str(r.randrange(8)), "TK"])
        return r.choice(["ku", "ku", str(r.randrange(8))])

    def tkey(self, ctx):
        r = self.rng
        if ctx["texts"] and r.randrange(3):
            return r.choice(ctx["texts"])
        return r.choice(TEXTS)

    def ex(self, ctx, d=0):
        r = self.rng
        if d >= 2 or r.randrange(3) == 0:
            return self.atom(ctx)
        k = r.randrange(9)
        a, b = self.ex(ctx, d + 1), self.ex(ctx, d + 1)
        if k < 2: return f"({a} + {b})"
        if k == 2: return f"({a} - {b})"
        if k == 3: return f"({a} * {b})"
        if k == 4: return f"({a} ^ {b})"
        if k == 5: return f"mix({a}, {b})"
        if k == 6: return f"(({a}) > ({b}) ? {self.ex(ctx, d + 1)} : {b})"
        if k == 7 and self.fns: return self.call(ctx, d)
        return f"(({a}) & 255)"

    def call(self, ctx, d):
        name, sig = self.rng.choice(self.fns)
        args = []
        for kind in sig:
            c = self.pick(ctx, (kind,))
            if c is None: return self.atom(ctx)
            args.append(c[0])
        args.append(self.ex(ctx, d + 1))
        return f"{name}({', '.join(args)})"

    def elem(self, ctx, kind):
        e = self.ex(ctx, 1)
        if kind in ("LI", "BI", "MU", "TI"): return e
        if kind in ("VU", "VT"):   # a text: a literal or a key in reach, the text of an entry of a text map (maybe the map written to), the bytes of a list
            j = self.rng.randrange(6)
            c = self.pick(ctx, ("VU", "VT"))
            if j == 0 and c:
                return f"get({c[0]}, {self.nkey(ctx, c[1]) if c[1] == 'VU' else self.tkey(ctx)}, {self.rng.choice(TEXTS)})"
            b = self.pick(ctx, ("LB",))
            if j == 1 and b: return f"{b[0]}[..]"
            return self.tkey(ctx)
        if kind == "LB": return f"(({e}) as u8)"
        if kind == "MA": return f"[{e}, {self.ex(ctx, 1)}, r]"
        return f"P {{ a: (({e}) as i32), b: (({self.ex(ctx, 1)}) as u8), c: {self.ex(ctx, 1)} }}"

    # ---- statements --------------------------------------------------------------------------------------------------
    def block(self, ctx, depth, ind, n=None):
        r = self.rng
        lines = []
        p = "    " * ind
        for _ in range(n if n is not None else r.randrange(1, 5)):
            j = r.randrange(12)
            if j == 0:      # a local of the body, read by the statements after it
                v = self.fresh("lv")
                lines.append(f"{p}let {v}: i64 = {self.ex(ctx)};")
                ctx = self.sub(ctx, [v])
            elif j == 1:    # a struct or an array taken out of a container, then read
                c = self.pick(ctx, ("LS", "MA"))
                v = self.fresh("lv")
                if c and c[1] == "LS":
                    lines.append(f"{p}let mut {v}: P = P {{ a: 1, b: 2, c: r }};")
                    lines.append(f"{p}if (len({c[0]}) > 0) {{ {v} = {c[0]}[(({self.simple(ctx)}) & 1023) % len({c[0]})]; }}")
                    ctx = self.sub(ctx, [f"{v}.c", f"({v}.a as i64)"])
                elif c:
                    lines.append(f"{p}let mut {v}: i64[3] = [r, 2, 3];")
                    lines.append(f"{p}if (has({c[0]}, ku)) {{ {v} = {c[0]}[ku]; }}")
                    ctx = self.sub(ctx, [f"{v}[0]", f"{v}[2]"])
            lines += self.stmt(ctx, depth, ind)
        return lines

    def sub(self, ctx, ints=(), texts=(), loop=None):
        c = dict(ctx)
        c["ints"] = ctx["ints"] + list(ints)
        c["texts"] = ctx["texts"] + list(texts)
        if loop is not None: c["loop"] = loop
        return c

    def stmt(self, ctx, depth, ind):
        r = self.rng
        p = "    " * ind
        k = r.randrange(41)
        if k == 40: k = 39
        deep = depth >= 3
        if k < 3: return [f"{p}r = mix(r, {self.ex(ctx)});"]
        if k == 3: return [f"{p}ku = ((({self.simple(ctx)}) & 7) as u32); kq = (({self.simple(ctx)}) & 7);"]
        if k == 4: return [f"{p}H{r.randrange(4)} = mix(H{r.randrange(4)}, {self.ex(ctx)});"]
        if k < 9:   # list change
            c = self.pick(ctx, ("LI", "LB", "LS", "BI"))
            if not c: return []
            name, kind = c
            cap = 5 if kind == "BI" else r.choice([3, 5, 9])
            j = r.randrange(8)
            if j == 0 and kind != "BI":   # the value is an element of the very list that may grow
                return [f"{p}if (len({name}) > 0 && len({name}) < {cap}) {{ push({name}, {name}[(({self.simple(ctx)}) & 1023) % len({name})]); }}"]
            if j < 3: return [f"{p}if (len({name}) < {cap}) {{ push({name}, {self.elem(ctx, kind)}); }}"]
            if j == 3: return [f"{p}if (len({name}) > 0) {{ pop({name}); }}"]
            if j == 4: return [f"{p}if (len({name}) > 1) {{ remove({name}, (({self.simple(ctx)}) & 1023) % len({name})); }}"]
            if j == 5: return [f"{p}if (len({name}) < {cap}) {{ insert({name}, (({self.simple(ctx)}) & 1023) % (len({name}) + 1), {self.elem(ctx, kind)}); }}"]
            if j == 6:
                tv = self.fresh("tv")
                return [f"{p}if (len({name}) > 0) {{ let {tv} = {self.elem(ctx, kind)}; {name}[(({self.simple(ctx)}) & 1023) % len({name})] = {tv}; }}"]
            return [f"{p}if (len({name}) > 2) {{ remove_swap({name}, (({self.simple(ctx)}) & 1023) % len({name})); }}"]
        if k < 14:  # map change
            c = self.pick(ctx, ("MU", "MS", "MA", "TI", "TS", "VU", "VT"))
            if not c: return []
            name, kind = c
            if kind in ("TI", "TS", "VT"): key = self.tkey(ctx)
            else: key = self.nkey(ctx, kind)
            j = r.randrange(8)
            if j == 0:   # the value is another entry of the very map that may grow
                key2 = self.tkey(ctx) if kind in ("TI", "TS", "VT") else self.nkey(ctx, kind)
                return [f"{p}if (has({name}, {key2})) {{ {name}[{key}] = {name}[{key2}]; }}"]
            if j < 5: return [f"{p}{name}[{key}] = {self.elem(ctx, kind)};"]
            if j < 7: return [f"{p}remove({name}, {key});"]
            return [f"{p}if (len({name}) > 6) {{ clear({name}); }}"]
        if k == 14:  # copy between two of a kind
            a = self.pick(ctx, tuple(self.DECL))
            b = self.pick(ctx, (a[1],))
            if a[1] in ("BI", "AI", "AF") or a[0] == b[0] or a[0] in ctx["walked"]: return []
            return [f"{p}{a[0]} = {b[0]};"]
        if k == 15:  # a view held while the list grows
            c = self.pick(ctx, ("LI", "LB"))
            if not c: return []
            name, kind = c
            v = self.fresh("vw")
            body = [f"{p}{{", f"{p}    let {v} = {name}[..];"]
            for _ in range(r.randrange(1, 9)):
                body.append(f"{p}    if (len({name}) < 24) {{ push({name}, {self.elem(ctx, kind)}); }}")
            body.append(f"{p}    r = mix(r, {v}.len + ({v}.len > 0 ? {v}[0] as i64 + {v}[{v}.len - 1] as i64 : 0));")
            body.append(f"{p}}}")
            return body
        if k == 39:  # a text of a map held while the map takes more texts (its letters grow and move); a part of it goes back in
            c = self.pick(ctx, ("VU", "VT"))
            if not c: return []
            name, kind = c
            mk = (lambda: self.nkey(ctx, kind)) if kind == "VU" else (lambda: self.tkey(ctx))
            v = self.fresh("hv")
            body = [f"{p}{{", f"{p}    let {v} = get({name}, {mk()}, \"nothing here\");"]
            for _ in range(r.randrange(1, 5)):   # few: every put has temporaries of its own when the sharing is off (the 128 KiB of a frame)
                body.append(f"{p}    if (len({name}) < 24) {{ {name}[{mk()}] = {self.elem(ctx, kind)}; }}")
            if r.randrange(2): body.append(f"{p}    {name}[{mk()}] = {v}[{r.choice(['..', '1..', '..2'])}];")
            body.append(f"{p}    r = mix(r, th({v}));")
            body.append(f"{p}}}")
            return body
        if k == 16 and ctx["loop"]: return [f"{p}if ((({self.ex(ctx, 1)}) & 7) == 0) {{ {r.choice(['break', 'continue'])}; }}"]
        if k == 17: return [f"{p}if ((({self.ex(ctx, 1)}) & 31) == 0) {{ return mix(r, {self.ex(ctx, 1)}); }}"]
        if k == 18: return [f"{p}r = mix(r, {self.ex(ctx)});"]
        if k == 19 and ctx["trap"]:   # a read that traps on a late tick
            c = self.pick(ctx, ("LI", "MU", "TI"))
            if not c: return []
            name, kind = c
            if kind == "LI": return [f"{p}if (TK > {ctx['trap']}) {{ r = mix(r, {name}[len({name}) + (r & 3)]); }}"]
            if kind == "MU": return [f"{p}if (TK > {ctx['trap']}) {{ r = mix(r, {name}[(99 + (r & 3)) as u32]); }}"]
            return [f"{p}if (TK > {ctx['trap']}) {{ r = mix(r, {name}[\"Nobody\"]); }}"]
        if deep: return [f"{p}r = mix(r, {self.ex(ctx)});"]
        if k < 27:  # a walk
            c = self.pick(ctx, tuple(self.DECL))
            name, kind = c
            v = self.fresh("wk")
            walked = dict(ctx); walked["walked"] = ctx["walked"] + [name]
            if kind in ("LI", "BI", "AI"): ints, texts = [v], []
            elif kind == "AF": ints, texts = [f"(({v} * 1.5 + 0.25) as i64)", f"(({v} - 7.0) as i64)"], []
            elif kind == "LB": ints, texts = [f"({v} as i64)"], []
            elif kind == "LS": ints, texts = [f"({v}.a as i64)", f"{v}.c"], []
            elif kind in ("MU", "MA"): ints, texts = [f"({v} as i64)"] + ([f"{name}[{v}]"] if kind == "MU" else [f"{name}[{v}][1]"]), []
            elif kind == "MS": ints, texts = [v, f"{name}[{v}].c"], []
            elif kind == "VU": ints, texts = [f"({v} as i64)", f"len({name}[{v}])"], []
            elif kind == "VT": ints, texts = [f"len({v})", f"len({name}[{v}])"], [v]
            else: ints, texts = [f"len({v})", f"({name}[{v}]" + (")" if kind == "TI" else ".c)")], [v]
            # reading the walked map by the walk's key is only safe while the body cannot remove it: guard with has
            if kind in ("MU", "MA", "MS", "TI", "TS", "VU", "VT"):
                g = ints[-1]
                ints[-1] = f"(has({name}, {v}) ? {g} : 41)"
            body = self.block(self.sub(walked, ints, texts, loop=True), depth + 1, ind + 1)
            if kind in ("TI", "TS", "VT") and r.randrange(3) == 0:
                cv = self.fresh("ch")
                body += [f"{p}    for ({cv} in {v}) {{ r = mix(r, {cv} as i64); }}"]
            if kind in ("VU", "VT") and r.randrange(2) == 0:   # the letters of the walked entry, after whatever the body did to the map
                body += [f"{p}    r = mix(r, th(get({name}, {v}, \"gone\")));"]
            return [f"{p}for ({v} in {name}) {{"] + body + [f"{p}}}"]
        if k < 31:
            a = self.block(ctx, depth + 1, ind + 1)
            b = self.block(ctx, depth + 1, ind + 1)
            return [f"{p}if ((({self.ex(ctx, 1)}) & 1) == 0) {{"] + a + [f"{p}}} else {{"] + b + [f"{p}}}"]
        if k < 33:
            i = self.fresh("ix")
            body = self.block(self.sub(ctx, [i], loop=True), depth + 1, ind + 1)
            n = r.randrange(1, 4)
            if r.randrange(2):
                c = self.pick(ctx, ("LI",))
                step = f"{i} += 1" if not c or r.randrange(2) else f"{i} += 1 + (len({c[0]}) & 0)"
                if self.fns and r.randrange(2): step = f"{i} += 1 + (({self.call(ctx, 1)}) & 0)"
                return [f"{p}for (let mut {i}: i64 = 0; {i} < {n}; {step}) {{"] + body + [f"{p}}}"]
            return [f"{p}{{", f"{p}    let mut {i}: i64 = 0;", f"{p}    while ({i} < {n}) {{", f"{p}        {i} += 1;"] + \
                   ["    " + x for x in body] + [f"{p}    }}", f"{p}}}"]
        if k < 35:
            arms = []
            for v in range(3):
                arms += [f"{p}    case {v}:"] + self.block(self.sub(ctx, loop=False), depth + 1, ind + 2, 2) + [f"{p}        break;"]
            return [f"{p}switch ((({self.ex(ctx, 1)}) & 3)) {{"] + arms + [f"{p}    default:", f"{p}        r = mix(r, 5);", f"{p}        break;", f"{p}}}"]
        if k < 37:
            arms = []
            for v in range(2):
                arms += [f"{p}    {v} => {{"] + self.block(ctx, depth + 1, ind + 2, 2) + [f"{p}    }},"]
            return [f"{p}match ((({self.ex(ctx, 1)}) & 3)) {{"] + arms + [f"{p}    _ => {{ r = mix(r, 6); }}", f"{p}}}"]
        if k == 37 and ctx["defer_ok"]:
            body = self.block(ctx, depth + 1, ind + 1)
            c = self.pick(ctx, ("LI",))
            d = f"{p}    defer H2 = mix(H2, {self.call(ctx, 1)});" if self.fns and r.randrange(2) else f"{p}    defer H2 = mix(H2, r);"
            if c and r.randrange(3) == 0:   # a deferred element write: a list statement that runs at every way out of the block
                d = f"{p}    defer {c[0]}[len({c[0]}) - 1] = r & 1023;"
            return [f"{p}{{", d] + body + [f"{p}}}"]
        if k == 38 and ctx["local_ok"]:
            kind = r.choice(["LI", "MU", "TI", "LB", "VU", "VT"])
            if ind != 1: return []
            v = self.fresh("loc")
            ctx["cont"].append((v, kind))
            return [f"{p}let mut {v}: {self.DECL[kind]};"]
        return [f"{p}r = mix(r, {self.ex(ctx)});"]

    # ---- functions and the program ------------------------------------------------------------------------------------
    def helper(self, glob, trap):
        r = self.rng
        name = self.fresh("hf")
        sig = [r.choice(list(self.DECL)) for _ in range(r.randrange(1, 4))]
        sig = [s for s in sig if s not in ("BI", "AI", "AF")] or ["LI"]
        params = [(self.fresh("pa"), kind) for kind in sig]
        ctx = {"cont": list(glob) + params if r.randrange(3) else list(params), "ints": ["d"], "texts": [], "loop": False,
               "walked": [], "trap": trap, "defer_ok": self.defers, "local_ok": False}
        if not ctx["cont"]: ctx["cont"] = list(glob)
        body = self.block(ctx, 0, 1, r.randrange(2, 7))
        ps = ", ".join(f"{n}: {self.DECL[k]}" for n, k in params)
        self.out.append(f"fn {name}({ps}, d: i64) -> i64 {{")
        self.out.append("    let mut r: i64 = d;")
        self.out.append("    let mut ku: u32 = ((d & 7) as u32);")
        self.out.append("    let mut kq: i64 = (d >> 1) & 7;")
        self.out += body
        self.out.append("    return r;")
        self.out.append("}")
        self.fns.append((name, sig))

    def program(self):
        r = self.rng
        o = self.out
        o += ["//@depth 12", "global H0: i64 = 0;", "global H1: i64 = 0;", "global H2: i64 = 0;", "global H3: i64 = 0;", "global TK: i64 = 0;",
              "struct P { a: i32; b: u8; c: i64; }",
              "fn mix(h: i64, v: i64) -> i64 { return (h ^ v) * 1099511628211 + (h >> 17); }",
              "fn th(x: u8[]) -> i64 { let mut h: i64 = len(x); for (c in x) { h = h * 31 + c as i64; } return h; }"]
        glob = []
        kinds = list(self.DECL)
        for kind in kinds + [r.choice(kinds) for _ in range(r.randrange(0, 4))]:
            n = self.fresh("gg")
            glob.append((n, kind))
            o.append(f"global {n}: {self.DECL[kind]}{self.INIT.get(kind, '')};")
        trap = 0 if r.randrange(4) == 0 else r.randrange(3, 20)   # 0: calm, no trapping read
        for _ in range(r.randrange(1, 5)):
            self.helper(glob, trap)
        tops = []
        for _ in range(r.randrange(1, 4)):
            name = self.fresh("top")
            ctx = {"cont": list(glob), "ints": ["t"], "texts": [], "loop": False, "walked": [], "trap": trap,
                   "defer_ok": self.defers, "local_ok": True}
            body = self.block(ctx, 0, 1, r.randrange(3, 12))
            o.append(f"fn {name}(t: i64) -> i64 {{")
            o.append("    let mut r: i64 = t;")
            o.append("    let mut ku: u32 = ((t & 7) as u32);")
            o.append("    let mut kq: i64 = (t >> 1) & 7;")
            o += body
            o.append("    return r;")
            o.append("}")
            tops.append(name)
        o += ["@entry", "fn boot() -> i64 { return 1; }", "@on_tick", "fn tick() {", "    TK += 1;"]
        for i, t in enumerate(tops):
            o.append(f"    H{i % 4} = mix(H{i % 4}, {t}(TK));")
        o.append("}")
        return "\n".join(o) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, required=True)
    ap.add_argument("--count", type=int, required=True)
    ap.add_argument("--first", type=int, default=0)
    ap.add_argument("--out", required=True)
    ap.add_argument("--no-defer", action="store_true")
    a = ap.parse_args()
    with open(a.out, "w") as f:
        for i in range(a.first, a.first + a.count):
            g = Gen(random.Random(a.seed * 1000003 + i), not a.no_defer)
            f.write(f"//@@ sc{a.seed}_{i}\n")
            f.write(g.program())


if __name__ == "__main__":
    main()
