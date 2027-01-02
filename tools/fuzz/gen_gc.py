#!/usr/bin/env python3
"""Programs on the collector's heap: pointers in locals, globals, structs by value, call arguments with collecting neighbours, deletes. The model gives the result or the trap."""
import random, argparse

def wrap(v):
    v &= (1 << 64) - 1
    return v - (1 << 64) if v >> 63 else v

class Trap(Exception):
    pass

class Fuel(Exception):
    pass

class Obj:
    __slots__ = ('f', 'dead')

    def __init__(s, self=False):
        s.f = {'n': 0, 'a': s if self else None, 'b': s if self else None, 'h': [s if self else None, 0]}
        s.dead = False

def deref(o):
    if o is None or o.dead:
        raise Trap()
    return o

class G:

    def __init__(s, seed):
        s.r = random.Random(seed)
        s.u = 0
        s.out = []
        s.fns = []
        s.fuel = 0

    def nm(s, b):
        s.u += 1
        return '%s%d' % (b, s.u)

    def tick(s):
        s.fuel -= 1
        if s.fuel < 0:
            raise Fuel()

    def P(s, sc, d=0):
        r = s.r
        k = r.random()
        vs = [v for v, t in sc.items() if t == 'p']
        hs = [v for v, t in sc.items() if t == 'h']
        if k < 0.3 and vs:
            v = r.choice(vs)
            return (v, lambda e: e[v])
        if k < 0.42:
            g = r.choice(['g1', 'g2'])
            return (g, lambda e: e['G'][g])
        if k < 0.5 and hs:
            v = r.choice(hs)
            return (v + '.p', lambda e: e[v][0])
        if k < 0.54:
            return ('gh.p', lambda e: e['G']['gh'][0])
        if d > 3:
            return ('mk(%d)' % 5, lambda e: s.mk(5))
        if k < 0.66:
            a, f = s.P(sc, d + 1)
            fl = r.choice(['a', 'b', 'h.p'])
            if not a[0].isalpha() or '(' in a:
                return s.P(sc, d + 1)
            return (a + '.' + fl, (lambda e: deref(f(e)).f['h'][0]) if fl == 'h.p' else lambda e: deref(f(e)).f[fl])
        if k < 0.74:
            n, f = s.I(sc, d + 1)
            return ('mk(%s)' % n, lambda e: s.mk(f(e)))
        if k < 0.82:
            n, f = s.I(sc, d + 1)
            a, g = s.P(sc, d + 1)
            b, h = s.P(sc, d + 1)
            c, k2 = s.H(sc, d + 1)

            def ev(e):
                x = f(e)
                y = g(e)
                z = h(e)
                w = k2(e)
                o = Obj()
                o.f['n'] = x
                o.f['a'] = y
                o.f['b'] = z
                o.f['h'] = w
                return o
            return ('new Node { n: %s, a: %s, b: %s, h: %s }' % (n, a, b, c), ev)
        if k < 0.9:
            c = [f for f in s.fns if f['ret'] == 'p']
            if c:
                return s.callf(r.choice(c), sc, d)
        if k < 0.96 and vs:
            v = r.choice(vs)
            a, f = s.P(sc, d + 1)

            def ev(e):
                x = f(e)
                e[v] = x
                return x
            return ('(%s = %s)' % (v, a), ev)
        a, f = s.P(sc, d + 1)
        b, g = s.P(sc, d + 1)
        c, h = s.I(sc, d + 1)
        return ('((%s) > 3 ? %s : %s)' % (c, a, b), lambda e: f(e) if h(e) > 3 else g(e))

    def mk(s, n):
        o = Obj(True)
        o.f['n'] = n
        return o

    def H(s, sc, d=0):
        r = s.r
        k = r.random()
        hs = [v for v, t in sc.items() if t == 'h']
        if k < 0.35 and hs:
            v = r.choice(hs)
            return (v, lambda e: list(e[v]))
        if k < 0.5:
            return ('gh', lambda e: list(e['G']['gh']))
        if k < 0.62 and d < 3:
            a, f = s.P(sc, d + 1)
            if a[0].isalpha() and '(' not in a and ('new' not in a):
                return (a + '.h', lambda e: list(deref(f(e)).f['h']))
        if k < 0.72:
            c = [f for f in s.fns if f['ret'] == 'h']
            if c:
                return s.callf(r.choice(c), sc, d)
        a, f = s.P(sc, d + 1)
        n, g = s.I(sc, d + 1)

        def ev(e):
            x = f(e)
            return [x, g(e)]
        return ('H { p: %s, x: %s }' % (a, n), ev)

    def I(s, sc, d=0):
        r = s.r
        k = r.random()
        vs = [v for v, t in sc.items() if t == 'i']
        hs = [v for v, t in sc.items() if t == 'h']
        if k < 0.2 or d > 3:
            n = r.randint(0, 9)
            return (str(n), lambda e: n)
        if k < 0.32 and vs:
            v = r.choice(vs)
            return (v, lambda e: e[v])
        if k < 0.55:
            a, f = s.P(sc, d + 1)
            if 'new' in a or a[0] == '(':
                return s.I(sc, d + 1)
            return (a + '.n', lambda e: deref(f(e)).f['n'])
        if k < 0.6 and hs:
            v = r.choice(hs)
            return (v + '.x', lambda e: e[v][1])
        if k < 0.72:
            return ('junk()', lambda e: 1)
        if k < 0.84:
            c = [f for f in s.fns if f['ret'] == 'i']
            if c:
                return s.callf(r.choice(c), sc, d)
        a, f = s.I(sc, d + 1)
        b, g = s.I(sc, d + 1)
        op = r.choice('+-*')

        def ev(e):
            x = f(e)
            y = g(e)
            return wrap(x + y if op == '+' else x - y if op == '-' else x * y)
        return ('(%s %s %s)' % (a, op, b), ev)

    def E(s, t, sc, d=0):
        return {'i': s.I, 'p': s.P, 'h': s.H}[t](sc, d)

    def callf(s, f, sc, d):
        a = [s.E(t, sc, d + 2) for _, t in f['ps']]
        return ('%s(%s)' % (f['name'], ', '.join((x[0] for x in a))), lambda e: f['run'](e, [x[1](e) for x in a]))

    def stmt(s, sc, d=0):
        r = s.r
        k = r.random()
        if k < 0.3:
            t = r.choice('pphi')
            x, f = s.E(t, sc)
            v = s.nm('v')
            sc[v] = t

            def run(e):
                s.tick()
                e[v] = f(e)
            return (['let mut %s: %s = %s;' % (v, {'p': '*Node', 'h': 'H', 'i': 'i64'}[t], x)], run)
        if k < 0.58:
            x, f = s.P(sc)
            w = r.random()
            vs = [v for v, t in sc.items() if t == 'p']
            hs = [v for v, t in sc.items() if t == 'h']
            if w < 0.3 and vs:
                v = r.choice(vs)
                return (['%s = %s;' % (v, x)], lambda e: (s.tick(), e.__setitem__(v, f(e))))
            if w < 0.5:
                g = r.choice(['g1', 'g2'])
                return (['%s = %s;' % (g, x)], lambda e: (s.tick(), e['G'].__setitem__(g, f(e))))
            if w < 0.6 and hs:
                v = r.choice(hs)
                return (['%s.p = %s;' % (v, x)], lambda e: (s.tick(), e[v].__setitem__(0, f(e))))
            if w < 0.68:
                return (['gh.p = %s;' % x], lambda e: (s.tick(), e['G']['gh'].__setitem__(0, f(e))))
            if vs:
                v = r.choice(vs)
                fl = r.choice(['a', 'b', 'h.p'])
                if '%s =' % v in x:
                    return None

                def run(e):
                    s.tick()
                    val = f(e)
                    o = deref(e[v])
                    if fl == 'h.p':
                        o.f['h'][0] = val
                    else:
                        o.f[fl] = val
                return (['if (%s != null) { let t_: *Node = %s; %s.%s = t_; }' % (v, x, v, fl)], lambda e: run(e) if e[v] is not None else None)
            return None
        if k < 0.66:
            x, f = s.H(sc)
            hs = [v for v, t in sc.items() if t == 'h']
            if hs and r.random() < 0.6:
                v = r.choice(hs)
                return (['%s = %s;' % (v, x)], lambda e: (s.tick(), e.__setitem__(v, f(e))))
            return (['gh = %s;' % x], lambda e: (s.tick(), e['G'].__setitem__('gh', f(e))))
        if k < 0.8:
            x, f = s.I(sc)
            v = s.nm('q')

            def run(e):
                s.tick()
                y = f(e)
                e['G']['S'] = wrap(e['G']['S'] * 31 + y)
            return (['let %s: i64 = %s; S = S * 31 + %s;' % (v, x, v)], run)
        if k < 0.815:
            vs = [v for v, t in sc.items() if t == 'p']
            if not vs:
                return None
            v = r.choice(vs)

            def run(e):
                s.tick()
                if e[v] is not None:
                    e[v].dead = True
                e[v] = None
            return (['delete %s;' % v], lambda e: run(e))
        if d > 1:
            return None
        if k < 0.92:
            n = r.randint(1, 4)
            iv = s.nm('lp')
            sc2 = dict(sc)
            sc2[iv] = 'i'
            b = [x for x in (s.stmt(sc2, d + 1) for _ in range(r.randint(1, 4))) if x and '%s = ' % iv not in ' '.join(x[0])]

            def run(e):
                for i in range(n):
                    s.tick()
                    e[iv] = i
                    for x in b:
                        x[1](e)
            return (['for (let mut %s: i64 = 0; %s < %d; %s = %s + 1) {' % (iv, iv, n, iv, iv)] + sum((x[0] for x in b), []) + ['}'], run)
        c, f = s.I(sc)
        b = [x for x in (s.stmt(dict(sc), d + 1) for _ in range(r.randint(1, 3))) if x]

        def run(e):
            s.tick()
            if f(e) > 4:
                for x in b:
                    x[1](e)
        return (['if (%s > 4) {' % c] + sum((x[0] for x in b), []) + ['}'], run)

    def func(s):
        r = s.r
        ps = [(s.nm('p'), r.choice('pphhi')) for _ in range(r.randint(1, 4))]
        ret = r.choice('pphi')
        name = s.nm('fq')
        sc = dict(ps)
        b = [x for x in (s.stmt(sc) for _ in range(r.randint(0, 4))) if x]
        x, f = s.E(ret, sc)
        T = {'p': '*Node', 'h': 'H', 'i': 'i64'}

        def run(e, vals):
            s.tick()
            e2 = {'G': e['G']}
            for (p, t), v in zip(ps, vals):
                e2[p] = list(v) if t == 'h' else v
            for y in b:
                y[1](e2)
            return f(e2)
        s.out += ['fn %s(%s) -> %s {' % (name, ', '.join(('%s: %s' % (p, T[t]) for p, t in ps)), T[ret])] + ['    ' + l for y in b for l in y[0]] + ['    return %s;' % x, '}']
        s.fns.append({'name': name, 'ps': ps, 'ret': ret, 'run': run})

    def prog(s):
        r = s.r
        s.out = ['struct H { p: *Node; x: i64; }', 'struct Node { n: i64; a: *Node; b: *Node; h: H; }', 'global g1: *Node = null;', 'global g2: *Node = null;', 'global gh: H;', 'global S: i64 = 1;', 'global k1: *Node = null;', 'fn mk(v: i64) -> *Node { let b = new Node(); b.n = v; b.a = b; b.b = b; b.h.p = b; return b; }', 'fn junk() -> i64 { let z: i64 = gc_collect(); for (let mut i: i64 = 0; i < 6; i = i + 1) { let k: *Node = new Node(); k.n = 7777; k.a = k1; k1 = k; } k1 = null; return 1; }']
        for _ in range(r.randint(2, 6)):
            s.func()
        sc = {}
        b = [x for x in (s.stmt(sc) for _ in range(r.randint(5, 16))) if x]
        s.out += ['fn main() -> i64 {', '    g1 = mk(1); g2 = mk(2); gh.p = mk(3);'] + ['    ' + l for x in b for l in x[0]] + ['    return S;', '}']
        s.fuel = 3000
        o1, o2, o3 = (s.mk(1), s.mk(2), s.mk(3))
        e = {'G': {'g1': o1, 'g2': o2, 'gh': [o3, 0], 'S': 1}}
        try:
            for x in b:
                x[1](e)
            m = '// model: %d' % e['G']['S']
            s.trapped = False
        except Trap:
            m = '// model-trap: null dereference'
            s.trapped = True
        return m + '\n' + '\n'.join(s.out) + '\n'

def generate(seed):
    for k in range(50):
        try:
            return G(seed * 64 + k).prog()
        except (Fuel, RecursionError):
            continue


if __name__ == '__main__':
    a = argparse.ArgumentParser()
    a.add_argument('--seed', type=int, default=1)
    a = a.parse_args()
    print(generate(a.seed), end='')
