# plan_MUSIC_MIX: S3–S6 Mix Engine Architecture (Pad Lane, Shared Reverb, Bus Glue & Kick Ducking, Rollout)

**Status:** S3–S5 Ember DSP foundation & plan landed (PR #108, branch `feat/music-mix-s1-s2`). S1 (bass/balance tuning) and S2 (`tools/music_balance.cjs`) land in parallel. This document specifies the exact ABI, tune-text syntax, voice budget, and wiring needed to ship S3, S4, S5, and S6 on native, web, Music panel, and Hearthbox with zero regression to existing tunes or SFX.

## 0. Shipped Ember DSP Scripts (This Branch)

Both scripts live beside the existing lane filters in `examples/filters/`, obey the exact same `@realtime` / `AudioContext` / `ember_aot` / WASM `--profile audio` ABI, allocate zero memory, contain zero `rodata`, flush denormals per sample (`1e-24 -> 0`), sanitize NaN/Inf/overflow inputs and outputs, and use **only** `abs_f64`, `exp_f64`, `log_f64` (zero new WebAssembly imports required in `web/console/filter_worklet.js`).

- [`examples/filters/reverb_room.ember`](../../examples/filters/reverb_room.ember) — shared 4-line Hadamard FDN room reverb (`Size`, `Damp`, `Mix`, `PreDelay`, `LowCut`, `Quality`, `Width`, `Output`, `Bypass`; ~88 KiB fixed `f32` delay buffers; Eco mono mode for RK3326 handheld, Good stereo mode with 2 series Schroeder allpasses for desktop/web).
- [`examples/filters/bus_glue.ember`](../../examples/filters/bus_glue.ember) — music-bus-only gentle soft-knee glue compressor + kick sidechain ducker (`Threshold`, `Ratio`, `Attack`, `Release`, `Knee`, `Makeup`, `DuckAmt`, `DuckRel`, `Bypass`, `KickTrig`, `Mix`, `Output`, `Quality`; supports both external audio sidechain buffers and zero-copy sequencer trigger counter `KickTrig` on param 9; soft-clip safety ceiling capped at `±0.99`).

> Note: Existing `examples/filters/assemble.sh` and the four shipped lane filters (`howl`, `cascade`, `prism`, `squelch`) are untouched so `filter_scripts_assembled` and all existing filter tests remain byte-identical.

---

## 1. S3 — Pad Lane (`pad W V`)

### 1.1 Tune-text syntax

Extend the header and `section` option list in `console/core/console_music.inc` (`parse_head_opts`) and add a 5th optional row lane:

```text
tune NAME [tps N] [key K] [mode M] [lead W V] [bass W [V]] [pad W [V]] [glide G]
pad  <chord-or-rest-row>
```

- **Header option `pad W [V]`**:
  - `W`: `square | pulse | triangle | saw` (default `triangle` — warm, soft, least masking).
  - `V`: `1..15` (default `6`, sitting well below `lead` 8–12 and `bass` 10–14).
  - `section` inherits `pad W V` from the main tune and may override both `pad W V` and the `pad` row.
- **Row syntax (`pad`)**:
  - Uses the exact same bar grid (`16` steps/bar, `|` bar divider, max `8` bars / `kTuneRow = 135` bytes).
  - Tokens:
    - `-` rest (closes any held pad chord).
    - `.` hold previous chord.
    - `0`..`6` play a sustained scale triad built on chord degree `c` (`c`, `c+2`, `c+4`, voiced in octave 3–4 starting at `tm - 12`, keeping sub-200 Hz clean for the bass).
    - `c` follow the current bar's chord (`sv.chords[b]`), so a single `c...............` plays whole-bar pads automatically.
- **Backwards compatibility**: Tunes without `pad` have `len[4] == 0` and emit zero extra records — byte-for-byte identical to today.
- **Validation errors** (single `music:` log line):
  - `pad needs a wave (square pulse triangle saw) and optionally a volume 1..15`
  - `pad: the row is longer than 8 bars`

### 1.2 Voice-budget design (never cuts SFX!)

Today `AudioScheduler::kMaxVoices = 8` (`console/native/pocket_audio.hpp:99`) and `MAX_VOICES = 8` (`web/console/audio.js:18`). A 3-note triad on top of lead + bass + arp + kick + snare + hat would starve SFX if it shared the same 8-voice pool naively.

**Design (zero SFX cuts):**
1. **Dedicated pad voice reservation vs separate cap**:
   - Raise internal pool to `kMaxVoices = 12` (or keep `8` main voices + `3` dedicated `pad_voices_[3]` — **preferred**: zero change to existing 8-voice stealing semantics for old tunes!).
   - With `pad_voices_[3]`: a pad chord allocates strictly within the 3 pad slots (voice-stealing only the oldest pad note when a new chord enters). It **never** touches the 8 main voices, so **SFX, lead, bass, arp, and drums can never be cut by pads**.
   *Built as a pool of six (2026-12-24): a chord starts exactly when the hold of the one before ends, so with three voices every change cut the sounding chord at full level. Two triads let it play its release.*
2. **Envelope**: Pad voices use a slow, lush envelope (`attack = 45 ms`, hold across the chord run, `release = 180 ms` exponential), keeping transients soft so the lead and drums poke cleanly through.
3. **Optional gentle stereo detune (Quality 1 only)**: ±6 cents across outer triad notes widens pads without eating extra voices; Quality 0 (handheld RK3326) keeps single-oscillator mono for minimal CPU. (Since 2027-01-02 on the handheld, too: the detuned voices cost the same.)
4. **Stream encoding**: Mark pad records using a dedicated flag bit in `field 0` (no change to `kAudioFields = 5`, `kAudioWaveMask = 7`, or existing `kAudioLaneShift = 22`). Proposed: reserve bit `31` or extend `kAudioLaneMask` to 3 bits when paired with a future stream bump; simplest zero-break option is `kAudioPad = 1 << 11` (currently unused between `kAudioSlide = 16` and `kAudioGlideShift = 12`), checked by `AudioScheduler::start_voice` and `web/console/audio.js`.
5. **Mute/gain**: Extend `lane_vol[4]` to `lane_vol[5]` (`music_lane(4, vol)` controls pad level).

---

## 2. S4 — Shared Ember Reverb (`reverb <size> <damp> <mix>`)

### 2.1 Tune-text syntax

Optional per-tune / per-section directive (parsed alongside `filter` in `console_music.inc`):

```text
reverb <size 0..15> <damp 0..15> <mix 0..15>
send   <lead|bass|arp|pad|drums> <0..15>
```

- `size`, `damp`, `mix`: integers `0..15`, mapped linearly to `0.0..1.0` for `reverb_room.ember` params `0`, `1`, `2`.
- Default when omitted: reverb off (zero CPU cost, zero buffer touch — bit-identical to today!).
- Default per-lane sends when `reverb` is present and no `send` lines are given:
  - `lead`: `5` (0.33)
  - `pad`: `10` (0.67)
  - `arp`: `4` (0.27)
  - `drums`: `2` (0.13 — tiny room glue on snare/hat, skip kick!)
  - `bass`: `0` (keep low end tight & mono!)
- **One shared reverb tank** for the entire console music bus (never one reverb per voice or per lane!).
- **Data plane**: Add `EC_API const int32_t* ec_audio_mix(void);` returning a compact 16-int32 snapshot at the end of each tick:
  - `[0..2]` reverb `size`, `damp`, `mix` (`-1` or `mix==0` = off)
  - `[3..7]` per-lane sends `lead, bass, arp, pad, drums` (`0..15`)
  - `[8..10]` glue `amount, thresh_idx, makeup_idx` (see S5)
  - `[11..12]` duck `amount, release_ms`
  - `[13..15]` reserved `0` (plus `kick_trig` edge detected from drum kick records `f0 == 140, f1 == 45` or explicit bit in `ec_audio_mix()[13]`)

### 2.2 Handheld / safety policy

- On RK3326 handheld: force `reverb_room.ember` param `5` (`Quality`) = `0` (Eco: no Schroeder allpass diffusers, mono wet sum).
- Hook into the existing `AudioScheduler` safety cut (`cut_ratio_`, `load_ewma_`): if total Ember DSP load exceeds budget, reverb cleanly crossfades off before any lane filter or audio sample drops.
- Bypass/idle skip: when no lane has non-zero send and wet peak has stayed `< 1e-5` for `100 ms`, skip calling `process32` completely (0% CPU during silence or dry tunes).

---

## 3. S5 — Ember Glue Compressor & Kick Ducking (`glue` + `duck`)

### 3.1 Tune-text syntax

```text
glue <off|gentle|warm|punch> [mix 0..15]
duck <amount 0..15> [rel 20..500]
```

Preset mapping into `bus_glue.ember` parameters (all overridable later via Music panel / Hearthbox):

| Preset | `Threshold` (dB) | `Ratio` | `Attack` (ms) | `Release` (ms) | `Knee` (dB) | `Makeup` (dB) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `gentle` | `-14.0` | `2.5` | `12.0` | `120.0` | `6.0` | `1.5` |
| `warm` | `-18.0` | `3.0` | `15.0` | `160.0` | `8.0` | `2.5` |
| `punch` | `-16.0` | `4.0` | `25.0` | `90.0` | `4.0` | `2.0` |

- `duck <amount 0..15> [rel 20..500]`:
  - `amount` maps `0..15` -> `DuckAmt 0.0..1.0` (`0` = off, `15` = `-12 dB` max duck).
  - `rel` maps directly to `DuckRel` (default `140 ms`).
  - Uses **`bus_glue.ember`'s `KickTrig` counter (param 9)** inside `AudioScheduler` and `filter_worklet.js`: whenever the drum lane emits a kick hit, the scheduler increments `KickTrig` — **zero extra sidechain audio bus copy needed**. External DAW/VST hosts (Hearthbox) can also feed the real kick bus into `sidechain_buffer_ptr`.
- **Routing (critical)**:
  ```text
  lead + bass + arp + pad + drums
        │
        ├──(per-lane filter: howl/cascade/prism/squelch)──┐
        ├──(per-lane send * amt -> shared reverb_room)────┤
        ▼                                                 ▼
    [music_bus] ──► [bus_glue (glue + kick duck)] ──► (+) ──► master * kMaster ──► comp_ ──► out
                                                       ▲
                                                  [sfx_bus (dry, never ducked or compressed by bus_glue!)]
  ```
  - SFX bypass **both** `reverb_room` and `bus_glue` completely, guaranteeing game hits always stay dry, immediate, and punchy.

---

## 4. Exact Files to Wire S3, S4, S5, and S6

### 4.1 Native console & core
- `console/core/ember_console.hpp` — add `kAudioPad` flag, `kFilterLanes` note, and declare `EC_API const int32_t* ec_audio_mix(void);`.
- `console/core/console_internal.hpp` — extend `Tune` / `TuneSection` with `pw, pv`, `row[5]` / `len[5]`, `MixSpec` (`reverb`, `send[5]`, `glue`, `duck`), `lane_vol[5]`, and `mixtab[16]`.
- `console/core/console_music.inc` — parse `pad`, `reverb`, `send`, `glue`, `duck`; emit pad triad notes and kick trigger counter; export `ec_audio_mix()`.
- `console/native/pocket_audio.hpp` — add `pad_voices_[3]`, separate `music_bus_[kChunk]` vs `sfx_bus_[kChunk]`, `reverb_bus_[kChunk]`, and extend `LaneHook` (or add `MixHook`) for `reverb_process` + `glue_process` + `kick_trigger`.
- `console/native/pocket_filters.{hpp,cpp}` — instantiate `reverb_room` and `bus_glue` from `fp::aot::builtinFilters()` (1 instance each — tiny memory!), pass `Quality = 0` on handheld.
- `examples/filter_plugin/aot/CMakeLists.txt` & `examples/filter_plugin/aot/builtin.cpp` — add `reverb_room` and `bus_glue` to `FP_FILTERS` and `builtinFilters()` (keeping existing 4 indices `0..3` unchanged!).

### 4.2 Web console & AudioWorklet
- `tools/build_filter_modules.sh` & `tools/build_filter_modules.cjs` — append `reverb_room.wasm` and `bus_glue.wasm` (compiled via `ember_cli emit-wasm --profile audio`).
- `web/console/filter_worklet.js` — register `ember-reverb` and `ember-glue` `AudioWorkletProcessor`s using the exact same `ember` import table (`tan_f64`, `exp_f64`, `log_f64`).
- `web/console/audio.js` — route `isMusic` voices through `musicBus` -> `reverbSend` + `glueNode` -> `master`; keep SFX voices connected straight to `master`; schedule `kickTrig` AudioParam on kick events; allocate pad voices from a 3-slot cap so SFX are never stolen.

### 4.3 S6 — Rollout, Music panel, and Hearthbox
- **Music panel** (`web/console/music_kit.js`, `web/console/ide_music.js`, `web/console/console.css`):
  - Add Pad row toggle/wave/volume in the pattern editor & `printText()` emitter.
  - Add compact Mix strip: Room (`Size`, `Damp`, `Mix`), Bus Glue preset (`Off/Gentle/Warm/Punch`), Kick Duck (`Amount`, `Release`).
  - Keep page-boot lazy loading invariant (nothing new loads until the Music panel opens).
- **Hearthbox VST3** (`examples/music_plugin/hb_params.hpp`, `hb_engine.hpp`, `hb_engine.cpp`, `hb_screen_parts.cpp`):
  - Note: Hearthbox already has a `Chords` bus (`kBuses = 6`: Mix, Lead, Bass, Arp, Chords, Drums) — map `pad` directly to `Chords`!
  - Instantiate AOT `reverb_room` and `bus_glue` on Hearthbox's master mix bus (feeding the real `Drums` kick sub-bus into `bus_glue`'s `sidechain_buffer_ptr`), and expose Mix controls in the `PARTS` / `SETUP` page.
- **Rollout order & verification**:
  1. Ship S1 + S2 (bass balance fixes + `tools/music_balance.cjs` CI gate).
  2. Land S3 `pad` lane + parser/stream/voice-isolation unit tests (`console_headless_test`, `audio_test.cjs`).
  3. Land S4 `reverb_room` + S5 `bus_glue` behind `fp_aot` + `filter_modules.js`, gated by `mix_dsp_test` (impulse decay, NaN/Inf recovery, peak reduction, kick ducking, idle skip, RK3326 `< 10%` single-core budget).
  4. Enable Mix defaults selectively on showcase carts (`cinder_run`, `ridge_run`, ambient/puzzle carts), re-run `tools/music_balance.cjs`, verify handheld CPU headroom, and ship Music panel + Hearthbox controls.

---

## 5. Measured DSP Verification & CPU Cost

Verified against the `feat/music-mix-s1-s2` compiler built out-of-tree (`ember_cli`, `ember_aot`, `kAudioPassRecipe`, and all `cg.audio` flags enabled; zero changes to existing repo files).

### 5.1 Build & ABI verification

| Script | `emit-wasm --profile audio` | WASM imports | `ember_aot` (dual-base identical) | `rodata` | `save_state` |
| --- | --- | --- | --- | ---: | ---: |
| `examples/filters/reverb_room.ember` | 18,768 bytes, 12 fns, 19 pages | `exp_f64`, `log_f64` | 55,616 code B, 90,392 global B, hash `e1c07d6d4af40cb5` | 0 B | 176 B |
| `examples/filters/bus_glue.ember` | 16,453 bytes, 13 fns, 18 pages | `exp_f64`, `log_f64` | 51,376 code B, 280 global B, hash `4c3b8f62cea23523` | 0 B | 192 B |

Both scripts emit **zero** new WebAssembly imports (strict subset of `web/console/filter_worklet.js`'s existing `tan_f64`, `exp_f64`, `log_f64` table), zero `rodata`, and identical machine code across dual-base AOT recompilation.

### 5.2 Signal verification (48 kHz, 512-sample blocks)

- **`reverb_room.ember` — PASS**:
  - `impulse_good_stereo` (Size 0.50, Damp 0.45, Mix 1.0, Q1): `bad=0`, `peak=0.0825`, tail decay `early=0.00189 > 1.5s=0.00000 > 2.5s=0.00000`, stereo decorrelation `mean|L-R|=0.00010`.
  - Extremes (`Size=1.0/Damp=0.0`, `Size=1.0/Damp=1.0`, `Size=0.0/Damp=1.0` Eco mono): `bad=0`, `peak <= 0.0861`, zero ringing blowout.
  - `chord_good_stereo` & `chord_eco_mono`: `bad=0`, `peak=0.4579` / `0.4687`, smooth tail decay.
  - `poison_nan_inf_recovery` (NaN, `+Inf`, `-Inf`, `1e30`): `bad=0`, `peak=0.3967`, instant tank reset & recovery.
  - `get_latency=0`, `get_tail=49808`, `save_state`/`load_state` round-trip (`176 B`) clean.
- **`bus_glue.ember` — PASS**:
  - `glue_hot_burst` (`1.15` peak sine burst into `-14 dB`, `3:1`, `6 dB` knee): `bad=0`, `out_pk=0.990` (zero clipping), `gr=-7.88 dB`, `max_delta=0.0511`.
  - `duck_kick_trig` (param 9 `KickTrig` counter, `DuckAmt=0.70`, `DuckRel=140 ms`): `bad=0`, `pre=0.1842` -> `duck=0.0812 (-7.11 dB)` -> `recov=0.1818 (-0.11 dB)`, `max_delta=0.0160` (click-free).
  - `duck_ext_sc` (external sidechain buffer): `bad=0`, `pre=0.1842` -> `duck=0.0750 (-7.80 dB)` -> `recov=0.1804 (-0.18 dB)`.
  - `poison_nan_inf` (NaN, `+Inf`, `1e35`): `bad=0`, `peak=0.5665`.
  - `get_latency=0`, `get_tail=0`, `save_state`/`load_state` round-trip (`192 B`) clean.

### 5.3 CPU benchmark vs shipped filters & RK3326 budget

Measured steady-state (4 s @ 48 kHz, 512-sample blocks, best of 5 runs, x86_64 host, exact `kAudioPassRecipe` + `cg.audio` flags):

| Script | Mode / Ch | ns / sample | % of 1 core @48k (host) | vs shipped `cascade_vst` Eco |
| --- | --- | ---: | ---: | ---: |
| `cascade_vst.ember` *(shipped ref)* | Eco 1x, mono | 838.9 | 4.03% | 1.00× |
| `howl_vst.ember` *(shipped ref)* | Eco 1x, mono | 572.3 | 2.75% | 0.68× |
| **`reverb_room.ember`** | **Eco, mono** | **402.9** | **1.93%** | **0.48×** |
| `reverb_room.ember` | Good, stereo | 594.9 | 2.86% | 0.71× |
| **`bus_glue.ember`** | **Eco, mono** | **275.7** | **1.32%** | **0.33×** |
| `bus_glue.ember` | Good, stereo | 454.9 | 2.18% | 0.54× |

- **Host / desktop / web budget**: Combined Eco (`reverb_room + bus_glue`) is **3.25%** of 1 core @ 48 kHz (Good stereo combined: **5.04%**) — well inside the `< 10%` single-core target.
- **RK3326 Cortex-A35 handheld note**: `examples/filter_plugin/aot/ember_aot.cpp` records a shipped lane filter at ~45% of one RK3326 core before AOT tuning. Scaled conservatively by the `cascade_vst` ratio above, `reverb_room` Eco (`0.48×`) and `bus_glue` Eco (`0.33×`) both avoid per-sample `tan_f64`/`exp_f64`/`log_f64` (control math runs every 32 samples). **Do not ship both active alongside a lane filter on RK3326 without first benchmarking on real hardware / `qemu-aarch64 -cpu cortex-a35`**; keep handheld defaults behind `AudioScheduler`'s safety cut + idle skip (`Quality = 0`, auto-bypass when silent/dry).
- **Next low-hanging optimization** (if handheld benchmarking wants even more headroom): move `reverb_room` and `bus_glue` from `audio_load_sample` / `f64` loop state to block-level `f32` SIMD/native helpers or fuse `rv_d0..d3` ring updates inside a single `w` counter when `size` is steady, plus run `ctrl` updates once per 512-sample block when no `param_change` events are pending.
