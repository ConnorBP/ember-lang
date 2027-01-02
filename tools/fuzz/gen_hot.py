#!/usr/bin/env python3
"""Programs in the shape of a game's inner loops, for the interpreter's decoded instructions (tools/fuzz/README.md, feature "hot").

    gen.py --seed S --feature hot        (this file is used through gen.py and fuzz.py)

The general generator makes every kind of program; this one makes what the decoder of src/thin_interp_bc.hpp puts together: elements of
global, local and list arrays with every kind of index (in range, one past the end, negative, so large that index times size wraps round to
an address inside), loops with steps and limits that lie in locals, globals and constants or change on the way, compares joined with && and
||, values that are read before and after something writes their place (a later argument, a call through a view of the array, a native on a
list), narrow locals, swaps, and early ways out of nested loops. Much of it is `i64`, as in the carts.
The same seed gives the same program.
"""
import random


class Hot:
    def __init__(self, seed, size=3):
        self.r = random.Random(seed * 7919 + 17)
        self.size = size
        self.n = 0
        self.out = []
        self.ind = 0
        self.depth = 0          # of loops
        self.garr = []          # (name, element type, length)
        self.gnum = []          # global i64
        self.gbool = []
        self.lists = []
        self.recs = []          # (name, length): arrays of struct R
        self.fns = []           # (name, kinds of the parameters)
        self.names = None       # locals of the function being written: (name, type, mutable); arrays as (name, (type, length), True)
        self.loop_vars = set()

    def ch(self, p):
        return self.r.random() < p

    def pick(self, xs):
        return xs[self.r.randrange(len(xs))]

    def new(self, base):
        self.n += 1
        return f"{base}{self.n}"

    def put(self, s):
        self.out.append("    " * self.ind + s)

    # ---- values
    def num(self):
        k = self.r.random()
        if k < 0.55:
            return str(self.r.randrange(0, 12))
        if k < 0.7:
            return f"(-{self.r.randrange(1, 9)})"
        if k < 0.9:
            return str(self.pick([16, 31, 63, 64, 100, 255, 256, 1000, 65535, 65536, 2147483647, 2147483648, 4294967296]))
        return self.pick(["9223372036854775807", "(-9223372036854775807)", "(-2147483648)", "1152921504606846976", "2305843009213693952"])

    def locals_of(self, t, mutable=False):
        return [n for (n, ty, mu) in self.names if ty == t and (mu or not mutable)]

    def val(self, d=2):
        """an i64"""
        k = self.r.random()
        ls = self.locals_of("i64")
        if d <= 0 or k < 0.3:
            k = self.r.random()
            if ls and k < 0.55:
                return self.pick(ls)
            if k < 0.75:
                return self.pick(self.gnum)
            return self.num()
        if k < 0.5:
            return f"({self.val(d - 1)} {self.pick(['+', '-', '*', '+', '-'])} {self.val(d - 1)})"
        if k < 0.56:
            return f"({self.val(d - 1)} * {self.val(d - 1)} + {self.val(d - 1)})"
        if k < 0.72:
            return self.elem(d - 1)[0]
        if k < 0.77:
            return f"({self.val(d - 1)} {self.pick(['/', '%'])} {self.pick(['2', '3', '7', '8', '16', '(-3)', '(' + self.val(d - 1) + ' | 1)'])})"
        if k < 0.82:
            op = self.pick(['&', '|', '^', '<<', '>>'])
            by = self.pick(['1', '3', '5', '15', '63']) if op in ("<<", ">>") and self.ch(0.7) else f"({self.val(d - 1)} + {self.pick(self.gnum)})"
            return f"({self.val(d - 1)} {op} {by})"
        if k < 0.88:
            return f"({self.cond(d - 1)} ? {self.val(d - 1)} : {self.val(d - 1)})"
        if k < 0.92:
            t = self.pick(["u8", "i8", "i16", "u16", "i32", "u32"])
            return f"(({self.val(d - 1)} as {t}) as i64)"
        if k < 0.95:
            return f"{self.pick(['min_i64', 'max_i64'])}({self.val(d - 1)}, {self.val(d - 1)})"
        return self.call(d - 1)

    def call(self, d):
        if not self.fns:
            return self.val(0)
        name, kinds = self.pick(self.fns)
        args = []
        for k in kinds:
            if k == "i64":
                # an argument that changes what another one has read
                ms = [n for n in self.locals_of("i64", True) if n not in self.loop_vars]
                x = self.r.random()
                if ms and x < 0.12:
                    v = self.pick(ms)
                    args.append(f"({v} = {self.val(d)})")
                elif x < 0.18:
                    args.append(f"({self.pick(self.gnum)} += {self.val(0)})")
                else:
                    args.append(self.val(d))
            else:
                args.append(self.view())
        return f"{name}({', '.join(args)})"

    def view(self):
        c = [n for (n, t, ln) in self.garr if t == "i64"] + [n for (n, t, mu) in self.names if isinstance(t, tuple) and t[0] == "i64"] + self.lists
        return f"{self.pick(c)}[..]"

    def index(self, ln, d):
        """mostly in range; now and then one past the end, negative, or an index whose product with the element size wraps round"""
        k = self.r.random()
        vs = [n for n in self.loop_vars if any(x[0] == n for x in self.names)]
        if vs and k < 0.45:
            v = self.pick(sorted(vs))
            return f"({v} % {ln})" if self.ch(0.5) else f"({v} & {1 if ln < 4 else 3 if ln < 8 else 7})"
        if k < 0.6:
            return str(self.r.randrange(ln))
        if k < 0.95:
            return f"(({self.val(d)} & 255) % {ln})"
        if k < 0.965:
            return f"(({self.pick(self.gnum)} & 15) + {ln - 1})"
        if k < 0.98:
            return f"({self.pick(self.gnum)} + {self.val(0)})"
        return self.pick([f"({self.pick(self.gnum)} * 2305843009213693952)", f"({self.pick(self.gnum)} + 1152921504606846976)", f"({self.pick(self.gnum)} - 1)"])

    def elem(self, d):
        """(text as an i64, text of the place, its type)"""
        k = self.r.random()
        ls = [(n, t) for (n, t, mu) in self.names if isinstance(t, tuple)]
        if ls and k < 0.3:
            n, (t, ln) = self.pick(ls)
            p = f"{n}[{self.index(ln, d)}]"
        elif k < 0.5 and self.recs:
            n, ln = self.pick(self.recs)
            f, t = self.pick([("x", "i64"), ("y", "i64"), ("hp", "i32"), ("on", "bool"), ("f", "f64")])
            p = f"{n}[{self.index(ln, d)}].{f}"
        elif k < 0.6 and self.lists:
            n = self.pick(self.lists)
            t = "i64"
            fns, self.fns = self.fns, []
            p = f"{n}[{self.index(3, min(d, 1))}]" if self.ch(0.8) else f"{n}[len({n}) - 1]"
            self.fns = fns
        else:
            n, t, ln = self.pick(self.garr)
            p = f"{n}[{self.index(ln, d)}]"
        return self.as_num(p, t), p, t

    @staticmethod
    def as_num(p, t):
        if t == "i64":
            return p
        if t == "bool":
            return f"({p} ? 1 : 0)"
        return f"({p} as i64)"

    def cond(self, d=2):
        k = self.r.random()
        if d > 0 and k < 0.3:
            return f"({self.cond(d - 1)} {self.pick(['&&', '||'])} {self.cond(d - 1)})"
        if d > 0 and k < 0.36:
            return f"(!{self.cond(d - 1)})"
        if k < 0.46:
            bs = self.locals_of("bool") + self.gbool
            return self.pick(bs)
        a, b = self.val(d - 1), self.val(0)
        if self.ch(0.5):
            a, b = b, a
        return f"({a} {self.pick(['<', '<=', '>', '>=', '==', '!=', '<', '<'])} {b})"

    # ---- statements
    def target(self):
        ms = [n for n in self.locals_of("i64", True) if n not in self.loop_vars]
        if ms and self.ch(0.6):
            return self.pick(ms), "i64"
        if self.ch(0.35):
            return self.pick(self.gnum), "i64"
        _, p, t = self.elem(1)
        return p, t

    def assign(self):
        p, t = self.target()
        fns = self.fns
        if p.startswith("xs"):
            self.fns = []
        v = self.val(2)
        self.fns = fns
        if t == "bool":
            self.put(f"{p} = {self.cond(1)};")
        elif t == "i64":
            self.put(f"{p} {self.pick(['=', '+=', '-=', '=', '+=', '*='])} {v};")
        elif t == "f64":
            self.put(f"{p} = (({v} % 1000) as f64) * 0.5;")
        else:
            self.put(f"{p} = ({v}) as {t};")

    def let(self):
        k = self.r.random()
        if k < 0.7 or self.depth:
            n = self.new("v")
            mu = self.ch(0.75)
            self.put(f"let {'mut ' if mu else ''}{n}: i64 = {self.val(2)};")
            self.names.append((n, "i64", mu))
        elif k < 0.85:
            n = self.new("b")
            self.put(f"let mut {n}: bool = {self.cond(2)};")
            self.names.append((n, "bool", True))
        else:
            n = self.new("a")
            t = self.pick(["i64", "i64", "u8", "i32"])
            ln = self.pick([2, 4, 5, 8])
            self.put(f"let mut {n}: {t}[{ln}];")
            self.names.append((n, (t, ln), True))

    def swap(self):
        ms = [n for n in self.locals_of("i64", True) if n not in self.loop_vars]
        if len(ms) < 2:
            return self.assign()
        a, b = self.r.sample(ms, 2)
        t = self.new("t")
        self.put(f"let {t}: i64 = {a};")
        self.put(f"{a} = {b};" if self.ch(0.7) else f"{a} = {b} + {a};")
        self.put(f"{b} = {t};")
        self.names.append((t, "i64", False))

    def block(self, n):
        mark = len(self.names)
        for _ in range(n):
            self.stmt()
        del self.names[mark:]

    def body(self, n):
        self.ind += 1
        self.block(n)
        self.ind -= 1

    def iff(self):
        self.put(f"if ({self.cond(2)}) {{")
        self.body(self.r.randint(1, 2))
        if self.ch(0.4):
            self.put("} else {")
            self.body(self.r.randint(1, 2))
        if self.depth and self.ch(0.25):
            self.ind += 1
            self.put(self.pick(["break;", "continue;"]) if self.in_for else "break;")
            self.ind -= 1
        self.put("}")

    def loop(self):
        if self.depth >= 2:
            return self.assign()
        i = self.new("k")
        limit = self.pick([str(self.r.randrange(1, 10)), self.pick(self.gnum) + " % 9", "LIM", "LIM", "n"])
        if limit == "n":
            limit = self.new("n")
            self.put(f"let mut {limit}: i64 = {self.r.randrange(1, 9)};")
            self.names.append((limit, "i64", True))
            self.loop_vars.add(limit)       # (only ever made smaller, below)
        kind = self.r.random()
        step = self.pick([1, 1, 1, 2, 3])
        was = self.in_for
        mark = len(self.names)
        self.depth += 1
        if kind < 0.45:
            op = self.pick(["<", "<", "<="])
            self.put(f"for (let mut {i}: i64 = {self.pick(['0', '0', '1', '(-2)'])}; {i} {op} {limit}; {i} += {step}) {{")
            self.names.append((i, "i64", False))
            self.in_for, end = True, None
        elif kind < 0.6:
            self.put(f"for (let mut {i}: i64 = {self.r.randrange(0, 9)}; {i} >= 0; {i} -= {step}) {{")
            self.names.append((i, "i64", False))
            self.in_for, end = True, None
        else:
            cond = f"{i} < {limit}" if self.ch(0.7) else f"{i} < {limit} && {self.cond(1)}"
            self.put(f"let mut {i}: i64 = 0;")
            self.names.append((i, "i64", False))
            self.put(f"while ({cond}) {{")
            self.in_for, end = False, f"{i} += {step};"
        self.loop_vars.add(i)
        self.body(self.r.randint(1, 3))
        self.ind += 1
        if limit.startswith("n") and self.ch(0.4):
            self.put(f"{limit} -= 1;")
        if limit == "LIM" and self.ch(0.15):
            self.put("if (LIM > 2) { LIM -= 1; }")
        if end:
            self.put(end)
        self.ind -= 1
        self.put("}")
        self.depth -= 1
        self.in_for = was
        self.loop_vars.discard(i)
        del self.names[mark:]

    def listing(self):
        if not self.lists:
            return self.assign()
        n = self.pick(self.lists)
        k = self.r.random()
        if k < 0.6:
            v = self.new("v")
            self.put(f"let {v}: i64 = {self.val(1)};")
            self.put(f"if (len({n}) < 40) {{ push({n}, {v}); }}")
        elif k < 0.8:
            self.put(f"if (len({n}) > 3) {{ h = h * 31 + pop({n}); }}")
        else:
            self.put(f"for (let mut q: i64 = 0; q < len({n}); q += 1) {{ h = h * 31 + {n}[q]; }}")

    def stmt(self):
        k = self.r.random()
        if k < 0.34:
            self.assign()
        elif k < 0.5:
            self.let()
        elif k < 0.64:
            self.iff()
        elif k < 0.76:
            self.loop()
        elif k < 0.82:
            self.swap()
        elif k < 0.88:
            self.listing()
        else:
            self.put(f"h = h * 31 + {self.val(2)};")

    in_for = False

    def fn(self, name, kinds, n):
        ps = [(self.new("p"), k) for k in kinds]
        self.names = [(p, "i64" if k == "i64" else ("i64", 2), True) for p, k in ps if k == "i64"]
        views = [p for p, k in ps if k != "i64"]
        self.put(f"fn {name}({', '.join(f'{p}: {k}' for p, k in ps)}) -> i64 {{")
        self.ind += 1
        for p, k in ps:                     # (a parameter is not mutable: a local of its own)
            if k == "i64" and self.ch(0.5):
                v = self.new("v")
                self.put(f"let mut {v}: i64 = {p};")
                self.names.append((v, "i64", True))
        self.names = [(a, b, a.startswith("v")) for a, b, c in self.names]
        self.put("let mut h: i64 = 0;")
        for v in views:                     # a view is written to: the caller reads its array before and after
            self.put(f"if (len({v}) > 1) {{ {v}[{self.pick(['0', '1', f'len({v}) - 1'])}] {self.pick(['=', '+='])} {self.val(1)}; h += {v}[0]; }}")
        for _ in range(n):
            self.stmt()
        if self.ch(0.3):
            self.put(f"if ({self.cond(1)}) {{ return {self.val(1)}; }}")
        self.put(f"return h + {self.val(1)};")
        self.ind -= 1
        self.put("}")
        self.fns.append((name, kinds))

    def program(self):
        r = self.r
        self.put("struct R { x: i64; on: bool; hp: i32; f: f64; y: i64; }")
        self.put(f"global LIM: i64 = {r.randrange(2, 9)};")
        for _ in range(r.randint(2, 3)):
            n = self.new("g")
            self.put(f"global {n}: i64 = {r.randrange(0, 9)};")
            self.gnum.append(n)
        n = self.new("gb")
        self.put(f"global {n}: bool = {self.pick(['true', 'false'])};")
        self.gbool.append(n)
        for t in ["i64", "i64", self.pick(["u8", "i32", "i16", "bool"])]:
            n, ln = self.new("A"), self.pick([3, 4, 7, 8, 16])
            self.put(f"global {n}: {t}[{ln}];")
            self.garr.append((n, t, ln))
        n, ln = self.new("E"), self.pick([2, 3, 5])
        self.put(f"global {n}: R[{ln}];")
        self.recs.append((n, ln))
        if self.ch(0.7):
            n = self.new("xs")
            self.put(f"global {n}: i64[..];")
            self.lists.append(n)
        for i in range(r.randint(1, 3)):
            self.fn(f"f{i}", [self.pick(["i64", "i64", "i64", "i64[]"]) for _ in range(r.randint(0, 4))], r.randint(1, 2 + self.size // 2))
        self.names = []
        self.put("fn main() -> i64 {")
        self.ind += 1
        self.put("let mut h: i64 = 7;")
        for n in self.lists:
            self.put(f"push({n}, 1); push({n}, 2); push({n}, {self.num()});")
        for n, t, ln in self.garr:
            if t == "i64":
                self.put(f"for (let mut k: i64 = 0; k < {ln}; k += 1) {{ {n}[k] = k * {r.randrange(1, 9)} - {r.randrange(0, 9)}; }}")
        for _ in range(2 + 2 * self.size):
            self.stmt()
        for n in self.gnum + ["LIM"]:
            self.put(f"h = h * 31 + {n};")
        self.put("return h;")
        self.ind -= 1
        self.put("}")
        return "\n".join(self.out) + "\n"


def generate(seed, size=3):
    return Hot(seed, size).program()
