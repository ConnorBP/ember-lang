#!/usr/bin/env python3
"""contact_sheet.py DIR [OUT] - lays the numbered pictures of Hearthbox's window (hb_ui_test --pics) out as one sheet, three to a row,
each with its file name under it. Needs Pillow."""
import sys, os
from PIL import Image, ImageDraw

d = sys.argv[1]
out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(d, "sheet.png")
files = sorted(f for f in os.listdir(d) if f.endswith(".png") and f != "sheet.png" and f[:2].isdigit())
if not files:
    sys.exit("no pictures")
cols = 3
scale = 2 / 3                      # a 3x picture (960 wide) shown at 2x (640 wide)
imgs = [Image.open(os.path.join(d, f)).convert("RGB") for f in files]
w, h = int(imgs[0].width * scale), int(imgs[0].height * scale)
pad, label = 16, 22
rows = (len(imgs) + cols - 1) // cols
sheet = Image.new("RGB", (cols * (w + pad) + pad, rows * (h + label + pad) + pad), (10, 12, 20))
draw = ImageDraw.Draw(sheet)
for i, (f, im) in enumerate(zip(files, imgs)):
    x = pad + (i % cols) * (w + pad)
    y = pad + (i // cols) * (h + label + pad)
    sheet.paste(im.resize((w, h), Image.LANCZOS), (x, y))
    draw.text((x, y + h + 4), f[:-4], fill=(240, 180, 60))
sheet.save(out)
print(out, sheet.size)
