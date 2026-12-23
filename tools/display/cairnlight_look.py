#!/usr/bin/env python3
"""cairnlight_look.py - CAIRNLIGHT pictures through the display's own pipeline (ref.py: the look, the bloom of the glow marks, the light plane).

  python3 tools/display/cairnlight_look.py shots FRAME_DIR OUT_DIR [scale]      one <name>.png per <name>.frame (default scale 4, Soft LCD)
  python3 tools/display/cairnlight_look.py sheet BEFORE_FRAMES AFTER_FRAMES OUT.png [scale]   one contact sheet, before | after per scene

The .frame files come from console/tests/cairnlight_look_dump.cjs (indices, light plane, display bytes, colours, glow marks). Needs numpy and PIL.
"""
import os, sys
import numpy as np
from PIL import Image, ImageDraw
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ref  # noqa: E402

N = 160 * 144


def read_frame(path):
    b = np.fromfile(path, np.uint8)
    idx = (b[:N].reshape(144, 160) & 15).astype(np.int64)
    lp = b[N:2 * N].reshape(144, 160).astype(np.int64)
    disp = b[2 * N:2 * N + 3]
    pal = b[2 * N + 3:2 * N + 67].reshape(16, 4)[:, :3].astype(np.int64)
    glow = [int(v) for v in b[2 * N + 67:2 * N + 99]]
    return idx, lp, disp, pal, glow


def render(path, scale=4, preset='soft'):
    idx, lp, disp, pal, glow = read_frame(path)
    orig = ref.build_lut
    ref.build_lut = lambda P, floor=0, g=None, p=None: orig(P, floor, glow, pal)
    try:
        return ref.render(idx, preset, level=int(disp[1]), plane=lp if disp[2] else None, s=scale)
    finally:
        ref.build_lut = orig


def main():
    cmd = sys.argv[1]
    if cmd == 'shots':
        src, out = sys.argv[2], sys.argv[3]
        sc = int(sys.argv[4]) if len(sys.argv) > 4 else 4
        os.makedirs(out, exist_ok=True)
        for f in sorted(os.listdir(src)):
            if f.endswith('.frame'):
                Image.fromarray(render(os.path.join(src, f), sc)).save(os.path.join(out, f[:-6] + '.png'))
                print(f[:-6])
    elif cmd == 'sheet':
        a, b, out = sys.argv[2], sys.argv[3], sys.argv[4]
        sc = int(sys.argv[5]) if len(sys.argv) > 5 else 2
        names = sorted(f[:-6] for f in os.listdir(b) if f.endswith('.frame') and os.path.exists(os.path.join(a, f)))
        w, h, gap, lab = 160 * sc, 144 * sc, 6, 14
        pairs_per_row = 2
        rows = (len(names) + pairs_per_row - 1) // pairs_per_row
        W = pairs_per_row * (2 * w + 3 * gap) + gap
        H = rows * (h + lab + gap) + gap
        sheet = Image.new('RGB', (W, H), (16, 18, 24))
        d = ImageDraw.Draw(sheet)
        for i, n in enumerate(names):
            r, c = divmod(i, pairs_per_row)
            x0 = gap + c * (2 * w + 3 * gap)
            y0 = gap + r * (h + lab + gap)
            d.text((x0, y0), n + '   BEFORE (console colours)  |  AFTER (CAIRNLIGHT)', fill=(225, 230, 238))
            for k, src in enumerate((a, b)):
                sheet.paste(Image.fromarray(render(os.path.join(src, n + '.frame'), sc)), (x0 + k * (w + gap), y0 + lab))
        sheet.save(out)
        print(out, sheet.size)


main()
