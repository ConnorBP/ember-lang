# appends the seven halo scenes of pocket_display_gl_test to a look_scenes file: tools/look_proof/add_halo_scenes.py REPO IN.bin OUT.bin
import json, struct, sys
repo, src, dst = sys.argv[1:4]
exp = repo + '/console/tests/display_expected/'
pal = open(exp + 'palette.rgba', 'rb').read(); plane = open(exp + 'plane_adopt.bin', 'rb').read()
m = json.load(open(exp + 'cases.json'))
data = bytearray(open(src, 'rb').read()); n = struct.unpack('<I', data[8:12])[0]
for c in m['cases']:
    fb = bytes(b & 15 for b in open(repo + '/tools/display/frames/' + c['frame'] + '.idx', 'rb').read())
    name = ('hs_%s_%s_s%d' % (c['frame'], c['look'], c['s'])).encode()
    data += name.ljust(48, b'\0') + bytes([c['level'], 1 if c['plane'] else 0]) + pal + fb + (plane if c['plane'] else bytes([255]) * 23040)
    n += 1
data[8:12] = struct.pack('<I', n); open(dst, 'wb').write(data); print(n, 'scenes')
