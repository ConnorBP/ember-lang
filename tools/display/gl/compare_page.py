#!/usr/bin/env python3
"""compare_page.py - the page's readPixels dumps (page_check.mjs) against ref.py.

  python3 tools/display/gl/compare_page.py OUT/gl      # exits 1 when a dump has mean |d| >= 0.08 or max > 4

The mean limit was 0.05 until 2026-12-22. Since then both bloom levels are added in one more 8-bit target before they are stretched to
the window (plan_DISPLAY.md 17.2), and Warm glow comes to 0.063 with a largest difference of 2; Soft LCD to 0.032.

A dump is named FRAME__PRESET__L<level>__s<scale>.rgb (a 160s x 144s RGB image, top row first).
"""
import glob, os, re, sys
import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import ref

bad = 0
for f in sorted(glob.glob(os.path.join(sys.argv[1], '*.rgb'))):
    m = re.match(r'(.+)__(\w+)__L(\d+)__s(\d+)\.rgb$', os.path.basename(f))
    frame, preset, level, s = m.group(1), m.group(2), int(m.group(3)), int(m.group(4))
    got = np.fromfile(f, np.uint8).reshape(144 * s, 160 * s, 3).astype(np.int64)
    want = np.asarray(ref.render(ref.load_idx(frame), preset, level=level, s=s)).astype(np.int64)
    if want.dtype != np.int64 or want.max() <= 1:
        want = np.round(np.asarray(ref.render(ref.load_idx(frame), preset, level=level, s=s)) * 255).astype(np.int64)
    d = np.abs(got - want)
    ok = d.mean() < 0.08 and d.max() <= 4
    bad += not ok
    print('%-5s %-34s mean |d| %.4f  max %d  >2: %.3f%%' % ('ok' if ok else 'FAIL', os.path.basename(f), d.mean(), d.max(), 100.0 * (d > 2).mean()))
sys.exit(1 if bad else 0)
