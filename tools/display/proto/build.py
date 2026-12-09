#!/usr/bin/env python3
"""build.py: writes proto/index.html, a single self-contained page (no network): template.html + ../display.js +
the frame set (.idx, base64), the palette, ../presets.json and the HOMEFIRE light groups for the phase-2 plane demo."""
import base64, json, os
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__))
FIN = os.path.dirname(HERE)
FR = os.path.join(FIN, 'frames')
pal = json.load(open(os.path.join(FR, 'palette.json')))['colors']
NOTES = {
    'home_day': 'HOMEFIRE day', 'home_dusk': 'HOMEFIRE dusk', 'home_night': 'HOMEFIRE night (pal night)',
    'home_night_raw': 'night, remaps off (use the backlight / light plane)', 'home_night_t3000': 'night F3 pin',
    'home_dusk_raw': 'dusk, remaps off', 'home_night_t3000_raw': 'F3, remaps off',
    'last_ember_a': 'LAST EMBER play', 'last_ember_b': 'LAST EMBER play', 'last_ember_flash': 'LAST EMBER lightning',
    'last_ember_hit': 'LAST EMBER hit flash', 'last_ember_t1800': 'LAST EMBER game over', 'last_ember_t3600': 'LAST EMBER',
    'hello': 'HELLO'}
order = ['home_day', 'home_dusk', 'home_night', 'home_night_raw', 'home_night_t3000', 'home_dusk_raw', 'home_night_t3000_raw',
         'last_ember_a', 'last_ember_b', 'last_ember_flash', 'last_ember_hit', 'last_ember_t1800', 'last_ember_t3600', 'hello']
frames = []
for n in order:
    b = open(os.path.join(FR, n + '.idx'), 'rb').read()
    assert len(b) == 23040
    frames.append({'name': n, 'note': NOTES[n], 'idx': base64.b64encode(b).decode()})
p64 = bytes(sum(([c['rgb'][0], c['rgb'][1], c['rgb'][2], 255] for c in pal), []))
groups = np.load(os.path.join(FIN, 'data', 'home_night_raw.groups.npy')).astype(np.uint8).tobytes()
data = {'palette': base64.b64encode(p64).decode(), 'names': [c['name'] for c in pal], 'frames': frames,
        'groups': base64.b64encode(groups).decode(), 'presets': json.load(open(os.path.join(FIN, 'presets.json')))}
html = open(os.path.join(HERE, 'template.html')).read()
html = html.replace('/*__DATA__*/', 'window.EP_DATA = ' + json.dumps(data, separators=(',', ':')) + ';')
html = html.replace('/*__DISPLAY_JS__*/', open(os.path.join(FIN, 'display.js')).read())
assert all(ord(ch) < 128 for ch in html), 'non-ASCII in the page'
open(os.path.join(HERE, 'index.html'), 'w').write(html)
print('index.html', len(html), 'bytes')
