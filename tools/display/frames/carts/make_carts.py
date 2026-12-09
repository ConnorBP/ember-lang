#!/usr/bin/env python3
"""make_carts.py: re-cut the scratch HOMEFIRE carts from the repo's current console/carts/homefire.ember.
   python3 make_carts.py [HOMEFIRE_SRC]   (writes next to this script)
Each edit is an exact-text patch and asserts its anchor exists once, so it fails loudly if homefire.ember changed.
  homefire_dusk1100.ember / homefire_night1250.ember : @entry ends with  g_min = M; g_night = phase_of(g_min); g_lkey = -1;
  *_raw.ember : pal_half() and pal_dark() emptied, shade(c, st) returns c (the night remaps off)
  homefire_t3000_raw.ember : remaps off, clock untouched (for the F3 run)
"""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
SRC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, '..', '..', '..', '..', 'console', 'carts', 'homefire.ember')
src = open(SRC).read()
boot_old = """  if (load_game()) { settle_house(); w_state = g_coal != 0 ? 6 : 2; w_act = g_coal != 0 ? 0 : V_WAVE; }
  else { w_state = 2; w_act = V_WAVE; }
  g_mode = 0;
  return 1;"""
half_old = """fn pal_half() {
  pal(SLATE, DUSK); pal(STEEL, SLATE); pal(FOG, STEEL); pal(MIST, FOG); pal(DUSK, NIGHT); pal(FROST, MIST);
  pal(FLAME, EMBER); pal(BLAZE, FLAME); pal(TIDE, STEEL);
}"""
dark_old = """fn pal_dark() {
  pal(SLATE, NIGHT); pal(STEEL, DUSK); pal(FOG, SLATE); pal(MIST, STEEL); pal(DUSK, VOID); pal(FROST, FOG);
  pal(TIDE, DUSK); pal(CINDER, VOID); pal(EMBER, CINDER); pal(FLAME, CINDER); pal(BLAZE, EMBER); pal(AMBER, EMBER);
}"""
shade_old = """fn shade(c: i64, st: i64) -> i64 {
  if (st == 1) { return HALF_MAP[c]; }
  if (st == 2) { return DARK_MAP[c]; }
  return c;
}"""
for s in (boot_old, half_old, dark_old, shade_old):
    assert src.count(s) == 1, 'anchor not found once: ' + s.splitlines()[0]
def at(s, minute):
    return s.replace(boot_old, boot_old.replace("  g_mode = 0;\n",
        "  g_mode = 0;\n  // SCRATCH (display frame set): jump the clock after the save is loaded\n"
        "  g_min = %d; g_night = phase_of(g_min); g_lkey = -1;\n" % minute))
def raw(s):
    s = s.replace(half_old, "// SCRATCH (display frame set): the night remaps are off (a backlight would dim instead)\nfn pal_half() {\n}")
    s = s.replace(dark_old, "fn pal_dark() {\n}")
    return s.replace(shade_old, "fn shade(c: i64, st: i64) -> i64 {\n  return c;\n}")
out = {'homefire_dusk1100.ember': at(src, 1100), 'homefire_night1250.ember': at(src, 1250),
       'homefire_night1250_raw.ember': raw(at(src, 1250)), 'homefire_dusk1100_raw.ember': raw(at(src, 1100)),
       'homefire_t3000_raw.ember': raw(src)}
for k, v in out.items():
    open(os.path.join(HERE, k), 'w').write(v)
print('wrote', ', '.join(sorted(out)))
