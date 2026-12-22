# filter_lab: a lab for Ember VST filter scripts

`filter_lab` compiles an Ember `@realtime` VST script with the call the VST3 wrapper itself uses
(`EmberVst3::ProcessPlan::compileSingleScript`: same JIT, same `@realtime` rules, same `audio_*` and math natives),
feeds it test signals entered as spectra, and checks the result against reference models. A script that passes the
lab runs unchanged in the VST wrapper and hot-reloads there. The design and the plan for the classic-circuit filters
that will be built on it are in `docs/planning/plan_FILTER_LAB.md`.

Status (2026-12-22): the lab (stages L0 and L1) and the four classic-circuit filters (stages F1 to F4: Howl, Cascade,
Prism, Squelch in `examples/filters/`) are built, with the checks they need (`selfosc`, `nonosc`, `compress`,
`contrast`, `alias`, `nlref`, `decay`, `silence`, `nonfinite`) and the circuits' reference models and large-signal reference. What is not built is listed at the end of "Controls and mutants".

## Build and test

```
cmake -S . -B build -DEMBER_FILTER_LAB=ON          # ON by default
cmake --build build --target filter_lab
ctest --test-dir build -R filter_lab                 # filter_lab_selftest, filter_lab_controls
```

Run it from the repository root or give absolute spec paths; paths inside a spec are relative to the spec file.

## Command line

```
filter_lab run <spec.flab> [--tier quick|full] [--out DIR] [--only CHECK[,CHECK...]] [--no-ftz]
                           [--gate-time] [--seed N] [--no-plots]
filter_lab measure <script.ember> [--param NAME=VALUE]... [--signal "<signal spec>"] [--rate HZ]
                           [--model NAME] [--out DIR]
filter_lab render <script.ember> [--out x.wav] [--sweep lo,hi] [--param NAME=VALUE]... [--seconds S] [--bpm B]
                           [--rate HZ] [--gain G]
filter_lab design-halfband [--taps N] [--beta B] [--pass F]
filter_lab selftest
```

Exit codes: 0 every check came out as expected (a check marked `expect ... FAIL` must fail); 1 a check failed or an
expected failure passed; 2 a usage or spec error; 3 a compile error or a trap outside a check.

`render` plays a 16-step saw bass line (55 to 110 Hz, band-limited, so aliasing is the filter's) through the script while
`Cutoff` sweeps `lo` to `hi` to `lo` (a triangle in pitch) and writes a float WAV; `ffmpeg -i x.wav -c:a libvorbis -q:a 6
x.ogg` makes the listening copy. `design-halfband` prints the Ember `const` table of the 2x oversampler's half-band FIR
(`--taps 71 --beta 8 --pass 0.42` is the one in `examples/filters/`: 0.00074 dB ripple, 81.4 dB rejection) and measures it.

### Entering a spectrum: `measure`

`measure` is the quick path: give a script, parameters and a spectrum, get the measured magnitude and phase.

```
filter_lab measure examples/vst3_wrapper/filter_vst.ember --param Cutoff=800 --param Q=4 \
    --signal "multisine spectrum=points:30/-24,300/-12,3000/-12,15000/-36 level=-20 period=65536 periods=4 settle=2 lines=48" \
    --model rbj_lp --out /tmp/filter_vst_800
```

It writes `report.md`, `plots/*.svg` (measured solid, reference dashed, log frequency, dB) and `data/*.csv`
(frequency, measured dB and degrees, reference dB and degrees). Without `--model` the reference is the flat 0 dB `thru` line and the tolerances are opened, so only the measured curve is of interest.

**Spectrum forms** (`spectrum=`): `white`, `pink` (-3.01 dB/oct), `brown` (-6.02 dB/oct), `tilt:<dB/oct>`,
`points:<Hz>/<dB>,...` (linear in dB over log frequency, flat beyond the ends), `band:<f1>-<f2>`. A spectrum is a
power spectral density in dB: each line of a multisine carries the density times the frequency spacing it stands for.
So `pink` on log-spaced lines gives equal-power lines. `level` is the signal's RMS in dBFS.

**Signal kind in this build:** `multisine`, a periodic sum of sines with Schroeder phases, one line per FFT bin
(`lines=all`) or log spaced (`lines=<per octave>`, default 48). Because it is periodic, the transfer estimate (average
of the kept periods divided by the input spectrum) is exact for a linear filter, with no windowing. Keys: `spectrum
level period periods settle lines fmin`. `period` is a power of two in samples (default 65536); the first `settle`
periods are discarded. The energy on unexcited bins is reported as `nl` (distortion and noise, in dB relative to the
excited energy). Noise, sweeps, oscillator signals and the Welch and swept-sine estimators of the plan are not built
yet.

### The spec format (`.flab`)

One directive per line; `#` starts a comment; arguments are `key=value` words. `[quick]` or `[full]` in front of a
line restricts it to that tier (the quick tier cuts every range to 3 points and uses at most two rates).

| Directive | Meaning |
|---|---|
| `filter <path>` | Script under test. |
| `include <spec>` | Run another spec (its own filter and state). |
| `rates <hz>...` | Sample rates (default 48000). Every check runs at every rate unless it gives `rates=`. |
| `blocks <n>...` | Block sizes for `blocks` (default `1 3 64 128 333 512 4096`). |
| `channels <n>` | Channel count for the multi-channel checks (default 2). |
| `set <Param>=<v>...` | Parameter defaults for every check. |
| `model <name>` | Reference model: `thru`, `delay:N`, `rbj_lp`, `rbj_hp`, `rbj_bp`, `onepole_lp`, `onepole_hp`. `howl`, `cascade`, `prism`, `squelch` (suffix `:tpt`, the default, or `:analog`) are the circuits' closed-form models: `tpt` evaluates the transfer function at the prewarped trapezoidal frequency map at the internal rate (`Quality` 1 means twice the host rate, and adds the half-band's 35-sample delay), `analog` at s = j w_cal f / fc. They read `Cutoff`, `Resonance`, `Mode`, `Character`, `Comp`, `Morph`, `Thin`, `HPCutoff`, `HPPeak`, `Quality` and `Output`. `rbj_*` read `Cutoff` and `Q` and mirror `filter_vst`'s clamps (20 Hz to 0.45 fs, Q 0.1 to 10); `onepole_*` read `Cutoff` and model a TPT one-pole. A check may override it with `against=<name>`. |
| `signal <id> <kind> key=value...` | A named signal; a check refers to it with `signal=<id>`. |
| `check <name> key=value...` | A check. A key starting with a capital letter or `#id` is a plugin parameter (by `@param` title, spaces removed, case-insensitive); it takes a value, a list `a,b,c` or a range `a..b/n` (log spaced for Hz parameters, `lin:`/`log:` prefix overrides) and sweeps. Several swept keys make a grid. Other keys are the check's own. |
| `expect <check>[#n] PASS\|FAIL` | The expected outcome of that check (the nth of that name; default all). Every check without an `expect` must pass. |
| `render ...` | Accepted and ignored in this build. |

Example (`tests/filter_lab/controls/rbj_lp_f64.flab`, abridged):

```
filter rbj_lp_f64.ember
rates 48000
set Cutoff=1000 Q=0.7071
model rbj_lp
signal ms multisine spectrum=pink level=-30 period=65536 periods=4 settle=2 lines=48
check response  signal=ms Cutoff=50,1000,15000 Q=0.7071,2,10 tol_db=0.001 tol_deg=0.01
check cutoff    signal=ms vs=set Cutoff=100,1000,8000 Q=0.7071 tol_cents=0.5
check glide     param=Cutoff tau_ms=4 tol=0.08 rates=48000,96000
check blocks
check reload
```

## Checks in this build

Every check starts each measurement from a fresh plan (so global state never leaks), runs with FTZ/DAZ on as the VST
wrapper does (off in `denormal`, and with `--no-ftz`), and never sanitises the output: a non-finite sample is a
failure. A trap fails the check with the trap reason. Defaults below are overridable keys.

| Check | Measures | Default pass rule |
|---|---|---|
| `response` | Magnitude and phase against the model, multisine | worst deviation within `tol_db` 0.05 and `tol_deg` 0.5, over lines above `floor_db` -60 dB of the reference and within `f_lo` 20 Hz .. `f_hi` 0.45 fs |
| `cutoff` | The -3.0103 dB (half-power) frequency, relative to the DC gain | within `tol_cents` 5 of the model's (like for like), or of the set `Cutoff` with `vs=set`; `type=hp` for a high-pass |
| `slope` | dB per octave by least squares over `band=lo..hi` (`4fc..16fc`, `fc/16..fc/4`, Hz; `fc` is the `Cutoff`) | within `tol` 0.3 of the model's fit over the same band |
| `resonance` | Peak gain, peak frequency and Q (the -3 dB bandwidth below the peak) | within `tol_db` 0.3, `tol_cents` 5, `tol_q` 3% of the model |
| `thd` | THD and H2..H5 of a coherent sine over a grid of `f` and `level` (peak dBFS) | `max=`, `min=` bounds on THD in dB; `monotonic=level` (THD may not fall more than 1 dB as the level rises); `odd_over_even=<dB>` (odd harmonics H3..H9 over even H2..H10); `ref_cubic=<a>` compares H1 and H3 with the closed form for y = x - a x^3/3 within `tol_db` |
| `dc` | Mean output with zero input, and with a zero-mean multisine | at most `max_dbfs` -80 |
| `stability` | Torture: noise plus a 55 Hz square, every parameter jumped to a random value every 32 samples, odd block size, finite and bounded | all finite, peak at most `peak_max` 16 (the wrapper's clamp) |
| `denormal` | FTZ off: loud noise for 1 s, then silence | no subnormal f32 output sample from 1 s after the input stops (`silence=` seconds) |
| `zipper` | A host-style parameter ramp (one change per 512-frame block, `param=`, +/-2 octaves) under a carrier at the parameter's base value; energy at carrier +/- m fs/512 | at most `max_db` -70 (the controls use -46: see the controls table) |
| `glide` | 63% rise time of the effective parameter after a step (a probe tone's amplitude, inverted through the model); parameters on the check line (such as `Resonance=0`) apply; `domain=log` takes the 63% point in octaves, for a script that smooths log(cutoff) | `tau_ms` within `tol` 10% at every rate |
| `blocks` | Same input and sample-accurate parameter changes at every block size, f32 and f64 paths | bit-identical |
| `precision` | f32 path against f64 path | at most 2^-23 of the peak apart |
| `channels` | Different signals on L and R against two mono runs | bit-identical |
| `reload` | Hot reload: run, compile a fresh plan, `migrateStateFrom`, continue; and `load_state` with a truncated or null blob | bit-identical to an uninterrupted run; no trap and finite output after the bad blob |
| `rate_change` | The host changes the rate mid-stream (48k, 96k, 44.1k); a probe at `probe` x Cutoff (default 1) | within `tol_db` 0.1 of a fresh instance at the new rate, 200 ms after the change |
| `latency` | Impulse delay against `get_latency()` (asked of the same plan after the run, since a script may set it while processing) | within 1 sample |
| `selfosc` | A 1e-3 kick at `Resonance` 1.05 (or the one given): pitch against `Cutoff`, RMS level, steadiness over four 16384-sample windows; and, once per spec line (every point at the full tier), onset: a kicked filter at `onset=lo..hi` must decay below -60 dBFS under `lo` and exceed -40 dBFS over `hi` in 4 s or more. The settle time grows as 400/Cutoff seconds, so low cutoffs have time to grow. | `tol_cents` 25, `level=-12..-1` dBFS, steady within 0.5 dB, `onset=0.97..1.03`; `onset_test=off` skips the onset part |
| `nonosc` | An impulse at the given resonance (the filter must not self-oscillate): decay time to -60 dB against the model's T60 = 6.91 x 2Q / (2 pi fc) (`q=25`), with the envelope read in windows of T60 / 12 (the decay time is the end of the first window below -60 dB) | -60 dB within 2 x T60 (the printed target is the gate) and the window envelope never grows |
| `compress` | The resonance peak of a pink multisine measured at `level_lo` -40 and `level_hi` -6 dBFS | the peak gain falls at least `min_db` 3 |
| `contrast` | THD of a tone at `f` against `level=lo..hi/n` for two parameter sets `a=Param=v[+Param=v]` (the clipping one) and `b=` (the clean one) | `a` rises at least `rise` 20 dB, reaches `a_min` -30 dB; `b` stays at most `b_max` -60 dB |
| `alias` | Energy of a driven coherent sine that lies farther than max(5 bins, 1.5% of f0) from every harmonic, relative to the total | `max_db` is a list matched to the sweep in order (`x` prints only). It is a pin fitted to the script's own output; `nlref` is the ground truth. |
| `decay` | A single-sample impulse of `kick` (a list: 1,4) into silence, `seconds` 1.5: the last `tail` 0.25 s must stay below `max_db` and every sample must be finite. Catches a filter that latches into a full-level oscillation after a click (it does not time the ring: see `nonosc`) | at most `max_db` -100 dBFS |
| `nlref` | The large-signal reference (`tools/filter_lab/ref_ode.cpp`): the circuit named by `model` (howl, cascade, prism, squelch) as its differential equations, integrated by RK4 with `sub` (32) steps per internal-rate sample, driven by the same coherent sine at `f` and `level` (the script's input gain, comp gain and output gain are applied; Quality 1 decimates the reference through the same half-band). Compared by non-harmonic energy (the `alias` metric), peak and the level of the fundamental | non-harmonic at most max(reference + `nh_excess` 12 dB, `nh_floor` -50 dB), peak within `peak_tol` 0.15, fundamental within `h1_tol` 1 dB. The reference is validated by the selftest (small signal against the analog models, step halving). A circuit with a jump resonance (Prism at 0 dBFS from Cutoff fs_int/8 up: two stable responses, which belongs to the circuit at any cutoff) has a different answer by branch: `ramp` (seconds, with `lv0` dB, default -40) moves the drive level linearly in dB from `lv0` away to `level` and then holds, on both sides, so `lv0` below 0 compares the branch a rising level reaches and `lv0` above 0 the one a falling level reaches (`settle_s`, default 1.5, must exceed `ramp`); an abrupt start lands on either branch, so the script and the reference can sit on different valid ones and the point is not gated. `gate=0` prints the row without gating it |
| `nonfinite` | One `+inf`, `NaN` or `1e39` input sample in a 440 Hz sine, at f32 and f64; then the state is moved to a fresh plan (hot reload) | finite output throughout, within 0.1% of the clean run `recover` (0.5) s after the kick, finite state on silence |
| `silence` | A 1 s noise burst (`amp` 0.25), then `silence` (4) seconds of exact zeros | every output sample after `settle` (2) seconds of silence is exactly 0.0 (a solver that never settles leaves a noise floor in its state for ever; Prism's Newton loop did, at 5 to 12 times the cost) |
| `cpu` | ns per sample per channel, median of 5 (includes JIT compile) | printed; `--gate-time` with `max_ns` gates it |

## Reports

`--out DIR` (default `filter_lab_out/<spec name>`) receives `report.md` (a summary table, then every point with
measured and target values, the script's hash, tier and FTZ mode), `results.tsv` (one line per point),
`plots/*.svg` and `data/*.csv`. The console output has one `[PASS|FAIL] <check> <params> measured=.. target=..` line per
point and a `== check#n` summary per check. A sample is produced by `ctest -R filter_lab_controls` at
`<build>/filter_lab_out/controls/report.md`.

## Controls and mutants (what proves the lab)

`filter_lab_controls` runs `tests/filter_lab/controls.flab`, which includes one spec per script in
`tests/filter_lab/controls/`. A control must pass every check; a mutant (a deliberately broken script) must fail
exactly the checks its spec marks `expect ... FAIL` and pass the rest. A check that cannot tell a broken script from a
good one on an unrelated property is suspect.

| Script | What it proves |
|---|---|
| `rbj_lp_f64.ember` | The analysis is exact: response within 0.001 dB and 0.01 degrees against the cookbook formulas at fc 50, 1000, 15000 and Q 0.7071, 2, 10; cutoff within 0.5 cents; slope, resonance, THD, DC, torture, FTZ-off denormals, zipper, glide (4 ms at 48 and 96 kHz), block, channel, precision, reload and rate-change invariance. |
| `filter_vst.ember` (the shipped biquad, unchanged) | A shipped script passes at its honest accuracy. **Finding:** its f32 coefficients (`1 - cos(w0)` rounded in f32) cost up to 0.034 dB and 0.34 degrees at Cutoff 50 Hz, Q 10 (an independent f32 coefficient calculation gives 0.033 dB; 0.0001 dB at 1 kHz). Its smoothing is a fixed 0.005 per sample, so 4.16 ms at 48 kHz and 2.08 ms at 96 kHz. |
| `filter_vst_broken.ember` | A copy with one DSP error (alpha 12% too large). Compiles and runs cleanly; `response` and `resonance` must FAIL, while `dc`, `stability`, `blocks`, `precision`, `channels` and `reload` still pass. |
| `onepole_tpt.ember` | The TPT reference mapping: response within 0.0005 dB, cutoff within 0.5 cents. |
| `shaper_cubic.ember` | Harmonic analysis: H1 and H3 within 0.05 dB of the closed form. |
| `dc_offset.ember` | `dc` must FAIL at -80 dBFS (it measures -60 dBFS). |
| `delay8.ember` | Phase equals -2 pi f 8 / fs; `latency` agrees with `get_latency()`. |
| Mutants of `rbj_lp_f64` | `m_nosmooth` (zipper, glide, and stability: the unsmoothed jumps blow up the DF2T state), `m_fixedsmooth` (glide at 96 kHz only), `m_blocksmooth` (blocks, zipper), `m_ratecache` (rate_change), `m_savepartial` (reload), `m_sharedstate` (channels), `m_pathsplit` (precision), `m_dc` (dc). |
| Mutants of the filters (copies of `examples/filters/*_vst.ember` with one edit) | `m_nosat_cascade` (no saturators: `selfosc`, `compress` fail), `m_lateclip_howl` (Late limiter offset 0.01: `contrast` fails), `m_noos_howl` (Quality 1 runs the 1x path: `response`, `alias`, `latency` fail), `m_norfloor_prism` (damping falls to 0 above Resonance 0.9: `nonosc` fails), `m_noprewarp_howl` (g = pi fc / fs: `response`, `cutoff`, `selfosc` fail), `m_hotdrive_prism` (the former +24 dB drive into Prism's loop: with the discrete-gradient step it makes no junk; `nlref` and `alias` fail on the level against the reference's +4 dB), `m_bracketfirst_prism` (Prism's Newton loop clamps to the bracket before it tests for convergence: `silence` fails, a noise floor of about 1e-13 for ever), `m_trapezoid_prism` (Prism before the discrete-gradient step, commit 5171658: `decay` fails at Quality 0 above Cutoff 12000 with +5 to +19 dBFS left after 1.5 s of silence, `nlref` fails at +12 dBFS and at Quality 1 Cutoff 15000), `m_longring_prism` (damping 5 x too low: `nonosc` fails at Cutoff 500 and 3000; the former 100 ms window would have passed 3000), `m_noguard_cascade` (the non-finite guards removed: `nonfinite` fails with 33,600 non-finite samples). The listed other checks pass. |
| Mutants of `onepole_tpt` / `delay8` | `m_noprewarp` (response, cutoff), `m_noflush` (denormal: with FTZ off the f32 state sticks in the subnormal range), `m_latency0` (latency). |

The zipper threshold, settled at stage F1 to F4: the plan's -70 dB is not reachable with a few milliseconds of smoothing under this
stimulus (a 4-octave ramp in 128 block steps, carrier at the cutoff, where the response is steepest). Measured on the control:
4 ms gives -50 dB, 5 ms -52 dB, 20 ms -63 dB, 100 ms -75 dB; the unsmoothed and block-rate mutants measure -41 dB. The four
filters (5 ms smoothing of log cutoff) measure -47.2 to -53.4 dB at 48 kHz and -52.8 to -59.0 dB at 96 kHz, so their specs
and the controls use `max_db=-46`, which separates smoothed from unsmoothed. The `max_db` default in the tool stays -70.

An expected failure is only accepted from a real measurement: a setup or run error (unknown parameter, compile problem,
trap, non-finite output) marks the check as an error, and an error is never excused by `expect ... FAIL`.

Not yet shown to fail: `cpu`, the `thd` lower bound `min=` (it gates the filters' Drive 1 windows but no mutant targets it),
`cutoff type=hp` (used by Prism's high-pass spec; no mutant), `monotonic=level` and `odd_over_even`.
`slope` and `thd` (`ref_cubic` and `max=`) are shown to fail by negative controls in `onepole_tpt.flab` and `shaper_cubic.flab`.
Known limits against the plan's rules: `stability` and `denormal` do not inspect the `save_state` blob (a filter whose
state is f64 can sit in the subnormal range while its f32 output is zero), `stability` has no decay test and uses an
absolute `peak_max` (the specs say 48) in place of the plan's relative bound, `zipper` is part (a) only, `reload` has no
foreign-blob case, the selftest has no Welch, sweep or alias-floor test.
Not built: the swept-sine and Welch estimators, noise and oscillator signals, the PNG spectrogram, `lint` (a shell check,
`examples/filters/assemble.sh check`, keeps the shared blocks of the four filters byte-identical), `selfosc kick=none`, and the
Squelch `scenario=acid`. Of the plan's 19 filter mutants, 8 are built (above).

## The four filters (`examples/filters/`)

One self-contained VST script each (the VST path has no imports), our names, each modelling one classic circuit (named
in its header with the sources): `howl_vst.ember` (the MS-20's two filters, Classic and Late characters, low-pass,
6 dB/oct high-pass, and the HP-into-LP series routing), `cascade_vst.ember` (the transistor ladder: LP24, LP12, BP12,
HP24, `Comp`), `prism_vst.ember` (the SEM-style state-variable filter: morph LP/notch/HP and band-pass, no
self-oscillation), `squelch_vst.ember` (the diode ladder, TB-303 configuration, `Comp`, `Thin`). Each has a `.flab`
spec and runs in CTest as `filter_lab_<name>`; `vst_dsp_harness` compile-checks all four.

- **Layout.** The scripts are assembled by `examples/filters/assemble.sh` from `parts/`: a per-filter header, the shared
  helpers (`fl_tanh`, secant gains, the half-band oversampler), the filter's core (`fx_coeffs`, `fx_tick`), the shared
  glue (parameters, smoothing, oversampling, channels), the `@plugin`/`@param` block, and the shared process and state
  functions. Edit the parts and run the script; `filter_scripts_assembled` (CTest) fails if a committed script differs.
- **Prism's step is a discrete-gradient (energy-conserving) trapezoid** (`parts/prism.core.ember`; the glue reads `FX_DRIVE_DB` 4,
  `FX_MAKEUP_DB` 2 from the core). The plain trapezoid, sampled against the flat-topped integrator saturators, latched into a
  full-level oscillation after one click at Quality 0 above Cutoff 12000 and made non-harmonic junk with loud input; the new step cannot
  latch (its energy balance holds at any level), and `decay` and `nlref` gate it. Its Newton loop tests convergence before it clamps to the bracket (`silence` gates the exact zero; mutant `m_bracketfirst_prism`). Quality 0 at Cutoff 12000 to 15000 with a strong or high tone makes junk its circuit does not (printed by `nlref gate=0` rows, in the head's Quality text). Plan sections 4.3 and 10 give the numbers and what is not gated.
- **A non-finite input sample is dropped** (anything not below 1e18 in magnitude, including NaN and infinity), and a channel whose
  output is not finite is restarted (its core state and oversampler rings). The state blob layout is unchanged. `nonfinite` checks it.
- **Parameters** (ids fixed across the four): 0 `Cutoff`, 1 `Resonance` (1.0 is the linear model's oscillation
  threshold), 2 `Drive` (+24 dB in, -12 dB makeup; Prism +4 dB and -2 dB, see below), 3 `Mode`, 4 the per-filter parameter (`Character`, `Comp`, `Morph`),
  5 `Quality` (0 = 1x, 1 = 2x oversampling with a 71-tap half-band, 35 samples of latency, reported by `get_latency`),
  6 `CVDepth` (reserved, no effect: the CV input is not built), 7 `Output`, 8 `Bypass`, and per filter 9 and up
  (`HPCutoff`, `HPPeak` for Howl; `Thin` for Squelch).
- **Method.** Trapezoidal (TPT) integrators prewarped at the cutoff, the zero-delay feedback loop solved exactly per
  sample, each nonlinearity linearised by its secant gain (first from the previous sample's operating point, then re-solved once with the gain taken from the first solution: a fixed corrector; stored as gain minus
  1, so zeroed memory means linear). Parameters are smoothed per sample (5 ms one-pole; log-domain for the cutoff).
  Per-channel state, all in the `save_state` blob (magic, version, filter id, exact length).
- **Reading a result.** The linear checks compare against the closed-form models with the saturators out of the way
  (specs run them at -60 to -80 dBFS; at the resonance peak the saturators move the response with level, by design).

## Writing a new script for the lab

A filter is an ordinary VST script: `@plugin`, `@param(id, "Title", min, max, default, "units")`, a `@realtime`
`process_f32(ctx, frames)` (and `process_f64`), optional `save_state`, `load_state`, `get_latency`. The lab needs
nothing else. Read `ctx.sample_rate` every block, derive smoothing coefficients from it, keep per-channel state, and
flush tiny state values: the console's native audio thread does not set FTZ. See `tests/filter_lab/controls/rbj_lp_f64.ember`
for a complete small example.
