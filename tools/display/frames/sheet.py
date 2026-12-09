#!/usr/bin/env python3
"""sheet.py OUT.png SCALE COLS name1 name2 ... : a labelled grid of .idx frames (nearest-neighbour)."""
import sys, json, os
from PIL import Image, ImageDraw, ImageFont
HERE = os.path.dirname(os.path.abspath(__file__))
PAL = json.load(open(os.path.join(HERE, 'palette.json')))['colors']
flat = sum(([int(c['hex'][i:i+2], 16) for i in (1, 3, 5)] for c in PAL), [])
def img(name):
    im = Image.frombytes('P', (160, 144), open(os.path.join(HERE, name + '.idx'), 'rb').read())
    im.putpalette(flat + [0] * (768 - len(flat)))
    return im.convert('RGB')
def font(sz):
    try: return ImageFont.truetype('/System/Library/Fonts/Menlo.ttc', sz)
    except Exception: return ImageFont.load_default()
out, k, cols, names = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4:]
crop = None
if names and names[0].startswith('crop='):
    crop = tuple(int(v) for v in names[0][5:].split(',')); names = names[1:]
w, h = (crop[2] - crop[0], crop[3] - crop[1]) if crop else (160, 144)
lab = 30; gap = 12
rows = (len(names) + cols - 1) // cols
sheet = Image.new('RGB', (cols * (w * k + gap) + gap, rows * (h * k + lab + gap) + gap), (18, 20, 28))
d = ImageDraw.Draw(sheet); f = font(18)
for i, n in enumerate(names):
    im = img(n)
    if crop: im = im.crop(crop)
    x = gap + (i % cols) * (w * k + gap); y = gap + (i // cols) * (h * k + lab + gap)
    d.text((x, y + 4), n, fill=(221, 229, 238), font=f)
    sheet.paste(im.resize((w * k, h * k), Image.NEAREST), (x, y + lab))
sheet.save(out); print(out, sheet.size)
