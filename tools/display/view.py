"""view.py: 1:1 crops of renders side by side for checking (not a deliverable). usage: view.py OUT x0,y0,x1,y1 key__look ..."""
import sys
from PIL import Image, ImageDraw, ImageFont
F = ImageFont.truetype('/System/Library/Fonts/Menlo.ttc', 15)
out, box, names = sys.argv[1], [int(v) * 6 for v in sys.argv[2].split(',')], sys.argv[3:]
ims = [Image.open('renders/%s.png' % n).crop(box) for n in names]
w, h = ims[0].size
ncol = max(1, min(len(ims), 1150 // (w + 6)))
nrow = (len(ims) + ncol - 1) // ncol
o = Image.new('RGB', (ncol * (w + 6), nrow * (h + 20)), (16, 18, 24))
d = ImageDraw.Draw(o)
for i, (n, im) in enumerate(zip(names, ims)):
    X, Y = (i % ncol) * (w + 6), (i // ncol) * (h + 20)
    o.paste(im, (X, Y + 20)); d.text((X + 3, Y + 2), n, fill=(225, 230, 238), font=F)
o.save(out); print(out, o.size)
