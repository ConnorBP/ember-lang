# filter_lab: a lab for Ember VST filter scripts

`filter_lab` compiles an Ember `@realtime` VST script with the call the VST3 wrapper itself uses
(`EmberVst3::ProcessPlan::compileSingleScript`: same JIT, same `@realtime` rules, same `audio_*` and math natives),
feeds it test signals entered as spectra, and checks the result against reference models. A script that passes the
lab runs unchanged in the VST wrapper and hot-reloads there. The design and the plan for the classic-circuit filters
that will be built on it are in `docs/planning/plan_FILTER_LAB.md`.

Status (2026-12-21): stage L1 is built. The lab, its self-test and its controls and mutants are in. The four filters
(Howl, Cascade, Prism, Squelch) are not built yet, so the filter-specific models and the checks that need them
(`selfosc`, `nonosc`, `compress`, `contrast`, `alias`) are not in this build; a spec that names one gets a clear
error (exit 2).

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
filter_lab selftest
```

Exit codes: 0 every check came out as expected (a check marked `expect ... FAIL` must fail); 1 a check failed or an
expected failure passed; 2 a usage or spec error; 3 a compile error or a trap outside a check.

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
| `model <name>` | Reference model: `thru`, `delay:N`, `rbj_lp`, `rbj_hp`, `rbj_bp`, `onepole_lp`, `onepole_hp`. `rbj_*` read `Cutoff` and `Q` and mirror `filter_vst`'s clamps (20 Hz to 0.45 fs, Q 0.1 to 10); `onepole_*` read `Cutoff` and model a TPT one-pole. A check may override it with `against=<name>`. |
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
| `thd` | THD and H2..H5 of a coherent sine over a grid of `f` and `level` (peak dBFS) | `max=`, `min=` bounds on THD in dB; `ref_cubic=<a>` compares H1 and H3 with the closed form for y = x - a x^3/3 within `tol_db` |
| `dc` | Mean output with zero input, and with a zero-mean multisine | at most `max_dbfs` -80 |
| `stability` | Torture: noise plus a 55 Hz square, every parameter jumped to a random value every 32 samples, odd block size, finite and bounded | all finite, peak at most `peak_max` 16 (the wrapper's clamp) |
| `denormal` | FTZ off: loud noise for 1 s, then silence | no subnormal f32 output sample from 1 s after the input stops (`silence=` seconds) |
| `zipper` | A host-style parameter ramp (one change per 512-frame block, `param=`, +/-2 octaves) under a carrier at the parameter's base value; energy at carrier +/- m fs/512 | at most `max_db` -70 (the controls use -46: see the controls table) |
| `glide` | 63% rise time of the effective parameter after a step (a probe tone's amplitude, inverted through the model) | `tau_ms` within `tol` 10% at every rate |
| `blocks` | Same input and sample-accurate parameter changes at every block size, f32 and f64 paths | bit-identical |
| `precision` | f32 path against f64 path | at most 2^-23 of the peak apart |
| `channels` | Different signals on L and R against two mono runs | bit-identical |
| `reload` | Hot reload: run, compile a fresh plan, `migrateStateFrom`, continue; and `load_state` with a truncated or null blob | bit-identical to an uninterrupted run; no trap and finite output after the bad blob |
| `rate_change` | The host changes the rate mid-stream (48k, 96k, 44.1k); a probe at `probe` x Cutoff (default 1) | within `tol_db` 0.1 of a fresh instance at the new rate, 200 ms after the change |
| `latency` | Impulse delay against `get_latency()` | within 1 sample |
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
| Mutants of `onepole_tpt` / `delay8` | `m_noprewarp` (response, cutoff), `m_noflush` (denormal: with FTZ off the f32 state sticks in the subnormal range), `m_latency0` (latency). |

The zipper threshold (an open finding, to be settled at stage F1): the control's 4 ms smoothing of a 128-step host ramp
measures -50 dB; the unsmoothed and block-rate mutants measure -41 dB; the controls use `max_db=-46`, which is fitted
between those two. Measured on variants of the control: 5 ms gives -52 dB, 20 ms gives -63 dB, 100 ms gives -75 dB. So
the plan's default of -70 dB is not reachable with a smoothing time of a few milliseconds under this stimulus (a 4-octave
ramp in 128 block steps, carrier at the cutoff, where the response is steepest). The default stays at -70 as the plan
has it, but no script tested so far meets it; F1 re-pins it against Howl's real smoothing time.

An expected failure is only accepted from a real measurement: a setup or run error (unknown parameter, compile problem,
trap, non-finite output) marks the check as an error, and an error is never excused by `expect ... FAIL`.

Not yet shown to fail: `cpu`, the `thd` lower bound `min=`, `cutoff type=hp`.
`slope` and `thd` (`ref_cubic` and `max=`) are shown to fail by negative controls in `onepole_tpt.flab` and `shaper_cubic.flab`. Known limits against the plan's rules: `stability` and `denormal` do not inspect the `save_state` blob (a filter whose
state is f64 can sit in the subnormal range while its f32 output is zero; F1 to F4 add a blob scan), `stability` has no decay
test, `zipper` is part (a) only, `reload` has no foreign-blob case, the selftest has no Welch, sweep or alias-floor test.
Not built: `selfosc`, `nonosc`, `compress`, `contrast`, `alias`, the swept-sine and Welch estimators,
noise and oscillator signals, the PNG spectrogram, listening renders and the `lint` and `design-halfband` commands.
They arrive with the filters (stage F1 onward in the plan).

## Writing a new script for the lab

A filter is an ordinary VST script: `@plugin`, `@param(id, "Title", min, max, default, "units")`, a `@realtime`
`process_f32(ctx, frames)` (and `process_f64`), optional `save_state`, `load_state`, `get_latency`. The lab needs
nothing else. Read `ctx.sample_rate` every block, derive smoothing coefficients from it, keep per-channel state, and
flush tiny state values: the console's native audio thread does not set FTZ. See `tests/filter_lab/controls/rbj_lp_f64.ember`
for a complete small example.
