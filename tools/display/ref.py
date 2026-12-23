#!/usr/bin/env python3
"""ref.py - CPU reference of the final Ember Pocket display pipeline (SPEC.md sections 4-6).

It mirrors display.js pass by pass, with 8-bit storage at every framebuffer object and GL sampling rules:

  CPU    LUT 16 x 256 RGBA8, integer maths only (SPEC 4.2):
           rows 0..100     rgb = shown colour at level r    = (P * eff(r) + 50) // 100     a = accept (self-cut)
           rows 128..228   rgb = bloom emission at level r  = min(255, (shown * E + 128) >> 8), E = round(256 sqrt(w * tint))
  P1     emit    80 x 72: sqrt(mean of the 4 game pixels' emission^2)                   (gamma-2 light, sqrt-encoded)
  P2/P3  blur1   80 x 72: 9-tap Gaussian H then V on decoded taps, re-encoded
  P4/P5  blur2   40 x 36: taps on 2x2 texel corners of P3 (LINEAR = mean of encoded), H then V
  P6     composite 160s x 144s: c = shown^2; first device row/col of a cell x (1 - gap); screen-add
         bloom = (k1 b1^2 + k2 b2^2) x accept; x vignette; out = sqrt(c). FX off: out = shown, exactly.

It also carries today's shader (web/console/render.js:12-45 at HEAD 5278811) for the comparison column.

  python3 ref.py --lut [preset]     print the LUT rows at 100/60/30
  python3 ref.py --stats            the measurements in SPEC section 6.4 (writes out/stats.txt)
"""
import json, math, os, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
FRAMES = os.path.join(HERE, 'frames')
OUT = os.path.join(HERE, 'out')   # generated files (gitignored)
W, H = 160, 144
PRESETS_JSON = json.load(open(os.path.join(HERE, 'presets.json')))
PRESETS = PRESETS_JSON['presets']
PAL = np.array([c['rgb'] for c in json.load(open(os.path.join(FRAMES, 'palette.json')))['colors']], np.int64)
NAMES = [c['name'] for c in json.load(open(os.path.join(FRAMES, 'palette.json')))['colors']]
AMBIENT = 255          # light-plane value meaning "follow the backlight" (phase 2)


def load_idx(name):
    return (np.fromfile(os.path.join(FRAMES, name + '.idx'), np.uint8).reshape(H, W) & 15).astype(np.int64)


def q8(x):
    return np.round(np.clip(x, 0.0, 1.0) * 255.0) / 255.0


def up(a, s):
    return np.repeat(np.repeat(a, s, 0), s, 1)


# ------------------------------------------------------------------ the LUT (integer contract, SPEC 4.2)
def eff_level(r, floor=0):
    r = max(0, min(100, int(r)))
    return floor + ((100 - floor) * r + 50) // 100


DEFAULT_GLOW = [0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 32, 48, 64, 80, 96, 0,
                0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255, 255, 255, 0]


def ramp_weight(P, g):
    """The bloom weight of glow value g (0..96): mark n (16 per mark) has the look's weight of slot 8 + n; between marks it is
    interpolated piecewise-linearly (a palette_fade mixes glow bytes)."""
    g = max(0, min(96, int(g)))
    n, frac = g >> 4, g & 15
    w0 = 0.0 if n == 0 else P['w'][8 + n]
    if frac == 0:
        return w0
    return w0 + (P['w'][8 + n + 1] - w0) * frac / 16.0


def tint_at(P, c, warm):
    """warmth 255: the look's halo filter, 0: none (the slot's own colour), between: mixed."""
    if warm >= 255:
        return P['tint'][c]
    if warm <= 0:
        return 1.0
    return 1.0 + (P['tint'][c] - 1.0) * warm / 255.0


def e256(P, glow=None):
    """Per index and channel: round(256 * sqrt(w * tint)); w from the slot's glow mark, tint from its warmth."""
    glow = glow or DEFAULT_GLOW
    out = np.zeros((16, 3), np.int64)
    for i in range(16):
        w = ramp_weight(P, glow[i])
        for c in range(3):
            out[i, c] = int(math.floor(256.0 * math.sqrt(w * tint_at(P, c, glow[16 + i])) + 0.5))
    return out


def accept(P, glow=None):
    glow = glow or DEFAULT_GLOW
    a = int(math.floor(255.0 * (1.0 - P['self']) + 0.5))
    return np.array([255 if ramp_weight(P, glow[i]) == 0 else a for i in range(16)], np.int64)


def build_lut(P, floor=0, glow=None, pal=None):
    """(256, 16, 4) uint8: row r = shown colour at level r (alpha accept); row 128 + r = emission."""
    pal = PAL if pal is None else np.array(pal, np.int64)[:, :3]
    lut = np.zeros((256, 16, 4), np.int64)
    lut[:, :, 3] = 255
    E, A = e256(P, glow), accept(P, glow)
    for r in range(101):
        L = eff_level(r, floor)
        shown = (pal * L + 50) // 100
        lut[r, :, :3] = shown
        lut[r, :, 3] = A
        lut[128 + r, :, :3] = np.minimum(255, (shown * E + 128) >> 8)
    return lut.astype(np.uint8)


# ------------------------------------------------------------------ sampling helpers (GL conventions)
def gauss9(sigma):
    k = np.arange(-4, 5, dtype=np.float64)
    w = np.exp(-(k * k) / (2.0 * sigma * sigma))
    return w / w.sum()


def blur_axis(enc, sigma, axis):
    """9 taps at texel centres, CLAMP_TO_EDGE, decoded (v^2) before weighting, re-encoded (sqrt)."""
    w = gauss9(sigma)
    n = enc.shape[axis]
    dec = enc * enc
    acc = np.zeros_like(enc)
    for t, k in enumerate(range(-4, 5)):
        acc += w[t] * np.take(dec, np.clip(np.arange(n) + k, 0, n - 1), axis=axis)
    return q8(np.sqrt(acc))


def bilinear_up(tex, out_h, out_w):
    th, tw = tex.shape[:2]

    def ax(n_out, n_tex):
        u = (np.arange(n_out) + 0.5) / n_out
        t = u * n_tex - 0.5
        i0 = np.floor(t).astype(np.int64)
        f = t - i0
        return np.clip(i0, 0, n_tex - 1), np.clip(i0 + 1, 0, n_tex - 1), f

    x0, x1, fx = ax(out_w, tw)
    y0, y1, fy = ax(out_h, th)
    rows = tex[:, x0] * (1 - fx)[None, :, None] + tex[:, x1] * fx[None, :, None]
    return rows[y0] * (1 - fy)[:, None, None] + rows[y1] * fy[:, None, None]


def levels_for(level, plane):
    lv = np.full((H, W), int(level), np.int64)
    if plane is not None:
        lv = np.where(plane <= 100, plane, lv)
    return lv


# ------------------------------------------------------------------ the passes
def bloom_levels(idx, lv, lut, P):
    em = lut[128 + lv, idx, :3] / 255.0                                   # (H, W, 3) encoded emission
    l0 = q8(np.sqrt((em * em).reshape(H // 2, 2, W // 2, 2, 3).mean(axis=(1, 3))))   # P1
    l1 = blur_axis(blur_axis(l0, P['sig1'], 1), P['sig1'], 0)            # P2, P3
    # P4: each tap is one LINEAR fetch at a 2x2 texel corner of P3 = mean of the 4 ENCODED values, then decoded
    rows = 0.5 * (l1[0::2] + l1[1::2])                                    # (36, 80, 3)
    w = gauss9(P['sig2'])
    acc = np.zeros((H // 4, W // 4, 3))
    xs = np.arange(W // 4)
    for t, k in enumerate(range(-4, 5)):
        c = 2 * xs + 1 + 2 * k
        m = 0.5 * (rows[:, np.clip(c - 1, 0, W // 2 - 1)] + rows[:, np.clip(c, 0, W // 2 - 1)])
        acc += w[t] * m * m
    l2 = q8(np.sqrt(acc))
    l2 = blur_axis(l2, P['sig2'], 0)                                      # P5
    return l0, l1, l2


def gap_eff(gap, s):
    """The gap darkens the first device row and column of each cell; scaled so the mean cost is the same as at 6x
    (11/36 of the cell) at every scale; off below 3x."""
    if s < 3:
        return 0.0
    return gap * min(1.0, (11 / 36) * s * s / (2 * s - 1))


def render(idx, preset='soft', level=100, plane=None, s=6, fx=True, glow=1.0, floor=0, P=None, return_parts=False):
    P = P or PRESETS[preset]
    lut = build_lut(P, floor)
    lv = levels_for(level, plane)
    base8 = lut[lv, idx]                                                  # (H, W, 4)
    if not fx:
        return up(base8[..., :3], s)
    base = up(base8[..., :3] / 255.0, s)
    acc = up(base8[..., 3] / 255.0, s)
    c = base * base
    gap = gap_eff(P['gap'], s)
    if gap > 0:
        first = (np.arange(s) == 0)
        g = np.ones((s, s))
        g[first, :] *= (1.0 - gap)
        g[:, first] *= (1.0 - gap)
        c = c * np.tile(g, (H, W))[..., None]
    k1, k2 = P['k1'] * glow, P['k2'] * glow
    if k1 > 0 or k2 > 0:
        _, l1, l2 = bloom_levels(idx, lv, lut, P)
        b1 = bilinear_up(l1, H * s, W * s)
        b2 = bilinear_up(l2, H * s, W * s)
        b = (k1 * b1 * b1 + k2 * b2 * b2) * acc[..., None]
        c = 1.0 - (1.0 - c) * (1.0 - np.minimum(b, 1.0))
    if P['vig'] > 0:
        ys = (np.arange(H * s) + 0.5) / (H * s) - 0.5
        xs = (np.arange(W * s) + 0.5) / (W * s) - 0.5
        c = c * (1.0 - P['vig'] * (ys[:, None] ** 2 + xs[None, :] ** 2))[..., None]
    return np.round(np.sqrt(np.clip(c, 0, 1)) * 255.0).astype(np.uint8)


def render_plain(idx, s=6):
    return up(PAL[idx].astype(np.uint8), s)


def render_today(idx, s=6):
    """Today's shader, render.js:24-43 at HEAD (FX on); minimal's port, checked against WebGL1 to 1/255."""
    col = PAL[idx] / 255.0
    warm = np.where(((idx >= 9) & (idx <= 14))[..., None], col, 0.0)
    pad = np.pad(warm, ((2, 2), (2, 2), (0, 0)), mode='edge')

    def sh(dy, dx):
        return pad[2 + dy:2 + dy + H, 2 + dx:2 + dx + W]
    g = 0.6 * (sh(0, 1) + sh(0, -1) + sh(1, 0) + sh(-1, 0)) + 0.3 * (sh(0, 2) + sh(0, -2) + sh(2, 0) + sh(-2, 0))
    big = up(col + g * 0.18, s)
    cell = (np.arange(s) + 0.5) / s
    grid = np.ones((s, s))
    if s >= 3:
        grid[(cell * s < 1.0)[:, None] | (cell * s < 1.0)[None, :]] = 0.82
    scan = 0.92 + 0.08 * np.sin(np.pi * cell)
    big = big * np.tile(grid * scan[:, None], (H, W))[..., None]
    ys = (np.arange(H * s) + 0.5) / (H * s) - 0.5
    xs = (np.arange(W * s) + 0.5) / (W * s) - 0.5
    big = big * (1.0 - 0.6 * (ys[:, None] ** 2 + xs[None, :] ** 2))[..., None]
    return np.round(np.clip(big, 0, 1) * 255).astype(np.uint8)


# ------------------------------------------------------------------ the phase-2 light plane demo (HOMEFIRE adopting light())
def adopt_plane(lit=100, half=60):
    """home_night_raw drawn the way a HOMEFIRE that uses light() would: Wick, HUD, lamp fire and lit tiles at `lit`,
    half tiles at `half`, dark tiles and sky AMBIENT (= the backlight). Groups from the emissive design's marker carts."""
    g = np.load(os.path.join(HERE, 'data', 'home_night_raw.groups.npy'))
    p = np.full((H, W), AMBIENT, np.int64)
    p[np.isin(g, (1, 5, 6, 4))] = lit
    p[g == 2] = half
    return p


# ------------------------------------------------------------------ measurement
def lin(v8):
    c = np.asarray(v8, np.float64) / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def lum(v8):
    l = lin(v8)
    return 0.2126 * l[..., 0] + 0.7152 * l[..., 1] + 0.0722 * l[..., 2]


def lab(v8):
    l = lin(v8)
    M = np.array([[0.4124, 0.3576, 0.1805], [0.2126, 0.7152, 0.0722], [0.0193, 0.1192, 0.9505]])
    xyz = l @ M.T / np.array([0.9505, 1.0, 1.089])
    f = np.where(xyz > 216 / 24389, np.cbrt(xyz), (24389 / 27 * xyz + 16) / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)


def cell_centres(img, s):
    return img[s // 2::s, s // 2::s]


def cell_mean_lum(img, s):
    return lum(img).reshape(H, s, W, s).mean(axis=(1, 3))


def stats(out=None):
    s = 6
    yy, xx = np.mgrid[0:H, 0:W]
    lines = []
    P = lambda *a: lines.append(' '.join(str(x) for x in a))
    looks = [('plain', None), ('today', None)] + [(k, k) for k in PRESETS_JSON['order']]

    def rend(kind, idx, **kw):
        if kind == 'plain':
            return render_plain(idx, s)
        if kind == 'today':
            return render_today(idx, s)
        return render(idx, kind, s=s, **kw)

    P('1. whole-frame mean relative luminance, and as a ratio of today\'s FX (backlight 100)')
    frames = ['home_day', 'home_dusk', 'home_night', 'home_night_t3000', 'home_night_raw', 'last_ember_a', 'last_ember_b',
              'last_ember_flash', 'last_ember_hit', 'hello']
    cache = {}
    for fr in frames:
        idx = load_idx(fr)
        row = []
        for k, _ in looks:
            im = rend(k, idx)
            cache[(fr, k)] = im
            row.append(lum(im).mean())
        t = row[1]
        P('  %-18s ' % fr + '  '.join('%s %.4f (x%.2f)' % (k, v, v / t) for (k, _), v in zip(looks, row)))
    P('\n2. HOMEFIRE room centre (x 44..116, y 34..96), mean luminance as a ratio of today / of plain')
    box = (slice(34 * s, 96 * s), slice(44 * s, 116 * s))
    for fr in ('home_day', 'home_dusk', 'home_night', 'home_night_t3000'):
        v = {k: lum(cache[(fr, k)][box]).mean() for k, _ in looks}
        P('  %-18s ' % fr + '  '.join('%s x%.2f/x%.2f' % (k, v[k] / v['today'], v[k] / v['plain']) for k, _ in looks[2:]))
    P('\n3. LAST EMBER flash step: Y(flash) - Y(b); target <= the plain step')
    for k, _ in looks:
        st = lum(cache[('last_ember_flash', k)]).mean() - lum(cache[('last_ember_b', k)]).mean()
        st0 = lum(cache[('last_ember_flash', 'plain')]).mean() - lum(cache[('last_ember_b', 'plain')]).mean()
        P('  %-6s step %.4f  (x%.2f of plain)' % (k, st, st / st0))
    P('\n4. HOMEFIRE HUD (home_night): needs bars cell-mean, dark background next to the bars (halo spill; target <= 0.03),'
      ' FROST clock cell-mean')
    n = load_idx('home_night')
    BARS = (n == 13) & (yy >= 128)
    around = np.zeros_like(BARS)
    for dy in (-2, -1, 1, 2):
        around |= np.roll(BARS, dy, 0)
    around &= ~BARS & (n <= 1)
    TXT = (n == 7) & (yy < 14)
    for k, _ in looks:
        cm = cell_mean_lum(cache[('home_night', k)], s)
        P('  %-6s bars %.3f  spill %.4f  clock %.3f' % (k, cm[BARS].mean(), cm[around].mean(), cm[TXT].mean()))
    P('\n5. hero sprites at backlight 100: Lab error of cell centres vs plain and the share of internal L* contrast kept'
      ' (targets dE <= 7, kept >= 0.9)')
    cases = [('LE flame', 'last_ember_a', (xx >= 14) & (xx <= 31) & (yy >= 106) & (yy <= 119)),
             ('HELLO spark', 'hello', (xx >= 104) & (xx <= 113) & (yy >= 60) & (yy <= 69)),
             ('HOME Wick', 'home_night', (xx >= 100) & (xx <= 112) & (yy >= 58) & (yy <= 72))]
    for name, fr, bx in cases:
        idx = load_idx(fr)
        m = bx & (idx >= 9) & (idx <= 14)
        ref = lab(cell_centres(render_plain(idx, s), s))[m]
        row = []
        for k, _ in looks[1:]:
            L = lab(cell_centres(cache[(fr, k)], s))[m]
            row.append('%s dE %4.1f kept %.2f' % (k, np.sqrt(((L - ref) ** 2).sum(-1)).mean(), L[:, 0].std() / ref[:, 0].std()))
        P('  %-12s ' % name + '  |  '.join(row))
    P('\n6. crate top : left face luminance ratio (cell centres); day 3.13 plain')
    day = load_idx('home_day')
    inbox = (xx >= 72) & (xx < 88) & (yy >= 47) & (yy < 64)
    TOP, LEFT = inbox & (day == 12), inbox & (day == 10) & (xx < 80)
    for fr in ('home_day', 'home_night', 'home_night_t3000'):
        row = []
        for k, _ in looks:
            Y = lum(cell_centres(cache[(fr, k)], s))
            row.append('%s %.2f' % (k, Y[TOP].mean() / Y[LEFT].mean()))
        P('  %-18s ' % fr + '  '.join(row))
    raw = load_idx('home_night_raw')
    for k in PRESETS_JSON['order']:
        row = []
        for lvl, pl in ((60, None), (30, None), (30, adopt_plane())):
            Y = lum(cell_centres(render(raw, k, level=lvl, plane=pl, s=s), s))
            row.append('%s %.2f' % ('raw@%d%s' % (lvl, '+light' if pl is not None else ''), Y[TOP].mean() / Y[LEFT].mean()))
        P('  %-18s %s: ' % ('home_night_raw', k) + '  '.join(row))
    txt = '\n'.join(lines)
    if out:
        open(out, 'w').write(txt + '\n')
    return txt


if __name__ == '__main__':
    if '--lut' in sys.argv:
        k = sys.argv[sys.argv.index('--lut') + 1] if len(sys.argv) > sys.argv.index('--lut') + 1 else 'soft'
        lut = build_lut(PRESETS[k])
        for r in (100, 60, 30):
            print('level', r, 'shown', lut[r, :, :3].tolist())
            print('        alpha', lut[r, :, 3].tolist())
            print('        emission', lut[128 + r, :, :3].tolist())
    elif '--stats' in sys.argv:
        os.makedirs(OUT, exist_ok=True)
        print(stats(os.path.join(OUT, 'stats.txt')))
