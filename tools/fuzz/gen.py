#!/usr/bin/env python3
"""Random valid Ember programs for the differential fuzzer (tools/fuzz/README.md).

    gen.py --seed S [--size N] [--feature a,b,...]      prints one program
    gen.py --seed S --count N --out DIR                 writes DIR/fz_<seed>_<i>.ember

The same seed (and size and feature set) gives the same program, byte for byte.
Programs are type-correct by construction: every expression is built for a wanted
type. Every program has `fn main() -> i64`, which folds what the program computed
into one checksum, so a wrong value anywhere changes the result. A program may
trap (divide by zero, bounds, MIN / -1 ...) on purpose; the trap is part of what
the back ends must agree on.

Features (all on by default): ints floats structs arrays slices enums match lambdas
loops calls ns globals subslice natives
Only when asked for (so that the program of a seed stays what it was): charge, and
  floatbits  folds the exact bits of every float with f64_bits and f32_bits into the result, and makes NaN in many ways
  texts    `<` `<=` `>` `>=` `==` `!=` between two texts (literals, parts of a global buffer, variables, results)
  defer    `defer` in any block, also in a recursion and in blocks that call functions
  blists   bounded lists `T[..N]` of every number type (push, pop, remove, resize, clear, elements) and `let x: T;` without a start
A name with a plus in front is added to the default set (`--feature +floatbits`).
Apart from these, each alone: "hot" makes programs in the shape of a game's inner loops (gen_hot.py), "far" programs with large structs, whose
fields lie on both sides of every limit of an address form (gen_far.py).
"""
import argparse
import os
import random
import sys

ALL_FEATURES = ["ints", "floats", "structs", "arrays", "slices", "enums", "match",
                "lambdas", "loops", "calls", "ns", "globals", "subslice", "natives", "charge", "floatbits", "texts", "defer", "blists"]
ON_REQUEST = ("charge", "floatbits", "texts", "defer", "blists")
DEFAULT_FEATURES = [x for x in ALL_FEATURES if x not in ON_REQUEST]

INT_T = {"i8": (8, True), "i16": (16, True), "i32": (32, True), "i64": (64, True),
         "u8": (8, False), "u16": (16, False), "u32": (32, False), "u64": (64, False)}
FLT_T = ["f32", "f64"]


def bounds(t):
    bits, sg = INT_T[t]
    return (-(1 << (bits - 1)), (1 << (bits - 1)) - 1) if sg else (0, (1 << bits) - 1)


class Gen:
    def __init__(self, seed, size=3, features=None):
        self.r = random.Random(seed)
        self.size = size
        extra = [x[1:] for x in features or [] if x.startswith("+")]       # "+name": the default set and this one
        features = [x for x in features or [] if not x.startswith("+")] or None
        self.f = set(features or DEFAULT_FEATURES) | set(extra)
        if features is None and self.r.random() > 0.2:
            # most programs avoid lambdas: the WebAssembly emitter refuses them, so those programs
            # would be compared on the native back ends only
            self.f.discard("lambdas")
        if features is None and self.r.random() > 0.5:
            # the tree-walker's runner has no math natives: those programs are not run on it
            self.f.discard("natives")
        self.itypes = list(INT_T) if "ints" in self.f else ["i64", "i32"]
        self.ftypes = FLT_T if "floats" in self.f else []
        self.scalars = ["bool"] + self.itypes + self.ftypes
        self.structs = []     # (name, [(field, type)])
        self.enums = []       # (name, [(variant, value)])
        self.funcs = []       # dicts: qname, params [(n,t)], ret
        self.globals = []     # (qname, type, mut)
        self.consts = []      # (qname, type, text)
        self.nspaces = []     # namespace names
        self.uid = 0
        self.lines = []
        self.ind = 0
        self.cur_ns = None
        self.pending = []

    # ---- small helpers
    def has(self, x):
        return x in self.f

    def chance(self, p):
        return self.r.random() < p

    def pick(self, xs):
        return xs[self.r.randrange(len(xs))]

    def fresh(self, base="v"):
        self.uid += 1
        return f"{base}{self.uid}"

    def emit(self, s):
        if self.pending:
            for p in self.pending:
                self.lines.append("    " * self.ind + p)
            self.pending = []
        self.lines.append("    " * self.ind + s)

    # ---- literals
    def lit(self, t):
        r = self.r
        if t == "bool":
            return self.pick(["true", "false"])
        if t in INT_T:
            lo, hi = bounds(t)
            k = r.random()
            if k < 0.35:
                v = self.pick([0, 1, 2, 3, 7, 10, 100])
            elif k < 0.55:
                v = self.pick([lo, hi, lo + 1, hi - 1, -1 if lo < 0 else hi, 0])
            elif k < 0.7:
                v = r.randint(lo, hi)
            else:
                v = r.randint(max(lo, -300), min(hi, 300))
            v = max(lo, min(hi, v))
            if t == "i64":
                return f"({v})" if v < 0 else str(v)
            return f"({v} as {t})"
        if t in FLT_T and self.has("floatbits") and self.chance(0.12):
            # a NaN the compiler can fold, so also where a global starts: each way of making one may give other bits
            z, big = ("0.0", "1e300") if t == "f64" else ("0.0f", "1e30f")
            return self.pick([f"({z} / {z})", f"(-({z} / {z}))", f"(({big} * {big}) - ({big} * {big}))", f"(({big} * {big}) * {z})"])
        if t == "f64":
            return self.pick(["0.0", "1.0", "0.5", "-0.5", "2.25", "1e10", "-1e10", "3.14159", "1e300", "-1e300", "1e-300",
                              f"{r.uniform(-100, 100):.3f}", f"{r.uniform(-5, 5):.6f}", "255.9", "-128.9", "65536.5", "(0.0 / 0.0)", "(1e300 * 1e300)", "(-1e300 * 1e300)"]) \
                .replace("-", "-", 1)
        if t == "f32":
            return self.pick(["0.0f", "1.0f", "0.5f", "-0.5f", "2.25f", "1e10f", "-1e10f", "3.5f", "1e30f", "1e-30f",
                              f"{r.uniform(-100, 100):.3f}f", f"{r.uniform(-5, 5):.4f}f", "(0.0f / 0.0f)", "(1e30f * 1e30f)", "(-1e30f * 1e30f)"])
        raise ValueError(t)

    # ---- environments: list of dicts name -> (type, mutable)
    def vars_of(self, env, t):
        out = []
        for scope in env:
            for n, (ty, mu) in scope.items():
                if ty == t:
                    out.append(n)
        for (q, ty, mu) in self.globals:
            if ty == t and self.visible(q):
                out.append(q)
        return out

    def visible(self, q):
        return True

    # ---- expressions
    def expr(self, t, env, d):
        r = self.r
        if t in self.structs_by_name():
            return self.struct_expr(t, env, d)
        if d <= 0 or self.chance(0.12):
            return self.leaf(t, env)
        k = r.random()
        if t == "bool":
            if self.has("texts") and self.chance(0.3):
                op = self.pick(['<', '<=', '>', '>=', '==', '!='])
                return f"({self.text_pair(env, d - 1, ' ' + op + ' ')})"
            if k < 0.5:
                ct = self.pick(self.itypes + self.ftypes + ["bool"])
                op = self.pick(["==", "!=", "<", "<=", ">", ">="] if ct != "bool" else ["==", "!="])
                return f"({self.expr(ct, env, d - 1)} {op} {self.expr(ct, env, d - 1)})"
            if k < 0.7:
                return f"({self.expr('bool', env, d - 1)} {self.pick(['&&', '||'])} {self.expr('bool', env, d - 1)})"
            if k < 0.78:
                return f"(!{self.expr('bool', env, d - 1)})"
            if k < 0.88:
                it = self.pick(self.itypes)
                return f"({self.expr(it, env, d - 1)} != {self.lit(it)})"
            return self.tern(t, env, d)
        if t in INT_T:
            if k < 0.34:
                return f"({self.expr(t, env, d - 1)} {self.pick(['+', '-', '*'])} {self.expr(t, env, d - 1)})"
            if k < 0.44:
                return f"({self.expr(t, env, d - 1)} {self.pick(['&', '|', '^'])} {self.expr(t, env, d - 1)})"
            if k < 0.52:
                return self.divmod(t, env, d)
            if k < 0.6:
                st = self.pick([x for x in self.itypes if not INT_T[x][1]] or ["u8"])
                amt = self.expr(st, env, d - 1) if self.chance(0.4) else f"({r.randint(0, 70)} as {st})"
                return f"(({self.expr(t, env, d - 1)} as {t}) {self.pick(['<<', '>>'])} {amt})"
            if k < 0.66:
                return f"({self.pick(['-', '~'])}({self.expr(t, env, d - 1)}))"
            if k < 0.82:
                src = self.pick(self.itypes + self.ftypes)
                return f"({self.expr(src, env, d - 1)} as {t})"
            if k < 0.88:
                return self.tern(t, env, d)
            if k < 0.94 and self.has("arrays"):
                return self.index_read(t, env, d)
            if t in ("i64", "u64") and self.has("floatbits") and self.chance(0.5):
                e = f"{self.pick(['f64_bits', 'f32_bits'])}"
                e = f"{e}({self.expr(e[:3], env, d - 1)})"
                return e if t == "u64" else f"({e} as i64)"
            if t == "i64" and (self.has("natives") or self.has("charge")) and self.chance(0.4):
                return self.native(t, env, d)
            return self.call_or_leaf(t, env, d)
        if t in FLT_T:
            if k < 0.45:
                return f"({self.expr(t, env, d - 1)} {self.pick(['+', '-', '*', '/'])} {self.expr(t, env, d - 1)})"
            if k < 0.52:
                return f"(-({self.expr(t, env, d - 1)}))"
            if k < 0.78:
                src = self.pick(self.itypes + FLT_T)
                return f"({self.expr(src, env, d - 1)} as {t})"
            if k < 0.86:
                return self.tern(t, env, d)
            if k < 0.93 and self.has("arrays"):
                return self.index_read(t, env, d)
            if self.has("floatbits") and self.chance(0.5):
                # NaN made while the program runs, and bits of any kind (quiet and signalling NaN with a payload, subnormals)
                v = {"f64": ["0xfff8000000000000", "0x7ff8000000001234", "0xfff0000000000001", "0x7ff0000000000000", "1", "0x8000000000000000"],
                     "f32": ["0xffc00000", "0x7fc01234", "0xff800001", "0x7f800000", "1", "0x80000000"]}[t]
                if self.chance(0.6):
                    return f"{t}_from_bits(({self.pick(v)} as u64))"
                return f"{t}_from_bits({self.expr('u64', env, d - 1)})"
            if self.has("natives") and self.chance(0.5):
                return self.native(t, env, d)
            return self.call_or_leaf(t, env, d)
        return self.leaf(t, env)

    TEXTS = ["", "a", "b", "ab", "abc", "abd", "B", "zz", "a longer text that runs on over more than one unit of work, a",
             "a longer text that runs on over more than one unit of work, b", "a longer text that runs on"]

    def text_pair(self, env, d, sep):
        """Two texts to compare. One of them is never a mere literal: two literals alone are `string` handles where the host has those."""
        a, b = self.text(env, d, False), self.text(env, d)
        return f"{a}{sep}{b}" if self.chance(0.5) else f"{b}{sep}{a}"

    def text(self, env, d, lit=True):
        """A u8[]: a literal, a part of the buffer txb (its bytes are any, also above 127), a variable, a conditional, a result."""
        k = self.r.random()
        vs = [n for scope in env for n, (ty, mu) in scope.items() if ty == "text"]
        if vs and k < 0.3:
            return self.pick(vs)
        if k < 0.55:
            lo = self.r.randint(0, 12)
            return f"txb[{lo}..{self.r.randint(lo, 12)}]"
        if d > 0 and k < 0.65:
            return f"({self.expr('bool', env, d - 1)} ? {self.text(env, d - 1, lit)} : {self.text(env, d - 1, lit)})"
        if d > 0 and k < 0.75:
            return f"tx_pick({self.expr('i64', env, d - 1)})"
        return '"' + self.pick(self.TEXTS) + '"' if lit else f"txb[{self.r.randint(0, 12)}..]"

    def native(self, t, env, d):
        """A call of a math native whose answer is the same on every back end (no libm transcendentals)."""
        a = lambda ty: self.expr(ty, env, d - 1)
        if t == "f64":
            k = self.pick(["min_f64", "max_f64", "abs_f64", "floor_f64", "ceil_f64", "round_f64", "trunc_f64", "sqrt_f64", "clamp_f64"])
            n = 3 if k == "clamp_f64" else 2 if k.startswith(("min", "max")) else 1
            return f"{k}({', '.join(a('f64') for _ in range(n))})"
        if t == "f32":
            k = self.pick(["min_f32", "max_f32", "clamp_f32"])
            return f"{k}({', '.join(a('f32') for _ in range(3 if k.startswith('clamp') else 2))})"
        if t == "i64":
            if self.has("charge") and self.chance(0.35):
                return f"t_charge({self.pick(['0', '1', '7', '64', '1000000'])})"
            k = self.pick(["min_i64", "max_i64", "abs_i64", "clamp_i64", "sign_i64"])
            n = 3 if k == "clamp_i64" else 2 if k.startswith(("min", "max")) else 1
            return f"{k}({', '.join(a('i64') for _ in range(n))})"
        return self.leaf(t, env)

    def canon(self, t, e):
        """A float stored where the globals hash can see it (a global, an array, a slice) is never a NaN: the sign bit of a NaN is
        not defined by WebAssembly, and V8 and the x86 JIT may differ in it without any program being able to tell."""
        if t == "f64":
            return f"cn64({e})"
        if t == "f32":
            return f"cn32({e})"
        return e

    def structs_by_name(self):
        return {n: fs for n, fs in self.structs}

    def tern(self, t, env, d):
        return f"({self.expr('bool', env, d - 1)} ? {self.expr(t, env, d - 1)} : {self.expr(t, env, d - 1)})"

    def divmod(self, t, env, d):
        a = self.expr(t, env, d - 1)
        b = self.expr(t, env, d - 1)
        op = self.pick(["/", "%"])
        if self.chance(0.97):
            if INT_T[t][1]:
                b = f"({b} | {self.lit(t) if self.chance(0.0) else '1' if t == 'i64' else '(1 as ' + t + ')'})"
            else:
                b = f"({b} | {'(1 as ' + t + ')'})"
        return f"({a} {op} {b})"

    def leaf(self, t, env):
        r = self.r
        cands = self.vars_of(env, t)
        k = r.random()
        if cands and k < 0.6:
            return self.pick(cands)
        if t in self.consts_types() and k < 0.7:
            return self.pick([c[0] for c in self.consts if c[1] == t])
        if self.structs and k < 0.8:
            fl = self.field_leafs(env, t)
            if fl:
                return self.pick(fl)
        if self.enums and t == "i64" and k < 0.9:
            e, vs = self.pick(self.enums)
            return f"({e}::{self.pick(vs)[0]} as i64)"
        return self.lit(t)

    def consts_types(self):
        return {c[1] for c in self.consts}

    def field_leafs(self, env, t):
        out = []
        sf = self.structs_by_name()
        for scope in env:
            for n, (ty, mu) in scope.items():
                if ty in sf:
                    for fn, ft in sf[ty]:
                        if ft == t:
                            out.append(f"{n}.{fn}")
        return out

    def index_read(self, t, env, d):
        arrs = self.arrays_of(env, t)
        if not arrs:
            return self.leaf(t, env)
        a, n = self.pick(arrs)
        return f"{a}[{self.index_expr(n, env, d - 1)}]"

    def arrays_of(self, env, t):
        out = []
        for scope in env:
            for nme, (ty, mu) in scope.items():
                if isinstance(ty, tuple) and ty[1] == t:
                    out.append((nme, ty[2]))
        for (q, ty, mu) in self.globals:
            if isinstance(ty, tuple) and ty[1] == t:
                out.append((q, ty[2]))
        return out

    def index_expr(self, n, env, d):
        # n = known length or None (a slice). Mostly in range, sometimes not.
        r = self.r
        if n == 0:
            n = None      # an empty slice: every index traps
        k = r.random()
        if n is not None and k < 0.5:
            return str(r.randrange(n))
        if k < 0.9:
            u = self.pick([x for x in self.itypes if not INT_T[x][1]] or ["u8"])
            bound = n if n is not None else 4
            return f"({self.expr(u, env, d)} % ({bound} as {u}))"
        it = self.pick(self.itypes)
        e = self.expr(it, env, d)
        if self.is_const_text(e):
            return str(r.randrange(n if n else 1))
        return f"({e})"

    @staticmethod
    def is_const_text(e):
        import re
        e = re.sub(r"\bas\s+(?:[iu](?:8|16|32|64)|f32|f64|bool)\b", " ", e)
        e = re.sub(r"\b(?:true|false)\b", " ", e)
        return re.search(r"[A-Za-z_]", re.sub(r"0x[0-9a-fA-F]+|\d+[eE][+-]?\d+|\d+[fu]?", " ", e)) is None

    def struct_expr(self, t, env, d):
        vs = [n for scope in env for n, (ty, mu) in scope.items() if ty == t]
        if vs and self.chance(0.4):
            return self.pick(vs)
        fs = self.structs_by_name()[t]
        parts = []
        for fn, ft in fs:
            if isinstance(ft, tuple):
                tmp = self.fresh("ha")
                self.pending.append(f"let {tmp}: {ft[1]}[{ft[2]}] = [{', '.join(self.lit(ft[1]) for _ in range(ft[2]))}];")
                parts.append(f"{fn}: {tmp}")
            else:
                parts.append(f"{fn}: {self.expr(ft, env, d - 1)}")
        return f"{t} {{ " + ", ".join(parts) + " }"

    def call_or_leaf(self, t, env, d):
        if not self.has("calls"):
            return self.leaf(t, env)
        fs = [f for f in self.funcs if f["ret"] == t and self.callable(f)]
        if not fs:
            return self.leaf(t, env)
        f = self.pick(fs)
        return self.call_text(f, env, d - 1)

    def callable(self, f):
        return f["ns"] is None or f["ns"] == self.cur_ns or True

    def call_text(self, f, env, d):
        args = []
        for (pn, pt) in f["params"]:
            if isinstance(pt, tuple) and pt[0] == "slice":
                arrs = self.arrays_of(env, pt[1])
                sl = [(n, ln) for (n, ln) in arrs]
                if sl:
                    a, ln = self.pick(sl)
                    args.append(f"{a}[..]")
                else:
                    tmp = self.fresh("hs")
                    self.pending.append(f"let mut {tmp}: {pt[1]}[3] = [{', '.join(self.lit(pt[1]) for _ in range(3))}];")
                    args.append(f"{tmp}[..]")
            else:
                args.append(self.expr(pt, env, d))
        name = f["qname"] if f["ns"] != self.cur_ns else f["name"]
        return f"{name}({', '.join(args)})"

    # ---- fold a value into the checksum h
    def fold(self, t, e):
        if t == "bool":
            return f"h = h * 31 + (({e}) ? 1 : 0);"
        if t == "i64":
            return f"h = h * 31 + {e};"
        if t in INT_T:
            return f"h = h * 31 + ({e} as i64);"
        if t in FLT_T and self.has("floatbits"):
            return f"h = h * 31 + ({t}_bits({e}) as i64);"
        if t == "f64":
            return f"h = h * 31 + (({e}) * 16.0) as i64; if (!(({e}) == ({e}))) {{ h = h + 77; }}"
        if t == "f32":
            return f"h = h * 31 + (({e}) * 16.0f) as i64; if (!(({e}) == ({e}))) {{ h = h + 79; }}"
        raise ValueError(t)

    def fold_struct(self, e_name, t):
        out = []
        for fn, ft in self.structs_by_name()[t]:
            if ft in self.structs_by_name():
                out += self.fold_struct(f"{e_name}.{fn}", ft)
            elif isinstance(ft, tuple):
                for i in range(ft[2]):
                    out.append(self.fold(ft[1], f"{e_name}.{fn}[{i}]"))
            else:
                out.append(self.fold(ft, f"{e_name}.{fn}"))
        return out

    # ---- statements
    def block_stmts(self, env, n, d, ret_t=None, in_loop=0):
        for _ in range(n):
            self.stmt(env, d, ret_t, in_loop)

    def stmt(self, env, d, ret_t, in_loop):
        r = self.r
        weights = [("text", 12 if self.has("texts") else 0), ("defer", 9 if self.has("defer") else 0), ("blist", 12 if self.has("blists") else 0), ("let", 22), ("assign", 18), ("fold", 14), ("if", 9), ("arr", 8 if self.has("arrays") else 0),
                   ("loop", 9 if self.has("loops") and in_loop < 2 else 0),
                   ("match", 6 if self.has("match") else 0), ("lambda", 5 if self.has("lambdas") else 0),
                   ("slice", 5 if self.has("slices") else 0), ("struct", 6 if self.has("structs") else 0),
                   ("incr", 3), ("while", 3 if self.has("loops") and in_loop < 2 else 0)]
        tot = sum(w for _, w in weights)
        x = r.random() * tot
        for name, w in weights:
            if x < w:
                break
            x -= w
        getattr(self, "st_" + name)(env, d, ret_t, in_loop)

    def st_text(self, env, d, ret_t, in_loop):
        k = self.r.random()
        ms = [n for scope in env for n, (ty, mu) in scope.items() if ty == "text" and mu]
        if k < 0.25:
            n = self.fresh("t")
            self.emit(f"let mut {n}: u8[] = {self.text(env, 1)};")
            env[-1][n] = ("text", True)
        elif k < 0.45 and ms:
            self.emit(f"{self.pick(ms)} = {self.text(env, 2)};")
        elif k < 0.65:
            self.emit(f"txb[{self.r.randrange(12)}] = {self.pick(['97', '98', '0', '127', '128', '200', '255'])};")
        else:
            self.emit(f"h = h * 31 + tx_order({self.text_pair(env, 2, ', ')});")

    def st_defer(self, env, d, ret_t, in_loop):
        k = self.r.random()
        if k < 0.4:
            self.emit(f"defer dnote({self.expr('i64', env, 2)});")
        elif k < 0.75:
            self.emit(f"defer dlog = dlog * 7 + {self.expr('i64', env, 1)};")
        else:
            self.emit(f"defer h = h * 3 + {self.r.randint(0, 9)};")

    def st_blist(self, env, d, ret_t, in_loop):
        r = self.r
        if self.chance(0.12):      # no start: it is 0
            t = self.pick(self.scalars)
            n = self.fresh("z")
            self.emit(f"let mut {n}: {t};")
            env[-1][n] = (t, True)
            return
        n, t, cap = self.pick(self.blists)
        k = r.random()
        if k < 0.35:
            self.emit(f"if (len({n}) < {cap if self.chance(0.97) else cap + 1}) {{ push({n}, {self.canon(t, self.expr(t, env, 2))}); }}")
        elif k < 0.55:
            self.emit(f"resize({n}, {r.randint(0, cap) if self.chance(0.97) else cap + 1});")
        elif k < 0.62:
            self.emit(f"if (len({n}) > 1) {{ {self.pick(['remove', 'remove_swap'])}({n}, {r.randint(0, 1)}); }}")
        elif k < 0.68:
            x = self.fresh("x")
            self.emit(f"if (len({n}) > 0) {{ let {x} = pop({n}); {self.fold(t, x)} }}")
        elif k < 0.72:
            self.emit(f"clear({n});")
        elif k < 0.86:
            self.emit(f"if (len({n}) > 2) {{ {n}[{r.randint(0, 2)}] = {self.canon(t, self.expr(t, env, 2))}; }}")
        else:
            x = self.fresh("x")
            self.emit(f"for ({x} in {n}) {{ {self.fold(t, x)} }}")

    def st_let(self, env, d, ret_t, in_loop):
        t = self.pick(self.scalars)
        n = self.fresh()
        mu = self.chance(0.7)
        self.emit(f"let {'mut ' if mu else ''}{n}: {t} = {self.expr(t, env, 3)};")
        env[-1][n] = (t, mu)

    def muts(self, env, t):
        out = []
        for scope in env:
            for n, (ty, mu) in scope.items():
                if mu and ty == t:
                    out.append(n)
        for (q, ty, mu) in self.globals:
            if mu and ty == t:
                out.append(q)
        return out

    def st_assign(self, env, d, ret_t, in_loop):
        t = self.pick(self.scalars)
        ms = self.muts(env, t)
        if not ms:
            return self.st_let(env, d, ret_t, in_loop)
        n = self.pick(ms)
        is_global = "::" in n or any(q == n for q, _, _ in self.globals)
        if t in FLT_T and is_global:
            self.emit(f"{n} = {self.canon(t, self.expr(t, env, 3))};")
            return
        if t in INT_T and self.chance(0.4):
            op = self.pick(["+=", "-=", "*="] + (["/=", "%="] if self.chance(0.3) else []))
            rhs = self.expr(t, env, 2)
            if op in ("/=", "%="):
                rhs = f"({rhs} | {'1' if t == 'i64' else '(1 as ' + t + ')'})" if self.chance(0.97) else rhs
            self.emit(f"{n} {op} {rhs};")
        elif t in FLT_T and self.chance(0.3):
            self.emit(f"{n} {self.pick(['+=', '-=', '*='])} {self.expr(t, env, 2)};")
        else:
            self.emit(f"{n} = {self.expr(t, env, 3)};")

    def st_incr(self, env, d, ret_t, in_loop):
        t = self.pick(self.itypes)
        ms = self.muts(env, t)
        if ms:
            n = self.pick(ms)
            self.emit(self.pick([f"{n}++;", f"{n}--;", f"++{n};", f"--{n};"]))

    def st_fold(self, env, d, ret_t, in_loop):
        sf = self.structs_by_name()
        svars = [n for scope in env for n, (ty, mu) in scope.items() if ty in sf]
        if svars and self.chance(0.3):
            n = self.pick(svars)
            ty = [ty for scope in env for nn, (ty, mu) in scope.items() if nn == n][0]
            for s in self.fold_struct(n, ty):
                self.emit(s)
            return
        t = self.pick(self.scalars)
        self.emit(self.fold(t, self.expr(t, env, 3)))

    def st_if(self, env, d, ret_t, in_loop):
        self.emit(f"if ({self.expr('bool', env, 3)}) {{")
        self.ind += 1
        env.append({})
        self.block_stmts(env, self.r.randint(1, 3), d - 1, ret_t, in_loop)
        env.pop()
        self.ind -= 1
        if self.chance(0.5):
            self.emit("} else {")
            self.ind += 1
            env.append({})
            self.block_stmts(env, self.r.randint(1, 2), d - 1, ret_t, in_loop)
            env.pop()
            self.ind -= 1
        self.emit("}")
        if ret_t == "i64" and self.chance(0.05):
            pass

    def st_loop(self, env, d, ret_t, in_loop):
        i = self.fresh("lp")
        it = self.pick(["i64", "i32", "u32", "u8", "i16", "u64"])
        if INT_T[it][0] <= 8 and self.chance(0.7):
            it = "i64"
        n = self.r.randint(1, 9)
        if it in ("u8", "i8"):
            n = min(n, 9)
        step = self.pick(["+= 1", "+= 1", "+= 2", "+= 3"])
        lit = lambda v: (str(v) if it == "i64" else f"({v} as {it})")
        self.emit(f"for (let mut {i}: {it} = {lit(0)}; {i} < {lit(n)}; {i} {step.replace('1', '1') if it == 'i64' else step}) {{" if it == "i64"
                  else f"for (let mut {i}: {it} = {lit(0)}; {i} < {lit(n)}; {i} += {lit(1)}) {{")
        self.ind += 1
        env.append({i: (it, False)})
        self.block_stmts(env, self.r.randint(1, 4), d - 1, ret_t, in_loop + 1)
        if self.chance(0.12):
            self.emit(f"if ({self.expr('bool', env, 2)}) {{ {self.pick(['break;', 'continue;'])} }}")
        env.pop()
        self.ind -= 1
        self.emit("}")

    def st_while(self, env, d, ret_t, in_loop):
        c = self.fresh("w")
        n = self.r.randint(1, 8)
        self.emit(f"let mut {c}: i64 = 0;")
        env[-1][c] = ("i64", False)  # not assignable by random statements
        self.emit(f"while ({c} < {n}) {{")
        self.ind += 1
        env.append({})
        self.emit(f"{c} += 1;")
        self.block_stmts(env, self.r.randint(1, 3), d - 1, ret_t, in_loop + 1)
        env.pop()
        self.ind -= 1
        self.emit("}")

    def st_arr(self, env, d, ret_t, in_loop):
        t = self.pick(self.scalars)
        arrs = [a for a in self.arrays_of(env, t) if self.is_mut_arr(env, a[0])]
        if not arrs:
            return self.declare_array(env)
        a, n = self.pick(arrs)
        if n is None:
            n = 4
        if t in INT_T and self.chance(0.3):
            self.emit(f"{a}[{self.index_expr(n, env, 1)}] {self.pick(['+=', '-=', '*=', '^=' if False else '+='])} {self.expr(t, env, 2)};")
            return
        if t in INT_T and self.chance(0.1):
            self.emit(self.pick([f"{a}[{self.index_expr(n, env, 1)}]++;", f"--{a}[{self.index_expr(n, env, 1)}];"]))
            return
        self.emit(f"{a}[{self.index_expr(n, env, 1)}] = {self.canon(t, self.expr(t, env, 2))};")

    def is_mut_arr(self, env, name):
        for scope in env:
            if name in scope:
                return scope[name][1]
        return any(q == name and mu for q, ty, mu in self.globals)

    def declare_array(self, env):
        t = self.pick(self.scalars)
        n = self.r.randint(1, 8)
        nm = self.fresh("a")
        if self.chance(0.3):
            self.emit(f"let mut {nm}: {t}[{n}] = [{self.expr(t, env, 1)}; {n}];")
        else:
            self.emit(f"let mut {nm}: {t}[{n}] = [{', '.join(self.expr(t, env, 1) for _ in range(n))}];")
        env[-1][nm] = (("arr", t, n), True)

    def st_slice(self, env, d, ret_t, in_loop):
        arrs = []
        for scope in env:
            for nme, (ty, mu) in scope.items():
                if isinstance(ty, tuple) and ty[0] == "arr" and mu:
                    arrs.append((nme, ty))
        if not arrs:
            return self.declare_array(env)
        a, ty = self.pick(arrs)
        n = ty[2]
        s = self.fresh("s")
        if self.has('subslice') and self.chance(0.5) and n >= 2:
            lo = self.r.randint(0, n - 1)
            hi = self.r.randint(lo, n)
            self.emit(f"let {s}: {ty[1]}[] = {a}[{lo}..{hi}];")
            ln = hi - lo
        else:
            self.emit(f"let {s}: {ty[1]}[] = {a}[..];")
            ln = n
        env[-1][s] = (("slice", ty[1], ln), True)
        k = self.r.random()
        if k < 0.4:
            x = self.fresh("x")
            self.emit(f"for ({x} in {s}) {{")
            self.ind += 1
            self.emit(self.fold(ty[1], x))
            self.ind -= 1
            self.emit("}")
        elif k < 0.8:
            self.emit(f"{s}[{self.index_expr(ln or None, env, 1)}] = {self.canon(ty[1], self.expr(ty[1], env, 2))};")
        else:
            self.emit(f"h = h * 31 + {s}.len;")

    def st_struct(self, env, d, ret_t, in_loop):
        if not self.structs:
            return
        sf = self.structs_by_name()
        svars = [(n, ty) for scope in env for n, (ty, mu) in scope.items() if isinstance(ty, str) and ty in sf]
        k = self.r.random()
        if not svars or k < 0.3:
            t = self.pick(list(sf))
            n = self.fresh("ps")
            self.emit(f"let mut {n}: {t} = {self.struct_expr(t, env, 3)};")
            env[-1][n] = (t, True)
            return
        n, ty = self.pick(svars)
        fn, ft = self.pick(sf[ty])
        if isinstance(ft, tuple):
            return
        if ft in sf:
            return
        if ft in INT_T and self.chance(0.35):
            self.emit(f"{n}.{fn} {self.pick(['+=', '-=', '*='])} {self.expr(ft, env, 2)};")
            return
        self.emit(f"{n}.{fn} = {self.expr(ft, env, 3)};")

    def st_match(self, env, d, ret_t, in_loop):
        k = self.r.random()
        if k < 0.4:
            it = self.pick(self.itypes)
            subj = self.expr(it, env, 2)
            if it != "i64":
                subj = f"({subj} as i64)"
            self.emit(f"match ({subj}) {{")
            self.ind += 1
            seen = set()
            for _ in range(self.r.randint(2, 4)):
                v = self.pick([0, 1, 2, 3, 5, 7, 100, 255])
                if v in seen:
                    continue
                seen.add(v)
                self.emit(f"{v} => {{ {self.fold('i64', str(self.r.randint(0, 99)))} }},")
            self.emit(f"_ => {{ h = h + 1; }}")
            self.ind -= 1
            self.emit("}")
        elif k < 0.6 and self.enums:
            e, vs = self.pick(self.enums)
            self.emit(f"match ({self.expr('i64', env, 2)} % 4) {{")
            self.ind += 1
            for vn, vv in vs[:3]:
                self.emit(f"{e}::{vn} => {{ h = h + {vv}; }},")
            self.emit("_ => { h = h * 3; }")
            self.ind -= 1
            self.emit("}")
        elif k < 0.75:
            self.emit(f"match ({self.expr('bool', env, 2)}) {{")
            self.ind += 1
            self.emit("true => { h = h + 11; },")
            self.emit("false => { h = h - 13; }")
            self.ind -= 1
            self.emit("}")
        else:
            sf = self.structs_by_name()
            svars = [(n, ty) for scope in env for n, (ty, mu) in scope.items() if isinstance(ty, str) and ty in sf]
            if not svars:
                return self.st_struct(env, d, ret_t, in_loop)
            n, ty = self.pick(svars)
            fl = [(fn, ft) for fn, ft in sf[ty] if ft in INT_T]
            if not fl:
                return
            fns = [fn for fn, ft in sf[ty]]
            pat = ", ".join(fns)
            fn0, ft0 = self.pick(fl)
            self.emit(f"match ({n}) {{")
            self.ind += 1
            self.emit(f"{ty} {{ {pat} }} if {fn0} > ({self.lit(ft0)}) => {{ h = h + ({fn0} as i64); }},")
            self.emit("_ => { h = h - 1; }")
            self.ind -= 1
            self.emit("}")

    def st_lambda(self, env, d, ret_t, in_loop):
        t = self.pick(["i64", "i32", "f64"] if self.ftypes else ["i64", "i32"])
        pt = self.pick(["i64", "i32", "u8"])
        f = self.fresh("lam")
        pn = self.fresh("q")
        body_env = [dict((n, (ty, False)) for scope in env for n, (ty, mu) in scope.items()
                         if not isinstance(ty, tuple) and ty in self.scalars), {pn: (pt, False)}]
        # lambdas capture immutable copies; globals stay visible
        self.emit(f"let {f} = fn({pn}: {pt}) -> {t} {{")
        self.ind += 1
        bl = self.fresh("b")
        self.emit(f"let mut {bl}: {t} = {self.expr(t, body_env, 3)};")
        body_env[-1][bl] = (t, True)
        if self.chance(0.4):
            self.emit(f"{bl} = {bl} + {self.expr(t, body_env, 2)};")
        self.emit(f"return {bl};")
        self.ind -= 1
        self.emit("};")
        for _ in range(self.r.randint(1, 2)):
            self.emit(self.fold(t, f"{f}({self.expr(pt, env, 2)})"))
        if t == "i64" and pt == "i64" and self.has("calls") and self.chance(0.5):
            self.emit(self.fold("i64", f"apply_fn({f}, {self.expr('i64', env, 2)})"))

    # ---- program structure
    def gen_type(self):
        return self.pick(self.scalars)

    def gen_struct(self):
        name = f"S{len(self.structs)}"
        fields = []
        for i in range(self.r.randint(1, 5)):
            k = self.r.random()
            if k < 0.12 and self.structs:
                fields.append((f"f{i}", self.pick([n for n, _ in self.structs])))
            elif k < 0.22 and self.has("arrays"):
                fields.append((f"f{i}", ("arr", self.pick(self.scalars), self.r.randint(1, 4))))
            else:
                fields.append((f"f{i}", self.gen_type()))
        return name, fields

    def tname(self, t):
        if isinstance(t, tuple):
            if t[0] == "arr":
                return f"{t[1]}[{t[2]}]"
            if t[0] == "slice":
                return f"{t[1]}[]"
        return t

    def gen_function(self, idx, ns):
        r = self.r
        name = f"f{idx}"
        ret = self.pick(["i64", "i64", "i64"] + self.scalars)
        if self.structs and self.chance(0.15):
            ret = self.pick([n for n, _ in self.structs])
        params = []
        for pi in range(r.randint(0, 3)):
            k = r.random()
            if k < 0.12 and self.structs:
                params.append((f"p{pi}", self.pick([n for n, _ in self.structs])))
            elif k < 0.2 and self.has("slices"):
                params.append((f"p{pi}", ("slice", self.pick(self.scalars), None)))
            else:
                params.append((f"p{pi}", self.gen_type()))
        q = f"{ns}::{name}" if ns else name
        self.cur_ns = ns
        env = [{pn: (pt, False) for pn, pt in params if not (isinstance(pt, tuple))}, {}]
        for pn, pt in params:
            if isinstance(pt, tuple):
                env[0][pn] = (("slice", pt[1], None), True)
        pl = ", ".join(f"{pn}: {self.tname(pt)}" for pn, pt in params)
        self.emit(f"fn {name}({pl}) -> {self.tname(ret)} {{")
        self.ind += 1
        self.emit(f"let mut h: i64 = {r.randint(1, 1000)};")
        env[-1]["h"] = ("i64", False)
        env[-1].pop("h")
        nst = r.randint(2, 4 + self.size * 2)
        self.block_stmts(env, nst, 2, ret)
        sf = self.structs_by_name()
        if ret in sf:
            body = self.struct_expr(ret, env, 2)
            self.emit(f"return {body};")
        elif ret == "i64":
            self.emit(f"return h + {self.expr('i64', env, 3)};")
        else:
            self.emit(f"return {self.expr(ret, env, 3)};")
        self.ind -= 1
        self.emit("}")
        self.funcs.append({"qname": q, "name": name, "ns": ns, "params": params, "ret": ret})
        self.cur_ns = None

    def program(self):
        r = self.r
        out_header = []
        if self.has("structs"):
            for _ in range(r.randint(1, 3)):
                nm, fs = self.gen_struct()
                self.structs.append((nm, fs))
        if self.has("enums") and self.chance(0.6):
            for ei in range(r.randint(1, 2)):
                vs = []
                v = 0
                used = set()
                for vi in range(r.randint(2, 5)):
                    if self.chance(0.3):
                        v = r.randint(-5, 200)
                    while v in used:
                        v += 1
                    used.add(v)
                    vs.append((f"V{vi}", v))
                    v += 1
                self.enums.append((f"E{ei}", vs))
        body = []
        for en, vs in self.enums:
            self.emit(f"enum {en} {{ " + ", ".join(f"{a} = {b}" for a, b in vs) + " }")
        # structs: array fields need a different tname
        for nm, fs in self.structs:
            self.emit(f"struct {nm} {{ " + " ".join(f"{fn}: {self.tname(ft)};" for fn, ft in fs) + " }")
        # constants and globals
        for i in range(r.randint(0, 3)):
            t = self.pick(self.itypes)
            lo, hi = bounds(t)
            v = r.randint(max(lo, -50), min(hi, 50))
            self.emit(f"const K{i}: {t} = {v};")
            self.consts.append((f"K{i}", t, v))
        if self.has("globals"):
            for i in range(r.randint(0, 4)):
                t = self.pick(self.scalars)
                if self.chance(0.35) and self.has("arrays"):
                    n = r.randint(1, 6)
                    self.emit(f"global g{i}: {t}[{n}] = [{', '.join(self.lit(t) for _ in range(n))}];")
                    self.globals.append((f"g{i}", ("arr", t, n), True))
                else:
                    self.emit(f"global g{i}: {t} = {self.lit(t)};")
                    self.globals.append((f"g{i}", t, True))
        if self.ftypes:
            if "f64" in self.ftypes:
                self.emit("fn cn64(x: f64) -> f64 { if (x == x) { return x; } return 0.0; }")
            if "f32" in self.ftypes:
                self.emit("fn cn32(x: f32) -> f32 { if (x == x) { return x; } return 0.0f; }")
        if self.has("texts"):
            self.emit(f"global txb: u8[12] = [{', '.join(self.pick(['97', '98', '99', '0', '200']) for _ in range(12))}];")
            self.emit("fn tx_order(a: u8[], b: u8[]) -> i64 {")
            self.emit("    return (a < b ? 1 : 0) + (a <= b ? 2 : 0) + (a > b ? 4 : 0) + (a >= b ? 8 : 0) + (a == b ? 16 : 0) + (a != b ? 32 : 0);")
            self.emit("}")
            self.emit('fn tx_pick(k: i64) -> u8[] { if (k < 0) { return txb[4..4]; } if (k > 50) { return txb[2..9]; } return txb[5..]; }')
        if self.has("defer"):
            self.emit("global dlog: i64 = 1;")
            self.emit("fn dnote(k: i64) -> i64 { dlog = dlog * 31 + k; return k; }")
        self.blists = []
        if self.has("blists"):
            for i in range(r.randint(1, 3)):
                t, cap = self.pick(self.scalars), r.randint(1, 9)
                self.emit(f"global bl{i}: {t}[..{cap}];")
                self.blists.append((f"bl{i}", t, cap))
        if self.has("lambdas"):
            self.emit("fn apply_fn(g: fn(i64) -> i64, v: i64) -> i64 { return g(v) + g(v + 1); }")
        # bounded recursion: r<k>(n) calls itself with n - 1 and, now and then, an earlier function
        self.rec_funcs = []
        for k in range(r.randint(0, 2) if self.has("calls") else 0):
            nm = f"rec{k}"
            self.emit(f"fn {nm}(n: i64, acc: {self.pick(['i64', 'i32', 'u8'])}) -> i64 {{")
            self.ind += 1
            at = self.lines[-1].split("acc: ")[1].split(")")[0]
            if self.has("defer") and self.chance(0.7):
                self.emit(f"defer dlog = dlog * 5 + n;")
            self.emit(f"if (n <= 0) {{ return {self.expr('i64', [{'acc': (at, False)}], 2)}; }}")
            self.emit(f"let nx: {at} = {self.expr(at, [{'acc': (at, False)}], 2)};")
            self.emit(f"return {nm}(n - 1, nx) * 3 + n + ({self.expr(at, [{'acc': (at, False)}], 1)} as i64);")
            self.ind -= 1
            self.emit("}")
            self.rec_funcs.append((nm, at))
        main_start = len(self.lines)
        nfun = r.randint(2, 3 + self.size)
        ns_names = []
        if self.has("ns") and self.chance(0.5):
            ns_names = [f"N{i}" for i in range(r.randint(1, 2))]
        idx = 0
        for i in range(nfun):
            self.gen_function(idx, None)
            idx += 1
        for ns in ns_names:
            self.emit(f"namespace {ns} {{")
            self.ind += 1
            self.emit(f"global ng: i64 = {r.randint(0, 9)};")
            self.globals.append((f"{ns}::ng", "i64", True))
            for _ in range(r.randint(1, 2)):
                self.gen_function(idx, ns)
                idx += 1
            self.ind -= 1
            self.emit("}")
        # main: call everything, fold results
        self.emit("fn main() -> i64 {")
        self.ind += 1
        self.emit("let mut h: i64 = 7;")
        env = [{}, {}]
        for t in self.structs_by_name():
            pass
        self.block_stmts(env, r.randint(2, 4 + self.size * 2), 2, "i64")
        sf = self.structs_by_name()
        for f in self.funcs:
            if self.chance(0.9):
                call = self.call_text(f, env, 2)
                if f["ret"] in sf:
                    v = self.fresh("r")
                    self.emit(f"let {v}: {f['ret']} = {call};")
                    for s in self.fold_struct(v, f["ret"]):
                        self.emit(s)
                else:
                    self.emit(self.fold(f["ret"], call))
        for nm, at in self.rec_funcs:
            self.emit(self.fold("i64", f"{nm}({self.pick([0, 1, 5, 12, 40])}, {self.expr(at, env, 1)})"))
            if self.has("defer") and self.chance(0.5):   # more defers in one run than may be open at once (256)
                self.emit(f"for (let mut rq: i64 = 0; rq < 9; rq += 1) {{ {self.fold('i64', f'{nm}(35, {self.lit(at)})')} }}")
        for (q, ty, mu) in self.globals:
            if isinstance(ty, tuple):
                for i in range(ty[2]):
                    self.emit(self.fold(ty[1], f"{q}[{i}]"))
            else:
                self.emit(self.fold(ty, q))
        if self.has("defer"):
            self.emit(self.fold("i64", "dlog"))
        for n, t, cap in self.blists:
            self.emit(f"for (x in {n}) {{ {self.fold(t, 'x')} }}")
            self.emit(self.fold("i64", f"len({n})"))
        self.emit("return h;")
        self.ind -= 1
        self.emit("}")
        head = ["// fuzz program, generated by tools/fuzz/gen.py"]
        return "\n".join(head + self.lines) + "\n"


def generate(seed, size=3, features=None):
    if features and "hot" in features:
        import gen_hot
        return gen_hot.generate(seed, size)
    if features and "far" in features:
        import gen_far
        return gen_far.generate(seed, size)
    return Gen(seed, size, features).program()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, required=True)
    ap.add_argument("--size", type=int, default=3)
    ap.add_argument("--feature", default="")
    ap.add_argument("--count", type=int, default=0)
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    feats = [x for x in a.feature.split(",") if x] or None
    if a.count:
        os.makedirs(a.out, exist_ok=True)
        for i in range(a.count):
            s = a.seed + i
            with open(os.path.join(a.out, f"fz_{s}.ember"), "w") as f:
                f.write(generate(s, a.size, feats))
    else:
        sys.stdout.write(generate(a.seed, a.size, feats))


if __name__ == "__main__":
    main()
