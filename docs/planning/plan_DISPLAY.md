# Ember Pocket display upgrade: final spec

> **Status (built).** Commits A, B and C of section 12 are built on `claude/wasm-retro-console`:
> - **A** (web): the lit pipeline, the three looks and Off, the `screen` / `floor` / `calm` prefs with the `fx`
>   migration, redraw on change, the ladder and the 2D path. `web/console/display.js` is a byte copy of
>   `tools/display/display.js` (kept in step by `tools/display/embed_web.cjs`; `display_lut_test.cjs` checks it).
> - **B** (core): `backlight(level)` as native 40, `ec_display`, `console_run` `display` line and `--dump-lit`,
>   `sec_display`, the IDE rows, guide section 2/3, the app chip and cheat tip, both web modules rebuilt.
> - **C** (core): `light(level)` as native 41, the light plane (`lp`, `dl`, the 4 store sites), `ec_light_plane`,
>   `sec_light` (a per-native cart, an edge/pal/flip/camera cart, and the invariant on the 3 shipped carts),
>   `lp_fnv`, the IDE rows, guide `### Light`, the `u_lvl` upload, both modules rebuilt.
> - **Native:** the same pipeline runs in `ember_pocket_native` as OpenGL ES 2.0 shaders (GA-POCKET-10, `feat/pocket-native-display`; section 16). The R36S cost and the KMSDRM/Mali context are not verified on a device.
> - **Not built:** D (HOMEFIRE `light()` night) and E (2D CPU bloom). The phone profile of section 8 is still open.
> - **Differences from the text below:**
>   - The quality ladder learns the screen's own rate (section 8): a trial with the bloom off, checked against a fresh
>     window back at the start level (A/B/A), tells a slow GPU from a slow display or page; a failed trial raises a
>     learned floor so that cadence never starts a trial again (the floor decays slowly, to the median of the last ten
>     blocks, when the page is fast again), after three failed trials in a row it rests (no trial until a reset, a cart
>     load or the page becoming visible again), and step-up probes undo a drop that a passing slowdown caused.
>     Every window decision uses a trimmed mean (it drops up to 3 intervals of 30, each over 2.5 x the window's median),
>     so a hitch decides nothing (a double vsync is still counted),
>     and the first 60 intervals after a reset are ignored (the cold load). A steady 30 Hz display stays at full
>     quality after one trial. `renderer.status().ladder` shows its state.
>   - The 2D path's cell gap is a canvas of device pixels on the screen's box, not two CSS gradients (section 5).
>   - `--dump-lit` writes `lit_N.ppm` next to `frame_N.ppm`. The LUT-vector check of section 11.4 runs in the
>     headless test through the header-only `console/tools/lit.hpp` (`lit::frame`, `lit::display_line`), not through a
>     `console_run` child process; the plane vector (`display_lut_vectors.json` key `plane`) is checked in both
>     `display_lut_test.cjs` and the headless test.
>   - `fixtures/display_probe.ember` was not extended in commit C; `sec_light` has its own carts.
>   - The shipped-cart invariant injects `light(77)` at `@entry` only (every shipped cart clears the screen each
>     frame, so the plane is all 77); the all-four-store-sites check is the synthetic per-native cart.
>   - `u_gain` is now in `display.js`, so the 4.3 GLSL and 13.1 are superseded by display.js.
>   - The "flashes do not bloom" check is stated on the blooming colours (section 11.6).

**User decisions (2026-12-09).**
- `light(level)` ships together with `backlight(level)`: commits B and C land in the same release (open question 2: yes).
- The default look is **Soft LCD** (open question 1).
- The crate fix (commit 0) is the crate-only remap the user picked, option D: on a half-lit tile the crate's AMBER top
  shows as EMBER, matching its front; a dark tile is unchanged (AMBER -> EMBER already). HALF_MAP is not changed.
- Brightness above the palette (open question 3) is not asked for: declined for now.

**Contents**
- A cart-set screen backlight, `backlight(level)`.
- A two-level bloom renderer with an LCD-cell look, in WebGL1.
- Three look presets that the player picks.
- A second native, `light(level)`, for a per-pixel light level. It is the part that actually widens the colour range.

**Basis.** This spec is the synthesis of three designs (`design_lcd`, `design_emissive`, `design_minimal`) and two judges (look, and engineering/API). Their working folders are not kept; the measurements this spec relies on are quoted in it.

**Checked against** the repo at `5278811`, read only.

**Evidence.**
- Every look in this spec is rendered by `tools/display/ref.py`.
- `ref.py` is a CPU port of the shader in `tools/display/display.js`. The GLSL below was pasted from that file when this spec was written; `display.js` is the source of truth.
- That shader ran in real WebGL1 (headless Chrome, SwiftShader). Its `readPixels` output matches `ref.py` to within 2/255, and with FX off it matches byte for byte (section 11.6).

Paths are relative to `tools/display/` (the design kit) unless they are repo paths. Sheets and screenshots named below are generated into `tools/display/out/` (`sheets.py`, `gl/run_gl.mjs`).

## 0. Decisions

| # | Decision | Why |
|---|---|---|
| 1 | **v1 core: one native, `backlight(level: i64)`, 0..100, default 100.** Perceptual: each shown channel is `(c * L + 50) / 100` in integers. It dims every colour, and nothing is implicitly self-lit. | The user asked for "a screen brightness setting". `reg()` allows no overloads, so the signature is fixed for good, and one argument is the only signature that cannot be regretted (engineering must-fixes 2 and 3). |
| 2 | **Phase 2 core: `light(level: i64)`, a per-draw light level latched into a hidden 160x144 plane.** It is modelled on the depth buffer and is opt-in. It ships in the same release as `backlight` (the user, 2026-12-09). | A global backlight adds **no** colour range; it removes it (visual must-fix 1). Mixed light levels on one screen are the only way to add range. `light()` is also the only mechanism that keeps the HUD lit (visual must-fix 2), lights the TIN LAMP without lighting the AMBER crate top (visual must-fix 5), and keeps the crate's daytime top:face ratio by construction (the user's crate note). |
| 3 | **No per-index `emissive(c, on)` mask, no `rowlight`, no over-drive above 100.** | A per-index mask lights every pixel of a colour: the armchair's GLOW eye, the crate top together with the lamp glass, and a split HUD. `rowlight` is a strict subset of the plane. Over-drive doubles flash luminance. Each could still be added later as its own native without breaking anything (section 1.4). |
| 4 | **HUD under a dim backlight, v1 answer:** the HUD dims with the screen. Two things cover it: the guide rule "keep the backlight at 55 or more while text matters", and a player **Floor** pref (section 7). The cart-side fix is phase 2: `light(100)` around the HUD draws. | It is the one honest answer with only one native. The player floor at 55 keeps FROST on VOID at 4.5:1 or better. |
| 5 | **Renderer: minimal's lookup-table shape.** <br>• A CPU-built integer LUT: 16 colours x 101 levels, shown colour plus bloom emission. <br>• Two blur levels at 80x72 and 40x36. <br>• A composite with **4 fetches** and no `pow`: light is gamma-2 (`v*v` / `sqrt`). <br>From lcd: the 1-device-px cell gap and a mild vignette. From emissive: the self-cut. Bloom is screen-blended in light, so it never clips. | Engineering must-fixes 1 and 8 (one source of truth, at most 4 fetches, no shader pow, FX off byte-exact). Visual must-fixes 3 and 6 (bloom only where the preset says, a light keeps its own art, vignette at most 0.30, gap cost at most about 10%). |
| 6 | **Look = a player preset, not cart state.** The FX button becomes a picker: **Off / Crisp / Soft LCD / Warm glow**. Bloom weights per colour are preset data, not contract. | The user judges the look by eye. The cart controls *light*; the player controls the *screen*. A preset only changes uniforms and LUT bytes, never the shader. |
| 7 | **Default preset: Soft LCD**, the user's pick (2026-12-09). | It meets every judge target. Warm glow is the preset nearest today's FX. |

## 1. Cart API

### 1.1 `backlight(level: i64)`: v1, native 40

| | |
|---|---|
| Effect | Sets the screen backlight. Every pixel whose light level is "ambient" shows at `level` percent. That is every pixel until phase 2's `light()` says otherwise. |
| Range | Clamped to 0..100. 100 = today's colours, 0 = black. |
| Units | **Perceptual percent.** Shown sRGB channel = `(c * L + 50) / 100`, in integers, so `backlight(50)` looks half as bright. The same integer table feeds every presenter. |
| Default | 100. No shipped cart calls it, so every shipped frame is unchanged with FX off. |
| Return | void |
| Charge | Nothing beyond the interpreter's per-call cost, like `pal`, `camera` and `zmode`. It writes one byte and has no `Work` object. |
| The last value in a tick wins | The screen has one backlight, read by the host after the tick. Set it once per frame or when the scene changes. |
| `pget`, `pal`, draws | Unchanged. The backlight is never folded into the stored indices. `pal` and `backlight` compose: `pal` picks the index, `backlight` dims what that index shows. |
| Camera | Does not apply. |
| Getter | None. A cart that needs the value keeps it in a global. |

**Lifecycle** (plan 2.13, same rules as the depth state):

| Event | backlight |
|---|---|
| Cold start: first load, `ec_load` with FORCE_COLD, `ec_reset`, crash reboot | reset to 100 by `device_reset` |
| Hot swap (`ec_load` without FORCE_COLD) | **kept**, then `@on_reload` runs |
| Trap, then `ec_resume` | **kept**. The trap and crash screens are DOM overlays, so they stay visible even at backlight 0 |
| Failed compile | untouched (the old program keeps running) |

The guide adds one rule: a hot swap keeps the value, so deleting your `backlight` line leaves the screen dim until Reset. The IDE shows a "backlight N%" chip whenever the shown level has been below 15 for a second (section 7.3).

**Name.** `backlight` is free in every cart, fixture, guide code block, inline test cart and `ide_assist` snippet, and it is not an ext_math name (map section 9).
- Calls resolve to the native before a cart function. So a user's localStorage draft with its own `fn backlight` either fails to compile (different signature) or is silently replaced (same signature).
- Put that in the release note.

```cpp
// console_internal.hpp, Device: display state. The host applies it when the frame is shown, never to fb.
uint8_t disp[16];     // the ec_display() block, section 2: [0] layout 1, [1] backlight 0..100, [2] light plane on, rest 0

// console_device.cpp, device_reset (the static DeviceInit at :69-72 already calls it, so the block is valid before
// the first load and after a failed first compile):
std::memset(d.disp, 0, sizeof d.disp); d.disp[0] = 1; d.disp[1] = 100;

void n_backlight(int64_t level) { g_dev.disp[1] = uint8_t(clampi(level, 0, 100)); }
// register_console_natives:  reg(m, "backlight", &n_backlight, V, {I});      // native 40
```

### 1.2 `light(level: i64)`: phase 2, native 41

| | |
|---|---|
| Effect | Sets the **draw light**: every framebuffer pixel written from now on also stores `level` in a hidden light plane. A pixel with a light level shows at that level whatever the backlight. A pixel with the "ambient" level follows the backlight. |
| Range | `level < 0` means ambient (stored as 255), the default. 0..100 is stored as given. Above 100 is clamped to 100. So `light(100)` means "this is a light", `light(60)` means "half lit", and `light(-1)` means "back to the room". |
| Opt-in | The plane does not exist for a cart until its first `light()` call. That call `memset`s the plane to 255 (ambient), then sets `disp[2] = 1`. Carts that never call it run today's code paths with the same instruction charge; the time cost is one predictable branch per pixel write (about 3 percent of a HOMEFIRE tick, measured). |
| Latching | Light is latched **at write time**, like `palmap`, at all **4** framebuffer store sites: <br>• `fill_screen`'s memset path (:135) and its depth loop (:139); <br>• `plot_cam` (:160); <br>• `n_cls` (:203), which fills the whole plane with the draw light. <br>A pixel the depth test rejects, or a depth-only draw (`zmode` bit 8), writes no colour and keeps its old light. |
| Charge | Nothing beyond the call. The opt-in `memset` happens once per cold start and is not data-dependent. Draw charges are unchanged: the light byte rides on pixel writes that are already counted. |
| Lifecycle | Same as the backlight. A cold start resets the plane to off, the draw light to ambient and the plane to all 255. A hot swap and a trap keep everything. |
| `pget`, goldens | Unchanged. The plane is not hashed into `ec_stat(3)`. `console_run` prints its own FNV (section 3). |

```cpp
uint8_t lp[kFbBytes];   // Device: the light plane, 0..100 or 255 = ambient
uint8_t dl = 255;       // Device: the draw light
void n_light(int64_t level) {
    if (!g_dev.disp[2]) { std::memset(g_dev.lp, 255, sizeof g_dev.lp); g_dev.disp[2] = 1; }
    g_dev.dl = level < 0 ? 255 : uint8_t(std::min<int64_t>(level, 100));
}
// each store site, e.g. plot_cam:   g_dev.fb[i] = g_dev.palmap[col & 15]; if (g_dev.disp[2]) g_dev.lp[i] = g_dev.dl;
// register_console_natives:  reg(m, "light", &n_light, V, {I});              // native 41
```

**Name.** `light` is free as a function, global and const name in every cart, fixture and guide page (map section 9).
- HOMEFIRE has `light_on`, `add_light`, `light_map` and `light_state`, which are different names.
- `light` is a generic word, so the release note must warn about `fn light` in user drafts.
- `lit` and `lamp` are the fallbacks if the user prefers them.

**How HOMEFIRE would use it.** This is not built; the phase 2 row of every preset sheet shows it.
- `draw_room` sets `light(100)` for lit tiles, `light(60)` for half tiles, and `light(-1)` for dark tiles and the sky.
- **Guide rule:** call `light(-1)` before `cls` unless the whole screen should be lit. `cls` fills the plane with the current draw light, so a `light(100)` left over from the HUD makes the next frame's background a light.
- It calls `backlight(30)` at night.
- It draws Wick, the lamp fire and the HUD under `light(100)`.
- `HALF_MAP` and `DARK_MAP` become unnecessary.
- Because a whole sprite scales by one level, the crate's top keeps its daytime ratio to its faces:
  - 2.7-3.0x at backlight 60 and 30 and with the plane (`stats.txt` section 6; 3.1x by day, and 30 loses a little to integer rounding);
  - against 8.2x for the shipped `pal()` night.
- That is the user's first sentence, fixed by construction.
- The plane in the sheets comes from the emissive design's marker-cart groups (`data/home_night_raw.groups.npy`). Those groups reproduce the frame set's fnv `c0daec41`.

### 1.3 What the API does and does not do (say this in the guide)

- `backlight` alone is a **dimmer**. It makes darker shades of the 16 colours and **removes** distinguishable colours: dark steps merge.
  - At 30, the steps VOID-NIGHT, NIGHT-DUSK and DUSK-SLATE are 1.1, 1.4 and 2.2 L* (5.8, 7.2 and 9.1 at 100; 2.5, 4.0 and 5.9 at 60).
  - 11 colours can be told apart at dE 5, against 16 at 100 (judge_visual/range.txt).
  - AMBER, GLOW and SPARK go brown, olive and grey.
  - Use it for fades, dusk, storms and "lights out", not for "more colours".
- **More colour range comes only from mixed levels**, meaning `light()`. A screen with the room at 30 and lights at 100 shows 25 to 28 distinguishable colours, against 16 (same source).
- Neither native is a light *map*. A pool of light is drawn by the cart, by choosing `light()` per draw, as HOMEFIRE's tiles do.

### 1.4 Considered and not proposed (each can be added later as its own native without breaking carts)

| Idea | Why not now |
|---|---|
| `emissive(c, on)` per-index self-lit mask (lcd) | It lights every pixel of that index. The TIN LAMP glass and the crate top are both AMBER, the armchair's GLOW highlight becomes an eye, and the HUD splits. It adds only 2 colours of range. `light()` does the same job per draw. |
| `rowlight(y, h, level)` (lcd) | A subset of `light()`. It only fixes the HUD. |
| `backlight(level, lamps)` (minimal) | Locks the arity for good, and every call must then pass a mask. |
| `glow(c, light, halo)` plus a halo plane (emissive) | 46 KB per frame and 3 natives. Its default (9..14 lit) makes `backlight(30)` not dim the furniture. Halo is preset data here. A later halo bit fits in the plane byte's unused 101..254 range if a cart ever needs per-draw bloom. |
| Over-drive above 100 (lcd) | A cart at 150 doubles the lightning-frame luminance and destroys the flame's art. If wanted later: only for `light()`-lit pixels, as extra LUT rows (never shader `pow`), and capped at 100 in Calm mode (open question 3). |

## 2. ABI: what the host reads

| Export | Phase | Returns |
|---|---|---|
| `const uint8_t* ec_display(void)` | v1 | A 16-byte block owned by the core, stable for the module's life. <br>• [0] layout = 1 <br>• [1] backlight 0..100 <br>• [2] light plane on (0/1; always 0 in v1) <br>• [3..15] 0, reserved |
| `const uint8_t* ec_light_plane(void)` | 2 | `lp`: 23,040 bytes. Read only when `ec_display()[2] == 1`. |

- **Declare and register.** Declare both in `console/core/ember_console.hpp` (2.15 block) and define them in `console_abi.cpp`. Append `_ec_display` (and later `_ec_light_plane`) to `EC_EXPORTS` (CMakeLists.txt:2391) and to plan 2.15. Fix the stale export list at plan :1047, which lacks `_ec_save_count`, in the same edit.
- **ABI version.** `ec_abi_version` stays 1, because an added export does not break an old host.
- **No `ec_stat` selector.** The headless test asserts `ec_stat(14) == 0`. (Since 2026-12-10, 14 and 15 report compiled size and the asserts check 16.)
- **app.js feature-detects** both exports the way `saveCount()` does (app.js:198):

```js
function display() {            // null on an older cached module or a mock without it -> backlight 100, no plane
  if (typeof M._ec_display !== 'function') return null;
  const p = M._ec_display();    // re-read HEAPU8 every frame: memory growth can replace it
  const b = M.HEAPU8.subarray(p, p + 16);
  const plane = (b[2] && typeof M._ec_light_plane === 'function') ? M.HEAPU8.subarray(M._ec_light_plane(), M._ec_light_plane() + 23040) : null;
  return { level: b[1], plane: plane };
}
// frame loop (app.js:1216): renderer.draw(framebuffer(), display());
```

- **`dev/mock_console.js`.** Add `_ec_display` (a default block in the fake heap) and `_ec_light_plane` to its `M`. The `#mock-bl` hash sweeps the level 100 -> 30 -> 100 so the shell can be checked without a real module.

## 3. What stays the same, and `console_run`

- **The framebuffer stays 16 palette indices after `pal()`.** So `pget` (HOMEFIRE's x-ray probes), `ec_stat(3)`, the 7 goldens and the F3 pin `20cdf305` are all unchanged by construction.
- **`console_run --dump` stays palette-exact**, because `frames/dump.py`, `iso/rooms.py` and the frame set recover indices from RGB. The `dump t=.. fnv=..` line is unchanged.
  - When the block is not the default, one extra line follows it: `display t=N bl=L plane=0|1 [lp_fnv=XXXXXXXX]`.
  - No shipped cart sets the block, so every existing dump is byte-identical.
- **New `--dump-lit`** writes the PPM through LUT rows 0..100: the FX-off picture, and the plane when it is on.
  - It is about 20 lines in console_run.cpp, a C++ copy of the row-0 formula.
  - It is checked against the same vectors file as the JS (section 11.4).
  - The core stays index-only.

## 4. The renderer (WebGL1)

> **They changed again on 2027-01-01 (section 19):** three small passes and the window.
> **The passes changed on 2026-12-22 (section 17).** The picture is the same (at most 4 of 255 apart). P1 to P5 below are as they were; P6 (`FS_COMP`) is now
> split into a cells pass, a halo pass and one light window pass. The formula of P6 below is still what the picture means, and `ref.py` still works it out that way.

WebGL1 only, with no extensions.
- **Render targets.** Every framebuffer object is an RGBA8/UNSIGNED_BYTE texture, which WebGL1 guarantees it can render to. NPOT targets use CLAMP_TO_EDGE and no mipmaps.
- **Single source.** `tools/display/display.js` is the reference implementation, a classic ASCII script that render.js lifts whole. `tools/display/ref.py` mirrors it pass by pass, with 8-bit storage at every target.

### 4.1 Textures and passes

| | Target | Size | Fetches per fragment | What |
|---|---|---|---|---|
| upload | `u_idx` LUMINANCE | 160x144 | - | the framebuffer, every frame (as today) |
| upload | `u_lut` RGBA | 16x256 | - | 16 KB. Rebuilt only when the preset, the player floor or the palette changes. **A backlight change is one uniform.** |
| upload | `u_lvl` LUMINANCE | 160x144 | - | phase 2: the light plane, only while it is on |
| P1 emit | A | 80x72 | 8 (12 with the plane) | sqrt(mean of the 4 game pixels' emission squared) |
| P2, P3 | B, then A | 80x72 | 9 | 9-tap Gaussian, H then V, `sig1` -> **level 1** (tight halo) |
| P4, P5 | C, then D | 40x36 | 9 | P4 taps A at 2x2 texel corners (LINEAR = block mean), H; P5 V; `sig2` -> **level 2** (wide glow) |
| P6 composite | canvas | 160s x 144s | **4** (5 with the plane) | LUT colour, cell gap, screen-add bloom with self-cut, vignette |

- **Draws.** 6 draws with 5 FBO binds. With the bloom gain at 0 (the Off preset, or Crisp's `k2 = 0` for P4/P5), the passes it does not need are skipped.
- **Memory.** Four targets come to 57.6 KB.
- **Fallbacks.** If any FBO is incomplete, the composite runs with a 1x1 black bloom texture: the backlight and cells still work. Context loss switches to Canvas2D as today, and restore rebuilds everything.
- **Texture rows.** `t = row / 144` everywhere: frame row 0 is at t = 0 in every texture and FBO.

### 4.2 The LUT: the integer contract

Built on the CPU in JS (render.js), in C++ (`console_run --dump-lit`, row 0 only) and in Python (`ref.py`). All three are byte-equal (section 11).

| Rows | rgb | a |
|---|---|---|
| `r` = 0..100 | shown colour: `(P * eff(r) + 50) / 100`, with `eff(r) = floor + ((100 - floor) * r + 50) / 100` | accept: 255, or `round(255 * (1 - self))` if the index blooms |
| `128 + r` | bloom emission, sqrt-coded light: `min(255, (shown * E + 128) >> 8)`, with `E[i][c] = round(256 * sqrt(w[i] * tint[c]))` (tint only on the fire ramp 8..14) | 255 |

- `P` is the palette byte from `ec_palette_rgba()`.
- `floor` is the player floor pref, 0 by default.
- `w`, `tint` and `self` come from the look preset (section 6).
- Rounding is `floor(x + 0.5)` in every language.
- At level 100 with floor 0, row 100 equals `ec_palette_rgba()` byte for byte, so **FX off at the default is today's picture exactly.**

```js
function effLevel(r, floor) {
  r = Math.max(0, Math.min(100, r | 0)); floor = Math.max(0, Math.min(100, floor | 0));
  return floor + (((100 - floor) * r + 50) / 100 | 0);
}
function buildLut(pal, P, floor, out) {
  out = out || new Uint8Array(16 * 256 * 4);
  out.fill(0);
  for (let i = 3; i < out.length; i += 4) out[i] = 255;
  const E = [], A = [];
  const acc = Math.floor(255 * (1 - P.self) + 0.5);
  for (let i = 0; i < 16; i++) {
    E[i] = [];
    for (let c = 0; c < 3; c++) {
      const t = (i >= 8 && i <= 14) ? P.tint[c] : 1.0;
      E[i][c] = Math.floor(256 * Math.sqrt(P.w[i] * t) + 0.5);
    }
    A[i] = P.w[i] === 0 ? 255 : acc;
  }
  for (let r = 0; r <= 100; r++) {
    const L = effLevel(r, floor || 0);
    for (let i = 0; i < 16; i++) {
      const o = (r * 16 + i) * 4, e = ((128 + r) * 16 + i) * 4;
      for (let c = 0; c < 3; c++) {
        const shown = (pal[i * 4 + c] * L + 50) / 100 | 0;
        out[o + c] = shown;
        out[e + c] = Math.min(255, (shown * E[i][c] + 128) >> 8);
      }
      out[o + 3] = A[i];
    }
  }
  return out;
}
function gauss9(sigma) {                       // [w0, w1, w2, w3, w4], normalised over -4..4
  const w = [];
  let sum = 0;
  for (let k = 0; k < 5; k++) { w[k] = Math.exp(-(k * k) / (2 * sigma * sigma)); sum += k ? 2 * w[k] : w[k]; }
  return w.map(function (x) { return x / sum; });
}
function gapEff(gap, s) { return s < 3 ? 0 : gap * Math.min(1, (11 / 36) * s * s / (2 * s - 1)); }
```

### 4.3 GLSL (pasted from `display.js` by `gen_spec.mjs`)

Shared header and cell lookup:
```glsl
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
const vec2 R = vec2(160.0, 144.0);
uniform sampler2D u_idx, u_lut, u_lvl;
uniform float u_level, u_plane;
float idxAt(vec2 cell) { return floor(texture2D(u_idx, (cell + 0.5) / R).r * 255.0 + 0.5); }
float levelAt(vec2 cell) {
  if (u_plane < 0.5) return u_level;
  float l = floor(texture2D(u_lvl, (cell + 0.5) / R).r * 255.0 + 0.5);
  return l > 100.5 ? u_level : l;
}
vec4 lut(float i, float row) { return texture2D(u_lut, vec2((i + 0.5) / 16.0, (row + 0.5) / 256.0)); }
```
Vertex shader, for every pass:
```glsl
attribute vec2 a_pos; void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }
```
P1 emit:
```glsl
// (header + cell lookup above)
vec3 em(vec2 c) { vec3 e = lut(idxAt(c), 128.0 + levelAt(c)).rgb; return e * e; }
void main() {
  vec2 g = floor(gl_FragCoord.xy) * 2.0;
  vec3 s = em(g) + em(g + vec2(1.0, 0.0)) + em(g + vec2(0.0, 1.0)) + em(g + vec2(1.0, 1.0));
  gl_FragColor = vec4(sqrt(0.25 * s), 1.0);
}
```
P2..P5 blur. The weights come from `gauss9(sigma)`. `u_off` is `(1/80, 0)`, `(0, 1/72)`, `(2/80, 0)` or `(0, 1/36)`:
```glsl
// (header above)
uniform sampler2D u_tex;
uniform vec2 u_dst, u_off;
uniform float u_w0;
uniform vec4 u_w;
vec3 tap(vec2 uv) { vec3 t = texture2D(u_tex, uv).rgb; return t * t; }
void main() {
  vec2 uv = gl_FragCoord.xy / u_dst;
  vec3 s = u_w0 * tap(uv)
         + u_w.x * (tap(uv + u_off) + tap(uv - u_off))
         + u_w.y * (tap(uv + 2.0 * u_off) + tap(uv - 2.0 * u_off))
         + u_w.z * (tap(uv + 3.0 * u_off) + tap(uv - 3.0 * u_off))
         + u_w.w * (tap(uv + 4.0 * u_off) + tap(uv - 4.0 * u_off));
  gl_FragColor = vec4(sqrt(s), 1.0);
}
```
P6 composite. `u_gap = gapEff(gap, s)`, which is 0 below 3x and scaled so the mean cost of the gap is the same at every scale:
```glsl
// (header + cell lookup above)
uniform sampler2D u_b1, u_b2;
uniform float u_s, u_h, u_fx, u_gap, u_k1, u_k2, u_vig;
void main() {
  vec2 dp = vec2(gl_FragCoord.x, u_h - gl_FragCoord.y);
  vec2 gp = dp / u_s;
  vec2 cell = floor(gp);
  vec4 base = lut(idxAt(cell), levelAt(cell));
  if (u_fx < 0.5) { gl_FragColor = vec4(base.rgb, 1.0); return; }
  vec3 c = base.rgb * base.rgb;
  vec2 k = floor(dp) - cell * u_s;
  c *= (k.x < 0.5 ? 1.0 - u_gap : 1.0) * (k.y < 0.5 ? 1.0 - u_gap : 1.0);
  vec2 uv = gp / R;
  vec3 b1 = texture2D(u_b1, uv).rgb, b2 = texture2D(u_b2, uv).rgb;
  vec3 b = min((u_k1 * b1 * b1 + u_k2 * b2 * b2) * base.a, 1.0);
  c = 1.0 - (1.0 - c) * (1.0 - b);
  vec2 d = uv - 0.5;
  c *= 1.0 - u_vig * dot(d, d);
  gl_FragColor = vec4(sqrt(c), 1.0);
}
```

### 4.4 Notes

- **Light model.** Displayed values are treated as gamma-2 light: decode is `v*v`, encode is `sqrt`. So the bloom adds like light, stays saturated, and the composite needs no `pow`.
  - With bloom at 0, the result is exactly the sRGB value times `sqrt(1 - gap)` on gap pixels and `sqrt(1 - vig * d.d)` for the vignette.
  - The bloom targets store sqrt-coded light, which gives no visible banding at backlight 30.
- **Screen blend in light** (`1 - (1 - c)(1 - b)`). It cannot clip or shift hue, so no tone map, HDR or float targets are needed.
- **Bloom follows the backlight**, because it is taken from the shown (dimmed) colour. There is no ADAPT, so bloom never grows as the screen dims (visual must-fix 6). A `light(100)` pixel keeps its full bloom in a dark room.
- **Self-cut.** A pixel whose own colour blooms takes only `1 - self` of the halo. So the flame's FLAME, BLAZE and AMBER pixels keep their art (visual must-fix 3: LAST EMBER flame dE 4.2 in Soft against 19.7 today).
- **Cell gap.** The first device row and column of each game pixel is darkened by `gapEff(gap, s)`. This is lcd's placement, the same as today's grid. It is scaled by `min(1, (11/36) s^2 / (2s - 1))`, so 3x and 4x phones do not get a heavier screen door than 6x, and it is off below 3x. Bloom is added after the gap, so light fills the seams around a light source.
- **Precision.**
  - The LUT and FX off are exact on any GPU, because they are texture lookups.
  - The `highp` guard stays. `floor(gl_FragCoord / s)` on fp16-only GPUs is today's risk 21, unchanged.

## 5. Canvas2D fallback

Used for `#no-webgl`, a lost context, and browsers without WebGL.

- **Colours, byte-exact with GL FX off.**
  - Build `lut32 = Uint32Array(101 * 16)` from LUT rows 0..100 (`r | g<<8 | b<<16 | 0xff<<24`).
  - The draw loop becomes `px32[i] = lut32[L * 16 + fb[i]]`, with `L = bl`. In phase 2 it is `L = lvl[i] > 100 ? bl : lvl[i]`.
  - Same cost as today's loop, so the backlight and the plane work without WebGL.
- **Cell gap.** A canvas (`.fx-grid`) of `160s x 144s` device pixels, given the same CSS box as the screen canvas and stacked over it.
  - It is drawn only when the size or the look changes: a 1 px line on the first device column and row of each game pixel, in black at alpha `1 - sqrt(1 - gapEff)`. That is the same sRGB factor as GL, and a crossing takes both, as in the shader.
  - Not CSS gradients: a gradient lattice is laid out apart from the canvas, so when the browser maps the canvas box to something other than exactly `160s` device px (DevTools' emulated pixel ratio does: 1122 px at dpr 3, cells 7 or 8 px), the lattice drifts off the cells. A canvas with the same box is mapped the same way.
  - The vignette stays in CSS on `#fxOverlay`: `radial-gradient(ellipse, transparent 40%, rgba(0,0,0, 1 - sqrt(1 - vig/2)) 100%)`.
  - The old 18% scanline goes.
- **Bloom: none in phase 1** (2D is the robustness path).
- **Phase 3 bloom, optional:**
  - Run P1..P5 on the CPU with Float32Arrays (5,760 + 1,440 texels), then `putImageData` into an 80x72 canvas stacked over the screen with `image-rendering: auto; mix-blend-mode: screen`.
  - Skip it when the emission rows are all 0.
  - About 0.3-0.6 ms of JS (estimate).
  - **Never** a per-frame CSS `filter: blur()` on a full-size layer (engineering must-fix 9).

## 6. Look presets

The presets are player data in `presets.json`, the single source for `ref.py`, `display.js`, the proto page and the sheets. A preset changes only uniforms and LUT bytes.

```json
{
  "_doc": "Look presets for the Ember Pocket display (SPEC.md section 6). Single source: ref.py, display.js, proto/index.html and the sheets all read this file. w = bloom weight per palette index (0..1, linear light), tint = halo filter for the fire ramp 8..14, self = share of the halo removed on a pixel whose own colour blooms, sig1/sig2 = blur sigma in 80x72 / 40x36 texels, k1/k2 = bloom gain per level (linear light), gap = linear darkening of the first device row and column of each cell (off below scale 3), vig = vignette strength.",
  "order": ["crisp", "soft", "glow"],
  "default": "soft",
  "presets": {
    "crisp": {"label": "Crisp", "w": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.12, 0.6, 0], "tint": [1.0, 0.8, 0.5], "self": 0.8, "sig1": 0.9, "sig2": 1.2, "k1": 1.0, "k2": 0.0, "gap": 0.0, "vig": 0.0},
    "soft": {"label": "Soft LCD", "w": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.015, 0.03, 0.06, 0.14, 1.0, 0], "tint": [1.0, 0.8, 0.5], "self": 0.6, "sig1": 1.0, "sig2": 1.5, "k1": 1.3, "k2": 0.7, "gap": 0.24, "vig": 0.25},
    "glow": {"label": "Warm glow", "w": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0.08, 0.2, 0.32, 0.35, 0.45, 1.0, 0], "tint": [1.0, 0.8, 0.5], "self": 0.5, "sig1": 1.0, "sig2": 1.6, "k1": 1.4, "k2": 0.8, "gap": 0.3, "vig": 0.3}
  }
}
```

| Preset | Character | Cell gap | Vignette | What blooms | Self-cut | Halo size |
|---|---|---|---|---|---|---|
| **Crisp** | Clean pixels with a tight spark halo; nearly the plain palette. For people who want art, not glass. | none | none | SPARK 0.6, GLOW 0.12 | 0.8 | tight only (level 2 off) |
| **Soft LCD** (proposed default) | A gentle LCD grid; soft round halos only around real lights (SPARK, and GLOW low). The fire-coloured furniture no longer glows. | 0.24 (about 7% mean cost at 6x) | 0.25 | SPARK 1, GLOW 0.14, faint AMBER 0.06 / BLAZE 0.03 / FLAME 0.015 | 0.6 | tight 2 game px + wide 6 game px |
| **Warm glow** | Nearest today's FX: the whole fire ramp glows, but round and smooth instead of today's plus-shaped blocks, with today's darker grid. | 0.30 | 0.30 | EMBER 0.08 .. SPARK 1 (whole fire ramp) | 0.5 | tight + wide |
| Off | The LUT picture: plain pixels, backlight applied, byte-exact with Canvas2D and `--dump-lit` | | | | | |

Sheets (all at a true 6x, 1:1, nearest; nothing resampled):
- `sheet_crisp.png`, `sheet_soft.png` and `sheet_glow.png`, each showing nine frames:
  - HOMEFIRE day, dusk and night (unchanged cart);
  - `home_night_raw` at backlight 100, 60 and 30;
  - raw at 30 plus the phase 2 light plane;
  - LAST EMBER;
  - HELLO.
- `looks_compare.png`: today's FX against each preset, on the same frames as 88x72 crops.
- Every tile is also in `renders/KEY__LOOK.png`.

### 6.1 Measurements (`python3 ref.py --stats`, s = 6)

```
1. whole-frame mean relative luminance, and as a ratio of today's FX (backlight 100)
  home_day           plain 0.0454 (x1.00)  today 0.0456 (x1.00)  crisp 0.0456 (x1.00)  soft 0.0415 (x0.91)  glow 0.0451 (x0.99)
  home_dusk          plain 0.0421 (x1.00)  today 0.0423 (x1.00)  crisp 0.0423 (x1.00)  soft 0.0384 (x0.91)  glow 0.0419 (x0.99)
  home_night         plain 0.0314 (x0.98)  today 0.0319 (x1.00)  crisp 0.0316 (x0.99)  soft 0.0288 (x0.90)  glow 0.0320 (x1.00)
  home_night_t3000   plain 0.0324 (x0.99)  today 0.0326 (x1.00)  crisp 0.0326 (x1.00)  soft 0.0297 (x0.91)  glow 0.0328 (x1.01)
  home_night_raw     plain 0.0405 (x0.97)  today 0.0419 (x1.00)  crisp 0.0407 (x0.97)  soft 0.0371 (x0.89)  glow 0.0408 (x0.97)
  last_ember_a       plain 0.0261 (x1.36)  today 0.0192 (x1.00)  crisp 0.0262 (x1.36)  soft 0.0232 (x1.21)  glow 0.0234 (x1.22)
  last_ember_b       plain 0.0249 (x1.40)  today 0.0177 (x1.00)  crisp 0.0249 (x1.41)  soft 0.0220 (x1.25)  glow 0.0219 (x1.24)
  last_ember_flash   plain 0.0826 (x1.51)  today 0.0548 (x1.00)  crisp 0.0827 (x1.51)  soft 0.0720 (x1.31)  glow 0.0703 (x1.28)
  last_ember_hit     plain 0.0275 (x1.46)  today 0.0189 (x1.00)  crisp 0.0275 (x1.46)  soft 0.0242 (x1.28)  glow 0.0238 (x1.26)
  hello              plain 0.0283 (x1.45)  today 0.0196 (x1.00)  crisp 0.0283 (x1.45)  soft 0.0249 (x1.27)  glow 0.0250 (x1.28)

2. HOMEFIRE room centre (x 44..116, y 34..96), mean luminance as a ratio of today / of plain
  home_day           crisp x0.85/x1.00  soft x0.78/x0.92  glow x0.85/x1.00
  home_dusk          crisp x0.82/x1.00  soft x0.76/x0.93  glow x0.83/x1.01
  home_night         crisp x0.82/x1.00  soft x0.76/x0.93  glow x0.83/x1.02
  home_night_t3000   crisp x0.83/x1.00  soft x0.77/x0.93  glow x0.83/x1.01

3. LAST EMBER flash step: Y(flash) - Y(b); target <= the plain step
  plain  step 0.0578  (x1.00 of plain)
  today  step 0.0371  (x0.64 of plain)
  crisp  step 0.0578  (x1.00 of plain)
  soft   step 0.0499  (x0.86 of plain)
  glow   step 0.0484  (x0.84 of plain)

4. HOMEFIRE HUD (home_night): needs bars cell-mean, dark background next to the bars (halo spill; target <= 0.03), FROST clock cell-mean
  plain  bars 0.781  spill 0.0044  clock 0.776
  today  bars 0.824  spill 0.0132  clock 0.393
  crisp  bars 0.781  spill 0.0173  clock 0.776
  soft   bars 0.656  spill 0.0275  clock 0.642
  glow   bars 0.642  spill 0.0877  clock 0.614

5. hero sprites at backlight 100: Lab error of cell centres vs plain and the share of internal L* contrast kept (targets dE <= 7, kept >= 0.9)
  LE flame     today dE 19.7 kept 0.97  |  crisp dE  2.4 kept 0.97  |  soft dE  4.2 kept 0.93  |  glow dE  6.6 kept 0.89
  HELLO spark  today dE 20.2 kept 0.23  |  crisp dE  0.4 kept 1.00  |  soft dE  1.4 kept 0.94  |  glow dE  2.2 kept 0.91
  HOME Wick    today dE 28.1 kept 0.95  |  crisp dE  0.3 kept 0.99  |  soft dE  1.1 kept 0.97  |  glow dE  3.7 kept 0.93

6. crate top : left face luminance ratio (cell centres); day 3.13 plain
  home_day           plain 3.08  today 3.21  crisp 3.08  soft 3.06  glow 2.92
  home_night         plain 8.16  today 7.01  crisp 8.16  soft 7.74  glow 6.92
  home_night_t3000   plain 4.33  today 9.25  crisp 4.33  soft 4.16  glow 3.30
  home_night_raw     crisp: raw@60 3.00  raw@30 2.71  raw@30+light 3.00
  home_night_raw     soft: raw@60 3.00  raw@30 2.71  raw@30+light 3.01
  home_night_raw     glow: raw@60 2.91  raw@30 2.65  raw@30+light 2.86
```

### 6.2 Exactly what changes for the shipped carts (Soft LCD default; the other presets in brackets)

**LAST EMBER**
- **Brightness.** The whole frame is about 1.21-1.31x today's FX: Crisp 1.36-1.51, Warm 1.22-1.28.
  - It is brighter because today's 0.6 vignette, 0.82 grid and scanlines go.
  - The scanlines are dropped in every preset.
- **The flame** keeps its pixel art: dE 4.2 against plain, with 0.93 of its contrast kept, against today's 19.7.
  - It gets a round, warm white-hot halo instead of today's blocky plus-shaped fringe.
- **Small things.** The "+50" popup and the trailing sparks are AMBER/BLAZE, so they no longer get a halo (Warm glow keeps one).
- **The SNUFFED OUT heading** (`last_ember_t1800`, `extra_snuffed.png`) keeps its letters: dE 0.6 against plain, against today's 14.5.
  - Soft and Crisp lose today's red fringe: the panel around it is at 0.0062 and 0.0059 mean luminance, against plain 0.0059 and today 0.0099.
  - Warm glow puts a soft red haze around it instead (0.0148), because FLAME has weight 0.2 there.
- **Lightning and hit flashes do not bloom** in any preset: SLATE, MIST and CINDER have weight 0. Their size against the plain FX-off step:

  | Look | Flash step vs plain |
  |---|---|
  | Today's FX | 0.64x |
  | Soft LCD | 0.86x |
  | Warm glow | 0.84x |
  | Crisp | 1.00x |

  - All are at or below the plain step (engineering must-fix 4).
  - The step is larger than today's only because today's vignette darkens everything.

**HOMEFIRE**
- **Furniture.** The fire-coloured furniture no longer glows (crate, workbench, cot, armchair, rug). Today's shader blooms every index 9..14.
- **Brightness.**
  - The room centre is 0.76-0.78x today's light, which is 0.93x plain and about 10% darker to the eye.
  - The whole frame is 0.89-0.91x.
  - Warm glow: 0.83-0.85x and 0.97-1.01x. Crisp: 0.82-0.85x and 0.97-1.00x.
- **The crate at night** is not made worse by the renderer.
  - Top:left ratio in the shipped night frame: plain 8.2, today 7.0, Soft 7.7, Crisp 8.2, Warm glow 6.9.
  - In the F3 frame, today's glow makes it 9.3 against plain 4.3. Soft gives 4.2 and Warm glow 3.3.
  - The real fix is cart work: `HALF_MAP`/`DARK_MAP` keep AMBER above its faces. **Land the crate fix before any preset that blooms AMBER visibly becomes the default** (Warm glow does; Soft barely does: AMBER 0.06).
- **HUD.**
  - The FROST clock keeps 0.83 of its plain brightness (cell mean 0.642 against plain 0.776), against today's 0.51 (0.393).
  - The needs bars get a faint halo: spill 0.028 beside the bars, against today's 0.013 and the target of 0.03 or less.
  - In Warm glow the bars haze, with spill 0.088.
- **Wick** stays crisp: dE 1.1, against today's 28.1.

**HELLO:** the spark gets a soft round halo instead of today's cross, and the text and status bar stay crisp.

**What does not change anywhere:** FX off at backlight 100 (today's palette, byte for byte), every stored index, `pget`, the goldens and the F3 pin.

## 7. Player settings (host prefs, never visible to the cart)

### 7.1 Prefs (`K_PREFS`, app.js:125, saved next to `fx`)

| Pref | Values (default) | Effect |
|---|---|---|
| `screen` | `off` / `crisp` / `soft` / `glow` (`soft`) | **Replaces the FX toggle.** The `#btnFx` button cycles through the values or opens a 4-way popover. <br>• Migration: an old `fx: false` becomes `off`, and `fx: true` becomes the default. <br>• The backlight and plane apply in **every** value, because they are game content. <br>• `off` skips P1..P5. |
| `floor` | off / 40 / 55 "readable" / 70 (off) | An affine lift folded into the LUT: `eff = floor + (100 - floor) * level / 100`. <br>• Cart fades stay smooth, and a cart's 0 shows at the floor. <br>• 55 keeps FROST on VOID at 4.5:1 or better. |
| `calm` | on/off (on when `prefers-reduced-motion: reduce`) | The three Calm limits in 7.2. |

### 7.2 Calm limits

All three count frames, not wall-clock time, so they are deterministic (engineering must-fix 5).
1. **Slew.** The shown ambient level moves toward the cart's level by at most 8 per presented frame, so a 0-to-100 swing takes 13 frames.
2. **Bloom.** Bloom gain is halved. This is the `glow` factor in `EPD.create().draw(st)` (`k1` and `k2` are multiplied by it), which the tuning page exposes as its "glow" slider: 1.0 normally, 0.5 in Calm. It is not a separate player pref.
3. **Rising-flash limiter.**
   - Take a 16-bin histogram of the framebuffer (one pass over 23 KB, about 25 us) times row-0 luminance to get the frame's mean luminance `Y`.
   - If `Y` rises more than 0.015 above the last shown mean, apply the gain `(Yprev + 0.015) / Y` (2D: folded into `lut32`).
   - **Not in the prototype (now it is).** `tools/display/display.js` carries `u_gain` since this was built, so the 4.3 GLSL pasted above predates it; display.js is the source. The pasted GLSL has no gain. It enters as one `uniform float u_gain` that multiplies the light-space result in P6 before the final `sqrt`, and the FX-off branch (which returns the LUT colour early) multiplies by `sqrt(u_gain)`. At 1.0 both are exact no-ops, so FX off stays byte-exact outside Calm.
   - The gain recovers at the same rate.
   - It also softens LAST EMBER's existing `cls(SLATE)` strobe and `cls(CINDER)` hit, which nothing limits today.

Dumps and tests always read the cart's value, never the slewed one. With Calm off, a cart's hard cuts stay hard.

### 7.3 IDE

- **Status chip.** "backlight N%" appears when the shown level has been below 15 for more than one second; the Reset button restores 100. With the plane on, it reads "backlight N% + light".
- **Cheat-sheet tip** (app.js `buildCheatSheet`, next to the depth tip at :1510): `backlight(60)` dims the whole screen; 100 is normal; a hot swap keeps it; Reset restores it.

### 7.4 Battery

Redraw only on change. Skip the GPU work when these are all unchanged: the framebuffer bytes (a 23 KB compare, about 10 us), the level, the plane, the prefs and the size. Today the renderer draws about 60 times a second even while paused.

## 8. Performance budget

Counted per frame. "Fetches" are texture fetches; each dependent LUT read counts once.

| | Today (FX on) | New (Soft or Warm) |
|---|---|---|
| Full-res fetches per fragment | 18 | **4** (5 with the plane) |
| Full-res fetches at s = 6 / 7 | 14.9 M / 20.3 M | 3.3 M / 4.5 M |
| Low-res passes | none | 5 draws, 20,160 fragments, about 0.18 M fetches |
| Draws / FBO binds | 1 / 0 | 6 / 5 |
| ALU per full-res fragment | 8 branches + `sin` | 1 `sqrt(vec3)`, about 25 flops, **no `pow`** |
| GPU memory | 23 KB | +16 KB LUT, +57.6 KB targets, +23 KB plane |
| CPU per frame | 23 KB upload | the same; plus 23 KB plane upload only while the plane is on; LUT rebuild only on a preset or floor change; 25 us histogram only in Calm mode |

**Proxy measurement.**
- **Rig.** SwiftShader, a CPU rasteriser, in headless Chrome, rendering `home_night`.
- **Method.** Each value is the mean of 40 draws, each forced to finish with a 1-px `readPixels` (`gl/timing.txt`).
- **Not a phone.** It shows relative cost only.

```
run 1 (ms per draw, mean of 40; each line: today, soft, glow, no-glow, today, soft)
s=3  today 2.90  soft 2.62  glow 2.98  noglow 1.66  today 2.96  soft 2.63
s=4  today 4.72  soft 4.01  glow 4.07  noglow 2.93  today 4.73  soft 3.94
s=6  today 9.96  soft 6.91  glow 6.96  noglow 5.26  today 9.82  soft 7.11
s=7  today 13.87  soft 9.37  glow 9.93  noglow 7.22  today 13.95  soft 9.02
run 2
s=3  today 5.93  soft 12.29  glow 12.78  noglow 3.58  today 6.42  soft 20.68
s=4  today 8.42  soft 26.36  glow 25.77  noglow 4.28  today 9.69  soft 30.09
s=6  today 17.99  soft 31.95  glow 26.72  noglow 10.17  today 21.41  soft 23.61
s=7  today 28.87  soft 34.92  glow 30.41  noglow 14.60  today 28.47  soft 27.65
```

- **Reading: inconclusive.**
  - Run 1, on a quiet machine: parity with today at 3x, about 30% cheaper at 6x and 7x, and about 45% cheaper with bloom off.
  - Run 2 was taken while a parallel build held the load average near 20. It inverts the order (the new pipeline is 1.0-3x slower than today), and its repeats disagree with each other by up to 70%.
  - An earlier design round's SwiftShader timing also disagreed with run 1 at 3x.
  - So 3x parity is **not settled**. Treat SwiftShader as a smoke test and the phone profile below as the gate.
- **Budget.** At most 2 ms of GPU time per frame at 7x on a low-end phone (Mali-G52 / Adreno 506 class), and no slower than today at 3x.
  - This is **unmeasured** on a phone. Profile one low-end Android phone at 3x and 7x before shipping (plan 5.5).
- **Automatic ladder.** It learns the screen's own rate. `render.js` `createLadder` is a pure state machine fed one
  presented frame's interval at a time; `display_lut_test.cjs` drives it with traces and `page_check.mjs` checks it on
  the real page.
  - **Levels.** 0 the full look, 1 without level 2 (`k2 = 0`, which skips P4/P5), 2 without the bloom. A level that
    changes nothing is skipped (Crisp has `k2 = 0`, so its levels are 0 and 2). Off has no ladder.
  - **What counts.** A frame's interval is the one that follows it, up to the next rAF (a slow GPU delays the next
    rAF). Frames that were not presented (redraw on change) and intervals over 250 ms (stalls, a hidden tab) are not
    counted and break no window.
  - **Window statistic.** Every decision below (watch, trial, refine, probe, and "the level's last mean") uses the
    trimmed mean of its 30 counted intervals: up to 3 of the largest are dropped, and only an interval over 2.5 x the
    window's median (the mean of the 15th and 16th smallest) counts as a hitch and may be dropped; the rest are averaged.
    So one hitch, or up to three in a window, can neither start nor decide anything, but a double vsync (33.3 ms at
    60 Hz, under 2.5 x 16.7 = 41.7 ms) is a frame like any other. A plain "drop the 3 largest" would also drop the
    doubles of a steady pipelined GPU just over the budget (1 frame in 4 doubled, a GPU of about 20.5 to 21.5 ms) and
    never start a trial for it.
  - **Warm-up.** After every reset (page load, preset change, scale, size or context change) the first 60 counted
    intervals go to no window, and no clock counts them. A cold page load has an interval of 130 to 250 ms in its
    first frames (headless Chrome with SwiftShader: all 12 loads recorded for this change), which the previous rule took
    for a slow GPU.
  - **Watch.** The trimmed mean of the last 30 counted intervals. A learned floor F starts at 0, and the threshold is
    T = max(20 ms, 1.25 x F). A mean over T starts a trial unless a back-off wait runs. No trial starts at the cheapest
    level (step-up probes do start there), and none starts after `GIVEUP` = 3 failed trials in a row (see Trial). Only a
    failed trial raises F. F decays slowly: every 30 counted intervals in watch is a block (non-overlapping, same
    trimmed mean), and when the last `DECAY_N` = 10 blocks are all below F / 1.25, F becomes the **median** of them (the
    mean of the 5th and 6th smallest), so one block that straddles the end of a slowdown cannot leave a high floor. CPU
    jank near F never decays it, a false floor from a passing slowdown is forgotten after about 300 to 330 fast
    intervals (`DECAY_N` x 30, plus the block that straddles the slowdown), and a true 30 Hz screen (no block below
    26.6 ms) keeps its floor. A level change clears the blocks.
  - **Trial (A/B/A).** The window that starts a trial was chosen because it was slow, so it is biased high and is no
    yardstick. The trial goes straight to the cheapest level (2, bloom off) for 30 counted intervals -> b. Then the
    **check**: back at the level the trial started from for 30 counted intervals -> c, a fresh window nobody selected.
    The cheaper level is kept when b <= c - max(`MARGIN_MS`, `MARGIN_X` x c), `MARGIN_MS` = 2.5 ms and `MARGIN_X` = 0.15,
    i.e. a cheaper level must beat the start level by 2.5 ms or 15% of c, whichever is more: then the GPU was the limit
    and the ladder refines (or stays at the cheapest level), and the step-up clock starts. The v3.1 clauses "b <= 0.8 x
    the selected window" and "b < 18 ms" are gone. Otherwise the display or the page was: the start level stays,
    F = max(F, c) so that cadence never starts a trial again (a 60 to 30 Hz drop learns 33.3 ms in one trial), and no
    trial starts for 600 counted frames, doubling on each failed trial (the cap is 9600). **Give up:** the ladder counts
    the failed trials in a row (`failedRun`; a kept trial or any reset sets it to 0). After `GIVEUP` = 3 in a row no further
    trial starts until a reset (a preset, scale, size or context change) or a **forgive**; `status().resting` says so.
    Step-up probes still run. So a steady 24, 30 or 48 Hz display with cheap GPU work tries once and stays at full quality.
    The look changes a page that keeps failing trials can cost: each failed trial is 2 changes, so 6 for the three that
    end in a give-up; a trial kept by chance costs 3 more and zeroes the count, which allows 3 more failures (6 more
    changes), and each forgive (below) allows 3 more failed trials the same way. Failed step-up probes are not counted by `failedRun`
    (a ladder that rests at a reduced level still probes upward: each failed probe is 2 changes, the clock doubling from
    1800 to 14400 counted frames, so up to about 15 probes an hour at 60 Hz once doubled). So there is no per-session bound. It is
    what the M3 bursty rows measure (7.7 changes per hour on the worst of the three rows) and what the back-off paces (600 counted frames
    after the first failure, doubling to 9600). A trial costs 60 counted frames and two look changes
    (three when kept).
  - **Refine** (only when level 1 lies between the start level and 2). Level 1 for 30 counted intervals, kept if their
    mean is <= 1.1 x b (the trial's mean) or under 18 ms, else back to 2.
  - **Step-up probes.** Below level 0, every 1800 counted frames, one level up for 30 counted intervals, kept if their
    mean is <= max(18 ms, 1.15 x the level's last 30-interval mean), else back down. The clock starts when a trial is
    kept and restarts after a kept step; it doubles after each failed probe up to 14400. Level 0 stops the probes. A
    kept step that returns to level 0 also starts the current back-off wait (not doubled), so a trial cannot follow it
    at once. Neither wait shortens after a success.
  - **Resets** to the start (level 0, F = 0, no waits, a new warm-up): a preset change, a change of the scale or the canvas size, a
    WebGL context loss or restore. The floor, Calm and a relayout at the same size do not, and a cart switch does not reset it either.
  - **Forgive.** `forgive(reason)` sets `failedRun` to 0 and changes nothing else (not F, not the back-off wait, not the
    level, not a counter), so the ladder may try again once the wait is over. The page calls it on two events and
    `status().forgave` reports the last reason (`cart` or `visible`, kept across resets): (a) a cart is loaded, cold or
    by switching carts (`coldLoadCart` in `app.js`, one line; a hot swap of edited source does not), because the CPU
    profile may differ; (b) the page becomes visible again after being hidden (`render.js` listens to
    `visibilitychange`), because a GPU load that came from outside the page (heat, another app) may have passed or
    arrived while the tab was away. Why only these: the console's GPU work is the same for every cart (fixed
    post-process passes over a fixed framebuffer) and changes only with the size, the scale, the look or the context,
    which already reset the ladder; so after giving up, the reasons to try again are a changed CPU profile or a change
    outside the page.
    `renderer.status().ladder` reports the level, the state (`watch`, `trial`, `check`, `refine`, `probe`, or `off`), F, T,
    the means (`trialMean` = b, `checkMean` = c), the waits, the counts, `failedRun`, `resting` and `forgave`.
  - **Acceptance matrix (rule v4.2: `MARGIN_MS` 2.5, `MARGIN_X` 0.15, `DECAY_N` 10, `GIVEUP` 3, two forgives).** Simulators
    in the verification notes, 60 Hz unless noted, 1 h = 216000 frames, the same simulators, seeds and session lengths for
    every version. v1 = 9eedb00, v2 = aecbda2, v3.1 = d77ce0c, v4 = e18551b, v4.1 = 1110688 (v4 with the decay to the median
    and the give-up after 4), v4.2 = v4.1 with `GIVEUP` 3 and the forgive on a cart load and a visibility return. **Every
    row passes** (v4.1 failed the two bursty q = 0.5 rows of M3). M6 passes except one cell, gpuq4 after a false floor at
    20.5 ms with sd 0, which no version passes: it is a known gap (below), not a pass.

    | Row | Limit | v4.2 | v4.1 | v4 | v3.1 | v2 | v1 | Verdict |
    |---|---|---|---|---|---|---|---|---|
    | M1 cold loads: 15 recorded traces (the committed quiet x3 and loaded x3, the recorded quiet x3, loaded2 x3, and 3 page_check cold loads), not the 6-busy-loop pair (`loaded.json` = `loaded6.json`, 3 traces) | no trial | 0 of 15 tried | 0 of 15 | 0 of 15 | 0 of 15 | 15 of 15 | 0 | pass (the busy-loop pair: 2 of 3 start a trial at 301 and 325 in v4.2, v4.1, v4 and v3.1) |
    | M2 regular 1 in 3, 4, 5 double vsync (jitter 0 and 1) | end reduced | 6 of 6 at level 2 (12 changes; 90, 68, 54 slow frames) | same | same | 6 of 6 | 6 of 6 | 0 | pass |
    | M2 closed-loop pipelined GPU 20.5-25 ms, sd 0 / 0.5 / 1 / 2, 5 seeds, cold start | every run reduced | 24 of 24 cells | 24 of 24 | 24 of 24 | 24 of 24 | 24 of 24 | 0 of 24 | pass |
    | M2 flat bloom / level 1 enough / slow at 5000 / Crisp | level 2 / 1 / right level / 2 | 2 / 1 / 2 / 2 | same | same | same | same | 0 / 1 / 0 / 2 | pass |
    | M2 19 ms bimodal, seed 777 | <= 17 changes in 36000 | 4 (ends at level 0) | 4 | 4 | 11 | 17 | 0 | pass |
    | M3 i.i.d. doubles, 1 h x 20 seeds: soft p = 0.03 (onset), 0.05-0.22 (8 rows), crisp p = 0.1, 0.15, 0.2, soft without jitter p = 0.1, 0.15, 0.2 (15 rows) | reduced <= 2%, <= 8 changes/h | 0.0-0.4%, 2.1-6.0 | 0.0-0.4%, 2.1-7.2 | 0.0-0.4%, 2.1-7.8 | 1.4-25%, 12.5-85.5 | 0.1-5.6%, 2.4-15.6 | 0 | pass |
    | M3 bursty (Markov doubles, soft) p .15 q .3 / p .15 q .5 / p .2 q .5 | same | 0.1% 5.8 / 0.4% 7.5 / 1.0% 7.7 | 0.1% 7.2 / 0.7% 10.7 / 1.1% 9.9 | 0.4% 11.1 / 2.1% 29.7 / 2.4% 21.1 | 10.3% 68 / 26% 74 / 8% 66 | 1.9% 8.7 / 10.6% 21 / 6.0% 9.6 | 0 | pass (v4.1 failed the q = 0.5 rows on changes) |
    | M4 bootstrapped loaded recording, 1 h x 20 | reduced <= 10%, <= 10 changes/h | 0.04%, 6.0 (3.0 failed trials) | 0.1%, 7.7 (3.9) | 0.1%, 12.0 (6.0) | 86.9%, 133.8 | 51.5%, 47.7 | 0 | pass |
    | M5 24, 30, 48 Hz; 60 -> 30 Hz; 60, 90, 120 Hz and uncapped (200000 frames) | one trial then none; one; none | 1 / 1 / 1; 1; 0 | same | same | same | 1 / 1 / 1; 2; 0 | 24 trials each; 0 | pass |
    | M6 false floor then a real GPU slowdown: scen4 (2 scenarios), sens4 (4), gpuq4 after a false floor (24 cells), the 6 traces of `m5x.cjs` | end reduced | 2 of 2; 4 of 4; 23 of 24; 6 of 6 | same | 2; 4; 23; 5 of 6 | 2; 4; 23; 6 of 6 | 0; 0; 0; 1 of 6 | 0 | pass except the gpuq4 cell 20.5 ms, sd 0 (gap) |
    | M6 d77ce0c's three false-floor traces (13a, 13b, 13c; 36000 frames) | end reduced | 13a level 2, 13b level 2, 13c level 1 | same | 2, 2, **0** | 2, 2, 1 | 0, 2, 0 | 0, 0, 0 | pass (v4 missed 13c: F decayed to the largest block, 22.2 ms, so T = 27.8) |
    | M7 recurring non-GPU bursts, second half of 1 h (3 rows) | <= 60 reduced frames per 9600 | 0.0 / 0.0 / 0.0 | 0.0 / 0.0 / 0.0 | 25.9 / 25.9 / 15.1 | 56.8 / 46.2 / 27.1 | 0.1 / 0.0 / 0.0 | 3876 / 3876 / 0 | pass |
    | M8 61 scenarios (scen4) | none clearly worse than both v1 and v2 | 0 flagged by the harm test (v4.2 harm > 1.25 x max(v1, v2) + 1% of the frames; harm = slow frames for a GPU scenario, reduced frames otherwise) | 0 | 0 | | | | pass |
    | M9 give up on CPU scenes (33 ms x 600 every 2400 frames, until frame 20000: the third failed trial ends at frame 4867), a cart load at frame 20000, then a real GPU slowdown (33.3, 33.3, 16.7 by level) at 21000; and the same with a visibility return in place of the cart load | reduced within 3000 frames of the slowdown | cart load: reduced after 8 frames, ends at level 2; visibility return: the same | no clear exists: never reduced | reduced after 788 frames (no give-up) | after 698 frames | never reduced (1 trial) | reduced once, after 810 frames, by a trial that is undone (ends at level 0) | pass with either clear; **without a clear it stays a known gap** (v4.2 with no clear: never reduced) |

    A second M9 timing (scenes until 12000, the clear at 15000, the slowdown at 15500) gives the same: reduced after 8 frames
    with either clear, never without. A clear changes nothing but `failedRun`, so the trial that follows waits out the back-off
    wait that was running (2400 counted frames after the third failure of a first give-up; up to 9600 after a kept trial
    or an earlier forgive, because the back-off never shortens); here the wait had long expired.

    M8 lists, without failing the test, scenarios where v4.2 is worse than both v1 and v2 on one number only: the 19-25 ms
    bimodal GPUs and the 120 Hz GPU (12 look changes against 0 and 11), the slow GPU where level 1 suffices and Crisp
    (240 slow frames against 30 and 150: the warm-up plus the check), CPU jank 1 in 3 in scenes (90 reduced frames
    against 0 and 30), and two scenarios whose harm is slow frames and where v4.2 is far better (a page slowdown followed
    by a GPU slowdown: 348 slow frames against 34160, 213 against 8660) but reduces more frames than v1 and v2, and a 30 Hz
    display with a GPU slowdown (36000 slow frames for all three: nothing to gain). Against v4.1, v4.2 differs in five
    scenarios, all non-GPU (60/30 Hz toggling, two CPU-scene rows, CPU jank 1 in 3), each with 3 trials where v4.1 had 4.

    Tunables: `MARGIN_X` 0.15 and `MARGIN_MS` 2.5 are the bounds of the v4 search: at `MARGIN_X` 0.10 the 19 ms bimodal flaps
    (36 changes, 8 trials) and i.i.d. p = 0.2 is reduced 0.8% with 9 to 10 changes; at `MARGIN_X` 0.15 the margin is
    0.15 x c >= 2.5 ms whenever c >= 16.7 ms, so every `MARGIN_MS` from 1.0 to 2.5 gives the same numbers at 60 Hz (it only
    matters above 60 Hz: c = 12 ms, 2.5 ms against 1.8 ms). `DECAY_N` is 10: in v4 (decay to the largest block) 5 and
    20 changed rows (20 left the four sens4 false-floor cells and 13a and 13b unreduced; 5 caught 13c); v4.1 and v4.2 were
    not run at other values. `GIVEUP` is 3: with 4 (v4.1) the two bursty q = 0.5 rows gave 10.7 and 9.9 changes per hour,
    because four failed trials cost 8 changes and a trial kept by chance (0.4 and 0.3 per hour) zeroes the count and
    allows four more; dropping that zeroing at `GIVEUP` 4 still gave 9.9 and 9.2. With 3 the same rows give 5.8, 7.5 and
    7.7. The cost of giving up is the gap below, which the two forgives address.
  - **Known gaps.**
    - **A real GPU slowdown after giving up is caught only after a clear.** Three failed trials (a page with a few heavy
      scenes: 33 ms x 600 frames every 2400 frames, 20000 frames), no cart load and no visibility return, then a GPU
      slowdown (33, 33, 16.7): v4.2 stays at level 0 (40000 slow frames in the next 40000; v4 and v3.1 reduce it after
      about 2000). The same with scenes every 1200 frames until 6000. A cart load, the page visible again after hidden, or
      a preset, scale, size or context change clears it (M9), and `status().resting` shows it. So a GPU that slows down
      by itself (heat) in a tab that stays in front with the same cart is not reduced once the ladder has given up.
    - **A GPU slowdown soon after a false floor is not caught.** A 160-frame page slowdown through a failed trial (F = 33.3 or
      50), then a pipelined GPU (16.7 / 33.3 at level 0, 16.7 at the others) after N fast frames, 6000 frames, scanned in
      steps of 10: v4.2 (and v4.1) stays at level 0 for good when N <= 160 (33 ms floor; 170 for 50 ms) and is caught from
      N = 170 (33 ms) or 180 (50 ms); v4 needed N >= 320 (33 ms) or 310 (50 ms), v3.1 caught it from N = 20. The slowdown's own
      blocks qualify for the decay and F settles on its cadence.
    - **After a false floor, a steady GPU of 20.5 ms (sd 0) is not caught** (gpuq4: T = 1.25 x 16.7 = 20.8 ms once F has
      decayed). This holds for every version, v1 to v4.2; with sd >= 0.5 it is caught.
    - **A GPU about 14% over the budget is no longer reduced.** A 19 ms bimodal GPU (16.7 or 33.3, p = 0.14) ends at
      level 0 after 4 look changes in 36000 frames (a gain of 2.3 ms is under the margin max(2.5 ms, 15%) = 2.85 ms; v3.1
      and v2 reduced it, with 11 and 17 changes); at 19.5 ms it ends at level 1 and at 20 ms at level 2. The regular 1 in
      6 double vsync (19.4 ms) never starts a trial (under T = 20 ms), as in every version.
    - More than 3 hitches in one 30-interval window (a page that is stalling, not a cold load) still start a trial. With
      6 busy CPU loops beside a headless Chrome, 2 of 3 cold loads did (29 and 31 of 620 intervals over 20 ms, a trial
      at frame 301 and 325); the check restores level 0 when the load eases during the trial. With 2 loops (2 to 4
      intervals over 20 ms) none did. A heavily loaded machine can also keep a cold-load trial on the real page.
    - The 60-interval warm-up plus the first window (90 intervals) delay the first trial of a real slow GPU after a load
      or a preset change: about 1.5 s at 60 Hz, about 3 s for a GPU that takes 30 ms a frame, about 4.5 s at 50 ms. The
      check adds another 30 counted intervals before the cheaper level is kept (a trial is 60 frames, three look changes).
    - After a failed trial no trial starts for 600 counted frames (up to 9600 after repeated failures, about 2.7 minutes
      at 60 Hz), so a GPU slowdown inside that wait waits for it.
    - A page or cart CPU slowdown that comes back (a heavy scene every minute, say) is not told from a slow GPU until a
      trial has run: each one starts a trial, which fails and restores the look, two look changes each time, at the pace
      of the back-off, until the third failure ends it (see above; a cart load or the page becoming visible again lets it start again).
    - A rate that varies by itself (variable refresh, a display that drops between 60 and 30 Hz every few seconds)
      tries once per change that raises the window above 1.25 x F, at the pace of the back-off, up to three failed trials in a row.
    - A GPU with a flat bloom cost pays about 1 s of slow frames for each failed probe, every 4 minutes at the cap.

## 9. Docs and IDE lists

- **Guide** `docs/guide/40-console/00-ember-pocket.md`:
  - **Section 2.** Replace "The fire colours (9 to 14) glow when the FX toggle is on" (:100-101) with a "Screen" paragraph covering the presets, that the backlight dims every colour, and that FX off is the exact palette.
  - **Section 3.**
    - Add a `backlight` row to the natives table (later also a `light` row).
    - Add a `### Backlight` subsection covering:
      - the clamps, and that the last value in a tick wins;
      - that it is kept on hot swap and trap and reset on cold start;
      - "set it every frame or in `@on_reload`";
      - that the HUD dims too, so keep 55 or more while text matters;
      - that it is a dimmer, not more colours (1.3).
    - A worked storm fade for LAST EMBER.
  - **Phase 2:** a `### Light` subsection with the HOMEFIRE tile pattern.
  - **Remix sections.** One line each.
- **IDE.**
  - `web/console/editor.js` `NATIVES` row: `['backlight', 'backlight(level)', 'screen backlight 0..100 (100 = normal); dims every colour; kept on hot swap, Reset restores 100']`.
  - `web/console/ide_lex.js` `NATIVES` set.
  - Phase 2 adds the `light` row: `'light(level)', 'light level 0..100 for what you draw next (-1 = follow the backlight)'`.
  - Regenerate `web/console/ide_docs_data.js` with `node tools/embed_console_docs.cjs` (check_console_web.sh:51 fails if it is stale).
- **Plan** `docs/planning/plan_RETRO_CONSOLE.md`. Its files carry uncommitted edits in the worktree, so coordinate before editing.

  | Section | Change |
  |---|---|
  | 2.2 | "Warm indices for the FX glow: 9..14" becomes "bloom weights are look-preset data (4.B.5)" |
  | 2.5 | The natives table gets row 40 (and 41). The counts at :69, :88, :115, :314, :875 and :1898 change |
  | 2.13 | `disp` (and `lp`, `dl`) go in both device-state lists |
  | 2.15 | Add `ec_display` (and `ec_light_plane`); fix the stale :1047 list |
  | 4.B.5 | Replace the one-pass shader with section 4 of this spec; update the :131 rationale ("one pass ... no framebuffer objects") |
  | 5.5 item 5 | "FX on/off; the glow shows only around fire colours" becomes "each preset; bloom only where its weights say; Off = exact palette; `#no-webgl` shows the backlight and the cell grid" |
  | 5.5 item 9 | Calm mode |
  | Risks | GPU variance (no FX-on golden), the phone profile, flashes |

## 10. Every file to touch

| File | v1 (commits A, B) | Phase 2 (commit C) |
|---|---|---|
| `console/core/console_internal.hpp` | `disp[16]` in Device; the "39" comment at :62 | `lp`, `dl` |
| `console/core/console_device.cpp` | `n_backlight`, `reg`, `device_reset`; the "39" comment at :2 | `n_light`, `reg`, the 4 store sites, `device_reset` |
| `console/core/ember_console.hpp`, `console_abi.cpp` | `ec_display` | `ec_light_plane` |
| `CMakeLists.txt` (`EC_EXPORTS` :2391) | `_ec_display` | `_ec_light_plane` |
| `console/tools/console_run.cpp` | the `display` line, `--dump-lit` | `lp_fnv`, the plane in `--dump-lit` |
| `console/tests/console_headless_test.cpp` | `kConsole[40]`, the three 39s in `sec_shapes`, `sec_display`, `sec_abi` | 41; `sec_light`; the write-path invariant |
| `console/tests/fixtures/display_probe.ember` (new) | probe cart | extended |
| `console/tests/console_abi_test.cjs` | `_ec_display` checks, on both modules | `_ec_light_plane` |
| `console/tests/ide_logic_test.cjs` | the every-native cart calls `backlight(50)` | `light(-1)` |
| `console/tests/display_lut_test.cjs` (new), `display_lut_vectors.json` (new) | the LUT vectors (from commit A) | plane rows |
| `web/console/render.js` | the pipeline, LUT, presets and 2D path (commit A) | `u_lvl` upload |
| `web/console/app.js` | the prefs, the migration, `display()`, the chip, the cheat tip, redraw-on-change | plane read |
| `web/console/index.html`, `console.css` | the screen-preset control; the 2D overlay rewrite | |
| `web/console/dev/mock_console.js` | `_ec_display`, `#mock-bl` | `_ec_light_plane` |
| `web/console/editor.js`, `ide_lex.js`, `ide_docs_data.js` (generated) | the `backlight` row | the `light` row |
| `web/console/ember_console.js`, `ember_console_js.js`, `console/web_module_inputs.txt` | both modules rebuilt (`tools/build_console_web.sh`, then with `--fallback`) | rebuilt |
| `tools/check_console_web.sh` | run `display_lut_test.cjs` | |
| `docs/guide/40-console/00-ember-pocket.md`, `docs/planning/plan_RETRO_CONSOLE.md` | section 9 | section 9 |
| `console/carts/homefire.ember` | **separate cart commit:** the crate fix (`HALF_MAP`/`DARK_MAP`) | the optional `light()` adoption |

## 11. Tests

1. **Headless C++** (`console_headless_test.cpp`), new `sec_display` using `fixtures/display_probe.ember`. It covers:
   - **Before any load and after a failed first compile:** `ec_display()` reads `{1, 100, 0, 0...}`.
   - **Clamps:** `backlight(-5)` -> 0, `(250)` -> 100, `(37)` -> 37.
   - **The framebuffer is untouched:** the same scene with and without `backlight` calls has the same `ec_stat(3)`, and `pget` returns the same.
   - **Charge parity:** 1,000 `backlight` calls cost the same instruction budget as 1,000 `zmode` calls.
   - **Lifecycle:**
     - a hot swap with a source that has no call keeps the value;
     - a trap keeps it, and so does `ec_resume`;
     - FORCE_COLD, `ec_reset` and a crash reboot restore 100.
   - **Shapes:** `kConsole[40]`, and `backlight` is `(I) -> void`.
   - **Unchanged:** `ec_stat(14) == 0` still holds, and the 7 goldens and the F3 pin `20cdf305` are unchanged.
2. **Phase 2, `sec_light`:**
   - **Per drawing native** (the registered names, console_device.cpp:659-703: `cls`, `pset`, `line`, `rect`, `rectb`, `circ`, `circb`, `sprite`, `spr`, `text`, `num`, `numz`, `ztent`, `zsprite`), drawn under distinct `light()` values, the plane holds that value exactly where fb changed.
   - **Depth:** depth-rejected and depth-only (zmode bit 8) pixels keep the old light.
   - **Ambient:** `light(-1)` writes 255.
   - **Lifecycle and pins:** the plane is kept on hot swap and trap and reset on cold start, with a pinned `lp_fnv`.
   - **The all-write-paths invariant** (engineering must-fix 10):
     - inject `light(77)` at `@entry` of the 3 shipped carts;
     - at every golden tick the plane is all 77 (each cart `cls`es first) and the framebuffer goldens are unchanged;
     - inject `light(77)` before draws and `light(-1)` after, and every changed pixel carries the value of the draw that wrote it.
3. **`console_abi_test.cjs`**, run on both committed modules (as check_console_web.sh:94-95 does):
   - `_ec_display` is a function;
   - its default block is correct;
   - a cart's call is reflected;
   - `_ec_reset()` restores the default.
4. **`display_lut_test.cjs`** (new; node, no browser; wired into check_console_web.sh):
   - `EP.Render.buildLut` for each preset, at floors 0 and 55, equals `display_lut_vectors.json`;
   - row 100 at floor 0 equals the `ec_palette_rgba` bytes;
   - the mock gives the same bytes;
   - `gapEff` and `gauss9` match pinned values.

   The same vectors file is checked by a `console_run --dump-lit` case in the headless test, so JS and C++ cannot drift.
5. **`ide_logic_test.cjs`:** list equality of the two NATIVES lists, and the every-native cart on both modules (:1393-1401) calls `backlight(50)`. **That is why the core change, both IDE lists and both rebuilt modules land in one commit.**
6. **Renderer pixel test.** This is a prototype in `gl/`:
   - `run_gl.mjs` drives `proto/index.html` in Playwright's arm64 `chrome-headless-shell` over CDP (port 9533);
   - `compare.py` compares `readPixels` with `ref.py`.

   **Result, 15 jobs across scales 2-7, 3 presets, the plane, and today's shader:**

   ```
home_night__soft__L100__s6__fx               max   1  mean 0.0000  >2: 0.000%  exact no  LUT bytes equal
home_night__crisp__L100__s6__fx              max   1  mean 0.0000  >2: 0.000%  exact no  LUT bytes equal
home_night__glow__L100__s6__fx               max   1  mean 0.0009  >2: 0.000%  exact no  LUT bytes equal
home_night_raw__soft__L30__s6__fx__plane     max   1  mean 0.0001  >2: 0.000%  exact no  LUT bytes equal
home_night_raw__glow__L60__s6__fx            max   2  mean 0.0046  >2: 0.000%  exact no  LUT bytes equal
last_ember_a__glow__L100__s6__fx             max   1  mean 0.0007  >2: 0.000%  exact no  LUT bytes equal
hello__soft__L100__s6__fx                    max   1  mean 0.0000  >2: 0.000%  exact no  LUT bytes equal
last_ember_a__soft__L100__s3__fx             max   1  mean 0.0000  >2: 0.000%  exact no  LUT bytes equal
home_night__soft__L100__s4__fx               max   1  mean 0.0000  >2: 0.000%  exact no  LUT bytes equal
home_day__soft__L100__s7__fx                 max   1  mean 0.0006  >2: 0.000%  exact no  LUT bytes equal
home_night_raw__soft__L30__s6__fxoff         max   0  mean 0.0000  >2: 0.000%  exact YES  LUT bytes equal
home_night_raw__glow__L30__s4__fxoff__plane  max   0  mean 0.0000  >2: 0.000%  exact YES  LUT bytes equal
hello__soft__L100__s2__fxoff                 max   0  mean 0.0000  >2: 0.000%  exact YES  LUT bytes equal
home_night__today__L100__s6__fx              max   1  mean 0.0001  >2: 0.000%  exact no  LUT bytes equal
last_ember_a__today__L100__s4__fx            max   1  mean 0.0001  >2: 0.000%  exact no  LUT bytes equal
   ```

   The web form is still a manual item. The native runtime (section 16) enforces the rule in CI, in `console/tests/pocket_display_gl_test.cpp`, against `ref.py` images committed in `console/tests/display_expected/`:
   - FX off must be **byte-exact** against the LUT (the C++ expansion of the same table) at scales 2, 3 and 4, with a backlight level and the plane;
   - FX on, pixels the bloom does not touch: max |d| <= 2 and mean <= 0.08. Pixels the bloom touches (the PNG alpha is 254): max <= 4 and mean <= 0.75.

   Measured (8-bit channels, the seven cases): llvmpipe x86-64 non-bloom max 1 / mean <= 0.017, bloom max 2 / mean <= 0.171; llvmpipe arm64 under qemu-aarch64 bloom max 3 / mean <= 0.558 (the worst, `home_night_raw` glow at backlight level 30 with the light plane, scale 3; `home_night` glow at scale 6 is 0.508); radeonsi (an AMD GPU, not in CI) max 2, mean <= 0.026. The limits sit just above the noise of the worst measured driver (headroom under the 0.75 mean limit is 1.34x; a newer Mesa on CI is unmeasured). They are wider than the web's documented 2/255: the web figure is one SwiftShader run, while this test must hold on llvmpipe on two architectures (arm64 rounds differently and its bloom taps reach 3), and `tools/display/gl/compare.py` asserts no threshold of its own, so the native limits are justified by measurement only. A GPU is not bit-exact with `ref.py` (it rounds every FBO to 8 bits and models the bilinear fetch in doubles; a GPU's texture unit differs in the last bit of some taps), so some tolerance is unavoidable, and a coarse defect must land well outside it: dropping `k1` or `k2` gives a bloom mean >= 1.37; a cell gap of 0.22 for 0.24, a vignette of 0.20 for 0.25 or a backlight level off by one gives a non-bloom max of 3 or a mean >= 0.15 (each was checked by regenerating the images with `make_native_expected.py --override`). **Smaller parameter drift (about 1% of a gain) is below GPU noise and is not caught by the image comparison.** It is caught by the exact vectors: `pocket_display_test` compares the preset table, the pass plan and every uniform, bit for bit in float32, with the calls `display.js` makes.
   - **"flashes do not bloom":** on `last_ember_flash` and `last_ember_hit`, with every index that blooms (w > 0) replaced by SLATE, bloom on minus bloom off must be 0 everywhere (checked in `page_check.mjs`). The original "0 outside 12 px of the flame" form cannot hold for Soft and Warm glow: the level-2 halo reaches 21 to 25 game px;
   - all FBOs complete and the console empty.

   Until then it is a manual item in plan 5.5, plus a 375 px phone check at dpr 3.

## 12. Implementation plan, in commits

| # | Commit | Contents | Gates |
|---|---|---|---|
| 0 | **homefire: the crate top matches its front at night** (cart; separate) | the user's option D: in draw_object, a crate on a half-lit tile draws AMBER as EMBER; HALF_MAP and DARK_MAP unchanged | re-pin any HOMEFIRE golden or the F3 pin `20cdf305` that changes, so this is its own commit |
| A | **console web: the lit display pipeline and screen presets** | <br>• render.js: LUT, 6-pass GL, 2D LUT path, CSS grid <br>• app.js: `screen`, `floor` and `calm` prefs, migration, redraw-on-change <br>• index.html and console.css <br>• `display_lut_test.cjs` and its vectors <br>• guide section 2 line, plan 4.B.5 and 5.5 <br>Backlight fixed at 100 (no core change). | check_console_web.sh; no module rebuild: `tools/console_inputs_hash.sh` hashes src, extensions, console/core, console/carts, CMakeLists.txt and its two build scripts (itself and build_console_web.sh), so neither console/web nor check_console_web.sh moves the stamp |
| B | **console: backlight(level), native 40, and ec_display** | <br>• core, ABI and CMake <br>• console_run <br>• headless and ABI tests <br>• editor.js and ide_lex.js <br>• guide section 3, regenerated docs <br>• app.js `display()` and chip, mock <br>• plan 2.5, 2.13, 2.15 and the 39 -> 40 lines <br>• **both modules rebuilt** | all native, web and IDE gates; 7 goldens + F3 unchanged |
| C | **console: light(level), native 41, the light plane** (ships with B: the user said yes on 2026-12-09) | the same file set as B, plus the 4 store sites, `sec_light` and the invariant | same as B |
| D | **homefire: light() night** (optional cart work) | `draw_room` uses `light()` levels and `backlight(30)` at night; `HALF_MAP`/`DARK_MAP` retire | HOMEFIRE goldens and F3 re-pinned |
| E | optional: Canvas2D CPU bloom | section 5 | |

**Order.** A first: it is a pure look change that no gate hashes, and the user can judge it on the live page. Then B, then C in the same release (the user's yes to open question 2).

## 13. Risks

1. **The default look changes for every FX-on player.** In Soft, the furniture stops glowing and HOMEFIRE's room is about 10% darker to the eye. Mitigations: Warm glow is one tap away, and the weights are one table.
2. **No FX-on golden.** Bloom is float GPU work: the max difference measured here is 2/255. FX off is exact and FX on is tested with a tolerance.
3. **Phone cost is unmeasured.** Five render-target switches cost most on tile-based GPUs at 3x. Mitigations: the ladder, and Off skips them.
4. **A hot swap keeps a dim screen,** like `pal` and `zmode`. Mitigations: the chip and Reset.
5. **Carts can now strobe brightness.** Mitigations: dim only, no over-drive, Calm slew and the flash limiter; flash colours do not bloom.
6. **User drafts** with `fn backlight` or `fn light` are hijacked or broken. Mitigation: the release note.
7. **The phase 2 plane** adds 23 KB of state and a byte store per pixel write, only for carts that opt in. Mitigation: the invariant test guards every store site.

### 13.1 Not built or verified in this round

Only the renderer was built: `display.js` (LUT, GLSL, passes), its CPU port and the tuning page. Everything below is specified but **not built and not verified**:
- **Calm:** the slew, the halved bloom in the real app, and the rising-flash limiter (`u_gain` is in `display.js`, not in the 4.3 GLSL).
- The automatic quality ladder and redraw-on-change.
- **The whole Canvas2D path** (section 5) and its CSS grid overlay.
- **Every core change:** `backlight` and `light` natives, `ec_display`, `ec_light_plane`, `console_run --dump-lit`, the charge and lifecycle rules, and `light()` latching at the 4 store sites.
- Every IDE, guide, prefs and migration change, and the tests in section 11.
- **The phase 2 tiles** (orange titles on the sheets, row 7 of `looks_compare.png`) assume unbuilt HOMEFIRE cart work, with light levels of 100 for lit tiles, Wick, the HUD and the lamp, and 60 for half tiles. The groups come from the emissive design's marker cart.
- **Hardware:** the WebGL numbers come from SwiftShader (a CPU rasteriser) in headless Chrome. No real GPU or phone was used, so mediump precision, tile-GPU cost and real display gamma are unverified.

## 14. Open questions for the user (answered 2026-12-09: 1 Soft LCD, 2 yes, 3 not now)

1. **Default look:** Soft LCD (bloom only around real lights; HOMEFIRE's room about 10% darker than today) or Warm glow (the closest to today: the fire-coloured furniture glows, smoothly)? Crisp is the third option. Pick in `proto/index.html` and paste the readout.
2. **Ship `light(level)` with `backlight`, or later?** `backlight` alone dims. `light` is what adds colour range, keeps the HUD and the lamp lit at night, and fixes the crate ratio by construction (the "+ light()" tile on each sheet).
3. **Brightness above the palette** (white-hot lights, a backlight above 100) is declined for flash safety. Do you want it later, limited to `light()`-lit pixels and capped in Calm mode?

## 15. Artefacts

| Path | What |
|---|---|
| `docs/planning/plan_DISPLAY.md` | this file |
| `display.js` | the WebGL1 pipeline, the LUT, the GLSL and today's shader (the source of truth) |
| `presets.json` | the three look presets |
| `ref.py` | CPU port; `--stats` writes `stats.txt`; `--lut PRESET` prints the LUT |
| `sheets.py` | `sheet_crisp.png`, `sheet_soft.png`, `sheet_glow.png`, `looks_compare.png`, `renders/` |
| `proto/index.html` | the self-contained tuning page (built by `proto/build.py` from `template.html`) |
| `proto_shot.png`, `proto_shot_dpr2.png`, `proto_shot_dpr3.png`, `gl/proto_phone.png` | page screenshots from headless Chrome |
| `proto_shot_interact.png`, `gl/interact.mjs`, `gl/interact.txt` | the control test: sliders, frame select, plane box, the T and 3 keys, readout and console checks |
| `extra_snuffed.png` | LAST EMBER's SNUFFED OUT heading under today's FX and each preset |
| `gl/run_gl.mjs`, `gl/compare.py`, `gl/compare.txt`, `gl/gl_vs_ref.png`, `gl/time_gl.mjs`, `gl/timing.txt` | the WebGL1 checks |
| `data/home_night_raw.groups.npy` | the HOMEFIRE light groups for the phase 2 demo (from design_emissive) |

## 16. The native runtime (`ember_pocket_native`, GA-POCKET-10)

The native console draws the same looks as the web page, on the GPU, with the same GLSL. `display.js` and `presets.json` stay the source of truth; nothing is hand-copied.

### 16.1 Module layout

| Path | Role |
|---|---|
| `tools/display/gen_native_display.cjs` | Generates `console/display/display_glsl.inc` (the `EPD.GLSL` sources, byte for byte, with FNV hashes), `display_presets.inc` and `console/tests/display_native_vectors.json`. `--check` is the ctest `display_native_gen`. |
| `console/display/display_core.*` | GL-free, SDL-free: look names, the integer LUT (`EPD.buildLut`, tested exactly against `console/tests/display_lut_vectors.json`), `gauss9`, `gap_eff`, the pass plan, the quality `Ladder` and the `ScreenModel` (ports of `render.js`). Built with `-ffp-contract=off`. Reusable by any frontend. |
| `console/display/display_gl.*`, `gles2_lite.hpp` | `DisplayGl`: runs the passes through a table of 47 GLES2 entry points, so it has no SDL, EGL or GL include. A frontend supplies a context and a loader; a test supplies a recording table. |
| `console/native/pocket_sdl_gl.*` | The SDL side: window with an ES 2.0 context, entry points from `SDL_GL_GetProcAddress` (no GLEW/glad), the swap interval. |
| `console/native/pocket_sdl.cpp`, `pocket_host.cpp` | The frame loop, `--display` / `--calm` / `--dump-screen-state`, F3 and L1+R1, the DISPLAY log lines. |

### 16.2 The passes

The passes are those of section 4: LUT texture, the palette-indexed frame, the 80x72 and 40x36 bloom targets A to D (P1 to P5) and the final pass P6, with `plan_passes` (display_core) deciding which run and every uniform, called for call from `display.js`. The ladder's `k1`/`k2` trim the same uniforms.

> **Changed on 2026-12-22 (section 17):** the picture is drawn straight into the window, the border only where the picture is not, and the composite FBO below is
> made only when the picture has to be resampled (`--fit`).

**The composite FBO.** P6 (`FS_COMP`) reads `gl_FragCoord`, which is framebuffer-absolute and has no x offset, so it can only be right when it renders at the origin of a target of exactly 160s x 144s. Drawing it straight into the window, inside the border's screen rect, would put the cell grid and vignette at the wrong phase. So `draw()` renders P6 into a 160s x 144s NEAREST composite FBO (`ensure_composite(s)`).

**The present blit.** `present()` clears the target to the bare colour, blits the border texture (the CPU-rasterised `shell_raster` window, uploaded once per resize; only the controls band is re-uploaded on a pressed-state change), then the composite into the screen rect with a plain textured quad. The screen rect is an exact 160k x 144k rectangle (the composite is blitted NEAREST at k), else a scale `s0` composite with LINEAR. `draw()` and `present()` each set all their own state (framebuffer, viewport, program, texture units, vertex buffer).

**Strict GLES2.** Only the 47 entry points of `gles2_lite.hpp`, GLSL ES 1.00, no extension. `pocket_display_test` runs `DisplayGl` on a recording table that lints every call: only `TEXTURE_2D`, level 0, RGBA or LUMINANCE with `UNSIGNED_BYTE` (internal format equal to the format), `CLAMP_TO_EDGE` and NEAREST/LINEAR filters only (so NPOT is legal without mipmaps), render targets RGBA, `COLOR_ATTACHMENT0`, `ReadPixels` as RGBA/`UNSIGNED_BYTE`, `PixelStorei` alignment 1, a Clear after each `BindFramebuffer`, and the one fullscreen `TRIANGLE_STRIP`. The blit shader reuses display.js's precision header (highp where the driver has it; a bare `mediump` is fp16 on some GPUs and cannot address texels exactly at 1920 px). A bloom target that is not framebuffer-complete turns bloom off (`bloom=0` in the log); a composite that cannot be made draws nothing.

### 16.3 Fallback and `--display off`

Without a GLES2 context (or when `DisplayGl::init` fails) the app prints `warning: display: OpenGL ES 2.0 unavailable (...)` once, like the web's no-WebGL path, and draws today's flat CPU colour row. `--display off` never asks for a GL context. Both produce the old window goldens byte for byte (`test_headless.sh`, `test_display_gl.sh`). A session started off cannot turn a look on.

### 16.4 The ladder feed

`render.js` feeds the ladder one presented rAF interval at a time. The native loop is not rAF: it can run several times per tick (idle sleep, input, exposure events) and not tick at all. Feeding every iteration would train the ladder on a mixture of idle sleeps and short loops, so `model.frame()` is fed only on iterations that ran at least one tick, as a frame period, with the loop time taken at the top of the iteration (what rAF's timestamp is). GLES2 has no timer queries, so the ladder is frame-time based (the same as the web). A level change redraws the composite.

### 16.5 Tolerance

The test rule and its measurements are in section 11.6.

### 16.6 Porting path (not built)

| Platform | Route |
|---|---|
| Linux desktop, R36S (kmsdrm, Mali), other Mesa | Built: SDL2 ES 2.0 context. |
| Windows | An ES 2.0 profile through WGL (`WGL_EXT_create_context_es2_profile`) or ANGLE; otherwise desktop OpenGL with a `#version 110` preamble prepended to the same sources. `DisplayGl` needs only a loader table. |
| macOS | ANGLE over Metal, or a GL 2.1 context with a `#version` preamble. Long term, a Metal backend that reuses `display_core` and the shader sources. |
| iOS | EAGL OpenGL ES 2.0, or ANGLE. |

### 16.7 Not built or verified

- **Measured on the ANS13 (RK3326, Mali-G31) on 2026-12-22, section 17:** the KMSDRM GLES2 context works, a shader compiles in 24 to 76 ms, and the looks hold 60 frames a second. The R36S itself has not been tried. What follows was written before that, about the old composite. The ladder is **not** a safety net for a GPU that is fill-bound: it only removes the bloom passes, which are a small share of the frame (about 8% of the per-frame texture fetches; P6 and the two full-rect blits, composite and present, dominate), so it cannot help when the composite and the present blit are what is slow. The fallback for that case is `--display off` (or `EMBER_POCKET_DISPLAY=off`). A cheaper tier (for example P6 without the vignette, or a half-rate present) is a possible follow-up for the R36S and is not built. The trial goes to the cheapest level first (0 to 2); level 1 is only reached when refining. In forced slow-frame runs the level-2 trial was reverted and the ladder ended at level 0. At 3840x3456 and under qemu it printed nothing; the 250 ms stall cut-off is the likely reason, not confirmed.
- The arm64 GL runs (`pocket_display_gl_test` and `test_display_gl.sh` under qemu-aarch64 with arm64 llvmpipe) are local-only: CI has no arm64 Mesa and they skip there by design. The x64 runs are enforced in CI (`EMBER_REQUIRE_GL=1`).
- Persistence of the look waits for GA-POCKET-02 (the native saved preferences).

## 17. The cheaper look (2026-12-22)

The soft look and its presenting took 11 ms of a 16.7 ms frame on the ANS13 (Mali-G31, one core at 520 MHz, 720x720). It now takes 7, with the same picture.

### 17.1 Where the time went

Measured on the ANS13 with `tools/look_proof` (a pass repeated, milliseconds for each):

| Pass | Before | Now |
|---|---|---|
| The picture at 640x576 | 6.8 (7.0 with the light plane) | 2.1 with a halo, 0.9 without |
| Frame and present at 720x720 | 0.64, after a full-size target | the frame's four strips, 0.1 to 0.6 |
| Each small pass (emit, blurs, cells, halo) | 0.40 to 0.45 | 0.40 to 0.55 |
| Uploading the picture | 0.37 | the same |

- **Arithmetic was the limit, not texture reads.** The old composite worked out everything for each of 368,640 pixels in 32-bit floats: the cell, its index, its level, two bloom levels, the gap, the vignette.
  In 16-bit floats the Mali does two at a time; that alone took the window pass from 3.3 to 2.1 ms.
- **The picture was drawn twice**: into a 640x576 target, then copied over a border that had been drawn under it.
- **A pass costs 0.33 to 0.39 ms of the driver's processor time** as soon as it draws anything, however small. A second draw in the same target is nearly free, and an upload adds 0.2 to 0.65 to the pass that reads it.
- No blending, no missing clears, no depth buffer and no vsync wait were found in the numbers.

### 17.2 The passes now

> Since 2027-01-01 P0 to P6 are three passes (section 19.3). P7 is unchanged.

| | Target | What |
|---|---|---|
| P0 cells | 160x144 | each cell's look-up table entry: shown colour, and how much halo it accepts |
| P1 to P5 | 80x72, 40x36 | emission and both blurs, unchanged |
| P6 halo | 80x72 | both bloom levels as one, `sqrt((k1 b1^2 + k2 b2^2) / (k1 + k2))` |
| P7 window | the window itself | two texture reads and 16-bit arithmetic a pixel: `sqrt(q + min(h^2 (k1 + k2) accept, 1) (v - q))`, `q = shown^2 x gap x v`, `v` = vignette x Calm gain |

- **P1 to P6 run only when something glows** (`glows()`, decided once a frame from the picture in memory). Then P7 is one read a pixel. In today's games that is rare, because their warm text always glows a little; it is there for shader worlds.
- **P7 is drawn as 8x8-cell tiles.** Each vertex carries the place inside its tile, 0 to 8, so a 16-bit float finds the first row and column of a cell at any scale, and the vignette, which is straight enough across 8 cells.
  Only the texture coordinate is 32-bit.
- **A per-pixel early out was tried and dropped**: it cost what it saved.
- **The ladder is unchanged**: level 1 leaves out P4 and P5, level 2 leaves out P1 to P6.

### 17.3 The picture

102 scenes (the title and play scenes of every cart, day and dark, with and without the light plane), four looks, plain, Calm and a dim backlight, at 720x720, 640x480, 1280x720 and 1920x1080, before against now:

| Look | Largest difference | Average | Pixels off by more than 2 |
|---|---|---|---|
| Off | 0 | 0 | 0 |
| Crisp | 1 | 0.000 | 0 |
| Soft LCD | 4 | 0.03 to 0.06 | 0.004% |
| Warm glow | 4 | 0.04 to 0.11 | 0.006% |

The largest differences are in strong halos (the launcher's title, the sun of Sunward): the two bloom levels are now added before they are stretched to the window, not after. On the Mali: at most 3. `ref.py`, its images and the limits of `pocket_display_gl_test` did not move. One limit did: `compare_page.py` (the web page against `ref.py`, run by hand) allows an average of 0.08 instead of 0.05, because Warm glow now comes to 0.063 (largest 2): the sum of both bloom levels is rounded to 8 bits once more.

### 17.4 A picture that is already on the GPU

A shader of the cart (feat/gpu-shaders) can hand its picture over as two 160x144 textures, the palette index and the light plane, a byte each in the red channel, without an upload:
`DisplayGl::draw_gpu(st, idx, lvl, glows)` natively, `st.tex = { idx, lvl, glows }` for `draw()` in `display.js`. The rules are in `console/display/display_gl.hpp`. `glows = false` leaves the halo passes out when the caller knows that nothing glows.

### 17.5 Tried and not taken

- **Five passes instead of eight** (targets shared side by side): 7.4 ms against 7.0. It saves processor time, but blurring level 2 sideways in one go costs 1.96 ms.
- **The halo worked out on the processor**, two uploads and one pass: 6.1 to 6.8 ms, and 2.5 to 3 ms less processor time over all threads. It cannot serve a picture that is on the GPU. In TODO.md.
- **A 16-bit window (565)**: no faster, and dark stone turns purple next to a lava light.
- **Keeping the halo while the glowing cells stand still**: true in 0 to 14% of the frames in most games.
- **How low it could go with small visible changes:** without any halo between 2 and 3.5 ms (the parts added up, not measured as a frame). One halo value a cell instead of one a pixel saves nothing, because the passes are the cost.

## 18. What the display costs a heavy game on the handheld, and what was taken away (2026-12-27)

Measured in the real program on the ANS13 (Mali-G31, one core at 520 MHz, memory at 528 MHz, both fixed; window 720 x 720, picture 640 x 576), in the block game's walk through its forest, one tick a
picture, into a target of the window's size (the window itself never goes faster than the panel), parts taken away one at a time, old and new in turn.

### 18.1 A picture is a chain

`SDL_GL_SwapWindow` comes back when the chip is done. So: tick, the driver's calls, the rest of the chip's work, then the next tick. Of the 17.1 ms:

| Part | ms |
|---|---|
| Processor before the chip can begin: tick 2.1, plan and uploads of the block world 1.7 to 2.5, the first pass's calls 0.5 | 5.3 |
| Chip (its own timer): coarse start 0.46, walk 3.96, shapes 0.17, colours 3.5 | 8.1 |
| Chip: halo passes 0.58, the window's pass 2.75 (1.2 of it mixing the halo in, the border nothing) | 3.3 |
| Swap | 0.4 to 1.0 |
| Beside the chip, so without an effect in this order: the driver's calls after the first pass | (7) |

The driver's calls are 8.3 ms of the main thread in every picture, all real work and no waiting: a small pass 0.55 to 0.6 (leaving a target 0.2, clear 0.1, draw 0.14), the four planes of the picture 1.1, uploads of the world 1.1. An upload costs by the texel, not by the byte:
160 x 144 texels of one byte 0.26 ms, of four bytes 0.57, 40 x 144 texels of 16 bytes (the same 92 KB) 0.29.

### 18.2 What was built

| | Whole picture, ms |
|---|---|
| the order before | 17.1 |
| **The tick really beside the chip.** `glFlush` starts the passes into textures, but the driver leaves the window's pass for the swap (6 ms after a flush the swap still took 2.4). A sync object asked with the flush bit starts it: `DisplayGl::begin_now` | 14.85 |
| **The world's plan and uploads there, too**, before the swap (`world_early` in `pocket_sdl.cpp`) | 14.3 to 14.7 |
| **The halo in one compute dispatch** (`DisplayGl::set_halo_compute`; on by itself for the chip and driver measured here, a Mali-G31 with r13p0; any other only after a trial that was asked for, 19.2): 3 ms of the driver's calls less | 12.7 |

The planes in one texture (`ShaderGl::send_planes`) take 0.5 ms of the processor away; in the old order that changed nothing.
In games that never needed the tick beside the chip the dispatch alone counts: Ridge Run 8.3 to 5.6 ms, Mosskeep 6.5 to 4.7, Wyrm Grid (a small shader) 8.7 to 7.0.

**The picture:** the same frame drawn both ways on the handheld: 0.02 % of the window's bytes differ in the block game, 0.8 to 1.8 % elsewhere, by 1, a few hundred by 2, sixteen by 3 of 255. The dispatch is nearer to `ref.py` than the passes are, because
those take the rounding of `LINEAR`. It is compared with the passes at every start on a made-up picture; a chip on which it is more than 4 apart keeps the passes.

**The price:** the first start after an update that changes its text builds the program for 1.2 s more (saved afterwards); every other start takes 57 ms more, most of it the comparison.

**In play** (40 s each, the real program, old and new in turn, pictures a second with the lowest second): village with 48 lamps 58.5 (54) to 60.6 (60), the same with sound 59.5 (57) to 60.5 (60), forest walk 58.9 to 60.1 (55 to 57) to 60.3 to 60.5 (60), running by night 58.9 (53) to 60.6 (60);
the old island 60.6 before and after. The whole program's processor time falls by a quarter there, from 24.5 to 14.2 s of 40 in Wyrm Grid and from 14.6 to 7.2 in Ridge Run.

**After the review (the same day):**

- **Only where it was measured.** The dispatch was the default for every chip that names itself a Mali. The comparison at the start sees a wrong halo for one picture; it does not see a driver that
  stops in its compiler or is slower this way, and the two handhelds of 640 x 480 were not tried. Another Mali keeps the passes until it has been.
- **The tick beside the chip goes off again.** Its switch counts the chip's rest behind the draw calls. That was asked without a wait and taken as a whole second when the chip was not through, so
  a small game whose tick (0.7 ms) is shorter than the chip's work never showed room: Wyrm Grid, switched on by its slow first second, went off after 71 s before and never after, and kept the
  tick of input delay. The loop now waits for the chip before the swap, at most 20 ms (the swap waits for it anyway), and counts the real rest (`OverlapSwitch::chip_rest_s`): off after 71 s
  again; the village and the forest walk stay on at 60.5 (60) pictures a second with sound.
- **Pictures, old against new:** nine games with input, 17 ticks each from the first to the 260th, on software GL and on a desk computer's chip, the old program and the new, each with the overlap
  off and on: the same window byte for byte, but where the world is still being sent (that depends on how many pictures the machine made, before and after). The dispatch against the passes there: at most 3 of 255.

### 18.3 Tried and not taken

- **`glInvalidateFramebuffer` instead of the clears:** nothing.
- **The dispatch with 8 bit words and unpacking** (the first text): 1 ms dearer than the passes on the chip. Numbers of 32 bits, `textureGather`, a mask of the colours that glow and dark rows left out made it cheaper.
- **A picture in memory sent as its bytes lie** (10 x 144 texels of 16 bytes) for games without a shader: 0.03 ms.
- **No border, the look Crisp:** nothing in this game.
- **The swap only before the next window pass:** 1.2 ms more (11.85), but the picture comes up to 8 ms later. Kept as a reserve.
- **A thread of its own for the window's pass and the swap** (a second, shared context): not built; the same reserve without the delay, and the riskiest.

## 19. Fewer stages: what the display asks of the processor (2027-01-01)

The owner: "If possible, we should make all of that into shader stages to make everything as efficient as possible." The chip was never the cost. What a small pass costs is the processor time of the driver, half a millisecond for
each on the Mali, in the game's thread and in one of the driver's own. So: everything on the chip, in as few stages as can be.

### 19.1 What each way costs

Measured in the real program on the ANS13 (RK3326, Mali-G31, driver r13p0), processor time of all threads for each sixtieth of a second in ms, with sound:

| | The seven passes | One dispatch | The halo on the processor |
|---|---|---|---|
| Ridge Run | 13.5 | 8.1 | 8.8 |
| Mosskeep | 10.0 | 4.9 | 5.7 |
| The menu | 8.6 | 3.8 | 4.4 |

(The first column is what both ArkOS handhelds did until now.)

- **The plan's 4 ms of step 2 of `plan_ARM_SPEED.md` had come already on this handheld,** by the dispatch of section 18. The halo on the processor is dearer than that, and stays what it is: a switch (`EMBER_HALO=cpu`).
- **On the two ArkOS handhelds nothing had come.** They have the same chip with another driver (r6p0, read from the backups of both cards), and the dispatch ran only on the driver it was measured on.

### 19.2 Who draws how, and how a chip finds its way when it is asked to (`display_way.hpp`, `DisplayGl::find_way`, `driver_watch.hpp`)

**Without a word (the package of 2027-01-02):**

| Who | Draws with |
|---|---|
| the chip and driver that were measured and looked at (Mali-G31 with r13p0: the ANS13) | the one dispatch |
| every other driver, the two ArkOS handhelds (r6p0) among them | the programs of the seven passes of 2026, the same to the letter: no trial, no note, no watch |
| the web page | the three passes (19.3) |

**The programs are the old ones, the calls around them are not.** The rest of this section's gain is everybody's, and with it these calls, which are new on every driver: the colours and the light of a picture lie in two textures each that
take turns, and only the rows that changed are sent; a uniform is set once and not for every picture; the border is one draw from a buffer of its own instead of four; a picture that did not change does not go to the chip. All of it is
plain OpenGL ES 2.0 and has run on the ANS13; on the ArkOS handhelds' driver nobody has seen it yet, and without the word nothing watches there. **The way out is `EMBER_HALO=flat`** in `emberpocket/ember.conf`: the flat picture, with none
of these programs and none of these calls.

**The trial below runs only where it is asked for:** `EMBER_HALO=try` in the environment, or as a line in `emberpocket/ember.conf` on a handheld, or the row GLOW on the settings screen (`glow=try` in `settings.txt`). Without the word the
old way is back with the next start, whatever the trial found; its note stays on the card for the next time. It becomes the rule for everybody when the two ArkOS handhelds have been through it (one line in `way_wish()`).

*The trial:*

A program that a driver has never seen can hang it, in its compiler or in a picture, draw something else, or be slower. That holds for the dispatch, and it holds for the three passes of 19.3 as well: the two ArkOS handhelds have drawn with
the seven passes since there is a display, and with nothing else. So there are four ways, and a start that finds trouble on one goes to the next:

| | What | Who takes it |
|---|---|---|
| dispatch | the glow in one dispatch, the rest in the passes of `three` | where it is the same picture for clearly less |
| three | three small passes and the window (19.3) | where the dispatch is not to be had |
| seven | the seven passes of 2026, their texts frozen (`display_seven.inc`), the same bytes as the old program's | where the three are not to be had; where no note can be written |
| flat | no programs of ours: the picture without a look, as with `--display off` | where the seven hang, too |

**The rule: whatever hangs or fails the first time costs the player one start, and never a file deleted by hand; and a driver that is well loses nothing for good.**

*The note.* One line of 260 bytes in `shader_programs/dw_*.txt`, one file for each device, driver and text of the programs. A start writes what it is about to do before it does it:

| `at=` | Meaning | If the start ends here without a word |
|---|---|---|
| `build` | the way's programs are built; the first time its whole picture is drawn once, and held against the surer way's | a failure |
| `compare` | the seven are built only to hold the three against them | the three stay, not compared |
| `ready` | built, no picture in hand: the cart loads, or a game without any light is played | nothing |
| `draw` | the first picture is in hand (for a way that is new here the first with a glow, too) | a failure |
| `shown` | a picture with a glow came to the screen and the chip was through with it | nothing for a way that was good; for a new one three in a row are a failure |
| `done` | 60 of them, or five seconds since the first (a picture that stands still), or an orderly end: the way is *good* | - |
| `hung`, `crashed`, `refused`, `lost` | a fault that was seen | a failure |
| `slow=1` | a step has stood for three seconds | a failure, wherever: who switches off now has not switched off a game |

- **A new way goes one way down with its first failure. A way that was good goes with the second in a row,** no good start between them. The first may be the power switch in the wrong tenth of a second or a battery that gave up; nothing
  tells these from a machine that stood still altogether. When a new way fails, the ones below it are not charged for it.
- **The seven count as good from the beginning:** every handheld drew with them.
- **Up again.** A way that was lost is tried once more after twenty good starts on the lower one, three times at most, and after an update of the program (its build number is in the note), which begins the count anew. A lost way
  that hangs again costs what it cost the first time. What was *measured* (not cheaper, not the same picture) is no loss and not tried again. The player can ask for a new trial at any time: settings screen, GLOW, TRY ANEW.
- **A lost context** costs nothing the first time in a start: a wake from sleep, a cart's own shader. The same way draws the new one, and nothing is tried or compared in a game that runs. The second time in the same start takes it one way
  down, never below the seven.
- **The card is never held against the driver.** Nothing that is asked of it, the note or a saved program, lies inside a step that is watched. Only `build` and `draw` are waited for: two syncs in a start with a good way. `ready`, `shown` and
  `done` are written by the watch's thread. A card that takes six seconds for each sync makes the start longer and changes nothing else.
- **Who does not hold the note neither tries nor watches nor starts itself again.** Two programs on one folder: the first has the note (a lock that goes with the program); the second draws with what is known to be good. Where no note can be
  written it is the seven. Both are then as they would be without the word: a driver that hangs there stands. (The second program had a watch once, whose pictures were not counted: it took a running game for a start that had shown nothing,
  and started it again.)
- **A crash** in a step of the display's is noted by the program's handler for crashes, and not written against the cart (the JIT guard). The second in a row is, too: a cart that spoils memory can crash the driver. A crash anywhere
  else, a cart that dies while it is loaded, says so in the note, and the start it ended counts for nothing.
- **A new driver or new texts** have a note of their own. So has the other handheld when the card moves: the device's number is in the name.
- **A note that cannot be read** means the seven, and up again from there. Where none can be written (a full card, one that is read only) nothing is tried or watched: the seven.

*The first start on a chip nobody has tried:* the three passes are built and drawn once; the seven are built and the same made-up picture held against them (at most 8 of 255 apart; it is 2); the dispatch is built and held against the
three (at most 4); both are timed ten times in turn. The dispatch is taken when its time and its work for the processor together are at most four fifths of the passes' and nobody waits more than a quarter longer. Later starts build their
own way and compare nothing.

*The watch.* While a way is on trial the drawing thread says when it goes into a step of the display's and when it is out again: two numbers in memory. A thread looks at them once a second, later once in two. Each
program's build, each comparison, each picture and each swap is a step of its own. When one has stood for three seconds the thread writes that down; when it takes longer than fifteen it writes `hung`, and as long as this start has shown no
picture at all, it starts the program again in its own place (`execve`, every file of the old one closed): with the same way once more when that was good, else with the next. A good way that hangs for ever is through after two of these, the whole
ladder after four or five. Nobody has to switch the handheld off before a dark screen. A game that runs is never started again: its next start
takes the surer way. A step that comes back after all takes the word back. A crash of the drawing thread inside a step is noted by the program's handler for crashes. What a cart's own
shader does, also in the one pass it shares with the display, is no step of the display's and is never held against its way; but a context that is lost over it is, for nothing tells the two apart.

*Why fifteen seconds.* Measured on the ANS13 as on a chip nobody has tried, with no saved program, nothing of the card in memory and the chip at rest: the longest step is the build of the dispatch, 1.2 s; the next are the builds of the
three passes, 0.2 to 0.25 s each; the whole first start of the display 2.5 s. With six endless loops on its four cores the longest took 1.8 s, with twelve 4.1 s. So a step has thirteen times what it takes, and nearly four times the worst that could be made;
what is left is for an older compiler and for a card that rests for some seconds while a program is saved. A step that is given up although it would have come back costs a start of the program's own and one way down. Every step has the whole time for itself: how many there are does not matter.
A later start on such a chip brings the display up in 15 ms (13 on the known one) and waits twice for its note; what that takes on a slow card was not measured, for the bench writes nothing to the card.

*The known chip* (Mali-G31 with r13p0) is compared once, at its first start, and that is all that is ever written. There is no watch, and nothing takes the dispatch back: not the switch, and not a lost context (a cart's own shader
that takes too long loses it just as well, and here the dispatch has been measured and looked at).
It has a note of its own: what a trial found on this chip (`EMBER_HALO=try`) counts for the next trial and for nothing else.

*Words:* `EMBER_HALO=compute`, `=gpu` (the three), `=seven` or `=flat` says the way and nothing is noted; `=try` learns on any chip. `DISPLAY halo=...` in the log says what was chosen and why.

*Tests.* `display_way_test` has a made-up driver. It stands a start on every rung, lets it hang at every call, seen by the watch and seen by nobody, in the first, second and third start of a row, and asks the next start for its pictures and
for its way; lets each thing of the driver hang in a hundred starts; switches off in every state of the note; kills and crashes; loses contexts at every age; spoils notes and cards; counts the good starts up to the next try; puts two
programs on one folder. `test_halo_trial.sh` runs the real program on a graphics driver with faults on demand (`fault_egl.cpp`, a library that stands where SDL looks for libEGL; nothing of it is in the program): the start in its own place,
a running game that is never started again, the second program's neither, the marks of the cart and the launcher, the power switch, a card of six seconds a sync, the settings screen. `pocket_display_gl_test` holds the seven to the reference's limits.
*On the handheld* (ANS13, real screen, the driver's faults made by a layer before it): a first and a later start; a way that was good and hangs once (the program starts again with the same way and goes on); a lost context; a swap that hangs
in a running game (it stands until it is switched off); the window's own program hanging for good, where the way had been good and where nothing was ever tried: down to the flat picture by itself, and flat at once in the next start. Only
on a desk computer: a good way that hangs after a first dark picture was shown, so that the start stands and the next one finds it out. On the handheld the launcher had shown nothing yet when it hung, and it started again by itself.
Where the rule does not hold: a machine that stands still altogether, the watch with it, costs two starts where the way was good, three when it happens between a new way's first picture with a glow and its settling, and is never found out
later, for that looks like a player who has had enough. And a driver whose swap hangs leaves nothing to draw with: the flat picture is swapped, too.

On the real chip, told to forget that it is known (`EMBER_HALO=try`): the same picture to 2 of 255, and 1.8 ms (0.6 of them work of the drawing thread) against 2.9 (1.8) of the three passes; against the seven it was 1.7 to 3.4.

### 19.3 Three small passes instead of seven (the web page; natively after a trial)

| | Target | What |
|---|---|---|
| P1 first | 240x144 | left the cells, as before (the colour, and how much halo it takes); right of them the emission, 80x72 |
| P2 across | 120x72 | both levels of the halo blurred sideways: left level 1, right level 2 in its 40 columns |
| P3 down | 120x72 | both blurred downwards and added: the halo, in the left 80 columns |
| P4 window | the window | as before (17.2) |

- **What does not wait for each other shares a target.** Cells and halo take the same two thirds of their targets, so the window's pass reads both with the one coordinate it had, and costs the chip what it did.
- **Level 2 in one go each way.** It was level 1 halved, blurred again and stretched: four steps, each waiting for the one before. What one column of the emission adds at the end is the product of these steps, so they can be
  worked out before: 24 weights for each column and row, in a table texture of 12 x 112 (`haloTable`, `halo_table`). The edges need rows of their own: every step repeats its last texel there, and with one set of weights for
  all the window was up to 13 of 255 off at a border.
- **The picture.** Against `ref.py` at most 3 of 255, and the mean difference where it glows is smaller than that of the seven passes. In the browser all test pictures, three looks, old against new: at most 2 of 255, 1.3 % of the
  bytes differ at all. On the handheld's chip the same moment of Ridge Run, Mosskeep and Cinder Run: at most 2, 0.03 to 0.05 in the mean. Worked out in light in one go the wide level came out a little brighter than through square roots step by step; `LEVEL2` (0.96) takes that away.
- **A picture that a shader drew** brings its cells along (the fused pass). Without a halo no small pass is left then. With one P1 is needed for the emission anyway and makes the cells once more beside it (23,040 cells are nothing for
  the chip), so that the window finds both where it always does, and the picture is byte for byte that of the separate passes.

### 19.4 Less for every picture, on every way

- The border's four strips are one draw.
- Of a picture in memory the rows from the first to the last that are not what the chip has are sent, in one call, and two copies take turns. In the moving games a tenth to a half of the rows change. (Every stretch of rows in a
  call of its own was no better than the whole picture: the driver takes 0.1 ms for the call, however small.)
- A uniform that stands is not set again.
- The loop waits for the next tick where the picture is done. It used to go round once more to find out that nothing was due, and asked the system for events and the pads for their state on the way.
- **A picture that is the same as the one before does not go to the chip at all.** It was so before; on the pause screen the driver's threads do nothing. But the menu never had such a tick: its twelve sparks took turns, four in
  every tick. Now they move together in every third, as fast as before, and the blinks change in such ticks too: the picture changes in 33 % of the ticks and not in 80 %.

### 19.5 What it gives

The same program before and after in turn on the ANS13, sound on, processor time of all threads a sixtieth of a second in ms:

| | Passes, before | Passes, now | Dispatch, before | Dispatch, now |
|---|---|---|---|---|
| Ridge Run | 13.5 | 10.1 | 8.0 | 8.0 |
| Mosskeep | 9.9 | 6.6 | 4.9 | 4.7 |
| The menu | 8.6 | 2.7 | 3.8 | 2.0 |

(4.2 ms of Ridge Run are its music.) The ArkOS handhelds would save 3.3 ms a picture with the three passes and about 5.3 with the dispatch, once the trial has been made there (19.2); without it they draw with the programs they had; the menu's wakes fall from 237 to 82 a second in the driver's thread.

**What the game's thread does for a picture,** ms, Ridge Run and the menu, with a clock at every step (the clock itself is in the numbers, about 0.1 in all):

| | Ridge Run before | now | The menu before | now, three ticks for a picture |
|---|---|---|---|---|
| The game's tick | 0.79 | 0.77 | 0.21 | 0.61 |
| Events, pads, health of the driver, the loop | 0.32 | 0.24 | 0.27 | 0.52 |
| Has the picture changed, does it glow | 0.08 | 0.07 | 0.07 | 0.15 |
| Sending the picture | 0.27 | 0.23 | 0.27 | 0.28 |
| Halo and cells, one dispatch | 0.33 | 0.31 | 0.31 | 0.31 |
| Window: clear, border, picture | 0.50 | 0.42 | 0.43 | 0.44 |
| Swap | 0.63 | 0.55 | 0.56 | 0.57 |
| With passes in place of the dispatch | 3.31 | 1.23 | | |

Nothing large is left that is ours: the last five rows are the driver's work for its calls. The pause screen makes no call at all.
