#!/usr/bin/env python3
"""dump.py - capture one Ember Pocket frame as palette indices.

usage: python3 dump.py NAME CART TICK [--input SPEC] [--saves-in PATH] [--seed S] [--watch NAMES]
                       [--label TEXT] [--out DIR] [--scale K]

Runs the repo's console_run (built at HEAD, read only) with --dump TICK, reads the PPM it writes
(already palette-applied, 3x), maps each pixel back to its palette index, checks the FNV-1a of the
recovered indices against the fnv console_run printed for that tick, and writes into DIR:
  NAME.idx      raw 160*144 bytes, row-major, one palette index 0..15 per pixel (no header)
  NAME_1x.png   the exact 160x144 frame as an indexed (P mode) PNG with the 16-colour palette
  NAME.png      a K x (default 6x) nearest-neighbour upscale with a label bar under it
  NAME.run.txt  console_run's stdout (load line, dump line with fnv, any --watch values)
"""
import argparse, json, os, subprocess, sys, tempfile
from PIL import Image, ImageDraw, ImageFont

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..'))
RUN = REPO + '/build/console_run'
W, H = 160, 144
HERE = os.path.dirname(os.path.abspath(__file__))
PAL = json.load(open(os.path.join(HERE, 'palette.json')))['colors']
RGB = [tuple(int(c['hex'][i:i + 2], 16) for i in (1, 3, 5)) for c in PAL]
INV = {rgb: i for i, rgb in enumerate(RGB)}


def fnv1a(b):
    h = 2166136261
    for x in b:
        h ^= x
        h = (h * 16777619) & 0xffffffff
    return h


def read_ppm(path):
    data = open(path, 'rb').read()
    # header: P6\n<w> <h>\n255\n
    parts = data.split(b'\n', 3)
    assert parts[0] == b'P6', 'not a P6 ppm'
    w, h = map(int, parts[1].split())
    assert parts[2] == b'255'
    return w, h, parts[3]


def font(sz):
    for p in ('/System/Library/Fonts/Menlo.ttc', '/System/Library/Fonts/SFNSMono.ttf', '/Library/Fonts/Arial.ttf'):
        try:
            return ImageFont.truetype(p, sz)
        except Exception:
            pass
    return ImageFont.load_default()


def labelled(idx, label, k):
    im = Image.frombytes('P', (W, H), bytes(idx))
    flat = []
    for r, g, b in RGB:
        flat += [r, g, b]
    im.putpalette(flat + [0] * (768 - len(flat)))
    big = im.convert('RGB').resize((W * k, H * k), Image.NEAREST)
    f = font(22)
    lines = []
    for para in label.split('\n'):          # wrap every line to the image width (never clip a label)
        words, cur = para.split(' '), ''
        for w in words:
            t = (cur + ' ' + w) if cur else w
            if f.getlength(t) <= W * k - 20 or not cur: cur = t
            else: lines.append(cur); cur = w
        lines.append(cur)
    assert all(f.getlength(ln) <= W * k - 20 for ln in lines), lines
    bar = 14 + 28 * len(lines)
    out = Image.new('RGB', (W * k, H * k + bar), (18, 20, 28))
    out.paste(big, (0, 0))
    d = ImageDraw.Draw(out)
    for i, ln in enumerate(lines):
        d.text((10, H * k + 8 + 28 * i), ln, fill=(221, 229, 238), font=f)
    return im, out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('name'); ap.add_argument('cart'); ap.add_argument('tick', type=int)
    ap.add_argument('--input', default='none'); ap.add_argument('--saves-in'); ap.add_argument('--seed')
    ap.add_argument('--watch'); ap.add_argument('--label'); ap.add_argument('--out', default=HERE)
    ap.add_argument('--scale', type=int, default=6)
    a = ap.parse_args()
    with tempfile.TemporaryDirectory(dir=os.path.join(HERE, 'tmp') if os.path.isdir(os.path.join(HERE, 'tmp')) else None) as td:
        cmd = [RUN, a.cart, '--ticks', str(a.tick), '--input', a.input, '--dump', str(a.tick), '--out', td, '--quiet']
        if a.saves_in: cmd += ['--saves-in', a.saves_in]
        if a.seed: cmd += ['--seed', a.seed]
        if a.watch: cmd += ['--watch', a.watch]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit('console_run failed (%d):\n%s\n%s' % (r.returncode, r.stdout, r.stderr))
        w, h, px = read_ppm(os.path.join(td, 'frame_%d.ppm' % a.tick))
    k = w // W
    assert w == W * k and h == H * k, (w, h)
    idx = bytearray(W * H)
    for y in range(H):
        row = (y * k) * w * 3
        for x in range(W):
            o = row + x * k * 3
            idx[y * W + x] = INV[(px[o], px[o + 1], px[o + 2])]
    got = fnv1a(idx)
    want = None
    for ln in r.stdout.splitlines():
        if ln.startswith('dump t=%d ' % a.tick):
            want = int(ln.split('fnv=')[1].split()[0], 16)
    assert want is not None, r.stdout
    assert got == want, 'fnv mismatch %08x vs console_run %08x (palette not injective?)' % (got, want)
    os.makedirs(a.out, exist_ok=True)
    base = os.path.join(a.out, a.name)
    open(base + '.idx', 'wb').write(bytes(idx))
    label = a.label or a.name
    label = '%s\nt=%d  fnv=%08x  (%dx nearest)' % (label, a.tick, got, a.scale)
    im1, big = labelled(idx, label, a.scale)
    im1.save(base + '_1x.png')
    big.save(base + '.png')
    hist = [0] * 16
    for v in idx: hist[v] += 1
    open(base + '.run.txt', 'w').write('$ ' + ' '.join(cmd).replace(REPO + '/', '') + '\n' + r.stdout +
        'index histogram: ' + ' '.join('%d:%d' % (i, n) for i, n in enumerate(hist) if n) + '\n')
    print('%s t=%d fnv=%08x  %s' % (a.name, a.tick, got, ' '.join('%d:%d' % (i, n) for i, n in enumerate(hist) if n)))


if __name__ == '__main__':
    main()
