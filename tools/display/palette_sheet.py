#!/usr/bin/env python3
"""palette_sheet.py OVERLAYDIR PAGEDIR OUT.png [scale] - the contact sheet of the console's own screens in other palettes.
OVERLAYDIR: the pictures of tools/display/palette_screens.cjs (the shared board, flat, old overlay v2 above the new v3).
PAGEDIR: the pictures of tools/page_check/palette_screens.mjs (the lit board, pause, trap, editors, launcher). Needs Pillow."""
import os, sys
from PIL import Image, ImageDraw

od, pd, out = sys.argv[1], sys.argv[2], sys.argv[3]
scale = float(sys.argv[4]) if len(sys.argv) > 4 else 0.5
GRY, GOLD = (40, 40, 40), (255, 220, 120)

def load(path, w=None):
    im = Image.open(path).convert("RGB")
    if w:
        im = im.resize((w, int(im.height * w / im.width)), Image.LANCZOS if w < im.width else Image.NEAREST)
    return im

cols = ["title", "browse", "entry", "posted"]
rows = []
for pal in ["console", "CAIRNLIGHT", "PAPER", "PASTEL"]:
    if pal != "console":
        rows.append((pal + "  - old overlay v2", [os.path.join(od, pal + "_v2_" + c + ".png") for c in cols]))
    rows.append((pal + ("  - overlay v3" if pal != "console" else ""), [os.path.join(od, pal + "_" + c + ".png") for c in cols]))
tw = int(480 * scale)
th = int(432 * scale)
pad, head = 8, 18
W = pad + len(cols) * (tw + pad)
parts = []
for label, files in rows:
    parts.append((label, [load(f, tw) for f in files]))
# page pictures: lit board, pause, trap per palette
page = []
for pal in ["CAIRNLIGHT", "PAPER"]:
    fs = [("lit board", pal + "_lit_browse.png" if pal == "CAIRNLIGHT" else pal + "_lit_entry.png"), ("pause", pal + "_pause.png"), ("trap", pal + "_trap.png"), ("launcher after", pal + "_launcher_after.png")]
    page.append((pal + "  - the page", [(n, os.path.join(pd, f)) for n, f in fs if os.path.exists(os.path.join(pd, f))]))
pw = (W - pad) // 4 - pad
H = head
for _, ims in parts: H += head + ims[0].height + pad
page_ims = []
for label, items in page:
    ims = [load(f, pw) for _, f in items]
    page_ims.append((label, [n for n, _ in items], ims))
    H += head + max(i.height for i in ims) + pad
sheet = Image.new("RGB", (W, H), GRY)
dr = ImageDraw.Draw(sheet)
for j, c in enumerate(cols):
    dr.text((pad + j * (tw + pad), 3), c, fill=(230, 230, 230))
y = head
for label, ims in parts:
    dr.text((pad, y + 2), label, fill=GOLD)
    for j, im in enumerate(ims):
        sheet.paste(im, (pad + j * (tw + pad), y + head))
    y += head + ims[0].height + pad
for label, names, ims in page_ims:
    dr.text((pad, y + 2), label + "   " + "  |  ".join(names), fill=GOLD)
    for j, im in enumerate(ims):
        sheet.paste(im, (pad + j * (pw + pad), y + head))
    y += head + max(i.height for i in ims) + pad
sheet.save(out)
print(out, sheet.size)
