#!/usr/bin/env python3
"""gen_broken.py - deterministic generator of broken container programs for broken_run.

    gen_broken.py --seed S --count N [--first I] --out FILE

Writes N programs ("//@@ NAME" before each) for seed S. The same seed and index always
produce the same program. Each program declares a mix of local/global lists, maps,
fixed arrays, slices, structs, scalars, and strings, then nests `has`, `get`, indexing,
slicing, `len`, `pop`, mutating container calls, and wrong/missing names in expressions
and statements.

Used by ctest `hostile_broken` (`broken_run`) to verify that broken container programs
are rejected cleanly (or accepted if well-typed) without crashing or leaking internal
hidden-global names (`__tc$L...`) in diagnostics.
"""
import argparse
import random
import sys

WRONG_NAMES = [
    "nope",
    "ghost",
    "missing_map",
    "missing_list",
    "missing_key",
    "undef_var",
    "not_here",
    "bad_name",
]

WRONG_FNS = [
    "undef_fn",
    "no_such_call",
    "missing_helper",
    "bogus_op",
]

WRONG_FIELDS = [
    "nope",
    "bad_f",
    "missing",
    "lenx",
    "items_bad",
]

TEXTS = ['"a"', '"bb"', '"ROPE"', '""', '"key"', '"missing"']

DECLS = [
    ("li", "i64[..]", " = [1, 2, 3]"),
    ("lb", "u8[..]", " = [1, 2]"),
    ("ls", "P[..]", ""),
    ("bi", "i64[..4]", " = [1, 2]"),
    ("mi", "map[i64]i64", ""),
    ("mu", "map[u32]string", ""),
    ("ti", "map[string]i64", ""),
    ("ts", "map[string]string", ""),
    ("mp", "map[i64]P", ""),
    ("ma", "map[u32]i64[3]", ""),
    ("ai", "i64[3]", " = [4, 5, 6]"),
    ("bx", "Box", ""),
]

SCALARS = ["k", "n", "u", "s", "flag", "f", "p"]
SHADOW_WORDS = ["len", "has", "get", "pop", "push", "remove", "clear", "cap"]


class Gen:
    def __init__(self, rng, scenario):
        self.r = rng
        self.scenario = scenario
        self.id_n = 0

    def fresh(self, p="v"):
        self.id_n += 1
        return f"{p}{self.id_n}"

    def atom(self, names, allow_wrong=True):
        r = self.r
        k = r.randrange(12)
        if k < 2:
            return str(r.choice([0, 1, 2, -1, 7, 99]))
        if k == 2:
            return r.choice(TEXTS)
        if k == 3:
            return r.choice(["true", "false"])
        if k < 7 and names:
            return r.choice(names)
        if k < 10 and allow_wrong:
            return r.choice(WRONG_NAMES)
        if k == 10 and names:
            return r.choice(names) + "." + r.choice(["a", "b", "xs", "m", "len"] + WRONG_FIELDS)
        return r.choice(names + WRONG_NAMES)

    def expr(self, names, depth):
        r = self.r
        if depth <= 0:
            return self.atom(names)
        k = r.randrange(28)
        e = lambda: self.expr(names, depth - 1)
        def dot_lhs():
            s = e()
            return f"({s})" if s and (s[0].isdigit() or s[0] == "-") else s
        if k < 3:
            return self.atom(names)
        if k == 3:
            return f"has({e()}, {e()})"
        if k == 4:
            return f"has({e()})"
        if k == 5:
            return f"has({e()}, {e()}, {e()})"
        if k == 6:
            return f"{dot_lhs()}.has({e()})"
        if k == 7:
            return f"get({e()}, {e()}, {e()})"
        if k == 8:
            return f"get({e()}, {e()})"
        if k == 9:
            return f"get({e()})"
        if k == 10:
            return f"get({e()}, {e()}, {e()}, {e()})"
        if k == 11:
            return f"{dot_lhs()}.get({e()}, {e()})"
        if k == 12:
            return f"{e()}[{e()}]"
        if k == 13:
            return f"{e()}[{e()}][{e()}]"
        if k == 14:
            return f"{e()}[{e()}..{e()}]"
        if k == 15:
            return f"{e()}[{e()}].{r.choice(['a', 'b', 'xs', 'm', 'len'] + WRONG_FIELDS)}"
        if k == 16:
            return f"len({e()})"
        if k == 17:
            return r.choice(["len()", f"len({e()}, {e()})", f"{dot_lhs()}.len", f"{dot_lhs()}.len()"])
        if k == 18:
            return f"pop({e()})"
        if k == 19:
            return r.choice(["pop()", f"pop({e()}, {e()})", f"{dot_lhs()}.pop()"])
        if k == 20:
            return f"swap_remove({e()}, {e()})"
        if k == 21:
            return f"cap({e()})"
        if k == 22:
            return f"{r.choice(['keys', 'values'])}({e()})"
        if k == 23:
            fn = r.choice(WRONG_FNS)
            return f"{fn}({e()}, {e()})" if r.randrange(2) else f"{fn}({e()})"
        if k == 24:
            op = r.choice(["+", "-", "*", "==", "!=", "<", "&&", "||"])
            return f"({e()} {op} {e()})"
        if k == 25:
            return f"({e()} ? {e()} : {e()})"
        if k == 26:
            return f"{r.choice(['-', '!', '~'])}{e()}"
        return f"({e()}).{r.choice(WRONG_FIELDS + ['len'])}"

    def call_stmt(self, names, depth):
        r = self.r
        e = lambda d=depth: self.expr(names, d)
        kind = r.randrange(12)
        if kind == 0:
            return f"push({e()}, {e()});"
        if kind == 1:
            return f"push({e()});"
        if kind == 2:
            return f"insert({e()}, {e()}, {e()});"
        if kind == 3:
            return f"remove({e()}, {e()});"
        if kind == 4:
            return f"remove_swap({e()}, {e()});"
        if kind == 5:
            return f"swap_remove({e()}, {e()});"
        if kind == 6:
            return f"clear({e()});"
        if kind == 7:
            return f"reserve({e()}, {e()});"
        if kind == 8:
            return f"pop({e()});"
        if kind == 9:
            return f"{e()}[{e()}] {r.choice(['=', '+=', '-='])} {e()};"
        if kind == 10:
            return f"{e()} = {e()};"
        return f"{e()};"

    def local_init_stmt(self, names, depth):
        r = self.r
        v = self.fresh("x")
        ty = r.choice([
            "i64[..]", "u8[..]", "i64[..4]", "P[..]",
            "map[i64]i64", "map[u32]string", "map[string]i64",
            "map[string]string", "map[i64]P", "map[u32]i64[3]",
            "i64[3]", "i64[]", "i64", "string", "bool",
        ])
        e = self.expr(names, depth)
        init_kind = r.randrange(6)
        if init_kind == 0:
            rhs = f" = [{e}, {self.expr(names, max(0, depth - 1))}]"
        elif init_kind == 1:
            rhs = f" = [{e}; {r.choice([0, 3, -1, 'nope'])}]"
        elif init_kind == 2:
            rhs = ""
        elif init_kind == 3:
            rhs = " = []"
        else:
            rhs = f" = {e}"
        mut = "mut " if r.randrange(2) else ""
        return f"let {mut}{v}: {ty}{rhs};", v

    def bad_syntax_stmt(self, names):
        r = self.r
        e = lambda: self.expr(names, 2)
        forms = [
            f"let {self.fresh('b')} = has({e()}, );",
            f"let {self.fresh('b')} = get({e()}, {e()}, ;",
            f"let {self.fresh('b')} = {e()}[{e()};",
            f"let {self.fresh('b')} = {e()}[..;",
            f"let {self.fresh('b')} = len({e()}, );",
            f"let {self.fresh('b')} = pop({e()}, ;",
            f"let {self.fresh('b')} = {e()}[] + pop();",
            f"if (has({e()}, {e()}) {{ pop({e()}); }}",
            f"for (q in get({e()}, {e()}) {{ len(q); }}",
            f"let {self.fresh('b')}: map[i64] = [];",
            f"let {self.fresh('b')}: i64[..{r.choice(['nope', '-1', ''])}] = [];",
            f"{e()}[{e()}] = ;",
        ]
        return r.choice(forms)

    def stmt(self, names, depth, ind=1):
        r = self.r
        pad = "    " * ind
        if self.scenario == "bad_syntax" and r.randrange(3) == 0:
            return [pad + self.bad_syntax_stmt(names)]
        if self.scenario == "local_init" and r.randrange(2) == 0:
            s, _ = self.local_init_stmt(names, depth)
            return [pad + s]
        k = r.randrange(12)
        if k < 4:
            return [pad + self.call_stmt(names, depth)]
        if k < 6:
            s, v = self.local_init_stmt(names, depth)
            names.append(v)
            return [pad + s]
        if k == 6:
            cond = self.expr(names, max(1, depth - 1))
            b1 = pad + "    " + self.call_stmt(names, max(1, depth - 1))
            b2 = pad + "    " + self.call_stmt(names, max(1, depth - 1))
            return [f"{pad}if ({cond}) {{", b1, f"{pad}}} else {{", b2, f"{pad}}}"]
        if k == 7:
            it = self.fresh("it")
            src = self.expr(names, max(1, depth - 1))
            inner = pad + "    " + self.call_stmt(names + [it], max(1, depth - 1))
            return [f"{pad}for ({it} in {src}) {{", inner, f"{pad}}}"]
        if k == 8:
            it = self.fresh("it")
            src = self.expr(names, max(1, depth - 1))
            inner = pad + "    " + self.call_stmt(names + [it], max(1, depth - 1))
            return [f"{pad}for ({it} in {src}) {{", inner, f"{pad}}}"]
        if k == 9:
            return [f"{pad}defer {self.call_stmt(names, max(1, depth - 1))}"]
        if k == 10:
            cond = self.expr(names, max(1, depth - 1))
            inner = pad + "    " + self.call_stmt(names, max(1, depth - 1))
            return [f"{pad}while ({cond}) {{", inner, f"{pad}    break;", f"{pad}}}"]
        return [f"{pad}return {self.expr(names, depth)};"]

    def build(self):
        r = self.r
        lines = [
            f"// scenario: {self.scenario}",
            "struct P { a: i32; b: i64; }",
            "struct Box { xs: i64[..]; m: map[i64]i64; }",
        ]
        # Global containers (1 to 3)
        g_picks = r.sample(DECLS, r.randrange(1, 4))
        global_names = []
        for name, ty, _ in g_picks:
            gn = "g_" + name
            if ty.startswith("i64[") and ".." not in ty:
                lines.append(f"global {gn}: {ty} = [1, 2, 3];")
            else:
                lines.append(f"global {gn}: {ty};")
            global_names.append(gn)

        # Optional helper function with container params or shadowed name
        if self.scenario == "shadow_names":
            w = r.choice(SHADOW_WORDS)
            lines.append(f"fn {w}(a: i64) -> i64 {{ return a + 1; }}")
        elif r.randrange(2):
            lines.append("fn helper(xs: i64[..], m: map[i64]i64, k: i64) -> i64 {")
            hnames = list(global_names) + ["xs", "m", "k"]
            for _ in range(r.randrange(1, 3)):
                lines.extend(self.stmt(hnames, r.randrange(1, 4), 1))
            lines.append("    return 0;")
            lines.append("}")

        lines.append("fn main(k: i64, n: i64, u: u32, s: string, flag: bool, f: f64, p: P) -> i64 {")
        names = list(global_names) + list(SCALARS)

        # Local containers (exercises hidden __tc$L globals)
        l_picks = r.sample(DECLS, r.randrange(2, 5))
        for name, ty, init in l_picks:
            lines.append(f"    let mut {name}: {ty}{init};")
            names.append(name)

        if self.scenario == "shadow_names":
            sw = r.choice(SHADOW_WORDS)
            lines.append(f"    let {sw}: i64 = {self.expr(names, 2)};")
            names.append(sw)

        if self.scenario == "struct_nested":
            names.extend(["bx.xs", "bx.m", "g_bx.xs", "g_bx.m"])

        depth = 4 if self.scenario == "nest_expr" else r.randrange(2, 5)
        for _ in range(r.randrange(3, 7)):
            lines.extend(self.stmt(names, depth, 1))

        lines.append(f"    return {self.expr(names, min(depth, 3))};")
        lines.append("}")
        return "\n".join(lines) + "\n"


SCENARIOS = [
    "nest_expr",
    "local_init",
    "mutate_wrong",
    "shadow_names",
    "bad_syntax",
    "struct_nested",
]


def gen_one(seed, idx):
    rng = random.Random((seed << 32) ^ (idx * 2654435761))
    scenario = SCENARIOS[idx % len(SCENARIOS)]
    name = f"broken_{idx:04d}_{scenario}"
    src = Gen(rng, scenario).build()
    return name, src


def main():
    ap = argparse.ArgumentParser(description="Generate broken container programs.")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--count", type=int, default=400)
    ap.add_argument("--first", type=int, default=0)
    ap.add_argument("--out", default="-")
    args = ap.parse_args()

    out = sys.stdout if args.out == "-" else open(args.out, "w", encoding="ascii")
    try:
        for i in range(args.first, args.first + args.count):
            name, src = gen_one(args.seed, i)
            out.write(f"//@@ {name}\n")
            out.write(src)
    finally:
        if out is not sys.stdout:
            out.close()


if __name__ == "__main__":
    main()
