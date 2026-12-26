#!/usr/bin/env python3
"""gen_scope_lang.py - self-checking programs for `ember test`: walks of lists and maps around coroutines and lambdas.

The console has no coroutines and no lambdas, so gen_scope.py (hostile_run) cannot reach them. These programs run through
`ember test DIR`: a coroutine yields from inside nested walks while its caller runs walks of the same shapes, pushes and puts
between the resumes, and lambdas that walk are called from walk bodies. This script runs the same program on a model and the
program returns 77 only when its checksum is the model's.

usage: gen_scope_lang.py --seed S --count N --out DIR
"""
import argparse, os, random

M64 = (1 << 64) - 1


def wrap(v):
    v &= M64
    return v - (1 << 64) if v >> 63 else v


class Stop(Exception):
    pass


class Prog:
    def __init__(self, rng):
        self.r = rng
        self.n = 0
        # the containers and what they hold at the start (insertion order is the walk order)
        self.m = {k: rng.randrange(1, 50) for k in rng.sample(range(1, 40), rng.randrange(2, 5))}
        self.t = {k: rng.randrange(1, 50) for k in rng.sample(["a", "bb", "ccc", "ROPE", "lantern", "k9"], rng.randrange(2, 5))}
        self.xs = [rng.randrange(1, 30) for _ in range(rng.randrange(2, 5))]

    def fresh(self, p):
        self.n += 1
        return f"{p}{self.n}"

    # A statement is (text lines, python closure run(env) that is a generator: it yields the values a coroutine yields).
    def expr(self, vars_):
        r = self.r
        k = r.randrange(6)
        if k == 0 or not vars_:
            c = r.randrange(1, 9)
            return str(c), lambda env: c
        name, get = r.choice(vars_)
        if k < 3: return name, get
        c = r.randrange(1, 7)
        if k == 3: return f"({name} + {c})", lambda env: wrap(get(env) + c)
        if k == 4: return f"({name} * {c})", lambda env: wrap(get(env) * c)
        return f"(len(ys) + {name})", lambda env: wrap(len(env["ys"]) + get(env))

    def block(self, depth, vars_, acc, in_loop, kind, ind):
        r = self.r
        lines, runs = [], []
        for _ in range(r.randrange(1, 4)):
            l, f = self.stmt(depth, vars_, acc, in_loop, kind, ind)
            lines += l
            runs.append(f)

        def run(env):
            for f in runs:
                yield from f(env)
        return lines, run

    def stmt(self, depth, vars_, acc, in_loop, kind, ind):
        r = self.r
        p = "    " * ind
        k = r.randrange(14)
        if k < 3 and depth < 3:   # a walk
            which = r.choice("mtx")
            v = self.fresh("w")
            if which == "m":
                nv = vars_ + [(f"({v} as i64)", lambda env, v=v: env[v]), (f"m[{v}]", lambda env, v=v: self.m[env[v]])]
                keys = lambda env: list(self.m)
                head = f"{p}for ({v} in m) {{"
            elif which == "t":
                nv = vars_ + [(f"len({v})", lambda env, v=v: len(env[v])), (f"t[{v}]", lambda env, v=v: self.t[env[v]])]
                keys = lambda env: list(self.t)
                head = f"{p}for ({v} in t) {{"
            else:
                nv = vars_ + [(v, lambda env, v=v: env[v])]
                keys = lambda env: list(self.xs)
                head = f"{p}for ({v} in xs) {{"
            bl, bf = self.block(depth + 1, nv, acc, True, kind, ind + 1)

            def run(env, v=v, keys=keys, bf=bf):
                for x in keys(env):
                    env[v] = x
                    try:
                        yield from bf(env)
                    except Stop as s:
                        if s.args[0] == "break": break
            return [head] + bl + [f"{p}}}"], run
        if k == 3 and in_loop:
            et, ef = self.expr(vars_)
            word = r.choice(["break", "continue"])

            def run(env, ef=ef, word=word):
                if ef(env) % 5 == 0: raise Stop(word)
                return
                yield
            return [f"{p}if ({et} % 5 == 0) {{ {word}; }}"], run
        if k == 4 and kind == "gen":
            et, ef = self.expr(vars_)

            def run(env, ef=ef):
                yield wrap(ef(env) + env["n"])
            return [f"{p}yield {et} + n;"], run
        if k == 5 and kind == "main":   # the caller grows a list and a map the coroutine reads but does not walk
            et, ef = self.expr(vars_)

            def run(env, ef=ef):
                if len(env["ys"]) < 20: env["ys"].append(ef(env))
                return
                yield
            return [f"{p}if (len(ys) < 20) {{ push(ys, {et}); }}"], run
        if k == 6 and kind == "main":
            et, ef = self.expr(vars_)
            key = r.randrange(1, 6)

            def run(env, ef=ef, key=key):
                env["m2"][key] = ef(env)
                return
                yield
            return [f"{p}m2[{key}] = {et};"], run
        if k == 7 and kind in ("main", "gen"):
            key = r.randrange(1, 6)

            def run(env, key=key):
                env[acc] = wrap(env[acc] * 31 + env["m2"].get(key, 3))
                return
                yield
            return [f"{p}{acc} = {acc} * 31 + get(m2, {key}, 3);"], run
        if k == 8 and kind == "main":   # a lambda that walks, called here
            et, ef = self.expr(vars_)
            f = self.fresh("lam")
            base = r.randrange(1, 9)
            which = r.choice("mx")
            body = "for (q in m) { z += m[q] * b; }" if which == "m" else "for (q in xs) { z += q + b; }"

            def run(env, ef=ef, base=base, which=which):
                z = ef(env)
                if which == "m":
                    for q in self.m: z = wrap(z + self.m[q] * base)
                else:
                    for q in self.xs: z = wrap(z + q + base)
                env[acc] = wrap(env[acc] * 31 + z)
                return
                yield
            return [f"{p}{{", f"{p}    let b: i64 = {base};",
                    f"{p}    let {f} = fn(x: i64) -> i64 {{ let mut z: i64 = x; {body} return z; }};",
                    f"{p}    {acc} = {acc} * 31 + {f}({et});", f"{p}}}"], run
        if k == 9 and depth < 3:
            et, ef = self.expr(vars_)
            al, af = self.block(depth + 1, vars_, acc, in_loop, kind, ind + 1)
            bl, bf = self.block(depth + 1, vars_, acc, in_loop, kind, ind + 1)

            def run(env, ef=ef, af=af, bf=bf):
                yield from (af(env) if ef(env) % 2 == 0 else bf(env))
            return [f"{p}if ({et} % 2 == 0) {{"] + al + [f"{p}}} else {{"] + bl + [f"{p}}}"], run
        et, ef = self.expr(vars_)

        def run(env, ef=ef):
            env[acc] = wrap(env[acc] * 31 + ef(env))
            return
            yield
        return [f"{p}{acc} = {acc} * 31 + {et};"], run

    def make(self):
        r = self.r
        gl, gf = self.block(0, [("g", lambda env: env["g"])], "g", False, "gen", 1)
        gl2, gf2 = self.block(0, [("g", lambda env: env["g"])], "g", False, "gen", 1)
        ml, mf = self.block(0, [("s", lambda env: env["s"]), ("v", lambda env: env["v"])], "s", False, "main", 2)
        n = r.randrange(1, 5)
        rounds = r.randrange(2, 9)

        def simulate(rounds):
            genv = {"g": n, "n": n, "ys": None, "m2": None}
            env = {"s": 0, "v": 0, "ys": [], "m2": {}}
            genv["ys"], genv["m2"] = env["ys"], env["m2"]

            def gen():
                yield from gf(genv)
                yield from gf2(genv)
            it = gen()
            done_at = None
            for i in range(rounds):
                try:
                    env["v"] = next(it)
                except StopIteration:
                    env["v"] = -1
                    done_at = i
                env["s"] = wrap(env["s"] * 31 + env["v"])
                try:
                    for _ in mf(env): pass
                except Stop:
                    raise AssertionError("break outside a loop")
                if done_at is not None: break
            return env["s"], done_at
        s, done_at = simulate(rounds)
        if done_at is not None:
            rounds = done_at + 1
            s, _ = simulate(rounds)
        o = ["// expect: 77", "global m: map[u32]i64;", "global m2: map[u32]i64;", "global t: map[string]i64;",
             "global xs: i64[..];", "global ys: i64[..];", "fn gen(n: i64) -> i64 {", "    let mut g: i64 = n;"]
        o += gl + gl2 + ["    return -1;", "}", "fn main() -> i64 {"]
        for k, v in self.m.items(): o.append(f"    m[{k}] = {v};")
        for k, v in self.t.items(): o.append(f"    t[\"{k}\"] = {v};")
        for v in self.xs: o.append(f"    push(xs, {v});")
        o += ["    let co = coroutine_start(&gen, " + str(n) + ");", "    let mut s: i64 = 0;", "    let mut r: i64 = 0;",
              f"    while (r < {rounds}) {{", "        let v: i64 = coroutine_next(co);", "        s = s * 31 + v;"]
        o += ml + ["        r += 1;", "    }", f"    return s == {s} ? 77 : 1;", "}"]
        return "\n".join(o) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, required=True)
    ap.add_argument("--count", type=int, required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    for i in range(a.count):
        with open(os.path.join(a.out, f"valid_scl_{a.seed}_{i}.ember"), "w") as f:
            f.write(Prog(random.Random(a.seed * 7919 + i)).make())


if __name__ == "__main__":
    main()
