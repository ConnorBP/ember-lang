#!/usr/bin/env python3
"""cairnlight_water_seq.py - moving pictures of CAIRNLIGHT's water through the display's own pipeline.

  python3 tools/display/cairnlight_water_seq.py gif FRAME_DIR OUT.gif [scale]            one gif of the f*.frame files (20 ms a frame)
  python3 tools/display/cairnlight_water_seq.py flicker FRAME_DIR [rows [MASK_DIR]]      count pixels that change back and forth within three frames
                                                                                      (MASK_DIR: frames of a cart that paints every water pixel colour 10: only water pixels count)
  python3 tools/display/cairnlight_water_seq.py pair BEFORE_DIR AFTER_DIR OUT.png NAME.. contact sheet (before | after) of the named scenes (.frame files)
  python3 tools/display/cairnlight_water_seq.py strip FRAME_DIR OUT.png I,J,K..          some frames side by side

Flicker: a pixel (index and light plane) counts when frame k equals frame k+2 but differs from frame k+1 (it blinked for one frame), over the rows
of the world (the first 108 by default, so the HUD is left out). Needs numpy and PIL.
"""
import os, sys
import numpy as np
from PIL import Image, ImageDraw
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import cairnlight_look as cl  # noqa: E402


def frames(d):
    return [os.path.join(d, f) for f in sorted(os.listdir(d)) if f.endswith('.frame')]


def main():
    cmd = sys.argv[1]
    if cmd == 'gif':
        sc = int(sys.argv[4]) if len(sys.argv) > 4 else 3
        ims = [Image.fromarray(cl.render(f, sc)) for f in frames(sys.argv[2])]
        ims[0].save(sys.argv[3], save_all=True, append_images=ims[1:], duration=40, loop=0, optimize=False)
        print(sys.argv[3], len(ims), 'frames')
    elif cmd == 'flicker':
        rows = int(sys.argv[3]) if len(sys.argv) > 3 else 108
        fs = [cl.read_frame(f) for f in frames(sys.argv[2])]
        key = [(a[0][:rows] * 256 + a[1][:rows]) for a in fs]
        mk = None
        if len(sys.argv) > 4:
            mk = [(cl.read_frame(f)[0][:rows] == 10) for f in frames(sys.argv[4])]
        tot = 0; changed = 0
        for k in range(len(key) - 2):
            a, b, c = key[k], key[k + 1], key[k + 2]
            w = np.ones(a.shape, bool) if mk is None else (mk[k] & mk[k + 1] & mk[k + 2])
            tot += int(((a == c) & (a != b) & w).sum())
            changed += int(((a != b) & w).sum())
        print('frames', len(key), 'water pixels per frame', (0 if mk is None else int(sum(m.sum() for m in mk) / len(mk))), 'blinks (k == k+2 != k+1):', tot, ' pixels changed between neighbours:', changed)
    elif cmd == 'pair':
        a, b, out = sys.argv[2], sys.argv[3], sys.argv[4]
        names = sys.argv[5:] or sorted(f[:-6] for f in os.listdir(b) if f.endswith('.frame') and os.path.exists(os.path.join(a, f)))
        sc = 2; w, h, gap, lab = 160 * sc, 144 * sc, 6, 14
        rows = (len(names) + 1) // 2
        sheet = Image.new('RGB', (2 * (2 * w + 3 * gap) + gap, rows * (h + lab + gap) + gap), (16, 18, 24))
        d = ImageDraw.Draw(sheet)
        for i, n in enumerate(names):
            r, c = divmod(i, 2)
            x0 = gap + c * (2 * w + 3 * gap); y0 = gap + r * (h + lab + gap)
            d.text((x0, y0), n + '   BEFORE | AFTER', fill=(225, 230, 238))
            for k, src in enumerate((a, b)):
                sheet.paste(Image.fromarray(cl.render(os.path.join(src, n + '.frame'), sc)), (x0 + k * (w + gap), y0 + lab))
        sheet.save(out); print(out, sheet.size)
    elif cmd == 'strip':
        fl = frames(sys.argv[2]); ids = [int(i) for i in sys.argv[4].split(',')]
        ims = [Image.fromarray(cl.render(fl[i], 3)) for i in ids]
        W = sum(i.width for i in ims) + 4 * len(ims)
        s = Image.new('RGB', (W, ims[0].height), (16, 18, 24)); x = 0
        for i in ims: s.paste(i, (x, 0)); x += i.width + 4
        s.save(sys.argv[3]); print(sys.argv[3], s.size)


main()
