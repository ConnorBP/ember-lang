#!/usr/bin/env python3
"""gen_hostile.py - a generator of nasty but valid Ember programs for tests/hostile/hostile_run.cpp.

    gen_hostile.py --seed S --count N [--out FILE] [--first I]

Writes N programs ("//@@ NAME" before each) for seed S. The same seed and index always give the same program. Every program is
a console cart (@entry boot, @on_tick tick) that runs a handful of "scenarios" every tick, each one aimed at a place where a JIT
could differ from the interpreter (plan_ARM_SPEED.md 4.3):

  index   out-of-range indexes at the edges of the 8, 16, 32 and 64 bit types, arrays/slices/sub-slices, reads, writes, ++, +=
  divshift  division and remainder (variable and constant divisors) and shifts at their limits, all widths
  float   NaN, infinities, -0, denormals, saturating casts, i64/u64 to f32/f64 rounding, comparisons with NaN
  spill   many live values across calls and loops (register pressure)
  ctrl    nested loops with break/continue/return/switch in the middle, do-while, narrow induction variables that wrap
  recur   recursion up to the depth limit (and past it), frames from tiny to the 32 KiB limit, mutual and tree recursion
  frame   big frames, array elements far from the frame pointer
  args    more than eight arguments: ints, floats, structs by value, slices; struct returns; callee changes its copy
  trapexpr  traps inside calls inside expressions (the side effects before the trap show where it happened)
  throw   throw/catch/defer across frames
  budget  the tick budget runs out inside loops, calls, natives, expressions (//@budget lowers it per program)
  rand    random typed expression trees over all integer and float types

A scenario's inputs come from tables indexed by the tick: the first ticks are in range, a later tick (or none) brings the edge that
traps. A trap ends the program (the harness stops there), so what the program did up to the trap, shown in the globals H0..H3 and the
units of every tick, must be the same in every mode: same trap, same place, same units.
"""
import argparse
import random
import sys

# ---------------------------------------------------------------------------------------------------------------- types
INTS = ["i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64"]
BITS = {"i8": 8, "i16": 16, "i32": 32, "i64": 64, "u8": 8, "u16": 16, "u32": 32, "u64": 64, "f32": 32, "f64": 64}
SIGNED = {t: t[0] == "i" for t in INTS}
UNS = ["u8", "u16", "u32", "u64"]
FLOATS = ["f32", "f64"]
SCALARS = INTS + FLOATS


def tmin(t):
    return -(1 << (BITS[t] - 1)) if SIGNED[t] else 0


def tmax(t):
    return (1 << (BITS[t] - 1)) - 1 if SIGNED[t] else (1 << BITS[t]) - 1


def wrap(t, v):
    v &= (1 << BITS[t]) - 1
    if SIGNED[t] and v >= 1 << (BITS[t] - 1):
        v -= 1 << BITS[t]
    return v


def int_lit(t, v):
    """A literal of integer type t holding v (v already in range of t)."""
    v = wrap(t, v)
    if t == "u64" and v > (1 << 63) - 1:
        return "(0x%X as u64)" % v
    if v == -(1 << 63):
        return "(-9223372036854775808)" if t == "i64" else "(%d as %s)" % (v, t)
    return "(%d as %s)" % (v, t)


def edge_ints(t):
    """Edge values of an integer type, in range."""
    b = BITS[t]
    s = {0, 1, 2, 3, 7, 8, 9, 10, 15, 16, 17, 31, 32, 33, 63, 64, 65, 100, 127, 128, 255, 256,
         tmax(t), tmax(t) - 1, tmax(t) // 2, tmax(t) // 2 + 1, tmin(t), tmin(t) + 1, 1 << (b - 1) if SIGNED[t] else 0}
    # immediate-range boundaries of the instruction encodings: 12 bit (4095/4096), shifted 12 bit, 16 bit, the ldur/stur +-256
    s |= {255, 256, 257, 511, 512, 1023, 1024, 4095, 4096, 4097, 8191, 8192, 32767, 32768, 65535, 65536, 65537, 0xFFF000, 0xFFF001,
          0xFFFFFF, 0x1000000, 0xFFFF0000, 0x10000, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0x100000000}
    if SIGNED[t]:
        s |= {-1, -2, -3, -7, -8, -10, -128, -129, -255, -256, -257, -4095, -4096, -4097, -65535, -65536, -65537}
    for k in (7, 8, 15, 16, 31, 32, 63):
        if k < b:
            s |= {(1 << k) - 1, (1 << k), (1 << k) + 1}
    return sorted(set(wrap(t, v) for v in s))


I64_EDGES = [0, 1, -1, 2, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 129, 255, 256, 257, 32767, 32768, 65535, 65536,
             65537, 2 ** 31 - 1, 2 ** 31, 2 ** 31 + 1, 2 ** 32 - 1, 2 ** 32, 2 ** 32 + 1, 2 ** 53, 2 ** 53 + 1, 2 ** 62, 2 ** 63 - 1,
             -2 ** 63, -2 ** 63 + 1, -2, -3, -127, -128, -129, -32768, -32769, -2 ** 31, -2 ** 31 - 1, -2 ** 32, 1000, 4095, 4096,
             4097, 99999]

FLT_EDGES = ["0.0", "-0.0", "1.0", "-1.0", "0.5", "-0.5", "1.5", "2.5", "-2.5", "0.1", "255.5", "256.0", "-0.999", "4294967296.0",
             "2147483647.5", "-2147483648.5", "9223372036854775807.0", "9223372036854775808.0", "-9223372036854775808.0",
             "1.8446744073709552e19", "1e30", "-1e30", "1e300", "-1e300", "1.7976931348623157e308", "5e-324", "2.2250738585072014e-308",
             "1e-300", "3.4028234663852886e38", "3.5e38", "1.17549435e-38", "1e-45", "1e-40", "16777216.0", "16777217.0", "0.3",
             "123456789.123456789", "9007199254740993.0", "1e-10"]


class Gen:
    def __init__(self, rng):
        self.r = rng
        self.decls = []        # top-level declarations
        self.tick = []         # statements of @on_tick
        self.uid = 0
        self.limits = []       # //@ lines
        self.depth = 256
        self.max_frame_depth = 256
        self.boot = []         # statements of @entry
        self.tables = 0
        self.budget = None
        self.calm = False      # a calm program has no trapping input: it runs all its ticks (state over many ticks)

    def name(self, p):
        self.uid += 1
        return "%s%d" % (p, self.uid)

    def pick(self, xs):
        return self.r.choice(xs)

    def chance(self, p):
        return self.r.random() < p

    # ------------------------------------------------------------------------------------------------ value tables
    def table(self, good, bad, ticks=24, arm=0.4):
        """A global i64[ticks] table: the first ticks come from `good`, from a random tick on a value of `bad` (with probability `arm`)."""
        vals = [self.pick(good) for _ in range(ticks)]
        if bad and not self.calm and self.chance(arm):
            first = self.r.randint(3, 22)
            for k in range(first, ticks):
                vals[k] = self.pick(bad) if self.chance(0.5) or k == first else self.pick(good)
        n = self.name("Q")
        self.decls.append("global %s: i64[%d] = [%s];" % (n, ticks, ", ".join(self.i64lit(v) for v in vals)))
        return n

    def i64lit(self, v):
        v = wrap("i64", v)
        return "-9223372036854775808" if v == -(1 << 63) else str(v)

    def q(self, tbl, t="i64"):
        """Expression reading this tick's table value as type t."""
        raw = "%s[(TK - 1) %% 24]" % tbl
        return raw if t == "i64" else "(%s as %s)" % (raw, t)

    # ------------------------------------------------------------------------------------------------ literals
    def lit(self, t):
        if t in INTS:
            return int_lit(t, self.pick(edge_ints(t)) if self.chance(0.7) else self.r.randint(tmin(t), tmax(t)) if BITS[t] < 64 else self.r.getrandbits(64))
        if t == "bool":
            return self.pick(["true", "false"])
        s = self.pick(FLT_EDGES)
        return "(%s as %s)" % (s, t)

    # ------------------------------------------------------------------------------------------------ expressions
    def expr(self, t, env, d):
        """A random expression of scalar type t (int, float or bool) over env = [(name, type)]."""
        r = self.r
        vs = [n for n, vt in env if vt == t]
        if d <= 0 or self.chance(0.12):
            if vs and self.chance(0.7):
                return self.pick(vs)
            return self.lit(t)
        if t == "bool":
            k = r.randint(0, 5)
            if k <= 2:
                ct = self.pick(SCALARS)
                return "(%s %s %s)" % (self.expr(ct, env, d - 1), self.pick(["<", "<=", ">", ">=", "==", "!="]), self.expr(ct, env, d - 1))
            if k == 3:
                return "(%s %s %s)" % (self.expr("bool", env, d - 1), self.pick(["&&", "||"]), self.expr("bool", env, d - 1))
            if k == 4:
                return "(!%s)" % self.expr("bool", env, d - 1)
            ct = self.pick(INTS)
            return "(%s != %s)" % (self.expr(ct, env, d - 1), self.lit(ct))
        if t in FLOATS:
            k = r.randint(0, 9)
            if k <= 3:
                return "(%s %s %s)" % (self.expr(t, env, d - 1), self.pick(["+", "-", "*", "/"]), self.expr(t, env, d - 1))
            if k == 4:
                return "(-%s)" % self.expr(t, env, d - 1)
            if k == 5:
                return "(%s as %s)" % (self.expr(self.pick(INTS), env, d - 1), t)
            if k == 6:
                o = "f64" if t == "f32" else "f32"
                return "(%s as %s)" % (self.expr(o, env, d - 1), t)
            if k == 7:
                return "(%s ? %s : %s)" % (self.expr("bool", env, d - 1), self.expr(t, env, d - 1), self.expr(t, env, d - 1))
            if k == 8:
                return "(%s as %s)" % (self.expr(self.pick(INTS), env, d - 1), t)
            return self.lit(t)
        # integers
        k = r.randint(0, 17)
        if k <= 4:
            return "(%s %s %s)" % (self.expr(t, env, d - 1), self.pick(["+", "-", "*", "&", "|", "^"]), self.expr(t, env, d - 1))
        if k == 5:
            return "(%s %s %s)" % (self.expr(t, env, d - 1), self.pick(["<<", ">>"]), self.shift_count(env, d - 1))
        if k in (6, 7):
            return self.divide(t, env, d)
        if k == 8:
            return "(~%s)" % self.expr(t, env, d - 1)
        if k == 9 and SIGNED[t]:
            return "(-%s)" % self.expr(t, env, d - 1)
        if k == 10:
            ot = self.pick(INTS)
            return "(%s as %s)" % (self.expr(ot, env, d - 1), t)
        if k == 11:
            return "(%s as %s)" % (self.expr(self.pick(FLOATS), env, d - 1), t)
        if k == 12:
            return "(%s ? %s : %s)" % (self.expr("bool", env, d - 1), self.expr(t, env, d - 1), self.expr(t, env, d - 1))
        if k == 13:
            return "(%s ? %s : %s)" % (self.expr("bool", env, d - 1), self.lit(t), self.lit(t))
        if k == 14:
            return "hi_%s(%s, %s)" % (t, self.expr(t, env, d - 1), self.expr(t, env, d - 1))
        return self.lit(t) if self.chance(0.4) else (self.pick(vs) if vs else self.lit(t))

    def shift_count(self, env, d):
        ct = self.pick(UNS)
        if self.chance(0.5):
            return int_lit(ct, self.pick([v for v in (0, 1, 2, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 200, 255) if v <= tmax(ct)]))
        return self.expr(ct, env, d)

    def divide(self, t, env, d):
        """x / y or x % y that cannot trap: a nonzero constant divisor, or a guarded variable divisor, or a masked one."""
        op = self.pick(["/", "%"])
        x = self.expr(t, env, d - 1)
        form = self.r.randint(0, 3)
        if form == 0:
            ds = [v for v in edge_ints(t) if v != 0 and not (SIGNED[t] and v == -1)]
            return "(%s %s %s)" % (x, op, int_lit(t, self.pick(ds)))
        y = self.expr(t, env, d - 1)
        if form == 1:   # guarded by a ternary (a speculated division would trap)
            return "sel_div_%s_%s(%s, %s)" % (t, "d" if op == "/" else "r", x, y)
        if form == 2:   # masked nonzero
            if SIGNED[t]:
                return "(%s %s ((%s & %s) | %s))" % (x, op, y, int_lit(t, tmax(t)), int_lit(t, 1))
            return "(%s %s (%s | %s))" % (x, op, y, int_lit(t, 1))
        return "(%s %s (%s != %s ? %s : %s))" % (x, op, y, int_lit(t, 0), y if not SIGNED[t] else "(%s & %s)" % (y, int_lit(t, tmax(t))), int_lit(t, 3))

    # ------------------------------------------------------------------------------------------------ prelude
    def prelude(self):
        out = []
        out.append("global H0: i64 = 0;\nglobal H1: i64 = 0;\nglobal H2: i64 = 0;\nglobal H3: i64 = 0;\nglobal TK: i64 = 0;\nglobal ZERO: i64 = 0;\nglobal FZ: f64 = 0.0;")
        out.append("fn mix(h: i64, v: i64) -> i64 { return (h ^ v) * 1099511628211 + (h >> 17); }")
        # float fold: bit-exact mantissa and exponent, NaN, signed zero and infinity as classes (no NaN payload ever shows)
        out.append("""fn fk(x: f64) -> i64 {
    if (x != x) { return 7777777; }
    if (x == 0.0) { return (1.0 / x) > 0.0 ? 11 : 12; }
    let mut a: f64 = x;
    let mut sg: i64 = 0;
    if (a < 0.0) { a = -a; sg = 1; }
    if (a > 1.7976931348623157e308) { return 13 + sg; }
    let mut e: i64 = 0;
    while (a >= 2.0) { a = a * 0.5; e += 1; }
    while (a < 1.0) { a = a * 2.0; e -= 1; }
    return mix(mix(e, (a * 4503599627370496.0) as i64), sg);
}""")
        out.append("fn fk32(x: f32) -> i64 { return fk(x as f64); }")
        for t in INTS:
            mn, mxv = tmin(t), tmax(t)
            out.append("""fn hi_%(t)s(a: %(t)s, b: %(t)s) -> %(t)s { return (a * b) ^ (a + (b >> 1)); }
fn sel_div_%(t)s_d(x: %(t)s, y: %(t)s) -> %(t)s { return %(bad)s ? x : x / y; }
fn sel_div_%(t)s_r(x: %(t)s, y: %(t)s) -> %(t)s { return %(bad)s ? y : x %% y; }""" % {
                "t": t,
                "bad": ("(y == %s || (y == %s && x == %s))" % (int_lit(t, 0), int_lit(t, -1), int_lit(t, mn))) if SIGNED[t] else "(y == %s)" % int_lit(t, 0)})
        return "\n".join(out)

    # ------------------------------------------------------------------------------------------------ scenarios
    def scn_index(self):
        t = self.pick(INTS + FLOATS)
        it = self.pick(INTS)
        n = self.pick([1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 100, 127, 128, 129, 255, 256, 257, 300, 1000])
        a = self.name("A")
        fname = self.name("sidx")
        use_local = self.chance(0.4)
        if not use_local:
            self.decls.append("global %s: %s[%d];" % (a, t, n))
        edges = [n - 1, n, n + 1, 0, 1, -1, -2, 127, 128, 255, 256, 32767, 32768, 65535, 65536, 2 ** 31 - 1, 2 ** 31, 2 ** 32 - 1,
                 2 ** 32, 2 ** 63 - 1, -2 ** 63, n // 2, n - 2]
        good = [v for v in edges if 0 <= wrap(it, v) < n] + list(range(0, min(n, 5)))
        bad = [v for v in edges if not (0 <= wrap(it, v) < n)]
        tbl = self.table(good or [0], bad)
        tbl2 = self.table(good or [0], bad, arm=0.4)
        conv = (lambda x: "fk(%s as f64)" % x) if t in FLOATS else (lambda x: "(%s as i64)" % x)
        val = lambda: ("(%s as %s)" % (self.expr("i64", [("r", "i64")], 1), t))
        body = []
        if use_local:
            body.append("let mut %s: %s[%d];" % (a, t, n))
        body.append("for (let mut k: i64 = 0; k < %d; k += 1) { %s[k] = (%s); }" % (min(n, 40), a, "(k * 37 + 11) as %s" % t if t in INTS else "(k as %s) * 0.5" % t))
        body.append("let i: %s = %s;" % (it, self.q(tbl, it)))
        body.append("let j: %s = %s;" % (it, self.q(tbl2, it)))
        body.append("let mut r: i64 = t;")
        ix = (lambda: self.pick(["i", "j", "(i / %s)" % int_lit(it, 2)])) if self.calm else lambda: self.pick(["i", "j", "(i + %s)" % int_lit(it, self.pick([1, 2, 3, 127])), "(i - %s)" % int_lit(it, self.pick([1, 2])),
                                 "(i * %s)" % int_lit(it, self.pick([2, 3, 4])), "(i >> %s)" % int_lit("u8", self.pick([1, 2, 3])),
                                 "(i & %s)" % int_lit(it, tmax(it) // 2 if tmax(it) > 4 else 1), "(i ^ j)", "(i + j)"])
        for _ in range(self.r.randint(2, 6)):
            k = self.r.randint(0, 9)
            if k <= 2:
                body.append("r = mix(r, %s);" % conv("%s[%s]" % (a, ix())))
            elif k == 3:
                body.append("%s[%s] = %s;" % (a, ix(), ("(r as %s)" % t)))
            elif k == 4 and t in INTS:
                body.append("%s[%s] += (r as %s);" % (a, ix(), t))
            elif k == 5 and t in INTS:
                body.append("%s[%s]++;" % (a, ix()))
            elif k == 6:
                body.append("let s%d: %s[] = %s[..];" % (_, t, a))
                body.append("r = mix(r, %s);" % conv("s%d[%s]" % (_, ix())))
            elif k == 7:
                body.append("let u%d: %s[] = %s[%s..%s];" % (_, t, a, self.pick(["i", "j", "0"]), self.pick(["j", "i", str(n)])))
                body.append("r = mix(r, u%d.len);" % _)
                body.append("r = mix(r, %s);" % conv("u%d[%s]" % (_, self.pick(["0", "i", "j"]))))
            elif k == 8:
                body.append("for (let mut m: %s = i; m < j; m += %s) { r = mix(r, %s); }" % (it, int_lit(it, self.pick([1, 3])), conv("%s[m]" % a)))
            else:
                body.append("for (x in %s) { r = mix(r, %s); }" % (a, conv("x")))
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H0 = mix(H0, %s(TK));" % fname)

    def scn_divshift(self):
        fname = self.name("sdiv")
        body = ["let mut r: i64 = t;"]
        for _ in range(self.r.randint(3, 8)):
            t = self.pick(INTS)
            ev = edge_ints(t)
            x_tbl = self.table(ev, [])
            y_tbl = self.table([v for v in ev if v != 0 and not (SIGNED[t] and v == -1)] or [1], [0] + ([-1] if SIGNED[t] else []), arm=0.25)
            x, y = self.q(x_tbl, t), self.q(y_tbl, t)
            k = self.r.randint(0, 9)
            if k == 0 and SIGNED[t] and self.chance(0.5):   # MIN / -1 and MIN % -1: the dividend is the minimum, the divisor table brings -1 or 0
                xm = self.q(self.table([tmin(t), tmin(t), tmax(t), 5], []), t)
                body.append("r = mix(r, (%s %s %s) as i64);" % (xm, self.pick(["/", "%"]), y))
            elif k == 0:   # unguarded division: the divisor table may bring the trapping value
                body.append("r = mix(r, (%s %s %s) as i64);" % (x, self.pick(["/", "%"]), y))
            elif k == 1:
                body.append("r = mix(r, sel_div_%s_%s(%s, %s) as i64);" % (t, self.pick(["d", "r"]), x, y))
            elif k == 2:   # division by a constant (magic numbers)
                ds = [v for v in edge_ints(t) if v != 0 and not (SIGNED[t] and v == -1)] + [3, 5, 6, 7, 9, 10, 11, 13, 25, 100, 641, 1000, 65537]
                ds = [v for v in ds if tmin(t) <= v <= tmax(t)]
                body.append("r = mix(r, (%s %s %s) as i64);" % (x, self.pick(["/", "%"]), int_lit(t, self.pick(ds))))
            elif k in (3, 4):
                ct = self.pick(UNS)
                cnt_tbl = self.table([0, 1, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 100, 127, 128, 255], [])
                body.append("r = mix(r, (%s %s %s) as i64);" % (x, self.pick(["<<", ">>"]), self.q(cnt_tbl, ct) if tmax(ct) >= 255 else self.q(cnt_tbl, "u8")))
            elif k == 5:
                body.append("r = mix(r, (%s %s %s) as i64);" % (x, self.pick(["<<", ">>"]), int_lit(self.pick(UNS), self.pick([0, 1, 7, 8, 15, 16, 31, 32, 33, 63, 64, 65]))))
            elif k == 6:
                body.append("r = mix(r, ((-%s) as i64));" % x if SIGNED[t] else "r = mix(r, ((~%s) as i64));" % x)
            elif k == 7:
                body.append("r = mix(r, ((%s * %s) + (%s - %s)) as i64);" % (x, y, x, y))
            elif k == 8:   # narrowing and widening round trips
                ot = self.pick(INTS)
                body.append("r = mix(r, ((%s as %s) as i64));" % (x, ot))
            else:   # loop with a divisor that changes
                body.append("for (let mut k: i64 = 1; k < 6; k += 1) { r = mix(r, (%s / %s) as i64); }" % (x, int_lit(t, self.pick([v for v in (3, 5, 7, 9, 10) if v <= tmax(t)]))))
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H0 = mix(H0, %s(TK));" % fname)

    def scn_float(self):
        fname = self.name("sflt")
        body = ["let mut r: i64 = t;", "let z: f64 = FZ;", "let nan: f64 = z / z;", "let inf: f64 = 1.0 / z;", "let nz: f64 = -z;"]
        env = []
        for k in range(self.r.randint(3, 6)):
            ft = self.pick(FLOATS)
            tb = self.name("F")
            vals = [self.pick(FLT_EDGES) for _ in range(24)]
            self.decls.append("global %s: f64[24] = [%s];" % (tb, ", ".join(vals)))
            v = "f%d" % k
            if ft == "f64":
                body.append("let %s: f64 = %s[(TK - 1) %% 24];" % (v, tb))
            else:
                body.append("let %s: f32 = %s[(TK - 1) %% 24] as f32;" % (v, tb))
            env.append((v, ft))
        env += [("nan", "f64"), ("inf", "f64"), ("nz", "f64")]
        for _ in range(self.r.randint(3, 7)):
            ft = self.pick(FLOATS)
            e = self.expr(ft, env, 3)
            body.append("r = mix(r, %s);" % ("fk(%s)" % e if ft == "f64" else "fk32(%s)" % e))
        for _ in range(self.r.randint(2, 5)):   # float to integer, integer to float
            it = self.pick(INTS)
            ft = self.pick(FLOATS)
            fv = self.pick([n for n, vt in env if vt == ft] or ["f0"]) if any(vt == ft for _, vt in env) else self.lit(ft)
            body.append("r = mix(r, (%s as %s) as i64);" % (fv, it))
            iv = self.q(self.table(I64_EDGES, []), "i64")
            body.append("r = mix(r, fk((%s as %s) as f64));" % ("(%s as %s)" % (iv, it), ft))
        body.append("if (%s) { r = mix(r, 5); } else { r = mix(r, 6); }" % self.expr("bool", env, 2))
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H1 = mix(H1, %s(TK));" % fname)

    def scn_spill(self):
        """Many live values: n locals of mixed types, all alive across calls and a loop, all used at the end."""
        fname = self.name("sspill")
        n = self.pick([10, 14, 18, 24, 32, 40])
        helper = self.name("hsp")
        self.decls.append("fn %s(a: i64, b: i64) -> i64 { H2 = mix(H2, a); return a * 3 + b; }" % helper)
        body = ["let mut r: i64 = t;"]
        env = []
        tb = self.table(I64_EDGES, [])
        for k in range(n):
            vt = self.pick(SCALARS)
            v = "v%d" % k
            if vt in FLOATS:
                body.append("let mut %s: %s = (%s as %s);" % (v, vt, self.expr("i64", [("r", "i64")] + [(a, b) for a, b in env if b == "i64"], 1), vt))
            else:
                body.append("let mut %s: %s = %s;" % (v, vt, self.expr(vt, env + [("r", "i64")], 2)))
            env.append((v, vt))
        for rep in range(self.r.randint(1, 3)):
            body.append("r = %s(r, %s);" % (helper, self.q(tb)))
            for k in self.r.sample(range(n), min(n, 6)):
                v, vt = env[k]
                if vt in FLOATS:
                    body.append("%s = %s;" % (v, self.expr(vt, env, 2)))
                else:
                    body.append("%s = %s;" % (v, self.expr(vt, env, 2)))
        body.append("for (let mut k: i64 = 0; k < %d; k += 1) {" % self.r.randint(2, 5))
        for k in self.r.sample(range(n), min(n, 8)):
            v, vt = env[k]
            body.append("    %s = %s;" % (v, self.expr(vt, env, 1)))
        body.append("    r = %s(r, k);" % helper)
        body.append("}")
        parts = []
        for v, vt in env:
            parts.append("fk(%s)" % v if vt == "f64" else "fk32(%s)" % v if vt == "f32" else "(%s as i64)" % v)
        body.append("return r + %s + (%s);" % (" + ".join(parts[:len(parts) // 2]), " ^ ".join(parts[len(parts) // 2:])))
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H0 = mix(H0, %s(TK));" % fname)

    # structured control flow ------------------------------------------------------------------------
    def stmts(self, env, d, loops, fnname, helper):
        out = []
        for _ in range(self.r.randint(1, 3)):
            out += self.stmt(env, d, loops, fnname, helper)
        return out

    def stmt(self, env, d, loops, fnname, helper):
        r = self.r
        k = r.randint(0, 11) if d > 0 else r.randint(0, 3)
        acc = "acc"
        if k <= 1:
            t = self.pick(INTS)
            return ["%s = mix(%s, %s as i64);" % (acc, acc, self.expr(t, env, 2))]
        if k == 2:
            return ["%s = %s(%s, %s);" % (acc, helper, acc, self.expr("i64", env, 1))]
        if k == 3:
            v = self.pick([n for n, t in env if t == "i64"] or ["acc"])
            return ["%s = %s + %d;" % (v, v, r.randint(1, 9))]
        if k == 4:
            return ["if (%s) {" % self.expr("bool", env, 2)] + ["    " + s for s in self.stmts(env, d - 1, loops, fnname, helper)] + \
                   ["} else {"] + ["    " + s for s in self.stmts(env, d - 1, loops, fnname, helper)] + ["}"]
        if k in (5, 6):
            lv = self.name("lp")
            bound = self.pick([0, 1, 2, 3, 4, 5, 7])
            lt = self.pick(["i64", "i32", "u8", "i8", "u16", "u32", "u64", "i16"])
            kind = r.randint(0, 3)
            if kind == 3:
                lt = "u8"
            inner = self.stmts(env + [(lv, lt)], d - 1, loops + 1, fnname, helper)
            ex = []
            if r.random() < 0.6:
                ex.append("if (%s) { %s }" % (self.expr("bool", env + [(lv, lt)], 2), self.pick(["break;", "continue;", "break;", "return acc;" if loops >= 0 else "break;"])))
            if kind == 0:
                return ["for (let mut %s: %s = 0; %s < %s; %s += 1) {" % (lv, lt, lv, int_lit(lt, min(bound, tmax(lt))), lv)] + \
                       ["    " + s for s in (ex + inner)] + ["}"]
            if kind == 1:
                return ["let mut %s: %s = 0;" % (lv, lt), "while (%s < %s) {" % (lv, int_lit(lt, min(bound, tmax(lt)))), "    %s += 1;" % lv] + \
                       ["    " + s for s in (ex + inner)] + ["}"]
            if kind == 2:
                return ["let mut %s: %s = 0;" % (lv, lt), "do {", "    %s += 1;" % lv] + ["    " + s for s in (inner + ex)] + ["} while (%s < %s);" % (lv, int_lit(lt, min(max(bound, 1), tmax(lt))))]
            # a narrow counter that wraps: bounded by acc-based exit
            return ["let mut %s: u8 = %d;" % (lv, r.randint(240, 255)), "for (let mut %sc: i64 = 0; %sc < 9; %sc += 1) {" % (lv, lv, lv), "    %s += 5;" % lv] + \
                   ["    " + s for s in (["if (%s < 3) { acc = mix(acc, 77); continue; }" % lv] + inner + ex)] + ["}"]
        if k == 7:
            sv = self.expr("i32", env, 2)
            return ["switch (%s & 3) {" % sv, "    case 0:"] + ["        " + s for s in self.stmts(env, d - 1, loops, fnname, helper)] + ["        break;", "    case 1:",
                    "        acc = mix(acc, 1);", "        break;", "    case 2:", "    case 3:", "        acc = mix(acc, 2);", "        break;", "    default:", "        break;", "}"]
        if k == 8 and loops > 0:
            return ["if (%s) { %s }" % (self.expr("bool", env, 2), self.pick(["break;", "continue;"]))]
        if k == 9:
            return ["if (%s) { return mix(acc, %d); }" % (self.expr("bool", env, 2), r.randint(0, 99))]
        if k == 10:
            t = self.pick(INTS)
            nm = self.name("l")
            return ["let mut %s: %s = %s;" % (nm, t, self.expr(t, env, 2)), "acc = mix(acc, %s as i64);" % nm]
        return ["acc = mix(acc, %s);" % self.expr("i64", env, 2)]

    def scn_ctrl(self):
        fname = self.name("sctl")
        helper = self.name("hct")
        self.decls.append("fn %s(a: i64, b: i64) -> i64 { H3 = mix(H3, b); return mix(a, b + 1); }" % helper)
        env = [("acc", "i64"), ("t", "i64")]
        tb = self.table(I64_EDGES, [])
        body = ["let mut acc: i64 = %s;" % self.q(tb)]
        for _ in range(self.r.randint(1, 3)):
            body += self.stmts(env, 3, 0, fname, helper)
        body.append("return acc;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H1 = mix(H1, %s(TK));" % fname)

    def scn_recur(self):
        fname = self.name("srec")
        frame_arr = self.pick([0, 0, 8, 100, 500, 1500, 4000])
        kind = self.pick(["linear", "mutual", "tree", "linear_ret"])
        lim = self.depth
        # depth values: climb up to the limit and past it
        base = [max(0, lim - 8 + k) for k in range(12)]
        good = [v for v in base if v < lim - 3] or [1]
        bad = [v for v in base if v >= lim - 3] + [lim + 5, lim * 3, 100000]
        # ascending sequence: the first trap comes at the boundary
        seq = sorted(self.r.sample(good, min(len(good), 6)))
        seq += sorted(self.r.sample(bad, min(len(bad), 8)))
        seq = (seq + [0] * 24)[:24] if self.chance(0.8) else sorted([self.r.randint(0, lim + 4) for _ in range(24)])
        if self.calm:
            seq = [v for v in seq if v < lim - 3] + [0] * 24
            seq = seq[:24]
        tb = self.name("Q")
        self.decls.append("global %s: i64[24] = [%s];" % (tb, ", ".join(str(v) for v in seq)))
        fa = ("let mut buf: u8[%d];\n    buf[(n %% %d) as u32] = (n as u8);\n    let bb: i64 = buf[(n %% %d) as u32] as i64;" % (frame_arr, frame_arr, frame_arr)) if frame_arr else "let bb: i64 = n;"
        if kind in ("linear", "linear_ret"):
            self.decls.append("global G%s: i64 = 0;\nfn %s_r(n: i64, acc: i64) -> i64 {\n    %s\n    G%s += 1;\n    if (n <= 0) { return acc; }\n    %s\n}" % (
                fname, fname, fa, fname,
                "return %s_r(n - 1, acc + bb);" % fname if kind == "linear" else "let x: i64 = %s_r(n - 1, acc ^ bb); return x + n;" % fname))
        elif kind == "mutual":
            self.decls.append("global G%s: i64 = 0;" % fname)
            self.decls.append("fn %s_r(n: i64, acc: i64) -> i64 {\n    %s\n    G%s += 1;\n    if (n <= 0) { return acc; }\n    return %s_b(n - 1, acc + bb) + 1;\n}" % (fname, fa, fname, fname))
            self.decls.append("fn %s_b(n: i64, acc: i64) -> i64 {\n    G%s += 2;\n    if (n <= 0) { return acc; }\n    return %s_r(n - 1, acc ^ n);\n}" % (fname, fname, fname))
        else:
            self.decls.append("global G%s: i64 = 0;\nfn %s_r(n: i64, acc: i64) -> i64 {\n    %s\n    G%s += 1;\n    if (n <= 0) { return acc + 1; }\n    return %s_r(n - 1, acc + bb) + (n %% 7 == 0 ? %s_r(n - 1, acc) : 0);\n}" % (fname, fname, fa, fname, fname, fname))
            # tree recursion doubles work at every 7th level: bounded because the table sticks to small n for it
            pass
        # a function that recurses and then uses the result in an expression with a trap-capable operation
        self.decls.append("fn %s(t: i64) -> i64 {\n    let n: i64 = %s;\n    let mut r: i64 = %s_r(%s, t);\n    r = mix(r, G%s);\n    return r;\n}" % (
            fname, "%s[(TK - 1) %% 24]" % tb if kind != "tree" else "%s[(TK - 1) %% 24] %% 40" % tb, fname, "n", fname))
        self.tick.append("H2 = mix(H2, %s(TK));" % fname)

    def scn_frame(self):
        """Frames near the 32 KiB limit and array elements far from the frame base."""
        fname = self.name("sfrm")
        sizes = []
        total = 0
        limit = self.pick([2000, 5000, 9000, 20000, 30000, 32000])
        # element types: bytes, shorts, words, doubles
        n = 0
        decl = []
        arrs = []
        while total < limit and n < 5:
            et = self.pick(["u8", "i16", "i32", "i64", "f64", "u8"])
            sz = max(1, BITS[et] // 8)
            cnt = max(1, min((limit - total) // sz // self.r.randint(1, 3), 20000 // sz * 2))
            if cnt * sz + total > 32000:
                cnt = (32000 - total) // sz
            if cnt < 1:
                break
            nm = "b%d" % n
            decl.append("let mut %s: %s[%d];" % (nm, et, cnt))
            arrs.append((nm, et, cnt))
            total += cnt * sz
            n += 1
        tb = self.table(I64_EDGES, [])
        body = ["let mut r: i64 = t;"] + decl
        for nm, et, cnt in arrs:
            idxs = self.pick([[0, cnt - 1], [cnt // 2, cnt - 1, max(cnt - 2, 0)], [cnt - 1], [0]])
            for ix in idxs:
                val = ("(r as %s)" % et) if et in INTS else "((r % 1000) as f64)"
                body.append("%s[%d] = %s;" % (nm, ix, val))
            # variable index: from the table modulo the length, and one that can go past the end
            body.append("let i%s: i64 = %s;" % (nm, self.q(tb)))
            body.append("%s[(i%s %% %d + %d) %% %d] = %s;" % (nm, nm, cnt, cnt, cnt, ("(i%s as %s)" % (nm, et)) if et in INTS else "(i%s as f64)" % nm))
            for ix in idxs:
                body.append("r = mix(r, %s);" % (("%s[%d] as i64" % (nm, ix)) if et in INTS else "fk(%s[%d])" % (nm, ix)))
            body.append("r = mix(r, %s);" % (("%s[(i%s %% %d + %d) %% %d] as i64" % (nm, nm, cnt, cnt, cnt)) if et in INTS else "fk(%s[(i%s %% %d + %d) %% %d])" % (nm, nm, cnt, cnt, cnt)))
            if self.chance(0.4):
                body.append("r = mix(r, %s[(%s as u64) %% %d]%s);" % (nm, "r", cnt + (1 if self.chance(0.5) else 0), " as i64" if et in INTS else " as i64"))
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H2 = mix(H2, %s(TK));" % fname)
        # a frame this big at the default depth does not fit the native stack: lower the depth limit of the program so the JIT takes it
        self.depth_cap(max(1, 1500000 // max(total, 64)))

    def depth_cap(self, d):
        if d < self.depth:
            self.depth = d

    def scn_args(self):
        fname = self.name("sarg")
        # struct types
        sts = []
        for _ in range(self.r.randint(1, 3)):
            sn = self.name("S")
            fields = []
            for k in range(self.r.randint(1, 5)):
                fields.append(("f%d" % k, self.pick(["i8", "i16", "i32", "i64", "u8", "u32", "u64", "f32", "f64"] if self.chance(0.7) else ["i64", "i64", "f64"])))
            if self.chance(0.2):
                fields = [("f%d" % k, self.pick(["i64", "f64"])) for k in range(self.r.randint(5, 9))]
            self.decls.append("struct %s { %s }" % (sn, " ".join("%s: %s;" % f for f in fields)))
            sts.append((sn, fields))

        def sval(sn, fields, env):
            return "%s { %s }" % (sn, ", ".join("%s: %s" % (fn, self.expr(ft, env, 1)) for fn, ft in fields))

        def sfold(var, fields):
            return " ^ ".join(("fk(%s.%s as f64)" % (var, fn)) if ft in FLOATS else "(%s.%s as i64)" % (var, fn) for fn, ft in fields)
        # callee: many parameters
        params = []
        np_ = self.r.randint(6, 16)
        for k in range(np_):
            c = self.r.randint(0, 9)
            if c <= 4:
                params.append(("p%d" % k, self.pick(SCALARS), "s"))
            elif c <= 6:
                params.append(("p%d" % k, self.pick(sts), "st"))
            elif c == 7:
                params.append(("p%d" % k, self.pick(["u8", "i32", "i64", "f64", "i16"]), "sl"))
            else:
                params.append(("p%d" % k, self.pick(SCALARS), "s"))
        sig = []
        for nm, t, kind in params:
            sig.append("%s: %s" % (nm, t[0] if kind == "st" else (t + "[]" if kind == "sl" else t)))
        body = ["let mut r: i64 = 0;"]
        for nm, t, kind in params:
            if kind == "s":
                body.append("r = mix(r, %s);" % (("fk(%s as f64)" % nm) if t in FLOATS else "(%s as i64)" % nm))
            elif kind == "st":
                sn, fields = t
                body.append("r = mix(r, %s);" % sfold(nm, fields))
                f0 = fields[0]
                if f0[1] in INTS:
                    body.append("%s.%s = %s.%s + (1 as %s);" % (nm, f0[0], nm, f0[0], f0[1]))     # the callee changes its copy
                    body.append("r = mix(r, %s.%s as i64);" % (nm, f0[0]))
            else:
                body.append("r = mix(r, %s.len);" % nm)
                body.append("if (%s.len > 0) { r = mix(r, %s[%s.len - 1] %s); }" % (nm, nm, nm, "as i64" if t not in FLOATS else "as i64"))
                body.append("if (%s.len > 1) { %s[0] = (r as %s); }" % (nm, nm, t))
        body.append("return r;")
        callee = self.name("hargs")
        self.decls.append("fn %s(%s) -> i64 {\n    %s\n}" % (callee, ", ".join(sig), "\n    ".join(body)))
        # struct returning function
        sn, fields = sts[0]
        sret = self.name("hret")
        self.decls.append("fn %s(a: i64, b: %s) -> %s {\n    let mut o: %s = b;\n    %s\n    return o;\n}" % (
            sret, sn, sn, sn, ("o.%s = (a as %s);" % (fields[0][0], fields[0][1])) if fields[0][1] in INTS else "o.%s = (a as %s);" % (fields[0][0], fields[0][1])))
        # the caller: arrays to make slices from, with edge sub-ranges
        arrs = []
        body = ["let mut r: i64 = t;"]
        for nm, t, kind in params:
            if kind == "sl":
                an = self.name("a")
                cnt = self.pick([1, 2, 5, 9, 16])
                body.append("let mut %s: %s[%d];" % (an, t, cnt))
                body.append("%s[%d] = (%d as %s);" % (an, cnt - 1, self.r.randint(1, 99), t))
                arrs.append((an, cnt))
        env = [("r", "i64"), ("t", "i64")]
        args = []
        ai = 0
        tb = self.table(list(range(0, 3)), [])
        for nm, t, kind in params:
            if kind == "s":
                args.append(self.expr(t, env, 2))
            elif kind == "st":
                sn2, fl2 = t
                args.append(sval(sn2, fl2, env))
            else:
                an, cnt = arrs[ai]
                ai += 1
                lo = self.pick(["0", "0", "1"]) if cnt > 1 else "0"
                args.append("%s[%s..]" % (an, lo))
        # sometimes the arguments themselves are calls (nested, struct returns)
        body.append("r = mix(r, %s(%s));" % (callee, ", ".join(args)))
        body.append("let sv: %s = %s(r, %s);" % (sn, sret, sval(sn, fields, env)))
        body.append("r = mix(r, %s);" % sfold("sv", fields))
        for an, cnt in arrs:
            body.append("r = mix(r, %s[%d] as i64);" % (an, 0))
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H3 = mix(H3, %s(TK));" % fname)

    def scn_trapexpr(self):
        """Calls inside expressions that change globals before one of them traps (what happened before the trap is visible)."""
        fname = self.name("strp")
        n = self.r.randint(3, 5)
        fns = []
        tbs = []
        for k in range(n):
            f = self.name("c")
            fns.append(f)
            good = [1, 2, 3, 5, 7, 10, 100]
            tb = self.table(good, [0, -1], arm=0.5)
            tbs.append(tb)
            kind = self.r.randint(0, 4)
            if kind == 0:
                b = "H1 = mix(H1, x);\n    return 1000 / (x + %s);" % self.pick(["0", "-3", "1"])
            elif kind == 1:
                b = "H1 = mix(H1, x + 1);\n    let a: i32[4];\n    return a[(x % 6) as u64] as i64 + x;"
            elif kind == 2:
                b = "H1 = mix(H1, x * 3);\n    return x %% (x - %s);" % self.pick(["1", "2", "7"])
            elif kind == 3:
                b = "H1 = mix(H1, x - 1);\n    return x * 2;"
            else:
                b = "H1 = mix(H1, 5);\n    return x ^ 9;"
            self.decls.append("fn %s(x: i64) -> i64 {\n    %s\n}" % (f, b))
        ex = "%s(%s)" % (fns[0], self.q(tbs[0]))
        for k in range(1, n):
            ex = "%s %s %s(%s)" % (ex, self.pick(["+", "-", "*", "^", "|"]), fns[k], "%s %s %s" % (self.q(tbs[k]), self.pick(["+", "-"]), ex if self.chance(0.3) else "1"))
            if self.chance(0.4):
                ex = "(%s)" % ex
        body = ["let mut r: i64 = t;", "r = mix(r, %s);" % ex,
                "let q: i64 = (%s) ? %s : %s;" % ("%s > 3" % self.q(tbs[0]), "%s(%s)" % (fns[-1], self.q(tbs[-1])), "%s(%s)" % (fns[0], self.q(tbs[1 % n]))),
                "r = mix(r, q);", "return r;"]
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H2 = mix(H2, %s(TK));" % fname)

    def scn_throw(self):
        fname = self.name("sthr")
        th = self.name("th")
        mid = self.name("mid")
        tb = self.table([0, 1, 2, 3, 4], [9, 10, 11], arm=0.7)
        tz = self.table([1, 2, 3], [0], arm=0.3)
        self.decls.append("fn %s(x: i64) -> i64 {\n    defer H3 = mix(H3, 100 + x);\n    if (x > 3) { throw x * 2; }\n    if (x == 3) { return 100 / (x - 3 + %s); }\n    return x;\n}" % (th, self.q(tz)))
        self.decls.append("fn %s(x: i64) -> i64 {\n    defer H3 = mix(H3, 200 + x);\n    let mut k: i64 = 0;\n    while (k < 2) { defer H3 = mix(H3, k); k += 1; }\n    return %s(x) + 1;\n}" % (mid, th))
        body = ["let mut r: i64 = t;", "try { r = mix(r, %s(%s)); } catch (e) { r = mix(r, e + 1000); }" % (mid, self.q(tb)),
                "try { try { r = mix(r, %s(%s + 5)); } catch (e) { throw e + 1; } } catch (e2) { r = mix(r, e2); }" % (mid, self.q(tb)),
                "for (let mut k: i64 = 0; k < 4; k += 1) { try { if (k == %s %% 4) { throw k; } r = mix(r, k); } catch (e) { r = mix(r, e * 7); continue; } }" % self.q(tb),
                "return r;"]
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H3 = mix(H3, %s(TK));" % fname)

    def scn_budget(self):
        """Loops and calls that spend the tick budget (set low for the program with //@budget) in a place of every kind."""
        fname = self.name("sbud")
        helper = self.name("hbd")
        kind = self.r.randint(0, 6)
        self.decls.append("global G%s: i64 = 0;" % fname)
        g = "G" + fname
        self.decls.append("fn %s(a: i64) -> i64 { %s += 1; return a + %s; }" % (helper, g, "rnd(3)" if self.chance(0.4) else "1"))
        tb = self.table(list(range(0, 40)), [], arm=0)
        body = ["let mut r: i64 = t;", "let n: i64 = %s;" % self.q(tb)]
        body.append("if (t < %d) { return mix(r, n + %s); }" % (self.r.randint(2, 22), g))   # quiet until the armed tick
        if kind == 0:
            body.append("while (true) { %s += 1; r = r + %s(1); if (r < -1000000) { break; } }" % (g, helper))
        elif kind == 1:
            body.append("for (let mut i: i64 = 0; i < 1000000; i += 1) { for (let mut j: i64 = 0; j < n; j += 1) { %s += j; if (j > 20) { break; } } }" % g)
        elif kind == 2:
            body.append("let mut k: i64 = 0; do { k += 1; r = r + (k %% 7 == 0 ? %s(k) : 1); %s += 1; } while (k >= 0);" % (helper, g))
        elif kind == 3:
            body.append("while (n >= 0) { r = r + rnd(100) + pget(r %% 160, 3); %s += 1; }" % g)
        elif kind == 4:
            body.append("r = r + (%s(1) + %s(2)) * (%s(3) + %s(4));" % (helper, helper, helper, helper))
            body.append("while (r != 12345) { r = r + %s(n); %s += 2; }" % (helper, g))
        elif kind == 5:
            body.append("let mut a: i64 = 0; for (let mut i: i64 = 0; i < 100000; i += 1) { a += %s(i) * (i & 3); r = mix(r, a); if (a < 0) { return r; } }" % helper)
        else:
            body.append("let mut x: i64 = n; while (x < 1000000) { switch (x & 3) { case 0: x += 1; break; case 1: x += %s(1); break; default: x += 2; break; } %s += 1; }" % (helper, g))
        body.append("return r + %s;" % g)
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H0 = mix(H0, %s(TK));" % fname)
        # the budget: random, small, so it runs out in different places (the program's earlier scenarios decide where)
        self.budget = self.pick([6000, 12000, 25000, 60000, 150000, 400000])

    def scn_rand(self):
        fname = self.name("srnd")
        env = []
        body = ["let mut r: i64 = t;"]
        for k in range(self.r.randint(4, 10)):
            vt = self.pick(SCALARS)
            v = "x%d" % k
            if vt in INTS:
                tb = self.table(edge_ints(vt) if vt != "i64" else I64_EDGES, [])
                body.append("let mut %s: %s = %s;" % (v, vt, self.q(tb, vt)))
            else:
                body.append("let mut %s: %s = ((%s as f64) * 0.37) as %s;" % (v, vt, self.q(self.table(I64_EDGES, []), "i64"), vt))
            env.append((v, vt))
        for _ in range(self.r.randint(3, 8)):
            vt = self.pick(SCALARS)
            e = self.expr(vt, env, self.r.randint(2, 4))
            cand = [n for n, t2 in env if t2 == vt]
            if cand and self.chance(0.5):
                body.append("%s = %s;" % (self.pick(cand), e))
            body.append("r = mix(r, %s);" % (("fk(%s)" % e) if vt == "f64" else ("fk32(%s)" % e) if vt == "f32" else ("(%s ? 1 : 0)" % e) if vt == "bool" else "(%s as i64)" % e))
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H1 = mix(H1, %s(TK));" % fname)


    def scn_cond(self):
        """Conditions as branches: compare and branch on ints of every width, unsigned and signed edges, floats with NaN, && and ||."""
        fname = self.name("scnd")
        env = []
        body = ["let mut r: i64 = t;", "let z: f64 = FZ;", "let nan: f64 = z / z;"]
        for k in range(self.r.randint(3, 7)):
            vt = self.pick(SCALARS)
            v = "c%d" % k
            if vt in INTS:
                tb = self.table(edge_ints(vt) if vt != "i64" else I64_EDGES, [])
                body.append("let mut %s: %s = %s;" % (v, vt, self.q(tb, vt)))
            else:
                tb = self.name("F")
                self.decls.append("global %s: f64[24] = [%s];" % (tb, ", ".join(self.pick(FLT_EDGES) for _ in range(24))))
                body.append("let mut %s: %s = %s[(TK - 1) %% 24] as %s;" % (v, vt, tb, vt) if vt == "f32" else "let mut %s: f64 = %s[(TK - 1) %% 24];" % (v, tb))
            env.append((v, vt))
        env.append(("nan", "f64"))
        for k in range(self.r.randint(4, 9)):
            c = self.expr("bool", env, 3)
            m = self.r.randint(0, 6)
            if m == 0:
                body.append("if (%s) { r = mix(r, %d); } else { r = mix(r, %d); }" % (c, k, -k))
            elif m == 1:
                body.append("if (%s) { r = mix(r, 1); } else if (%s) { r = mix(r, 2); } else if (%s) { r = mix(r, 3); }" % (c, self.expr("bool", env, 2), self.expr("bool", env, 2)))
            elif m == 2:
                body.append("let mut w%d: i64 = 0;\n    while (w%d < 5 && %s) { w%d += 1; r = mix(r, w%d); }" % (k, k, c, k, k))
            elif m == 3:
                body.append("r = mix(r, (%s) ? %s : %s);" % (c, self.expr("i64", env, 1), self.expr("i64", env, 1)))
            elif m == 4:
                body.append("if (!(%s) || (%s)) { r = mix(r, 9); }" % (c, self.expr("bool", env, 2)))
            elif m == 5:
                lt = self.pick(["u8", "i8", "u16", "i16", "u32", "i32", "i64", "u64"])
                lo = self.pick([v for v in (tmax(lt) - 3, tmax(lt) - 1, tmin(lt), 0, tmin(lt) + 2) if tmin(lt) <= v <= tmax(lt)])
                body.append("for (let mut j%d: %s = %s; j%d < %s && %s; j%d += %s) { r = mix(r, j%d as i64); if (r == 7) { break; } }" % (
                    k, lt, int_lit(lt, lo), k, int_lit(lt, min(tmax(lt), lo + 6 if lo < tmax(lt) - 6 else tmax(lt))), c, k, int_lit(lt, 1), k))
            else:
                body.append("do { r = mix(r, %d); } while (%s && r != 5);" % (k, c))
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H1 = mix(H1, %s(TK));" % fname)

    def scn_alias(self):
        """Stores and loads of the same element through different names (array, whole view, sub-view), loop-carried dependences."""
        fname = self.name("sals")
        et = self.pick(["i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64"])
        n = self.pick([4, 8, 16, 17])
        a = self.name("AL")
        self.decls.append("global %s: %s[%d];" % (a, et, n))
        good = list(range(0, n))
        tb1, tb2, tb3 = [self.table(good, [n, -1, n + 5], arm=0.3) for _ in range(3)]
        body = ["let mut r: i64 = t;",
                "for (let mut k: i64 = 0; k < %d; k += 1) { %s[k] = (k * 3 + t) as %s; }" % (n, a, et),
                "let i: i64 = %s;" % self.q(tb1), "let j: i64 = %s;" % self.q(tb2), "let m: i64 = %s;" % self.q(tb3),
                "let v1: %s[] = %s[..];" % (et, a),
                "let lo: i64 = (i < j) ? i : j;", "let hi: i64 = (i < j) ? j : i;",
                "let v2: %s[] = %s[lo..hi];" % (et, a)]
        for _ in range(self.r.randint(3, 8)):
            m = self.r.randint(0, 9)
            val = "(r as %s)" % et
            if m == 0:
                body.append("%s[i] = %s; r = mix(r, v1[j] as i64);" % (a, val))
            elif m == 1:
                body.append("v1[i] = %s; r = mix(r, %s[j] as i64);" % (val, a))
            elif m == 2:
                body.append("if (v2.len > 0) { v2[0] = %s; r = mix(r, %s[lo] as i64); }" % (val, a))
            elif m == 3:
                body.append("%s[i] += %s[j];" % (a, a))
            elif m == 4:
                body.append("let tmp%d: %s = %s[i]; %s[i] = %s[j]; %s[j] = tmp%d; r = mix(r, %s[i] as i64);" % (_, et, a, a, a, a, _, a))
            elif m == 5:
                body.append("for (let mut k: i64 = 1; k < %d; k += 1) { %s[k] = %s[k - 1] + (1 as %s); } r = mix(r, %s[m] as i64);" % (n, a, a, et, a))
            elif m == 6:
                body.append("for (let mut k: i64 = %d; k > 0; k -= 1) { v1[k - 1] = v1[k] ^ (k as %s); } r = mix(r, v1[m] as i64);" % (n - 1, et))
            elif m == 7:
                body.append("v1[i]++; v1[j]--; r = mix(r, %s[i] as i64 - %s[j] as i64);" % (a, a))
            elif m == 8:
                body.append("%s[i] = %s[j] + %s[m]; %s[j] = %s[i] * %s[m]; r = mix(r, %s[i] as i64 + %s[j] as i64);" % (a, a, a, a, a, a, a, a))
            else:
                body.append("let s%d: %s[] = v1[m..]; if (s%d.len > 0) { r = mix(r, s%d[0] as i64); s%d[0] = (r as %s); r = mix(r, %s[m] as i64); }" % (_, et, _, _, _, et, a))
        body.append("for (x in %s) { r = mix(r, x as i64); }" % a)
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H2 = mix(H2, %s(TK));" % fname)

    def scn_copy(self):
        """Value semantics: struct and array copies, by-value parameters changed by the callee, arrays of structs, nested structs."""
        fname = self.name("scpy")
        inn, st = self.name("IN"), self.name("CS")
        self.decls.append("struct %s { p: i16; q: u8; }" % inn)
        ft = [("a", self.pick(["i8", "u8", "i16"])), ("b", self.pick(["i64", "u64", "i32"])), ("d", self.pick(FLOATS))]
        ct = self.pick(["u16", "i32", "u8"])
        self.decls.append("struct %s { %s c: %s[3]; n: %s; }" % (st, " ".join("%s: %s;" % f for f in ft), ct, inn))
        fn_mod = self.name("hmod")
        self.decls.append("fn %s(s: %s, k: i64) -> %s {\n    s.a += (k as %s);\n    s.c[1] = (k as %s);\n    s.n.q += (k as u8);\n    s.d = s.d * s.d;\n    return s;\n}" % (
            fn_mod, st, st, ft[0][1], ct))
        tb = self.table(I64_EDGES, [])
        body = ["let mut r: i64 = t;", "let k: i64 = %s;" % self.q(tb),
                "let mut s: %s;" % st,
                "s.a = (k as %s); s.b = ((k * 7) as %s); s.d = (k as %s); s.c[0] = (k as %s); s.c[1] = (k as %s); s.c[2] = (k as %s); s.n = %s { p: (k as i16), q: (k as u8) };" % (
                    ft[0][1], ft[1][1], ft[2][1], ct, ct, ct, inn),
                "let mut u: %s = s;" % st,
                "u.a += (1 as %s); u.c[1] += (5 as %s); u.n.q += (100 as u8); u.n.p -= (3 as i16);" % (ft[0][1], ct),
                "let w: %s = %s(s, k);" % (st, fn_mod),
                "let sa: %s[2] = [s, u];" % st,
                "let mut e: %s = sa[k %% 2 == 0 ? 0 : 1];" % st,
                "e.b = e.b + (1 as %s);" % ft[1][1],
                "let mut arr: i32[4] = [1, 2, 3, 4];", "let mut arr2: i32[4] = arr;", "arr2[(k & 3) as u8] = 77;"]
        def fold(v):
            return "r = mix(r, (%s.a as i64) ^ (%s.b as i64) ^ (%s.c[0] as i64) ^ (%s.c[1] as i64) ^ (%s.c[2] as i64) ^ (%s.n.q as i64) ^ (%s.n.p as i64) ^ fk(%s.d as f64));" % ((v,) * 8)
        for v in ("s", "u", "w", "e"):
            body.append(fold(v))
        body.append("r = mix(r, (sa[0].a as i64) ^ (sa[1].a as i64) ^ (arr[0] as i64) ^ (arr[1] as i64) ^ (arr2[0] as i64) ^ (arr2[1] as i64) ^ (arr[2] as i64) ^ (arr2[2] as i64) ^ (arr[3] as i64) ^ (arr2[3] as i64));")
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H3 = mix(H3, %s(TK));" % fname)

    def scn_narrow(self):
        """Narrow globals, struct fields and elements: compound assignment, ++/--, wrap at the width, division assignment."""
        fname = self.name("snar")
        sn = self.name("NS")
        fields = [("a", "u8"), ("b", "i8"), ("c", "u16"), ("d", "i16"), ("e", "u32"), ("f", "i32"), ("g", "u64"), ("h", "i64")]
        self.decls.append("struct %s { %s }" % (sn, " ".join("%s: %s;" % f for f in fields)))
        gs = self.name("GS")
        self.decls.append("global %s: %s;" % (gs, sn))
        gl = {}
        for t in INTS:
            nm = self.name("GN")
            gl[t] = nm
            self.decls.append("global %s: %s = %s;" % (nm, t, str(self.pick([v for v in edge_ints(t) if v != tmin(t) or t != "i64"]))
                                                       if t != "u64" else str(self.pick([0, 1, 255, 2 ** 40]))))
        tb = self.table(I64_EDGES, [])
        tz = self.table([1, 2, 3, 5, 7, 100], [0], arm=0.2)
        body = ["let mut r: i64 = t;", "let x: i64 = %s;" % self.q(tb)]
        targets = [("%s.%s" % (gs, f), ft) for f, ft in fields] + [(gl[t], t) for t in INTS]
        for _ in range(self.r.randint(5, 12)):
            tg, tt = self.pick(targets)
            m = self.r.randint(0, 7)
            if m == 0:
                body.append("%s += (x as %s);" % (tg, tt))
            elif m == 1:
                body.append("%s -= (x as %s);" % (tg, tt))
            elif m == 2:
                body.append("%s *= (x as %s);" % (tg, tt))
            elif m == 3:
                body.append("%s++;" % tg)
            elif m == 4:
                body.append("%s--;" % tg)
            elif m == 5:
                body.append("%s = (x as %s);" % (tg, tt))
            elif m == 6:   # divide-assign by a safe divisor (never 0, never -1)
                body.append("%s /= (%s as %s);" % (tg, self.q(tz), tt))
            else:
                body.append("%s %%= ((x & 7) as %s) + (3 as %s);" % (tg, tt, tt))
            body.append("r = mix(r, %s as i64);" % tg)
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H0 = mix(H0, %s(TK));" % fname)

    def scn_native(self):
        """Natives (drawing, saves, random numbers) with edge arguments, with many values live across the calls."""
        fname = self.name("snat")
        tb = self.table(I64_EDGES, [])
        body = ["let mut r: i64 = t;", "let x: i64 = %s;" % self.q(tb)]
        live = []
        for k in range(self.r.randint(4, 12)):
            vt = self.pick(["i64", "i32", "u8", "f64", "f32", "u64", "i16"])
            v = "n%d" % k
            body.append("let mut %s: %s = %s;" % (v, vt, self.expr(vt, [("x", "i64")], 1)))
            live.append((v, vt))
        for _ in range(self.r.randint(3, 7)):
            m = self.r.randint(0, 11)
            if m == 0:
                body.append("pset(x, x >> 3, %s);" % self.pick(["x", "3", "r"]))
            elif m == 1:
                body.append("rect(x >> 40, x, %s, r);" % self.pick(["5", "x", "30"]))
            elif m == 2:
                body.append("line(x, 0 - x, 20, %s);" % self.pick(["x", "-3"]))
            elif m == 3:
                body.append("circ(x, 70, %s);" % self.pick(["x", "9", "-5", "99999"]))
            elif m == 4:
                body.append("r = mix(r, pget(x, x >> 2));")
            elif m == 5:
                body.append("cursor(x, 7); text(\"EDGE %d\"); r = mix(r, textw(\"MMM\"));" % self.r.randint(0, 9))
            elif m == 6:
                body.append("save(x, r); r = mix(r, load(x));")
            elif m == 7:
                body.append("r = mix(r, rnd(x));")
            elif m == 8:
                body.append("color(x); cls(x); pal(x, r);")
            elif m == 9:
                body.append("r = mix(r, num(x));")
            elif m == 10:
                body.append("camera(x, r); r = mix(r, btn(x) ? 1 : 0);")
            else:
                body.append("r = mix(r, frame() + (btnp(x & 15) ? 1 : 0));")
            # a live value changes between calls
            v, vt = self.pick(live)
            body.append("%s = %s;" % (v, self.expr(vt, live + [("r", "i64")], 1)))
        parts = [("fk(%s as f64)" % v) if vt in FLOATS else "(%s as i64)" % v for v, vt in live]
        body.append("return r + %s;" % " + ".join(parts))
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H3 = mix(H3, %s(TK));" % fname)

    def scn_list(self):
        """Bounded lists: push, pop, insert, remove, remove_swap, indexing and views at the edges of length and capacity."""
        fname = self.name("slst")
        sn = self.name("LS")
        self.decls.append("struct %s { x: i32; y: u8; }" % sn)
        cap = self.pick([1, 2, 3, 8, 9])
        gl = self.name("GL")
        self.decls.append("global %s: %s[..%d];" % (gl, sn, cap))
        tb = self.table(list(range(0, cap)), [cap, cap + 1, -1], arm=0.5)
        ta = self.table(list(range(0, 3)), [])
        body = ["let mut r: i64 = t;", "let i: i64 = %s;" % self.q(tb), "let a: i64 = %s;" % self.q(ta)]
        for _ in range(self.r.randint(3, 8)):
            m = self.r.randint(0, 9)
            if m <= 1:
                body.append("if (%s.len < cap(%s)) { %s.push(%s { x: (r as i32), y: (a as u8) }); }" % (gl, gl, gl, sn))
            elif m == 2:
                body.append("if (%s.len > 0) { let p%d: %s = pop(%s); r = mix(r, (p%d.x as i64) + (p%d.y as i64)); }" % (gl, _, sn, gl, _, _))
            elif m == 3:
                body.append("if (%s.len < cap(%s)) { %s.insert(a %% (%s.len + 1), %s { x: (a as i32), y: 9 as u8 }); }" % (gl, gl, gl, gl, sn))
            elif m == 4:
                body.append("if (%s.len > 0) { %s.remove(a %% %s.len); }" % (gl, gl, gl))
            elif m == 5:
                body.append("if (%s.len > 0) { %s.remove_swap(a %% %s.len); }" % (gl, gl, gl))
            elif m == 6:
                body.append(("if (i < %s.len) { " % gl if self.calm else "") + "r = mix(r, (%s[i].x as i64) + (%s[i].y as i64));" % (gl, gl) + (" }" if self.calm else ""))   # past len: trap
            elif m == 7:
                body.append("for (p in %s) { r = mix(r, p.x as i64); }" % gl)
            elif m == 8:
                body.append("let v%d: %s[] = %s[..]; r = mix(r, v%d.len);" % (_, sn, gl, _))
            else:
                body.append("%s.push(%s { x: 1, y: 2 as u8 });" % (gl, sn) if self.chance(0.3) else "r = mix(r, %s.len + cap(%s));" % (gl, gl))
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H1 = mix(H1, %s(TK));" % fname)


    def scn_tval(self):
        """Maps whose values are texts (`map[u32]string`, `map[string]string`): texts of every length put, replaced, copied from another entry
        of the same map, read through `get` and `m[k]`, walked, removed; a text held across a rewrite and a growth. The inputs come from tables, so
        a later tick may read a key that is not there (a trap), or put a key over 255 bytes."""
        fname = self.name("stv")
        mn, mw, bf = self.name("TVN"), self.name("TVW"), self.name("TVB")
        self.decls.append("global %s: map[u32]string;" % mn)
        self.decls.append("global %s: map[string]string;" % mw)
        self.decls.append("global %s: u8[..300];" % bf)
        fl = self.name("tvfill")
        self.decls.append("fn %s(n: i64, seed: i64) {\n    clear(%s);\n    for (let mut i: i64 = 0; i < n; i += 1) { push(%s, 97 + ((seed * 7 + i * 3) %% 26) as u8); }\n}" % (fl, bf, bf))
        th, mc = self.name("tvh"), self.name("TVC")
        self.decls.append("global %s: map[u32]string;" % mc)
        self.decls.append("fn %s(x: u8[]) -> i64 { let mut h: i64 = len(x); for (c in x) { h = h * 31 + c as i64; } return h; }" % th)
        ma, mk, fa = self.name("TVA"), self.name("TVK"), self.name("tvaside")
        self.decls.append("global %s: map[u32]string;" % ma)
        self.decls.append("global %s: map[string]string;" % mk)
        # Force one compaction move between reading a text view and using it as the source of a set (fault 20: LF_TextValNoAside)
        # and as the key of a put (fault 14: LF_TextNoAside). Both maps hold two 64-byte letter blocks so the second compaction
        # overwrites the held 14-byte view inside the spare block unless the store copies it aside first.
        self.decls.append("\n".join([
            "fn %s(t: i64) -> i64 {" % fa,
            "    if (t != 1) { return 0; }",
            "    %s[0] = \"0123456789abcd\";" % ma,
            "    %s[0] = \"%s\";" % (ma, "h" * 50),
            "    %s[0] = \"0123456789abcd\";" % ma,
            "    let hv = %s[0];" % ma,
            "    %s[0] = \"%s\";" % (ma, "Z" * 14),
            "    %s[0] = \"%s\";" % (ma, "Z" * 14),
            "    %s[0] = \"%s\";" % (ma, "Z" * 14),
            "    %s[0] = \"%s\";" % (ma, "Z" * 14),
            "    %s[1] = \"%s\";" % (ma, "q" * 37),
            "    %s[1] = \"\";" % ma,
            "    %s[2] = hv;" % ma,
            "    let mut r: i64 = %s(%s[2]) + (%s[2] == \"0123456789abcd\" ? 1 : 2);" % (th, ma, ma),
            "    %s[\"a\"] = \"0123456789abcd\";" % mk,
            "    %s[\"a\"] = \"%s\";" % (mk, "h" * 49),
            "    %s[\"a\"] = \"0123456789abcd\";" % mk,
            "    let hk = %s[\"a\"];" % mk,
            "    %s[\"a\"] = \"%s\";" % (mk, "Z" * 14),
            "    %s[\"a\"] = \"%s\";" % (mk, "Z" * 14),
            "    %s[\"a\"] = \"%s\";" % (mk, "Z" * 14),
            "    %s[\"a\"] = \"%s\";" % (mk, "Z" * 14),
            "    %s[\"b\"] = \"%s\";" % (mk, "q" * 35),
            "    %s[\"b\"] = \"\";" % mk,
            "    %s[hk] = \"v\";" % mk,
            "    return mix(r, %s(get(%s, \"0123456789abcd\", \"miss\")) + (has(%s, \"0123456789abcd\") ? 3 : 4));" % (th, mk, mk),
            "}",
        ]))
        ta = self.table([0, 0, 1, 2], [3, 9, 300], arm=0.3)        # where a part starts (past the text: a trap)
        tb = self.table([2, 3, 8, 9], [0, 1, 301], arm=0.3)        # where it ends (before the start, past the text: a trap)
        words = ["a", "cat", "abcdefgh", "abcdefghi", "Romi", "", "dog"]
        tk = self.table(list(range(0, 6)), [7, 8, 9], arm=0.4)      # keys: past 5 they are not there
        tl = self.table([0, 1, 8, 9, 15, 16, 17, 40, 100, 255, 300], [301], arm=0.3)   # lengths (301 does not fit the buffer: the push traps)
        body = ["let mut r: i64 = mix(t, %s(t));" % fa, "let k: u32 = (%s) as u32;" % self.q(tk), "let n: i64 = %s;" % self.q(tl), "let w: u8[] = %s;" % self.pick(['"%s"' % x for x in words])]
        for j in range(self.r.randint(4, 9)):
            m = self.r.randint(0, 10)
            if m <= 1:
                body.append("%s(n, t + %d); %s[k] = %s[..]; clear(%s);" % (fl, j, mn, bf, bf))
            elif m == 2:
                body.append("%s(n, t); %s[w] = %s[..]; %s[%s] = %s[w];" % (fl, mw, bf, mw, self.pick(['"%s"' % x for x in words]), mw))
            elif m == 3:
                body.append("if (has(%s, k)) { r = mix(r, len(%s[k]) + (len(%s[k]) > 0 ? %s[k][0] as i64 : 0)); }" % (mn, mn, mn, mn))
            elif m == 4:
                body.append("r = mix(r, len(get(%s, k, \"dflt\")));" % mn)
            elif m == 5:
                body.append("if (has(%s, k) && has(%s, k + 1)) { %s[k] = %s[k + 1]; }" % (mn, mn, mn, mn))
            elif m == 6:
                body.append("remove(%s, k);" % mn)
            elif m == 7:
                body.append("for (q in %s) { r = mix(r, len(%s[q])); }" % (mn, mn))
            elif m == 8:
                body.append("if (len(%s) > 0) { let held = get(%s, k, \"zz\"); %s(300, t); for (let mut i: u32 = 100; i < 140; i += 1) { %s[i] = %s[..]; } for (c in held) { r = mix(r, c as i64); } clear(%s); }" % (mn, mn, fl, mn, bf, bf))
            elif m == 9:
                body.append("r = mix(r, len(%s[k]));" % mn)       # a key that is not there traps
            else:
                body.append("if (t %% 7 == 0) { clear(%s); }" % mn)
        # the letters themselves (not only lengths), parts of a text, a text made of its own part, copies of whole maps, words as keys
        for j in range(self.r.randint(2, 6)):
            m = self.r.randint(0, 13)
            lit = self.pick(['"%s"' % x for x in words])
            if m == 0:
                body.append("for (q in %s) { r = mix(r, %s(%s[q]) + q as i64); }" % (mn, th, mn))
            elif m == 1:
                body.append("for (q in %s) { r = mix(r, %s(%s[q]) + %s(q)); }" % (mw, th, mw, th))
            elif m == 2:
                body.append("if (has(%s, k)) { r = mix(r, %s(%s[k][%s..%s])); }" % (mn, th, mn, self.q(ta), self.q(tb)))   # a part past the text traps
            elif m == 3:
                body.append("if (has(%s, k) && len(%s[k]) > 0) { %s[k] = %s[k][1..]; r = mix(r, %s(%s[k])); }" % (mn, mn, mn, mn, th, mn))
            elif m == 4:
                body.append("%s = %s; r = mix(r, len(%s)); for (q in %s) { r = mix(r, %s(%s[q])); }" % (mc, mn, mc, mc, th, mc))
            elif m == 5:
                body.append("%s = %s; %s = %s;" % (mn, mc, mn, mn))
            elif m == 6:
                body.append("%s(n, t + %d); %s[%s] = %s[..]; %s[%s[..%s]] = %s; clear(%s);" % (fl, j, mw, lit, bf, mw, bf, self.q(ta), lit, bf))
            elif m == 7:
                body.append("if (has(%s, w)) { %s[w] = %s[w]; r = mix(r, %s(%s[w]) + (%s[w] == %s ? 1 : 2)); }" % (mw, mw, mw, th, mw, mw, lit))
            elif m == 8:
                body.append("remove(%s, %s); r = mix(r, len(%s));" % (mw, lit, mw))
            elif m == 9:
                body.append("r = mix(r, %s(get(%s, k, get(%s, %s, w))) + (get(%s, k, w) == get(%s, k + 1, %s) ? 5 : 6));" % (th, mn, mw, lit, mn, mn, lit))
            elif m == 10:
                body.append("if (has(%s, k)) { let held = %s[k]; let part = held[%s..]; %s(n, t); %s[k] = %s[..]; %s[k + 50] = part; %s[w] = held; r = mix(r, %s(%s[k + 50]) + %s(%s[w]) + %s(%s[k])); clear(%s); }"
                            % (mn, mn, self.pick(["0", "1", "len(held)"]), fl, mn, bf, mn, mw, th, mn, th, mw, th, mn, bf))
            elif m == 11:
                body.append("if (has(%s, k) && has(%s, w)) { %s[w] = %s[k]; %s[k] = %s[w]; %s[k + 1] = %s[k]; r = mix(r, (%s[k] == %s[w] ? 3 : 4) + (%s[k + 1] != %s[k] ? 10 : 20)); }"
                            % (mn, mw, mw, mn, mn, mw, mn, mn, mn, mw, mn, mn))
            elif m == 12:
                body.append("reserve(%s, %d); if (t %% 5 == 0) { clear(%s); }" % (mn, self.pick([1, 40, 500]), mw))
            else:
                body.append("for (q in %s) { if (len(%s[q]) %% 2 == 1) { %s[q] = %s; } else { %s[q] = %s[q][..len(%s[q]) / 2]; } }" % (mw, mw, mw, lit, mw, mw, mw))
        body.append("return r + len(%s) + len(%s);" % (mn, mw))
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H1 = mix(H1, %s(TK));" % fname)

    def scn_match(self):
        """match on integers (guards, big literals), on bool and on an enum (an enum value outside its variants runs off the end of the match)."""
        fname = self.name("smat")
        en = self.name("EN")
        bt = self.pick(["i32", "i64", "u8", "i16", "u16"])
        vals = [0] + sorted(self.r.sample(range(1, min(tmax(bt), 100) + 1), 3))
        names = ["A", "B", "C", "D"]
        self.decls.append("enum %s : %s { %s }" % (en, bt, ", ".join("%s = %d" % (n, v) for n, v in zip(names, vals))))
        ev = self.name("EV")
        self.decls.append("global %s: %s[4] = [%s];" % (ev, en, ", ".join("%s::%s" % (en, n) for n in names)))
        ef = self.name("hef")
        self.decls.append("fn %s(d: %s) -> i64 {\n    match (d) {\n%s\n    }\n}" % (
            ef, en, ",\n".join("        %s::%s => { return %d; }" % (en, n, 10 * (k + 1)) for k, n in enumerate(names))))
        tb = self.table(list(range(0, 4)), [], arm=0)
        tc = self.table([0], [1, 2], arm=0.5)   # 0: leave the enum alone, 1 and 2: corrupt it
        mm = self.name("hmm")
        lits = self.r.sample([0, 1, 2, 3, 5, 7, 100, 255, 256, 65535, 4294967296, 9223372036854775807], 4)
        self.decls.append("fn %s(k: i64, r: i64) -> i64 {\n    let mut o: i64 = 0;\n    match (k) {\n        %s => { o = 1; },\n        %s if r > 5 => { o = 2; },\n        %s => { o = 3; },\n        _ => { o = 5; }\n    }\n    return o;\n}" % (
            mm, lits[0], lits[1], lits[2]))
        body = ["let mut r: i64 = t;", "let mut e: %s = %s[%s %% 4];" % (en, ev, self.q(tb)), "let c: i64 = %s;" % self.q(tc),
                "if (c == 1) { e = ~e; } else if (c == 2) { e = e + %s::D; }" % en,
                "r = mix(r, %s(%s, r));" % (mm, self.pick(["t", "t * 7", "r", str(lits[0]), str(lits[3])])),
                "r = mix(r, %s(t - t + %s, r));" % (mm, lits[1]),
                "let b: bool = (r & 1) == 0;",
                "match (b) { true => { r = mix(r, 1); }, false => { r = mix(r, 2); } }",
                "r = mix(r, (e as i64));",
                "r = mix(r, %s(e));" % ef,
                "return r;"]
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H2 = mix(H2, %s(TK));" % fname)


    def scn_misc(self):
        """Named constants as divisors, shift counts and indexes, sizeof/offsetof, default parameters, namespaces."""
        fname = self.name("smsc")
        ns, st = self.name("NS"), self.name("MS")
        fields = [("a", "u8"), ("b", self.pick(["i32", "u16", "i16"])), ("c", self.pick(["i64", "u64", "f64"]))]
        self.decls.append("struct %s { %s }" % (st, " ".join("%s: %s;" % f for f in fields)))
        t = self.pick(INTS)
        kv = self.pick([v for v in edge_ints(t) if v != 0 and not (SIGNED[t] and v == -1)] + [3, 5, 7, 10, 42, 641])
        kv = wrap(t, kv)
        if kv == 0:
            kv = 1
        ck, cn, csz, coff, csh = self.name("CK"), self.name("CN"), self.name("CS"), self.name("CO"), self.name("CH")
        n = self.pick([1, 2, 5, 8, 13])
        arr = self.name("A")
        self.decls.append("const %s: %s = %s;" % (ck, t, kv if kv != -(1 << 63) else "-9223372036854775808"))
        self.decls.append("const %s: u64 = %d;" % (cn, n))
        self.decls.append("const %s: u64 = sizeof(%s);" % (csz, st))
        self.decls.append("const %s: u64 = offsetof(%s, c);" % (coff, st))
        self.decls.append("const %s: u8 = %d;" % (csh, self.pick([0, 1, 7, 8, 31, 32, 63, 64, 65])))
        self.decls.append("global %s: i32[%d];" % (arr, n))
        self.decls.append("namespace %s {\n    const Z: i64 = %d;\n    fn f(a: i64, b: i64 = 4, c: u8 = 3) -> i64 { return a * b + (c as i64) + Z; }\n    fn g(a: %s) -> %s { return a / %s + a %% %s; }\n}" % (
            ns, self.r.randint(-5, 90), t, t, "(%s)" % int_lit(t, 3) if True else "3", "(%s)" % int_lit(t, 7)))
        tb = self.table(edge_ints(t) if t != "i64" else I64_EDGES, [])
        arm = self.r.randint(3, 22) if self.chance(0.5) and not self.calm else 99
        body = ["let mut r: i64 = t;", "let x: %s = %s;" % (t, self.q(tb, t)),
                "r = mix(r, (x / %s) as i64);" % ck, "r = mix(r, (x %% %s) as i64);" % ck,
                "r = mix(r, ((x << %s) >> %s) as i64);" % (csh, csh),
                "r = mix(r, (%s as i64) ^ (%s as i64));" % (csz, coff),
                "r = mix(r, %s::f(t) + %s::f(t, 2) + %s::f(t, 3, 4 as u8) + %s::Z);" % (ns, ns, ns, ns),
                "r = mix(r, %s::g(x) as i64);" % ns,
                "%s[%s - 1] = (r as i32);" % (arr, cn),
                "if (t >= %d) { r = mix(r, %s[%s + (ZERO as u64)] as i64); }" % (arm, arr, cn),
                "r = mix(r, %s.len);" % arr,
                "return r;"]
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H3 = mix(H3, %s(TK));" % fname)


    def scn_trydeep(self):
        """try blocks nested through recursion (the catch stack holds 256 entries, a defer and a try use one each, the call depth limit may be above that), defer in every
        level, a throw from the bottom that some levels rethrow."""
        fname = self.name("std")
        rec = self.name("htd")
        lim = self.depth
        catch_lim = 128   # the catch stack holds 256 entries and a function with a defer and a try uses two
        top = min(lim, 1024)
        good = [0, 1, 2, 5, 10, 40, 100, 120, 124]
        good = [v for v in good if v < top - 3] or [1]
        bad = [v for v in (catch_lim - 1, catch_lim, catch_lim + 1, catch_lim + 2, 200, 255, 256, top - 2, top - 1, top, top + 1, top + 5) if v >= 0]
        tb = self.table(good, bad, arm=0.6)
        rem = self.pick([2, 3, 5, 7])
        self.decls.append("fn %s(n: i64) -> i64 {\n    defer H3 = mix(H3, n);\n    if (n <= 0) { throw 7; }\n    let mut r: i64 = 0;\n"
                          "    try { r = %s(n - 1) + 1; } catch (e) { r = e + n; if (n %% %d == 0) { throw r; } }\n    return r;\n}" % (rec, rec, rem))
        body = ["let mut r: i64 = t;", "try { r = mix(r, %s(%s)); } catch (e) { r = mix(r, e); }" % (rec, self.q(tb)), "return r;"]
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H3 = mix(H3, %s(TK));" % fname)

    def scn_handles(self):
        """Calls through function handles and lambdas, matching layouts only (the JIT checks the layout of every indirect call: a false
        trap here is a difference from the interpreter). The handle comes from a tick-indexed table; arguments are integers, a slice, a
        struct over 16 bytes, a float; results are integers, a float and a struct. Asked for by `--only handles`, never in a random handful,
        so the programs of the older seeds stay as they were."""
        sn = self.name("HSt")
        self.decls.append("struct %s { a: i64; b: i64; c: i64; }" % sn)
        ia, ib, ic = self.name("hfa"), self.name("hfb"), self.name("hfc")
        k1, k2, k3 = self.r.randint(2, 9), self.r.randint(2, 9), self.r.randint(1, 5)
        self.decls.append("fn %s(x: i64, y: i64) -> i64 { return x + y * %d; }" % (ia, k1))
        self.decls.append("fn %s(x: i64, y: i64) -> i64 { return x * %d - y; }" % (ib, k2))
        self.decls.append("fn %s(x: i64, y: i64) -> i64 { return (x ^ y) + %d; }" % (ic, k3))
        sl, st, mk, fl = self.name("hsl"), self.name("hst"), self.name("hmk"), self.name("hfl")
        self.decls.append("fn %s(s: i64[], i: i64) -> i64 { return s[i] + len(s); }" % sl)
        self.decls.append("fn %s(s: %s, d: i64) -> i64 { return s.a + s.b * d - s.c; }" % (st, sn))
        self.decls.append("fn %s(x: i64) -> %s { return %s { a: x, b: x + 1, c: x * 2 }; }" % (mk, sn, sn))
        self.decls.append("fn %s(x: f64, y: f64) -> f64 { return x * y + 0.5; }" % fl)
        ar = self.name("HAr")
        self.decls.append("global %s: i64[4] = [3, 5, 7, 11];" % ar)
        fname = self.name("shd")
        sel = self.table([0, 1, 2], [], arm=0.0)
        idx = self.table([0, 1, 2, 3], [4, 9], arm=0.3)      # an index past the array traps
        body = ["let mut r: i64 = t;", "let sel: i64 = %s;" % self.q(sel)]
        body.append("let mut h: fn(i64, i64) -> i64 = &%s;" % ia)
        body.append("if (sel == 1) { h = &%s; } else if (sel == 2) { h = &%s; }" % (ib, ic))
        body.append("r = mix(r, h(t, sel + 3));")
        body.append("let hs: fn(i64[], i64) -> i64 = &%s;" % sl)
        body.append("r = mix(r, hs(%s[..], %s));" % (ar, self.q(idx)))
        body.append("let hk: fn(%s, i64) -> i64 = &%s;" % (sn, st))
        body.append("let v: %s = %s { a: t, b: sel, c: 3 };" % (sn, sn))
        body.append("r = mix(r, hk(v, 2));")
        body.append("let hm: fn(i64) -> %s = &%s;" % (sn, mk))
        body.append("let w: %s = hm(t + 1);" % sn)
        body.append("r = mix(r, w.a + w.b + w.c);")
        body.append("let hf: fn(f64, f64) -> f64 = &%s;" % fl)
        body.append("r = mix(r, fk(hf(%d.5, (t as f64) + 1.0)));" % self.r.randint(1, 9))
        body.append("let cap: i64 = t + sel;")
        body.append("let lam = fn(x: i64) -> i64 { return x * %d + cap; };" % self.r.randint(2, 6))
        body.append("r = mix(r, lam(sel + 1));")
        body.append("let lam2 = fn(a: i64[], i: i64) -> i64 { return a[i] + cap; };")
        body.append("r = mix(r, lam2(%s[..], %s));" % (ar, self.q(idx)))
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H1 = mix(H1, %s(TK));" % fname)

    def scn_far(self):
        """Fields far inside the elements of an array: their offsets lie on both sides of every limit of an address form (255 and 256, 4095 and
        4096, 32760), at odd places too. Every kind of field (all numbers, bool, a slice, a small struct, a small array) is written and read
        through an index that is a value, in a global array, a local array and behind a slice, and whole elements are copied. After the changes
        every field of every element goes into the checksum, so a write that lands on a neighbour shows. Asked for by `--only far`, never in a
        random handful, so the programs of the older seeds stay as they were."""
        sn, inner, base, arr = self.name("Far"), self.name("FIn"), self.name("FBa"), self.name("FAr")
        self.decls.append("struct %s { a: u8; b: i64; c: i64[]; }" % inner)
        self.decls.append("global %s: i64[16] = [%s];" % (base, ", ".join(str(self.r.randint(-99, 999)) for _ in range(16))))
        small = self.chance(0.75)          # a local array of it must fit into a frame
        limits = [255, 255, 255, 4095] if small else [255, 4095, 32760, 65535]
        fields, off, pads = [], 0, 0
        size = {"bool": 1, "i64[]": 16, inner: 25, "i32[3]": 12}
        size.update({t: BITS[t] // 8 for t in SCALARS})
        kinds = SCALARS + ["bool", "i64[]", "i64[]", "i64[]", inner, "i32[3]"]
        for lim in sorted(set(self.r.sample(limits, self.r.randint(1, 2 if small else 3)))):
            start = lim - self.r.randint(0, 40)
            if start > off:
                fields.append(("p%d" % pads, "u8[%d]" % (start - off)))
                off, pads = start, pads + 1
            for _ in range(self.r.randint(3, 7)):
                t = self.pick(kinds)
                fields.append(("f%d" % len(fields), t))
                off += size[t]
        self.decls.append("struct %s { %s }" % (sn, " ".join("%s: %s;" % f for f in fields)))
        n = self.r.randint(2, 3)
        self.decls.append("global %s: %s[%d];" % (arr, sn, n))
        real = [f for f in fields if f[0][0] == "f"]

        def fold(where):
            out = []
            for f, t in real:
                x = "%s.%s" % (where, f)
                if t in INTS:
                    out.append("r = mix(r, %s as i64);" % x)
                elif t in FLOATS:
                    out.append("r = mix(r, fk(%s as f64));" % x)
                elif t == "bool":
                    out.append("r = mix(r, %s ? 3 : 4);" % x)
                elif t == "i64[]":
                    out.append("r = mix(r, %s.len); if (%s.len > 0) { r = mix(r, %s[%s.len - 1]); }" % (x, x, x, x))
                elif t == inner:
                    out.append("r = mix(r, (%s.a as i64) + %s.b * 3 + %s.c.len * 7);" % (x, x, x))
                else:
                    out.append("r = mix(r, (%s[0] as i64) + (%s[2] as i64) * 5);" % (x, x))
            return " ".join(out)

        def change(where):
            f, t = self.pick(real)
            x = "%s.%s" % (where, f)
            lo = self.r.randint(0, 9)
            view = "%s[%d..%s]" % (base, lo, self.pick([str(self.r.randint(lo, 16)), "(%d + (t & 3))" % (lo + 1)]))
            if t in INTS:
                return self.pick(["%s = (r as %s);" % (x, t), "%s += (t as %s);" % (x, t), "%s = %s;" % (x, self.lit(t))])
            if t in FLOATS:
                return "%s = %s;" % (x, self.pick([self.lit(t), "(t as %s) * (0.5 as %s)" % (t, t)]))
            if t == "bool":
                return "%s = (r & 1) == 0;" % x
            if t == "i64[]":
                return "%s = %s;" % (x, view)
            if t == inner:
                return self.pick(["%s.c = %s;" % (x, view), "%s.b = r;" % x, "%s.a = (r as u8);" % x, "%s = %s { a: 5, b: t, c: %s };" % (x, inner, view)])
            return "%s[(t & 1)] = (r as i32);" % x

        def read(where):
            f, t = self.pick([x for x in real if x[1] in ("i64[]", inner)] or real)
            x = "%s.%s" % (where, f)
            if t == inner:
                return "let v%d: %s = %s; r = mix(r, v%d.b + v%d.c.len);" % (self.next_far(), inner, x, self.farn, self.farn)
            if t == "i64[]":
                return "let v%d: i64[] = %s; r = mix(r, v%d.len); for (y in v%d) { r = mix(r, y); }" % (self.next_far(), x, self.farn, self.farn)
            return "r = mix(r, t);"

        idx = self.table(list(range(n)), [n, -1, 1 << 40], arm=0.25)
        sumf, viaf, fname = self.name("fsum"), self.name("fvia"), self.name("sfar")
        self.decls.append("fn %s(s: %s[], t: i64) -> i64 {\n    let mut r: i64 = t;\n    for (let mut k: i64 = 0; k < s.len; k += 1) { %s }\n    return r;\n}" % (sumf, sn, fold("s[k]")))
        body = ["let mut r: i64 = t;"] + [self.pick([change, change, read])("s[i]") for _ in range(self.r.randint(2, 5))]
        self.decls.append("fn %s(s: %s[], i: i64, t: i64) -> i64 {\n    %s\n    return r;\n}" % (viaf, sn, "\n    ".join(body)))
        body = ["let mut r: i64 = t;", "let i: i64 = %s;" % self.q(idx), "let j: i64 = (t * 7 + 1) %% %d;" % n]
        body += [self.pick([change, change, read])("%s[%s]" % (arr, self.pick(["i", "j"]))) for _ in range(self.r.randint(3, 8))]
        body.append("r = mix(r, %s(%s[..], j, r));" % (viaf, arr))
        body.append("r = mix(r, %s(%s[..], r));" % (sumf, arr))
        if self.chance(0.5):
            body.append("%s[j] = %s[i];" % (arr, arr))
            body.append("r = mix(r, %s(%s[..], r));" % (sumf, arr))
        if off < 4700:
            if off > 1000:
                self.depth = min(self.depth, 64)      # several such frames: the whole depth of them must fit onto the thread's stack
            body.append("let mut l: %s[2];" % sn)
            body.append("l[0] = %s[i]; l[1] = %s[j];" % (arr, arr))
            body.append("let m: i64 = t & 1;")
            body += [self.pick([change, change, read])("l[m]") for _ in range(self.r.randint(2, 6))]
            body.append("r = mix(r, %s(l[..], 1 - m, r));" % viaf)
            body.append("r = mix(r, %s(l[..], r));" % sumf)
            body.append("let w: %s = l[m]; %s" % (sn, fold("w")))
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H2 = mix(H2, %s(TK));" % fname)
        if self.chance(0.6):
            self.far_in_store()

    def far_in_store(self):
        """The same for the elements of a growable list, a bounded list and a map: a large struct of numbers, its fields on both sides of the limits."""
        sn = self.name("Fp")
        fields, off = [], 0
        for lim in sorted(self.r.sample([127, 255, 511, 1023, 2047], self.r.randint(1, 3))):
            start = lim - self.r.randint(0, 30)
            if start > off:
                fields.append(("p%d" % len(fields), "u8[%d]" % (start - off)))
                off = start
            for _ in range(self.r.randint(2, 5)):
                t = self.pick(SCALARS + ["bool"])
                fields.append(("f%d" % len(fields), t))
                off += 1 if t == "bool" else BITS[t] // 8
        fields.append(("p%d" % len(fields), "u8[80]"))
        self.decls.append("struct %s { %s }" % (sn, " ".join("%s: %s;" % f for f in fields)))
        li, bl, mp, fname, sumf = self.name("FLi"), self.name("FBl"), self.name("FMp"), self.name("sfst"), self.name("fsst")
        self.decls.append("global %s: %s[..];\nglobal %s: %s[..4];\nglobal %s: map[i64]%s;" % (li, sn, bl, sn, mp, sn))
        real = [f for f in fields if f[0][0] == "f"]
        fold = []
        for f, t in fields:
            x = "v.%s" % f
            if f[0] == "p":
                fold.append("for (let mut q: i64 = 0; q < %d; q += 1) { r = mix(r, %s[q] as i64); }" % (min(int(t[3:-1]), 72), x))
            elif t in FLOATS:
                fold.append("r = mix(r, fk(%s as f64));" % x)
            else:
                fold.append("r = mix(r, %s);" % ("%s ? 3 : 4" % x if t == "bool" else "%s as i64" % x))
        self.decls.append("fn %s(v: %s) -> i64 {\n    let mut r: i64 = 1;\n    %s\n    return r;\n}" % (sumf, sn, "\n    ".join(fold)))

        def set_one(x):
            f, t = self.pick(real)
            if t in INTS and self.chance(0.4):
                return "%s.%s += (t as %s);" % (x, f, t)
            return "%s.%s = %s;" % (x, f, "(r & 1) == 0" if t == "bool" else "(r as %s)" % t if t in INTS else "((r & 1023) as %s) * (0.5 as %s)" % (t, t))

        def one():
            c, d = self.pick([li, bl]), self.pick([li, bl])
            k = self.r.randint(0, 7)
            return [lambda: set_one("%s[i]" % c), lambda: set_one("%s[%d]" % (c, self.r.randint(0, 2))), lambda: "%s[i] = %s[%d];" % (c, d, self.r.randint(0, 2)),
                    lambda: "r = mix(r, %s(%s[i]));" % (sumf, c), lambda: set_one("%s[t & 3]" % mp), lambda: "%s[t & 3] = %s[1];" % (mp, c),
                    lambda: "for (e in %s) { r = mix(r, %s(e)); }" % (c, sumf), lambda: "remove(%s, 0); push(%s, w);" % (c, c)][k]()
        bad = self.table([0, 1, 2], [7, -1, 1 << 33], arm=0.2)
        body = ["let mut r: i64 = t;", "let i: i64 = %s;" % self.q(bad), "let mut w: %s;" % sn, set_one("w"), set_one("w")]
        body += ["while (len(%s) < 3) { push(%s, w); }" % (c, c) for c in (li, bl)]
        body.append("if (!has(%s, t & 3)) { %s[t & 3] = w; }" % (mp, mp))
        body += [one() for _ in range(self.r.randint(4, 9))]
        body += ["for (e in %s) { r = mix(r, %s(e)); }" % (c, sumf) for c in (li, bl)]
        body.append("r = mix(r, %s(%s[t & 3]));" % (sumf, mp))
        body.append("return r;")
        self.decls.append("fn %s(t: i64) -> i64 {\n    %s\n}" % (fname, "\n    ".join(body)))
        self.tick.append("H3 = mix(H3, %s(TK));" % fname)

    farn = 0

    def next_far(self):
        self.farn += 1
        return self.farn

    # ------------------------------------------------------------------------------------------------ the program
    SCENARIOS = ["index", "divshift", "float", "spill", "ctrl", "recur", "frame", "args", "trapexpr", "throw", "budget", "rand",
                 "cond", "alias", "copy", "narrow", "native", "list", "match", "misc", "trydeep"]

    def program(self, only=None):
        names = only or self.r.sample(self.SCENARIOS, self.r.randint(2, 5))
        if self.chance(0.15) and "recur" not in names and not only:
            names.append("recur")
        # small depth limits and small budgets in some programs
        if self.chance(0.25):
            self.depth = self.pick([1, 2, 3, 5, 10, 33]) if self.chance(0.2) else self.pick([6, 10, 33, 64, 128])
        if "trydeep" in names and "frame" not in names and self.depth == 256:
            self.depth = self.pick([256, 600, 1000])   # above the catch stack's 256 entries the catch depth traps first
        self.calm = self.chance(0.25)
        if self.calm:
            names = [n for n in names if n not in ("budget", "trapexpr")] or ["rand"]
        names = sorted(names, key=lambda n: (n != "frame", n != "recur"))   # the frame scenario may lower the depth limit the recursion aims at
        for nm in names:
            getattr(self, "scn_" + nm)()
        head = []
        if self.depth != 256:
            head.append("//@depth %d" % self.depth)
        elif self.chance(0.1):
            head.append("//@depth 256")
        if self.budget:
            head.append("//@budget %d" % self.budget)
        # a program with no budget scenario may still run on a small budget
        elif self.chance(0.2):
            head.append("//@budget %d" % self.pick([2500, 6000, 12000, 50000]))
        parts = head + [self.prelude()] + self.decls
        parts.append("@entry\nfn boot() -> i64 { return 1; }")
        parts.append("@on_tick\nfn tick() {\n    TK += 1;\n    %s\n}" % "\n    ".join(self.tick))
        return "\n".join(parts) + "\n"


def program_text(seed, index, only=None):
    rng = random.Random(seed * 1000003 + index)
    g = Gen(rng)
    return g.program(only)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--count", type=int, default=20)
    ap.add_argument("--first", type=int, default=0)
    ap.add_argument("--only", default="", help="comma list of scenarios to use in every program (default: a random handful)")
    ap.add_argument("--out", default="-")
    a = ap.parse_args()
    only = [s for s in a.only.split(",") if s] or None
    out = sys.stdout if a.out == "-" else open(a.out, "w")
    for i in range(a.first, a.first + a.count):
        out.write("//@@ s%d_%d\n" % (a.seed, i))
        out.write(program_text(a.seed, i, list(only) if only else None))
    if out is not sys.stdout:
        out.close()


if __name__ == "__main__":
    main()
