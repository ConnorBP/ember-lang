#!/usr/bin/env python3
"""Programs with large structs, for the address forms of every back end (tools/fuzz/README.md, feature "far").

    gen.py --seed S --feature far        (this file is used through gen.py and fuzz.py)

The general generator makes structs of a few dozen bytes, so an access behind a computed address never has an offset above 255 there. Here the
fields of a struct stand on both sides of every limit of an instruction's offset (127 and 128, 255 and 256, 4,095 and 4,096, 8,190), at odd
places too, with pads of up to 5,000 bytes between them. The fields are of every kind: all numbers, bool, slices of numbers, texts, a handle of
a function, a small struct (alone and in an array) with a slice of its own, arrays of numbers, now and then a lambda. Such structs are globals,
locals, elements of global, local and bounded-list arrays, parameters by value and as a slice, and results; the index is a number, a value, or
a value that now and then lies outside (the trap is compared too). Fields are written, read, counted up and copied one by one, whole elements
are copied, and slices of texts and numbers are read, walked, cut and written through where they stand.
At the end, and now and then between, EVERY field of every element goes into the checksum, and the bytes of a pad next to a field as well, so a
write that lands beside its place shows even when the back end reads it back from the same wrong place.
Size 1 makes them short (one type, one limit, one function with locals): for a tool that builds each program many times with the optimiser, which is
slow on functions of hundreds of blocks.
The same seed gives the same program.
"""
import random

INTS = {"i8": (1, True), "i16": (2, True), "i32": (4, True), "i64": (8, True), "u8": (1, False), "u16": (2, False), "u32": (4, False), "u64": (8, False)}
LIMITS = [127, 255, 255, 255, 511, 1023, 4095, 4095, 8190]


class Far:
    def __init__(self, seed, size=3):
        self.r = random.Random(seed * 6007 + 11)
        self.size = size
        self.n = 0
        self.out = []
        self.ind = 0
        self.lambdas = self.r.random() < 0.15      # the WebAssembly emitter refuses them: such a program is compared on the native back ends only
        self.types = {}                            # name -> ([(field, type)], bytes)
        self.size_of = {"bool": 1, "f32": 4, "f64": 8, "i64[]": 16, "u8[]": 16, "fn(i64) -> i64": 8, "lambda fn(i64) -> i64": 16}
        self.size_of.update({t: b for t, (b, _) in INTS.items()})

    def ch(self, p):
        return self.r.random() < p

    def pick(self, xs):
        return xs[self.r.randrange(len(xs))]

    def new(self, base):
        self.n += 1
        return f"{base}{self.n}"

    def put(self, s):
        self.out.append("    " * self.ind + s)

    def open(self, s):
        self.put(s)
        self.ind += 1

    def close(self, s="}"):
        self.ind -= 1
        self.put(s)

    def bytes_of(self, t):
        if isinstance(t, tuple):
            return self.bytes_of(t[1]) * t[2]
        return self.size_of[t]

    def text_of(self, t):
        return f"{t[1]}[{t[2]}]" if isinstance(t, tuple) else t

    # ------------------------------------------------------------------ types
    def make_types(self):
        fs = [("a", self.pick(["u8", "i16", "bool"])), ("b", self.pick(["i64", "u32", "f64"])), ("s", "i64[]"), ("c", self.pick(list(INTS)))]
        self.r.shuffle(fs)
        self.types["In"] = fs
        self.size_of["In"] = sum(self.bytes_of(t) for _, t in fs)
        fs = [(fn, ft) for fn, ft in fs if ft != "i64[]"] + [("d", self.pick(list(INTS)))]      # the same without the slice
        self.types["Ip"] = fs
        self.size_of["Ip"] = sum(self.bytes_of(t) for _, t in fs)
        self.kind = {}
        for k in range(self.r.randint(1, 2) if self.size > 1 else 1):
            name = f"Far{k}"
            # plain: numbers only (the only kind a bounded list may hold); slices: with slices and texts; handles: these and handles of functions, which
            # must have a start value, so there are only locals, parameters and results of such a type
            self.kind[name] = kind = self.pick(["plain", "slices", "slices", "handles"])
            fields, off, pads = [], 0, 0
            limits = sorted(set(self.r.sample(LIMITS, self.r.randint(1, 3) if self.size > 1 else 1)))
            for lim in limits:
                start = lim - self.r.randint(0, 48)
                if start - off > 0:
                    fields.append((f"p{pads}", ("arr", "u8", start - off)))
                    off, pads = start, pads + 1
                for _ in range(self.r.randint(2, 6)):
                    t = self.field_type(kind)
                    fields.append((f"f{len(fields)}", t))
                    off += self.bytes_of(t)
            if self.ch(0.5):
                fields.append((f"p{pads}", ("arr", "u8", self.r.randint(64, 300))))
                off += fields[-1][1][2]
            self.types[name] = fields
            self.size_of[name] = off

    def field_type(self, kind):
        k = self.r.random()
        if kind == "plain":
            return ("Ip" if k < 0.15 else ("arr", "Ip", self.r.randint(2, 3)) if k < 0.25 else
                    ("arr", self.pick(list(INTS) + ["f32", "f64"]), self.r.randint(2, 5)) if k < 0.35 else self.pick(list(INTS) + ["bool", "f32", "f64"]))
        if kind == "slices" and (0.38 <= k < 0.46 or 0.72 <= k < 0.76) or k >= 0.95:
            k = 0.1
        if k < 0.25:
            return "i64[]"
        if k < 0.38:
            return "u8[]"
        if k < 0.46:
            return "fn(i64) -> i64"
        if k < 0.56:
            return "In"
        if k < 0.64:
            return ("arr", "In", self.r.randint(2, 3))
        if k < 0.72:
            return ("arr", self.pick(list(INTS) + ["f32", "f64"]), self.r.randint(2, 5))
        if k < 0.76 and self.lambdas:
            return "lambda fn(i64) -> i64"
        return self.pick(list(INTS) + ["bool", "f32", "f64"])

    # ------------------------------------------------------------------ values. `v` is the text of an i64 that is known in this place
    def value(self, t, v):
        if t in INTS:
            return self.pick([f"({v} as {t})", f"(({v} * {self.r.randint(3, 99)}) as {t})", f"({self.r.randint(0, 120)} as {t})"])
        if t == "bool":
            return f"(({v} & {self.pick([1, 2, 4])}) == 0)"
        if t == "f64":
            return self.pick([f"(({v} & 1023) as f64) * 0.5", f"{self.r.uniform(-99, 99):.3f}"])
        if t == "f32":
            return self.pick([f"(({v} & 1023) as f32) * 0.5f", f"{self.r.uniform(-99, 99):.3f}f"])
        if t == "i64[]":
            return self.cut("gn", 24)
        if t == "u8[]":
            return self.cut("gt", 40)
        if t == "fn(i64) -> i64":
            return f"&{self.pick(['hk0', 'hk1', 'hk2'])}"
        if t == "lambda fn(i64) -> i64":
            return f"fn(x: i64) -> i64 {{ return x * {self.r.randint(2, 9)} + {self.r.randint(0, 99)}; }}"      # (one that captures may not leave its function)
        if t in ("In", "Ip"):
            return t + " { " + ", ".join(f"{fn}: {self.value(ft, v)}" for fn, ft in self.types[t]) + " }"
        raise ValueError(t)

    def cut(self, base, n):
        lo = self.r.randint(0, n - 1)
        return f"{base}[{lo}..{self.r.randint(lo, n)}]"

    # ------------------------------------------------------------------ every byte of a struct into the checksum h
    def fold(self, t, e):
        if t in INTS:
            return [f"h = h * 31 + ({e} as i64);"]
        if t == "bool":
            return [f"h = h * 31 + ({e} ? 3 : 5);"]
        if t == "f64":
            return [f"h = h * 31 + ({e} * 16.0) as i64;"]
        if t == "f32":
            return [f"h = h * 31 + ({e} * 16.0f) as i64;"]
        if t == "i64[]":
            return [f"h = h * 31 + {e}.len; if ({e}.len > 0) {{ h = h * 31 + {e}[{e}.len - 1] + {e}[0]; }}"]
        if t == "u8[]":
            return [f"h = h * 31 + {e}.len; if ({e}.len > 0) {{ h = h * 31 + ({e}[{e}.len - 1] as i64) + ({e}[0] as i64) * 3; }}"]
        if t in ("fn(i64) -> i64", "lambda fn(i64) -> i64"):
            return [f"h = h * 31 + {e}(h & 15);"]
        if isinstance(t, tuple):
            if t[1] == "u8" and t[2] >= 40:        # a pad: its first bytes, where a write beside the field in front lands, and its last ones
                x = self.new("q")
                n = min(t[2], 96)
                return [f"for (let mut {x}: i64 = 0; {x} < {n}; {x} += 1) {{ h = h * 31 + ({e}[{x}] as i64); }} h = h * 31 + ({e}[{t[2] - 1}] as i64) + ({e}[{t[2] - 9}] as i64) * 7;"]
            out = []
            for i in range(t[2]):
                out += self.fold(t[1], f"{e}[{i}]")
            return out
        out = []
        for fn, ft in self.types[t]:
            out += self.fold(ft, f"{e}.{fn}")
        return out

    # ------------------------------------------------------------------ places
    def index(self, n, bad=0.004):
        """An index into n elements: a number, a value that is in range, and seldom one that is not."""
        k = self.r.random()
        if k < 0.25:
            return str(self.r.randrange(n))
        if k < 1.0 - bad:
            return self.pick([f"(t % {n})", f"((t * 7 + {self.r.randint(0, 9)}) % {n})", f"((h & 1023) % {n})"] + (["k"] if self.in_k and self.in_k <= n else []))
        return self.pick([f"(t + {n})", f"(0 - 1 - t)", f"(t + 1152921504606846976)"])

    def element(self, want=None):
        """A place that holds a large struct: (text, type name)."""
        cs = [c for c in self.boxes if want is None or c[1] == want]
        if not cs:
            return None                # (only for a wanted type: a function always has a box of some type)
        name, ty, n = self.pick(cs)
        return (name if n == 0 else f"{name}[{self.index(n)}]", ty)

    def leaf(self, e, ty, kinds=None):
        """A field (also one inside a small struct or an array) below the place e of type ty: (text, type)."""
        fs = [(fn, ft) for fn, ft in self.types[ty] if not (isinstance(ft, tuple) and ft[1] == "u8" and ft[2] >= 40)]
        self.r.shuffle(fs)
        for fn, ft in fs:
            x = f"{e}.{fn}"
            if isinstance(ft, tuple):
                x, ft = f"{x}[{self.index(ft[2])}]", ft[1]
            if ft in ("In", "Ip") and (kinds is not None and ft not in kinds or self.ch(0.7)):
                got = self.leaf(x, ft, kinds)
                if got:
                    return got
                continue
            if kinds is None or ft in kinds:
                return x, ft
        return None

    # ------------------------------------------------------------------ statements
    def stmt(self, depth=0):
        k = self.r.random()
        if k < 0.34:
            e, ty = self.element()
            x, t = self.leaf(e, ty) or (None, None)
            if x is None:
                return
            if t in INTS and self.ch(0.35):
                self.put(self.pick([f"{x} += {self.value(t, 't')};", f"{x} ^= {self.value(t, 'h')};", f"{x}++;", f"--{x};"]))
            elif t in ("f32", "f64") and self.ch(0.3):
                self.put(f"{x} += {self.value(t, 't')};")
            else:
                self.put(f"{x} = {self.value(t, self.pick(['t', 'h']))};")
        elif k < 0.50:                             # a field of one goes into a field of another
            e, ty = self.element()
            got = self.leaf(e, ty)
            if got:
                e2, ty2 = self.element()
                other = self.leaf(e2, ty2, [got[1]])
                if other:
                    self.put(f"{got[0]} = {other[0]};")
        elif k < 0.62:                             # a whole element
            e, ty = self.element()
            src = self.element(ty)     # (there is one: e itself is of the type)
            self.put(f"{e} = {self.pick([src[0], src[0], f'make_{ty}({self.index(50)})'])};")
        elif k < 0.70:
            e, ty = self.element()
            self.put(f"h = h * 31 + one_{ty}({e});")
        elif k < 0.82:                             # a slice or a text where it stands
            e, ty = self.element()
            got = self.leaf(e, ty, ["i64[]", "u8[]"])
            if not got:
                return
            x, t = got
            m = self.r.random()
            if m < 0.3:
                v = self.new("e")
                self.put(f"for ({v} in {x}) {{ h = h * 31 + {v}{'' if t == 'i64[]' else ' as i64'}; }}")
            elif m < 0.5:
                i = self.pick(["0", "1", "(t % 3)"])
                self.put(f"if ({x}.len > 3) {{ {x}[{i}] = {self.value(t[:-2], 'h')}; h = h * 31 + {x}[{i}]{'' if t == 'i64[]' else ' as i64'}; }}")
            elif m < 0.75:
                v = self.new("w")
                self.put(f"let {v}: {t} = {x};")
                self.put(f"h = h * 31 + {v}.len; if ({v}.len > 2) {{ let {v}c: {t} = {v}[1..{v}.len - 1]; h = h * 31 + {v}c.len + ({v}c[0] as i64); }}")
            else:
                e2, ty2 = self.element()
                other = self.leaf(e2, ty2, ["u8[]"]) if t == "u8[]" else None
                text = other[0] if other else '"' + "".join(self.pick("abcxyz ") for _ in range(self.r.randint(0, 20))) + '"'
                self.put(f"h = h * 31 + ({x} {self.pick(['==', '<', '>='])} {text} ? 1 : 2);" if t == "u8[]" else f"h = h * 31 + {x}.len;")
        elif k < 0.87:
            e, ty = self.element()
            got = self.leaf(e, ty, ["fn(i64) -> i64", "lambda fn(i64) -> i64"])
            if got:
                self.put(f"h = h * 31 + {got[0]}(t);")
        elif k < 0.92 and self.slices:
            name, ty, n = self.pick(self.slices)
            self.put(f"h = via_{ty}({name}[..], {self.index(n)}, h);")
        elif k < 0.95 and self.list and self.element(self.list[1]):
            name, ty, cap = self.list
            self.put(self.pick([f"if (len({name}) < {cap}) {{ push({name}, {self.element(ty)[0]}); }}", f"if (len({name}) > 0) {{ h = h * 31 + one_{ty}({name}[len({name}) - 1]); }}",
                                f"if (len({name}) > 1) {{ {name}[1] = {name}[0]; }}", f"if (len({name}) > 2) {{ remove({name}, 0); }}"]))
        elif depth < 2 and self.in_k == 0:
            n = self.r.randint(2, 3)
            self.open(f"for (let mut k: i64 = 0; k < {n}; k += 1) {{")
            self.in_k = n
            for _ in range(self.r.randint(1, 3)):
                self.stmt(depth + 1)
            self.in_k = 0
            self.close()
        elif depth < 2:
            self.open(f"if ((h & {self.pick([1, 2, 6])}) == 0) {{")
            self.stmt(depth + 1)
            self.close()

    # ------------------------------------------------------------------ the program
    def program(self):
        self.make_types()
        far = [t for t in self.types if t not in ("In", "Ip")]
        self.boxes, self.slices, self.list, self.in_k = [], [], None, 0
        self.put("// fuzz program, generated by tools/fuzz/gen_far.py")
        if any(self.kind[t] == "slices" for t in far):
            self.put("// addresses among the globals (fuzz.py compares the checksum, not their raw bytes)")
        for t in ["In", "Ip"] + far:
            self.put(f"struct {t} {{ " + " ".join(f"{fn}: {self.text_of(ft)};" for fn, ft in self.types[t]) + " }")
        self.put(f"global gn: i64[24] = [{', '.join(str(self.r.randint(-50, 999)) for _ in range(24))}];")
        self.put(f"global gt: u8[40] = [{', '.join(f'({self.r.randint(0, 255)} as u8)' for _ in range(40))}];")
        glob = []
        for i, t in enumerate(far):
            if self.kind[t] == "handles":
                continue
            n = self.r.randint(2, 4)
            self.put(f"global ga{i}: {t}[{n}];")
            glob.append((f"ga{i}", t, n))
            if self.ch(0.6):
                self.put(f"global gv{i}: {t};")
                glob.append((f"gv{i}", t, 0))
        t = self.pick(far)
        if self.kind[t] == "plain" and self.size_of[t] < 5000:      # (every push holds a copy in the frame)
            self.list = ("gl", t, self.r.randint(3, 5))
            self.put(f"global gl: {t}[..{self.list[2]}];")
        for i in range(3):
            self.put(f"fn hk{i}(x: i64) -> i64 {{ return x * {self.r.randint(2, 9)} + {self.r.randint(0, 99)}; }}")
        for t in far:
            self.open(f"fn one_{t}(v: {t}) -> i64 {{")
            self.put("let mut h: i64 = 3;")
            for s in self.fold(t, "v"):
                self.put(s)
            self.put("return h;")
            self.close()
            self.open(f"fn make_{t}(t: i64) -> {t} {{")
            self.put("let mut h: i64 = t * 5 + 1;")
            if self.kind[t] == "handles":          # all of it in one literal; the pads and arrays are zero first
                for fn, ft in self.types[t]:
                    if isinstance(ft, tuple):
                        self.put(f"let z{fn}: {self.text_of(ft)};")
                self.put(f"let mut v: {t} = {t} {{ " + ", ".join(f"{fn}: z{fn}" if isinstance(ft, tuple) else f"{fn}: {self.value(ft, 't')}" for fn, ft in self.types[t]) + " };")
            else:
                self.put(f"let mut v: {t};")
            for fn, ft in self.types[t]:
                if isinstance(ft, tuple):
                    if ft[1] == "u8" and ft[2] >= 40:
                        self.put(f"v.{fn}[0] = (t as u8); v.{fn}[{ft[2] - 1}] = 9; v.{fn}[(t & 31)] = 77;")
                    else:
                        for i in range(ft[2]):
                            self.put(f"v.{fn}[{i}] = {self.value(ft[1], 't')};")
                elif self.kind[t] != "handles":
                    self.put(f"v.{fn} = {self.value(ft, 't')};")
            self.put("return v;")
            self.close()
        for t in far:
            self.boxes = [("s", t, 2)] + [g for g in glob if self.ch(0.5) and self.kind[t] == "plain" and self.kind[g[1]] == "plain"]
            self.open(f"fn via_{t}(s: {t}[], t: i64, h0: i64) -> i64 {{")
            self.put("let mut h: i64 = h0;")
            for _ in range(self.r.randint(2, 3 + self.size)):
                self.stmt(1)
            if self.ch(0.5):
                x = self.new("e")
                self.put(f"for ({x} in s) {{ h = h * 31 + one_{t}({x}); }}")
            self.put("return h;")
            self.close()
        # the locals live in functions of their own, so that a frame holds one array of a large type
        works = []
        for i in range(self.r.randint(2, 3) if self.size > 1 else 1):
            t = self.pick(far)
            self.boxes = list(glob)
            self.slices = [g for g in glob if g[2] > 1]
            self.open(f"fn work{i}(t: i64, h0: i64) -> i64 {{")
            self.put("let mut h: i64 = h0;")
            n = 0
            if self.size_of[t] < 9000:
                n = 2
                if self.kind[t] == "handles":
                    self.put(f"let mut la: {t}[2] = [make_{t}(t), make_{t}(t + 3)];")
                else:
                    self.put(f"let mut la: {t}[2];")
                    self.put(f"la[0] = make_{t}(t); la[1] = {[g for g in glob if g[1] == t and g[2] > 1][0][0]}[1];")
                self.boxes += [("la", t, 2)] * 2
                if self.kind[t] == "plain":                    # (a slice inside it could not leave the function that way)
                    self.slices.append(("la", t, 2))
            if self.size_of[t] < 20000 and (self.ch(0.6) or not self.boxes):
                self.put(f"let mut lv: {t} = make_{t}(t + 1);")
                self.boxes.append(("lv", t, 0))
            for _ in range(self.r.randint(4, 6 + 3 * self.size)):
                self.stmt()
            if n:
                self.put(f"h = h * 31 + one_{t}(la[0]); h = h * 31 + one_{t}(la[1]);")
            self.put("return h;")
            self.close()
            works.append(f"work{i}")
        self.open("fn main() -> i64 {")
        self.put("let mut h: i64 = 7;")
        for name, t, n in glob:
            if n:
                self.put(f"for (let mut i: i64 = 0; i < {n}; i += 1) {{ {name}[i] = make_{t}(i * 11 + {self.r.randint(0, 9)}); }}")
            else:
                self.put(f"{name} = make_{t}({self.r.randint(0, 99)});")
        if self.list:
            name, t, cap = self.list
            self.put(f"push({name}, make_{t}(1)); push({name}, make_{t}(2)); push({name}, {[g for g in glob if g[1] == t and g[2] > 1][0][0]}[0]);")
        self.open(f"for (let mut t: i64 = 0; t < {self.r.randint(2, 5)}; t += 1) {{")
        for w in works:
            self.put(f"h = {w}(t, h);")
        for name, t, n in glob:
            if n:
                self.put(f"for (let mut i: i64 = 0; i < {n}; i += 1) {{ h = h * 31 + one_{t}({name}[i]); }}")
            else:
                self.put(f"h = h * 31 + one_{t}({name});")
        if self.list:
            self.put(f"for (let mut i: i64 = 0; i < len(gl); i += 1) {{ h = h * 31 + one_{self.list[1]}(gl[i]); }}")
        self.close()
        self.put("return h;")
        self.close()
        return "\n".join(self.out) + "\n"


def generate(seed, size=3):
    return Far(seed, size).program()
