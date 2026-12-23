# plan_FILTER_LAB: a filter lab on the VST harness path, four classic-circuit filters in Ember, and how they could reach the console's music

**Status:** plan, 2026-12-21. Branch `feat/filter-lab` (from `origin/master` 2c27980). Line references are to that
commit. Nothing in this plan is built yet; the measurements in section 1.4 were made with throwaway probes (Appendix A).

**The user, 2026-12-21, verbatim:** "You know what else we need, I think, is filter emulation like the famous Korg
filter. And if it's not too crazy, maybe we should use our live audio VST system as the basis for designing our
filters. Set up a test harness where you can enter in spectrums and analyze the results to see if your filters are
behaving correctly and create the code in an Ember script for each filter. Then you can just drop them in place for
use in our music system."

**Tracking:** ROADMAP section "Filter Lab and Classic Filter Models (user-requested 2026-12-21)" (`docs/ROADMAP.md#L2558-L2569`) and the TODO item
"Filter Lab and Classic-Circuit Filters in Ember".

## 0. Summary

**What gets built (sections 2 to 5):**

1. **`filter_lab`**, a command-line lab. It compiles a filter script with the same code the VST wrapper uses
   (`EmberVst3::ProcessPlan::compileSingleScript`: same JIT, same `@realtime` sema, same `audio_*` and math natives).
   It then runs test signals through the script and checks the results. A script that passes the lab runs unchanged
   in the VST wrapper, with hot reload.
   - **Test signals are entered as spectra:** white, pink or brown, a tilt in dB per octave, or breakpoints
     (`points:30/-24,300/-12,3000/-12,15000/-36`). They can be played as periodic multisines or as noise. There are
     also log sweeps, sines, harmonic combs, band-limited saw, square and pulse waves at a pitch, and impulses.
   - **It measures:** magnitude and phase response, the -3 dB point, slope, resonance peak and Q, self-oscillation
     onset and pitch tracking, THD and the harmonic profile against level and drive, aliasing, large-signal agreement with
     the circuit's own differential equations (`nlref`, section 10), DC, stability under
     torture, denormal hygiene, zipper and click behaviour, block-size invariance, channel independence, hot-reload
     continuity, sample-rate changes and CPU cost.
   - **It compares** against built-in reference models: each circuit's linear analog prototype, its exact
     trapezoidal (TPT) twin, per-filter targets for the nonlinear behaviour, and a finely stepped RK4 integration of
     each circuit's equations as the large-signal ground truth.
   - **It reports** PASS or FAIL per check, a Markdown report with SVG plots, CSV data, and WAV renders for listening
     (the PNG spectrogram of the plan was not built; section 10).
2. **Four filters, each a single self-contained Ember VST script** in `examples/filters/`, named our own way:

   | Script | Our name | Models (named in comments and docs only) |
   |---|---|---|
   | `howl_vst.ember` | **Howl** | the MS-20 filters: the Korg35 Sallen-Key (early) and the LM13600 OTA version (late), low-pass and the real 6 dB/oct high-pass, in series as on the MS-20 panel |
   | `cascade_vst.ember` | **Cascade** | the four-pole transistor ladder (Moog), with pole-mixing modes |
   | `prism_vst.ember` | **Prism** | the two-pole state-variable filter of the Oberheim SEM: an LP-notch-HP morph and band-pass |
   | `squelch_vst.ember` | **Squelch** | the diode ladder in its TB-303 configuration (one top diode, bottom capacitor halved) |

   - Every filter is zero-delay-feedback (trapezoidal, prewarped) and has the circuit's nonlinearities where the
     circuit has them. Oversampling is 1x or 2x, selectable (the plan's 4x stage was cut; section 10).
   - Each filter's per-sample core (`fx_coeffs` and `fx_tick`, between `@filter-core` markers) is written in a **DSP
     subset**: f64 arithmetic only, no natives, no libm. So the core can run unchanged in Ember, and if the user chooses,
     it can be translated mechanically to C++ and JavaScript. **Only the core is exact:** given the same `fx_g` and
     `fx_c` (and the same state) the translated cores are bit-identical. The glue around the core (the shared glue in
     `examples/filters/parts/shared_b.ember`) calls `tan_f64` (the prewarped gain, twice per sample), `exp_f64` (four
     calls per sample: the smoother coefficient, the effective cutoff, the input gain and the output gain) and
     `log_f64` (when a Cutoff changes), plus the `audio_*` natives, so the cutoff-to-g mapping and the smoothers are
     NOT in the subset. They need either their own subset implementations (a polynomial `tan`, `exp` and `log` written
     in f64 arithmetic, used by every backend) or a stated tolerance between backends (libm and V8 differ in the last
     bits; section 6.3).
3. **Tests in CTest:**
   - `filter_lab_selftest`: the analysis checks itself against analytic answers.
   - `filter_lab_controls`: a textbook biquad must measure exactly right, and deliberately broken scripts must
     each fail exactly the checks they should (the plan listed 19; 8 filter mutants are built, section 10).
   - `filter_lab_howl`, `_cascade`, `_prism` and `_squelch`: each filter's spec at the quick tier.
   - CTest gates only exact outcomes. Time is printed and gated only on request (`--gate-time`), as the repo does
     elsewhere.

**Music-system integration (section 6, plan only, not built in this job).** The console's music today is a
fire-and-forget voice per record: in `audio.js` a WebAudio node graph, and natively the `pocket_audio.hpp` voice
loop. Neither has per-sample filter code. Measured on this machine (section 1.4), a 4-pole ladder probe compiled by
the VST path costs:

| Implementation | Cost per sample | Ratio |
|---|---|---|
| Ember ARM64 JIT, ladder body | about 815 aarch64 instructions | |
| Ember ARM64 JIT, per-sample `audio_load_sample`/`audio_store_sample` glue | about 350 instructions more | |
| The same maths in C++ (`-O2 -mcpu=cortex-a35`) | about 67 instructions | 12x fewer than the JIT body |
| x64, Ember JIT (tree-walker) | 190 ns | |
| x64, C++ | 19.5 ns | |

The options:

| Option | Native CPU for the shipped filters (projected, 3 lanes, 48 kHz) | Web | Verdict |
|---|---|---|---|
| (a) run the Ember scripts in the audio path: native JIT, and the ThinIR interpreter in an AudioWorklet | 40 to 115% of one A35 core | far slower still | does not fit today |
| (b) a generator that translates the validated Ember cores mechanically into C++ for `pocket_audio.hpp` and JavaScript for an AudioWorklet, with bit-exact parity tests on the cores and tolerance tests on the glue | 3 to 9% of one A35 core | fast | **recommended** |
| (c) a hand port into both languages | the same as (b) | the same as (b) | drifts with every change to the Ember script |

**The user decided on 2026-12-22: option (a).** The filters run in Ember form everywhere: on the JIT natively, compiled
to WebAssembly on the web. (b) and (c) are declined. The table's cost figures for (a) are superseded: the shipped
filters cost several times more than projected, and `plan_WASM_BACKEND.md` 1.2 has the measurements and section 5 the
way to make them fit.

## 1. Ground truth (read from the code at 2c27980, and measured)

### 1.1 The VST compile and run path

- **`EmberModule::compileSource`** (`examples/vst3_wrapper/audio_pipeline.cpp` 201-388):
  - registers `ext_audio` and `ext_math` natives only;
  - runs sema with `PERM_FFI`;
  - requires `process_f32(ctx, frames)` with `@realtime`, and optional `process_f64`, `save_state() -> i64`,
    `load_state(ptr, len)`, `get_latency()` and `get_tail()`;
  - reads `@plugin`, `@param(id, title, min, max, default, units)`, `@preset` and `@sidechain` (`extractMetadata`,
    81-119);
  - compiles every function with `compile_func` and `safe_defaults()`, so budget and depth checks are on, with a trap
    stub and checkpoint. On x86-64 `compile_func` uses the tree-walker unless `enable_ir_backend` is set (it is not
    set here). On ARM64 it uses the IR backend (`src/codegen.hpp` 311-319, 478).
- **`guardedCall`** (`audio_pipeline.cpp` 390-412): a budget of 10,000,000,000 units per call, more than enough for a
  4096-frame block of any filter here.
- **No imports.** Nothing in the VST path resolves `import`; `watched_files` holds just the script
  (`audio_pipeline.cpp` 481). So each filter script is self-contained (section 3.1).
- **Math natives** (`extensions/math/ext_math.cpp`): `sin cos tan exp log pow sqrt` in f32 and `_f64` forms, plus
  `atan2`, `floor`, `clamp`, `min`, `max`, `lerp`, `fmod`, and so on. **There is no `tanh`.** Saturators are written in
  the script (section 3.3); that is also what makes the generator option bit-exact.
- **The wrapper, not `ProcessPlan`, does two things** (`examples/vst3_wrapper/vst3_ember_processor.cpp`):
  - flushes denormals (`ScopedDenormalDisabler`, 43-71: MXCSR FTZ+DAZ on x86-64, FPCR.FZ on ARM64);
  - scrubs the output, turning NaN into 0 and clamping to +/-16 (`sanitizeBufferF32/F64`, 123-141, used at 839-843).

  A filter whose state went NaN would therefore go silent for good in a DAW, with no error. The lab sees the raw
  output. It sets FTZ/DAZ itself to match the wrapper, and also runs with it off: the console's native audio thread
  sets no FTZ (nothing under `console/native/` touches MXCSR or FPCR). (Corrected 2026-12-22: JavaScript and wasm keep
  subnormals on the main thread, but inside an AudioWorklet Chromium 135 and Firefox 128 flush them to zero;
  `plan_WASM_BACKEND.md` 1.5.)
- **`vst_dsp_harness`'s `run_plan`** (`examples/vst_dsp_harness.cpp` 353-422) hard-codes 48 kHz, 1024 frames and 2
  channels. It splits sample-accurate parameter changes and MIDI events per block, and applies each block's last
  change to the parameter array afterwards. The lab needs any rate, length and channel count, so this function is
  generalised into a shared header (2.2) with the same splitting rule. Otherwise block invariance would mean
  something different in the lab and in the harness.
- **Hot reload** migrates state with `ProcessPlan::migrateStateFrom` (`audio_pipeline.cpp` 949): `save_state` on the
  old plan, then `load_state` on the new one, on the audio thread, allocation-free. If the new plan's `load_state`
  traps, the swap is abandoned.
- **`filter_vst.ember`**, the existing biquad, smooths cutoff and Q per sample with a fixed coefficient of 0.005.
  Its smoothing time therefore depends on the sample rate (about 4.2 ms at 48 kHz, 2.1 ms at 96 kHz). The new
  filters derive the coefficient from the rate (3.2). The lab has a check for this (`glide`).

### 1.2 What the language gives a filter script (compile probe)

A probe script built with this branch's `vst_dsp_harness` (Appendix A.1) compiles through the VST path with all of
these:
- a global array of structs holding a nested `f64[8]` (`global st: Ch[8] = [Ch {...}; 8]`);
- `f64[64]` globals and repeat literals;
- a `const f64[4]` table;
- `@realtime` helpers taking 10 f64 arguments and returning f64;
- inner `while` loops;
- `tan_f64` and `exp_f64`;
- `@sidechain`.

### 1.3 The console's music

- **The record.** A record is five int32 (`kAudioFields`): wave, f0, f1, ms, vol.
  - The core sequencer (`console/core/console_music.inc`) emits each tick's lane notes after the cart's records.
    The lanes are lead, bass, arp and drums (`kLaneNames`, 847).
  - There are dynamic natives already: `music_lane`, `music_tempo`, `music_transpose`, `music_section`, `music_vary`,
    `music_cue`, `music_queue`, `music_duck`, `music_volume`, `music_pause`, `music_stop` and `music_pos`.
- **The web** (`web/console/audio.js` `playOne`, 87-136) builds an oscillator or noise buffer source, a gain envelope
  and (for noise) a `BiquadFilterNode` per record, then lets it go. There is no per-sample script code. `BiquadFilter`
  and `IIRFilter` nodes are linear and cannot model these filters, so a filter on the web needs an
  `AudioWorkletNode`.
- **Native** (`console/native/pocket_audio.hpp` 255-357): `start_voice` and `voice_sample` render up to 8 voices per
  sample. They are summed, then go through the master gain 0.42 and the Chromium-matched compressor. Parity with the
  web is measured by `console/tools/audio_parity/` and the A/B test in `pocket_audio_test`
  (`docs/planning/plan_NATIVE_AUDIO_PARITY.md`).
- **Another job is changing this engine** on `feat/music-slide-lead` (`docs/planning/plan_MUSIC_SLIDE.md` there):
  - it keeps the record at 5 ints;
  - it packs HOLD, SLIDE, vibrato depth and glide time into **bits 3-21 of field 0**, leaving bits 22-30 free;
  - it adds a held, legato lead voice to both synths.

  Anything in section 6 is sequenced after that branch lands and must not reuse its bits. This job does not touch
  the console synths.

### 1.4 Cost measurements (this plan; Appendix A.2 reproduces them)

**The probe.** `ladder_probe.ember` is a 4-pole TPT ladder with one rational saturator on the feedback sum, 1x, mono.
- `bench2` compiles it with `ProcessPlan::compileSingleScript` and runs 512-frame blocks at 48 kHz.
- Its `C++` mode runs the same maths in a non-inlined C++ function.
- Instructions were counted with `qemu-aarch64` 9.2.3 and the `libinsn` plugin, on a static `-O2 -mcpu=cortex-a35`
  build (g++ 12.2.0) against this branch's aarch64 libraries. A run of 100 blocks was subtracted from a run of 300
  blocks, so fixed costs cancel.

| Per sample | aarch64 instructions | Host x86-64 (16 threads, load average 22 to 23) |
|---|---|---|
| Input generation (subtracted below) | 9 | |
| Ember, `audio_load_sample`/`audio_store_sample` per sample, no filter (glue) | about 352 | 25.5 ns including glue |
| Ember, ladder body (total minus glue) | about 815 | about 190 ns |
| C++ `-O2`, same maths | about 67 | 19.5 ns |

Two consequences:
1. The JIT'd Ember is about 12x the C++ instruction count for the same filter body. Two native calls per sample cost
   about 350 instructions on top. So the filter scripts read and write samples once per frame per channel, and do
   everything else in script code.
2. For the console, the generator option (b) is about an order of magnitude cheaper than running the scripts (a).
   Section 6 projects these figures onto the shipped filters.

The host timings were taken on a loaded machine and are indicative only. The instruction counts do not depend on
load.

## 2. The lab (`filter_lab`)

### 2.1 Files and build

| Path | What |
|---|---|
| `examples/vst3_wrapper/plan_runner.hpp` | Shared, header-only. `run_blocks()` streams any number of frames through a `ProcessPlan` at any rate, block size and channel count, with optional sidechain input, splitting sample-accurate parameter changes and events per block exactly as `run_plan` does today. `vst_dsp_harness.cpp`'s `run_plan` becomes a thin wrapper over it; its output must stay bit-identical (its gate is `max_diff=0` on every line). |
| `examples/vst3_wrapper/denormal_guard.hpp` | `ScopedDenormalDisabler` moved out of `vst3_ember_processor.cpp` unchanged, so the processor and the lab share one definition. |
| `tools/filter_lab/main.cpp` | The CLI (2.3). |
| `tools/filter_lab/spec.{hpp,cpp}` | Spec parser (2.4). |
| `tools/filter_lab/fft.hpp` | Radix-2 complex FFT (iterative, f64), real-FFT wrapper, windows (Hann, 4-term Blackman-Harris). Written from the textbook algorithm. |
| `tools/filter_lab/signals.{hpp,cpp}` | Signal generators (2.5). |
| `tools/filter_lab/estimators.{hpp,cpp}` | Multisine, swept-sine, Welch H1 and spectrum analysis (2.6). |
| `tools/filter_lab/models.{hpp,cpp}` | Reference models (2.7). |
| `tools/filter_lab/checks.{hpp,cpp}` | Every check (2.8). |
| `tools/filter_lab/report.{hpp,cpp}`, `svg.hpp`, `png.hpp`, `wav.hpp` | Markdown, SVG plots, a minimal PNG writer (stored deflate blocks, CRC32, Adler32), and a WAV writer (2.9). |
| `examples/filters/*.ember`, `*.flab`, `scores/*.score` | The filters, their specs and their listening scores (sections 4, 2.10). |
| `tests/filter_lab/controls/*.ember`, `*.flab` | Controls and mutants (section 5). |
| `docs/FILTER_LAB.md` | User guide: how to enter spectra and read a report. |

**CMake.** A `filter_lab` target next to `vst_dsp_harness` (`CMakeLists.txt` 808-827), linked the same way:
`ember_vst3_processor` if that target exists, otherwise `audio_pipeline.cpp` with the same include directories and
the `ember`, `ember_frontend`, `ember_ext_audio` and `ember_ext_math` libraries. It sits behind `option(EMBER_FILTER_LAB
... ON)`. No new third-party code; no numpy or matplotlib (none on this machine): all analysis is C++.

### 2.2 How the lab runs a script

- **Compile.** `ProcessPlan::compileSingleScript(source, path, maxBlock = 8192, maxChannels = 2, err)`; a compile error
  exits 3 with the error text.
- **Context.** Each run builds `ember::ext_audio::AudioContext` as the harness does (`vst_dsp_harness.cpp` 389-402):
  - the rate, block size and channels come from the spec;
  - `sample_precision` is 32, or 64 for the `precision` check, which calls `processF64`;
  - parameters are passed by value array, plus per-block change lists;
  - the sidechain carries an optional CV signal.
- **FTZ.** On by default (`ScopedDenormalDisabler`, as in the wrapper). Off in the `denormal` check and under
  `--no-ftz`.
- **Fresh plans.** Every measurement starts from a fresh plan, so global state from a previous measurement never
  leaks. A measurement that needs a settled filter pre-rolls it (the `settle` argument).
- **Raw output.** The lab never sanitises. It records the first non-finite sample (time, channel) and stops that run.
- **Traps.** A trap (`last_trap != None`) fails the check, reporting the trap reason.

### 2.3 Command line

```
filter_lab run <spec.flab> [--tier quick|full] [--out DIR] [--only CHECK[,CHECK...]] [--renders DIR]
               [--no-ftz] [--gate-time] [--seed N] [--no-plots]
filter_lab measure <script.ember> [--param NAME=VALUE]... [--signal "<signal spec>"] [--rate HZ]
               [--model NAME] [--out DIR]
filter_lab render <script.ember> --score <file.score> --out <file.wav> [--rate HZ] [--param NAME=VALUE]...
filter_lab lint <script.ember>...
filter_lab design-halfband --taps N --pass FRACTION [--beta B]     (prints Ember const lines, 3.5)
filter_lab selftest
```

- **Exit codes:**
  - 0: every check passed, and every `expect FAIL` failed;
  - 1: a check failed, or an expected failure passed;
  - 2: a usage or spec error;
  - 3: a compile error or trap outside a check.
- **`measure`** is the direct answer to "enter in spectrums and analyze the results".
  - Give it any signal, including a breakpoint spectrum. It writes the measured magnitude and phase, the
    output spectrum, THD and DC to `DIR/report.md` and plots.
  - With `--model`, it overlays the reference and prints the deviations.

  Example:

  ```
  filter_lab measure examples/filters/howl_vst.ember --param Cutoff=800 --param Resonance=0.7 \
      --signal "multisine spectrum=points:30/-24,300/-12,3000/-12,15000/-36 level=-20 period=65536" \
      --model howl --out /tmp/howl800
  ```

### 2.4 The spec format (`.flab`)

- **Syntax.**
  - One directive per line; `#` starts a comment.
  - Arguments are `key=value` words.
  - A line may start with `[quick]` or `[full]` to restrict it to one tier; unprefixed lines apply to both.
  - Paths are relative to the spec file.
- **Values.**
  - A number, or a list `a,b,c`.
  - Or a range `a..b/n` (n points; spaced logarithmically for keys named `f`, `fc`, `Cutoff`, or any parameter
    whose units are `Hz`, and linearly otherwise; a `lin:` or `log:` prefix overrides this).
  - A key that is a pass rule rather than a sweep (`onset`, and `level` in `selfosc`) reads `a..b` without `/n` as a
    closed interval.
  - Parameters are named by their `@param` title with spaces removed, case-insensitive (`Cutoff`, `HPCutoff`), or by
    id (`#9`).

| Directive | Meaning |
|---|---|
| `filter <path>` | Script under test. |
| `rates <hz>...` | Default 48000. Every check runs at every rate unless it gives `rates=`. |
| `blocks <n>...` | Block sizes for the `blocks` check. Default `1 3 64 128 333 512 4096`. Other checks use 512. |
| `channels <n>` | Default 2. Checks that need one channel say `channels=1`. |
| `set <Param>=<v>...` | Defaults for every check in the spec. |
| `model <name>` | Binds a built-in reference model (2.7). The model reads the plugin parameters it needs by title. |
| `signal <id> <kind> <key=value>...` | Names a signal (2.5). |
| `check <name> <key=value>...` | A check (2.8). Any `Param=value` or range key in a check sweeps or sets that parameter. |
| `expect <check-name>[#n] PASS\|FAIL` | For controls: the expected outcome of the nth `check` of that name (default every one). |
| `render <name> <score>` | A listening render (2.10). |

**An excerpt of `examples/filters/howl.flab`:**

```
filter  howl_vst.ember
rates   44100 48000 96000
set     Drive=0 Quality=0 Output=0 CVDepth=0 Bypass=0
model   howl
signal  ms   multisine spectrum=pink level=-40 period=65536 periods=3 settle=2 lines=48
signal  tone sine f=250 level=-24 seconds=1

check response   signal=ms Mode=0,1 Character=0,1 Cutoff=50,200,1000,5000,15000 Resonance=0,0.5,0.9 against=tpt tol_db=0.05 tol_deg=0.5
[full] check response signal=ms Quality=1,2 deembed=Bypass=1 Cutoff=200..12000/6 Resonance=0,0.9 against=tpt tol_db=0.05 f_hi=0.4fs
check cutoff     signal=ms Mode=0 Resonance=0 Cutoff=50..15000/8 against=tpt tol_cents=5
check slope      signal=ms Mode=0 Cutoff=150 band=4fc..16fc tol=0.3
check slope      signal=ms Mode=1 Cutoff=8000 band=fc/16..fc/4 tol=0.3
check resonance  signal=ms Mode=0 Cutoff=1000 Resonance=0..0.95/8 tol_db=0.3 tol_cents=5 tol_q=0.03
check selfosc    Mode=0 Quality=1 Resonance=1.05 Cutoff=50..5000/9 tol_cents=25 level=-12..-1 onset=0.97..1.03
check contrast   metric=thd signal=tone Mode=0 Cutoff=4000 Resonance=0.5 Drive=0.5 level=-24..-6/4 a=Character=0 b=Character=1 rule=classic_rises_late_clean
check alias      Character=0 Quality=1,2 Cutoff=6000 Resonance=0.7 Drive=1 f=2500 level=0 max_db=-50,-70
check dc         max_dbfs=-80
check stability  scenario=torture seconds=10
check denormal   Cutoff=20 silence=10
check zipper     param=Cutoff
check blocks
check channels
check precision
check reload
check rate_change
check glide      param=Cutoff tau_ms=5 tol=0.10
check cpu
render howl_riff scores/saw_riff.score
```

### 2.5 Signals ("entering spectra")

**Spectrum** (the `spectrum=` key):

| Form | Meaning |
|---|---|
| `white` | Flat. |
| `pink` | -3.01 dB/oct. |
| `brown` | -6.02 dB/oct. |
| `tilt:<dB/oct>` | Any slope. |
| `points:<f>/<dB>,<f>/<dB>,...` | Breakpoints in Hz and dB. Linear in dB over log frequency; flat beyond the ends. |
| `band:<f1>-<f2>` | Flat inside the band, nothing outside. |

**Kinds:**

| Kind | Keys | Notes |
|---|---|---|
| `multisine` | `spectrum level period periods settle lines phase odd seed` | **Periodic**, so the transfer estimate is leakage-free. `period` is a power of two in samples. One line per excited FFT bin, with log spacing of `lines` per octave (default 48) or `lines=all`, and amplitudes from the spectrum. `phase=random` (seeded) or `schroeder` (low crest factor). With `odd=on`, only odd bins are excited and one in four of them is left out at random as a detection line (Pintelon and Schoukens): energy on even bins shows even-order distortion, and energy on the left-out odd bins shows odd-order distortion. `level` is the RMS in dBFS. `settle` periods are discarded. |
| `noise` | `spectrum level seconds seed` | Gaussian noise (Box-Muller from a seeded xorshift), shaped by one FFT of the whole length (rounded up to a power of two), then cut. Not periodic; analysed with Welch. |
| `sweep` | `f1 f2 seconds level fade` | Synchronized exponential sine sweep (Novak et al.), with a 5 ms raised-cosine fade. |
| `sine` | `f level seconds` | `f` snapped to the nearest bin centre of the analysis length (coherent sampling). |
| `comb` | `f0 n tilt level seconds` | Harmonics 1..n of f0 at a slope of `tilt` dB/oct. |
| `tones` | `list=<f>/<dB>,... level seconds` | Arbitrary tones. |
| `osc` | `wave=saw\|square\|pulse25\|triangle f level seconds` | Additive and band-limited: harmonics stop below 0.45 fs, so the input never aliases. |
| `impulse` | `amp` | One sample. |
| `silence` | `seconds` | |

A check can also take `cv=<signal>` for the sidechain CV input (3.2), for example `cv=sine:f=3,level=0`.

### 2.6 Estimators

1. **Multisine transfer.** Average Y_k over the kept periods, then H_k = mean(Y_k)/X_k on the excited bins.
   - The spread of Y_k across periods gives a noise estimate.
   - Energy on bins that were not excited gives the nonlinear distortion level.
   - Exact for a linear time-invariant system, with no windowing.
   - The default estimator for `response`, `cutoff`, `slope` and `resonance`.
2. **Swept sine (Farina; Novak's synchronized form).** Deconvolve by the analytic inverse filter, window the linear
   impulse response, and FFT it to get H.
   - The harmonic impulse responses h2..h5 sit at known negative times, which gives the harmonic responses against
     frequency.
   - Used by `thd` with `method=sweep`, and as a cross-check in the self-test.
3. **Welch H1.** H = Sxy/Sxx with coherence, using a Hann window, 50% overlap and `nfft` (default 16384). Used when
   the signal is `noise`.
4. **Spectrum and harmonics.**
   - A 4-term Blackman-Harris window over a coherent segment, zero-padded 4x.
   - Harmonic amplitudes are the peak bins with parabolic interpolation.
   - THD = sqrt(sum over n = 2..10 of H_n^2) / H_1.
   - **The alias metric** is the one in `plan_NATIVE_AUDIO_PARITY.md` 1.1: the energy farther than max(5 bins, 1.5%
     of f0) from every harmonic, relative to the total. Its floor on a synthetic band-limited saw is about -90 dB;
     the self-test checks this.
5. **Frequency of an oscillation.** The Blackman-Harris peak with parabolic interpolation on log magnitude, over
   2^16 samples after a settle time. That resolves well under 1 cent above 50 Hz at 48 kHz.

### 2.7 Reference models

Every model is a continuous-time linear state-space system in normalized units, x' = A x + b u, y = c x + d u.
- **The parameters.** A, b, c and d depend on the plugin parameters through the mappings pinned in section 4. Each
  model also records its calibration frequency, omega_cal: the normalized frequency that the plugin's `Cutoff`
  places at `Cutoff` Hz (3.2).
- **What the lab evaluates from it:**
  - `analog`: H(j w) with w = omega_cal * f / Cutoff.
  - `tpt`: the exact response of a trapezoidal (bilinear) discretisation prewarped at the calibration frequency:
    H(j omega_cal * tan(pi f / fs_int) / tan(pi Cutoff / fs_int)), with fs_int the internal (oversampled) rate. For a
    linear system, trapezoidal integration of the state equations is the bilinear transform. So a TPT filter that
    is coded correctly matches this to rounding error, at every frequency up to Nyquist.
  - `digital`: an explicit H(z), used only by the biquad controls.
  - `threshold`: the smallest feedback gain K at which a pole pair reaches the j omega axis, and the frequency there.
    Found by bisection on K, with the eigenvalues of A(K) from a small QR iteration (n <= 5), and checked against
    the closed forms in section 4.
  - The -3 dB point, peak and Q: computed with the same routines that analyse measurements, on the same bins, so
    the two are compared like for like.
- **Models:**
  - `onepole_lp`, `onepole_hp`;
  - `rbj_lp`, `rbj_hp`, `rbj_bp` (digital, from the cookbook formulas, in f64);
  - `howl` (selects the LP or HP model, Classic or Late, or the series chain, from `Mode` and `Character`);
  - `cascade`;
  - `prism`;
  - `squelch`;
  - `shaper_cubic` (memoryless, with analytic harmonics);
  - `delay`;
  - `thru`.

### 2.8 Checks

Every check prints one line per evaluated point, in the form `[PASS|FAIL] <check> <params> measured=<..>
target=<..>`, then a summary line. Default rules are given here; a spec may tighten or loosen them, and the tolerance
used is printed. Linear checks on a nonlinear filter run at a low level (default -40 dBFS, `level=`), where the
saturators are within 0.01 dB of linear.

| Check | What it measures | Method | Default pass rule |
|---|---|---|---|
| `response` | Magnitude and phase against a reference | Multisine (or `method=sweep\|welch`) | Against `tpt`: within 0.05 dB and 0.5 degrees wherever the reference is above -80 dB and f <= `f_hi` (default 0.45 fs). Against `analog`: within 1 dB up to min(4 fc, 0.1 fs). `deembed=<params>` divides by the response measured at those parameters (the oversampler's own response through `Bypass=1`). |
| `cutoff` | The -3 dB frequency (relative to the low-frequency level for LP, high-frequency for HP) | Interpolated crossing on a dense grid | Within 5 cents of the reference's -3 dB point. With `vs=set`, within 5 cents of the set value. |
| `slope` | dB/oct over `band` | Least squares on log2(f) | Within 0.3 dB/oct of the reference's fit over the same band. The nominal slope is printed. |
| `resonance` | Peak gain over the passband, peak frequency, Q (the -3 dB bandwidth below the peak) | Multisine | Within 0.3 dB, 5 cents and 3% of the reference. |
| `selfosc` | Onset, pitch tracking, level and steadiness | Impulse kick of 1e-3 (`kick=none` tests self-start), settle 1 s, then 2^16 samples. Onset found by bisection on `Resonance`. | Onset within `onset=lo..hi`. Pitch within `tol_cents` of `Cutoff`. RMS within `level=lo..hi` dBFS. Level stays within 0.5 dB over 5 s. |
| `nonosc` | The filter must not self-oscillate | Impulse at maximum resonance; the envelope in windows of T60 / 12 | Decays 60 dB within twice the model's T60 (the end of the first window below -60 dB; the printed target is the gate), and the envelope never grows from one window to the next. |
| `thd` | THD and H2..H10 over a grid of level, drive and frequency | Sine and spectrum (or `method=sweep`) | Rules: `max=`, `min=` at grid points; `monotonic=level\|drive` (non-decreasing within 1 dB); `odd_over_even=<dB>`. |
| `contrast` | The same metric for two parameter sets `a=` and `b=` | As the metric | Named rules pinned in section 4, for example `classic_rises_late_clean`. |
| `compress` | Resonance peak gain at a high level against a low level | Multisine at the two levels | The peak gain falls by at least `min_db`. |
| `alias` | Aliasing of a driven sine | Spectrum, alias metric | At most `max_db`, given per `Quality` value. A pin fitted to the script's own output can be vacuous (Prism's -15 was); gate the same point with `nlref`. |
| `silence` | Exact silence | A 1 s noise burst, then 4 s of zeros | Every output sample after 2 s of silence is exactly 0.0 (a Newton loop that threw away a converged step left a noise floor for ever and ran at 5 to 12 times the cost; mutant `m_bracketfirst_prism`). |
| `nlref` | Large-signal ground truth | The circuit's differential equations (Howl Classic and Late, Cascade, Prism, Squelch) integrated by RK4 with 32 steps per internal sample (`tools/filter_lab/ref_ode.cpp`; no linearisation, no oversampler, the scripts' saturator shapes), driven by the same coherent sine, sampled at the internal rate and decimated through the same half-band at Quality 1 | Non-harmonic energy at most max(reference + `nh_excess` 12 dB, `nh_floor` -50 dB); peak within `peak_tol` 15%; fundamental within `h1_tol` 1 dB. The reference's own non-harmonic energy is not zero where the circuit clips (Howl Classic's output clip aliases when sampled), so the script is compared with it, not with silence. Options `ramp`/`lv0`/`settle_s` move the drive level in dB on both sides so a jump resonance is compared per branch (ramping up or down); `gate=0` prints a row without gating it. |
| `nonfinite` | One bad input sample | A 440 Hz sine with one `+inf`, `NaN` or `1e39` sample, f32 and f64 | No non-finite output sample at any time; within 0.1% of the clean run 0.5 s after the kick; the state moved to a fresh plan (hot reload) is finite on silence. |
| `dc` | Mean output | After excitation: with zero input, and with a zero-mean multisine | `max_dbfs` (default -80) in both cases. |
| `stability` | The torture test (below) | Raw output | Every sample finite; peak at most max(4.0, 2 P_ref), where P_ref is the input's peak times the filter's net passband gain (Drive in, makeup out, `Output`), because a filter whose passband is linear by design (Howl Late, Prism) passes a driven input through; every f64 in the `save_state` blob finite; after the input stops (at a non-oscillating resonance) the output is below -100 dBFS within 2 s. |
| `denormal` | Denormal hygiene with FTZ **off** | Loud noise for 1 s, then `silence` seconds of zeros at a low cutoff | No subnormal output sample and no subnormal f64 in the `save_state` blob from 1 s after the input stops. The time per block in silence against loud input is printed, and gated at 2x only with `--gate-time`. |
| `zipper` | Parameter-change artefacts, three parts | (a) A host-style ramp: one change per 512-frame block, moving `param` across +/-2 octaves over 1 s, with a -12 dBFS sine at 300 Hz. Sideband energy at multiples of fs/512 (+/-2 bins) relative to the output. (b) A 4-octave jump. (c) A switch of every discrete parameter (`Mode`, `Character`, `Quality`) mid-note. | (a) At most -70 dB. (b) The output envelope overshoots the settled level by at most 1 dB. (c) The largest sample-to-sample step during the switch is at most 2x the largest step over the second before it. |
| `glide` | Smoothing time | 63% rise time of the effective cutoff after a step: the measured pitch of a self-oscillation, or the response of a probe tone | `tau_ms` within `tol` (10%) at every rate. |
| `blocks` | Block-size invariance | The same input and sample-accurate change list at every block size in `blocks` | Bit-identical outputs, on the f32 and f64 paths separately. |
| `precision` | The f32 path against the f64 path | Same input values | Largest difference at most 2^-23 of the peak. |
| `channels` | Channel independence | Different signals on L and R, against mono runs | Bit-identical to the mono runs. |
| `reload` | Hot-reload continuity | Run N frames; compile a fresh plan from the same source; `migrateStateFrom`; continue | Bit-identical to an uninterrupted run. A truncated or foreign state blob (`load_state` with a wrong length, or another filter's blob) must leave the filter at its defaults, with no trap and finite output. |
| `rate_change` | The host changes the rate mid-stream (48k to 96k to 44.1k) | `ctx.sample_rate` changed between blocks | Finite output. A sine at fc/4 settles within 50 ms to within 0.1 dB of a fresh instance at the new rate. |
| `latency` | `get_latency()` against the measured delay | The impulse-response peak with `Bypass=1` | They agree to within 1 sample. |
| `cpu` | Time per sample per channel | Median of 5 runs of 1 s at 48 kHz, stereo | Printed. With `--gate-time`, at most `max_ns`. |

**The torture scenario** (`scenario=torture`) runs at 96 kHz with `Quality=0` and again with the top quality.
- **Input:** full-scale white noise plus a 0 dBFS square wave at 55 Hz.
- **Parameters:** `Resonance` and `Drive` at their maxima. The cutoff jumps to a random value every 32 samples. A
  sidechain CV at 1 kHz modulates the cutoff by +/-5 octaves (`CVDepth=5`), and pushes the effective cutoff past the
  internal clamp both ways. Every 4,096 samples, one block has `frames=1`.

**`lint`** checks that:
- the shared helper blocks (3.3) are byte-identical across the filter scripts;
- the core (between `// @filter-core begin` and `end`) uses only the DSP subset (3.1);
- the file is ASCII;
- `process_f32` and `process_f64` exist, with `@realtime`;
- `save_state` and `load_state` exist, and the state blob has the magic and version layout of 3.6.

**`selftest`** needs no script. It checks:
- an FFT round trip within 1e-12;
- multisine line levels within 0.01 dB of the spectrum given;
- the Welch slope of pink noise: -3.01 +/- 0.1 dB/oct;
- a swept-sine deconvolution of the identity: a single tap, with sidelobes below -90 dB;
- the harmonics of an analytic cubic shaper, measured with both estimators, within 0.1 dB of the formula;
- the alias metric's floor on a band-limited saw: at most -90 dB;
- the THD of a pure f64 sine: below -140 dB;
- the closed-form numbers of section 4 for each model: thresholds, oscillation frequencies and -3 dB points.

### 2.9 Report

`--out DIR` (default `filter_lab_out/<spec name>` under the current directory) receives the following.

- **`report.md`:**
  - a summary table of each check, its parameters, measured value, target and PASS or FAIL;
  - the git revision and the script's SHA-256;
  - the rates and the FTZ mode;
  - links to the plots.
- **`plots/*.svg`.** Hand-written SVG: 900 x 520, a log-frequency axis from 10 Hz to fs/2 with grid lines per
  octave, a dB axis, measured curves solid, references dashed, one colour per sweep point from a fixed palette, and a
  legend. ASCII only.
  - magnitude and phase over the cutoff sweep;
  - the resonance family;
  - harmonic bars (H1..H10 in dBc per level and drive);
  - THD against level;
  - self-oscillation pitch error in cents against frequency, one line per rate;
  - the zipper sidebands.
- **`plots/*.png`.** An 8-bit palette spectrogram of a sweep through the driven filter, which shows aliasing as
  falling lines. Written by `png.hpp` with uncompressed deflate blocks; viewable anywhere.
- **`data/*.csv`.** Every measured curve, for diffing between commits.
- **`results.tsv`.** One line per check point, machine-readable.

### 2.10 Listening renders

`render` and `--renders DIR` drive the filter with a score.
- **The score** (`.score`, a small text format) gives a tempo, note lines (`time dur pitch wave vel`, rendered by
  the lab's band-limited oscillator with a simple amplitude envelope) and automation lines (`time param value
  ramp_ms`), including the CV input.
- **Output:** 48 kHz float WAV. The stage worker converts each render to OGG with
  `ffmpeg -i x.wav -c:a libvorbis -q:a 6 x.ogg` and puts it in a work folder outside the repository, outside the repo.
- **The set:**
  - a saw bass riff at 55-110 Hz with cutoff sweeps at resonance 0.3, 0.7 and 0.95, through every filter, plus the
    same riff through `filter_vst.ember` as a baseline;
  - a self-oscillation whistle sweep;
  - a drive ramp on a chord;
  - Howl Classic against Late on the same riff;
  - a 16-step acid pattern through Squelch, with CV envelopes, accents and slides;
  - a Prism morph sweep on pink noise and on a pad;
  - wind: noise through Howl's HP-to-LP series mode.

### 2.11 Determinism

- Every generator is seeded (default seed 1, `--seed`).
- Every analysis is f64.
- A check's verdict never depends on wall time. Only `cpu` measures time, and it gates only with `--gate-time`.
- Results are reproducible bit for bit on one machine. Across x86-64 and aarch64 they should match too: the JIT
  emitters contain no fused multiply-add, and the interpreter and `ext_math.cpp` are built with
  `-ffp-contract=off` (`CMakeLists.txt` 3062-3068). The lab does not rely on that (its tolerances cover
  last-bit differences); the parity tests of option (b) confirm it under QEMU (section 6.3).

## 3. Filter script conventions (all four filters)

### 3.1 Layout and the DSP subset

Each filter is one self-contained file (the VST path has no imports). Its sections, in order:
1. A header comment: what it models, the sources (section 9), and the parameter table.
2. Shared helper blocks between `// @shared <name> begin` and `// @shared <name> end`, byte-identical in every
   filter (checked by `lint`).
3. **The core**, between `// @filter-core begin` and `// @filter-core end`: a state struct, a `<name>_coeffs(...)`
   function that maps smoothed parameters to coefficients, and a `<name>_tick(...)` function that processes one
   sample of one channel. **The DSP subset:**
   - f64 values only: no f32 inside the core, no i64 except loop counters and array indices below 2^31;
   - + - * /, comparisons, `if` and `while`;
   - struct fields and fixed arrays;
   - calls to other core or shared functions;
   - **no natives and no libm**.

   So the core means the same thing on the x64 JIT, the ARM64 JIT, the ThinIR interpreter, C++ with
   `-ffp-contract=off`, and JavaScript doubles. That is the precondition for option (b) in section 6.
4. **The glue.** `@plugin`, `@param`s, `process_f32` and `process_f64`: read parameters and changes, smooth,
   oversample, loop over channels and frames, read and write samples. Also `save_state`, `load_state`,
   `get_latency` and `get_tail`. The glue may use natives. It calls `audio_load_sample` and `audio_store_sample`
   exactly once per frame per channel (1.4).
5. All files are ASCII. Names follow the house style of `examples/vst3_wrapper/*.ember`.

### 3.2 Parameters and their behaviour

**Fixed ids across all four filters**, so presets, the integration and the lab's models line up:

| Id | Title | Range | Default | Meaning |
|---|---|---|---|---|
| 0 | `Cutoff` | 20 to 20000 Hz | 1000 | **Calibration rule:** the frequency at which the linear model self-oscillates at threshold, or for Prism the pole frequency. Cutoff and key tracking therefore follow pitch. The -3 dB point is wherever that model puts it (section 4 gives each one). |
| 1 | `Resonance` | 0 to 1.1 (Prism: 0 to 1) | 0.2 | 1.0 is the linear model's oscillation threshold: K = Resonance x K_crit. Above 1, the nonlinearity limits the oscillation. |
| 2 | `Drive` | 0 to 1 | 0 | Input gain 10^(24 x Drive / 20) into the core, and output makeup 10^(-12 x Drive / 20), which is half compensation. (Built: each core sets `FX_DRIVE_DB` and `FX_MAKEUP_DB`; Prism's are 4 and 2, section 4.3.) |
| 3 | `Mode` | per filter (integers) | 0 | Rounded to the nearest integer. |
| 4 | per filter | | | Howl `Character`; Cascade and Squelch `Comp`; Prism `Morph`. |
| 5 | `Quality` | 0 to 2 | 1 | 0 is Eco (1x), 1 is Good (2x), 2 is Best (4x) oversampling. |
| 6 | `CVDepth` | -8 to 8 oct | 0 | Sidechain channel 0 times CVDepth, in octaves, added to log2(Cutoff) per sample: audio-rate exponential FM. With no sidechain, 0. |
| 7 | `Output` | -24 to 12 dB | 0 | |
| 8 | `Bypass` | 0 or 1 | 0 | Bypasses the core but keeps the oversampler and the output gain. The lab de-embeds with it; it also works as an ordinary bypass. |
| 9 and up | per filter | | | |

- **Smoothing.** A one-pole smoother with tau = 5 ms, coefficient a = exp(-1 / (tau x fs)), recomputed in the glue
  when the rate changes (`exp_f64`; glue may call natives).
  - Applied per sample to log2(Cutoff), Resonance, Drive, Output and the continuous per-filter parameter. Never per
    block, or `blocks` fails.
  - On the first block after a reset, the smoothers start at their targets.
- **Discrete changes** (`Mode`, `Character`, `Quality`) crossfade over 10 ms: equal-gain linear, running both
  paths during the fade. `Quality` changes the oversampler, so the old and new paths each keep their state.
- **Cutoff range.** The effective cutoff after CV is clamped to 5 Hz .. 0.45 x fs_int (the internal rate), so the
  prewarp tangent stays finite.

### 3.3 Shared helpers (the `@shared` blocks)

| Helper | Definition | Accuracy target (checked by `selftest`, which runs a tiny script through the lab) |
|---|---|---|
| `fl_tan(x)` | sin and cos by Horner-form Taylor series to x^15 and x^16 respectively, then their ratio, for 0 <= x <= 1.45 (0.45 pi rounded up) | Relative error at most 1e-11 against libm `tan` |
| `fl_exp2(x)` | Split x into an integer part (via `as i64`, toward zero) and a fraction in (-1, 1), a degree-13 Taylor polynomial in (frac x ln 2) for 2^frac, and the integer power by repeated squaring of 2.0 or 0.5. Used by the glue for smoothed log2 cutoff, and by the core under CV. | Relative error at most 1e-12 for -20 <= x <= 20 |
| `fl_tanh(x)` | x(27 + x^2) / (27 + 9x^2) for abs(x) < 3, else +/-1. This [3/2] Pade form meets +/-1 with zero slope at abs(x) = 3, so the clamp is C1. | Odd, monotonic and bounded. Not meant to equal tanh: the filters are specified by measured behaviour. |
| `fl_tanh_d(x)` | The derivative of `fl_tanh`, for Newton steps (3.4) | |
| `fl_limiter(x, g, c)` | x + c * fl_tanh((g - 1) x / c): gain g for small signals, unity slope plus an offset of c once limiting. This is the shape of the diode-limited gain stages measured by Stinchcombe (MS-20 study, section 5, figure 17). | |
| `fl_flush(x)` | 0 if abs(x) < 1e-30, else x. Applied to every state variable at the end of every tick, so states never decay into subnormals. Per sample, not per block: a per-block flush zeroes a decaying state at block-size-dependent positions and breaks `blocks` and `reload`. | |

Only `+ - * /`, comparisons and the `as i64` truncation are used. JavaScript gets `Math.trunc` in the generator's
output for the one cast.

### 3.4 Discretisation and the nonlinear solve

- **Linear part.** Each filter's integrators use trapezoidal integration prewarped at the calibration frequency: the
  integrator gain is g = tan(pi x Cutoff_eff / fs_int) / omega_cal. This is the topology-preserving transform. The
  zero-delay feedback loop is solved exactly per sample: closed form for the cascades, and a tridiagonal solve with a
  rank-1 feedback correction (Sherman-Morrison) for the coupled diode ladder.
- **Nonlinear part, default:** linearise each nonlinearity f at the previous sample's operating point (the secant
  gain sigma = f(v_prev)/v_prev, and f'(0) near zero), solve the now-linear ZDF system exactly, and update the
  states from that solution. This is the "cheap" zero-delay nonlinear method that Zavalishin describes. It costs
  one rational per nonlinearity, needs no iteration, and is stable whenever the linear system is.
- **Contingency (pre-decided):** if a filter misses its `selfosc` pitch or `thd` targets with the default, it gains
  `Quality=2` Newton steps on the true f and f'. Two iterations, starting from the default solution. The lab measures
  both, and the choice is recorded in section 10.

### 3.5 Oversampling

- **The filter.** A linear-phase FIR half-band filter from a Kaiser-windowed sinc, odd length 4m+3 (so the end taps
  are non-zero and the combined up and down delay of the 2x stage, N - 1 samples at 2x, is a whole number of
  base-rate samples).
- **The design** comes from the lab's own `design-halfband` command, which prints Ember `const` lines. It is not
  taken from any library. Defaults:
  - 2x: **71 taps, Kaiser beta 8**, passband edge 0.42 fs, stopband from 0.58 fs. Checked for this plan with a
    windowed-sinc script: passband ripple 0.0007 dB, rejection 81.5 dB. (Kaiser's estimate gives about 63 to 67
    taps for 80 dB over this transition; 67 taps measured 80.3 dB, too close to the limit, and 47 taps only 37 dB.)
    Latency 35 base-rate samples (0.73 ms at 48 kHz).
  - 4x: a second, much shorter stage between 2x and 4x, designed by the same command to the same 80 dB rule (its
    transition band is far wider).
- **Latency.** `get_latency()` reports the delay at the current `Quality` (0 at Eco), rounded to whole base-rate
  samples where the 4x stage adds a fraction (the `latency` check allows 1 sample).
- **The lab measures the half-band itself** with `Bypass=1`:
  - passband ripple at most 0.05 dB up to 0.42 fs;
  - image and alias rejection at least 80 dB;
  - latency matching `get_latency()`.
- **Contingency.** If CPU on the console (section 6) needs it, a polyphase IIR all-pass half-band can replace the
  FIR later, with zero latency and a phase that `deembed` removes. That is a separate, reviewed change.

### 3.6 State, channels, hot reload and rates

- **Per-channel state.** `global st: <Name>State[8]`, one per channel, up to `kMaxPipelineChannels` = 8. The
  oversampler's delay lines live in the same struct.
- **The `save_state` blob:**
  - f64 slots: the magic 0x454D4246 ('EMBF') as a number, a layout version, a per-filter id, the sample rate, the
    smoother states, then every channel's state;
  - written with `store_f64` into `audio_state_buffer(n)`.
- **`load_state`** accepts only a blob with the same magic, filter id and version, and the exact length. Otherwise
  it leaves the defaults. A script edit that changes the layout bumps the version, so hot reload resets that filter
  instead of misreading its state.
- **Rate changes.** The glue keeps the last sample rate. On a change it recomputes the smoothing coefficient and the
  coefficients and keeps the states, so the filter re-tunes.
- **Denormals.** `fl_flush` on every state at the end of every tick (3.3). The `denormal` check enforces it with FTZ
  off.

## 4. The filters

Notation: s is normalized so that the model's integrator scale is 1. K is the loop gain. "Classic" and "Late" are
Howl's two characters. All targets below are at 48 kHz unless the check sweeps rates. Linear checks run at -40 dBFS
with Drive 0. A target missed in the build is a finding for review, never a silent change of tolerance; a deliberate
change is recorded in section 10 with its reason.

**Firm and provisional targets.** Linear targets (response, cutoff, slope, resonance, thresholds, self-oscillation
pitch and onset) and qualitative rules (`monotonic`, `odd_over_even`, `contrast`, `compress`) are firm: they follow
from the models and sources. Targets marked **(prov.)** depend on saturator scale constants and oversampling
choices that are ours to make: the THD level windows at high drive and the alias limits. The filter's stage pins
them at the first full-tier measurement, with renders, records the values in section 10, and from then on they
gate like any other.

### 4.1 Howl (the MS-20 filters)

**What the source says** (Stinchcombe, "A Study of the Korg MS10 & MS20 Filters", 2006, sections 2, 5 and 7):
- The early MS-20 (and the MS-10) used the Korg35 IC: a Sallen-Key low-pass whose resistors are transistors.
- The later MS-20 used LM13600 OTAs: two buffered first-order sections with feedback through the first capacitor.
  This is not a Sallen-Key.
- The two differ in **where the limiting diodes sit**. The Korg35 version has one back-to-back pair in the
  forward-path gain stage (gain about 58, then unity plus a diode drop). The OTA version has strings of three diodes
  in the feedback gain stage (gain about 4). So the early filter distorts every frequency as the level rises, and the
  late one distorts only around the corner.
- Both high-pass variants feed the input into the second capacitor, which gives **6 dB/oct, not 12**.

This difference is measurable, so Howl keeps both characters (the `contrast` check below), as the task asked
("the OTA-era variant if it differs meaningfully").

**Linear models**, with omega_cal = 1 for all four:

| Character | LP | HP | K_crit |
|---|---|---|---|
| Late (OTA) | 1 / (s^2 + (2 - K) s + 1) (Stinchcombe eq. 5) | (s^2 + s) / (s^2 + (2 - K) s + 1) (derived here by his section 7 method for the buffered structure) | 2 |
| Classic (Korg35) | 1 / (s^2 + (7/3 - K) s + 1) (eq. 8, with his C1 = 3 C2, R2 = 3 R1 reading of the IC) | (s^2 + (4/3) s) / (s^2 + (7/3 - K) s + 1) (derived here by his section 7 method with those values; his equal-component result is (s^2 + 2s)/(s^2 + (3 - K)s + 1)) | 7/3 |

- Section 7's nodal derivation of the Classic HP and the Late HP is redone in the build step and written into the
  script's header comment. `selftest` checks the models' coefficients against these closed forms.
- At K = 0, the -3 dB points are at 0.5189 x Cutoff (Classic LP) and 0.6436 x Cutoff (Late LP).
- At 0.9 K_crit, the LP peaks 12.7 dB (Classic) and 14.0 dB (Late) above the passband, with no passband loss.
- The HP slope below cutoff is 5.7 to 5.9 dB/oct over [fc/16, fc/4], against the textbook's 12.

**State-space.** States are the two capacitor voltages. For Classic, the first capacitor's voltage is
V2 - K Vo, so the first stage is loaded by the second, as in the Sallen-Key. For Late, the first stage is buffered.
The LP input enters through R1; the HP input enters at the foot of C2. Both are written out in the script's header,
so the model and the script come from the same equations.

**Nonlinearity** (`fl_limiter`, 3.3):
- **Classic:** the forward gain stage Vo = fl_limiter(V3, g_c, c_c) / g_c inside the loop. The output itself is
  limited.
- **Late:** the feedback stage only, feedback = K x fl_limiter(Vo, g_l, c_l) / g_l. The output is the clean second
  state. The feedback enters through the first capacitor (the s term of the denominator), so the limiter's
  distortion is weighted by frequency and the passband stays clean, as in the study's figure 20. Late's passband is
  therefore linear by design: at high drive it passes the driven input through, and the `stability` bound is
  relative for that reason (2.8).
- **The constants** g_c, c_c, g_l and c_l are design choices, chosen so that the THD targets below are met at the
  levels given. Starting points from the study's gains are g = 58 and g = 4, with c at one diode drop and three
  diode drops in normalized units.
- **Optional detail, kept only if it measures and the user likes it:** the Korg35's asymmetric resonance (study
  section 4: the cutoff moves with the signal's sign). Modelled as Cutoff_eff = Cutoff x (1 - alpha x Vo) with a
  small alpha, giving even harmonics. If kept, it brings a DC blocker (a one-pole HP at 5 Hz).

**Modes and parameters:**

| Id | Title | Range | Notes |
|---|---|---|---|
| 3 | `Mode` | 0 LP, 1 HP, 2 HP into LP | Series is the MS-20 panel routing: the HP section, then the LP section, each with its own cutoff and peak. |
| 4 | `Character` | 0 Classic, 1 Late | |
| 9 | `HPCutoff` | 20 to 20000 Hz, default 80 | Used in series mode. |
| 10 | `HPPeak` | 0 to 1.1, default 0 | Used in series mode. |

Resonance (id 1) is the LP peak in series mode.

**Targets:**

| Check | Target |
|---|---|
| `response` vs `tpt` | 0.05 dB, 0.5 degrees; Mode LP and HP, both characters; Cutoff 50, 200, 1000, 5000 and 15000; Resonance 0, 0.5, 0.9; Quality 0. Quality 1 and 2: the same after `deembed=Bypass=1`, up to 0.4 fs. |
| `response` vs `analog` | 1 dB up to min(4 fc, 0.1 fs) at Quality 0, and to min(4 fc, 0.2 fs) at Quality 1 |
| `cutoff` | 5 cents of the model's -3 dB point (0.5189 or 0.6436 x Cutoff at Resonance 0) |
| `slope` | LP: -12 dB/oct (model fit) +/- 0.3 over [4 fc, 16 fc] for fc <= fs/128. **HP: about +6 dB/oct (model fit) +/- 0.3 over [fc/16, fc/4].** A 12 dB/oct HP fails: that is the textbook filter, not this circuit. |
| `resonance` | 0.3 dB, 5 cents, 3% for Resonance 0 to 0.95 |
| `selfosc` | Onset between Resonance 0.97 and 1.03. Pitch at Resonance 1.05 within 25 cents of Cutoff from 50 Hz to 5 kHz at 44.1, 48 and 96 kHz (Quality 1), and within 50 cents up to 10 kHz. RMS between -12 and -1 dBFS, steady within 0.5 dB. |
| `contrast` `classic_rises_late_clean` | A tone at Cutoff/16 (Cutoff 4 kHz, tone 250 Hz), Resonance 0.5, Drive 0.5, input -24 to -6 dBFS. Classic: THD rises by at least 20 dB over that range and is at least -30 dB at -6 dBFS. Late: THD at most -60 dB at every level. This is the study's figure 20 as a test. |
| `compress` | Both characters: at Resonance 0.9, the peak gain falls at least 3 dB from -40 to -6 dBFS input |
| `thd` | Drive 0, tone at fc/8, Resonance 0: Late at most -60 dB at every level up to 0 dBFS; Classic at most -40 dB at -24 dBFS. Classic, tone at fc/8, Drive 1, 0 dBFS: between -30 and -8 dB (prov.). Late, tone at fc/2, Resonance 0.7 (where its limiter acts), Drive 1, 0 dBFS: at least -40 dB (prov.). `monotonic=level,drive` for Classic at fc/8 and Late at fc/2. Late (symmetric): `odd_over_even=30`. |
| `alias` | Tone 2.5 kHz at 0 dBFS, Cutoff 6 kHz, Resonance 0.7, Drive 1, Classic: Quality 1 at most -50 dB, Quality 2 at most -70 dB (prov.); Quality 0 printed only |
| Common | `dc` -80 dBFS; `stability`; `denormal`; `zipper`; `glide` 5 ms +/- 10%; `blocks`; `precision`; `channels`; `reload`; `rate_change`; `latency` |

### 4.2 Cascade (the transistor ladder)

**Model** (Moog patent US 3,475,623; Stilson and Smith 1996; Huovilainen 2004; Stinchcombe 2008 section 2):
- Four buffered one-pole sections L = 1/(1 + s), with u = x - K y4. So H_LP24 = 1/((1 + s)^4 + K), with K_crit = 4
  and omega_cal = 1.
- The four stage outputs mix into the modes (Zavalishin's pole mixing), with the feedback always from y4:
  - LP24: y4, H = 1/((1+s)^4 + K);
  - LP12: y2, H = (1+s)^2/((1+s)^4 + K);
  - BP12: 4 (y2 - 2 y3 + y4), H = 4 s^2/((1+s)^4 + K), 0 dB at the peak when K = 0;
  - HP24: u - 4 y1 + 6 y2 - 4 y3 + y4, H = s^4/((1+s)^4 + K).
- At K = 0 the LP24 -3 dB point is 0.4350 x Cutoff. The passband (DC) gain is 1/(1 + K): -13.3 dB at 0.9 K_crit,
  where the peak is 24.4 dB above it.
- The fitted slope over [4 fc, 16 fc] is -23.6 dB/oct.

**Nonlinearity** (Huovilainen): each stage yn' = omega (T(y(n-1)) - T(yn)), where T is `fl_tanh` of the scaled
input. The input stage takes T(x_drive - K y4). Linearised per 3.4: five secant gains per sample.

**Parameters:**

| Id | Title | Range |
|---|---|---|
| 3 | `Mode` | 0 LP24, 1 LP12, 2 BP12, 3 HP24 |
| 4 | `Comp` | 0 to 1, default 0. Input gain (1 + Comp x K) restores the passband that resonance takes away. 0 is the circuit as built. |

**Targets:**

| Check | Target |
|---|---|
| `response` vs `tpt` | 0.05 dB and 0.5 degrees for all four modes, at the grid of 4.1 |
| `cutoff` | 5 cents of the model (0.4350 x Cutoff for LP24 at K = 0) |
| `slope` | Each mode's model fit +/- 0.3 (LP24 about -24, LP12 -12, HP24 +24 below cutoff, BP12 +/-12) |
| `resonance` | 0.3 dB, 5 cents, 3%. The passband loss 1/(1 + K) is within 0.3 dB at Comp 0. |
| `selfosc` | Onset 0.97 to 1.03. Pitch within 20 cents from 50 Hz to 5 kHz (Quality 1, all rates), 50 cents to 10 kHz. RMS -15 to -3 dBFS. |
| `compress` | 3 dB at Resonance 0.9, from -40 to -6 dBFS |
| `thd` | Drive 0, -24 dBFS, fc/8, Resonance 0: at most -60 dB. Drive 1, 0 dBFS: -30 to -10 dB (prov.), monotonic. `odd_over_even=30`. |
| `alias` | As in 4.1 |
| Common | As in 4.1 |

### 4.3 Prism (the SEM-style state-variable filter)

**Model** (Zavalishin, the SVF chapter; Simper 2013). A two-integrator loop with damping R:

| Output | H(s) |
|---|---|
| LP | 1 / (s^2 + 2Rs + 1) |
| BP | 2Rs / (s^2 + 2Rs + 1), 0 dB at the peak |
| HP | s^2 / (s^2 + 2Rs + 1) |
| Notch | (s^2 + 1) / (s^2 + 2Rs + 1) |

- **The SEM's mode knob is a crossfade:** out = (1 - m) LP + m HP. At m = 0.5 this is half the notch.
- **The SEM does not self-oscillate,** so R has a floor.
- **TPT form** (Zavalishin): hp = (x - (2R + g) s1 - s2) / (1 + 2Rg + g^2); bp = g hp + s1; lp = g bp + s2; then
  s1 = g hp + bp and s2 = g bp + lp.
- **Nonlinearity:** the OTA integrators. Each integrator input passes through `fl_tanh` (flat from |x| = 3). At high
  levels this compresses the resonance; at low levels it stays clean.
- **The step is a discrete-gradient (energy-conserving) form of the trapezoid, not the plain trapezoid.** With zero input the circuit's
  V = F(bp) + F(hp), F' = `fl_tanh`, falls at r2 `fl_tanh`(hp)^2 and cannot grow. The plain trapezoidal step (with secant gains, a corrector
  pass, or an exact implicit solve of the nonlinear step: all three were measured) samples the flat-topped saturator at the two ends of each
  step. A click or a loud signal that crosses the knee within one sample then makes it follow the circuit no longer: at Quality 0 and
  Cutoff 12000 and up a single click left Prism oscillating at full level for ever (the RK4 circuit and Quality 1 decay), and hot input
  made large non-harmonic junk. The core replaces each `fl_tanh` sample by D(a, b) = (F(b) - F(a)) / (b - a), the mean of `fl_tanh` over the
  step (F in closed form, with its logarithm computed by a short series: the core still calls no natives). For small signals D = (f(a) + f(b)) / 2,
  the trapezoid, so every small-signal response is unchanged; and V(new) - V(old) = -2 g r2 D(hp)^2 holds for any g, input history and
  level, so a zero-input Prism decays at every Cutoff the glue allows. The unknown hp is solved exactly (bracketed Newton: the residual is
  monotone with slope >= 1; started from the small-signal trapezoid solution; at most 40 iterations). The loop tests `abs(hn - h) < 1e-10 (1 + abs(h))` before it clamps hn to the
  bracket: with the clamp first, a step that rounds to zero leaves hn equal to the bracket end just set, the clamp throws it away and the loop bisects from the
  middle for 18 to 40 iterations. Measured on the same step (a C++ transcription of the core, sine at +4 dB into the loop, Cutoff 3000 and 15000, Resonance 0.2 to 1, 48 to
  192 kHz internal rate): a mean of 2.0 to 3.0 iterations and a maximum of 3, against means of 2.0 to 3.7 and maxima of 18 to 38 with the clamp first; on silence after a
  burst exactly 1.0 against 4.35, with the state of the old loop never settling (a noise floor of about 1e-13 for ever, not exact zero). Over a grid of 19,320 points (44.1 to
  192 kHz, Cutoff 20 to 20000, Resonance 0 to 1, sines, noise and impulses from -160 to +16 dB) the worst point mean was 5.0 iterations, against 23.3. `silence` gates the exact zero and `m_bracketfirst_prism` is its mutant.
- **Level.** Drive is still bounded to +4 dB (`FX_DRIVE_DB` 4, `FX_MAKEUP_DB` 2; the reference's drive) and the core does not limit the
  level reaching the loop: the cause was the step, not the level, and the new step stays clean at +12 dBFS input (non-harmonic energy
  -27 dB or lower at Quality 0 and -47 dB or lower at Quality 1, against 0 dB for the plain trapezoid). Input above 0 dBFS is therefore
  safe at every setting; what it costs is accuracy at Quality 0 above Cutoff fs/8 (below).
- **Where Quality 0 still differs from the circuit, and why (not gated).** The exact cutoff of the small-signal response comes from
  the prewarped gain g = tan(theta), theta = pi Cutoff / fs_int, and in the saturated part of the cycle the integrators slew at
  2 g per sample against the circuit's 2 theta. The output peak of a hot signal is therefore high by about tan(theta)/theta (1.27 at fs/4,
  1.37 at 13500, 1.5 at 15000): measured +34, +41 to +45 and +67 to +70 percent at 6 dB and more into the loop at Quality 0; Quality 1
  runs at twice the rate and stays within 15%. At Cutoff 12000 to 15000 with Resonance 0.5 to 1 and a strong or high tone Quality 0 does worse than
  a bias: it makes non-harmonic junk its circuit does not make. Cutoff 15000, Resonance 1, Drive 1: a 5 kHz tone at +12 dBFS reads -0.1 dB non-harmonic
  (the circuit -35.5 dB) and a peak of 13.5 (3.2); a 15 kHz tone at -3 dBFS reads -0.1 dB (the circuit -38.7 dB), peak 2.14 (0.71). Quality 1 reads 3.49 (3.17) and -47.7 dB
  at the first and 0.76 (0.70) at the second, but -38.1 dB non-harmonic against the circuit's -78.3 dB. Fixes tried: running the core twice per sample (a half-angle step, the input
  linearly interpolated) when the prewarped gain exceeds a limit cures the 5 kHz point (-33.3 dB, peak +10.8%) but not the 15 kHz one (-2.4 dB), and the
  small-signal response then differs from the model by about 1 to 2 dB near the cutoff (Cutoff 15000, Resonance 0.2 at 15 kHz: +0.78 dB single, -1.46 dB doubled; Resonance 1: peak
  27.96 against 25.78 dB), which fails the 0.05 dB `response` gates there; bounding the angle changes the cutoff itself. Neither holds up against `tools/filter_lab/ref_ode.cpp`, so the
  limitation is documented (core, head, Quality's text, `prism.flab`) and printed as `nlref gate=0` rows, not gated. The jump resonance (below) is a separate matter.
  At 0 dBFS and Cutoff fs_int/8 to fs_int/4 and up the circuit has two stable responses (a jump resonance; it belongs to the circuit at any
  cutoff, here shown at Cutoff 6000, Resonance 0.7, 2.5 kHz): started abruptly it lands on the high branch (peak 2.476 in the lab's RK4), with the level ramped
  up it stays on the low one (1.671), ramped down from +12 dB it holds the high one. The script reaches both: Quality 0 gives 1.600 ramping up and 2.640 ramping
  down (an abrupt start lands low, 1.600), Quality 1 1.651 and 2.515 (abrupt start high, 2.515). `nlref` takes `ramp`, `lv0` and `settle_s`, so the points are gated per branch (ramp up and
  ramp down at Cutoff 6000, both qualities; Cutoff 12000 ramp up both, ramp down Quality 1); only the abrupt start, which lands on either branch, and Quality 0 ramping down at
  Cutoff 12000 (-26.3 dB against -39.7, peak +35%, the slew above) stay off the gates.

**Parameters:**

| Id | Title | Range |
|---|---|---|
| 1 | `Resonance` | 0 to 1, Q = 0.5 x 50^Resonance (0.5 to 25), R = 1/(2Q) |
| 3 | `Mode` | 0 Morph, 1 BP |
| 4 | `Morph` | 0 to 1 (LP, then notch, then HP) |

**Targets:**

| Check | Target |
|---|---|
| `response` vs `tpt` | LP, BP, HP and Morph at 0.25, 0.5 and 0.75; 0.05 dB and 0.5 degrees |
| `cutoff` | Resonance 0.0886 (Q = 0.7071, Butterworth): -3 dB at Cutoff within 5 cents, `vs=set` |
| `slope` | LP -12, HP +12, BP +/-6 (model fits) +/- 0.3 |
| Notch | Depth at Cutoff at least 60 dB (Quality 0, linear level) |
| `resonance` | Q within 3% of 0.5 x 50^Resonance |
| `nonosc` | At Resonance 1 (Q 25) an impulse decays 60 dB within twice the model's T60 (T60 = 6.91 x 2Q / (2 pi Cutoff)); the envelope is read in windows of T60 / 12 |
| `compress` | At Q 25, the peak falls at least 3 dB from -40 to -6 dBFS |
| `thd` | Drive 0, -24 dBFS: at most -60 dB |
| `zipper` (c) | Includes a 10 ms Morph sweep from 0 to 1: no click under the (c) rule |
| `alias` | At most -60 dB at Quality 0 and 1 (built: -123.6 and -93.9 dB at 48 kHz) |
| `nlref` | Against the RK4 reference at Drive 1: see 2.8 |
| Common | As in 4.1 |

### 4.4 Squelch (the diode ladder, TB-303 configuration)

**Model.** Stinchcombe, "Analysis of the Moog Transistor Ladder and Derivative Filters", 2008, section 3.2:
- diode-pair currents proportional to the differences of adjacent capacitor voltages;
- the input pair proportional to the input;
- one diode at the top (d = 1);
- the bottom capacitor half the others, as in the TB-303.

His relations (23)-(29), written as state equations in the capacitor voltages, with the sign flipped so the output
is not inverted (omega0 = 1/(2aC), a = 2 V_T / I_f):

```
y1' = 2 omega0 ( u - (y1 - y2) )                  bottom capacitor C/2
y2' =   omega0 ( (y1 - y2) - (y2 - y3) )
y3' =   omega0 ( (y2 - y3) - (y3 - y4) )
y4' =   omega0 ( (y3 - y4) - y4 / d )             d = 1
u = x - K y4,   output y4
```

- **The transfer function** is H(s) = 2 / (s^4 + 8 s^3 + 20 s^2 + 16 s + 2(1 + K)) in omega0 units. This planner
  derived it from the state equations above. Rescaling s by 2^(1/4) gives Stinchcombe's
  H_tb(s) = 1/(s^4 + 6.727 s^3 + 14.142 s^2 + 9.514 s + 1 + k) (his eq. 34). The equal-capacitor case gives his
  s^4 + 7 s^3 + 15 s^2 + 10 s + 1 exactly.
- **Threshold.** Setting s = j omega: omega^2 = 16/8 = 2, so K_crit = 17 at omega = sqrt(2) omega0. So
  omega_cal = sqrt(2): `Cutoff` sets omega0 = 2 pi Cutoff / sqrt(2).
- **Consequences, from the model:**
  - At K = 0 the -3 dB point is 0.1056 x Cutoff. The coupled stages spread the poles, so with little resonance this
    filter is much darker than its knob suggests. That is a property of the circuit; the docs say so.
  - The fitted slope from Cutoff to 4 x Cutoff is about -16 dB/oct, the gentle near-cutoff "18 dB" character often
    described. From 8 x Cutoff upwards it is -23.8 dB/oct.
  - At 0.9 K_crit the passband is down 24.2 dB and the peak is 24.7 dB above it, hence `Comp`.
- **Nonlinearity** (Stinchcombe's large-signal forms, of which the above is the small-signal limit; Fontana and
  Civolani 2010 for the same structure): every coupling term (y(n) - y(n+1)), the input term u and the output term
  y4/d pass through `fl_tanh` in units of 2 V_T. The ZDF solve is per 3.4: secant gains per coupling, then a
  tridiagonal 4 x 4 solve with the rank-1 feedback by Sherman-Morrison, about 50 flops.
- **`Thin`** (id 9, 0 to 1, default 0) is our design choice, not a claim about the original circuit: a one-pole
  high-pass in the feedback path at Thin x Cutoff / 4, which thins the bass at high resonance. Its effect is part of
  the `squelch` model (one more state), so the linear checks cover it.

**Parameters:**

| Id | Title | Range |
|---|---|---|
| 3 | `Mode` | 0 LP4 (one mode) |
| 4 | `Comp` | As in Cascade, default 0.5 |
| 9 | `Thin` | 0 to 1, default 0 |

**Targets:**

| Check | Target |
|---|---|
| `response` vs `tpt` | 0.05 dB and 0.5 degrees, at the grid of 4.1, Thin 0 and 0.5 |
| `cutoff` | 5 cents of the model (0.1056 x Cutoff at K = 0) |
| `slope` | Model fit +/- 0.5 over [Cutoff, 4 Cutoff], and +/- 0.3 over [8 Cutoff, 32 Cutoff] (for Cutoff <= fs/512) |
| `resonance` | 0.3 dB, 5 cents and 3% for Resonance 0 to 0.95 |
| `selfosc` | Onset 0.97 to 1.03 (K = 17 x Resonance). Pitch within 25 cents of Cutoff from 50 Hz to 5 kHz (Quality 1, all rates). RMS -15 to -3 dBFS. |
| Acid retrigger (a `stability` scenario `scenario=acid`) | A saw at 55-110 Hz, -6 dBFS, Resonance 0.9. The CV jumps up 3 octaves at each 16th note and decays with tau = 150 ms. The output stays finite, peaks at most +6 dBFS, and the `zipper` (c) rule holds at every retrigger. |
| `thd`, `compress`, `alias`, common | As in 4.2 |

## 5. Tests

### 5.1 CTest targets

| Test | Command | Tier, time on this machine (target) |
|---|---|---|
| `filter_lab_selftest` | `filter_lab selftest` | under 20 s |
| `filter_lab_controls` | `filter_lab run tests/filter_lab/controls.flab` (one spec that includes every control and mutant spec) | quick, under 90 s |
| `filter_lab_howl`, `filter_lab_cascade`, `filter_lab_prism`, `filter_lab_squelch` | `filter_lab run examples/filters/<name>.flab --tier quick --out <build>/filter_lab_out/<name>` | quick, under 60 s each |

- **Timeouts.** `TIMEOUT 300`, or 900 under `CMAKE_CROSSCOMPILING_EMULATOR` (the linux-arm64-qemu job).
- **The quick tier** cuts sweeps to 3 points and two rates (48 and 96 kHz), and runs `selfosc` at 4 cutoffs. Every
  check still runs.
- **The full tier** is run by hand. Its reports go with stage R (section 7).
- **`--gate-time` is never passed in CTest.**
- `vst_dsp_harness` stays as it is. It gains one line, compile-checking the four filters through `EmberModule`, as
  it does the 13 plugins (`vst_dsp_harness.cpp` 677-700).

### 5.2 Controls (must pass)

| Control | What it proves | Rule |
|---|---|---|
| `rbj_lp_f64.ember` (new: cookbook low-pass with f64 coefficients, otherwise `filter_vst`'s structure) | The analysis is exact | `response` against `digital` `rbj_lp` within 0.001 dB and 0.01 degrees at Q 0.707, 2 and 10 and fc 50, 1000 and 15000. `cutoff vs=set` at Q 0.7071 within 0.5 cents. All three estimators (`method=multisine\|sweep\|welch`) agree within 0.01 dB where coherence > 0.99. |
| `examples/vst3_wrapper/filter_vst.ember` (the shipped biquad, unchanged) | A shipped script with f32 coefficients | `response` against `digital` within 0.02 dB above -60 dB. The difference from the f64 control is the f32 coefficient rounding, printed for the record. |
| `onepole_tpt.ember` | The TPT reference mapping | `response` vs `tpt` within 1e-4 dB at all f; `slope` -6.02 +/- 0.05 over [16 fc, 64 fc] for fc <= fs/2048 |
| `shaper_cubic.ember` (y = x - a x^3/3, memoryless) | Harmonic analysis | H3 within 0.05 dB of the formula (the x^3 term of a sine of amplitude A gives a third harmonic of a A^3/12) at three levels |
| `dc_offset.ember` (adds 1e-3) | The DC check | `dc` reports -60.0 +/- 0.01 dBFS and fails at `max_dbfs=-80` (`expect dc FAIL`) |
| `delay8.ember` (an 8-sample delay, `get_latency` 8) | Phase and latency | `latency` passes; the phase equals -2 pi f 8 / fs within 0.01 degrees |

### 5.3 Mutants (each must fail exactly the listed checks)

Each mutant is a small edit of a correct filter or control, kept in `tests/filter_lab/controls/`. Its spec lists
`expect <check> FAIL` for every check under "Must fail" and `expect <check> PASS` for every check under "Must pass".
Checks in neither list are not run for that mutant. A mutant that fails an unexpected check, or passes an expected
failure, fails `filter_lab_controls`. Together the mutants make every check in 2.8 except `cpu` fail at least once.

| # | Mutant (based on) | Edit | Must fail | Must pass |
|---|---|---|---|---|
| 1 | `m_noprewarp` (Howl Late, Eco) | g = pi fc / fs, no tangent | response, cutoff, selfosc | slope, stability, denormal, dc, blocks, reload |
| 2 | `m_3pole` (Cascade) | Three stages | response, cutoff, slope, resonance, selfosc | denormal, dc, blocks, reload |
| 3 | `m_kscale` (Cascade) | K = 0.9 x Resonance x K_crit | response, resonance, selfosc | cutoff (at Resonance 0), slope, dc, blocks, reload |
| 4 | `m_nosat` (Cascade) | Saturators removed (linear) | selfosc, stability, compress, thd | response, cutoff, slope, resonance, dc, blocks, reload |
| 5 | `m_asym` (Cascade) | Stage saturator fl_tanh(v) + 0.05 v^2 / (1 + v^2): even harmonics at high level, unchanged slope at 0 | thd (`odd_over_even`) | response, cutoff, slope, blocks |
| 6 | `m_noflush` (one-pole) | No `fl_flush` | denormal | response, cutoff, slope, stability, dc, blocks, channels, reload |
| 7 | `m_dc` (Cascade) | Adds 1e-3 to the first stage's input sum | dc | response, stability, blocks, reload |
| 8 | `m_blocksmooth` (Prism) | Smoothers advanced once per block by a^frames (right time constant, staircase steps) | zipper, blocks | response, cutoff, slope, resonance, stability, denormal, dc, channels, reload |
| 9 | `m_nosmooth` (a DF1 biquad) | Coefficients step at each change | zipper, glide | response, cutoff, slope, stability, denormal, dc, blocks, channels, reload |
| 10 | `m_fixedsmooth` (Cascade) | Smoothing coefficient 0.005 per sample, whatever the rate | glide | response, cutoff, slope, stability, denormal, dc, blocks, channels, reload |
| 11 | `m_ratecache` (Howl Late) | The sample rate is read on the first block only | rate_change | response, cutoff, selfosc, blocks, reload (each starts a fresh plan) |
| 12 | `m_savepartial` (Squelch) | `save_state` omits y3 | reload | response, cutoff, slope, stability, denormal, dc, blocks, channels |
| 13 | `m_sharedstate` (Prism) | One state for all channels | channels | response, cutoff, slope (these three run with `channels=1` in this spec) |
| 14 | `m_pathsplit` (one-pole) | `process_f64` uses g = pi fc / fs; `process_f32` is correct | precision | response, cutoff, slope, blocks, channels, reload (all on the f32 path) |
| 15 | `m_noclamp` (Howl Late) | Effective cutoff not clamped under CV | stability | response, cutoff, slope, resonance, dc, blocks, reload |
| 16 | `m_noRfloor` (Prism) | Below Resonance 0.9 unchanged; above it R falls linearly to 0 at Resonance 1 | resonance (its sweep reaches 0.95), nonosc | response (grid tops at 0.9), cutoff, slope, dc, blocks |
| 17 | `m_fwdlimit` (Howl Late) | Late's limiter moved into the forward path (Classic's position), Late's equations otherwise kept | contrast | response, cutoff, slope, resonance, blocks |
| 18 | `m_latency0` (delay8) | `get_latency` reports 0 | latency | blocks, reload |
| 19 | `m_no_os` (Howl Classic) | `Quality=1` runs the 1x path with 1x coefficients | alias, response (at Quality 1 the `tpt` model expects fs_int = 2 fs) | stability, dc, blocks, reload |

The "Must pass" lists are part of the contract: a check that cannot tell a broken filter from a good one on an
unrelated property is suspect. If a listed pass turns out to be impossible for a sound reason (a failure that
cascades), the reason goes in the spec as a comment and the check leaves the list.

## 6. Integration with the console's music (option (a) chosen by the user, 2026-12-22)

**Decision, verbatim, final:** "for the filter usage, I want you to use the filters directly in ember form. On
platforms with JIT, that will be perfectly fine, and for Wassam. you were gonna need to extend our compiler tooling to
allow us to pre compile straight to WASM assembly or finish Wasmjit".

- **Option (a) (6.2) is chosen.** The generator (b, 6.3) and the hand port (c, 6.4) are **declined**. They stay below
  as the record of what was compared, together with the recommendation the user overruled (6.5).
- **The plan for it is `plan_WASM_BACKEND.md`:** the wasm emitter, the filters in an AudioWorklet, and the native audio
  tier. The surface in 6.1 still stands, with the points settled in that plan's section 7.
- **The CPU figures in 6.2 are wrong.** Measured on 2026-12-22: 17,996 to 27,147 aarch64 instructions a sample at
  Quality 1, not 3,600 to 5,200, and the interpreter cannot run these scripts at all today.

### 6.1 The surface any option needs

The user asked for a per-lane filter with cutoff, resonance and an envelope.
- **Tune text.** A new lane line, 16 words at most (the 2.2 limit):

  ```
  filter lead howl cut 900 res 9 env 6 dec 250 drive 3 key 8
  ```

  - Types: `howl`, `howl_hp`, `howl_late`, `cascade`, `cascade12`, `prism`, `prism_bp` and `squelch`.
  - `res`, `env`, `drive` and `key` are 0..15, in the console's volume style.
  - `env` is the envelope depth, 0..15 mapping to 0..6 octaves above `cut`.
  - `dec` is the envelope decay in ms; the envelope retriggers at every lane note onset.
  - `key` is key tracking, 0..15 mapping to 0..100%.

  Sections inherit a lane's filter line, and may override it. Drums take no filter. A text with a bad filter line
  is rejected with one log line, as every tune-text error is today (plan_MUSIC_KIT 2.3).
- **A native for game-driven changes:** `music_filter(lane, cut, res)` (and `music_filter(lane, 0, 0)` for off),
  next to `music_lane` and `music_tempo`.
- **Which records belong to a lane.** The slide-lead branch uses bits 3-21 of field 0. Bits 22-23 could carry
  lane + 1 on music records (0 for cart records). The filter settings would travel per tick through a new export,
  `ec_audio_filters()`: a small fixed table per lane of type, cut, res, env, dec, drive and key.
- **The cost of that surface, whichever option:** a console ABI change.
  - Golden records and hashes are re-stamped; both web modules are rebuilt and `console/web_module_inputs.txt`
    re-stamped.
  - The JavaScript twin (`music_kit.js`) and its hash pin are updated, and so is the Music panel (a Filter row per
    lane).
  - `audio.js`, `pocket_audio.hpp` and the parity tooling all change.
  - Everything is gated by the existing tests (plan_MUSIC_KIT 5, plan_NATIVE_AUDIO_PARITY 5).
- **Per-lane bus or per-voice** (decision 2):
  - **Bus:** the lane's voices sum into one filter whose state persists across notes. The envelope retriggers per
    onset. This is how a mono synth behaves, it suits the slide lead's held voice, and it needs at most 3 filter
    instances.
  - **Per-voice:** each note gets a fresh filter. Simpler, but up to 8 instances, and no legato behaviour.
  - Recommended: the bus.
- **Web wiring for a bus.**
  - One `AudioWorkletNode` hosts the lane filters. Lane voices connect to their lane's input instead of the master.
  - The envelope trigger is an a-rate `AudioParam` set to a new counter value at each onset with
    `setValueAtTime(n, t)`, which is sample-accurate. Cut and res are k-rate params.
  - AudioWorklet needs a secure context (https or localhost). Stage I checks every place the console page is
    served from; where there is no worklet (for example `file://`), the lane plays dry and logs that once.
  - `OfflineAudioContext` supports AudioWorklet, so `web_render.cjs` and the parity A/B extend to filtered lanes.
- **Native wiring.** `AudioScheduler` keeps per-lane accumulators and filter state. Filtered lanes and unfiltered
  voices are summed before the master gain and compressor.

### 6.2 Option (a): run the Ember filter scripts in the audio path

- **Native.** At startup, compile the filter scripts (embedded source) with the JIT (`compile_func`; the ARM64 IR
  backend on the ANS13), and call each lane's process per callback from the SDL audio thread. The
  `@realtime`-checked code is safe there. It needs W^X pages, as the console JIT already has (PR #70).
- **Web.** Run the ThinIR interpreter inside the AudioWorklet: load a second wasm instance (the console module,
  several MB, or a new slim DSP runtime module) in the `AudioWorkletGlobalScope` and pass the filter's IR to it.
- **CPU, native.** Measured 1.4: about 1,170 aarch64 instructions per sample for the 1x one-saturator probe. The
  shipped filters (per-stage saturators, 2x) are estimated at 4 to 6 times the probe's body: about 3,600 to 5,200
  instructions per sample, or 175 to 250 M instructions per second per lane at 48 kHz. (A later single host run, a 60 s mono
  render with a biquad baseline subtracted, gave about 1.0 to 2.1 us per sample at Quality 1, which is 5 to 11 times the
  probe's 190 ns, so Cascade and Squelch sit above this 4-to-6 projection, which also assumed one `tan` per block and the
  glue has two per sample. Re-measure before quoting any CPU figure for option (a).) Three lanes take **40 to 115%
  of one A35 core**, at the parity plan's assumptions of 1.3 GHz and 0.5 to 1.0 IPC. That does not fit beside the
  synth, which takes 24.4 to 46.4 M instructions per second (plan_NATIVE_AUDIO_PARITY section 10). Eco (1x) on
  one lane would fit.
- **CPU, web.** On the host, the console's interpreter is 19 to 67 times slower than its JIT
  (plan_CONSOLE_JIT, the summary table; 17 to 56 times on the ANS13). Applied to the probe's 190 ns per sample,
  that gives about 4 to 13 us per sample: 17 to 60% of a desktop core per lane for the probe alone. The shipped
  filters cost 4 to 6 times the probe, so more than one core per lane. That is before the wasm penalty, and it is
  several times worse on the wasm2js fallback and on phones. These are estimates from ratios. If (a) is chosen,
  the first step measures them.
- **Parity risk.** Low in principle: the same IR runs on both, and the DSP subset avoids libm. But the web would run
  a different backend (the interpreter) from native (the JIT).
- **Cost.** Large: a DSP runtime in a worklet, IR shipping, worklet messaging, and audio-thread JIT integration
  natively. It only becomes viable with faster Ember code: passes and register allocation on the audio path (console
  JIT decision D3 keeps them off in v1), and on the web an Ember-to-wasm backend, which is a new compiler backend
  ("(a+)").

### 6.3 Option (b): a generator, from Ember core to C++ and JavaScript

- **The generator.** A host tool, `tools/filter_lab/gen_core.cpp` (or a `filter_lab gen` command), parses a filter
  script with the Ember frontend, extracts the `@filter-core` block and the `@shared` helper block (the saturators,
  the half-band and the state arrays), and prints the cores and helpers; the shared glue (`@shared glue`, which calls
  `tan_f64`, `exp_f64`, `log_f64` and the `audio_*` natives) is written once by hand per backend, or generated from a
  subset rewrite of it (see "What is exact" below). The generator fails loudly on anything outside the f64-only subset
  inside the blocks it extracts, and prints:
  - **C++:** `console/native/filters_gen.hpp`, one struct and tick function per filter. Built with
    `-ffp-contract=off` and without fast-math, as `ember_console_core` and the pocket display already are
    (`CMakeLists.txt` 3063-3068, 3208).
  - **JavaScript:** `web/console/filters_gen.js`, an `AudioWorkletProcessor` body. Doubles; no `Math.fround`; no
    `Math` transcendentals (the core has none); `Math.trunc` for the single `as i64`.

  The generated files are committed. A CTest regenerates them and diffs, so they cannot drift from the scripts.
- **What is exact, and what is not.** The cores and helpers (`fx_coeffs`, `fx_tick`, `fl_tanh`, the half-band) use only
  `+ - * /`, comparisons and one `as i64`, so given the same `fx_g`, `fx_c`, parameters and state the generated C++ and
  JavaScript are bit-identical to the Ember JIT. The glue is not in that set: `tan_f64` sets `fx_g` and `fx_g2` (every
  sample), `exp_f64` is called four times per sample (smoother coefficient, effective cutoff, input and output gain),
  `log_f64` whenever a Cutoff target changes, and the `audio_*` natives carry the I/O. Two ways to close that gap, to be
  chosen in the integration stage: (i) write `tan`, `exp` and `log` once in the f64 subset (range reduction and a
  polynomial, a few hundred ulps of work to validate) and use it on every backend including Ember, which makes the whole
  chain bit-exact at the cost of a slower per-sample mapping; or (ii) keep the natives and gate the glue's outputs
  (`fx_g`, `fx_p[]`) by a stated tolerance (1e-12 relative on f64 is what libm against V8 should give; to be measured)
  and the audio by the parity plan's metrics.
- **Parity tests:**
  - given the same `fx_g`, `fx_c` and parameters, the cores' f64 outputs from the Ember script (JIT), the generated C++
    (a CTest binary) and the generated JavaScript (node) are **bit-identical** on x86-64; the glue's `fx_g` and `fx_p[]`
    agree within the stated tolerance (or bit-exactly under (i));
  - Ember on aarch64 under QEMU against the C++, which settles the fused multiply-add question (2.11);
  - the console-level A/B (web in Chromium against native) then uses the parity plan's metrics.

  Evaluation order and parentheses are kept exactly as written. The subset has nothing order-ambiguous.
- **CPU, native.** C++ at about 67 instructions per sample for the probe. The shipped filters are estimated at 270
  to 400 instructions per sample: 13 to 19 M instructions per second per lane at 48 kHz, so three lanes take
  **3 to 9% of one A35 core**. That is comparable to the synth itself (24.4 to 46.4 M per second, parity plan
  section 10).
  Measured in the integration stage with the same qemu and `libinsn` recipe; Eco (1x) roughly halves it.
- **CPU, web.** JavaScript doubles in V8 and JavaScriptCore run scalar loops within a small factor of C++. Three
  lanes are a small fraction of a desktop core, and fine on phones. To be measured in `web_render.cjs`.
- **Cost.** Medium: the generator (about 600 to 1,000 lines plus tests), the worklet and bus wiring, the native lane
  buses, plus the surface of 6.1.
- **Risk:**
  - the subset must stay small, and a filter that strays outside it fails generation loudly, which is the intent;
  - the worklet adds a module file and a secure-context requirement on the web.
- **What "drop it in place" means here:** edit or add a filter script, run the lab, run `filter_lab gen`, commit.
  No hand translation of the cores (the glue is written once per backend).

### 6.4 Option (c): a hand port

- Write each filter once in C++ (`pocket_audio.hpp`) and once in JavaScript (a worklet), using the Ember script as
  the oracle, with the same parity tests as (b).
- **Cost:** low for one filter, the highest for four, and repeated on every change.
- **CPU:** the same as (b).
- **Risk:** drift between the three versions; the parity tests catch it, but each fix is manual work in three
  places.

### 6.5 Recommendation

**(b).**
- It keeps the Ember scripts as the single source the user asked for: the scripts are what the lab validates and
  what the VST plays.
- It puts native code on the 4-core A35, an order of magnitude cheaper than the JIT today, and a fast worklet on the
  web.
- Its parity can be exact for the cores (and for the whole chain under 6.3 (i)), instead of statistical.

(a) is the long-term shape if Ember gains a wasm backend and audio-path optimization. (c) only makes sense if one
filter is wanted quickly and no more will follow.

### 6.6 Decisions for the user

| # | Decision | Options | Recommendation |
|---|---|---|---|
| D1 | How the filters reach the console | (a), (b), (c) | (b) recommended; **decided 2026-12-22: (a)** |
| D2 | Filter per lane or per voice | bus, per-voice | bus (`plan_WASM_BACKEND.md` D8 plans for it) |
| D3 | Which filters ship to the console first | any of the four | Howl (the filter the user named) and Squelch (bass) |
| D4 | Quality on the console | Eco 1x, Good 2x | decided after the integration stage measures CPU on the device |
| D5 | Howl keeps both characters | both, Classic only, Late only | both, if the `contrast` check and the user's ear agree |
| D6 | Howl's asymmetry detail (4.1) | keep, drop | by ear, after the renders |

## 7. Stages (each a commit or a few; each reviewed before the next)

| Stage | Work | Done when |
|---|---|---|
| L0 | `plan_runner.hpp` and `denormal_guard.hpp`. `vst_dsp_harness` and `vst3_ember_processor.cpp` switch to them. | `vst_dsp_harness` prints the same lines (every `max_diff=0`). The VST stress tests that build on this machine pass. |
| L1 | The lab: spec, signals, FFT, estimators, models, checks, report, CLI, `selftest`; controls and mutants (5.2, 5.3); CTest `filter_lab_selftest` and `filter_lab_controls`. | Both tests pass. The biquad control is within 0.001 dB. Every mutant fails exactly its "Must fail" checks and passes its "Must pass" checks. `docs/FILTER_LAB.md` written. |
| F1 | Howl: Late first (the textbook OTA form), then Classic, then the HP and series modes. `howl.flab`; renders. | `filter_lab_howl` passes at the quick tier. The full tier report is reviewed. D5 and D6 go to the user with the renders. |
| F2 | Cascade. | `filter_lab_cascade` |
| F3 | Prism. | `filter_lab_prism` |
| F4 | Squelch. | `filter_lab_squelch` |
| R | Full-tier reports for all four, at all three rates. The aarch64 instruction counts of each filter (Appendix A.2 recipe, run directly with `qemu-aarch64`, never through `test_qemu_aarch64.sh`). OGG renders in a work folder outside the repository. `docs/VST3_PLUGIN_GUIDE.md` example table rows. Results written into section 10. | Reviewed, and the renders sent to the user. |
| I | Integration. D1 is decided: (a). The backend and the native audio tier come first (`plan_WASM_BACKEND.md`, stages W, N and S1). | Its own plan (`plan_MUSIC_FILTERS.md`, stage M there), sequenced after `feat/music-slide-lead` merges. |

## 8. Risks and contingencies

| Risk | Contingency |
|---|---|
| The JIT on x86-64 (tree-walker) is slow, and the lab's full tier takes minutes | The quick tier keeps CTest under its budgets. The full tier is run by hand. If the quick tier is too slow, cut its sweep points, never its checks. |
| A filter cannot meet a target with the linearised solve | Newton steps at `Quality=2` (3.4). If still missed, the finding goes to review with measurements; a tolerance changes only by a recorded decision. |
| The MS-20 limiter constants are guesses in normalized units | They are design choices, tuned against the `contrast` and `thd` targets, and judged by ear with the renders (D5, D6) |
| The bit-exact parity of (b) fails on ARM64 because of fused multiply-add | Compile the generated C++ with `-ffp-contract=off` (as `ember_console_core` is). If the ARM64 JIT itself fuses, parity is asserted on x86-64 only, and the device A/B uses the parity plan's metrics. Recorded in section 10. |
| A filter's FIR half-band latency matters to a DAW user | It is reported through `get_latency`, so the DAW compensates. An IIR half-band is the later option (3.5). |
| The diode ladder's darkness at low resonance surprises users | Documented in the guide, with the -3 dB figure. `Comp` and the calibration rule are explained. |
| Names or code too close to the products | Our names only. Products appear only in comments and docs as "models the ..." with sources. No third-party code: the maths comes from the published analyses in section 9, and the half-band from our own design command. |

## 9. Sources

Circuit analyses and models (the maths, not code):
1. T. E. Stinchcombe, "A Study of the Korg MS10 & MS20 Filters", 30 Aug 2006 (corrections 13 Dec 2009),
   timstinchcombe.co.uk/synth/MS20_study.pdf. Sections 2 (both structures and transfer functions, eqs. 5-8), 4
   (Korg35 asymmetry), 5 (the limiting diodes: forward path against feedback path, figures 16-20) and 7 (the
   high-pass variants are 6 dB/oct).
2. T. E. Stinchcombe, "Analysis of the Moog Transistor Ladder and Derivative Filters", 25 Oct 2008,
   timstinchcombe.co.uk/synth/Moog_ladder_tf.pdf. Section 2 (the transistor ladder) and section 3 (diode ladders:
   the TB-303, EMS and A-102 configurations; eqs. 23-34).
3. V. Zavalishin, "The Art of VA Filter Design", rev. 2.1.2, Native Instruments, 2020. Covers trapezoidal
   (topology-preserving) integration, zero-delay feedback, the SVF, ladder pole mixing, the diode ladder, the
   Sallen-Key filters, and the linearised ("cheap") and Newton nonlinear solutions.
4. A. Huovilainen, "Non-linear digital implementation of the Moog ladder filter", Proc. DAFx-04, Naples, 2004.
5. T. Stilson and J. O. Smith, "Analyzing the Moog VCF with considerations for digital implementation", Proc. ICMC
   1996.
6. R. A. Moog, "Electronic high-pass and low-pass filters employing the base to emitter diode resistance of bipolar
   transistors", US Patent 3,475,623, 1969.
7. F. Fontana and M. Civolani, "Modeling of the EMS VCS3 voltage-controlled filter as a nonlinear filter network",
   IEEE Trans. Audio, Speech and Language Processing 18(4), 2010.
8. S. D'Angelo and V. Valimaki, "Generalized Moog ladder filter: Part II - explicit nonlinear model through a novel
   delay-free loop implementation method", IEEE/ACM TASLP 22(12), 2014.
9. A. Simper, "Linear trapezoidal integrated state variable filter" and related technical papers, Cytomic, 2013.
10. W. Pirkle, "Designing Software Synthesizer Plug-Ins in C++", Focal Press (Korg35, ladder, diode ladder and SEM
    chapters), and his application notes on VA filters. Read for the circuits' behaviour only. **None of the book's
    code is used.**
11. V. Valimaki and A. Huovilainen, "Oscillator and filter algorithms for virtual analog synthesis", Computer Music
    Journal 30(2), 2006.

Measurement methods:

12. A. Farina, "Simultaneous measurement of impulse response and distortion with a swept-sine technique", AES 108th
    Convention, 2000, preprint 5093.
13. A. Novak, P. Lotton and L. Simon, "Synchronized swept-sine: theory, application, and implementation", J. Audio
    Eng. Soc. 63(10), 2015.
14. R. Pintelon and J. Schoukens, "System Identification: A Frequency Domain Approach", 2nd ed., Wiley-IEEE Press,
    2012 (multisines, odd random-phase multisines with detection lines, best linear approximation).
15. M. R. Schroeder, "Synthesis of low-peak-factor signals and binary sequences with low autocorrelation", IEEE
    Trans. Information Theory 16(1), 1970.
16. P. D. Welch, "The use of fast Fourier transform for the estimation of power spectra", IEEE Trans. Audio
    Electroacoustics 15(2), 1967.
17. F. J. Harris, "On the use of windows for harmonic analysis with the discrete Fourier transform", Proc. IEEE
    66(1), 1978.
18. J. F. Kaiser, "Nonrecursive digital filter design using the I0-sinh window function", Proc. IEEE ISCAS, 1974
    (the half-band design).
19. R. Bristow-Johnson, "Cookbook formulae for audio EQ biquad filter coefficients" (the controls, as in
    `filter_vst.ember`).

Product names (MS-20, Korg35, TB-303, SEM and Moog) are trademarks of their owners. They appear only in comments and
docs, to say which circuit a filter models.

## 10. Results (filled in at stage R)

To be written by the stages: measured values against targets per filter, any recorded tolerance changes and why, the
Newton decision, the aarch64 instruction counts, and the user's D1-D6.

**Stage L0/L1 (2026-12-21), as built; deviations from sections 2 and 5:**
- Built: `plan_runner.hpp`, `denormal_guard.hpp`, `filter_lab run|measure|selftest`, 17 checks (`response cutoff slope
  resonance thd dc stability denormal zipper glide blocks precision channels reload rate_change latency cpu`), the
  multisine estimator, reference models `thru delay:N rbj_lp/hp/bp onepole_lp/hp`, Markdown/SVG/CSV/TSV reports,
  `docs/FILTER_LAB.md`. Not built yet: `selfosc nonosc compress contrast alias`, swept-sine and Welch estimators, noise
  and oscillator signals, PNG spectrogram, renders, `lint`, `design-halfband`, the filter models.
- The spec's `against=digital` is written `model rbj_lp` (or `against=rbj_lp`).
- Controls: the biquad control measures within 0.0001 dB and 0.001 degrees (tolerance 0.001 dB and 0.01 degrees).
  The shipped `filter_vst.ember` does NOT meet the plan's 0.02 dB at Cutoff 50 Hz, Q 10: it measures 0.034 dB and 0.34
  degrees, which an independent f32 coefficient calculation reproduces (0.033 dB). That is a property of the script,
  so its spec uses 0.05 dB and 0.5 degrees and records why.
- Mutants: 11 stand-ins on the controls (section 5.3's 19 are edits of the filters and wait for F1 to F4), plus the broken
  `filter_vst` copy and the `dc_offset` control. `m_nosmooth` also fails `stability` (the DF2T state blows up when
  coefficients jump), a sound reason to list it as an expected failure.
- `zipper` measures the sidebands at carrier +/- m fs/512 (a block-rate modulation produces sidebands around the
  carrier, not at multiples of fs/512 from DC), with the carrier at the swept parameter's base value so the response
  is steep there. The controls use -46 dB: the 4 ms-smoothed control measures -50 dB, the unsmoothed mutants -41 dB.
- `rate_change` probes at the cutoff (`probe=1`), not fc/4: at fc/4 a filter that misreads the rate moved the level by less than 0.1 dB.
- `cutoff vs=set` corrects the lowest-line reference level by the bound model's droop between DC and those lines.

**Stages F1 to F4 (2026-12-22), as built; deviations from sections 3, 4 and 5 and the findings.**

*Built.* Four scripts in `examples/filters/` (`howl_vst.ember`, `cascade_vst.ember`, `prism_vst.ember`,
`squelch_vst.ember`), each with a `.flab` spec, run in CTest as `filter_lab_howl`, `_cascade`, `_prism`, `_squelch` (quick
tier, 35 to 58 s each on this machine) and compile-checked by `vst_dsp_harness`. New lab pieces: the circuit models
(`tools/filter_lab/models_circuits.cpp`, `howl|cascade|prism|squelch` with `:tpt` or `:analog`, closed forms written from
section 4 and not from the scripts' state equations; `selftest` checks their anchors: -3 dB at 0.6436, 0.5189, 0.4350 and 0.1056
x Cutoff, peaks of 12.7 and 14.0 dB at 0.9 of threshold, K_crit 7/3, 2, 4 and 17), the checks `selfosc`, `nonosc`, `compress`,
`contrast`, `alias`, `thd` rules `monotonic` and `odd_over_even`, `render`, `design-halfband`, five filter mutants
(`m_nosat_cascade`, `m_lateclip_howl`, `m_noos_howl`, `m_norfloor_prism`, `m_noprewarp_howl`, each failing exactly its listed
checks and passing the rest).

*Quick-tier summary lines* (48 and 96 kHz): Howl 37 checks, Cascade 35, Prism 35, Squelch 34, all as expected (0 not as expected). The linear
checks match the closed-form `tpt` models to 0.0001 to 0.03 dB and 0.001 to 0.25 degrees (tolerance 0.05 dB, 0.5 degrees).

*Deviations from the plan, with reasons.*
1. **Oversampling is 1x and 2x only** (`Quality` 0 and 1, default 1): the 4x stage was cut. So the plan's Quality 2 targets
   (alias at most -70 dB) are not built. The 2x half-band is the planned 71-tap FIR (0.00074 dB, 81.4 dB, 35 samples latency).
2. **No CV input.** `CVDepth` (id 6) is declared, to keep the ids, and has no effect. No `@sidechain`.
3. **No crossfade for discrete changes.** `Character` and `Morph` pass through the 5 ms smoother (so Character moves over
   ~3.5 ms); `Mode` changes at once (the modes share state); a `Quality` change clears the oversampler (a click). The plan's `zipper`
   part (c) is not built, so none of this is measured.
4. **The cores call no natives, but the glue does:** `tan_f64` (twice per sample), `exp_f64` (four calls per sample) and `log_f64` (per Cutoff
   change) set the prewarped gain, the smoothers and the gains, and the `audio_*` natives carry the I/O; there are no `fl_tan` or `fl_exp2`
   helpers. Prism's Q is computed in the core by a Taylor series (no native). So the cores (`@filter-core`) and the shared helpers are free of
   natives, which is what option (b) needs, but **bit-exact parity holds for the core given `fx_g` and `fx_c` only**: the cutoff-to-g mapping and the
   smoothers need their own subset implementation or a stated tolerance (sections 0 and 6.3). The plan's "bit-identical C++ and JavaScript" for the
   whole script was wrong as written.
5. **Saturator constants** (ours, section 4's starting points were guesses). Howl Late: limiter gain 4, offset 3.2 (units of full
   scale); Howl Classic: a forward soft clip with ceiling 0.8 (not the gain-58 `fl_limiter`: dividing that by its gain crushes
   everything above 0.01 of the ceiling); Cascade: stage scale 3; Squelch: diode-pair scale 12; Prism: unit scale. They were set to
   put the oscillation RMS inside the plan's windows (Howl -12..-1, Cascade -15..-3, Squelch -15..-3 dBFS) while keeping the THD targets.
6. **Linear checks run at -60 dBFS (Howl, Cascade), -70 (Squelch), -80 (Prism)**, not -40: with the resonance peak the saturators move
   the response with level (Late at Resonance 0.9: 0.35 dB at -40 dBFS, 0.04 dB at -50, 0.004 dB at -60).
7. **`glide` takes the 63% point in octaves** (`domain=log`): the filters smooth log(cutoff), so the rise in Hz is 1.46 tau, not tau.
   Measured 5.05 to 5.17 ms against 5 ms at 48 kHz. Prism's glide runs at `Resonance=0` (a resonant probe is not monotonic in cutoff).
8. **`stability`** uses `peak_max=48` (the plan's relative bound, input peak x net passband gain, is not built; measured peaks are 2.3 to 3.4).
9. **Rates** in the specs are 48 and 96 kHz (44.1 kHz is covered by `rate_change`, not by the sweeps). No full-tier report was run:
   the specs contain no `[full]` lines, so the full tier differs from the quick tier only in running `selfosc` onset at every point.
10. (Withdrawn: the analog-reference rule is checked at Cutoff 100 and 1000 Hz up to 4 fc, see "Checks added after review".)
11. `denormal`: the state flush threshold is 1e-24, not 1e-30. Squelch's output is a state times g^3 at a low cutoff, and a
    flushed-at-1e-30 state produced f32 subnormal output samples (88 of them at Cutoff 20, FTZ off). The glue also flushes the output.
12. `latency` asks the plan that ran the impulse (a script may set its latency while processing); `get_latency()` returns the default
    Quality's 35 samples until the first block.

*Findings (targets not reached, and what was pinned).*
- **Zipper:** the plan's -70 dB is unreachable (section 10, stage L1). The filters measure -47.2 to -59.0 dB; the specs gate at -46.
- **Solver fix found by the review of the alias numbers.** The first build linearised each nonlinearity at the previous sample's
  operating point only; at hard drive that let one unclamped sample through at each zero crossing (Howl Classic's raw render peaked
  above its 0.27 ceiling). Each core now runs a fixed corrector: solve, recompute the secant gains from the solution, solve again
  (`howl_sec`, Cascade, Prism and Squelch `fx_tick`; Newton iteration was not needed). Howl Classic with `Drive=1, Quality=0` now peaks at 0.201
  (= 0.8 x 0.25). The linear checks are unchanged (the gain state is zero at low level), self-oscillation level and pitch move by
  under 0.1 dB and 1 cent for Howl, none for the others.
- **Alias (after the corrector), Howl Classic at Drive 1, 2.5 kHz at 0 dBFS, Cutoff 6 kHz:** -32.2 dB at 48 kHz and -54.0 dB at 96 kHz with 2x
  oversampling (was -26.0 and -51.6); Howl Late -93.1 and -139.4. Cascade -97.3 and -129.9, Squelch -150.7 (the f32 floor). Howl Classic is
  genuine aliasing of its output clip (the RK4 reference sampled the same way gives -17.7 dB at Quality 0 against the script's -17.2 dB,
  and -32.6 against -32.2 at Quality 1), so its pins (-30 at Quality 1) are honest and 4x oversampling or anti-derivative anti-aliasing
  of the output clip would be its remedy; it is not built. **Prism's original -18.0 and -46.9 dB were not aliasing, and the diagnosis
  recorded here before ("the integrator clipping generates harmonics the 2x rate cannot hold", remedy 4x or ADAA) was wrong.** An
  independent RK4 integration of Prism's own equations gives -84.7 dB of non-harmonic energy and a peak of 3.12 at that point; a C++ port
  of the script's scheme reproduces the lab's numbers exactly (-3.5 dB and a peak of 11.8 at Quality 0, -17.7 dB at 96 kHz internal);
  8 and 60 corrector passes and an exact implicit solve of the trapezoidal step by bisection land in the same place (-7.9 and -18.4 dB).
  The cause is the trapezoidal step itself against the flat-topped `fl_tanh` on the integrator inputs, with +24 dB of drive: the high-pass
  signal crosses the whole knee within one sample, so the sampled integrator input no longer follows the circuit. It tracks the ODE at
  220 Hz at every drive (the driven saw bass peaks at 13.28 at 48 kHz and 13.07 at 192 kHz) and fails with loud content above about 1 kHz
  at Drive 0.5 or more (Quality 0: -31 dB at 0 dBFS and Drive 0.5, up to -0.3 dB at Drive 1). **The first fix, bounding Prism's drive to +4 dB at
  Drive 1 (2 dB makeup), moved the gated point but not the cause, and a second review found two faults it left: (1) at Quality 0 one
  loud click at a high Cutoff left Prism oscillating at full level for ever with silent input (Drive 1, Resonance 1, kick 1 at 48 kHz: +15.6 dBFS
  at Cutoff 18000, +13.5 at 17000, +2.2 at 14000; at 44.1 kHz at 13000, 15000 and 17000; kick 4 also at Drive 0 and Resonance 0.7), which
  the RK4 circuit and Quality 1 do not do; (2) input above 0 dBFS or a Cutoff of 12000 to 15000 still gave junk (Quality 0, Cutoff 12000,
  5 kHz at +4 dBFS: -4.7 dB with peak 6.8 against the reference's 2.48; +12 dBFS: -0.0 dB, peak 16.2). Both have one cause, found by
  porting the step to C++ next to the RK4: the plain trapezoid, sampled against a flat-topped saturator, has a limit cycle of its own (a period-8
  bang-bang orbit at 6 kHz, |bp|, |lp| about 7, that the circuit's slow sub-sample switching loss cannot damp because the switching is quantised
  to the sample), and neither the secant gains nor an exact nonlinear solve of the trapezoid (bracketed Newton: still 54 of 144 click cases
  latched) remove it; a saturator with a leak (slope 0.3 beyond the knee) and the damped step weights tried (theta up to 2) either still latched
  or lost the peak by 40 percent. **The fix is the step:** the core now uses the discrete-gradient form of the trapezoid (see 4.3), whose energy
  balance V(new) - V(old) = -2 g r2 D(hp)^2 cannot latch at any g or level; the response checks are unchanged (small-signal D is the trapezoid).
  Measured before (the plain trapezoid, 5171658) and after, with `filter_lab run` at 48 kHz, Drive 1 unless stated; non-harmonic energy,
  peak against the RK4 circuit, fundamental against it:

  | Point | Before | After | Reference |
  |---|---|---|---|
  | Q0 C6000 R0.7 2.5k, 0 dBFS (gated before) | -123.6 dB, peak -35.5%, h1 -3.4 dB | -121.2 dB, -35.4%, -3.4 dB | -84.7 dB, 2.476 (abrupt start: the high branch of the jump resonance; gated per branch with `ramp`) |
  | Q1 C6000 R0.7 2.5k, 0 dBFS | -93.9 dB, +2.5% | -130.0 dB, +1.6%, +0.1 dB | -151.3 dB |
  | (a) Q1 C15000 R0.5 7k, 0 dBFS | -32.7 dB, +18.1%, +1.3 dB (FAIL) | -50.3 dB, +10.8%, +0.8 dB (PASS) | -92.3 dB |
  | (b) Q1 C12000 R0.7 5k, 0 dBFS | peak -35.0%, h1 -3.4 dB | peak -34.9%, h1 -3.4 dB | jump resonance (gated per branch with `ramp`) |
  | (c) Q0 C6000 R1 6k, +2 dBFS | -0.3 dB, peak +230%, h1 -4.2 dB | -311.5 dB, +6.6%, +0.5 dB | -222.6 dB |
  | (d) Q0 C12000 R0.7 5k, +4 dBFS | -4.7 dB, peak 6.84 (+176%) | -29.5 dB, peak 3.33 (+34.6%) | -39.7 dB, 2.477 |
  | (d) Q0 C12000 5k, +12 dBFS | -0.0 dB, peak 16.2 (+552%) | -33.6 dB, peak 3.31 (+34%) | -39.7 dB |
  | (d) Q1 C12000 5k, +12 dBFS | -15.1 dB, peak +33.8% | -48.5 dB, +6.6%, +0.5 dB | -53.4 dB |
  | (d) Q0 C6000 2.5k, +12 dBFS, Drive 0 | -33.0 dB | -59.4 dB, peak +6.6% | -84.7 dB |
  | click, Q0 Cutoff 18000, R1, Drive 1, kick 1, 48 kHz | +15.6 dBFS after 1.5 s | below -100 dBFS | decays |

  The `decay` check (kick 1 and 4, Quality 0 and 1, Cutoff 1000 to 20000, Resonance 1, Drive 0 and 1, 44.1 and 48 kHz; plus Resonance 0.7
  at kicks 0.5 and 30) fails 19 of 112 points on the plain trapezoid and none on the new step. `nlref` now also gates Cutoff 12000 to 15000 at
  Quality 0 (+3 dBFS) and Quality 1 (0 to +12 dBFS). What stays off the gates, with the reason: Quality 0 above 0 dBFS at Cutoff 12000 to
  15000 reads the peak 34 to 70 percent high (the prewarped gain's slew, tan(theta)/theta, 1.27 to 1.5 there; the price of the exact
  cutoff), the junk at Cutoff 15000 with a strong or high tone above, Quality 1 at Cutoff 15000 above 0 dBFS reads -49 to -47 dB against the -50 gate, and
  abrupt starts at the jump resonance (the ramped points are gated). The `alias` pin is `max_db=-60` for both qualities (it was `x,-15`, which gated nothing
  at Quality 0 and passed -18 dB at Quality 1), and `nlref` gates the point against the circuit. Cost: the new core runs a bracketed Newton
  iteration with two logarithm series per iteration, 2 to 3 per sample on average (section 4.3). The first version tested the bracket before convergence and
  cost 5 to 12 times that on near-silent input (impulse tail at 96 kHz Quality 1, 192 kHz internal: 12 to 25 microseconds per sample against a 10.4 microsecond real-time budget; 4 to 7 after the fix, on a machine
  at load average 25 to 37, so the timings are indicative) and put a noise floor on silence; testing convergence first fixed both. The Prism quick tier takes about 4 minutes of CPU (the
  `filter_lab` CTest timeout is back to 300 s, 900 s under an emulator). The plan's cpu figures (not done) must be redone for Prism.
- **Large-signal reference (`nlref`).** The `thd`, `compress`, `contrast` and `alias` windows are fitted to the scripts' own output, which is why
  the Prism defect passed. `nlref` (2.8; `tools/filter_lab/ref_ode.cpp`) integrates each circuit's equations with RK4, 32 steps per internal
  sample, and compares non-harmonic energy, peak and the fundamental with the script at Drive 1. The selftest checks the reference against
  the analog circuit models at small signal (within 0.0000 dB at seven settings, covering every filter, mode and character) and that halving the step
  changes the waveform by less than 2e-8 (relative rms). The reference's equations are the circuits' state equations (section 4); they share the
  saturator shapes and scales with the scripts, so a wrong scale constant is invisible to it, but a wrong discretisation or solve is not. All
  four filters agree with it in every gated point and mode to within 0.25 dB on the fundamental and 3% on the peak, except Prism and Cascade at Quality 0
  and Cutoff 6000 (fs/8): Prism -35% on the peak and -3.4 dB on the fundamental, Cascade +6% and +0.6 dB (so the Cascade point there gates at
  `nh_floor=-40`, and Prism is gated at Cutoff 3000 instead). Three mutants fail it for the reasons listed: `m_hotdrive_prism` (the former +24 dB: -18.0 dB at Quality 1 against the reference's
  -151, fundamental -2.5 dB against +7.2), `m_longring_prism` (`nonosc`) and `m_noguard_cascade` (`nonfinite`). Those hot-drive numbers are the plain trapezoid's; with the discrete-gradient step the +24 dB mutant makes no junk and fails `nlref` and `alias` only through the level it delivers against the reference's +4 dB. The mutant for the step itself is `m_trapezoid_prism` (the script of commit 5171658): `decay` and `nlref` fail, the small-signal checks pass.
- **`decay`** (new) is the impulse-then-silence gate: it does not time the ring (the bilinear step stretches linear decay by 2 theta / sin 2 theta, 3.3 x at 18000 / 48000, so `nonosc`'s 2 T60 would fail there with no latch at all) but requires the last 0.25 s of 1.5 s (`seconds`, `tail`) to sit below -100 dBFS with every sample finite.
- **`nonosc`** had a 0.1 s envelope window, so a decay time could never read below 0.1 s, and the gate `t <= 2 T60 + 0.1` passed a ring
  five times too long at Cutoff 3000 (it printed "-60 dB after 0.10 s ... target <= 0.04 s" and passed). The window is now T60 / 12, the
  decay time is the end of the first window below -60 dB, and the gate is `t <= 2 T60` exactly as printed. Prism measures 0.119 s against
  a T60 of 0.110 s at Cutoff 500 and 0.0213 s against 0.0183 s at 3000.
- **A non-finite input sample** (one `inf`, `NaN` or `1e39` on the f32 path) left all four filters emitting NaN forever: `fl_flush` passes NaN, the
  wrapper only zeroes the output, and `save_state` wrote the poisoned state into the blob, so it survived hot reload and a saved session. The shared
  glue now drops any input that is not below 1e18 in magnitude (the comparison is false for NaN) before it reaches the oversampler, and restarts a
  channel (its core state and its oversampler rings, not its smoothers) when its output is not below 1e18; the blob layout is unchanged. The
  `nonfinite` check feeds `+inf`, `NaN` and `1e39` at Quality 0 and 1, f32 and f64, and requires finite output throughout, the clean run's output
  within 0.1% half a second later, and a finite state after the hot-reload migration. `m_noguard_cascade` fails it with 33,600 non-finite samples.

- **Howl Classic THD at Drive 1, 0 dBFS, fc/8:** -7.5 dB (unchanged by the corrector), just outside the plan's provisional -30..-8 window; pinned at -30..-6.
- **Howl Late at fc/2, Resonance 0.7, Drive 1, 0 dBFS:** THD -42.6 dB (offset 2.0), -40.8 (2.5), -39.0 (3.2); the larger the offset
  the more it distorts at this extreme drive (the distortion is limiter-sized, not signal-sized). Offset 3.2 gives -39.0 dB, which meets the plan's at least -40.
- **Self-oscillation pitch:** Howl 1 to 20 cents up to 5 kHz at Quality 1, 40 cents at 10 kHz (rule 25 and 50); Cascade -19.6 cents at 50 Hz
  (rule 20, marginal: the stage saturators lower each pole slightly; independent of the rate); Squelch -12 to +11 cents (the 10 kHz point at 48 kHz). The default linearised
  solve was enough; no Newton steps were added.
- **Howl onset** 0.97 to 1.03 holds; **Prism** does not self-oscillate (`nonosc`: 60 dB decay within 2 T60 at Q 25).
- **Squelch Thin** adds a slow pole at high resonance and a low cutoff (tens of ms at 50 Hz), so its response grid starts at 200 Hz.

*Checks added after review.* Every spec now repeats `dc`, `denormal`, `blocks`, `precision`, `channels` and `reload` at `Quality=1` (the shipped
default, the oversampler path), and `stability` runs a second torture at `Resonance=1.1 Drive=1` held (Comp=1 for Cascade and Squelch) with only the other parameters
jumping: all pass (peaks 1.4 to 5.8). Prism's response grid is split: `floor_db=-40` applies only to Morph 0.25 to 0.75 (the notch region). The analog-reference
comparisons are restored to Cutoff 100 and 1000 Hz with `f_hi=4fc` (the 1.05 dB miss of note 10 above was at 4.8 fc, beyond the plan's 4 fc bound; note 10 is
withdrawn). Squelch's Thin response grid keeps the 50 Hz point with a longer settle (7 periods of 65536; the loop pole is about (1+K)/wh, a few hundred ms).
Known: the Squelch `compress` check needs `Comp=0.5` (at Comp 0 the resonance peak falls only 0.44 dB, because the diode ladder's compression is the Comp feature),
and Howl's `resonance` grid starts at 0.6 (at 0.3 there is no peak to measure).

*Not done.* The plan's other 14 mutants, Newton steps, CV, the 4x stage, crossfades and `zipper` (c), the relative `stability` bound,
the save_state blob scan, `lint` (replaced by the assemble check), the acid-retrigger scenario, full-tier reports, the aarch64 instruction
counts, the user's D1 to D6 (integration is not started), and the `cpu` figures.

*Listening renders* (a work folder outside the repository, 12 s, 48 kHz, saw bass line, triangle cutoff sweep, Quality 1): per filter at
Resonance 0.3, 0.7 and 0.95 (`*_res_low|medium|high.ogg`; Howl in both characters; Prism in LP mode; Squelch with Comp 0.5), plus
`howl_classic_scream.ogg` and `howl_late_scream.ogg` (Resonance 1.05, Drive 0.8), and `filter_responses.png`, a contact sheet of
the measured and model responses. Judging by ear (D5, D6) is the user's.

## Appendix A. Reproducing section 1's measurements

### A.1 The compile probe

1. Copy `examples/vst3_wrapper/*.ember` and `*.audiopipe` into a fresh `mktemp -d` directory.
2. Replace `tremolo_vst.ember` there with the probe script. The probe holds a `struct Ch { s1..s4: f64; os: f64[8]; }`
   global array with a repeat literal, an `f64[64]` global, a `const f64[4]`, an `@realtime` rational saturator, a
   Taylor tangent, a 10-argument f64 helper, an inner `while` loop, `tan_f64`, `exp_f64` and `@sidechain`.
3. Run this branch's `vst_dsp_harness <gain_plugin> <delay_plugin> <that dir>`.

Result: `[PASS] compile-check all 13/13 *_vst.ember plugins`.

### A.2 The cost probe

- **The script.** `ladder_probe.ember`: a 4-pole TPT ladder with one [3/2] Pade saturator on the feedback sum, `g`
  from `tan_f64` once per block, per-sample `audio_load_sample` and `audio_store_sample`.
- **The baseline.** `pass_probe.ember`: the same script storing x unchanged.
- **The driver.** `bench2.cpp` compiles a script with `ProcessPlan::compileSingleScript` and runs N 512-frame blocks
  at 48 kHz. Mode `e` runs the script, mode `c` a C++ copy of the ladder maths (`noinline`), and mode `n` only the
  input generator.
- **Build for aarch64.**
  1. Configure a fresh `mktemp -d` build with `-DCMAKE_TOOLCHAIN_FILE=console/linux/toolchain-aarch64-rk3326.cmake`.
  2. Build the target `ember_vst3_processor`.
  3. Link: `aarch64-linux-gnu-g++ -O2 -mcpu=cortex-a35 -static bench2.cpp -Wl,--start-group
     libember_vst3_processor.a libember_frontend.a libember_ext_audio.a libember_ext_math.a libember.a
     libember_ed25519.a -Wl,--end-group -lpthread`.
- **Count.** `qemu-aarch64 -plugin <qemu-9.2.3 build>/tests/tcg/plugins/libinsn.so -d plugin ./bench2_a64 <script> <mode>
  <blocks>`, at 100 and 300 blocks. Instructions per sample = (count(300) - count(100)) / (200 x 512).
- **Raw counts:**

  | Run | 100 blocks | 300 blocks |
  |---|---|---|
  | `e` ladder | 73,572,812 | 193,991,568 |
  | `e` pass | 31,489,224 | 68,451,159 |
  | `c` | 17,256,388 | 25,042,288 |
  | `n` | 13,825,523 | 14,749,611 |

- **Host.** The same driver built natively (g++ 12.2.0 `-O2`) gave 241.6 ns per sample (ladder) and 25.5 ns
  (pass) for Ember, and 19.5 ns for C++, at a load average of 22 to 23.
