#!/usr/bin/env python3
"""sheets.py: the deliverable sheets, all rendered by ref.py (the CPU port of display.js) at a true device scale of 6
(each game pixel is 6x6 device pixels, shown 1:1; nothing is resampled).

  sheet_<preset>.png   one per preset: 9 full frames (HOMEFIRE day/dusk/night, home_night_raw at backlight 100/60/30,
                       raw at 30 with the phase-2 light plane, LAST EMBER a, HELLO)
  looks_compare.png    today's FX vs each preset, same frames, 88x72 crops
  renders/NAME__LOOK.png  every full render on its own
"""
import os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont
import ref

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'out')   # generated files (gitignored)
S = 6
BG, FG, DIM, HI = (16, 18, 24), (225, 230, 238), (130, 140, 160), (255, 181, 61)


def font(sz):
    return ImageFont.truetype('/System/Library/Fonts/Menlo.ttc', sz)


F16, F20, F28, F13 = font(16), font(20), font(28), font(13)

# (key, frame, backlight, plane?, title, subtitle)
CASES = [
    ('day', 'home_day', 100, False, 'HOMEFIRE day', 'home_day, backlight 100 (unchanged cart)'),
    ('dusk', 'home_dusk', 100, False, 'HOMEFIRE dusk', 'home_dusk, backlight 100 (unchanged cart, pal() dusk)'),
    ('night', 'home_night', 100, False, 'HOMEFIRE night', 'home_night, backlight 100 (unchanged cart, pal() night)'),
    ('raw100', 'home_night_raw', 100, False, 'night room, remaps off', 'home_night_raw, backlight(100)'),
    ('raw60', 'home_night_raw', 60, False, 'night room, backlight(60)', 'home_night_raw: the cart only calls backlight(60)'),
    ('raw30', 'home_night_raw', 30, False, 'night room, backlight(30)', 'home_night_raw: the cart only calls backlight(30)'),
    ('raw30L', 'home_night_raw', 30, True, 'PHASE 2: backlight(30) + light()',
     'unbuilt cart work; assumed: lit tiles/Wick/HUD/lamp 100, half 60'),
    ('le', 'last_ember_a', 100, False, 'LAST EMBER', 'last_ember_a, backlight 100 (unchanged cart)'),
    ('hello', 'hello', 100, False, 'HELLO', 'hello, backlight 100 (unchanged cart)'),
]
CROPS = {'home': (36, 28, 124, 100), 'last_ember_a': (4, 72, 92, 144), 'hello': (40, 0, 128, 72)}


def crop_for(frame):
    return CROPS['home'] if frame.startswith('home') else CROPS[frame]


def render_case(look, frame, level, plane):
    idx = ref.load_idx(frame)
    if look == 'today':
        return ref.render_today(idx, S)
    if look == 'plain':
        return ref.render_plain(idx, S)
    return ref.render(idx, look, level=level, plane=ref.adopt_plane() if plane else None, s=S)


def tile(img, title, sub=None, color=FG, w=None):
    im = Image.fromarray(img) if isinstance(img, np.ndarray) else img
    w = w or im.width
    head = 34 + (22 if sub else 0)
    out = Image.new('RGB', (w, im.height + head), BG)
    d = ImageDraw.Draw(out)
    d.text((6, 6), title, fill=color, font=F20)
    if sub:
        d.text((6, 32), sub, fill=DIM, font=F16)
    out.paste(im, (0, head))
    return out


def grid(tiles, ncol, gap=12, header=None, footer=None):
    tw = max(t.width for t in tiles)
    th = max(t.height for t in tiles)
    nrow = (len(tiles) + ncol - 1) // ncol
    hh = 64 if header else 0
    fh = 30 * len(footer) + 10 if footer else 0
    out = Image.new('RGB', (ncol * tw + (ncol + 1) * gap, nrow * th + (nrow + 1) * gap + hh + fh), BG)
    d = ImageDraw.Draw(out)
    if header:
        d.text((gap, 10), header[0], fill=FG, font=F28)
        if len(header) > 1:
            d.text((gap, 44), header[1], fill=DIM, font=F16)
    for i, t in enumerate(tiles):
        r, c = divmod(i, ncol)
        out.paste(t, (gap + c * (tw + gap), hh + gap + r * (th + gap)))
    if footer:
        y = out.height - fh + 4
        for line in footer:
            d.text((gap, y), line, fill=DIM, font=F16)
            y += 30
    return out


def params_line(k):
    p = ref.PRESETS[k]
    ws = ', '.join('%s %g' % (ref.NAMES[i], p['w'][i]) for i in range(16) if p['w'][i] > 0)
    return ('bloom weights: %s | self-cut %g | blur sigma %g/%g texels | gain %g/%g | cell gap %g | vignette %g'
            % (ws, p['self'], p['sig1'], p['sig2'], p['k1'], p['k2'], p['gap'], p['vig']))


def preset_sheet(k):
    tiles = []
    for key, fr, lvl, pl, title, sub in CASES:
        img = render_case(k, fr, lvl, pl)
        Image.fromarray(img).save(os.path.join(OUT, 'renders', '%s__%s.png' % (key, k)))
        tiles.append(tile(img, title, sub, HI if pl else FG))
    lab = ref.PRESETS[k]['label'] + (' (proposed default)' if k == ref.PRESETS_JSON['default'] else '')
    g = grid(tiles, 3, header=('Look preset "%s": %s, true 6x (1 game px = 6x6 device px), 1:1' % (k, lab),
                               'FX on. Rendered by final/ref.py, the CPU port of the WebGL1 shader in final/display.js.'),
             footer=[params_line(k),
                     'Orange title = phase 2 (light() per-draw plane, built from the emissive design\'s HOMEFIRE marker-cart groups).'])
    g.save(os.path.join(OUT, 'sheet_%s.png' % k))
    print('sheet_%s.png' % k, g.size)


def placeholder(w, h, lines):
    im = Image.new('RGB', (w, h), (10, 11, 15))
    d = ImageDraw.Draw(im)
    y = h // 2 - 14 * len(lines)
    for ln in lines:
        d.text((20, y), ln, fill=DIM, font=F20)
        y += 30
    return im


def wrap(text, width_px, fnt):
    words, lines, cur = text.split(' '), [], ''
    for w in words:
        t = (cur + ' ' + w).strip()
        if fnt.getlength(t) <= width_px:
            cur = t
        else:
            lines.append(cur)
            cur = w
    lines.append(cur)
    return lines


# short row labels for the compare sheet (title, detail lines)
ROWS = {
    'day': ('HOMEFIRE day', 'unchanged cart, backlight 100'),
    'dusk': ('HOMEFIRE dusk', 'unchanged cart (pal() dusk), backlight 100'),
    'night': ('HOMEFIRE night', 'unchanged cart (pal() night), backlight 100'),
    'raw100': ('night room, remaps off', 'home_night_raw at backlight(100)'),
    'raw60': ('backlight(60)', 'home_night_raw: the cart only calls backlight(60)'),
    'raw30': ('backlight(30)', 'home_night_raw: the cart only calls backlight(30)'),
    'raw30L': ('backlight(30) + light() (phase 2)', 'needs unbuilt cart work: Wick, HUD, lamp and lit tiles drawn at light(100), half tiles at light(60) (assumed levels)'),
    'le': ('LAST EMBER', 'unchanged cart, backlight 100'),
    'hello': ('HELLO', 'unchanged cart, backlight 100; crop: the text tail and the spark'),
}


def compare_sheet():
    looks = ['today'] + ref.PRESETS_JSON['order']
    LW, GAP, HEAD = 300, 12, 40
    x0, y0, x1, y1 = CROPS['home']
    tw, th = (x1 - x0) * S, (y1 - y0) * S
    W_ = LW + len(looks) * (tw + GAP) + GAP
    H_ = 74 + HEAD + len(CASES) * (th + GAP) + 3 * 26 + 20
    out = Image.new('RGB', (W_, H_), BG)
    d = ImageDraw.Draw(out)
    d.text((GAP, 10), "Today's FX vs the three look presets: 88x72 crops at a true 6x, 1:1 (nothing resampled)", fill=FG, font=F28)
    d.text((GAP, 46), 'Columns = looks (* = proposed default). Today has no backlight or light(), so its cell is empty in rows 5-7.', fill=DIM, font=F16)
    for c, lk in enumerate(looks):
        name = "today's FX" if lk == 'today' else ref.PRESETS[lk]['label'] + (' *' if lk == ref.PRESETS_JSON['default'] else '')
        d.text((LW + GAP + c * (tw + GAP) + 4, 74 + 8), name, fill=HI if lk == ref.PRESETS_JSON['default'] else FG, font=F28)
    for r, (key, fr, lvl, pl, title, sub) in enumerate(CASES):
        cx0, cy0, cx1, cy1 = crop_for(fr)
        Y = 74 + HEAD + r * (th + GAP)
        t, detail = ROWS[key]
        yy = Y + 6
        for ln in wrap('%d. %s' % (r + 1, t), LW - 2 * GAP, F20):
            d.text((GAP, yy), ln, fill=HI if pl else FG, font=F20)
            yy += 28
        yy += 4
        for ln in wrap(detail, LW - 2 * GAP, F16):
            d.text((GAP, yy), ln, fill=DIM, font=F16)
            yy += 22
        for c, lk in enumerate(looks):
            X = LW + GAP + c * (tw + GAP)
            if lk == 'today' and (lvl != 100 or pl):
                im = placeholder(tw, th, ['today has no backlight', 'and no light()'])
            else:
                cache = os.path.join(OUT, 'renders', '%s__%s.png' % (key, lk))
                if os.path.exists(cache):
                    full = np.asarray(Image.open(cache).convert('RGB'))
                else:
                    full = render_case(lk, fr, lvl, pl)
                    Image.fromarray(full).save(cache)
                im = Image.fromarray(full[cy0 * S:cy1 * S, cx0 * S:cx1 * S])
            out.paste(im, (X, Y))
    yy = H_ - 3 * 26 - 14
    for k in ref.PRESETS_JSON['order']:
        d.text((GAP, yy), '%s: %s' % (ref.PRESETS[k]['label'], params_line(k)), fill=DIM, font=F16)
        yy += 26
    out.save(os.path.join(OUT, 'looks_compare.png'))
    print('looks_compare.png', out.size)


if __name__ == '__main__':
    os.makedirs(os.path.join(OUT, 'renders'), exist_ok=True)
    which = sys.argv[1:] or ref.PRESETS_JSON['order'] + ['compare']
    for k in which:
        if k == 'compare':
            compare_sheet()
        else:
            preset_sheet(k)
