#!/usr/bin/env python3
"""make_native_expected.py - the expected images of console/tests/pocket_display_gl_test.cpp, rendered by ref.py.

  python3 -B tools/display/make_native_expected.py [--out DIR] [--override key=value ...]
  python3 -B tools/display/make_native_expected.py --check

Writes into console/tests/display_expected/ (or --out):
  <case>.png      RGBA, 8 bit: the ref.render picture; alpha 255 where the pixel has no bloom, 254 where ref.render differs
                  from ref.render with k1 = k2 = 0 on any channel (the test applies a looser tolerance to those pixels)
  palette.rgba    the 64 bytes (16 x RGBA, alpha 255) of ref.PAL that every case was rendered with
  plane_adopt.bin ref.adopt_plane() as 160 x 144 bytes (the light() plane of the 'plane' cases)
  cases.json      per case: frame, look, level, s, plane, png name and the FNV-1a (32) of the DECODED RGBA pixels; plus the FNV
                  of every input (each .idx, presets.json, frames/palette.json, ref.py) so the C++ test can tell stale images
PNG file bytes depend on the zlib version, so only the decoded pixels are ever compared (--check re-renders and compares those).

--override key=value (repeatable) changes a preset field (k1, k2, gap, vig, self, sig1, sig2) for every case. It exists for the
sensitivity checks: images made with a deliberately wrong look must make pocket_display_gl_test fail. Never commit its output.
--check is a developer command (needs numpy and PIL); CI has neither, so it is not a ctest.
Run with the repo's venv python (numpy + PIL).
"""
import argparse, copy, json, os, sys
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import ref  # noqa: E402

DEFAULT_OUT = os.path.join(REPO, 'console', 'tests', 'display_expected')

# name, frame, look, level, s, plane
CASES = [
    ('home_night_soft_L100_s3', 'home_night', 'soft', 100, 3, False),
    ('home_night_glow_L100_s3', 'home_night', 'glow', 100, 3, False),
    ('home_night_raw_soft_L30_plane_s3', 'home_night_raw', 'soft', 30, 3, True),
    ('last_ember_a_glow_L100_s3', 'last_ember_a', 'glow', 100, 3, False),
    ('home_night_crisp_L100_s5', 'home_night', 'crisp', 100, 5, False),
    ('last_ember_a_soft_L100_s5', 'last_ember_a', 'soft', 100, 5, False),
    # the worst measured case (arm64 llvmpipe bloom mean 0.558): glow at a low backlight level with the light plane
    ('home_night_raw_glow_L30_plane_s3', 'home_night_raw', 'glow', 30, 3, True),
]


def fnv1a32(b):
    h = 2166136261
    for x in bytes(b):
        h = ((h ^ x) * 16777619) & 0xFFFFFFFF
    return h


def fnv_file(path):
    return '%08x' % fnv1a32(open(path, 'rb').read())


def input_fnvs():
    files = ['tools/display/presets.json', 'tools/display/frames/palette.json', 'tools/display/ref.py']
    files += sorted({'tools/display/frames/%s.idx' % c[1] for c in CASES})
    return {f: fnv_file(os.path.join(REPO, f)) for f in files}


def parse_overrides(items):
    out = {}
    for it in items:
        k, v = it.split('=', 1)
        out[k] = float(v)
    return out


def render_case(case, overrides):
    name, frame, look, level, s, use_plane = case
    P = copy.deepcopy(ref.PRESETS[look])
    for k, v in overrides.items():
        if k not in P:
            raise SystemExit('unknown preset key: ' + k)
        P[k] = v
    idx = ref.load_idx(frame)
    plane = ref.adopt_plane() if use_plane else None
    img = ref.render(idx, look, level=level, plane=plane, s=s, P=P).astype(np.uint8)
    Q = copy.deepcopy(P)
    Q['k1'] = 0
    Q['k2'] = 0
    flat = ref.render(idx, look, level=level, plane=plane, s=s, P=Q).astype(np.uint8)
    bloom = (img != flat).any(-1)
    rgba = np.empty(img.shape[:2] + (4,), np.uint8)
    rgba[..., :3] = img
    rgba[..., 3] = np.where(bloom, 254, 255)
    return rgba


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', default=DEFAULT_OUT)
    ap.add_argument('--override', action='append', default=[])
    ap.add_argument('--check', action='store_true')
    a = ap.parse_args()
    ov = parse_overrides(a.override)

    if a.check:
        meta = json.load(open(os.path.join(a.out, 'cases.json')))
        bad = 0
        cur = input_fnvs()
        stale = [k for k in cur if meta['inputs'].get(k) != cur[k]]
        if stale:
            print('STALE inputs: %s' % stale)
            bad += 1
        ov = ov or meta.get('overrides', {})
        for c in meta['cases']:
            case = next(x for x in CASES if x[0] == c['name'])
            fnv = '%08x' % fnv1a32(render_case(case, ov).tobytes())
            png = np.array(Image.open(os.path.join(a.out, c['png'])).convert('RGBA'))
            pfnv = '%08x' % fnv1a32(png.tobytes())
            ok = fnv == c['fnv'] and pfnv == c['fnv']
            print('%-36s render %s png %s json %s %s' % (c['name'], fnv, pfnv, c['fnv'], 'ok' if ok else 'DIFF'))
            bad += 0 if ok else 1
        pal = np.concatenate([ref.PAL.astype(np.uint8), np.full((16, 1), 255, np.uint8)], 1).tobytes()
        if open(os.path.join(a.out, 'palette.rgba'), 'rb').read() != pal:
            print('palette.rgba DIFF'); bad += 1
        if open(os.path.join(a.out, 'plane_adopt.bin'), 'rb').read() != ref.adopt_plane().astype(np.uint8).tobytes():
            print('plane_adopt.bin DIFF'); bad += 1
        print('make_native_expected --check: %s' % ('OK' if not bad else 'FAILED (%d)' % bad))
        return 1 if bad else 0

    os.makedirs(a.out, exist_ok=True)
    pal = np.concatenate([ref.PAL.astype(np.uint8), np.full((16, 1), 255, np.uint8)], 1)
    open(os.path.join(a.out, 'palette.rgba'), 'wb').write(pal.tobytes())
    open(os.path.join(a.out, 'plane_adopt.bin'), 'wb').write(ref.adopt_plane().astype(np.uint8).tobytes())
    cases = []
    for case in CASES:
        name, frame, look, level, s, plane = case
        rgba = render_case(case, ov)
        png = name + '.png'
        Image.fromarray(rgba, 'RGBA').save(os.path.join(a.out, png), optimize=True)
        cases.append({'name': name, 'frame': frame, 'look': look, 'level': level, 's': s, 'plane': plane, 'png': png,
                      'fnv': '%08x' % fnv1a32(rgba.tobytes()), 'bloom_px': int((rgba[..., 3] == 254).sum())})
        print('%-36s %dx%d bloom px %d' % (name, rgba.shape[1], rgba.shape[0], cases[-1]['bloom_px']))
    inputs = input_fnvs()
    inputs['console/tests/display_expected/palette.rgba'] = fnv_file(os.path.join(a.out, 'palette.rgba'))
    inputs['console/tests/display_expected/plane_adopt.bin'] = fnv_file(os.path.join(a.out, 'plane_adopt.bin'))
    meta = {'generator': 'tools/display/make_native_expected.py', 'alpha': {'plain': 255, 'bloom': 254},
            'overrides': ov, 'inputs': inputs, 'cases': cases}
    open(os.path.join(a.out, 'cases.json'), 'w').write(json.dumps(meta, indent=1) + '\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
