#!/usr/bin/env python3
"""gen_limits.py [--out FILE] - programs that cross the limits of the short forms of an instruction, for hostile_run (interpreter against every level).

A generator of machine code writes one form for what is near and another for what is far, and the far form is the one that small programs never reach. Four
programs, always the same:
  limits_globals    variables and arrays of every type on both sides of each limit of an offset (255, 4,095, 8,190, 16,380, 32,760, 65,535 ... 524,280)
  limits_functions  4,400 functions, called by number and through handles on both sides of 255 and 4,095
  limits_frames     frames of 240 bytes to nearly the limit (32 KiB), values of every type and every kind of parameter on both sides of the large array
  limits_branch     a branch whose two sides stand behind 1,500 statements each
(The fields far inside the elements of an array are the scenario `far` of gen_hostile.py.)
"""
import argparse
import random
import sys

T = ["i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "f32", "f64", "bool"]
HEAD = "".join("global H%d: i64 = 0;\n" % i for i in range(4)) + "global TK: i64 = 0;\n"
SIZE = {"bool": 1, "f32": 4, "f64": 8}


def size(t):
    return SIZE.get(t) or int(t[1:]) // 8


def val(t, v):
    return "(%s & 1) == 0" % v if t == "bool" else "(%s as %s)" % (v, t)


def fold(t, e):
    return "r = r * 31 + (%s ? 3 : 4);" % e if t == "bool" else "r = r * 31 + (%s as i64);" % e


def tail(calls):
    return "@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    TK += 1;\n    %s\n}\n" % "\n    ".join(calls)


def limits_globals(r):
    o, names, off = HEAD, [], 40
    for lim in (255, 256, 4095, 4096, 8190, 16380, 32760, 32768, 65535, 131070, 262140, 524280):
        start = lim - r.randint(0, 20)
        if start > off:
            o += "global pad%d: u8[%d];\n" % (lim, start - off)
            off = start
        for k in range(4):
            t, n = r.choice(T), "g%d_%d" % (lim, k)
            o += "global %s: %s;\nglobal a%s: %s[5];\n" % (n, t, n, t)
            names.append((n, t))
            off += 6 * size(t)
    o += "fn put(t: i64) -> void {\n"
    for i, (n, t) in enumerate(names):
        o += "    %s = %s; a%s[(t + %d) %% 5] = %s;\n" % (n, val(t, "(t + %d)" % i), n, i, val(t, "(t * 3 + %d)" % i))
    o += "}\nfn get(t: i64) -> i64 {\n    let mut r: i64 = t;\n"
    for n, t in names:
        o += "    %s %s\n" % (fold(t, n), " ".join(fold(t, "a%s[%d]" % (n, j)) for j in range(5)))
    return o + "    return r;\n}\n" + tail(["put(TK);", "H0 = H0 * 7 + get(TK);"])


def limits_functions(_):
    n = 4400
    ids = [0, 1, 255, 256, 2047, 4080, 4090, 4093, 4094, 4095, 4096, 4097, 4098, 4099, 4100, 4101, 4102, 4110, 4300, n - 1]
    o = HEAD + "".join("fn q%d(x: i64) -> i64 { return x * %d + %d; }\n" % (i, i % 9 + 2, i) for i in range(n))
    o += "fn all(t: i64) -> i64 {\n    let mut r: i64 = t;\n" + "".join("    r = r ^ q%d(r + %d);\n" % (i, i) for i in ids)
    o += "    let mut h: fn(i64) -> i64 = &q0;\n" + "".join("    h = &q%d; r = r * 3 + h(r & 1023);\n" % i for i in ids)
    return o + "    return r;\n}\n" + tail(["H0 = all(H0 + TK);"])


def limits_frames(_):
    pads = [240, 250, 500, 4080, 4090, 8180, 16370, 30100]
    o = "//@depth 20\n" + HEAD + "global sb: u8[9] = [%s];\n" % ", ".join("(%d as u8)" % i for i in range(1, 10))
    vs = [("v%d" % i, t) for i, t in enumerate(T)]
    for n, pad in enumerate(pads):
        o += "fn fr%d(t: i64, a: i8, b: u16, c: f32, d: f64, s: u8[]) -> i64 {\n    let mut r: i64 = t;\n" % n
        for i, (v, t) in enumerate(vs):
            if i == 5:
                o += "    let mut big: u8[%d];\n    big[(t & 31)] = 9; big[%d] = 7;\n" % (pad, pad - 1)
            o += "    let mut %s: %s = %s;\n" % (v, t, val(t, "(t + %d)" % i))
        for v, t in vs:
            o += "    %s %s = %s; %s\n" % (fold(t, v), v, val(t, "(r & 127)"), fold(t, v))
        o += ("    r = r * 31 + (a as i64) + (b as i64) * 3 + (c as i64) * 5 + (d as i64) * 7 + s.len + (s[1] as i64) + (big[(t & 31)] as i64) + (big[%d] as i64);\n"
              "    return r;\n}\n") % (pad - 1)
    return o + tail(["H%d = H%d * 3 + fr%d(TK, (TK as i8), (TK as u16), (TK as f32) * 0.5f, (TK as f64) * 0.25, sb[%d..]);" % (n % 4, n % 4, n, n % 5) for n in range(len(pads))])


def limits_branch(_):
    side = lambda a, op, m: "".join("            r = (r * %d %s t) ^ (r >> %d);\n" % (a, op, i % m + 1) for i in range(1500))
    o = "//@depth 20\n" + HEAD + "fn far(t: i64) -> i64 {\n    let mut r: i64 = t;\n    while ((r & 1) == 0 || t > 3) {\n        if ((t & 1) == 0) {\n"
    o += side(31, "+", 40) + "            if (r == 12345) { break; }\n        } else {\n" + side(17, "-", 37)
    return o + "        }\n        if (t > 0) { return r; }\n    }\n    return r + 1;\n}\n" + tail(["H0 = far(TK);"])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default="-")
    a = ap.parse_args()
    text = "".join("//@@ %s\n%s" % (f.__name__, f(random.Random(5))) for f in (limits_globals, limits_functions, limits_frames, limits_branch))
    if a.out == "-":
        sys.stdout.write(text)
    else:
        with open(a.out, "w") as f:
            f.write(text)


if __name__ == "__main__":
    main()
