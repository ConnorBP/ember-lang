#!/usr/bin/env python3
"""Small functions of loops over a few locals and parameters: what a register allocator, load skipping and store fusing meet."""
import random, argparse

def generate(seed):
    r = random.Random(seed)
    out = ['global GI: i64[8] = [3, -7, 11, 250, -1, 65537, 2, 9];', 'global GF: f64[4] = [0.5, -2.25, 3.0, 100.125];', 'global G0: i64 = 5;', 'global GD: f64 = 1.5;']
    u = [0]
    fns = []

    def nm(b):
        u[0] += 1
        return b + str(u[0])
    T = r.choice([['i64'], ['i64', 'f64'], ['i64', 'f64', 'f32'], ['i64', 'i32', 'f64'], ['i64', 'u8', 'i32', 'u32', 'u64'], ['f64', 'i64'], ['i64', 'bool']])

    def lit(t):
        if t == 'f64':
            return r.choice(['0.5', '1.25', '-3.0', '2.0', '0.1', '1000.5'])
        if t == 'f32':
            return r.choice(['0.5f', '1.25f', '-3.0f', '2.0f', '7.75f'])
        if t == 'bool':
            return r.choice(['true', 'false'])
        v = r.choice([0, 1, 2, 3, 5, 7, 10, 63, 255, 1000]) if t in ('u8', 'u32', 'u64') else r.choice([0, 1, -1, 2, 3, 5, 7, 10, 63, 255, -300, 1000, 70000, 1 << 33, -(1 << 40)])
        if t == 'u8':
            v &= 255
        if t == 'i32' and abs(v) > 1 << 31:
            v = 77
        return '(%d)' % v if t == 'i64' else '(%d as %s)' % (v, t)

    def e(t, vs, d=0):
        c = [v for v, x in vs if x == t]
        k = r.random()
        if d > 2 or k < 0.5:
            return r.choice(c) if c and r.random() < 0.85 else lit(t)
        if t == 'bool':
            a = r.choice([x for x in T if x != 'bool'] or ['i64'])
            return '(%s %s %s)' % (e(a, vs, d + 1), r.choice(['<', '>', '==', '!=', '<=', '>=']), e(a, vs, d + 1))
        if k < 0.56:
            o = r.choice([x for x in T if x not in ('bool', t)] or [t])
            if o != t and (not (o in ('f64', 'f32') and t != 'f64' and (t != 'f32') and False)):
                if t in ('f64', 'f32') and o not in ('f64', 'f32'):
                    return '((%s & %s) as %s)' % (e(o, vs, d + 1), '1023' if o == 'i64' else '(%d as %s)' % (127, o), t)
                if t not in ('f64', 'f32') and o in ('f64', 'f32'):
                    return '(%s as %s)' % (e(o, vs, d + 1), t) if t == 'i64' else lit(t)
                return '(%s as %s)' % (e(o, vs, d + 1), t)
        if k < 0.61:
            return '(%s ? %s : %s)' % (e('i64', vs, d + 2) + ' > ' + lit('i64'), e(t, vs, d + 1), e(t, vs, d + 1))
        if t == 'i64' and k < 0.67:
            return 'GI[%s & 7]' % e('i64', vs, d + 1)
        if t == 'f64' and k < 0.67:
            return 'GF[%s & 3]' % e('i64', vs, d + 1)
        if k < 0.73:
            f = [f for f in fns if f[2] == t]
            if f:
                f = r.choice(f)
                return '%s(%s)' % (f[0], ', '.join((e(x, vs, d + 2) for x in f[1])))
        if t in ('f64', 'f32'):
            return '(%s %s %s)' % (e(t, vs, d + 1), r.choice('+-*/+-*%') if r.random() < 0.9 else '-', e(t, vs, d + 1))
        op = r.choice(['+', '-', '*', '+', '-', '*', '&', '|', '^', '<<', '>>', '/', '%'])
        b = e(t, vs, d + 1)
        if op in ('<<', '>>'):
            b = '(%s & %s)' % (b, '(7 as %s)' % t if t != 'i64' else '15')
        if op in ('/', '%') and r.random() < 0.9:
            b = '(%s | %s)' % (b, '1' if t == 'i64' else '(1 as %s)' % t)
        return '(%s %s %s)' % (e(t, vs, d + 1), op, b)

    def body(vs, depth, ind, n):
        vs = list(vs)
        L = []
        for _ in range(n):
            k = r.random()
            mv = [(v, t) for v, t in vs if v[0] == 'x']
            if k < 0.2 or not mv:
                t = r.choice(T)
                v = nm('x')
                L.append(ind + 'let mut %s: %s = %s;' % (v, t, e(t, vs)))
                vs.append((v, t))
            elif k < 0.62:
                v, t = r.choice(mv)
                w = e(t, vs, r.choice([0, 1, 2]))
                if t != 'bool' and r.random() < 0.55:
                    w = r.choice(['%s %s %s' % (e(t, vs, 3), r.choice('+-*'), v), '%s %s %s' % (v, r.choice('+-*'), e(t, vs, 3)), '%s - %s' % (w, v)])
                L.append(ind + '%s = %s;' % (v, w))
            elif k < 0.68 and [1 for _, t in mv if t not in ('bool',)]:
                v, t = r.choice([m for m in mv if m[1] != 'bool'])
                L.append(ind + '%s %s= %s;' % (v, r.choice('+-*'), e(t, vs, 2)))
            elif k < 0.73:
                L.append(ind + r.choice(['GI[%s & 7] = %s;' % (e('i64', vs, 2), e('i64', vs, 1)), 'G0 = %s;' % e('i64', vs, 1), '{ let nz: f64 = %s; GD = nz == nz ? nz : 0.0; }' % e('f64', vs, 1) if 'f64' in T else 'G0 = G0 + 1;']))
            elif depth < 3 and k < 0.9:
                i = nm('lp')
                c = r.randint(2, 6)
                inner = vs + [(i, 'i64')]
                if r.random() < 0.5:
                    L += [ind + 'for (let mut %s: i64 = 0; %s < %d; %s = %s + 1) {' % (i, i, c, i, i)] + body(inner, depth + 1, ind + '  ', r.randint(1, 5)) + [ind + '}']
                else:
                    L += [ind + 'let mut %s: i64 = %d;' % (i, c), ind + 'while (%s > 0) {' % i] + body(inner, depth + 1, ind + '  ', r.randint(1, 5)) + [ind + '  %s = %s - 1;' % (i, i), ind + '}']
                    vs.append((i, 'i64'))
            elif depth < 3:
                L += [ind + 'if (%s) {' % e('bool', vs, 1)] + body(vs, depth + 1, ind + '  ', r.randint(1, 3)) + [ind + '} else {'] + body(vs, depth + 1, ind + '  ', r.randint(0, 2)) + [ind + '}']
        if depth == 0:
            L.append(('R', vs))
        return L
    for _ in range(r.randint(1, 4)):
        ps = [(nm('a'), r.choice(T)) for _ in range(r.randint(0, 7))]
        t = r.choice(T)
        n = nm('f')
        b = body(ps, 0, '    ', r.randint(3, 9))
        vs = b.pop()[1]
        out += ['fn %s(%s) -> %s {' % (n + '_', ', '.join(('%s: %s' % p for p in ps)), t)] + b + ['    return %s;' % e(t, vs), '}']
        fns.append((n + '_', [p[1] for p in ps], t))
    m = ['fn main() -> i64 {', '    let mut h: i64 = 1;']
    for n, ps, t in fns * 2:
        c = '%s(%s)' % (n, ', '.join((lit(x) for x in ps)))
        v = nm('r')
        m.append('    let %s: %s = %s;' % (v, t, c))
        if t in ('f64', 'f32'):
            m += ['    h = h * 31 + ((%s == %s && %s < %s && %s > %s) ? (%s * %s) as i64 : 7);' % (v, v, v, '1e9' + ('f' if t == 'f32' else ''), v, '-1e9' + ('f' if t == 'f32' else ''), v, '16.0' + ('f' if t == 'f32' else ''))]
        else:
            m.append('    h = h * 31 + %s;' % ('(%s ? 1 : 0)' % v if t == 'bool' else v if t == 'i64' else '(%s as i64)' % v))
    m += ['    for (let mut i: i64 = 0; i < 8; i = i + 1) { h = h * 31 + GI[i]; }', '    if (!(GD == GD)) { GD = 0.0; }', '    return h + G0;', '}']
    return '\n'.join(out + m) + '\n'


if __name__ == '__main__':
    a = argparse.ArgumentParser()
    a.add_argument('--seed', type=int, default=1)
    a = a.parse_args()
    print(generate(a.seed), end='')
