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
| `embed_web.cjs` | Copies `display.js` byte for byte to `web/console/display.js` and writes `web/console/display_presets.js` from `presets.json`. `--check` fails when a copy is stale (`console/tests/display_lut_test.cjs` checks it too). Run it after editing either source. |
| `make_vectors.py` | Writes `console/tests/display_lut_vectors.json` from `ref.py`, the independent LUT the web table is tested against. |
| `gl/page_check.mjs`, `gl/compare_page.py` | The real console page in headless Chrome: presets, FX-off exactness, Calm, the ladder (driven frame by frame on a page renderer, its resets including a context loss, then the real app loop with a rAF hook that hands it a virtual time: a 30 Hz display, slow GPUs with a flat and a level-1 bloom cost, 60 Hz), no-webgl, the cell grid read back from screenshots (`png.mjs`) in browsers started at dpr 1, 2, 2.625 and 3; then readPixels against `ref.py`. `PORT` and `DBG` pick the ports. |
| `pjson.py`, `view.py` | Small helpers: edit a preset from the command line; crop renders side by side. |

Generated files go to `out/` (gitignored). Needs python3 with PIL and numpy; the frame tools need
`cmake --build build --target console_run`.

```bash
python3 tools/display/proto/build.py        # rebuild the tuning page after changing display.js or presets.json
python3 tools/display/sheets.py soft compare # re-render the Soft LCD sheet and the comparison sheet into out/
bash tools/display/frames/make_frames.sh     # re-dump the frames after a cart change
```
