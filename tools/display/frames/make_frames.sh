#!/usr/bin/env bash
# Regenerates the whole display frame set (every .idx/.png/_1x.png/.run.txt, the sheets).
#   bash make_frames.sh            (run from anywhere; writes next to this script)
# Needs: the repo's build/console_run (cmake --build build --target console_run), python3 with PIL.
set -euo pipefail
H="$(cd "$(dirname "$0")" && pwd)"; cd "$H"
R="$(cd "$H/../../.." && pwd)"   # the repo root
FX=$R/console/tests/fixtures/homefire_v1_day4_cot.txt
HF=$R/console/carts/homefire.ember
LE=$R/console/carts/last_ember.ember
CONT='30:16,31:0'            # A on the title = CONTINUE (as iso/rooms.py does)
WH="g_min,g_day,g_night,w_state,w_act,w_obj,w_tx,w_ty,w_hidden,g_mode,lamp_off,g_ev,g_n,g_fstyle,g_wstyle,g_mood"
WL="g_mode,g_heat,g_flash,g_hflash,g_inv,g_score"
mkdir -p tmp
python3 carts/make_carts.py "$HF"          # re-cut the scratch carts from the current homefire.ember
d() { python3 dump.py "$@"; }

# ---- HOMEFIRE: the user's room (day4_cot save), seed 0xC0FFEE ----
d home_day   "$HF" 240 --input "$CONT" --saves-in "$FX" --watch "$WH" \
  --label "home_day: HOMEFIRE, save homefire_v1_day4_cot, A (CONTINUE) at t30, unmodified cart. 15:17 day 4 (rain day). Wick at the workbench."
d home_dusk  carts/homefire_dusk1100.ember 240 --input "$CONT" --saves-in "$FX" --watch "$WH" \
  --label "home_dusk: scratch cart = homefire + g_min=1100 set in @entry after the save loads. 18:37 dusk (g_night 1): half light away from Wick and the lamp."
d home_night carts/homefire_night1250.ember 240 --input "$CONT" --saves-in "$FX" --watch "$WH" \
  --label "home_night: scratch cart = homefire + g_min=1250 set in @entry. 21:07 night (g_night 2); TIN LAMP lit (lamp_off 0), Wick awake (his light radius 2)."
d home_night_t3000 "$HF" 3000 --input '30:64,31:0' --saves-in "$FX" --watch "$WH" \
  --label "home_night_t3000: the headless F3 run (START at t30, unmodified cart) at t3000: 19:07 night, Wick asleep on the cot. Pinned fnv 20cdf305."
d home_night_raw carts/homefire_night1250_raw.ember 240 --input "$CONT" --saves-in "$FX" --watch "$WH" \
  --label "home_night_raw: as home_night (same minute and tick) with pal_half/pal_dark emptied and shade() returning c: no night remap, sky still VOID."
# extras
d home_dusk_raw carts/homefire_dusk1100_raw.ember 240 --input "$CONT" --saves-in "$FX" --watch "$WH" \
  --label "home_dusk_raw (extra): as home_dusk with the night remaps off (the dusk sky band stays)."
d home_night_t3000_raw carts/homefire_t3000_raw.ember 3000 --input '30:64,31:0' --saves-in "$FX" --watch "$WH" \
  --label "home_night_t3000_raw (extra): the F3 run with the night remaps off (same state as home_night_t3000)."

# ---- LAST EMBER, --input std, seed 0xC0FFEE ----
d last_ember_a "$LE" 1200 --input std --watch "$WL" \
  --label "last_ember_a: LAST EMBER --input std, play: heat-3 flame (FLAME..SPARK), sparks, a +50 popup, rain, hills."
d last_ember_b "$LE" 2700 --input std --watch "$WL" \
  --label "last_ember_b: LAST EMBER --input std, steady play: heat-2 flame, puddle (TIDE), the usual NIGHT sky."
d last_ember_flash "$LE" 2517 --input std --watch "$WL" \
  --label "last_ember_flash (extra, transient): a lightning frame (4 lit ticks in a 5-tick strobe): sky SLATE, clouds MIST."
d last_ember_hit "$LE" 3200 --input std --watch "$WL" \
  --label "last_ember_hit (extra, transient): the red hit flash (2 ticks on a hit, 4 on game over): sky CINDER."
d last_ember_t1800 "$LE" 1800 --input std --watch "$WL" \
  --label "last_ember_t1800 (extra; golden d54e71b9): LAST EMBER --input std, the SNUFFED OUT game-over panel."
d last_ember_t3600 "$LE" 3600 --input std --watch "$WL" \
  --label "last_ember_t3600 (extra; golden 02ffd5dc): play, the flame hidden by the hit blink."

# ---- HELLO ----
d hello "$R/console/carts/hello.ember" 120 --input hello \
  --label "hello: console/carts/hello.ember --input hello at t120 (golden 0a5150f3): text, the spark sprite, the status bar."

# ---- sheets (5x and 6x, nearest) ----
python3 sheet.py home_compare.png 5 2 home_day home_dusk home_night home_night_raw
python3 sheet.py home_t3000_pair.png 5 2 home_night_t3000 home_night_t3000_raw
python3 sheet.py crate_strip.png 6 3 crop=56,36,112,80 home_day home_dusk home_night home_night_t3000 home_night_raw home_night_t3000_raw
python3 sheet.py last_ember_set.png 5 2 last_ember_a last_ember_b last_ember_flash last_ember_hit
echo done
