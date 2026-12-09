#!/usr/bin/env python3
"""compare.py: WebGL1 readPixels (out/, from run_gl.mjs) against ref.py, and the LUT bytes against ref.build_lut."""
import json, os, sys
import numpy as np
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import ref
out = os.path.join(HERE, 'out')
rep = json.load(open(os.path.join(out, 'report.json')))
lines = []
diffimgs = []
for j in rep['jobs']:
    gl = np.fromfile(os.path.join(out, j['tag'] + '.rgb'), np.uint8).reshape(j['h'], j['w'], 3)
    idx = ref.load_idx(j['frame'])
    P = ref.PRESETS[j['look']]
    if j.get('today'):
        cpu = ref.render_today(idx, j['s'])
    else:
        cpu = ref.render(idx, j['look'], level=j['level'], plane=ref.adopt_plane() if j.get('plane') else None,
                         s=j['s'], fx=j.get('fx', True))
    d = np.abs(gl.astype(int) - cpu.astype(int))
    lutgl = np.fromfile(os.path.join(out, j['tag'] + '.lut'), np.uint8).reshape(256, 16, 4)
    lut_ok = (lutgl == ref.build_lut(P)).all()
    exact = j.get('fx') is False
    lines.append('%-44s max %3d  mean %.4f  >2: %.3f%%  exact %s  LUT bytes %s%s' % (
        j['tag'], d.max(), d.mean(), 100.0 * (d.max(-1) > 2).mean(), 'YES' if d.max() == 0 else 'no',
        'equal' if lut_ok else 'DIFFER', '   <- FX off must be exact' if exact and d.max() else ''))
    if j['tag'] in ('home_night_raw__soft__L30__s6__fx__plane', 'last_ember_a__glow__L100__s6__fx'):
        x0, y0, x1, y1 = (36, 28, 124, 100) if j['frame'].startswith('home') else (4, 72, 92, 144)
        s = j['s']
        c = lambda a: a[y0 * s:y1 * s, x0 * s:x1 * s]
        diffimgs.append(np.concatenate([c(gl), c(cpu), np.clip(c(d) * 40, 0, 255).astype(np.uint8)], 1))
txt = '\n'.join(lines)
open(os.path.join(HERE, 'compare.txt'), 'w').write(txt + '\n')
print(txt)
if diffimgs:
    Image.fromarray(np.concatenate(diffimgs, 0)).save(os.path.join(HERE, 'gl_vs_ref.png'))
