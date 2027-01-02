#!/usr/bin/env python3
"""Programs that pass, return, assign, throw and choose aggregates by value, with the result of a model in Python (first line)."""
import argparse, random, sys
M64 = (1 << 64) - 1

def wrap(v, b, s):
    v &= (1 << b) - 1
    return v - (1 << b) if s and v >> b - 1 else v

class T:

    def __init__(s, kind, name, **k):
        s.kind, s.name = (kind, name)
        s.__dict__.update(k)
I64 = T('int', 'i64', b=64, sg=True)
I32 = T('int', 'i32', b=32, sg=True)
I16 = T('int', 'i16', b=16, sg=True)
U8 = T('int', 'u8', b=8, sg=False)
U32 = T('int', 'u32', b=32, sg=False)
I8 = T('int', 'i8', b=8, sg=True)
F64 = T('flt', 'f64')
F32 = T('flt', 'f32')
BOOL = T('bool', 'bool')
SCAL = [I64, I64, I64, I32, I16, U8, U32, I8, F64, F32, BOOL]

def zero(t):
    if t.kind == 'struct':
        return [zero(f) for _, f in t.fields]
    if t.kind == 'arr':
        return [zero(t.elem) for _ in range(t.n)]
    if t.kind == 'enum':
        return [0] + [zero(f) for _, f in t.vars[0][1]]
    return 0

def dc(v):
    return [dc(x) for x in v] if isinstance(v, list) else v

class Thrown(Exception):

    def __init__(s, t, v):
        s.t, s.v = (t, v)

class Ret(Exception):

    def __init__(s, v):
        s.v = v

class Fuel(Exception):
    pass

class G:

    def __init__(s, seed, thr=True):
        s.thr = thr
        s.r = random.Random(seed)
        s.uid = 0
        s.types = []
        s.enums = []
        s.fns = []
        s.globs = []
        s.out = []
        s.fuel = 0

    def ch(s, p):
        return s.r.random() < p

    def nm(s, b):
        s.uid += 1
        return b + str(s.uid)

    def size(s, t):
        if t.kind == 'int':
            return t.b // 8
        if t.kind == 'flt':
            return 8 if t is F64 else 4
        if t.kind == 'bool':
            return 1
        if t.kind == 'struct':
            return sum((s.size(f) for _, f in t.fields))
        if t.kind == 'arr':
            return t.n * s.size(t.elem)
        return 4 + max([sum((s.size(f) for _, f in fs)) for _, fs in t.vars] + [0])

    def mk_types(s):
        r = s.r
        for _ in range(r.randint(2, 4)):
            name = s.nm('S')
            fields = []
            for i in range(r.randint(1, 5)):
                k = r.random()
                prev = [t for t in s.types if s.size(t) < 80]
                if k < 0.2 and prev:
                    ft = r.choice(prev)
                elif k < 0.4:
                    ft = s.arr(r.choice(SCAL[:10] + [t for t in prev if s.size(t) < 30]), r.randint(1, 5))
                else:
                    ft = r.choice(SCAL)
                fields.append(('f%d' % i, ft))
            s.types.append(T('struct', name, fields=fields))
            s.out.append('%sstruct %s { %s }' % ('@layout(c)\n' if s.ch(0.15) else '', name, ' '.join(('%s: %s;' % (f, t.name) for f, t in fields))))
        for _ in range(r.randint(1, 3)):
            name = s.nm('E')
            vs = []
            for i in range(r.randint(2, 4)):
                fs = [] if i and s.ch(0.3) else [('p%d' % j, r.choice(SCAL + [t for t in s.types if s.size(t) < 60] + [s.arr(r.choice(SCAL[:8]), r.randint(1, 4))])) for j in range(r.randint(1, 3))]
                vs.append(('V%d' % i, fs))
            e = T('enum', name, vars=vs)
            s.types.append(e)
            s.enums.append(e)
            s.out.append('enum %s { %s }' % (name, ', '.join((v + (' { %s }' % ', '.join(('%s: %s' % (f, t.name) for f, t in fs)) if fs else '') for v, fs in vs))))
        for _ in range(r.randint(1, 3)):
            s.types.append(s.arr(r.choice(SCAL[:10] + [t for t in s.types if t.kind == 'struct' and s.size(t) < 40]), r.randint(1, 6)))

    def arr(s, e, n):
        if e.kind == 'arr':
            e = I64
        return T('arr', '%s[%d]' % (e.name, n), elem=e, n=n)

    def paths(s, sc, want, depth=0):
        """places (text, get, set, type) of the wanted type inside the variables in scope"""
        out = []

        def walk(txt, get, put, t, d):
            if want(t):
                out.append((txt, get, put, t))
            if d > 3:
                return
            if t.kind == 'struct':
                for i, (f, ft) in enumerate(t.fields):
                    walk(txt + '.' + f, lambda e, g=get, i=i: g(e)[i], lambda e, v, g=get, i=i: g(e).__setitem__(i, v), ft, d + 1)
            elif t.kind == 'arr':
                if s.ch(0.5) and sc['idx']:
                    iv = s.r.choice(sc['idx'])
                    n = t.n
                    walk('%s[(%s %% %d)]' % (txt, iv, n), lambda e, g=get, iv=iv, n=n: g(e)[e['l'][iv] % n], lambda e, v, g=get, iv=iv, n=n: g(e).__setitem__(e['l'][iv] % n, v), t.elem, d + 1)
                else:
                    i = s.r.randrange(t.n)
                    walk('%s[%d]' % (txt, i), lambda e, g=get, i=i: g(e)[i], lambda e, v, g=get, i=i: g(e).__setitem__(i, v), t.elem, d + 1)
        for v, t in sc['vars']:
            walk(v, lambda e, v=v: e['l'][v], lambda e, x, v=v: e['l'].__setitem__(v, x), t, 0)
        for v, t in s.globs:
            walk(v, lambda e, v=v: e['g'][v], lambda e, x, v=v: e['g'].__setitem__(v, x), t, 0)
        return out

    def i64(s, sc, d=0):
        r = s.r
        k = r.random()
        if k < 0.18 or d > 3:
            v = r.randint(-50, 300)
            return ('(%d)' % v, lambda e: v)
        if k < 0.62:
            ps = s.paths(sc, lambda t: t.kind in ('int', 'flt', 'bool'))
            if ps:
                txt, get, _, t = r.choice(ps)
                if t is I64:
                    return (txt, get)
                if t is BOOL:
                    return ('(%s ? 1 : 0)' % txt, get)
                return ('(%s as i64)' % txt, get)
        if k < 0.74:
            c = s.call(sc, I64, d + 1)
            if c:
                return c
        if k < 0.8:
            a, f = s.i64(sc, d + 1)
            b, g = s.i64(sc, d + 1)
            c, h = s.cond(sc, d + 1)
            return ('(%s ? %s : %s)' % (c, a, b), lambda e: f(e) if h(e) else g(e))
        a, f = s.i64(sc, d + 1)
        b, g = s.i64(sc, d + 1)
        op = r.choice('+-*^&|')
        fn = {'+': lambda x, y: x + y, '-': lambda x, y: x - y, '*': lambda x, y: x * y, '^': lambda x, y: x ^ y, '&': lambda x, y: x & y, '|': lambda x, y: x | y}[op]

        def ev(e):
            x = f(e)
            y = g(e)
            return wrap(fn(x, y), 64, True)
        return ('(%s %s %s)' % (a, op, b), ev)

    def cond(s, sc, d=0):
        a, f = s.i64(sc, d + 1)
        b, g = s.i64(sc, d + 1)
        op = s.r.choice(['<', '>', '==', '!=', '<='])
        fn = {'<': lambda x, y: x < y, '>': lambda x, y: x > y, '==': lambda x, y: x == y, '!=': lambda x, y: x != y, '<=': lambda x, y: x <= y}[op]

        def ev(e):
            x = f(e)
            y = g(e)
            return fn(x, y)
        return ('(%s %s %s)' % (a, op, b), ev)

    def expr(s, sc, t, d=0, lit_ok=False):
        r = s.r
        if t.kind in ('int', 'flt', 'bool'):
            if t is not I64 and s.ch(0.25):
                ps = s.paths(sc, lambda x: x is t)
                if ps:
                    p = r.choice(ps)
                    return (p[0], p[1])
            if t is BOOL:
                c, f = s.cond(sc, d)
                return (c, lambda e: int(f(e)))
            a, f = s.i64(sc, d)
            if t is I64:
                return (a, f)
            if t.kind == 'flt':
                return ('((%s & 1023) as %s)' % (a, t.name), lambda e: f(e) & 1023)
            return ('(%s as %s)' % (a, t.name), lambda e: wrap(f(e), t.b, t.sg))
        k = r.random()
        if k < 0.4 or d > 3:
            ps = s.paths(sc, lambda x: x.name == t.name)
            if ps:
                p = r.choice(ps)
                return (p[0], lambda e: dc(p[1](e)))
        if k < 0.6 and d < 4:
            c = s.call(sc, t, d + 1)
            if c:
                return c
        if k < 0.75 and d < 3 and (t.kind != 'arr'):
            c, h = s.cond(sc, d + 1)
            a, f = s.expr(sc, t, d + 1)
            b, g = s.expr(sc, t, d + 1)
            return ('(%s ? %s : %s)' % (c, a, b), lambda e: f(e) if h(e) else g(e))
        if t.kind == 'struct':
            fs = [s.expr(sc, ft, d + 1, True) for _, ft in t.fields]
            return ('%s { %s }' % (t.name, ', '.join(('%s: %s' % (n, x[0]) for (n, _), x in zip(t.fields, fs)))), lambda e: [x[1](e) for x in fs])
        if t.kind == 'enum':
            i = r.randrange(len(t.vars))
            v, fl = t.vars[i]
            fs = [s.expr(sc, ft, d + 1, True) for _, ft in fl]
            return ('%s::%s%s' % (t.name, v, ' { %s }' % ', '.join(('%s: %s' % (n, x[0]) for (n, _), x in zip(fl, fs))) if fl else ''), lambda e: [i] + [x[1](e) for x in fs])
        if lit_ok:
            fs = [s.expr(sc, t.elem, d + 1, True) for _ in range(t.n)]
            return ('[%s]' % ', '.join((x[0] for x in fs)), lambda e: [x[1](e) for x in fs])
        ps = s.paths(sc, lambda x: x.name == t.name)
        if ps:
            p = r.choice(ps)
            return (p[0], lambda e: dc(p[1](e)))
        return s.call(sc, t, d + 1, True)
    nocall = False

    def call(s, sc, t, d, must=False):
        if s.nocall and t.kind != 'int':
            return None
        c = [f for f in s.fns if f['ret'].name == t.name and (sc['thr'] or not f['throws'])]
        if not c:
            return None
        f = s.r.choice(c)
        a = [s.expr(sc, pt, d + 1, True) for _, pt in f['params']]

        def ev(e):
            vals = [x[1](e) for x in a]
            return dc(f['run'](e, vals))
        return ('%s(%s)' % (f['name'], ', '.join((x[0] for x in a))), ev)

    def block(s, sc, n, d):
        inner = dict(sc, vars=list(sc['vars']), idx=list(sc['idx']))
        ss = [x for x in (s.stmt(inner, d) for _ in range(n)) if x]

        def run(e):
            for x in ss:
                x[1](e)
        return (sum((x[0] for x in ss), []), run)

    def stmt(s, sc, d=0):
        r = s.r
        k = r.random()

        def tick(e):
            s.fuel -= 1
            if s.fuel < 0:
                raise Fuel()
        if k < 0.28:
            t = r.choice(s.types + [I64])
            x = s.expr(sc, t, 1, True)
            if x is None:
                return None
            v = s.nm('v')

            def run(e):
                tick(e)
                e['l'][v] = x[1](e)
            sc['vars'].append((v, t))
            return (['let mut %s: %s = %s;' % (v, t.name, x[0])], run)
        if k < 0.55:
            ps = [p for p in s.paths(sc, lambda t: True) if not p[0].startswith('i_')]
            if not ps:
                return None
            agg = [p for p in ps if p[3].kind in ('struct', 'enum', 'arr')]
            p = r.choice(agg if agg and s.ch(0.6) else ps)
            x = s.expr(sc, p[3], 1, p[3].kind != 'arr')
            if x is None:
                return None

            def run(e):
                tick(e)
                v = x[1](e)
                p[2](e, v)
            return (['%s = %s;' % (p[0], x[0])], run)
        if k < 0.65:
            a, f = s.i64(sc, 1)

            def run(e):
                tick(e)
                v = f(e)
                e['g']['H'] = wrap(e['g']['H'] * 31 + v, 64, True)
            v = s.nm('h')
            return (['let %s: i64 = %s;' % (v, a), 'H = H * 31 + %s;' % v], run)
        if d > 2:
            return None
        if k < 0.74:
            c, h = s.cond(sc, 1)
            a = s.block(sc, r.randint(1, 3), d + 1)
            b = s.block(sc, r.randint(0, 2), d + 1)

            def run(e):
                tick(e)
                (a if h(e) else b)[1](e)
            return (['if (%s) {' % c] + a[0] + ['} else {'] + b[0] + ['}'], run)
        if k < 0.83:
            iv = s.nm('i_')
            n = r.randint(1, 5)
            inner = dict(sc, vars=list(sc['vars']) + [(iv, I64)], idx=sc['idx'] + [iv])
            b = s.block(inner, r.randint(1, 4), d + 1)

            def run(e):
                for i in range(n):
                    tick(e)
                    e['l'][iv] = i
                    b[1](e)
            return (['for (let mut %s: i64 = 0; %s < %d; %s = %s + 1) {' % (iv, iv, n, iv, iv)] + b[0] + ['}'], run)
        if k < 0.92 and s.enums:
            t = r.choice(s.enums)
            s.nocall = True
            x = s.expr(sc, t, 3)
            s.nocall = False
            if x is None:
                return None
            arms = []
            lines = ['match (%s) {' % x[0]]
            for i, (v, fl) in enumerate(t.vars):
                bs = [s.nm('b') for _ in fl]
                inner = dict(sc, vars=list(sc['vars']) + [], idx=list(sc['idx']), bind=1)
                cp = [s.nm('v') for _ in fl]
                inner['vars'] += [(c, ft) for c, (_, ft) in zip(cp, fl)]
                b = s.block(inner, r.randint(1, 3), d + 1)
                lines += ['%s::%s%s => {' % (t.name, v, ' { %s }' % ', '.join((f for f, _ in fl)) if fl else '')] + ['let mut %s: %s = %s;' % (c, ft.name, f) for c, (f, ft) in zip(cp, fl)] + b[0] + ['},']
                arms.append((cp, b))

            def run(e):
                tick(e)
                v = x[1](e)
                cp, b = arms[v[0]]
                for c, y in zip(cp, v[1:]):
                    e['l'][c] = dc(y)
                b[1](e)
            return (lines + ['}'], run)
        if s.enums and s.thr:
            t = r.choice(s.enums)
            inner = dict(sc, vars=list(sc['vars']), thr=True)
            a = s.block(inner, r.randint(1, 4), d + 1)
            outs = []
            lines = ['try {'] + a[0] + ['}']
            for t in s.enums:
                v = s.nm('v')
                c = s.block(dict(sc, vars=list(sc['vars']) + [(v, t)]), r.randint(1, 3), d + 1)
                outs.append((t, v, c))
                lines += ['catch (%s: %s) {' % (v, t.name)] + c[0] + ['}']

            def run(e):
                tick(e)
                try:
                    a[1](e)
                except Thrown as x:
                    for t, v, c in outs:
                        if t is x.t:
                            e['l'][v] = dc(x.v)
                            c[1](e)
                            return
                    raise
            return (lines, run)
        return None

    def func(s):
        r = s.r
        name = s.nm('fn')
        ps = [(s.nm('p'), r.choice(s.types + [I64, I64, I32, U8, F64, F32])) for _ in range(r.randint(0, 6))]
        ret = r.choice(s.types + [I64])
        throws = s.thr and bool(s.enums) and s.ch(0.35)
        sc = {'vars': list(ps), 'idx': [], 'thr': throws}
        body = []
        for _ in range(r.randint(0, 5)):
            x = s.stmt(sc)
            if x:
                body.append(x)
        if throws:
            t = r.choice(s.enums)
            c, h = s.cond(sc, 1)
            s.nocall = True
            x = s.expr(sc, t, 3)
            s.nocall = False
            if x:

                def th(e, t=t, x=x, h=h):
                    if h(e):
                        raise Thrown(t, x[1](e))
                body.append((['if (%s) { throw %s; }' % (c, x[0])], th))
        rx = s.expr(sc, ret, 1, True)
        if rx is None:
            return

        def run(e, vals):
            s.fuel -= 1
            if s.fuel < 0:
                raise Fuel()
            e2 = {'g': e['g'], 'l': {p: dc(v) for (p, _), v in zip(ps, vals)}}
            for b in body:
                b[1](e2)
            return rx[1](e2)
        s.out.append('fn %s(%s) -> %s {' % (name, ', '.join(('%s: %s' % (p, t.name) for p, t in ps)), ret.name))
        s.out += ['    ' + l for b in body for l in b[0]] + ['    return %s;' % rx[0], '}']
        s.fns.append({'name': name, 'params': ps, 'ret': ret, 'throws': throws, 'run': run})

    def fold(s, txt, t, get):
        if t.kind == 'struct':
            for i, (f, ft) in enumerate(t.fields):
                yield from s.fold(txt + '.' + f, ft, lambda v, g=get, i=i: g(v)[i])
        elif t.kind == 'arr':
            for i in range(t.n):
                yield from s.fold('%s[%d]' % (txt, i), t.elem, lambda v, g=get, i=i: g(v)[i])
        elif t.kind == 'enum':
            yield ('tag', txt, t, get)
        elif t is BOOL:
            yield ('v', '(%s ? 1 : 0)' % txt, t, get)
        else:
            yield ('v', txt if t is I64 else '(%s as i64)' % txt, t, get)

    def prog(s):
        r = s.r
        s.mk_types()
        s.out.append('global H: i64 = 7;')
        genv = {'H': 7}
        for _ in range(r.randint(2, 5)):
            t = r.choice(s.types + [I64])
            g = s.nm('g')
            s.globs.append((g, t))
            s.out.append('global %s: %s%s;' % (g, t.name, ' = 0' if t is I64 else ''))
            genv[g] = zero(t)
        for _ in range(r.randint(3, 8)):
            s.func()
        sc = {'vars': [], 'idx': [], 'thr': True}
        body = []
        for _ in range(r.randint(4, 12)):
            x = s.stmt(sc)
            if x:
                body.append(x)
        folds = []

        def folder(name, t, glob):
            ls = []
            evs = []
            for k, txt, ft, get in s.fold(name, t, lambda v: v):
                if k == 'v':
                    ls.append('H = H * 31 + %s;' % txt)
                    evs.append(get)
                else:
                    ls.append('match (%s) {' % txt)
                    arm = []
                    for i, (v, fl) in enumerate(ft.vars):
                        sub = []
                        for j, (f, xt) in enumerate(fl):
                            for kk, t2, _, g2 in s.fold(f, xt, lambda v: v):
                                if kk == 'v':
                                    sub.append((t2, j, g2))
                        ls.append('%s::%s%s => { H = H * 31 + %d; %s },' % (ft.name, v, ' { %s }' % ', '.join((f for f, _ in fl)) if fl else '', i + 1, ' '.join(('H = H * 31 + %s;' % a for a, _, _ in sub))))
                        arm.append(sub)
                    ls.append('}')
                    evs.append((get, arm))

            def run(e):
                if not glob and name not in e['l']:
                    return
                v = e['g' if glob else 'l'][name]
                for ev in evs:
                    if isinstance(ev, tuple):
                        x = ev[0](v)
                        e['g']['H'] = wrap(e['g']['H'] * 31 + x[0] + 1, 64, True)
                        for _, j, g2 in ev[1][x[0]]:
                            e['g']['H'] = wrap(e['g']['H'] * 31 + g2(x[1 + j]), 64, True)
                    else:
                        e['g']['H'] = wrap(e['g']['H'] * 31 + ev(v), 64, True)
            return (ls, run)
        lf = [folder(v, t, False) for v, t in sc['vars']]
        gf = [folder(v, t, True) for v, t in s.globs]
        s.out += ['fn work() -> i64 {'] + ['    ' + l for b in body for l in b[0]] + ['    ' + l for f in lf for l in f[0]] + ['    return 0;', '}']
        s.out += ['fn main() -> i64 {', '    try { work(); }' if s.thr else '    work();']
        if s.thr:
            for i, t in enumerate(s.enums):
                arms = []
                for j, (v, fl) in enumerate(t.vars):
                    names = ' { %s }' % ', '.join((f for f, _ in fl)) if fl else ''
                    adds = ''.join((' H = H * 31 + %s;' % ('(%s ? 1 : 0)' % f if ft.kind == 'bool' else f if ft is I64 else '(%s as i64)' % f) for f, ft in fl if ft.kind in ('int', 'bool')))
                    arms.append('%s::%s%s => { H = H * 31 + %d;%s },' % (t.name, v, names, j, adds))
                s.out.append('    catch (c%d: %s) { H = H * 31 + %d; match (c%d) { %s } }' % (i, t.name, i + 11, i, ' '.join(arms)))
        s.out += ['    ' + l for f in gf for l in f[0]] + ['    return H;', '}']
        e = {'g': genv, 'l': {}}
        s.fuel = 20000
        try:
            for b in body:
                b[1](e)
            for f in lf:
                f[1](e)
        except Thrown as x:
            h = (e['g']['H'] * 31 + s.enums.index(x.t) + 11) * 31 + x.v[0]
            for (_, ft), fv in zip(x.t.vars[x.v[0]][1], x.v[1:]):
                if ft.kind in ('int', 'bool'):
                    h = h * 31 + int(fv)
            e['g']['H'] = wrap(h, 64, True)
        for f in gf:
            f[1](e)
        return '// model: %d\n' % e['g']['H'] + '\n'.join(s.out) + '\n'

def generate(seed, thr=True):
    for k in range(50):
        try:
            return G(seed * 64 + k, thr).prog()
        except (Fuel, RecursionError, TypeError):
            continue
    return None


if __name__ == '__main__':
    a = argparse.ArgumentParser()
    a.add_argument('--seed', type=int, default=1)
    a = a.parse_args()
    print(generate(a.seed), end='')
