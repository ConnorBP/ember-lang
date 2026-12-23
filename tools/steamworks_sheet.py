#!/usr/bin/env python3
"""steamworks_sheet.py PNG_DIR OUT.png [moment] [columns]: a contact sheet of the chamber pictures (moment: start|peak|end, default peak)."""
import os, sys
from PIL import Image, ImageDraw
d, out = sys.argv[1], sys.argv[2]
moment = sys.argv[3] if len(sys.argv) > 3 else 'peak'
cols = int(sys.argv[4]) if len(sys.argv) > 4 else 4
files = sorted(f for f in os.listdir(d) if f.endswith('_' + moment + '.png'))
ims = [Image.open(os.path.join(d, f)).convert('RGB') for f in files]
w, h = ims[0].size
rows = (len(ims) + cols - 1) // cols
sheet = Image.new('RGB', (cols * (w + 6) + 6, rows * (h + 6) + 6), (20, 20, 24))
for k, im in enumerate(ims):
    sheet.paste(im, (6 + (k % cols) * (w + 6), 6 + (k // cols) * (h + 6)))
    ImageDraw.Draw(sheet).text((10 + (k % cols) * (w + 6), 8 + (k // cols) * (h + 6)), files[k][:2], fill=(255, 255, 255))
sheet.save(out)
print(out, len(ims), 'pictures')
