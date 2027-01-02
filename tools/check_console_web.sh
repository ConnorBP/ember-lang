#!/usr/bin/env bash
# Gate for the committed Ember Pocket web modules (docs/planning/plan_RETRO_CONSOLE.md).
#   tools/check_console_web.sh [REPO_ROOT]
# Runs the node ABI test (no Emscripten needed) on BOTH web/console/ember_console.js (wasm EH) and
# web/console/ember_console_js.js (wasm2js) against console/tests/golden.txt. Fails when a module cannot be
# loaded, when a check or golden FNV fails, or when the carts embedded in a module differ from console/carts/
# ("stale embed"), and when the module build-input stamp console/web_module_inputs.txt does not match the tree. Used by .github/workflows/ci.yml and .github/workflows/pages.yml so they cannot drift.
set -euo pipefail

ROOT="${1:-$(cd "$(dirname "$0")/.." && pwd)}"
LOGDIR="$(mktemp -d)"
trap 'rm -rf "$LOGDIR"' EXIT
rc=0
# the end of a log, and before it every line that says FAIL: a long test prints hundreds of good lines after the bad one
show_log() { grep -n -E '(^|[^A-Za-z])FAIL' "$2" | head -20 || true; tail -"$1" "$2"; }

# The stale-embed check greps the test's output; fail loudly if the test stops printing that note.
grep -q 'stale embed' "$ROOT/console/tests/console_abi_test.cjs" || {
  echo '::error::console_abi_test.cjs no longer prints "stale embed"; update tools/check_console_web.sh'
  exit 1
}

# ---- static gates for the page files (docs/planning/plan_CART2_LIFESIM.md 4.E.12); they run before the module checks ----
# The generated modules are excluded from the JS lists; the dev mock and bench are covered.
JSFILES=()
for f in "$ROOT"/web/console/*.js "$ROOT"/web/console/dev/*.js "$ROOT"/web/console/admin/*.js; do
  [ -f "$f" ] || continue
  case "$(basename "$f")" in ember_console.js|ember_console_js.js) continue ;; esac
  JSFILES+=("$f")
done
echo "== static gates (${#JSFILES[@]} page js files)"
for f in "${JSFILES[@]}"; do
  node --check "$f" > "$LOGDIR/check.out" 2>&1 || { cat "$LOGDIR/check.out"; echo "::error::node --check failed on ${f#$ROOT/}"; rc=1; }
done
# RC 4.B.13: page files are pure ASCII
for f in "${JSFILES[@]}" "$ROOT/web/console/index.html" "$ROOT/web/console/console.css" "$ROOT/web/console/ui_kit.css" "$ROOT/web/console/ide_docs.css" "$ROOT/web/console/dev/ide_bench.html" "$ROOT/web/console/admin/index.html" "$ROOT/web/console/admin/admin.css"; do
  [ -f "$f" ] || { echo "::error::${f#$ROOT/} is missing"; rc=1; continue; }
  n="$(LC_ALL=C tr -d '\11\12\15\40-\176' < "$f" | wc -c | tr -d ' ')"
  [ "$n" = 0 ] || { echo "::error::${f#$ROOT/} holds $n non-ASCII or control bytes (page files are ASCII only, RC 4.B.13)"; rc=1; }
done
# forbidden APIs, and the one innerHTML sink (escaped lexer output) must carry its marker
if bad="$(grep -nE 'alert\(|confirm\(|prompt\(|window\.open\(|insertAdjacentHTML|outerHTML *=|document\.write|eval\(|new Function' "${JSFILES[@]}" 2>/dev/null)" && [ -n "$bad" ]; then
  printf '%s\n' "$bad"; echo "::error::a forbidden API appears in the page js files"; rc=1
fi
if bad="$(grep -n 'innerHTML' "${JSFILES[@]}" 2>/dev/null | grep -v '// innerHTML: escaped lexer output' || true)" && [ -n "$bad" ]; then
  printf '%s\n' "$bad"; echo "::error::an innerHTML line lacks the marker '// innerHTML: escaped lexer output'"; rc=1
fi
# every lazily loaded file named in app.js exists (pages.yml only checks index.html's references)
while IFS= read -r lf; do
  [ -n "$lf" ] || continue
  [ -f "$ROOT/web/console/$lf" ] || { echo "::error::app.js loads '$lf', which does not exist under web/console/"; rc=1; }
done < <(grep -oE "load(Script|Style)\('[^']*'\)" "$ROOT/web/console/app.js" | sed -E "s/^load(Script|Style)\('//; s/'\)\$//")
node "$ROOT/tools/bundle_carts.cjs" --check "$ROOT" || { echo "::error::a committed cart bundle is stale: run node tools/bundle_carts.cjs"; rc=1; }
bash "$ROOT/tools/test_console_inputs_hash.sh" "$ROOT" > "$LOGDIR/inputs_hash.out" 2>&1 || { cat "$LOGDIR/inputs_hash.out"; echo "::error::test_console_inputs_hash failed"; rc=1; }
node "$ROOT/tools/build_web_carts.cjs" --check "$ROOT" || { echo "::error::web/console/carts is stale: run node tools/build_web_carts.cjs (the games the page fetches, and their list)"; rc=1; }
# the interpreter's loop in the JavaScript fallback is below the size up to which V8 makes fast code of a function (control: a limit no loop can meet)
node "$ROOT/tools/perf/fallback_loop_size.cjs" "$ROOT/web/console/ember_console_js.js" || { echo "::error::the interpreter's loop in ember_console_js.js is too large for V8's compiler: every game runs several times slower there (src/thin_interp.cpp, EMBER_OWN_FN)"; rc=1; }
if node "$ROOT/tools/perf/fallback_loop_size.cjs" "$ROOT/web/console/ember_console_js.js" 100 > /dev/null; then echo "::error::fallback_loop_size.cjs passes a loop over its limit"; rc=1; fi
node "$ROOT/tools/build_game_faces.cjs" --check || { echo "::error::web/console/game_faces.js is stale: run node tools/build_game_faces.cjs (the pictures of the games in the Open panel)"; rc=1; }
node "$ROOT/tools/embed_console_docs.cjs" --check "$ROOT" || { echo "::error::ide_docs_data.js is stale: run node tools/embed_console_docs.cjs"; rc=1; }

# Run the independent Node test suites in two 4-way parallel waves (bash 3.2+ portable, buffered output per job)
# so CI and Cloudflare Pages builds stay well within their time limits as the cart library grows.
# CONSOLE_WEB_PART=K/8 runs one of eight parts (ci.yml runs all eight, each on a machine of its own); without it everything runs here. Every group
# has its part in this one table. A group without one, or one that no run_wave line names, fails the gate, so that no test can be left out unseen.
PART="${CONSOLE_WEB_PART:-}"
case "$PART" in ''|1/8|2/8|3/8|4/8|5/8|6/8|7/8|8/8) ;; *) echo "::error::CONSOLE_WEB_PART: expected K/8 with K from 1 to 8, not '$PART'"; exit 2 ;; esac
wave_part() {
  case "$1" in
    wave1_*) echo 1/8 ;;
    wave2_mod_*|wave2_warmlings|wave2_updraft|wave2_pinball|wave2_lantern_wall|wave2_spire_flight|wave2_wildfire_karts|wave2_wildfire_karts_view|wave2_ember_brawl|wave2_showcase_carts|wave2_scoreboards|wave2_cairnlight_fires) echo 2/8 ;;
    wave2_cart_*|wave3_glasskey_hall|wave3_first_minute|wave2_cairnlight_cords) echo 3/8 ;;
    wave2_cairnlight_play|wave2_cairnlight_survive|wave2_cairnlight_wide) echo 4/8 ;;
    wave2_cairnlight_hashes|wave2_cairnlight_long|wave3_vox_wall) echo 5/8 ;;
    wave2_cairnlight_first|wave2_cairnlight_flame|wave2_cairnlight_night|wave2_cairnlight_voices|wave2_cairnlight_slag) echo 6/8 ;;
    wave2_cairnlight_boat|wave2_cairnlight_caves|wave2_cairnlight_awake|wave2_cairnlight_belts) echo 7/8 ;;
    wave3_romis_castle|wave4_romis_sweeps|wave2_cairnlight_stores) echo 8/8 ;;
    *) echo none ;;
  esac
}
NAMED=" "
run_wave() {
  local pids=() names=() name part
  while [ "$#" -gt 0 ]; do
    name="$1"; shift
    NAMED="$NAMED$name "
    if [ "$name" != deploy_quick_tests ]; then
      part="$(wave_part "$name")"
      [ "$part" != none ] || { echo "::error::$name has no part in wave_part()"; rc=1; }
      if [ -n "$PART" ] && [ "$part" != "$PART" ]; then continue; fi
    fi
    "$name" > "$LOGDIR/wave_${name}.out" 2>&1 &
    pids+=($!)
    names+=("$name")
  done
  local i=0
  while [ "$i" -lt "${#pids[@]}" ]; do
    wait "${pids[$i]}" || rc=1
    cat "$LOGDIR/wave_${names[$i]}.out"
    i=$((i + 1))
  done
}

wave1_music_js() {
  local sub_rc=0 t_music=$SECONDS
  node "$ROOT/console/tests/music_kit_test.cjs" "$ROOT" "$ROOT/web/console/ember_console_js.js" > "$LOGDIR/music_kit_js.log" 2>&1 || { show_log 40 "$LOGDIR/music_kit_js.log"; echo "::error::music_kit_test (ember_console_js.js) failed"; sub_rc=1; }
  grep -q '^music_kit_test: PASS$' "$LOGDIR/music_kit_js.log" || { show_log 20 "$LOGDIR/music_kit_js.log"; echo "::error::music_kit_test (ember_console_js.js) printed no PASS line"; sub_rc=1; }
  grep -E '^ +(budget:|WARNING:)' "$LOGDIR/music_kit_js.log" || true
  echo "== music_kit_test (wasm2js): $((SECONDS - t_music)) s (time is information only)"
  node "$ROOT/console/tests/music_balance_test.cjs" "$ROOT" > "$LOGDIR/music_balance.log" 2>&1 || { show_log 20 "$LOGDIR/music_balance.log"; echo "::error::music_balance_test failed"; sub_rc=1; }
  grep -q '^music_balance_test: PASS$' "$LOGDIR/music_balance.log" || { echo "::error::music_balance_test printed no PASS line"; sub_rc=1; }
  node "$ROOT/console/tests/music_mix_web_test.cjs" "$ROOT" > "$LOGDIR/music_mix_web.log" 2>&1 || { show_log 20 "$LOGDIR/music_mix_web.log"; echo "::error::music_mix_web_test failed"; sub_rc=1; }
  return "$sub_rc"
}

wave1_ide_logic() {
  local sub_rc=0 t0=$SECONDS
  node "$ROOT/console/tests/ide_logic_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" "$ROOT/web/console/ember_console_js.js" > "$LOGDIR/ide_logic.log" 2>&1 || { show_log 40 "$LOGDIR/ide_logic.log"; echo "::error::ide_logic_test failed"; sub_rc=1; }
  grep -q '^ide_logic_test: PASS$' "$LOGDIR/ide_logic.log" || { show_log 20 "$LOGDIR/ide_logic.log"; echo "::error::ide_logic_test printed no PASS line"; sub_rc=1; }
  echo "== ide_logic_test: $((SECONDS - t0)) s (time is information only)"
  return "$sub_rc"
}

wave1_ide_sprite() {
  local sub_rc=0 t0=$SECONDS
  node "$ROOT/console/tests/ide_sprite_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" "$ROOT/web/console/ember_console_js.js" > "$LOGDIR/ide_sprite.log" 2>&1 || { show_log 40 "$LOGDIR/ide_sprite.log"; echo "::error::ide_sprite_test failed"; sub_rc=1; }
  grep -q '^ide_sprite_test: PASS$' "$LOGDIR/ide_sprite.log" || { show_log 20 "$LOGDIR/ide_sprite.log"; echo "::error::ide_sprite_test printed no PASS line"; sub_rc=1; }
  echo "ide_sprite_test: $((SECONDS - t0)) s"
  return "$sub_rc"
}

wave1_music_wasm_and_fast() {
  local sub_rc=0 t0 t_music t_audio t_mui t_cx t_cs t_sh t_ls
  node "$ROOT/console/tests/bundle_carts_test.cjs" "$ROOT" > "$LOGDIR/bundle_carts.log" 2>&1 || { show_log 40 "$LOGDIR/bundle_carts.log"; echo "::error::bundle_carts_test failed"; sub_rc=1; }
  grep -q '^bundle_carts_test: PASS$' "$LOGDIR/bundle_carts.log" || { show_log 20 "$LOGDIR/bundle_carts.log"; echo "::error::bundle_carts_test printed no PASS line"; sub_rc=1; }
  node "$ROOT/console/tests/saves_logic_test.cjs" "$ROOT" > "$LOGDIR/saves_logic.log" 2>&1 || { show_log 40 "$LOGDIR/saves_logic.log"; echo "::error::saves_logic_test failed"; sub_rc=1; }
  grep -q '^saves_logic_test: PASS$' "$LOGDIR/saves_logic.log" || { show_log 20 "$LOGDIR/saves_logic.log"; echo "::error::saves_logic_test printed no PASS line"; sub_rc=1; }
  node "$ROOT/console/tests/saves_isolation_test.cjs" "$ROOT" > "$LOGDIR/saves_isolation.log" 2>&1 || { show_log 40 "$LOGDIR/saves_isolation.log"; echo "::error::saves_isolation_test failed"; sub_rc=1; }
  grep -q '^saves_isolation_test: PASS$' "$LOGDIR/saves_isolation.log" || { show_log 20 "$LOGDIR/saves_isolation.log"; echo "::error::saves_isolation_test printed no PASS line"; sub_rc=1; }
  node "$ROOT/console/tests/display_lut_test.cjs" "$ROOT" > "$LOGDIR/display_lut.log" 2>&1 || { show_log 40 "$LOGDIR/display_lut.log"; echo "::error::display_lut_test failed"; sub_rc=1; }
  grep -q '^display_lut_test: PASS$' "$LOGDIR/display_lut.log" || { show_log 20 "$LOGDIR/display_lut.log"; echo "::error::display_lut_test printed no PASS line"; sub_rc=1; }
  node "$ROOT/tools/display/gen_native_display.cjs" --check "$ROOT" > "$LOGDIR/display_native_gen.log" 2>&1 || { show_log 20 "$LOGDIR/display_native_gen.log"; echo "::error::gen_native_display --check failed (native shader/preset tables are stale)"; sub_rc=1; }
  node "$ROOT/tools/make_title_logos.cjs" --check "$ROOT" > "$LOGDIR/title_logos_gen.log" 2>&1 || { show_log 20 "$LOGDIR/title_logos_gen.log"; echo "::error::make_title_logos --check failed (a title_logo.ember is stale)"; sub_rc=1; }
  # title_words_test: on the title of every game no word lies over another and the line of the scoreboard is there; start_menu_test: the first press starts a game, and the menu's words
  for t in title_words_test start_menu_test; do
    node "$ROOT/console/tests/$t.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/$t.log" 2>&1 || { show_log 40 "$LOGDIR/$t.log"; echo "::error::$t failed"; sub_rc=1; }
    grep -q "^$t: PASS$" "$LOGDIR/$t.log" || { show_log 20 "$LOGDIR/$t.log"; echo "::error::$t printed no PASS line"; sub_rc=1; }
  done
  node "$ROOT/console/tests/title_logo_test.cjs" "$ROOT" > "$LOGDIR/title_logo.log" 2>&1 || { show_log 40 "$LOGDIR/title_logo.log"; echo "::error::title_logo_test failed"; sub_rc=1; }
  grep -q '^title_logo_test: PASS$' "$LOGDIR/title_logo.log" || { show_log 20 "$LOGDIR/title_logo.log"; echo "::error::title_logo_test printed no PASS line"; sub_rc=1; }
  node "$ROOT/tools/gen_vox_sin.cjs" --check "$ROOT" > "$LOGDIR/vox_sin.log" 2>&1 || { show_log 20 "$LOGDIR/vox_sin.log"; echo "::error::gen_vox_sin --check failed (console_vox_sin.inc is stale)"; sub_rc=1; }
  t0=$SECONDS
  node "$ROOT/console/tests/ide_sprite_ui_test.cjs" "$ROOT" > "$LOGDIR/ide_sprite_ui.log" 2>&1 || { show_log 40 "$LOGDIR/ide_sprite_ui.log"; echo "::error::ide_sprite_ui_test failed"; sub_rc=1; }
  grep -q '^ide_sprite_ui_test: PASS$' "$LOGDIR/ide_sprite_ui.log" || { show_log 20 "$LOGDIR/ide_sprite_ui.log"; echo "::error::ide_sprite_ui_test printed no PASS line"; sub_rc=1; }
  echo "ide_sprite_ui_test: $((SECONDS - t0)) s"
  t0=$SECONDS
  node "$ROOT/console/tests/ide_tilemap_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/ide_tilemap.log" 2>&1 || { show_log 40 "$LOGDIR/ide_tilemap.log"; echo "::error::ide_tilemap_test failed"; sub_rc=1; }
  grep -q '^ide_tilemap_test: PASS$' "$LOGDIR/ide_tilemap.log" || { show_log 20 "$LOGDIR/ide_tilemap.log"; echo "::error::ide_tilemap_test printed no PASS line"; sub_rc=1; }
  echo "ide_tilemap_test: $((SECONDS - t0)) s"
  # cart_tunes_test: every tune a shipped cart plays parses (a refused tune never plays)
  node "$ROOT/console/tests/cart_tunes_test.cjs" "$ROOT" > "$LOGDIR/cart_tunes.log" 2>&1 || { show_log 40 "$LOGDIR/cart_tunes.log"; echo "::error::cart_tunes_test failed"; sub_rc=1; }
  grep -q '^cart_tunes_test: PASS$' "$LOGDIR/cart_tunes.log" || { show_log 20 "$LOGDIR/cart_tunes.log"; echo "::error::cart_tunes_test printed no PASS line"; sub_rc=1; }
  # music_kit_test (wasm EH): the pure sections plus the wasm module sections (plan_MUSIC_KIT 5.1, 5.2); time rows print only
  t_music=$SECONDS
  node "$ROOT/console/tests/music_kit_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/music_kit.log" 2>&1 || { show_log 40 "$LOGDIR/music_kit.log"; echo "::error::music_kit_test (ember_console.js) failed"; sub_rc=1; }
  grep -q '^music_kit_test: PASS$' "$LOGDIR/music_kit.log" || { show_log 20 "$LOGDIR/music_kit.log"; echo "::error::music_kit_test (ember_console.js) printed no PASS line"; sub_rc=1; }
  grep -E '^ +(budget:|WARNING:)' "$LOGDIR/music_kit.log" || true
  echo "== music_kit_test (wasm): $((SECONDS - t_music)) s (time is information only)"
  # audio_test pins the node calls of web/console/audio.js (plan_MUSIC_KIT 5.4); the elapsed seconds are printed, never gated
  t_audio=$SECONDS
  node "$ROOT/console/tests/audio_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/audio.log" 2>&1 || { show_log 40 "$LOGDIR/audio.log"; echo "::error::audio_test failed"; sub_rc=1; }
  grep -q '^audio_test: PASS$' "$LOGDIR/audio.log" || { show_log 20 "$LOGDIR/audio.log"; echo "::error::audio_test printed no PASS line"; sub_rc=1; }
  echo "== audio_test: $((SECONDS - t_audio)) s (time is information only)"
  # audio_wake_test: the sleep-and-return rules of app.js's audio wake block against the real audio.js (spec 4.B.12)
  node "$ROOT/console/tests/audio_wake_test.cjs" "$ROOT" > "$LOGDIR/audio_wake.log" 2>&1 || { show_log 40 "$LOGDIR/audio_wake.log"; echo "::error::audio_wake_test failed"; sub_rc=1; }
  grep -q '^audio_wake_test: PASS$' "$LOGDIR/audio_wake.log" || { show_log 20 "$LOGDIR/audio_wake.log"; echo "::error::audio_wake_test printed no PASS line"; sub_rc=1; }
  # log_hold_test: links in the Log do not scroll away or get evicted while pressed, hovered, or focused
  node "$ROOT/console/tests/log_hold_test.cjs" > "$LOGDIR/log_hold.log" 2>&1 || { show_log 40 "$LOGDIR/log_hold.log"; echo "::error::log_hold_test failed"; sub_rc=1; }
  grep -q '^log_hold_test: PASS$' "$LOGDIR/log_hold.log" || { show_log 20 "$LOGDIR/log_hold.log"; echo "::error::log_hold_test printed no PASS line"; sub_rc=1; }
  # audio_filters_test: the lane routing of audio.js for the music filters against a fake AudioContext with an AudioWorklet (plan_MUSIC_FILTERS 3)
  node "$ROOT/console/tests/audio_filters_test.cjs" "$ROOT" > "$LOGDIR/audio_filters.log" 2>&1 || { show_log 40 "$LOGDIR/audio_filters.log"; echo "::error::audio_filters_test failed"; sub_rc=1; }
  grep -q '^audio_filters_test: PASS$' "$LOGDIR/audio_filters.log" || { show_log 20 "$LOGDIR/audio_filters.log"; echo "::error::audio_filters_test printed no PASS line"; sub_rc=1; }
  # the reverb and the glue of the music mix: the worklets alone, then audio.js with them (ducking by real kicks only, a node that fails is left out)
  node "$ROOT/console/tests/filter_mix_worklet_test.cjs" "$ROOT" > "$LOGDIR/filter_mix_worklet.log" 2>&1 || { show_log 40 "$LOGDIR/filter_mix_worklet.log"; echo "::error::filter_mix_worklet_test failed"; sub_rc=1; }
  node "$ROOT/console/tests/audio_mix_fix_test.cjs" "$ROOT" > "$LOGDIR/audio_mix_fix.log" 2>&1 || { show_log 40 "$LOGDIR/audio_mix_fix.log"; echo "::error::audio_mix_fix_test failed"; sub_rc=1; }
  # music_ui_test: the Music panel against a fake DOM, and the hook block cut from app.js (plan_MUSIC_KIT 2.7, 5.1); elapsed seconds are printed, never gated
  t_mui=$SECONDS
  node "$ROOT/console/tests/music_ui_test.cjs" "$ROOT" > "$LOGDIR/music_ui.log" 2>&1 || { show_log 40 "$LOGDIR/music_ui.log"; echo "::error::music_ui_test failed"; sub_rc=1; }
  grep -q '^music_ui_test: PASS$' "$LOGDIR/music_ui.log" || { show_log 20 "$LOGDIR/music_ui.log"; echo "::error::music_ui_test printed no PASS line"; sub_rc=1; }
  echo "== music_ui_test: $((SECONDS - t_mui)) s (time is information only)"
  # ide_cart_files_test: the editor's tools across the files of a cart (symbol index, go to, completion, sprite, Music, import jump, Copy cart); node only
  t_cx=$SECONDS
  node "$ROOT/console/tests/ide_cart_files_test.cjs" "$ROOT" > "$LOGDIR/ide_cart_files.log" 2>&1 || { show_log 40 "$LOGDIR/ide_cart_files.log"; echo "::error::ide_cart_files_test failed"; sub_rc=1; }
  grep -q '^ide_cart_files_test: PASS$' "$LOGDIR/ide_cart_files.log" || { show_log 20 "$LOGDIR/ide_cart_files.log"; echo "::error::ide_cart_files_test printed no PASS line"; sub_rc=1; }
  grep -E '^ +index of ' "$LOGDIR/ide_cart_files.log" || true
  echo "== ide_cart_files_test: $((SECONDS - t_cx)) s (time is information only)"
  # cart_store_test: what a project keeps in storage (orphans, a bad manifest, interrupted writes, the guard over the bundle, the kept project); node only
  t_cs=$SECONDS
  node "$ROOT/console/tests/cart_store_test.cjs" "$ROOT" > "$LOGDIR/cart_store.log" 2>&1 || { show_log 40 "$LOGDIR/cart_store.log"; echo "::error::cart_store_test failed"; sub_rc=1; }
  grep -q '^cart_store_test: PASS$' "$LOGDIR/cart_store.log" || { show_log 20 "$LOGDIR/cart_store.log"; echo "::error::cart_store_test printed no PASS line"; sub_rc=1; }
  echo "== cart_store_test: $((SECONDS - t_cs)) s (time is information only)"
  # two_windows_test: one cart open in several windows over a modelled browser storage (random windows, the same moment, sleep, kills, a full storage, a page from before): nothing typed is lost; node only
  node "$ROOT/console/tests/two_windows_test.cjs" "$ROOT" > "$LOGDIR/two_windows.log" 2>&1 || { show_log 40 "$LOGDIR/two_windows.log"; echo "::error::two_windows_test failed"; sub_rc=1; }
  grep -q '^two_windows_test: PASS$' "$LOGDIR/two_windows.log" || { show_log 20 "$LOGDIR/two_windows.log"; echo "::error::two_windows_test printed no PASS line"; sub_rc=1; }
  # cart_fetch_test: the page's way to the games the web module does not hold (carts/NAME.ember against carts/index.json: a changed byte, a cut text, a half-updated site are refused); node only
  node "$ROOT/console/tests/cart_fetch_test.cjs" "$ROOT" > "$LOGDIR/cart_fetch.log" 2>&1 || { show_log 40 "$LOGDIR/cart_fetch.log"; echo "::error::cart_fetch_test failed"; sub_rc=1; }
  grep -q '^cart_fetch_test: PASS$' "$LOGDIR/cart_fetch.log" || { show_log 20 "$LOGDIR/cart_fetch.log"; echo "::error::cart_fetch_test printed no PASS line"; sub_rc=1; }
  # thin_scripts_test: the staged site's scripts without comments and indentation mean what their sources mean (tools/pwa/thin_scripts.py); node and python3
  node "$ROOT/console/tests/thin_scripts_test.cjs" "$ROOT" > "$LOGDIR/thin_scripts.log" 2>&1 || { show_log 40 "$LOGDIR/thin_scripts.log"; echo "::error::thin_scripts_test failed"; sub_rc=1; }
  grep -q '^thin_scripts_test: PASS$' "$LOGDIR/thin_scripts.log" || { show_log 20 "$LOGDIR/thin_scripts.log"; echo "::error::thin_scripts_test printed no PASS line"; sub_rc=1; }
  # page_load_test: what the page loads and when (page_load.js: the program's two halves are of one build or refused, early answers, groups of files); node only
  node "$ROOT/console/tests/page_load_test.cjs" "$ROOT" > "$LOGDIR/page_load.log" 2>&1 || { show_log 40 "$LOGDIR/page_load.log"; echo "::error::page_load_test failed"; sub_rc=1; }
  grep -q '^page_load_test: PASS$' "$LOGDIR/page_load.log" || { show_log 20 "$LOGDIR/page_load.log"; echo "::error::page_load_test printed no PASS line"; sub_rc=1; }
  # one_version_test: a page older than the game it fetched asks once for its own page and reloads at most once (same build, other build, twice, storage refused, no network, slow, changed text, Market cart, embed); node only
  node "$ROOT/console/tests/one_version_test.cjs" "$ROOT" > "$LOGDIR/one_version.log" 2>&1 || { show_log 40 "$LOGDIR/one_version.log"; echo "::error::one_version_test failed"; sub_rc=1; }
  grep -q '^one_version_test: PASS' "$LOGDIR/one_version.log" || { show_log 20 "$LOGDIR/one_version.log"; echo "::error::one_version_test printed no PASS line"; sub_rc=1; }
  # ec_watch_test: ec_watch, the read-only look at a game's globals, in both committed web modules (scalars, array elements, lists, maps, what cannot be read, reading changes nothing); node only
  node "$ROOT/console/tests/ec_watch_test.cjs" "$ROOT" > "$LOGDIR/ec_watch.log" 2>&1 || { show_log 40 "$LOGDIR/ec_watch.log"; echo "::error::ec_watch_test failed"; sub_rc=1; }
  grep -q '^ec_watch_test: PASS$' "$LOGDIR/ec_watch.log" || { show_log 20 "$LOGDIR/ec_watch.log"; echo "::error::ec_watch_test printed no PASS line"; sub_rc=1; }
  # agent_kit_test: the agent kit (every command, the MCP conversation, the path guard, damaged and offline downloads, each guard with a control); node, bash and python3
  t_ak=$SECONDS
  node "$ROOT/console/tests/agent_kit_test.cjs" "$ROOT" > "$LOGDIR/agent_kit.log" 2>&1 || { show_log 40 "$LOGDIR/agent_kit.log"; echo "::error::agent_kit_test failed"; sub_rc=1; }
  grep -q '^agent_kit_test: PASS$' "$LOGDIR/agent_kit.log" || { show_log 20 "$LOGDIR/agent_kit.log"; echo "::error::agent_kit_test printed no PASS line"; sub_rc=1; }
  echo "== agent_kit_test: $((SECONDS - t_ak)) s (time is information only)"
  # agent_kit_safety_test: the same kit seen by somebody who wants to misuse it, and on odd folders and bad networks; skill_samples_test: every sample and table of the skills agents get
  node "$ROOT/console/tests/agent_kit_safety_test.cjs" "$ROOT" > "$LOGDIR/agent_kit_safety.log" 2>&1 || { show_log 40 "$LOGDIR/agent_kit_safety.log"; echo "::error::agent_kit_safety_test failed"; sub_rc=1; }
  grep -q '^agent_kit_safety_test: PASS$' "$LOGDIR/agent_kit_safety.log" || { show_log 20 "$LOGDIR/agent_kit_safety.log"; echo "::error::agent_kit_safety_test printed no PASS line"; sub_rc=1; }
  node "$ROOT/console/tests/skill_samples_test.cjs" "$ROOT" > "$LOGDIR/skill_samples.log" 2>&1 || { show_log 40 "$LOGDIR/skill_samples.log"; echo "::error::skill_samples_test failed"; sub_rc=1; }
  grep -q '^skill_samples_test: PASS$' "$LOGDIR/skill_samples.log" || { show_log 20 "$LOGDIR/skill_samples.log"; echo "::error::skill_samples_test printed no PASS line"; sub_rc=1; }
  # palette_test: the Palette panel's pure part (one colour changed by its six digits only, the palette a cart is given, the judging of colours); shader_notice_test: what the page says about the shader guard; node only
  node "$ROOT/console/tests/palette_test.cjs" "$ROOT" > "$LOGDIR/palette_test.log" 2>&1 || { show_log 40 "$LOGDIR/palette_test.log"; echo "::error::palette_test failed"; sub_rc=1; }
  grep -q '^palette_test: PASS$' "$LOGDIR/palette_test.log" || { show_log 20 "$LOGDIR/palette_test.log"; echo "::error::palette_test printed no PASS line"; sub_rc=1; }
  node "$ROOT/console/tests/shader_notice_test.cjs" "$ROOT" > "$LOGDIR/shader_notice_test.log" 2>&1 || { show_log 40 "$LOGDIR/shader_notice_test.log"; echo "::error::shader_notice_test failed"; sub_rc=1; }
  grep -q '^shader_notice_test: PASS$' "$LOGDIR/shader_notice_test.log" || { show_log 20 "$LOGDIR/shader_notice_test.log"; echo "::error::shader_notice_test printed no PASS line"; sub_rc=1; }
  # cart_share_test: the share link (the page's own inflate against zlib, every broken or hostile link), the project schema, the embed snippet, the import kinds; node only
  t_sh=$SECONDS
  node "$ROOT/console/tests/cart_share_test.cjs" "$ROOT" > "$LOGDIR/cart_share.log" 2>&1 || { show_log 40 "$LOGDIR/cart_share.log"; echo "::error::cart_share_test failed"; sub_rc=1; }
  grep -q '^cart_share_test: PASS$' "$LOGDIR/cart_share.log" || { show_log 20 "$LOGDIR/cart_share.log"; echo "::error::cart_share_test printed no PASS line"; sub_rc=1; }
  echo "== cart_share_test: $((SECONDS - t_sh)) s (time is information only)"
  # handheld_export_test: "Export for handheld" (the zip and its layout, a second export keeps the saves, a damaged program is refused, a hostile kit); node, bash, python3 and unzip
  t_he=$SECONDS
  node "$ROOT/console/tests/handheld_export_test.cjs" "$ROOT" > "$LOGDIR/handheld_export.log" 2>&1 || { show_log 40 "$LOGDIR/handheld_export.log"; echo "::error::handheld_export_test failed"; sub_rc=1; }
  grep -q '^handheld_export_test: PASS$' "$LOGDIR/handheld_export.log" || { show_log 20 "$LOGDIR/handheld_export.log"; echo "::error::handheld_export_test printed no PASS line"; sub_rc=1; }
  echo "== handheld_export_test: $((SECONDS - t_he)) s (time is information only)"
  # my_carts_test: the registry of the visitor's own carts (ids, a broken registry, write order, delete with trash and put back); node only
  node "$ROOT/console/tests/my_carts_test.cjs" "$ROOT" > "$LOGDIR/my_carts.log" 2>&1 || { show_log 40 "$LOGDIR/my_carts.log"; echo "::error::my_carts_test failed"; sub_rc=1; }
  grep -q '^my_carts_test: PASS$' "$LOGDIR/my_carts.log" || { show_log 20 "$LOGDIR/my_carts.log"; echo "::error::my_carts_test printed no PASS line"; sub_rc=1; }
  # blob_pacer_test: when the page may start a write of a big save (a gap between starts, one waiting write per slot, a forced take on leaving); node only
  node "$ROOT/console/tests/blob_pacer_test.cjs" "$ROOT" > "$LOGDIR/blob_pacer.log" 2>&1 || { show_log 40 "$LOGDIR/blob_pacer.log"; echo "::error::blob_pacer_test failed"; sub_rc=1; }
  grep -q '^blob_pacer_test: PASS$' "$LOGDIR/blob_pacer.log" || { show_log 20 "$LOGDIR/blob_pacer.log"; echo "::error::blob_pacer_test printed no PASS line"; sub_rc=1; }
  # blob_idb_test: the big-save layer against a lost IndexedDB connection and failed reads (never a lost save, never "damaged" for a read error); node only
  node "$ROOT/console/tests/blob_idb_test.cjs" "$ROOT" > "$LOGDIR/blob_idb.log" 2>&1 || { show_log 40 "$LOGDIR/blob_idb.log"; echo "::error::blob_idb_test failed"; sub_rc=1; }
  grep -q '^blob_idb_test: PASS$' "$LOGDIR/blob_idb.log" || { show_log 20 "$LOGDIR/blob_idb.log"; echo "::error::blob_idb_test printed no PASS line"; sub_rc=1; }
  # blob_leave_test: the save of the last moment kept in localStorage when the page is left (entry rules, limits, damaged entries, numbers); node only
  node "$ROOT/console/tests/blob_leave_test.cjs" "$ROOT" > "$LOGDIR/blob_leave.log" 2>&1 || { show_log 40 "$LOGDIR/blob_leave.log"; echo "::error::blob_leave_test failed"; sub_rc=1; }
  grep -q '^blob_leave_test: PASS$' "$LOGDIR/blob_leave.log" || { show_log 20 "$LOGDIR/blob_leave.log"; echo "::error::blob_leave_test printed no PASS line"; sub_rc=1; }
  # blob_leave_page_test: the page's layer for it (app.js cut out, a model of IndexedDB and of localStorage): the cases of the numbers, imports, late stores; node only
  node "$ROOT/console/tests/blob_leave_page_test.cjs" "$ROOT" > "$LOGDIR/blob_leave_page.log" 2>&1 || { show_log 40 "$LOGDIR/blob_leave_page.log"; echo "::error::blob_leave_page_test failed"; sub_rc=1; }
  grep -q '^blob_leave_page_test: PASS' "$LOGDIR/blob_leave_page.log" || { show_log 20 "$LOGDIR/blob_leave_page.log"; echo "::error::blob_leave_page_test printed no PASS line"; sub_rc=1; }
  # blob_menu_page_test: a game closed in its menu, after CONTINUE, a new game over an old save, two tabs, a page that ends at every moment (the real core; skipped with a module older than the rule)
  node "$ROOT/console/tests/blob_menu_page_test.cjs" "$ROOT" > "$LOGDIR/blob_menu_page.log" 2>&1 || { show_log 40 "$LOGDIR/blob_menu_page.log"; echo "::error::blob_menu_page_test failed"; sub_rc=1; }
  grep -Eq '^blob_menu_page_test: (PASS|skipped)' "$LOGDIR/blob_menu_page.log" || { show_log 20 "$LOGDIR/blob_menu_page.log"; echo "::error::blob_menu_page_test printed no PASS line"; sub_rc=1; }
  # store_hang_test: a save store that never answers, fails or answers late: the game starts after a limit, nothing goes over what was not read, the player is asked; node only
  node "$ROOT/console/tests/store_hang_test.cjs" "$ROOT" > "$LOGDIR/store_hang.log" 2>&1 || { show_log 40 "$LOGDIR/store_hang.log"; echo "::error::store_hang_test failed"; sub_rc=1; }
  grep -q '^store_hang_test: PASS' "$LOGDIR/store_hang.log" || { show_log 20 "$LOGDIR/store_hang.log"; echo "::error::store_hang_test printed no PASS line"; sub_rc=1; }
  # world_file_test: the worlds of a cart as a file (Saves > Export the worlds): what a stranger's file may hold, and in and out of the store whole or not at all; node only
  node "$ROOT/console/tests/world_file_test.cjs" "$ROOT" > "$LOGDIR/world_file.log" 2>&1 || { show_log 40 "$LOGDIR/world_file.log"; echo "::error::world_file_test failed"; sub_rc=1; }
  grep -q '^world_file_test: PASS$' "$LOGDIR/world_file.log" || { show_log 20 "$LOGDIR/world_file.log"; echo "::error::world_file_test printed no PASS line"; sub_rc=1; }
  # phone_shell_test: the phone shell's pure rules (app mode, bar or no bar, the shell's size); node only
  node "$ROOT/console/tests/phone_shell_test.cjs" "$ROOT" > "$LOGDIR/phone_shell.log" 2>&1 || { show_log 40 "$LOGDIR/phone_shell.log"; echo "::error::phone_shell_test failed"; sub_rc=1; }
  grep -q '^phone_shell_test: PASS' "$LOGDIR/phone_shell.log" || { show_log 20 "$LOGDIR/phone_shell.log"; echo "::error::phone_shell_test printed no PASS line"; sub_rc=1; }
  # plus_shell_test: the Plus shell's pure rules (the sideways layout, the upright wings, the pad caps) and its controller with a mock DOM, the release on rotation; node only
  node "$ROOT/console/tests/plus_shell_test.cjs" "$ROOT" > "$LOGDIR/plus_shell.log" 2>&1 || { show_log 40 "$LOGDIR/plus_shell.log"; echo "::error::plus_shell_test failed"; sub_rc=1; }
  grep -q '^plus_shell_test: PASS' "$LOGDIR/plus_shell.log" || { show_log 20 "$LOGDIR/plus_shell.log"; echo "::error::plus_shell_test printed no PASS line"; sub_rc=1; }
  # pad_input_test: virtual controller pointer capture, mobile touch reconciliation and stuck-switch guards; node only
  node "$ROOT/console/tests/pad_input_test.cjs" "$ROOT" > "$LOGDIR/pad_input.log" 2>&1 || { show_log 40 "$LOGDIR/pad_input.log"; echo "::error::pad_input_test failed"; sub_rc=1; }
  grep -q '^pad_input_test: PASS' "$LOGDIR/pad_input.log" || { show_log 20 "$LOGDIR/pad_input.log"; echo "::error::pad_input_test printed no PASS line"; sub_rc=1; }
  # stick_input_test: the deadzone vectors, the fake gamepad, the key sticks and mouse look, _ec_tick_ex in the frame loop; node only
  node "$ROOT/console/tests/stick_input_test.cjs" "$ROOT" > "$LOGDIR/stick_input.log" 2>&1 || { show_log 40 "$LOGDIR/stick_input.log"; echo "::error::stick_input_test failed"; sub_rc=1; }
  grep -q '^stick_input_test: PASS' "$LOGDIR/stick_input.log" || { show_log 20 "$LOGDIR/stick_input.log"; echo "::error::stick_input_test printed no PASS line"; sub_rc=1; }
  # web_pad_caps_test: what pad_caps() says on the web (pads, keyboard, mouse, touch); node only
  node "$ROOT/console/tests/web_pad_caps_test.cjs" "$ROOT" > "$LOGDIR/web_pad_caps.log" 2>&1 || { show_log 40 "$LOGDIR/web_pad_caps.log"; echo "::error::web_pad_caps_test failed"; sub_rc=1; }
  grep -q '^PASS web_pad_caps_test' "$LOGDIR/web_pad_caps.log" || { show_log 20 "$LOGDIR/web_pad_caps.log"; echo "::error::web_pad_caps_test printed no PASS line"; sub_rc=1; }
  # embed_test: the embed query, the cart looked up by name, the layout chosen for a frame; node only
  node "$ROOT/console/tests/embed_test.cjs" "$ROOT" > "$LOGDIR/embed.log" 2>&1 || { show_log 40 "$LOGDIR/embed.log"; echo "::error::embed_test failed"; sub_rc=1; }
  grep -q '^embed_test: PASS' "$LOGDIR/embed.log" || { show_log 20 "$LOGDIR/embed.log"; echo "::error::embed_test printed no PASS line"; sub_rc=1; }
  # shell_spec_test: the border spec's generated files, console.css against the spec, the JS layout and hit oracle; node only
  node "$ROOT/console/tests/shell_spec_test.cjs" "$ROOT" > "$LOGDIR/shell_spec.log" 2>&1 || { show_log 40 "$LOGDIR/shell_spec.log"; echo "::error::shell_spec_test failed"; sub_rc=1; }
  grep -q '^shell_spec_test: PASS' "$LOGDIR/shell_spec.log" || { show_log 20 "$LOGDIR/shell_spec.log"; echo "::error::shell_spec_test printed no PASS line"; sub_rc=1; }
  # pwa_site_test: the staged site's Progressive Web App parts (manifest, icons, head tags, sw.js with its precache list and routing, _headers) and
  # the absence of all of it from the page in web/console/; node and bash only. tools/page_check/pwa_check.mjs runs the worker in a browser (see its header)
  node "$ROOT/console/tests/pwa_site_test.cjs" "$ROOT" > "$LOGDIR/pwa_site.log" 2>&1 || { show_log 40 "$LOGDIR/pwa_site.log"; echo "::error::pwa_site_test failed"; sub_rc=1; }
  grep -q '^pwa_site_test: PASS' "$LOGDIR/pwa_site.log" || { show_log 20 "$LOGDIR/pwa_site.log"; echo "::error::pwa_site_test printed no PASS line"; sub_rc=1; }
  # pwa_install_test: the rules of the offer to install the app (which browser can do what, installed already, how long "not now" lasts)
  node "$ROOT/console/tests/pwa_install_test.cjs" "$ROOT" > "$LOGDIR/pwa_install.log" 2>&1 || { show_log 40 "$LOGDIR/pwa_install.log"; echo "::error::pwa_install_test failed"; sub_rc=1; }
  grep -q '^pwa_install_test: PASS' "$LOGDIR/pwa_install.log" || { show_log 20 "$LOGDIR/pwa_install.log"; echo "::error::pwa_install_test printed no PASS line"; sub_rc=1; }
  # cart_market_test: Market API, Ed25519 signing, static index, Pages Function adapter, server.cjs security, and WASM EP.CartMarket integration
  node "$ROOT/console/tests/cart_market_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cart_market.log" 2>&1 || { show_log 40 "$LOGDIR/cart_market.log"; echo "::error::cart_market_test failed"; sub_rc=1; }
  grep -q '^cart_market_test: PASS$' "$LOGDIR/cart_market.log" || { show_log 20 "$LOGDIR/cart_market.log"; echo "::error::cart_market_test printed no PASS line"; sub_rc=1; }
  # market_words_test: the second signature of a release (over its words) on the web client, from the committed module (skipped with a line while the module predates the call)
  node "$ROOT/console/tests/market_words_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/market_words.log" 2>&1 || { show_log 40 "$LOGDIR/market_words.log"; echo "::error::market_words_test failed"; sub_rc=1; }
  grep -q '^market_words_test: PASS' "$LOGDIR/market_words.log" || { show_log 20 "$LOGDIR/market_words.log"; echo "::error::market_words_test printed no PASS line"; sub_rc=1; }
  # music_find_test: every tune text of a game's source is found, wherever it stands, and changed in place; node only
  node "$ROOT/console/tests/music_find_test.cjs" "$ROOT" > "$LOGDIR/music_find.log" 2>&1 || { show_log 40 "$LOGDIR/music_find.log"; echo "::error::music_find_test failed"; sub_rc=1; }
  grep -q '^music_find_test: .* 0 failed' "$LOGDIR/music_find.log" || { show_log 20 "$LOGDIR/music_find.log"; echo "::error::music_find_test printed no result"; sub_rc=1; }
  # music_rewrite_test: a tune is changed in the text it stands in and nothing else is touched; every word of the engine's reader is read and kept; node only
  node "$ROOT/console/tests/music_rewrite_test.cjs" "$ROOT" > "$LOGDIR/music_rewrite.log" 2>&1 || { show_log 40 "$LOGDIR/music_rewrite.log"; echo "::error::music_rewrite_test failed"; sub_rc=1; }
  grep -q '^music_rewrite_test: PASS' "$LOGDIR/music_rewrite.log" || { show_log 20 "$LOGDIR/music_rewrite.log"; echo "::error::music_rewrite_test printed no PASS line"; sub_rc=1; }
  # page_sign_test: the sign of a game that is coming: the console's letters, a bar that only goes up, what a link asks for at once
  node "$ROOT/console/tests/page_sign_test.cjs" "$ROOT" > "$LOGDIR/page_sign.log" 2>&1 || { show_log 40 "$LOGDIR/page_sign.log"; echo "::error::page_sign_test failed"; sub_rc=1; }
  grep -q '^page_sign_test: PASS' "$LOGDIR/page_sign.log" || { show_log 20 "$LOGDIR/page_sign.log"; echo "::error::page_sign_test printed no PASS line"; sub_rc=1; }
  # my_published_test: the games one has in the Market, on another browser: which is newer, nothing overwritten in silence; links_out_test: no link leaves the installed app without a way back
  # keys_card_test: the card behind the ?: what a game reads, where the card may lie, the same keys everywhere
  for t in my_published_test links_out_test keys_card_test; do
    node "$ROOT/console/tests/$t.cjs" "$ROOT" > "$LOGDIR/$t.log" 2>&1 || { show_log 40 "$LOGDIR/$t.log"; echo "::error::$t failed"; sub_rc=1; }
    grep -q "^$t: PASS" "$LOGDIR/$t.log" || { show_log 20 "$LOGDIR/$t.log"; echo "::error::$t printed no PASS line"; sub_rc=1; }
  done
  # page_words_test: the page says "game" to a person, "cart" only where the file format is meant
  node "$ROOT/console/tests/page_words_test.cjs" "$ROOT" > "$LOGDIR/page_words.log" 2>&1 || { show_log 40 "$LOGDIR/page_words.log"; echo "::error::page_words_test failed"; sub_rc=1; }
  grep -q '^page_words_test: PASS' "$LOGDIR/page_words.log" || { show_log 20 "$LOGDIR/page_words.log"; echo "::error::page_words_test printed no PASS line"; sub_rc=1; }
  # music_ear_test: what the Music tab plays is what a game plays: the first tune of every shipped game in two consoles of its own, every sound compared
  node "$ROOT/console/tests/music_ear_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/music_ear.log" 2>&1 || { show_log 40 "$LOGDIR/music_ear.log"; echo "::error::music_ear_test failed"; sub_rc=1; }
  grep -q '^music_ear_test: PASS' "$LOGDIR/music_ear.log" || { show_log 20 "$LOGDIR/music_ear.log"; echo "::error::music_ear_test printed no PASS line"; sub_rc=1; }
  # publish_words_test: every answer of the Market to a game that is sent has a sentence of its own on the publish page; node only
  node "$ROOT/console/tests/publish_words_test.cjs" "$ROOT" > "$LOGDIR/publish_words.log" 2>&1 || { show_log 40 "$LOGDIR/publish_words.log"; echo "::error::publish_words_test failed"; sub_rc=1; }
  grep -q '^publish_words_test: PASS' "$LOGDIR/publish_words.log" || { show_log 20 "$LOGDIR/publish_words.log"; echo "::error::publish_words_test printed no PASS line"; sub_rc=1; }
  # market_auth_admin_test: SSO OAuth/PKCE, CSRF, session tamper, ownership, bans, Admin API & stats parity (Node + Pages Functions), and Web AuthPublishUi helpers
  node "$ROOT/console/tests/market_auth_admin_test.cjs" "$ROOT" > "$LOGDIR/market_auth_admin.log" 2>&1 || { show_log 40 "$LOGDIR/market_auth_admin.log"; echo "::error::market_auth_admin_test failed"; sub_rc=1; }
  grep -q '^market_auth_admin_test: PASS$' "$LOGDIR/market_auth_admin.log" || { show_log 20 "$LOGDIR/market_auth_admin.log"; echo "::error::market_auth_admin_test printed no PASS line"; sub_rc=1; }
  # market_community_test: deep links (?market_cart= / ?cart=), ?author= filter, cart stars (auth, CSRF, idempotency, rate limit) on Node + Pages Functions with one shared scenario, and Remix / Fork
  node "$ROOT/console/tests/market_community_test.cjs" "$ROOT" > "$LOGDIR/market_community.log" 2>&1 || { show_log 40 "$LOGDIR/market_community.log"; echo "::error::market_community_test failed"; sub_rc=1; }
  grep -q '^market_community_test: PASS$' "$LOGDIR/market_community.log" || { show_log 20 "$LOGDIR/market_community.log"; echo "::error::market_community_test printed no PASS line"; sub_rc=1; }
  # market_ai_review_test: Approval Queue, sanitizer, prompt-injection defense matrix, fail-closed policy, and Node + Pages Functions parity
  node "$ROOT/console/tests/market_ai_review_test.cjs" "$ROOT" > "$LOGDIR/market_ai_review.log" 2>&1 || { show_log 40 "$LOGDIR/market_ai_review.log"; echo "::error::market_ai_review_test failed"; sub_rc=1; }
  grep -q '^market_ai_review_test: PASS$' "$LOGDIR/market_ai_review.log" || { show_log 20 "$LOGDIR/market_ai_review.log"; echo "::error::market_ai_review_test printed no PASS line"; sub_rc=1; }
  # leaderboard_test: Global Leaderboards (character-limited player IDs, server.cjs + Pages Function parity, EP.CartMarket bridge)
  node "$ROOT/console/tests/leaderboard_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/leaderboard.log" 2>&1 || { show_log 40 "$LOGDIR/leaderboard.log"; echo "::error::leaderboard_test failed"; sub_rc=1; }
  grep -q '^leaderboard_test: PASS$' "$LOGDIR/leaderboard.log" || { show_log 20 "$LOGDIR/leaderboard.log"; echo "::error::leaderboard_test printed no PASS line"; sub_rc=1; }
  # market_audit_test: the pinned signing key against the shipped carts, publishing needs a session or an official signature, GET requests write nothing, scoreboard direction and admin delete, ?market= links and the OFFICIAL badge, git ignore and the CI triggers
  node "$ROOT/console/tests/market_audit_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/market_audit.log" 2>&1 || { show_log 40 "$LOGDIR/market_audit.log"; echo "::error::market_audit_test failed"; sub_rc=1; }
  grep -q '^market_audit_test: PASS$' "$LOGDIR/market_audit.log" || { show_log 20 "$LOGDIR/market_audit.log"; echo "::error::market_audit_test printed no PASS line"; sub_rc=1; }
  # market_robust_test: both Market servers, no network: a cart under review stays hidden, moderator decisions survive publishing again, what the reviewer is shown, public answers, admin rights and the dev sign-in, bounded lists and reviews, the state records and records of an earlier version, the rules that exist twice
  node "$ROOT/console/tests/market_robust_test.cjs" "$ROOT" > "$LOGDIR/market_robust.log" 2>&1 || { show_log 40 "$LOGDIR/market_robust.log"; echo "::error::market_robust_test failed"; sub_rc=1; }
  grep -q '^market_robust_test: PASS$' "$LOGDIR/market_robust.log" || { show_log 20 "$LOGDIR/market_robust.log"; echo "::error::market_robust_test printed no PASS line"; sub_rc=1; }
  # market_boards_test: the scoreboards on a model of the store (late and old answers, limits of a day, writes that fail), and the table of boards against the games' sources
  node "$ROOT/console/tests/market_boards_test.cjs" "$ROOT" > "$LOGDIR/market_boards.log" 2>&1 || { show_log 40 "$LOGDIR/market_boards.log"; echo "::error::market_boards_test failed"; sub_rc=1; }
  grep -q '^market_boards_test: PASS$' "$LOGDIR/market_boards.log" || { show_log 20 "$LOGDIR/market_boards.log"; echo "::error::market_boards_test printed no PASS line"; sub_rc=1; }
  # market_board_words_test: the lines // @board with which a game names its scoreboards, and the life of such a game on both Market servers
  node "$ROOT/console/tests/market_board_words_test.cjs" "$ROOT" > "$LOGDIR/market_board_words.log" 2>&1 || { show_log 40 "$LOGDIR/market_board_words.log"; echo "::error::market_board_words_test failed"; sub_rc=1; }
  grep -q '^market_board_words_test: PASS$' "$LOGDIR/market_board_words.log" || { show_log 20 "$LOGDIR/market_board_words.log"; echo "::error::market_board_words_test printed no PASS line"; sub_rc=1; }
  # market_store_test: accounts, carts and counters on the same model of the store: what a request writes, two writers at once, an administrator's decisions
  node "$ROOT/console/tests/market_store_test.cjs" "$ROOT" > "$LOGDIR/market_store.log" 2>&1 || { show_log 40 "$LOGDIR/market_store.log"; echo "::error::market_store_test failed"; sub_rc=1; }
  grep -q '^market_store_test: PASS$' "$LOGDIR/market_store.log" || { show_log 20 "$LOGDIR/market_store.log"; echo "::error::market_store_test printed no PASS line"; sub_rc=1; }
  # last_ember_storm_test: LAST EMBER's late game played by bots (identical below 20,000 points, every pattern clearable, the solver to 100,000, a habit-bot that coasts on the old cart dies early); about 50 seconds, from the committed module
  t_ls=$SECONDS
  node "$ROOT/console/tests/last_ember_storm_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/last_ember_storm.log" 2>&1 || { show_log 40 "$LOGDIR/last_ember_storm.log"; echo "::error::last_ember_storm_test failed"; sub_rc=1; }
  grep -q '^last_ember_storm_test: PASS$' "$LOGDIR/last_ember_storm.log" || { show_log 20 "$LOGDIR/last_ember_storm.log"; echo "::error::last_ember_storm_test printed no PASS line"; sub_rc=1; }
  echo "== last_ember_storm_test: $((SECONDS - t_ls)) s (time is information only)"
  # mosskeep_test: MOSSKEEP chambers played through the console ABI with real inputs (the Flooded Cloister cleared from a fresh entry, RETRY CHAMBER restores the chamber, the Ember Aqueduct vault is reachable); about 10 seconds, from the committed module
  t0=$SECONDS
  node "$ROOT/console/tests/mosskeep_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/mosskeep.log" 2>&1 || { show_log 40 "$LOGDIR/mosskeep.log"; echo "::error::mosskeep_test failed"; sub_rc=1; }
  grep -q '^mosskeep_test: PASS$' "$LOGDIR/mosskeep.log" || { show_log 20 "$LOGDIR/mosskeep.log"; echo "::error::mosskeep_test printed no PASS line"; sub_rc=1; }
  echo "mosskeep_test: $((SECONDS - t0)) s"
  # steamworks_test: STEAMWORKS (19 chambers): the cart equals the reference step by step, every solution wins and every obvious try loses, the dull players (open everything, dig everything, wait, random) lose, the solution with human hands wins, and the console ABI with real button masks (level select, hints, undo, restart, saves, old-save migration); about a minute from the committed module (--full adds more random players and the spot sweep and is run by hand)
  t0=$SECONDS
  node "$ROOT/console/tests/steamworks_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/steamworks.log" 2>&1 || { show_log 40 "$LOGDIR/steamworks.log"; echo "::error::steamworks_test failed"; sub_rc=1; }
  grep -q '^steamworks_test: PASS$' "$LOGDIR/steamworks.log" || { show_log 20 "$LOGDIR/steamworks.log"; echo "::error::steamworks_test printed no PASS line"; sub_rc=1; }
  echo "steamworks_test: $((SECONDS - t0)) s"
  # glacier_slide_test: Glacier Slide's LV/PAR read from the committed cart, BFS-proved solvable at par, every stage replayed at par and fuzzed against the model through the console ABI; about 20 seconds, from the committed module
  t0=$SECONDS
  node "$ROOT/console/tests/glacier_slide_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/glacier_slide.log" 2>&1 || { show_log 40 "$LOGDIR/glacier_slide.log"; echo "::error::glacier_slide_test failed"; sub_rc=1; }
  grep -q '^glacier_slide_test: PASS$' "$LOGDIR/glacier_slide.log" || { show_log 20 "$LOGDIR/glacier_slide.log"; echo "::error::glacier_slide_test printed no PASS line"; sub_rc=1; }
  echo "glacier_slide_test: $((SECONDS - t0)) s"
  # docs_ui_test: the Docs panel's pure parts (reference model, terms, search, guide navigation) and the lexer's token form; node only
  node "$ROOT/console/tests/docs_ui_test.cjs" "$ROOT" > "$LOGDIR/docs_ui.log" 2>&1 || { show_log 40 "$LOGDIR/docs_ui.log"; echo "::error::docs_ui_test failed"; sub_rc=1; }
  grep -q '^docs_ui_test: PASS$' "$LOGDIR/docs_ui.log" || { show_log 20 "$LOGDIR/docs_ui.log"; echo "::error::docs_ui_test printed no PASS line"; sub_rc=1; }
  # docs_examples_test: every guide example the Docs offers Insert on, compiled in a fixture cart; the examples no cart can compile are kept out
  node "$ROOT/console/tests/docs_examples_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/docs_examples.log" 2>&1 || { show_log 40 "$LOGDIR/docs_examples.log"; echo "::error::docs_examples_test failed"; sub_rc=1; }
  grep -q '^docs_examples_test: PASS$' "$LOGDIR/docs_examples.log" || { show_log 20 "$LOGDIR/docs_examples.log"; echo "::error::docs_examples_test printed no PASS line"; sub_rc=1; }
  return "$sub_rc"
}

wave2_warmlings() {
  local sub_rc=0 t_wl=$SECONDS m
  # warmlings_test --hashes: the WARMLINGS cart played by a bot on both modules, the frame hashes compared; the whole test
  # runs as ctest console_warmlings on the wasm build (the bot plays 29 houses: 6 to 10 minutes on wasm EH and over an hour on wasm2js under node 20, measured on a loaded machine);
  # plan_CART3_WARMLINGS 6.2
  for m in ember_console ember_console_js; do
    node "$ROOT/console/tests/warmlings_test.cjs" "$ROOT/web/console/$m.js" "$ROOT" --hashes > "$LOGDIR/warmlings_$m.log" 2>&1 || { show_log 40 "$LOGDIR/warmlings_$m.log"; echo "::error::warmlings_test --hashes failed on $m.js"; sub_rc=1; }
    grep -q '^warmlings_test: PASS$' "$LOGDIR/warmlings_$m.log" || { show_log 20 "$LOGDIR/warmlings_$m.log"; echo "::error::warmlings_test printed no PASS line on $m.js"; sub_rc=1; }
  done
  [ "$(grep '^ok frame hashes' "$LOGDIR/warmlings_ember_console.log")" = "$(grep '^ok frame hashes' "$LOGDIR/warmlings_ember_console_js.log")" ] || { echo "::error::warmlings_test: the frame hashes of the two modules differ"; sub_rc=1; }
  echo "== warmlings_test: $((SECONDS - t_wl)) s (time is information only)"
  return "$sub_rc"
}

wave2_lantern_wall() {
  local sub_rc=0 t_lw=$SECONDS
  # lantern_wall_test: the lint (forbidden words, pronouns, the TIDE colour), a scripted run from NEW GAME through all eight nights to the ending
  # and the scoreboard with real presses for the menus and the cart's own build code for the nights, the save across a restart, and a long
  # random-input run on the real limits (no trap, every tick inside the per-tick budget); about 2 minutes on the committed wasm module
  node "$ROOT/console/tests/lantern_wall_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/lantern_wall.log" 2>&1 || { show_log 40 "$LOGDIR/lantern_wall.log"; echo "::error::lantern_wall_test failed"; sub_rc=1; }
  grep -q '^lantern_wall_test: PASS' "$LOGDIR/lantern_wall.log" || { show_log 20 "$LOGDIR/lantern_wall.log"; echo "::error::lantern_wall_test printed no PASS line"; sub_rc=1; }
  echo "== lantern_wall_test: $((SECONDS - t_lw)) s (time is information only)"
  return "$sub_rc"
}

wave2_updraft() {
  local sub_rc=0 t_ud=$SECONDS
  # updraft_test: UPDRAFT's generator fairness over 64 seeds (a reachable successor from every landing position at all 97 sideways
  # speeds, hazards off every route corridor, boost recovery, with planted violations that must be reported), the physics against an
  # independent model, planner bots climbing four seeds with button masks only (300 m and 950 m), pause, game over, the best-height save,
  # a hot swap and an un-instrumented budget replay; about 40 s on the committed wasm module
  node "$ROOT/console/tests/updraft_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/updraft.log" 2>&1 || { show_log 40 "$LOGDIR/updraft.log"; echo "::error::updraft_test failed"; sub_rc=1; }
  grep -q '^updraft_test: PASS' "$LOGDIR/updraft.log" || { show_log 20 "$LOGDIR/updraft.log"; echo "::error::updraft_test printed no PASS line"; sub_rc=1; }
  echo "== updraft_test: $((SECONDS - t_ud)) s (time is information only)"

  # ridge_run_balance_test: Ridge Run's wind-up gyro (no backflip from a small hop at any level, a real jump still flips), MAGWHEELS, the tripling prices, the hard stages' bare start and growing multiplier, old saves, and negative controls; about 10 seconds
  t_rb=$SECONDS
  node "$ROOT/console/tests/ridge_run_balance_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/ridge_run_balance.log" 2>&1 || { show_log 40 "$LOGDIR/ridge_run_balance.log"; echo "::error::ridge_run_balance_test failed"; sub_rc=1; }
  grep -q '^ridge_run_balance_test: PASS' "$LOGDIR/ridge_run_balance.log" || { show_log 20 "$LOGDIR/ridge_run_balance.log"; echo "::error::ridge_run_balance_test printed no PASS line"; sub_rc=1; }
  echo "== ridge_run_balance_test: $((SECONDS - t_rb)) s (time is information only)"
  return "$sub_rc"
}

wave2_pinball() {
  local sub_rc=0 t_pb=$SECONDS
  # pinball_test: EMBER PINBALL's table model (drag, friction, varied kicks, a leaning table): the cart translated to JavaScript proven
  # exact against both modules, then laps, idle drains, energy, dead spots, shots, launch spread and ball search, each with a
  # control that puts the old fault back and must fail; about 100 s (the exact-match part runs the wasm2js fallback)
  node "$ROOT/console/tests/pinball_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" "$ROOT/web/console/ember_console_js.js" > "$LOGDIR/pinball.log" 2>&1 || { show_log 40 "$LOGDIR/pinball.log"; echo "::error::pinball_test failed"; sub_rc=1; }
  grep -q '^pinball_test: PASS' "$LOGDIR/pinball.log" || { show_log 20 "$LOGDIR/pinball.log"; echo "::error::pinball_test printed no PASS line"; sub_rc=1; }
  echo "== pinball_test: $((SECONDS - t_pb)) s (time is information only)"
  return "$sub_rc"
}

wave3_glasskey_hall() {
  local sub_rc=0 t_gk=$SECONDS
  # glasskey_hall_test: GLASSKEY HALL's charts linted against its tunes (plan 3.6 R1..R10), the notes landing exactly on the music as
  # heard (the lead onsets in the audio record stream at step * tps, with and without a pause), a scripted run from NEW GAME through
  # four songs to the ending, the controls (silence, glass, mashing, one hand), 108,000 random-input ticks, the save across a restart,
  # and the budget replay on the plain cart at the real limits; about 70 s on the committed wasm module
  node "$ROOT/console/tests/glasskey_hall_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/glasskey_hall.log" 2>&1 || { show_log 40 "$LOGDIR/glasskey_hall.log"; echo "::error::glasskey_hall_test failed"; sub_rc=1; }
  grep -q '^glasskey_hall_test: PASS' "$LOGDIR/glasskey_hall.log" || { show_log 20 "$LOGDIR/glasskey_hall.log"; echo "::error::glasskey_hall_test printed no PASS line"; sub_rc=1; }
  echo "== glasskey_hall_test: $((SECONDS - t_gk)) s (time is information only)"
  return "$sub_rc"
}

wave2_spire_flight() {
  local sub_rc=0 t_sf=$SECONDS
  # spire_flight_test: SPIRE FLIGHT end to end (a planner flies NEW GAME to the ending through all three stages and bosses with button masks
  # only), a long random-input run with no trap, the save across a restart, the stick, and an un-instrumented budget replay at the real limits
  node "$ROOT/console/tests/spire_flight_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/spire_flight.log" 2>&1 || { show_log 40 "$LOGDIR/spire_flight.log"; echo "::error::spire_flight_test failed"; sub_rc=1; }
  grep -q '^spire_flight_test: PASS' "$LOGDIR/spire_flight.log" || { show_log 20 "$LOGDIR/spire_flight.log"; echo "::error::spire_flight_test printed no PASS line"; sub_rc=1; }
  echo "== spire_flight_test: $((SECONDS - t_sf)) s (time is information only)"
  return "$sub_rc"
}

wave2_ember_brawl() {
  local sub_rc=0 t_eb=$SECONDS
  # ember_brawl_test: EMBER BRAWL: the cart's step and the rival's head equal the model's at every tick, a bot that guards and strikes back wins the ladder, one
  # button or one move never passes the third fight (with a control that must fail), every sign shows on the first tick, practice, leave and go on, random buttons
  node "$ROOT/console/tests/ember_brawl_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/ember_brawl.log" 2>&1 || { show_log 40 "$LOGDIR/ember_brawl.log"; echo "::error::ember_brawl_test failed"; sub_rc=1; }
  grep -q '^ember_brawl_test: PASS' "$LOGDIR/ember_brawl.log" || { show_log 20 "$LOGDIR/ember_brawl.log"; echo "::error::ember_brawl_test printed no PASS line"; sub_rc=1; }
  echo "== ember_brawl_test: $((SECONDS - t_eb)) s (time is information only)"
  return "$sub_rc"
}

wave2_wildfire_karts() {
  local sub_rc=0 t_wk=$SECONDS
  # wildfire_karts_test: WILDFIRE KARTS: a bot drives a whole cup by buttons, drifting beats braking by 15 s (with a control that must fail), the cart's step
  # equals the race model's, every fireball gave its warning, leave and go on, random buttons with no trap
  node "$ROOT/console/tests/wildfire_karts_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/wildfire_karts.log" 2>&1 || { show_log 40 "$LOGDIR/wildfire_karts.log"; echo "::error::wildfire_karts_test failed"; sub_rc=1; }
  grep -q '^wildfire_karts_test: PASS' "$LOGDIR/wildfire_karts.log" || { show_log 20 "$LOGDIR/wildfire_karts.log"; echo "::error::wildfire_karts_test printed no PASS line"; sub_rc=1; }
  echo "== wildfire_karts_test: $((SECONDS - t_wk)) s (time is information only)"
  return "$sub_rc"
}

wave2_wildfire_karts_view() {
  local sub_rc=0 t_wv=$SECONDS
  # wildfire_karts_view_test: the camera drives toward one thing of every kind and measures it on the screen: size, foot, place and presence follow one
  # perspective at every tick (four controls, each an old rule put back, must fail)
  node "$ROOT/console/tests/wildfire_karts_view_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/wildfire_karts_view.log" 2>&1 || { show_log 40 "$LOGDIR/wildfire_karts_view.log"; echo "::error::wildfire_karts_view_test failed"; sub_rc=1; }
  grep -q '^wildfire_karts_view_test: PASS' "$LOGDIR/wildfire_karts_view.log" || { show_log 20 "$LOGDIR/wildfire_karts_view.log"; echo "::error::wildfire_karts_view_test printed no PASS line"; sub_rc=1; }
  echo "== wildfire_karts_view_test: $((SECONDS - t_wv)) s (time is information only)"
  return "$sub_rc"
}

wave2_showcase_carts() {
  local sub_rc=0 t_sc=$SECONDS id
  # the five showcase carts (wyrm_grid, lantern_cross, kiln_stack, drift_rock, prism_break): each test plays its game as a player does
  # (start, play, lose, retry, pause and the music, the saved bests across a restart, damaged saves, buttons-only and sticks-only controls,
  # a long random-input run on the real limits); about a minute for all five
  for id in wyrm_grid lantern_cross kiln_stack drift_rock prism_break; do
    node "$ROOT/console/tests/${id}_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/showcase_$id.log" 2>&1 || { show_log 40 "$LOGDIR/showcase_$id.log"; echo "::error::${id}_test failed"; sub_rc=1; }
    grep -q "^${id}_test: PASS" "$LOGDIR/showcase_$id.log" || { show_log 20 "$LOGDIR/showcase_$id.log"; echo "::error::${id}_test printed no PASS line"; sub_rc=1; }
  done
  # LANTERN CROSS played by a person's hands (a sloppy stick, a rolling thumb, a finger on glass, 100 to 250 ms of reaction), the road and the river
  # told apart, landing on every platform; and the same stick in other games of steps and in the launcher
  for id in lantern_cross_river stick_steps; do
    node "$ROOT/console/tests/${id}_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/showcase_$id.log" 2>&1 || { show_log 40 "$LOGDIR/showcase_$id.log"; echo "::error::${id}_test failed"; sub_rc=1; }
    grep -q "^${id}_test: PASS" "$LOGDIR/showcase_$id.log" || { show_log 20 "$LOGDIR/showcase_$id.log"; echo "::error::${id}_test printed no PASS line"; sub_rc=1; }
  done
  echo "== showcase cart tests: $((SECONDS - t_sc)) s (time is information only)"
  return "$sub_rc"
}

wave3_first_minute() {
  local sub_rc=0 t_fm=$SECONDS
  # first_minute_test: every game as somebody sees it who has never played it: within ten seconds a line names the button that begins, no word leaves the
  # screen or lies on another, a lost run says why and is two presses away from the next; and the repaired first minutes, played by readers of the signs
  # (every rule and every repair has a control)
  node "$ROOT/console/tests/first_minute_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/first_minute.log" 2>&1 || { show_log 60 "$LOGDIR/first_minute.log"; echo "::error::first_minute_test failed"; sub_rc=1; }
  grep -q '^first_minute_test: PASS' "$LOGDIR/first_minute.log" || { show_log 20 "$LOGDIR/first_minute.log"; echo "::error::first_minute_test printed no PASS line"; sub_rc=1; }
  echo "== first_minute_test: $((SECONDS - t_fm)) s (time is information only)"
  return "$sub_rc"
}

wave3_romis_castle() {
  local sub_rc=0 t_rc=$SECONDS
  # romis_castle_test: the shared core of ROMI'S CASTLE (bundle and files, the construct, pronoun and forbidden-word lints, the save
  # layout and its checksum, the input layer, the title, menus and wing select by button masks, the SELECT scoreboard path from a cold
  # boot, the legal mash family, seed invariance and the budget replay); the wing tests run in their own CI job (console-romis-castle).
  # ROMI_GATE=1 leaves out the three long controls of the Castle section (about 90 s: the walker margin and the two G0 landing matrices); the console-romis-castle
  # CI job runs the whole file. A third wave, so it adds to no earlier wave's CPU contention (plan_ROMIS_CASTLE 8.9)
  ROMI_GATE=1 node "$ROOT/console/tests/romis_castle_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/romis_castle.log" 2>&1 || { show_log 40 "$LOGDIR/romis_castle.log"; echo "::error::romis_castle_test failed"; sub_rc=1; }
  grep -q '^romis_castle_test: PASS' "$LOGDIR/romis_castle.log" || { show_log 20 "$LOGDIR/romis_castle.log"; echo "::error::romis_castle_test printed no PASS line"; sub_rc=1; }
  echo "== romis_castle_test: $((SECONDS - t_rc)) s (time is information only)"
  return "$sub_rc"
}

wave4_romis_sweeps() {
  local sub_rc=0 t_rs=$SECONDS pids=() names=() k m p seed
  # The Castle's older safety sweeps over all 22 rooms (rooms, exits and foes come from the cart source; the tests fail on a room they do not cover):
  #   romis_castle_stone_test (parts a-d: the arrival sweep, the edge sweep and random play from every foothold: no tick inside stone) and
  #   romis_castle_edges_test (every edge in both directions crossed the way a player does, on the real cart: no death, at most one heart, safe point clear, no bounce loop;
  #   still mode: no foe hits a Romi who stands still after an arrival or at a lantern).
  # Default (the gate, about 4 minutes on 4 cores): the door and keys tests, stone in its four parts, edges still in 4 shards, and ONE shard of 4 of each of plain, glide and foes, the shard picked by the seed
  # ROMI_SWEEP_SEED (default: the day of the year), so a run covers a quarter and a week covers all of them. ROMI_SWEEP=full (local) runs every shard of every mode, late (Dash and Hover patterns) included.
  seed=${ROMI_SWEEP_SEED:-$(( 10#$(date +%j) ))}
  seed=$(( seed % 4 ))
  for p in a b c d; do
    ROMI_HUB_PART=$p node "$ROOT/console/tests/romis_castle_stone_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/romis_stone_$p.log" 2>&1 &
    pids+=($!); names+=("romis_castle_stone_test part $p:$LOGDIR/romis_stone_$p.log:^romis_castle_stone_test: PASS")
  done
  for k in 0 1 2 3; do
    ROMI_SHARD=$k/4 ROMI_HUB_PART=still node "$ROOT/console/tests/romis_castle_edges_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/romis_edges_still_$k.log" 2>&1 &
    pids+=($!); names+=("romis_castle_edges_test still $k/4:$LOGDIR/romis_edges_still_$k.log:^romis_castle_edges_test: PASS")
  done
  for m in door keys music; do      # the Banner Hall walk (pots, 1 and 5 hearts), the key, door and goal tests (about 2 and 3 minutes) and the music (20 s)
    node "$ROOT/console/tests/romis_castle_${m}_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/romis_$m.log" 2>&1 &
    pids+=($!); names+=("romis_castle_${m}_test:$LOGDIR/romis_$m.log:^romis_castle_${m}_test: PASS")
  done
  for m in plain glide foes late; do
    for k in 0 1 2 3; do
      if [ "${ROMI_SWEEP:-}" != "full" ] && { [ "$m" = late ] || [ "$k" != "$seed" ]; }; then continue; fi
      ROMI_SHARD=$k/4 ROMI_HUB_PART=$m node "$ROOT/console/tests/romis_castle_edges_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/romis_edges_${m}_$k.log" 2>&1 &
      pids+=($!); names+=("romis_castle_edges_test $m $k/4:$LOGDIR/romis_edges_${m}_$k.log:^romis_castle_edges_test: PASS")
    done
  done
  local i=0 n lg pat
  while [ "$i" -lt "${#pids[@]}" ]; do
    n=${names[$i]%%:*}; lg=${names[$i]#*:}; pat=${lg#*:}; lg=${lg%%:*}
    wait "${pids[$i]}" || { tail -40 "$lg"; echo "::error::$n failed"; sub_rc=1; }
    grep -q "$pat" "$lg" || { tail -20 "$lg"; echo "::error::$n printed no PASS line"; sub_rc=1; }
    i=$((i + 1))
  done
  echo "== romis sweeps (seed shard $seed${ROMI_SWEEP:+, ROMI_SWEEP=$ROMI_SWEEP}): $((SECONDS - t_rs)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_play() {
  local sub_rc=0 t_cl=$SECONDS
  # cairnlight_test: the first playable slice of the block game: the island builds inside the unit budget and is the same world every time,
  # a land way and a shorter swimming way to the cave, walk / mine / place, the goal marker, and a bot that finishes the whole goal with real
  # button masks and stick axes, a long random-input run (body never in a block or outside the world, blocks conserved, no trap), and ten
  # controls (a deliberately broken cart per check) that must fail; wave2_cairnlight_hashes compares both modules
  node "$ROOT/console/tests/cairnlight_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight.log"; echo "::error::cairnlight_test failed"; sub_rc=1; }
  grep -q '^cairnlight_test: PASS' "$LOGDIR/cairnlight.log" || { show_log 20 "$LOGDIR/cairnlight.log"; echo "::error::cairnlight_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight_test: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_survive() {
  local sub_rc=0 t_cl=$SECONDS
  # the survival game: warmth, sleep, death and bundles, a night, light keeps them off, saves (and a version 1 save), the sowing, a scripted player, 16 creatures, a long random run
  # cairnlight_gpu_fix_test: the shader renderer's reach (steep rays too), creatures out to that reach, the air meter readable under water
  node "$ROOT/console/tests/cairnlight_gpu_fix_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_gpu_fix.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_gpu_fix.log"; echo "::error::cairnlight_gpu_fix_test failed"; sub_rc=1; }
  grep -q '^cairnlight_gpu_fix_test: PASS' "$LOGDIR/cairnlight_gpu_fix.log" || { show_log 20 "$LOGDIR/cairnlight_gpu_fix.log"; echo "::error::cairnlight_gpu_fix_test printed no PASS line"; sub_rc=1; }
  # cairnlight_wet_view_test: the surface seen from under the sea (a light moving ceiling, darker with depth), the open sea by day a step lighter
  node "$ROOT/console/tests/cairnlight_wet_view_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_wet_view.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_wet_view.log"; echo "::error::cairnlight_wet_view_test failed"; sub_rc=1; }
  grep -q '^cairnlight_wet_view_test: PASS' "$LOGDIR/cairnlight_wet_view.log" || { show_log 20 "$LOGDIR/cairnlight_wet_view.log"; echo "::error::cairnlight_wet_view_test printed no PASS line"; sub_rc=1; }
  # cairnlight_sea_test: the picture under water (bend at the sides and never the HUD, beams that a raft above leaves a gap in, the net of light on the bed, PLAIN with none), each with a control that must fail
  node "$ROOT/console/tests/cairnlight_sea_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_sea.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_sea.log"; echo "::error::cairnlight_sea_test failed"; sub_rc=1; }
  grep -q '^cairnlight_sea_test: PASS' "$LOGDIR/cairnlight_sea.log" || { show_log 20 "$LOGDIR/cairnlight_sea.log"; echo "::error::cairnlight_sea_test printed no PASS line"; sub_rc=1; }
  # cairnlight_water_top_test: the water from above (no jump where the place wraps, no lattice, no dots, pond and sea, the sky's colours and the sun in it, none in a cave), each with a control that must fail
  node "$ROOT/console/tests/cairnlight_water_top_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_water_top.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_water_top.log"; echo "::error::cairnlight_water_top_test failed"; sub_rc=1; }
  grep -q '^cairnlight_water_top_test: PASS' "$LOGDIR/cairnlight_water_top.log" || { show_log 20 "$LOGDIR/cairnlight_water_top.log"; echo "::error::cairnlight_water_top_test printed no PASS line"; sub_rc=1; }
  # cairnlight_water_seam_test: no stitching in the water from above (the waves have no jump at 200 places, heights and hours nor from picture to picture, they run through the shallows, whose edge they bend), each with a control that must fail
  node "$ROOT/console/tests/cairnlight_water_seam_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_water_seam.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_water_seam.log"; echo "::error::cairnlight_water_seam_test failed"; sub_rc=1; }
  grep -q '^cairnlight_water_seam_test: PASS' "$LOGDIR/cairnlight_water_seam.log" || { show_log 20 "$LOGDIR/cairnlight_water_seam.log"; echo "::error::cairnlight_water_seam_test printed no PASS line"; sub_rc=1; }
  # cairnlight_water_life_test: rivers that drift along their bed, rings, sleet, the wake, a boat that goes with the river, each with a control that must fail
  node "$ROOT/console/tests/cairnlight_water_life_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_water_life.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_water_life.log"; echo "::error::cairnlight_water_life_test failed"; sub_rc=1; }
  grep -q '^cairnlight_water_life_test: PASS' "$LOGDIR/cairnlight_water_life.log" || { show_log 20 "$LOGDIR/cairnlight_water_life.log"; echo "::error::cairnlight_water_life_test printed no PASS line"; sub_rc=1; }
  # cairnlight_sun_hill_test: sun path on water fades behind hills without changing open sea or night moon
  node "$ROOT/console/tests/cairnlight_sun_hill_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_sun_hill.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_sun_hill.log"; echo "::error::cairnlight_sun_hill_test failed"; sub_rc=1; }
  grep -q '^cairnlight_sun_hill_test: PASS' "$LOGDIR/cairnlight_sun_hill.log" || { show_log 20 "$LOGDIR/cairnlight_sun_hill.log"; echo "::error::cairnlight_sun_hill_test printed no PASS line"; sub_rc=1; }
  # cairnlight_haze_test: block pictures far out (a wall at 85 blocks keeps its colour), a haze that grows without a jump, with controls
  node "$ROOT/console/tests/cairnlight_haze_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_haze.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_haze.log"; echo "::error::cairnlight_haze_test failed"; sub_rc=1; }
  grep -q '^cairnlight_haze_test: PASS' "$LOGDIR/cairnlight_haze.log" || { show_log 20 "$LOGDIR/cairnlight_haze.log"; echo "::error::cairnlight_haze_test printed no PASS line"; sub_rc=1; }
  # the table of hues in gpu.ember is the palette's (a palette change: node tools/make_cairnlight_tone.cjs)
  node "$ROOT/tools/make_cairnlight_tone.cjs" --check "$ROOT" || { echo "::error::GL_TONE in cairnlight/gpu.ember is not the palette's: run node tools/make_cairnlight_tone.cjs"; sub_rc=1; }
  # cairnlight_shade_fade_test: the shade's hue comes in by dither as the evening sun weakens, not at one line
  node "$ROOT/console/tests/cairnlight_shade_fade_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_shade_fade.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_shade_fade.log"; echo "::error::cairnlight_shade_fade_test failed"; sub_rc=1; }
  grep -q '^cairnlight_shade_fade_test: PASS' "$LOGDIR/cairnlight_shade_fade.log" || { show_log 20 "$LOGDIR/cairnlight_shade_fade.log"; echo "::error::cairnlight_shade_fade_test printed no PASS line"; sub_rc=1; }
  # cairnlight_make_page_test: the make page's five groups, L1 and R1, every recipe reachable, the goal's next recipe, the remembered group
  node "$ROOT/console/tests/cairnlight_make_page_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_make_page.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_make_page.log"; echo "::error::cairnlight_make_page_test failed"; sub_rc=1; }
  grep -q '^cairnlight_make_page_test: PASS' "$LOGDIR/cairnlight_make_page.log" || { show_log 20 "$LOGDIR/cairnlight_make_page.log"; echo "::error::cairnlight_make_page_test printed no PASS line"; sub_rc=1; }
  # cairnlight_think_test: creatures think in turns (at most a third in one tick, none waits more than 6 ticks), the worst tick is cheaper
  node "$ROOT/console/tests/cairnlight_think_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_think.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_think.log"; echo "::error::cairnlight_think_test failed"; sub_rc=1; }
  grep -q '^cairnlight_think_test: PASS' "$LOGDIR/cairnlight_think.log" || { show_log 20 "$LOGDIR/cairnlight_think.log"; echo "::error::cairnlight_think_test printed no PASS line"; sub_rc=1; }
  # cairnlight_label_test: the selected thing's label says what it is for (item_use) where that fits, for two seconds after a change
  node "$ROOT/console/tests/cairnlight_label_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_label.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_label.log"; echo "::error::cairnlight_label_test failed"; sub_rc=1; }
  grep -q '^cairnlight_label_test: PASS' "$LOGDIR/cairnlight_label.log" || { show_log 20 "$LOGDIR/cairnlight_label.log"; echo "::error::cairnlight_label_test printed no PASS line"; sub_rc=1; }
  # cairnlight_hint_test: the controls panel at the start of play holds its four lines with a free row each side, for every set of controls
  node "$ROOT/console/tests/cairnlight_hint_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_hint.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_hint.log"; echo "::error::cairnlight_hint_test failed"; sub_rc=1; }
  grep -q '^cairnlight_hint_test: PASS' "$LOGDIR/cairnlight_hint.log" || { show_log 20 "$LOGDIR/cairnlight_hint.log"; echo "::error::cairnlight_hint_test printed no PASS line"; sub_rc=1; }
  # cairnlight_shapes_test: stairs, doors, putting by the look, ladders and a world saved before the shapes, through the real module
  node "$ROOT/console/tests/cairnlight_shapes_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_shapes.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_shapes.log"; echo "::error::cairnlight_shapes_test failed"; sub_rc=1; }
  grep -q '^cairnlight_shapes_test: PASS' "$LOGDIR/cairnlight_shapes.log" || { show_log 20 "$LOGDIR/cairnlight_shapes.log"; echo "::error::cairnlight_shapes_test printed no PASS line"; sub_rc=1; }
  # cairnlight_feel_test: digging goes on at once where the crosshair is (sweeps, refilling sand, aim off and back, changed blocks), then the item label and the hand
  node "$ROOT/console/tests/cairnlight_feel_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_feel.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_feel.log"; echo "::error::cairnlight_feel_test failed"; sub_rc=1; }
  grep -q '^cairnlight_feel_test: PASS' "$LOGDIR/cairnlight_feel.log" || { show_log 20 "$LOGDIR/cairnlight_feel.log"; echo "::error::cairnlight_feel_test printed no PASS line"; sub_rc=1; }
  node "$ROOT/console/tests/cairnlight_survive_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_survive.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_survive.log"; echo "::error::cairnlight_survive_test failed"; sub_rc=1; }
  grep -q '^cairnlight_survive_test: PASS' "$LOGDIR/cairnlight_survive.log" || { show_log 20 "$LOGDIR/cairnlight_survive.log"; echo "::error::cairnlight_survive_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight_survive_test: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_long() {
  local sub_rc=0 t_cl=$SECONDS
  # THE LONG LAND (world 3): a bot plays from the title at four distances (to 100,000,000 blocks, also below zero) with the region store attached: digs, places, the blocks 98 to 109,
  # a house, sleep, death, an island and back; a second run finds it all, a new world none of it; caches; kills while saving; the header's places; what the islands must not leave there
  # (their cairn, their creatures, their ledger), a full store at the title; each with a control that must fail
  node "$ROOT/console/tests/cairnlight_long_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_long.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_long.log"; echo "::error::cairnlight_long_test failed"; sub_rc=1; }
  grep -q '^cairnlight_long_test: PASS' "$LOGDIR/cairnlight_long.log" || { show_log 20 "$LOGDIR/cairnlight_long.log"; echo "::error::cairnlight_long_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight_long_test: $((SECONDS - t_cl)) s (time is information only)"
  # (--quick: 30 kills and 24 typed seeds; without it 200 of each, some twenty minutes, for whoever changes the worlds)
  # cairnlight_worlds_test: many worlds in the Long Land (the list, seeds of the player's choice and their one rule, each world with its land, a land that grows only on GROW, kills while worlds are made, saved, switched and erased, saves of every version, the game as it was against many worlds, no room, the pad and the D-pad alone, 200 seeds with a way to the first fire)
  node "$ROOT/console/tests/cairnlight_worlds_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_worlds.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_worlds.log"; echo "::error::cairnlight_worlds_test failed"; sub_rc=1; }
  grep -q '^cairnlight_worlds_test: PASS' "$LOGDIR/cairnlight_worlds.log" || { show_log 20 "$LOGDIR/cairnlight_worlds.log"; echo "::error::cairnlight_worlds_test printed no PASS line"; sub_rc=1; }
  # the village that wakes (ll-folk): sleeps, wakes with its fire, restart and a walk away and back, Wicks never in blocks, lines fit, gift once, light lost and found
  node "$ROOT/console/tests/cairnlight_folk_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_folk.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_folk.log"; echo "::error::cairnlight_folk_test failed"; sub_rc=1; }
  grep -q '^cairnlight_folk_test: PASS' "$LOGDIR/cairnlight_folk.log" || { show_log 20 "$LOGDIR/cairnlight_folk.log"; echo "::error::cairnlight_folk_test printed no PASS line"; sub_rc=1; }
  # loads, the order board, and village build stages (ll-orders): gather, weaknesses, carry, board orders, workshop/harbour/station/mast over restarts, boat and cart cargo
  node "$ROOT/console/tests/cairnlight_orders_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_orders.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_orders.log"; echo "::error::cairnlight_orders_test failed"; sub_rc=1; }
  grep -q '^cairnlight_orders_test: PASS' "$LOGDIR/cairnlight_orders.log" || { show_log 20 "$LOGDIR/cairnlight_orders.log"; echo "::error::cairnlight_orders_test printed no PASS line"; sub_rc=1; }
  return "$sub_rc"
}

wave2_cairnlight_wide() {
  local sub_rc=0 t_cl=$SECONDS
  # the wide island (world 1) and the builder: regions, the five cairns with their answers, the long night and the ending, the year, crops, ice, saves per world, a scripted player from a new world to the ending, a random run (6,000 ticks)
  node "$ROOT/console/tests/cairnlight_wide_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --random 6000 > "$LOGDIR/cairnlight_wide.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_wide.log"; echo "::error::cairnlight_wide_test failed"; sub_rc=1; }
  grep -q '^cairnlight_wide_test: PASS' "$LOGDIR/cairnlight_wide.log" || { show_log 20 "$LOGDIR/cairnlight_wide.log"; echo "::error::cairnlight_wide_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight_wide_test: $((SECONDS - t_cl)) s (time is information only)"
  # a touch screen with a mouse beside it (pad_caps 768) keeps the D-pad layout: it walks and A does not jump
  node "$ROOT/console/tests/cairnlight_view_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_view.log" 2>&1 || { show_log 20 "$LOGDIR/cairnlight_view.log"; echo "::error::cairnlight_view_test failed"; sub_rc=1; }
  grep -q '^cairnlight_view_test: PASS' "$LOGDIR/cairnlight_view.log" || { show_log 20 "$LOGDIR/cairnlight_view.log"; echo "::error::cairnlight_view_test printed no PASS line"; sub_rc=1; }
  node "$ROOT/console/tests/cairnlight_caps_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_caps.log" 2>&1 || { show_log 20 "$LOGDIR/cairnlight_caps.log"; echo "::error::cairnlight_caps_test failed"; sub_rc=1; }
  grep -q '^cairnlight_caps_test: PASS' "$LOGDIR/cairnlight_caps.log" || { show_log 20 "$LOGDIR/cairnlight_caps.log"; echo "::error::cairnlight_caps_test printed no PASS line"; sub_rc=1; }
  # the lamps that move (lamp_moving): the best eight, no flicker, the fade, the home jump, the lantern
  node "$ROOT/console/tests/cairnlight_lamps_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_lamps.log" 2>&1 || { show_log 20 "$LOGDIR/cairnlight_lamps.log"; echo "::error::cairnlight_lamps_test failed"; sub_rc=1; }
  grep -q '^cairnlight_lamps_test: PASS' "$LOGDIR/cairnlight_lamps.log" || { show_log 20 "$LOGDIR/cairnlight_lamps.log"; echo "::error::cairnlight_lamps_test printed no PASS line"; sub_rc=1; }
  # far sprites (beacon smoke and lit cairn flame) end to end on both CPU and shader paths
  node "$ROOT/console/tests/cairnlight_far_sprite_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_far_sprite.log" 2>&1 || { show_log 20 "$LOGDIR/cairnlight_far_sprite.log"; echo "::error::cairnlight_far_sprite_test failed"; sub_rc=1; }
  grep -q '^cairnlight_far_sprite_test: PASS' "$LOGDIR/cairnlight_far_sprite.log" || { show_log 20 "$LOGDIR/cairnlight_far_sprite.log"; echo "::error::cairnlight_far_sprite_test printed no PASS line"; sub_rc=1; }
  return "$sub_rc"
}

wave2_cairnlight_hashes() {
  local sub_rc=0 t_cl=$SECONDS whw whj hw hj
  node "$ROOT/console/tests/cairnlight_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --hashes > "$LOGDIR/cairnlight_h_wasm.log" 2>&1 || { show_log 20 "$LOGDIR/cairnlight_h_wasm.log"; echo "::error::cairnlight_test --hashes (wasm) failed"; sub_rc=1; }
  node "$ROOT/console/tests/cairnlight_test.cjs" "$ROOT" "$ROOT/web/console/ember_console_js.js" --hashes > "$LOGDIR/cairnlight_h_js.log" 2>&1 || { show_log 20 "$LOGDIR/cairnlight_h_js.log"; echo "::error::cairnlight_test --hashes (wasm2js) failed"; sub_rc=1; }
  node "$ROOT/console/tests/cairnlight_wide_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --hashes > "$LOGDIR/cairnlight_wh_wasm.log" 2>&1 || { show_log 20 "$LOGDIR/cairnlight_wh_wasm.log"; echo "::error::cairnlight_wide_test --hashes (wasm) failed"; sub_rc=1; }
  node "$ROOT/console/tests/cairnlight_wide_test.cjs" "$ROOT" "$ROOT/web/console/ember_console_js.js" --hashes > "$LOGDIR/cairnlight_wh_js.log" 2>&1 || { show_log 20 "$LOGDIR/cairnlight_wh_js.log"; echo "::error::cairnlight_wide_test --hashes (wasm2js) failed"; sub_rc=1; }
  whw=$(grep '^ok wide frame hashes' "$LOGDIR/cairnlight_wh_wasm.log" || true); whj=$(grep '^ok wide frame hashes' "$LOGDIR/cairnlight_wh_js.log" || true)
  if [ -z "$whw" ] || [ "$whw" != "$whj" ]; then echo "::error::cairnlight wide hashes differ between wasm and wasm2js ($whw / $whj)"; sub_rc=1; fi
  hw=$(grep '^ok frame hashes' "$LOGDIR/cairnlight_h_wasm.log" || true); hj=$(grep '^ok frame hashes' "$LOGDIR/cairnlight_h_js.log" || true)
  if [ -z "$hw" ] || [ "$hw" != "$hj" ]; then echo "::error::cairnlight frame hashes differ between wasm and wasm2js ($hw / $hj)"; sub_rc=1; fi
  echo "== cairnlight hashes on both modules: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave3_vox_wall() {
  local sub_rc=0 t_cl=$SECONDS
  # vox_wall_test: the unit charge of vox_spr and vox_block against their wall time on wasm (45 ms per 1,000,000 units at most)
  node "$ROOT/console/tests/vox_wall_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/vox_wall.log" 2>&1 || { show_log 20 "$LOGDIR/vox_wall.log"; echo "::error::vox_wall_test failed"; sub_rc=1; }
  # shader_examples_move_test: every shader example still moves after 25 ticks (a picture that stands still passes all the other tests)
  node "$ROOT/console/tests/shader_examples_move_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/shader_move.log" 2>&1 || { show_log 20 "$LOGDIR/shader_move.log"; echo "::error::shader_examples_move_test failed"; sub_rc=1; }
  grep -q '^shader_examples_move_test: PASS' "$LOGDIR/shader_move.log" || { echo "::error::shader_examples_move_test printed no PASS line"; sub_rc=1; }
  echo "== vox_wall_test: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_scoreboards() {
  local sub_rc=0 t_sb=$SECONDS
  # scoreboards_test: the Global Scoreboard on every game (docs/ROADMAP.md, "Global Scoreboards for Every Game"): the copies check
  # (the overlay is byte-identical in all 11 carts) and one spec per cart with negative controls, on the committed wasm module
  node "$ROOT/console/tests/scoreboards_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/scoreboards.log" 2>&1 || { show_log 40 "$LOGDIR/scoreboards.log"; echo "::error::scoreboards_test failed"; sub_rc=1; }
  grep -q '^scoreboards_test: PASS' "$LOGDIR/scoreboards.log" || { show_log 20 "$LOGDIR/scoreboards.log"; echo "::error::scoreboards_test printed no PASS line"; sub_rc=1; }
  echo "== scoreboards_test: $((SECONDS - t_sb)) s (time is information only)"
  return "$sub_rc"
}

wave2_cart_bundle_and_files() {
  local sub_rc=0 t_cb=$SECONDS t_cf
  # cart_bundle_test: the cart bundler (imports resolved on the page), its line map through both modules; node only, the
  # differential against the compiler's resolve_imports is a local check (see the test's header)
  node "$ROOT/console/tests/cart_bundle_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" "$ROOT/web/console/ember_console_js.js" > "$LOGDIR/cart_bundle.log" 2>&1 || { show_log 40 "$LOGDIR/cart_bundle.log"; echo "::error::cart_bundle_test failed"; sub_rc=1; }
  grep -q '^cart_bundle_test: PASS$' "$LOGDIR/cart_bundle.log" || { show_log 20 "$LOGDIR/cart_bundle.log"; echo "::error::cart_bundle_test printed no PASS line"; sub_rc=1; }
  echo "== cart_bundle_test: $((SECONDS - t_cb)) s (time is information only)"
  # cart_files_test: the project seam in front of ec_load (one file for now): a line map per load result, the live map, byte-identical input
  t_cf=$SECONDS
  node "$ROOT/console/tests/cart_files_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" "$ROOT/web/console/ember_console_js.js" > "$LOGDIR/cart_files.log" 2>&1 || { show_log 40 "$LOGDIR/cart_files.log"; echo "::error::cart_files_test failed"; sub_rc=1; }
  grep -q '^cart_files_test: PASS$' "$LOGDIR/cart_files.log" || { show_log 20 "$LOGDIR/cart_files.log"; echo "::error::cart_files_test printed no PASS line"; sub_rc=1; }
  echo "== cart_files_test: $((SECONDS - t_cf)) s (time is information only)"
  # slim_bundle_test: the bundles without the spaces their lines begin with: every game comes back as its author wrote it, the same program, the same places in messages
  t_cf=$SECONDS
  node "$ROOT/console/tests/slim_bundle_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/slim_bundle.log" 2>&1 || { show_log 40 "$LOGDIR/slim_bundle.log"; echo "::error::slim_bundle_test failed"; sub_rc=1; }
  grep -q '^slim_bundle_test: .*PASS$' "$LOGDIR/slim_bundle.log" || { show_log 20 "$LOGDIR/slim_bundle.log"; echo "::error::slim_bundle_test printed no PASS line"; sub_rc=1; }
  echo "== slim_bundle_test: $((SECONDS - t_cf)) s (time is information only)"
  return "$sub_rc"
}

check_module() {
  local m="$1" rebuild="$2" factory="$3" mode="$4" log="$LOGDIR/$1.log" status=0 sub_rc=0 want have
  echo "== $m.js"
  # The module must have been built from the current console/core, src/, extensions/ and carts: compare the
  # build-input hash recorded by tools/build_console_web.sh with the hash of the tree being checked.
  # The stamp also records the module's own bytes, so a commit that stamps new inputs but forgets the .js fails.
  have="$(bash "$ROOT/tools/console_inputs_hash.sh" "$ROOT" "$mode")" || {
    echo "::error::cannot compute the build-input hash for $m (see above)"; sub_rc=1; have=""; }
  stampline="$(grep "^$m " "$ROOT/console/web_module_inputs.txt" 2>/dev/null | tr -d '\r' || true)"
  want="$(printf '%s\n' "$stampline" | cut -d' ' -f2)"
  wantmod="$(printf '%s\n' "$stampline" | cut -d' ' -f3)"
  havemod="$(git hash-object --no-filters -- "$ROOT/web/console/$m.js" 2>/dev/null || true)"
  if ! printf '%s\n' "$have" | grep -Eq '^[0-9a-f]{64}$'; then
    [ -z "$have" ] || echo "::error::the build-input hash for $m is not a sha256 digest: '$have'"
    [ -n "$have" ] || echo "::error::the build-input hash for $m is empty"
    sub_rc=1
  elif [ -z "$havemod" ]; then
    echo "::error::cannot hash web/console/$m.js with git hash-object"
    sub_rc=1
  elif [ -z "$want" ]; then
    echo "::error::console/web_module_inputs.txt has no stamp for $m; rebuild and commit with $rebuild"
    sub_rc=1
  elif ! printf '%s\n' "$wantmod" | grep -Eq '^[0-9a-f]{40,64}$'; then
    echo "::error::console/web_module_inputs.txt has a malformed stamp line for $m; rebuild and commit with $rebuild"
    sub_rc=1
  elif [ "$want" != "$have" ]; then
    echo "::error::web/console/$m.js is stale: its build inputs (console/core, src/, extensions/, carts, CMakeLists.txt) changed (or an input file is untracked/uncommitted, or tools/build_console_web.sh / tools/console_inputs_hash.sh changed) since the stamp; rebuild with $rebuild and commit the module and console/web_module_inputs.txt"
    sub_rc=1
  elif [ "$wantmod" != "$havemod" ]; then
    echo "::error::web/console/$m.js does not match the module recorded in console/web_module_inputs.txt (not committed, or edited by hand); rebuild with $rebuild and commit both"
    sub_rc=1
  fi
  # Each module must define its own factory: a wasm2js build copied over ember_console.js (or the reverse) fails.
  if ! head -c 64 "$ROOT/web/console/$m.js" | grep -q "^var $factory=("; then
    echo "::error::web/console/$m.js does not define $factory"
    sub_rc=1
  fi
  node "$ROOT/console/tests/console_abi_test.cjs" "$ROOT/web/console/$m.js" "$ROOT" \
      --golden "$ROOT/console/tests/golden.txt" > "$log" 2>&1 || status=$?
  cat "$log"
  if grep -q 'stale embed' "$log"; then
    echo "::error::stale embed in web/console/$m.js: its carts differ from console/carts/ (rebuild with $rebuild)"
    sub_rc=1
  fi
  if [ "$status" -ne 0 ]; then
    echo "::error::console_abi_test failed on web/console/$m.js (exit $status; if the carts or core changed, rebuild with $rebuild)"
    sub_rc=1
  elif ! grep -q '^console_abi_test: PASS$' "$log"; then
    echo "::error::console_abi_test printed no PASS line for web/console/$m.js"
    sub_rc=1
  fi
  return "$sub_rc"
}

wave2_cart_wasm() {
  local sub_rc=0 t_cw=$SECONDS
  # cart_wasm_test: every bundled and Market cart on the compiled back end against the interpreter, tick by tick (frame, audio, saves, log,
  # traps, units) under the default and low budgets and call-depth limits, the switches, the fallbacks and the loads (plan_WASM_BACKEND.md 12);
  # needs a module with ec_wasm_step and skips itself on an older one; the wasm2js module has no compiled back end
  node "$ROOT/console/tests/cart_wasm_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cart_wasm.log" 2>&1 || { show_log 40 "$LOGDIR/cart_wasm.log"; echo "::error::cart_wasm_test failed"; sub_rc=1; }
  grep -q '^cart_wasm_test: PASS$' "$LOGDIR/cart_wasm.log" || { show_log 20 "$LOGDIR/cart_wasm.log"; echo "::error::cart_wasm_test printed no PASS line"; sub_rc=1; }
  grep -q 'ok limits: .* compiled' "$LOGDIR/cart_wasm.log" || { echo "::error::cart_wasm_test compiled no cart (every check passes when everything falls back to the interpreter)"; sub_rc=1; }
  echo "== cart_wasm_test: $((SECONDS - t_cw)) s (time is information only)"
  # cart_image_web_test: the compiled form of a game that the page keeps for the next visit, every game from it against the same from its text (the whole of it is a ctest of
  # the module's build); skips itself on a module that keeps none
  node "$ROOT/console/tests/cart_image_web_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cart_image_web.log" 2>&1 || { show_log 40 "$LOGDIR/cart_image_web.log"; echo "::error::cart_image_web_test failed"; sub_rc=1; }
  grep -q '^cart_image_web_test: \(PASS$\|SKIP\)' "$LOGDIR/cart_image_web.log" || { show_log 20 "$LOGDIR/cart_image_web.log"; echo "::error::cart_image_web_test printed no PASS line"; sub_rc=1; }
  return "$sub_rc"
}

wave2_mod_wasm() {
  check_module ember_console "tools/build_console_web.sh" createEmberConsole wasm
}

wave2_mod_wasm2js() {
  check_module ember_console_js "tools/build_console_web.sh --fallback" createEmberConsoleJS wasm2js
}

# The checks a deploy needs (tools/build_pages_site.sh sets CONSOLE_WEB_DEPLOY_CHECK): the static gates above, both modules (stamp, stale embed,
# the ABI test against the goldens), the cart bundles and the quick tests of the page, the installable site, the Market and the scoreboards.
# Left out: the games played to their endings, the music kit, the editor's long tests and the fuzz. ci.yml runs all of them for every push and
# pull request, and together they take longer than Cloudflare gives a build (a build of 2026-12-23 ran into its 20 minutes).
wave2_cairnlight_first() {
  local sub_rc=0 t_cl=$SECONDS
  # THE LONG LAND, the whole way: a bot with the console's buttons and sticks wakes before the tower, mends its stair, lights the first fire and goes to the second by three lands, with the pot and
  # with the stone, once through a night; then dying, a hearth, leaving, another run; the first picture on 24 lands, the crate at all eight kinds of tower, damaged save headers, which world shows first
  node "$ROOT/console/tests/cairnlight_first_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_first.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_first.log"; echo "::error::cairnlight_first_test failed"; sub_rc=1; }
  grep -q '^cairnlight_first_test: PASS' "$LOGDIR/cairnlight_first.log" || { show_log 20 "$LOGDIR/cairnlight_first.log"; echo "::error::cairnlight_first_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight_first_test: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_flame() {
  local sub_rc=0 t_cl=$SECONDS
  # "where do I find my second flame?": newcomers played with buttons, the screen read as text every second, and a bot that does what it says; the emberstone, the older worlds' cave, the bucket, the make page
  node "$ROOT/console/tests/cairnlight_flame_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_flame.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_flame.log"; echo "::error::cairnlight_flame_test failed"; sub_rc=1; }
  grep -q '^cairnlight_flame_test: PASS' "$LOGDIR/cairnlight_flame.log" || { show_log 20 "$LOGDIR/cairnlight_flame.log"; echo "::error::cairnlight_flame_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight_flame_test: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_night() {
  local sub_rc=0 t_cl=$SECONDS
  # the first night and the first tools of the Long Land: the longer first day, the cold of the first night and of the later ones, sitting down till dawn, the workstone at the huts, one text at a time
  node "$ROOT/console/tests/cairnlight_night_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_night.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_night.log"; echo "::error::cairnlight_night_test failed"; sub_rc=1; }
  grep -q '^cairnlight_night_test: PASS' "$LOGDIR/cairnlight_night.log" || { show_log 20 "$LOGDIR/cairnlight_night.log"; echo "::error::cairnlight_night_test printed no PASS line"; sub_rc=1; }
  # what belongs to one world of many: from world to world in the middle of a night, sitting, dead, with things lying about; the gentle night; rename, erase, the same slot; the benches of twelve lands
  node "$ROOT/console/tests/cairnlight_own_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_own.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_own.log"; echo "::error::cairnlight_own_test failed"; sub_rc=1; }
  grep -q '^cairnlight_own_test: PASS' "$LOGDIR/cairnlight_own.log" || { show_log 20 "$LOGDIR/cairnlight_own.log"; echo "::error::cairnlight_own_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight_night_test, cairnlight_own_test: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_fires() {
  local sub_rc=0 t_cl=$SECONDS
  # THE LONG LAND: the fires (the pot, what each land asks of a bowl, the answers, the smoke, the strip, the goal line, 4,096 fires), then the rule of the land on five seeds with its pins
  # (--quick; the twenty seeds are for whoever changes the rule), each with controls that must fail
  node "$ROOT/console/tests/cairnlight_fires_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_fires.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_fires.log"; echo "::error::cairnlight_fires_test failed"; sub_rc=1; }
  grep -q '^cairnlight_fires_test: PASS' "$LOGDIR/cairnlight_fires.log" || { show_log 20 "$LOGDIR/cairnlight_fires.log"; echo "::error::cairnlight_fires_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight_fires_test: $((SECONDS - t_cl)) s (time is information only)"; t_cl=$SECONDS
  node "$ROOT/console/tests/cairnlight_land_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_land.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_land.log"; echo "::error::cairnlight_land_test failed"; sub_rc=1; }
  grep -q '^cairnlight_land_test: PASS' "$LOGDIR/cairnlight_land.log" || { show_log 20 "$LOGDIR/cairnlight_land.log"; echo "::error::cairnlight_land_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight_land_test: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

# THE LONG LAND, wave two/three: split across three parallel groups so shard 7/8 finishes in ~15 min instead of ~40 min sequentially
wave2_cairnlight_boat() {
  local sub_rc=0 t_cl=$SECONDS
  # a boat found and built, rowed, beached, left; what it says on each pad; its lamp by night; each rule with a control
  node "$ROOT/console/tests/cairnlight_boat_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_boat.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_boat.log"; echo "::error::cairnlight_boat_test failed"; sub_rc=1; }
  grep -q '^cairnlight_boat_test: PASS' "$LOGDIR/cairnlight_boat.log" || { show_log 20 "$LOGDIR/cairnlight_boat.log"; echo "::error::cairnlight_boat_test printed no PASS line"; sub_rc=1; }
  # a keg lit, its hole, what is kept, chains, sand and ash that pour, the blaze
  node "$ROOT/console/tests/cairnlight_kegs_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_kegs.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_kegs.log"; echo "::error::cairnlight_kegs_test failed"; sub_rc=1; }
  grep -q '^cairnlight_kegs_test: PASS' "$LOGDIR/cairnlight_kegs.log" || { show_log 20 "$LOGDIR/cairnlight_kegs.log"; echo "::error::cairnlight_kegs_test printed no PASS line"; sub_rc=1; }
  # water and slag that run: the bucket, the spring, the cellar that dries when its leak is shut, slag and clinker, the save
  node "$ROOT/console/tests/cairnlight_flow_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_flow.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_flow.log"; echo "::error::cairnlight_flow_test failed"; sub_rc=1; }
  grep -q '^cairnlight_flow_test: PASS' "$LOGDIR/cairnlight_flow.log" || { show_log 20 "$LOGDIR/cairnlight_flow.log"; echo "::error::cairnlight_flow_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight boat, kegs, flow: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_caves() {
  local sub_rc=0 t_cl=$SECONDS
  # rule 2 of the land (caves with signs, keeper's stairs with the light door and pages, twelve small places) and what the game does with them
  node "$ROOT/console/tests/cairnlight_places_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_places.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_places.log"; echo "::error::cairnlight_places_test failed"; sub_rc=1; }
  grep -q '^cairnlight_places_test: PASS' "$LOGDIR/cairnlight_places.log" || { show_log 20 "$LOGDIR/cairnlight_places.log"; echo "::error::cairnlight_places_test printed no PASS line"; sub_rc=1; }
  # caves, light doors and small places together with the first night, water/slag, rails/carts, moving lamps and kegs
  node "$ROOT/console/tests/cairnlight_caves_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_caves.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_caves.log"; echo "::error::cairnlight_caves_test failed"; sub_rc=1; }
  grep -q '^cairnlight_caves_test: PASS' "$LOGDIR/cairnlight_caves.log" || { show_log 20 "$LOGDIR/cairnlight_caves.log"; echo "::error::cairnlight_caves_test printed no PASS line"; sub_rc=1; }
  # old saves stay identical until GROW, and GROW preserves player builds
  node "$ROOT/console/tests/cairnlight_grow_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_grow.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_grow.log"; echo "::error::cairnlight_grow_test failed"; sub_rc=1; }
  grep -q '^cairnlight_grow_test: PASS' "$LOGDIR/cairnlight_grow.log" || { show_log 20 "$LOGDIR/cairnlight_grow.log"; echo "::error::cairnlight_grow_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight places, caves, grow: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_awake() {
  local sub_rc=0 t_cl=$SECONDS
  # the same as a player meets it, with buttons: X and the bucket, holes and a flooded house, slag that is heard, a boat that drifts, the save, the towers whose pool or slag was let out
  node "$ROOT/console/tests/cairnlight_flow_play_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_flow_play.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_flow_play.log"; echo "::error::cairnlight_flow_play_test failed"; sub_rc=1; }
  grep -q '^cairnlight_flow_play_test: PASS' "$LOGDIR/cairnlight_flow_play.log" || { show_log 20 "$LOGDIR/cairnlight_flow_play.log"; echo "::error::cairnlight_flow_play_test printed no PASS line"; sub_rc=1; }
  # track and rail carts: the pieces, laying, the ride, wagons, points, the station; with water, slag, kegs and glass; a cart taken along; the page closed while one rides
  node "$ROOT/console/tests/cairnlight_track_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_track.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_track.log"; echo "::error::cairnlight_track_test failed"; sub_rc=1; }
  grep -q '^cairnlight_track_test: PASS' "$LOGDIR/cairnlight_track.log" || { show_log 20 "$LOGDIR/cairnlight_track.log"; echo "::error::cairnlight_track_test printed no PASS line"; sub_rc=1; }
  # cairnlight_track_dir_test: dead-end stop bumpers and T-junction point orientations derive cleanly from neighbors
  node "$ROOT/console/tests/cairnlight_track_dir_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_track_dir.log" 2>&1 || { show_log 30 "$LOGDIR/cairnlight_track_dir.log"; echo "::error::cairnlight_track_dir_test failed"; sub_rc=1; }
  grep -q '^cairnlight_track_dir_test: PASS' "$LOGDIR/cairnlight_track_dir.log" || { show_log 20 "$LOGDIR/cairnlight_track_dir.log"; echo "::error::cairnlight_track_dir_test printed no PASS line"; sub_rc=1; }
  # a world saved by wave one, the Emberwood lit anyway, fires and villages in one entry, USE with a boat, a Wick and a keg beside you, a damaged save
  node "$ROOT/console/tests/cairnlight_awake_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/cairnlight_awake.log" 2>&1 || { show_log 40 "$LOGDIR/cairnlight_awake.log"; echo "::error::cairnlight_awake_test failed"; sub_rc=1; }
  grep -q '^cairnlight_awake_test: PASS' "$LOGDIR/cairnlight_awake.log" || { show_log 20 "$LOGDIR/cairnlight_awake.log"; echo "::error::cairnlight_awake_test printed no PASS line"; sub_rc=1; }
  echo "== cairnlight flow_play, track, awake: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_stores() {
  local sub_rc=0 t_cl=$SECONDS n pids=() fails="open,failing,arrive,border,damaged"
  # crates, lights, crops and bundles as things of the land: the numbers of the satchel, a full piece of land, what burns and grows while one is away, old worlds and older programs (1); crates that stay open,
  # falls, writes that fail and a battery that dies at every moment at which something has reached the store (2); random play with both, every item counted (3). Three processes side by side
  STORES_SKIP="$fails,random" node "$ROOT/console/tests/cairnlight_stores_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_stores_1.log" 2>&1 & pids+=($!)
  STORES_ONLY="$fails" node "$ROOT/console/tests/cairnlight_stores_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_stores_2.log" 2>&1 & pids+=($!)
  STORES_ONLY=random node "$ROOT/console/tests/cairnlight_stores_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_stores_3.log" 2>&1 & pids+=($!)
  for n in 1 2 3; do
    wait "${pids[$((n - 1))]}" || { show_log 40 "$LOGDIR/cairnlight_stores_$n.log"; echo "::error::cairnlight_stores_test ($n of 3) failed"; sub_rc=1; }
    grep -q '^cairnlight_stores_test: PASS' "$LOGDIR/cairnlight_stores_$n.log" || { show_log 20 "$LOGDIR/cairnlight_stores_$n.log"; echo "::error::cairnlight_stores_test ($n of 3) printed no PASS line"; sub_rc=1; }
  done
  echo "== cairnlight_stores_test: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_voices() {
  local sub_rc=0 n t_cl=$SECONDS pids=()
  # the lands' tunes, sounds and creatures: nothing adds up to something loud, each land has its own, no cut at a border, a quiet night, the sounds change nothing in the game (1); what each creature does, none in a save,
  # what it all costs (2). Two processes side by side
  VOICES_ONLY=limit,lands,border,night,same node "$ROOT/console/tests/cairnlight_voices_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_voices_1.log" 2>&1 & pids+=($!)
  VOICES_ONLY=creatures,flick,piper,sleek,digger,simmer,gleed,saved,units node "$ROOT/console/tests/cairnlight_voices_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_voices_2.log" 2>&1 & pids+=($!)
  for n in 1 2; do
    wait "${pids[$((n - 1))]}" || { show_log 40 "$LOGDIR/cairnlight_voices_$n.log"; echo "::error::cairnlight_voices_test ($n of 2) failed"; sub_rc=1; }
    grep -q '^cairnlight_voices_test: PASS' "$LOGDIR/cairnlight_voices_$n.log" || { show_log 20 "$LOGDIR/cairnlight_voices_$n.log"; echo "::error::cairnlight_voices_test ($n of 2) printed no PASS line"; sub_rc=1; }
  done
  echo "== cairnlight_voices_test: $((SECONDS - t_cl)) s (time is information only)"
  return $sub_rc
}
wave2_cairnlight_belts() {
  local sub_rc=0 t_cl=$SECONDS n pids=() safe="limits,asleep,border,programs" kilns="kilns,bundles"
  # belts and spouts: words, laying, riding, lines, sand, wreck, what finds no room, no save because a belt runs, units (1); what is refused, land that sleeps, the border of two region files with a battery that dies
  # at every moment and writes that fail, older programs (2); random play, every item counted (3); kilns fed by belts, and belts laid under bundles (4). Four processes side by side
  BELTS_SKIP="$safe,$kilns,random" node "$ROOT/console/tests/cairnlight_belts_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_belts_1.log" 2>&1 & pids+=($!)
  BELTS_ONLY="$safe" node "$ROOT/console/tests/cairnlight_belts_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_belts_2.log" 2>&1 & pids+=($!)
  BELTS_ONLY=random node "$ROOT/console/tests/cairnlight_belts_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_belts_3.log" 2>&1 & pids+=($!)
  BELTS_ONLY="$kilns" node "$ROOT/console/tests/cairnlight_belts_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_belts_4.log" 2>&1 & pids+=($!)
  for n in 1 2 3 4; do
    wait "${pids[$((n - 1))]}" || { show_log 40 "$LOGDIR/cairnlight_belts_$n.log"; echo "::error::cairnlight_belts_test ($n of 4) failed"; sub_rc=1; }
    grep -q '^cairnlight_belts_test: PASS' "$LOGDIR/cairnlight_belts_$n.log" || { show_log 20 "$LOGDIR/cairnlight_belts_$n.log"; echo "::error::cairnlight_belts_test ($n of 4) printed no PASS line"; sub_rc=1; }
  done
  echo "== cairnlight_belts_test: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_slag() {
  local sub_rc=0 t_cl=$SECONDS n pids=()
  # the fires of the Cinderlands, the Kettles and the Pale Sands: no tower takes a flame as the land made it (1), what looks like an answer and is none (2), what slag and clinker are good for (3), random play
  # with a machine that is switched off (4); a bot with buttons plays every answer, and the balance between them (5). Five processes side by side
  for n in question,controls wrong,controls uses,controls random answers; do
    SLAG_ONLY=$n node "$ROOT/console/tests/cairnlight_slag_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_slag_${n%%,*}.log" 2>&1 & pids+=($!)
  done
  local i=0
  for n in question wrong uses random answers; do
    wait "${pids[$i]}" || { show_log 40 "$LOGDIR/cairnlight_slag_$n.log"; echo "::error::cairnlight_slag_test ($n) failed"; sub_rc=1; }
    grep -q '^cairnlight_slag_test: PASS' "$LOGDIR/cairnlight_slag_$n.log" || { show_log 20 "$LOGDIR/cairnlight_slag_$n.log"; echo "::error::cairnlight_slag_test ($n) printed no PASS line"; sub_rc=1; }
    i=$((i + 1))
  done
  echo "== cairnlight_slag_test: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

wave2_cairnlight_cords() {
  local sub_rc=0 t_cl=$SECONDS n pids=() safe="riding,border,asleep,programs" lift="lift,units"
  # cords, pulls, plates, the lift and the dusk eye: names, nets, doors, what hears them, where they go (1); a battery that dies during a ride and at every moment of a net over the border of two region files,
  # land that is not made yet, older programs (2); the lift and what it carries, units (3); random play, every net and every item looked at (4). Four processes side by side
  CORDS_SKIP="$safe,$lift,random" node "$ROOT/console/tests/cairnlight_cords_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_cords_1.log" 2>&1 & pids+=($!)
  CORDS_ONLY="$safe" node "$ROOT/console/tests/cairnlight_cords_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_cords_2.log" 2>&1 & pids+=($!)
  CORDS_ONLY="$lift" node "$ROOT/console/tests/cairnlight_cords_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_cords_3.log" 2>&1 & pids+=($!)
  CORDS_ONLY=random node "$ROOT/console/tests/cairnlight_cords_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" --quick > "$LOGDIR/cairnlight_cords_4.log" 2>&1 & pids+=($!)
  for n in 1 2 3 4; do
    wait "${pids[$((n - 1))]}" || { show_log 40 "$LOGDIR/cairnlight_cords_$n.log"; echo "::error::cairnlight_cords_test ($n of 4) failed"; sub_rc=1; }
    grep -q '^cairnlight_cords_test: PASS' "$LOGDIR/cairnlight_cords_$n.log" || { show_log 20 "$LOGDIR/cairnlight_cords_$n.log"; echo "::error::cairnlight_cords_test ($n of 4) printed no PASS line"; sub_rc=1; }
  done
  echo "== cairnlight_cords_test: $((SECONDS - t_cl)) s (time is information only)"
  return "$sub_rc"
}

deploy_quick_tests() {
  local sub_rc=0 t module
  for t in pwa_site_test pwa_install_test embed_test one_version_test shell_spec_test my_carts_test cart_store_test two_windows_test cart_share_test cart_market_test market_words_test market_auth_admin_test market_community_test market_ai_review_test leaderboard_test market_audit_test market_robust_test market_boards_test market_board_words_test market_store_test docs_ui_test; do
    [ -f "$ROOT/console/tests/$t.cjs" ] || { echo "::error::$t.cjs is missing"; sub_rc=1; continue; }
    module=""; case "$t" in cart_market_test|market_words_test|leaderboard_test|market_audit_test) module="$ROOT/web/console/ember_console.js" ;; esac
    if node "$ROOT/console/tests/$t.cjs" "$ROOT" ${module:+"$module"} > "$LOGDIR/deploy_$t.log" 2>&1; then echo "ok $t"
    else show_log 30 "$LOGDIR/deploy_$t.log"; echo "::error::$t failed"; sub_rc=1; fi
  done
  return "$sub_rc"
}
if [ -n "${CONSOLE_WEB_DEPLOY_CHECK:-}" ]; then
  run_wave wave2_mod_wasm2js wave2_mod_wasm wave2_cart_bundle_and_files deploy_quick_tests
  echo "== deploy check only: the playthroughs, the long editor tests and the fuzz run in ci.yml"
  exit "$rc"
fi

run_wave wave1_music_js wave1_ide_logic wave1_ide_sprite wave1_music_wasm_and_fast
run_wave wave2_mod_wasm2js wave2_mod_wasm wave2_warmlings wave2_updraft wave2_pinball wave2_lantern_wall wave2_spire_flight wave2_wildfire_karts wave2_wildfire_karts_view wave2_ember_brawl wave2_showcase_carts wave2_scoreboards wave2_cart_bundle_and_files wave2_cart_wasm
# a third wave, so GLASSKEY HALL's test adds to no earlier wave's CPU contention
run_wave wave3_glasskey_hall wave3_first_minute
# CAIRNLIGHT's long scenarios, side by side
run_wave wave2_cairnlight_play wave2_cairnlight_survive wave2_cairnlight_wide wave2_cairnlight_hashes wave2_cairnlight_long
run_wave wave2_cairnlight_first wave2_cairnlight_fires wave2_cairnlight_boat wave2_cairnlight_caves wave2_cairnlight_awake wave2_cairnlight_flame wave2_cairnlight_night wave2_cairnlight_stores wave2_cairnlight_belts wave2_cairnlight_voices wave2_cairnlight_slag wave2_cairnlight_cords
run_wave wave3_vox_wall   # measures time, so it runs alone
run_wave wave3_romis_castle
# a fourth wave: the Castle's room sweeps run many processes at once, so nothing else shares the machine with them
run_wave wave4_romis_sweeps
for name in $(declare -F | awk '{print $3}' | grep '^wave[0-9]'); do
  case "$NAMED" in *" $name "*) ;; *) echo "::error::$name is defined but no run_wave line names it"; rc=1 ;; esac
done
[ -z "$PART" ] || echo "== part $PART of the gate"

# docs_insert_fuzz_test: every caret of every cart through Docs Insert, judged apart from the code, and the compiler's own liveness check on the fixtures.
# It takes many minutes; ci.yml runs it as a job of its own and sets CONSOLE_WEB_SKIP_DOCS_INSERT_FUZZ so that this job is not slowed by it.
if [ -n "${CONSOLE_WEB_SKIP_DOCS_INSERT_FUZZ:-}$PART" ]; then
  echo "== docs_insert_fuzz_test: skipped (CONSOLE_WEB_SKIP_DOCS_INSERT_FUZZ or CONSOLE_WEB_PART is set)"
else
  t_df=$SECONDS
  node "$ROOT/console/tests/docs_insert_fuzz_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" > "$LOGDIR/docs_insert_fuzz.log" 2>&1 || { show_log 40 "$LOGDIR/docs_insert_fuzz.log"; echo "::error::docs_insert_fuzz_test failed"; rc=1; }
  grep -q '^docs_insert_fuzz_test: PASS$' "$LOGDIR/docs_insert_fuzz.log" || { show_log 20 "$LOGDIR/docs_insert_fuzz.log"; echo "::error::docs_insert_fuzz_test printed no PASS line"; rc=1; }
  echo "== docs_insert_fuzz_test: $((SECONDS - t_df)) s (time is information only)"
fi

exit "$rc"
