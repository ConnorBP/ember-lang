#!/usr/bin/env python3
"""palette_vectors.py - writes console/tests/palette_vectors.json (plan_CART_PALETTES 1, 8.2).

An independent, pure-Python reading of the palette rules (no numpy, no core code), used as the expected values by
console_headless_test (C++, both backends) and console_abi_test.cjs (both web modules):

  parse   text -> ok, the 16 colours (RRGGBB), glow marks, warmth, the exact log line
  fade    base text, target text, t -> the 16 shown colours and the glow and warmth bytes
  ui      a palette text -> palette_ui(0..15)

  python3 tools/palette_vectors.py            rewrite the file
  python3 tools/palette_vectors.py --check    exit 1 when the committed file differs
"""
import json, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..'))
OUT = os.path.join(ROOT, 'console', 'tests', 'palette_vectors.json')

CONSOLE = ['0b0e14', '151b27', '212a3a', '323e53', '4b5a70', '71819a', 'a5b2c4', 'dde5ee',
           '3e1316', '8e1d19', 'd4401c', 'f47b1b', 'ffb53d', 'ffe38b', 'fff8e7', '4b9bc9']
CONSOLE_GLOW = [0] * 9 + [16, 32, 48, 64, 80, 96] + [0]


def rgb_of(h):
    return [int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)]


def warm_of(c):
    return 255 if (c[0] >= c[1] >= c[2]) else 0


CONSOLE_WARM = [warm_of(rgb_of(h)) for h in CONSOLE]
HEXD = set('0123456789abcdefABCDEF')
WS = ' \t\n\r'


def parse(text, who='palette'):
    """-> (ok, rgb list of 16 [r,g,b], glow list (16 * mark), warm list, log line or '')."""
    if len(text) > 1024:
        return False, None, None, None, '%s: text too large (max 1024 bytes)' % who
    if text.strip(WS) == '':
        return False, None, None, None, '%s: empty' % who
    if text.strip(WS) == 'default':
        return True, [rgb_of(h) for h in CONSOLE], CONSOLE_GLOW[:], CONSOLE_WARM[:], ''
    toks, cur = [], ''
    for ch in text:
        if ch in WS:
            if cur:
                toks.append(cur)
            cur = ''
        else:
            cur += ch
    if cur:
        toks.append(cur)
    rgb, glow, warm = [], [], []
    for n, tok in enumerate(toks):
        shown = ''.join(c if 32 <= ord(c) <= 126 else '?' for c in tok[:24])
        t = tok[1:] if tok.startswith('#') else tok
        hexpart = t
        for sep in '*:':
            hexpart = hexpart.split(sep)[0]
        if len(hexpart) != 6 or any(c not in HEXD for c in hexpart):
            return False, None, None, None, "%s: colour %d '%s': want 6 hex digits" % (who, n, shown)
        rest = t[6:]
        mark = 0
        if rest.startswith('*'):
            if len(rest) < 2 or rest[1] not in '0123456' or (len(rest) > 2 and rest[2] != ':'):
                return False, None, None, None, "%s: colour %d '%s': glow is *0 to *6" % (who, n, shown)
            mark = int(rest[1])
            rest = rest[2:]
        if rest:
            ok = rest[0] == ':' and 2 <= len(rest) <= 11 and 'A' <= rest[1] <= 'Z' and \
                all(('A' <= c <= 'Z') or ('0' <= c <= '9') or c == '_' for c in rest[2:])
            if not ok:
                return False, None, None, None, '%s: colour %d: name is up to 10 of A-Z 0-9 _' % (who, n)
        c = rgb_of(hexpart)
        if n < 16:
            rgb.append(c)
            glow.append(mark * 16)
            warm.append(warm_of(c))
    if len(toks) != 16:
        return False, None, None, None, '%s: %d colours, want 16' % (who, len(toks))
    return True, rgb, glow, warm, ''


def mix(a, b, t):
    return (a * (256 - t) + b * t + 128) >> 8


def fade(base, target, t):
    t = max(0, min(256, t))
    rgb = [[mix(base[1][i][c], target[1][i][c], t) for c in range(3)] for i in range(16)]
    return rgb, [mix(base[2][i], target[2][i], t) for i in range(16)], [mix(base[3][i], target[3][i], t) for i in range(16)]


def lum(c):
    return 2126 * c[0] * c[0] + 7152 * c[1] * c[1] + 722 * c[2] * c[2]


K = 500 * 255 * 255


def contrast_ge(a, b, n):
    ya, yb = lum(a), lum(b)
    return max(ya, yb) + K >= n * (min(ya, yb) + K)


def dist(a, b):
    return 2 * (a[0] - b[0]) ** 2 + 4 * (a[1] - b[1]) ** 2 + 3 * (a[2] - b[2]) ** 2


def ui(rgb):
    """palette_ui(0..15) for 16 shown colours (plan_CART_PALETTES 2.2)."""
    con = [rgb_of(h) for h in CONSOLE]
    if rgb == con:
        return list(range(16))
    ys = [lum(c) for c in rgb]
    dark = min(range(16), key=lambda i: (ys[i], i))
    light = max(range(16), key=lambda i: (ys[i], -i))

    def nearest(want, ok, fallback):
        best, bd = fallback, None
        for i in range(16):
            if ok[i] and (bd is None or dist(rgb[i], con[want]) < bd):
                best, bd = i, dist(rgb[i], con[want])
        return best
    p12 = [nearest(s, [contrast_ge(rgb[i], rgb[light], 7) for i in range(16)], dark) for s in (1, 2)]
    pick = [dark, p12[0], p12[1]]
    ok = [all(contrast_ge(rgb[i], rgb[pick[k]], 5) for k in range(3)) for i in range(16)]
    return pick + [nearest(s, ok, light) for s in range(3, 16)]


def text_of(rgb):
    return ' '.join('%02x%02x%02x' % tuple(c) for c in rgb)


CAIRN = json.load(open(os.path.join(ROOT, 'docs', 'planning', 'cart_palettes', 'block_game_palette.json')))['palette_text']
PALS = {
    'CAIRNLIGHT': CAIRN,
    'MOSSBANK': '0a1013 121d23 1d2d30 2b463b 476a40 749653 b0c58e dcead6 3e1316 8e1d19*1 d4401c*2 f47b1b*3 ffb53d*4 ffe38b*5 fff8e7*6 977be0',
    'HEATHLAND': '18112b 33204f 5b3b8c 9168c4 123f38 2a7f55 83c45a f6f0dd 4c2433 b23a72 da7a4e f3cd66*4 474a68 9391b5 d6bcf2 4fb5a5',
    'HOMESTEAD': '0f1420 3e4656 6f7a8a a4b0bb 1f5236 3a8c3c 84c23f fcf7e6 3b2318 71462a a86c3a e0ab5e*3 1a3a70 2a70b8 5fb0e0 bbe4f5',
    'REEF': '0a152b 1a3059 28619a 41a5c6 0b4a4b 128c7c 58d2a6 fdf4e2 4c1c46 aa2d63 f0605f fb9f62 ffdc80*5 8f6cdb f5a8cb 97e8f2',
    'NIGHT': '04060d 0a1020 121a30 1c2640 2a3550 485a78 8090b0 b8c4dc 1a0b10 4a1210 8a2a14 b05010 e09020*4 f0d080*5 fff0d0*6 1f4a80',
}
CONSOLE_TEXT = ' '.join(CONSOLE[i] + ('*%d' % (CONSOLE_GLOW[i] // 16) if CONSOLE_GLOW[i] else '') for i in range(16))


def sub(i, tok):
    return ' '.join(CONSOLE[:i] + [tok] + CONSOLE[i + 1:])


PARSE = [
    ('console text', CONSOLE_TEXT),
    ('cairnlight with names', CAIRN),
    ('default', 'default'),
    ('default padded', '  \n default\t'),
    ('hash prefix', ' '.join('#' + h for h in CONSOLE)),
    ('upper case hex', ' '.join(h.upper() for h in CONSOLE)),
    ('mixed separators', CONSOLE[0] + '\n\t ' + ' \r\n'.join(CONSOLE[1:])),
    ('glow 0 to 6', ' '.join('%s*%d' % (CONSOLE[i], min(i, 6)) for i in range(16))),
    ('glow with name', ' '.join('%s*%d:L%d' % (CONSOLE[i], i % 7, i) for i in range(16))),
    ('name 10 chars', sub(15, '4b9bc9:ABCDEFGHIJ')),
    ('name with digits and underscore', sub(15, '4b9bc9:A_1_2_3_4_')),
    ('empty', ''),
    ('only white space', ' \n\t '),
    ('one colour', '0b0e14'),
    ('15 colours', ' '.join(CONSOLE[:15])),
    ('17 colours', ' '.join(CONSOLE) + ' 000000'),
    ('short hex', sub(5, 'ffb53')),
    ('long hex', sub(5, 'ffb53dd')),
    ('bad hex digit', sub(0, 'gg0000')),
    ('hash alone', sub(0, '#')),
    ('three digit colour', sub(0, 'fff')),
    ('0x prefix', sub(0, '0xffb53d')),
    ('glow 9', sub(13, 'ffb53d*9')),
    ('glow 7', sub(13, 'ffb53d*7')),
    ('glow star alone', sub(13, 'ffb53d*')),
    ('glow two digits', sub(13, 'ffb53d*10')),
    ('glow negative', sub(13, 'ffb53d*-1')),
    ('name lower case', sub(13, 'ffb53d:amber')),
    ('name starts with digit', sub(13, 'ffb53d:1AMBER')),
    ('name too long', sub(13, 'ffb53d:ABCDEFGHIJK')),
    ('name empty', sub(13, 'ffb53d:')),
    ('name bad char', sub(13, 'ffb53d:AM-BER')),
    ('glow after name', sub(13, 'ffb53d:AMBER*4')),
    ('two glow marks', sub(13, 'ffb53d*1*2')),
    ('comma separated', ','.join(CONSOLE)),
    ('long token is cut in the log', sub(0, 'ffb53d' + 'f' * 40)),
    ('text of 1024 bytes', ' '.join(CONSOLE) + ' ' * (1024 - len(' '.join(CONSOLE)))),
    ('text of 1025 bytes', ' '.join(CONSOLE) + ' ' * (1025 - len(' '.join(CONSOLE)))),
    ('bad colour after 15 good ones', ' '.join(PALS['HEATHLAND'].split()[:15] + ['zzzzzz'])),
    ('15 colours that are not the console', ' '.join(PALS['REEF'].split()[:15])),
    ('bad name after 15 good ones', ' '.join(PALS['HOMESTEAD'].split()[:15] + ['ffb53d:bad'])),
    ('default with a colour', 'default 0b0e14'),
    ('Default capital', 'Default'),
]

FADE_TS = [-1000, -1, 0, 1, 2, 63, 64, 100, 127, 128, 129, 200, 255, 256, 257, 100000]
FADES = [('console', 'CAIRNLIGHT'), ('CAIRNLIGHT', 'HEATHLAND'), ('MOSSBANK', 'NIGHT'), ('REEF', 'default'),
         ('default', 'NIGHT')]


def text_for(name):
    return CONSOLE_TEXT if name == 'console' else ('default' if name == 'default' else PALS[name])


def hexs(rgb):
    return ''.join('%02x%02x%02x' % tuple(c) for c in rgb)


def build():
    d = {'_doc': 'Generated by tools/palette_vectors.py (an independent pure-Python reading of plan_CART_PALETTES 1 and 2.2). '
                 'Do not edit by hand.',
         'console': {'rgb': CONSOLE, 'glow': CONSOLE_GLOW, 'warm': CONSOLE_WARM}, 'parse': [], 'fade': [], 'ui': []}
    for name, text in PARSE:
        ok, rgb, glow, warm, log = parse(text)
        e = {'name': name, 'text': text, 'ok': 1 if ok else 0, 'log': log}
        if ok:
            e.update({'rgb': hexs(rgb), 'glow': glow, 'warm': warm})
        d['parse'].append(e)
    for a, b in FADES:
        pa, pb = parse(text_for(a)), parse(text_for(b))
        assert pa[0] and pb[0]
        e = {'base': text_for(a), 'target': text_for(b), 'base_name': a, 'target_name': b, 'cases': []}
        for t in FADE_TS:
            rgb, glow, warm = fade(pa, pb, t)
            e['cases'].append({'t': t, 'rgb': hexs(rgb), 'glow': glow, 'warm': warm})
        d['fade'].append(e)
    for name in PALS:
        d['ui'].append({'name': name, 'text': PALS[name], 'map': ui(parse(PALS[name])[1])})
    seed = [20261222]

    def rnd():
        s = seed[0]
        s ^= (s << 13) & 0xFFFFFFFF
        s ^= s >> 17
        s ^= (s << 5) & 0xFFFFFFFF
        seed[0] = s
        return s
    for k in range(40):
        rgb = [[rnd() & 255, rnd() & 255, rnd() & 255] for _ in range(16)]
        d['ui'].append({'name': 'random %d' % k, 'text': text_of(rgb), 'map': ui(rgb)})
    return json.dumps(d, indent=1, sort_keys=True) + '\n'


if __name__ == '__main__':
    text = build()
    if '--check' in sys.argv:
        sys.exit(0 if os.path.exists(OUT) and open(OUT).read() == text else 1)
    open(OUT, 'w').write(text)
    print('wrote', OUT)
