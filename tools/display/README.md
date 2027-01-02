# tools/display: the Ember Pocket display design kit

Dev tools behind the display upgrade (cart-controlled `backlight()` and `light()`, a pixel-light screen model and
bloom). The design is docs/planning/plan_DISPLAY.md. The page ships byte copies of `display.js` and `presets.json` (see `embed_web.cjs`); web/console/render.js uses them. `display.js` also carries `u_gain` (the Calm rising-flash gain; 1.0 is an exact no-op, so `ref.py` is unchanged).

| File | What it is |
|---|---|
| `display.js` | The pipeline: the integer look-up table (LUT), the blur kernel, the cell gap and the WebGL1 GLSL. The source of truth for the shader. |
| `presets.json` | The look presets (Crisp, Soft LCD, Warm glow) and the default (Soft LCD). Every tool reads this file. |
| `ref.py` | A CPU port of `display.js` (numpy). `python3 ref.py --lut soft` prints the LUT; `--stats` writes `out/stats.txt`. |
| `sheets.py` | Renders every frame through every preset into `out/` (`sheet_<preset>.png`, `looks_compare.png`, `renders/`). |
| `proto/build.py` | Builds `proto/index.html`, the tuning page: one self-contained file (no network) with the real shader, the frames, presets and sliders. Open it in any browser. |
| `frames/` | The test frames as palette indices (`NAME.idx`, 160x144 bytes), `palette.json`, `INDEX.md` (what each frame shows) and `NAME.run.txt` (the exact `console_run` command and frame hash). |
| `frames/make_frames.sh` | Regenerates the whole frame set with `build/console_run`; `frames/carts/make_carts.py` cuts the scratch HOMEFIRE carts it needs (dusk, night, night remaps off). |
| `frames/dump.py` | Dumps one frame: runs `console_run`, maps the PPM back to indices and checks the hash. |
| `data/home_night_raw.groups.npy` | HOMEFIRE light groups for the `light()` demo on the tuning page. |
| `gl/` | WebGL checks in a headless Chrome (`HS=/path/to/chrome-headless-shell`): `run_gl.mjs` compares readPixels with `ref.py` (`compare.py`), `interact.mjs` drives the tuning page, `time_gl.mjs` times the passes. Use ports outside 8700-8799. |
| `../look_proof/` | The look before 2026-12-22 against the look in this tree: picture differences on the PC, pass times on the handheld (`run_look.sh`), and `web_compare.cjs` for headless Chromium. Not in any product build; its `CMakeLists.txt` starts with the one line that builds and runs it. |
| `embed_web.cjs` | Copies `display.js` byte for byte to `web/console/display.js` and writes `web/console/display_presets.js` from `presets.json`. `--check` fails when a copy is stale (`console/tests/display_lut_test.cjs` checks it too). Run it after editing either source. |
| `make_vectors.py` | Writes `console/tests/display_lut_vectors.json` from `ref.py`, the independent LUT the web table is tested against. |
| `gl/page_check.mjs`, `gl/compare_page.py` | The real console page in headless Chrome: presets, FX-off exactness, Calm, the ladder (driven frame by frame on a page renderer, its resets including a context loss, then the real app loop with a rAF hook that hands it a virtual time: a 30 Hz display, slow GPUs with a flat and a level-1 bloom cost, 60 Hz), no-webgl, the cell grid read back from screenshots (`png.mjs`) in browsers started at dpr 1, 2, 2.625 and 3; then readPixels against `ref.py`. `PORT` and `DBG` pick the ports. |
| `pjson.py`, `view.py` | Small helpers: edit a preset from the command line; crop renders side by side. |

## Cart palettes and glow

A cart can set its own 16 colours (`palette`, `palette_fade`, `palette_set`; `docs/guide/40-console/00-ember-pocket.md`). The display reads them
every frame: `ec_palette_rgba` (16 RGBA colours) and `ec_palette_glow` (32 bytes: the glow of each slot, 16 per mark `*1..*6`, then its warmth
0 or 255 from R>=G>=B, mixed by a fade). `EPD.buildLut(pal, P, floor, out, glow)` and `build_lut(pal, P, floor, out, glow)` take them: mark `*n` has the
bloom weight the look gives slot `8 + n` (between two marks the weight is interpolated), and warmth 255 takes the look's orange halo filter, 0 gives the slot's own
colour. With no `glow` argument the console's glow is used and the table is the old one byte for byte (checked for all 303 looks x floors against
`console/tests/fixtures/display_lut_before_palettes.js`). `ref.py` is the independent version; `make_vectors.py` writes the `glowLuts` entries both sides check.

The renderer (`render.js syncPalette(rgba, glow, snap)`, `ScreenModel::sync_palette`) only marks the next frame: the draw that follows shows the new colours, so a change
costs one draw and one table build. Calm on moves each channel (glow and warmth too) at most 16 per presented frame, and the flash limiter then reads the shown colours.
A cold start (a new build id, a Reset, a frame counter that went back) snaps. `setPalette` is the start-up call and still adopts and draws at once.

## Native consumers (`ember_pocket_native`)

The native runtime runs this same pipeline as OpenGL ES 2.0 shaders (`console/display/`, `console/native/pocket_sdl_gl.*`; design in plan_DISPLAY.md section 16). Nothing is hand-copied from here. After a change, run the row that matches:

| What | Files | Regenerate / check |
|---|---|---|
| `gen_native_display.cjs` | Writes `console/display/display_glsl.inc` (the GLSL of `display.js`, byte for byte, with lengths and FNV hashes), `console/display/display_presets.inc` (the preset table, in `presets.json` order) and `console/tests/display_native_vectors.json` (ladder sessions and screen-model sessions recorded by running `web/console/render.js`, and the exact GL pass calls recorded by running `display.js` on a mock WebGL). | Run `node tools/display/gen_native_display.cjs` after editing `display.js`, `presets.json` or `web/console/render.js`. `--check` (the ctest `display_native_gen`) exits 1 naming each stale file. |
| `pocket_display_test` | The GL-free core (`display_core`): LUT exactness against `console/tests/display_lut_vectors.json`, presets, the ladder and screen model against `display_native_vectors.json`, and `DisplayGl`'s calls on a recording GLES2 table against the recorded pass calls. | ctest `pocket_display`. A change to `ref.py` that moves the LUT needs `make_vectors.py` first. |
| `make_native_expected.py` | Renders six cases (frames `home_night`, `home_night_raw`, `last_ember_a`; looks, levels, scales 3 and 5, one with the `light()` plane) with `ref.py` into `console/tests/display_expected/` (RGBA PNGs, `palette.rgba`, `plane_adopt.bin`, `cases.json` with the FNV of each input). Alpha 255 marks pixels without bloom, 254 pixels the bloom touches. | Run `python3 -B tools/display/make_native_expected.py` (needs numpy and PIL) after editing `ref.py`, `presets.json`, `display.js`' LUT or a frame, and commit the images. `--check` re-renders and compares the decoded pixels (not a ctest: CI has no numpy). `cases.json` makes the C++ test fail on stale images. |
| `pocket_display_gl` | `pocket_display_gl_test`: `DisplayGl` on a real GLES2 context (EGL surfaceless, Mesa llvmpipe) against those images, FX off byte-exact, the Calm gain, and `present()` windows. Exit 77 (SKIP) when no GL context exists; `EMBER_REQUIRE_GL=1` makes that a failure. | ctest `pocket_display_gl`, which sets `LIBGL_ALWAYS_SOFTWARE=1` and `EGL_PLATFORM=surfaceless`. Tolerance: plan_DISPLAY.md section 11.6. |
| `console/linux/test_display_gl.sh` | `pocket_display_e2e`: the real binary in SDL's offscreen driver dumps its window and screen state, `pocket_display_gl_test --compare-window` rebuilds it; the flat fallbacks still give the old goldens. SKIPs (77) without GL. | ctest `pocket_display_e2e`. |

The same tests run on ARM64 under `qemu-aarch64` through `console/linux/test_qemu_aarch64.sh`, and CI installs Mesa so they run rather than skip.

Generated files go to `out/` (gitignored). Needs python3 with PIL and numpy; the frame tools need
`cmake --build build --target console_run`.

```bash
python3 tools/display/proto/build.py        # rebuild the tuning page after changing display.js or presets.json
python3 tools/display/sheets.py soft compare # re-render the Soft LCD sheet and the comparison sheet into out/
bash tools/display/frames/make_frames.sh     # re-dump the frames after a cart change
```

The fused shader pass (plan_GPU_SHADERS 7.3 D, web side): `pipe.setOverride(idx, lvl, fuse)` takes an optional `fuse(level)` which `draw()` calls in place of making the cells in P1 (after the palette and the table of the frame are settled); it must draw the cart's shader, the merge and P0's `cells` together and return `true`. `pipe.fuseTargets()` gives `{ cells, lut }` (the textures it needs). For a shader's picture the halo is drawn whenever the look has a glowing table entry, as the native display does. Tests: `console/tests/web_shader_fuse_page.html` (a stand-in module) and `web_shader_cairn_page.html` (the real core), both run by `console/tests/test_web_shader.sh`.
