# plan_NATIVE_AUDIO_PARITY: native Ember Pocket audio that sounds like the web engine

**Status:** measured plan, 2026-12-21. Branch `feat/native-audio-parity` (from `origin/master` f6cb92f). Line
references are to that commit.

**User report, verbatim:** "Audio is pretty good, but it still is not as clear as on the webasm version. Especially
on the thunder sounds in our endless runner game. Audio engine still has some work to be done. Did you move the
audio processing onto its own thread yet? we have four cores on this device and should use it."

**Tracking:** ROADMAP section "Ember Pocket on the ANS13: Web-Parity Audio and the Market (user-reported
2026-12-21)" and the TODO item "Native Audio: Web Parity and a Dedicated Render Thread". Both are on branch
`docs/ans13-device-results` and not yet on master. This plan covers that item's points 1 to 4 and 7 (timbre and the
oracle). Points 5 (48 kHz) and 6 (render thread) are out of scope this round, for the measured reasons in section 6.

**Scope of this round:**
- Timbre parity only.
- 44.1 kHz and SDL's own callback thread stay.
- The scheduler's timing and anchoring logic (`AudioScheduler`, PR #64) does not change.

## 0. Summary

**The diagnosis is confirmed.**

**What was measured.** The same record streams were rendered three ways and compared per event class and per
400 ms window:
- `web/console/audio.js`, unmodified, in headless Chromium 135 (`OfflineAudioContext`);
- today's native `AudioScheduler`;
- a measurement prototype of the port.

The streams are a 60 s stretch of normal Last Ember play, an 80 s stretch that runs into the storm (six thunder
claps), and 35 isolated probe notes.

**What is wrong, ranked by audibility:**

1. **Noise, and thunder above all.**
   - The native noise is a 16-bit LFSR stepped at the note frequency, with no filter. At thunder's 70 to 40 Hz it is
     a random square wave: the band below 30 Hz holds the most energy of any band (web: 13 dB below the total), and
     a flat floor about 55 dB down in every 1/3-octave band runs from 1.25 to 20 kHz.
   - The web's thunder is a filtered rumble at 126 to 631 Hz. Native has 2 to 7 dB less energy in exactly the bands
     that a small handheld speaker can play.
   - In game audio this is the largest timbre difference. Holding everything else at the web's behaviour, the noise
     alone produces 2.25 dB (normal play) and 1.36 dB (storm) of mean band distance, with level removed. 40% and 12%
     of windows exceed 3 dB.
2. **The 25% pulse carries DC.**
   - Native pulses are ±1 with a 25% duty, so they sit on −0.5 DC. At the output each pulse note is 11.9 dB louder
     than the web's, and below 30 Hz holds 6 to 9 dB less than its total energy (web: 40 to 79 dB less): a thump on
     every arpeggio note.
   - In the storm, 1,506 of 2,833 records are pulses.
3. **Level.**
   - Overall the native output is 3.3 dB (normal) and 3.8 dB (storm) louder, A-weighted mean, with peaks 2.7 to
     2.9 dB higher.
   - The level constants alone (peak 0.18 per voice and a hard clip, against the web's 0.25 × master 0.42 ×
     compressor) account for +1.2 dB. The naive oscillators add +1.2 to +2.0 dB, and noise and envelope add about
     +0.5 dB.
   - In this game the web's compressor is a fixed +3.47 dB gain stage almost all the time: makeup +3.66 dB, median
     reduction 0.26 dB, and more than 1 dB of reduction on only 1.1% to 3.6% of ticks.
4. **Aliasing of square, saw and pulse.** The naive shapes put 10 to 34 dB of their energy off the harmonics at 110
   to 3,520 Hz. The web's band-limited tables sit at or below the −90 dB metric floor. This is audible on the high
   leads as fizz.
5. **Envelope shape.** The native linear release over the last 30% of a note, against the web's exponential ramp to
   0.0001, adds +0.5 to +0.6 dB and 0.5 dB of level-removed band distance in game audio.

Inaudible in game audio:
- **The 20 ms tail.** Measured effect: zero.
- **Chromium's first-render-quantum quirks and the k-rate grid's alignment.** Both come within about 0.1 dB of the
  web's own session-to-session spread. Per probe, the largest effect is the 25 ms hat:
  - +1.56 dB against the web at 44.1 kHz;
  - −0.05 dB against the web at 48 kHz.

**What to build.** Port `audio.js` `playOne()` into `console/native/pocket_audio.hpp`, inside the existing
scheduler:
- the web's noise (seeded mulberry32 buffer, playback rate, RBJ lowpass);
- Chromium's band-limited wavetables;
- the web envelope;
- master gain 0.42;
- a port of Chromium's DynamicsCompressor.

**Validation.** The prototype in `console/tools/audio_parity/web_port.hpp` matches Chromium sample for sample:
- every probe at −75 to −125 dB residual;
- the normal-play stream at −88 dB;
- the compressor alone at −153 dB.

The configuration this plan recommends (Chromium's quirks not replicated, no tail) stays within about 0.1 dB of the
web's own seed-to-seed spread on game audio: band distance 0.39 / 0.33 dB, against 0.31 / 0.21 dB between two web
sessions.

**Cost.** On the storm, the recommended port runs 33 M aarch64 instructions per second of audio, against 9.7 M
today. On a Cortex-A35 (clock and IPC assumed, section 4) that is about 2.5 to 5% of one core. The worst case of
eight voices always on is 59 M per second, about 4.5 to 9%. Either way the work fits about 10 times over in each
callback period, so no render thread is needed for this work (section 4).

**Test.** A committed A/B test checks the new engine against Chromium-derived reference numbers, using eight probe
checks and three stream checks with numeric thresholds (section 5). Every thresholded check passes for the recommended
port. Each single change back to native behaviour fails at least one check, and today's engine fails all eleven.

**Not confirmed, or not the cause:**
- The ±0.95 hard clip never engages in these streams: the native peak is −6.3 dBFS.
- The pulse's DC is a new finding, not part of the original diagnosis.
- The ALSA `plug` resampler's effect on the device is unmeasured (open question 1).

**Answer to the user's thread question.** The synth already runs off the game thread, in SDL's audio callback thread
(`SDLAudioP2`): about 5% of one A35 core, measured 2026-12-20. Parity does not need another thread. The measured
budget is in section 4, and a dedicated render thread stays a separate item that on-device numbers will decide
(section 6).

## 1. How it was measured

### 1.1 Tools (committed with this plan)

| File | What it does |
|---|---|
| `console/tools/audio_parity/record_stream.cjs` | Runs a cart headless (the `last_ember_bots` harness and solver bot) and records every tick's audio records (`_ec_audio_*`, music split) to JSON. `--start-score` reaches the storm quickly. |
| `console/tools/audio_parity/probe_stream.cjs` | Writes the isolated-probe stream: 19 game sounds taken from the recorded streams, plus square, pulse, triangle and saw at 110, 440, 1760 and 3520 Hz, at vol 15 for 300 ms, each 2 s apart. |
| `console/tools/audio_parity/web_render.cjs`, `web_render.html`, `web_render_page.js` | Headless-Chromium driver. Loads `web/console/audio.js` unmodified behind a facade whose `AudioContext` is an `OfflineAudioContext`. It plays each tick's records at `suspend(T(tick))`, exactly as `app.js` `drainAudio()` does. It seeds `Math.random` with mulberry32, logs starts and steals, and writes a 2-channel float WAV: ch0 is the compressor output, ch1 is the master-gain output (the pre-compressor "tap"). |
| `console/tools/pocket_audio_render.cpp` (+ `audio_parity/web_port.hpp`) | Native renderer. `--engine native` drives today's `AudioScheduler` exactly as `AudioSynth` does: a queue per tick, 512-frame callbacks, and a simulated wall clock. `--engine port` renders the measurement prototype, where each element can be switched back to native behaviour for ablations. Also `--verify-comp`, `--verify-tap` and `--bench`. Built with one g++ command (header comment); deliberately not a CMake target. |
| `console/tools/audio_parity/compare.cjs`, `dsp.cjs` | Metrics: per-probe RMS, peak, A-weighted level, 1/3-octave band distance (A-weighted, 31.5 Hz to 16 kHz, 50 dB floor), 5 ms envelope distance, energy above the web lowpass cutoff, LF (<30 Hz) share, aliasing, tail share and sample residual. Per-window stream metrics, and 16-bit WAV clips. |

**Aliasing metric.** Aliasing is the energy farther than max(5 bins, 1.5% of f0) from every harmonic, over the steady
part of a note. It uses one 4-term Blackman-Harris window over the segment, zero-padded 4x. A Hann window was tried
first and leaks at −42 dB next to a square's strong harmonics: on a synthetic band-limited square, Hann reads
−42.2 dB and Blackman-Harris reads −90.2 dB. So aliasing figures below −90 dB are the metric's floor.

Aliasing is quoted on the pre-compressor tap (ch1). At the output (ch0), the compressor's gain modulation smears
spectra: the web reads −66 to −82 dB there.

### 1.2 Streams (seed 1, solver bot)

| Stream | Ticks | Records | By wave (sq, pulse, tri, saw, noise) | Thunder ticks |
|---|---|---|---|---|
| normal play | 3,600 | 1,034 (134 cart, 900 music) | 51, 38, 406, 206, 333 | 700, 1717, 2856 |
| into the storm (`--start-score 19000`; the storm rises at tick 783) | 4,800 | 2,833 | 62, 1,506, 550, 373, 342 | 700, 783, 1717, 2856, 4021, 4672 |

Thunder is `4,70,40,900,11`, a 900 ms noise note at vol 11 sweeping 70 to 40 Hz, plus `music_duck(900)`.

Common music: the hat `4,9000,9000,25,4`, the kick `tri 140→45 80 ms v12`, the snare `noise 1400→500 90 ms v9`, and
pulse arpeggios of 13 to 70 ms at vol 4 to 9. No record has ms < 13 or vol 0.

### 1.3 The web reference as the user hears it

- These are `app.js` defaults: `evenTicks` and `musicFirst` are off (they need `?even=1` and `?mfirst=1`), and
  volume is 0.7, so the master gain is 0.42.
- Each tick's records start at `currentTime + 12 ms`.
- Stealing: more than 8 listed voices kills the oldest. A voice stays listed until `onended`.

### 1.4 Harness validation

- **Compressor port against Chromium, residual relative to signal:**
  - the calibration staircase: −153.0 dB at 44.1 kHz, −152.4 dB at 48 kHz;
  - real game audio fed through the tap: −154.1 dB (storm), −150.2 dB (normal), −158.7 dB (probes).
- **Port prototype (all web options) against Chromium:**
  - every probe: −75 to −125 dB;
  - normal stream: −88.3 dB;
  - storm stream: −32.6 dB. In 3 of the storm's 1,706 ticks (3993, 4505 and 4761), Chromium resolved the
    `suspend()` one 128-frame quantum earlier than the harness models, so those notes start 2.9 ms early in the web
    render. This is the rounding limitation of 1.5. The window metrics are identical: band distance 0.00, level
    0.00.
- **Determinism:**
  - a repeated web probe render is bit-identical;
  - a repeated storm render differs at −143 dB.
- **Envelope ordering for very short notes** (ms 1 to 8; section 3.4):
  - square notes: −108 to −137 dB;
  - noise notes of 3 to 8 ms: −77 to −87 dB;
  - noise notes of 1 and 2 ms: **not** sample-exact (+2.6 and −28 dB residual), though their envelope distance is
    within 0.7 dB. No game note is shorter than 13 ms.
- **Web against itself with another noise seed** (12345 instead of 0x45424d52), the floor for every threshold:

| Spread between two web sessions | Value |
|---|---|
| Stream level-removed band distance, mean (p90) | 0.31 (0.56) dB normal, 0.21 (0.52) dB storm |
| Stream level difference, mean (sd) | −0.03 (0.08) dB, −0.01 (0.05) dB |
| Noise probes: RMS, worst | 0.84 dB (noise_step) |
| Noise probes: band distance, worst | 3.14 dB (noise_step) |
| Noise probes: energy above the cutoff, worst | 1.79 dB |

  In a real browser `Math.random` is unseeded, so every session has its own noise buffer. A native engine with a
  fixed seed produces one valid web session.

### 1.5 Known harness limitation

The port renderer models each tick's play time as `ceil(T·sr / 128) × 128` frames. Chromium sometimes resolves
`suspend(T)` one quantum earlier:
- 3 of 1,706 storm ticks at 44.1 kHz;
- at 48 kHz, three probes (bass_tri82, bass_tri147 and lead_saw524), which read −24 and −12 dB residual for the port
  there.

This is the harness, not the port. The fix is to take each play time from the web render's `plays` metadata, which
logs `currentTime` at every `play()`. No ranking or threshold in this plan depends on those ticks.

## 2. Findings (ranked by audibility)

### 2.1 Ablation: what each element costs in game audio

Each row is the web-exact port with one element switched to today's native behaviour. It is compared with the
Chromium render over every 400 ms window of the two Last Ember streams (normal / storm).
- "dA" is the A-weighted level difference.
- "shape" is the mean 1/3-octave band distance after the window's level difference is removed (timbre only).
- "> 3 dB" is the share of windows whose band distance exceeds 3 dB.

Compressor-free variants are compared after the web output's 264-frame pre-delay is removed.

| Variant (one element native) | dA mean, dB | shape mean (p90), dB | windows > 3 dB |
|---|---|---|---|
| web seed spread (web vs web, other seed) | −0.03 / −0.01 | 0.31 (0.56) / 0.21 (0.52) | 0 / 0 |
| **recommended port** (sections 3.2 to 3.7: no quirks, no tail) | +0.06 / +0.02 | 0.39 (0.53) / 0.33 (0.47) | 0 / 0 |
| noise: LFSR at f, unfiltered | +0.40 / +0.18 | **2.25 (4.48) / 1.36 (3.41)** | 40% / 12% |
| oscillators: naive (pulse with DC) | **+1.24 / +1.98** | 0.81 (1.30) / 1.41 (1.92) | 3% / 8% |
| oscillators: polyBLEP | −0.04 / −0.04 | 0.18 (0.27) / 0.29 (0.38) | 0 / 0 |
| envelope: native (linear release) | +0.49 / +0.61 | 0.50 (0.72) / 0.53 (0.81) | 0 / 0 |
| levels: native (0.18, no master gain, no compressor) | **+1.19 / +1.18** | 0.06 / 0.04 | 0 / 0 |
| master: web levels, hard clip, no compressor | −3.50 / −3.51 | 0.06 / 0.04 | 0 / 0 |
| no 20 ms tail | 0.00 / 0.00 | 0.00 / 0.00 | 0 / 0 |
| no k-rate noise rate (per-sample ramp) | −0.04 / −0.01 | 0.26 / 0.17 | 0 / 0 |
| **all native (the port set to today's engine)** | +3.24 / +3.88 | 2.57 (4.30) / 2.20 (3.42) | 95% / 99% |
| **today's engine** (`AudioScheduler`) | **+3.28 / +3.80** | **2.57 (4.26) / 2.21 (3.31)** | **95% / 100%** |

The all-native port reproduces today's engine (+3.24 against +3.28 dB, 2.57 against 2.57 dB), so the ablation
accounts for the whole difference.

### 2.2 Thunder (probe `4,70,40,900,11`, output, native shifted by the 264-frame pre-delay)

| | Web | Native |
|---|---|---|
| RMS, A-weighted level | reference | **+10.0 dB RMS but −1.9 dB A-weighted**: the extra energy is sub-bass |
| Energy below 30 Hz, share of total | −13 dB | **−1 dB** |
| Energy above the 420 Hz cutoff, share of total | −6.3 dB | −18.5 dB |
| Bands 32 to 79 Hz | −46 to −49 dB | **−29 to −42 dB** (+4.7 to +20.1 dB) |
| Bands 200 to 631 Hz (the rumble) | −38.0 to −43.9 dB | **−42.9 to −47.7 dB** (1.8 to 7.2 dB lower) |
| Bands 1.26 to 20 kHz | −55 falling to −155 dB | **flat −50 to −55 dB** (+4.6 to +100 dB) |
| Band distance (A-weighted mean) | | 14.1 dB |

On a small speaker that cannot play below about 150 Hz, native thunder loses its body, and what remains is a hiss
and click floor. That is the user's "not as clear, especially thunder".

The other noise sounds behave the same way: 6.8 to 11.2 dB louder RMS, and 9.9 to 15.1 dB band distance. The hat is
the exception. Web hat noise is filtered at 12 kHz with the playback rate clamped at 4, while native steps an LFSR at
9 kHz, so the native hat is duller and lower: its worst band is 200 Hz, at +25 dB.

### 2.3 Oscillators (probes, pre-compressor tap unless noted)

**Aliasing (off-harmonic energy re total, dB; tap):**

| Probe | Web | Port (tables) | polyBLEP | Native |
|---|---|---|---|---|
| sq 110 / 440 / 1760 / 3520 | ≤ −90 (floor) | −90 / −90 / −90 / −99 | −76 / −37 / −30 / −27 | −34 / −21 / −15 / −12 |
| pulse 110 / 440 / 1760 / 3520 | ≤ −90 | −90 / −90 / −90 / −99 | −72 / −36 / −29 / −28 | −31 / −20 / −13 / −11 |
| saw 110 / 440 / 1760 / 3520 | ≤ −90 | −90 / −90 / −90 / −99 | −80 / −35 / −29 / −27 | −31 / −19 / −13 / −10 |
| tri 110 / 440 / 1760 / 3520 | ≤ −90 | −90 / −90 / −90 / −100 | −90 / −66 / −47 / −38 | −89 / −59 / −40 / −31 |
| lead saw 524 / 1319 (game) | ≤ −90 | −90 / −90 | −35 / −30 | −19 / −14 |

**Level at the output (native − web):**

| Wave | RMS | A-weighted | Low end (<30 Hz share, native / web) |
|---|---|---|---|
| pulse | **+11.7 to +12.2 dB** | +10.5 to +11.4 dB | −6 to −9 dB / −40 to −79 dB (the DC) |
| square | +2.9 to +3.4 dB | | |
| saw | +3.0 to +3.5 dB | | |
| triangle | +1.5 to +1.6 dB | | |

The square, saw and triangle differences are the 0.18 peak against the web's 0.25 × 0.42 × makeup, plus the web
tables' normalisation by their Gibbs peak.

**PolyBLEP against the wavetables, measured.** PolyBLEP leaves 27 to 37 dB aliasing at 440 Hz and above, about 55 to
70 dB worse than the web. Its 25% pulse at 110 Hz is 10.6 dB band distance from the web, because the web pulse has
only 32 harmonics and is dull at low pitch while polyBLEP is full-band. Its peaks are 1.4 to 5.4 dB lower (no Gibbs
overshoot). The tables match exactly (band distance 0.0) and cost 7% more CPU on the storm (38.1 against 35.7 M
instructions per second, both with the web-exact options). **Decision: Chromium's wavetables.**

### 2.4 Envelope

- **Per probe, the native envelope:**
  - adds +0.4 to +0.7 dB RMS;
  - changes the share of a note's energy after 70% of its length by up to 5.1 dB, because the linear release holds
    energy longer than the exponential.
- **In game audio:** +0.5 to +0.6 dB and 0.5 dB shape (2.1).
- The per-probe 5 ms envelope distance (8 to 10 dB for every native tonal probe) is dominated by frames 40 to 60 dB
  down and by phase at 110 Hz. It is not used for ranking.

### 2.5 Master stage

Web output against the web master tap, over 400 ms windows (pre-delay removed):

| | Normal | Storm |
|---|---|---|
| net gain, min / p10 / median / max | +3.22 / +3.34 / +3.48 / +3.63 dB | +3.24 / +3.38 / +3.47 / +3.61 dB |
| per-tick reduction, median | −0.26 dB | −0.28 dB |
| per-tick reduction, deepest | −11.7 dB | −11.7 dB |
| ticks with more than 1 dB reduction | 3.6% | 1.1% |

- Calibration (static curve, 1 kHz, steady):
  - +3.66 dB up to −24 dBFS;
  - +3.55 at −20, +2.56 at −12, +0.79 at −6 and −2.33 at 0 dBFS.

So the compressor shapes almost nothing in this game: the master-stage-only ablation has a shape of 0.04 to 0.06 dB.
It is in the spec because:
- its makeup gain sets the level (+3.66 dB);
- the rare loud moments (thunder over full music) get the web's −11.7 dB of reduction instead of a clip.

### 2.6 Things that do not matter (measured)

- **The 20 ms tail at gain 1e-4:**
  - streams: identical metrics with or without it;
  - probes: RMS ±0.00 dB, band ≤ 0.01 dB.
  The 1e-4 gain is absolute: about 80 dB below full scale before the master gain.
- **Voice counting with the tail:** web storm 9 steals, all of voices already in their tail (0 audible); normal 0.
  Under the native scheduler's rule (8 slots, steal at the start sample, oldest music voice first), the counts are
  the same with or without the tail: normal 0, storm 0.
- **Chromium's first-render-quantum quirks** (section 3.7), measured as the recommended port against the web:
  - streams: dA +0.06 / +0.02 dB, shape 0.39 / 0.33 dB, against a seed spread of 0.31 / 0.21 dB;
  - probes, against the web at 44.1 kHz: tonal |dRMS| ≤ 0.09 dB; hat +1.56 dB, noise_step +1.02 dB;
  - probes, against the web at 48 kHz (the port rendered at 48 kHz): tonal |dRMS| ≤ 0.16 dB; hat −0.05 dB,
    noise_step +0.58 dB.
- **The noise rate's k-rate update:** stream shape 0.17 to 0.26 dB; it matters only per probe (noise band distance
  3.71 dB without it, against 3.14 dB seed spread). It is also the cheaper option.
- **Sample rate:** web at 48 kHz against web at 44.1 kHz (per probe, output):
  - tonal probes: |dRMS| ≤ 0.4 dB;
  - hat: +1.3 dB;
  - band distance 0.2 to 2.1 dB (hat 3.4 dB), against a seed spread up to 3.1 dB.

## 3. Port specification

The engine change is in `console/native/pocket_audio.hpp`: the voice render in `AudioScheduler::mix()` and the
level constants in `queue()`. `AudioScheduler`'s timing, anchoring, lead, catch-up and stealing logic stay as they
are. The voice cap (8) and steal rule (free slot, else the oldest music voice, else the oldest voice, at the start
sample) also stay.

`web_port.hpp` is the executable reference for every formula below. Lift code from it where useful, but keep its
licence notice with any code derived from Chromium (the compressor and the table build).

Everything is computed from the device rate `sr` (44100 today). Nothing below may hard-code 44100, so that 48 kHz
later is a constant change.

### 3.1 Graph and levels

Per voice:
`source (noise buffer → lowpass, or wavetable oscillator) × envelope gain → sum → × master → compressor → out`.

- Record clamps, as `audio.js` `play()`: f0 and f1 to [20, 20000], ms to [1, 2000], vol to [0, 15].
- `peak = max(0.0002, vol/15 × 0.25)`. Native keeps skipping vol-0 records: none occur in the game streams, and a
  0.0002 voice is −62 dB below a vol-15 voice.
- `master = 0.7 × 0.6 = 0.42` (the web's default volume; native has no volume preference). Mute sets the master to 0;
  the compressor state keeps running.
- No hard clip after the compressor. The compressor output stays under about 0.9 for any input the game produces.
  Keep a final clamp to ±1.0 as a safety net only, never ±0.95.

### 3.2 Noise (wave 4)

- **Buffer.** One mono buffer of `sr` samples (1 s), filled once at engine init:
  `buf[i] = float(mulberry32() × 2 − 1)`.
  - mulberry32 is JavaScript's:
    `a += 0x6D2B79F5; t = (a ^ a>>15) × (a | 1); t = (t + ((t ^ t>>7) × (t | 61))) ^ t; return (t ^ t>>14) / 2^32`,
    with uint32 wrap-around (`Math.imul`).
  - Seed `0x45424d52` (= 1161973074).
  - The buffer is shared by all noise voices and looped, like `getNoise()`.
- **Read position.** Each voice starts at index 0 at its start frame. Native starts are whole samples; Chromium at
  48 kHz also starts at offset 0 (3.7). The position advances by `rate` per frame, wraps at `sr`, and is read with
  linear interpolation between `buf[i]` and `buf[i+1 mod sr]`.
- **Rate.** `rate(f) = clamp(f/440, 0.05, 4)`.
  - Constant pitch: `rate(f0)` throughout.
  - Sweep: k-rate. Every 128 frames counted from the voice's first frame, at frame offset `q`, set
    `rate = rate(f0) × (rate(f1)/rate(f0))^(q / d)` for `q < d`, else `rate(f1)`. Here `d = ms/1000 × sr`.
  - That is one `pow` per 128 frames (or a running ratio: multiply by `(rate(f1)/rate(f0))^(128/d)`).
- **Lowpass.** One biquad per voice, `fc = min(6 × f0, 12000)` (from f0 only, fixed for the note), with Chromium's
  coefficients for `BiquadFilterNode` type lowpass and the default Q of 1 (Q is in dB for the lowpass):
  - `w0 = π × fc / (sr/2)`, `resonance = 10^(1/20)`, `alpha = sin(w0) / (2 × resonance)`, `cw = cos(w0)`.
  - `b0 = b2 = (1 − cw)/2 / (1 + alpha)`, `b1 = (1 − cw) / (1 + alpha)`.
  - `a1 = −2cw / (1 + alpha)`, `a2 = (1 − alpha) / (1 + alpha)`.
  - Direct form I, coefficients and state in double, each output rounded to float.
  - If `fc ≥ sr/2` the filter passes through (cannot happen at 44.1 kHz with the 12 kHz cap).
- The LFSR and its state go away.

### 3.3 Oscillators (waves 0 to 3): Chromium's band-limited tables

**Tables, built once at engine init** (never in the audio callback; about 120 M aarch64 instructions, about 0.1 to
0.2 s on the A35; a startup thread is fine):
- Size `N = 4096` for 24 kHz < sr ≤ 88.2 kHz (2048 at or below 24 kHz, 16384 above).
- `R = round(3 × log2 N) = 36` ranges.
- Four shapes. For partial n ≥ 1, the coefficient b_n multiplies `sin(2π n k / N)`:
  - square: `b_n = 4/(nπ)` for odd n, else 0;
  - triangle: `b_n = 8/(nπ)² × (−1)^((n−1)/2)` for odd n, else 0;
  - sawtooth: `b_n = 2/(nπ) × (−1)^(n+1)`;
  - pulse (`audio.js` `getPulse()`): `b_n = float(2/(nπ) × sin(nπ/4))` for n = 1..32, else 0.
- Range r keeps partials `1 .. min(ncomp − 1, floor(2^(−r/3) × N/2))`, where `ncomp = N/2` (33 for the pulse).
- Synthesize each range by inverse FFT (or a direct sine sum at init) and store as float.
- Normalize every range of a shape by `1 / max|range 0|`. Range 0 includes the Gibbs peak, so the square's plateau
  is about 0.92, not 1.
- Memory: 4 × 36 × 4096 floats = 2.36 MB.

**Per sample:**
- `pitch = clamp(1 + 3 × log2(f / (sr/2 / (N/2))), 0, R − 1)`, `r1 = floor(pitch)`, `r2 = min(r1 + 1, R − 1)`,
  `tf = pitch − r1`.
- `x = (1 − tf) × lerp(table[r1], vri) + tf × lerp(table[r2], vri)`.
  - `lerp` is linear interpolation at the index `vri` mod N.
  - The fraction is computed as `float(vri) − floor(vri)`, Chromium's float cast.
  - Chromium uses 3- and 5-point Lagrange interpolation for increments below 0.3 and 0.16, which is below about
    3.2 Hz at 44.1 kHz and never reached.
- Then `vri += f × N / sr` (wrapped).
- For a sweep (`f1 ≠ f0`), `f` follows `f0 × (f1/f0)^(t/d)` per sample, as a running product `f *= (f1/f0)^(1/d)`,
  with `pitch += 3 × log2(fmul)`. No per-sample `pow` or `log2`. After d, f = f1.
- Phase starts at 0 on the voice's first frame. Frequency is capped at `sr/2`.

### 3.4 Envelope (`audio.js` lines 110 to 114)

With `d = max(1, ms)/1000 × sr`, `a = 0.003 × sr` and `h = 0.7 × d`, all frames from the start time:

- **ms ≥ 5** (h ≥ a, every game note):
  - 0 at t = 0, rising linearly to `peak` at `a`;
  - hold `peak` to `h`;
  - exponential from `peak` at `h` to `1e-4` at `d`: `peak × (1e-4/peak)^((t − h)/(d − h))`, as a running product
    with ratio `(1e-4/peak)^(1/(d − h))`;
  - the voice ends at d (3.5).
- **h < a ≤ d** (ms 3 and 4; at ms 3, d equals a): the WebAudio timeline orders the events
  `set(0)@0, set(peak)@h, linear→peak@a, exp→1e-4@d`. The gain is 0 until h, `peak` from h to a, then exponential
  from `peak` at a to 1e-4 at d.
- **d < a** (ms 1 and 2): the gain is 0 until h, then exponential from `peak` at h to 1e-4 at d, then a **linear
  ramp from 1e-4 back up to `peak` at a**, which holds until the web's stop at `d + 20 ms`. The web therefore plays a
  1 to 2 ms note as a roughly 21 ms note at full level. This is the reference behaviour; match it, including the
  stop at `d + 20 ms` for this case only.

The prototype implements all three cases (`web_port.hpp` `envelope()`), measured at −108 to −137 dB against Chromium
for ms 1 to 8.

### 3.5 Tail and voice counting

- **No 20 ms tail.** The web holds 1e-4 for 20 ms after d (`stop(t + dur + 0.02)`). That is about −80 dBFS before
  the master gain, and measured inaudible (2.6).
- The voice frees its slot at d, as today (`elapsed >= duration`). The one exception is the ms ≤ 2 case of 3.4,
  whose duration becomes `d + 20 ms`, because it is audible there.
- Voice counting stays the native scheduler's (8 slots, steal at the start sample, oldest music voice first). The
  web's default rule counts listed voices at `play()` time and kills the oldest of any kind. It steals more, but in
  these streams only tail voices (9 in the storm, 0 audible). The native rule steals none in either stream.
- **A steal or `clear_voices()` cuts the voice at once.** The web's `stop()` is also a hard cut, so do not add a
  fade. This is an unchanged scheduler behaviour.

### 3.6 Master gain and compressor (Chromium `DynamicsCompressor`, WebAudio defaults)

Port `platform/audio/dynamics_compressor.cc` exactly; `web_port.hpp` `Compressor` is the reference, at −153 dB
against Chromium.

**Parameters:** threshold −24 dB, knee 30 dB, ratio 12, attack 0.003 s, release 0.25 s, pre-delay
`unsigned(0.006 × sr)` = 264 frames (288 at 48 kHz), mono.

**Static curve:**
- `linear_threshold = 10^(−24/20)`.
- Knee: `y = lt + (1 − e^(−k(x − lt)))/k` above `lt`.
- k is found by the 15-step `KAtSlope` bisection: `k = sqrt(min_k × max_k)`, from (0.1, 10000, k = 5), at
  `x = 10^((threshold + knee)/20)` and `1.001x`.
- Above the knee, slope `1/ratio` in dB.
- `makeup = (1 / Saturate(1, k))^0.6`, which is 1.524144 (+3.661 dB).

**Detector, per frame:**
- `attenuation = Saturate(|x|, k)/|x|` (1 for |x| ≤ 1e-4).
- `rate = (10^(max(2, −dB(attenuation))/20 / (0.0025 sr)) − 1)` when attenuation exceeds the detector average, else 1.
- `detector_average += (attenuation − detector_average) × rate`, clamped to ≤ 1.

**Per 32-frame division (aligned to frame 0 of the stream):**
- `desired = asin(detector_average)/(π/2)`.
- Release (desired > gain): the adaptive release polynomial over `x = 0.25(clamp(dB(gain/desired), −12, 0) + 12)`.
  - Zones 0.09, 0.16, 0.42 and 0.98 times the release frames; the coefficients are in `web_port.hpp`.
  - `envelope_rate = 10^(5/frames/20)`.
- Attack: `envelope_rate = 1 − (0.25/max(0.5, max_attack_diff_db))^(1/attack_frames)`.

**Per frame:**
- `gain` moves toward `desired` by `envelope_rate`, multiplicatively capped at 1 while releasing.
- `out = delayed_input × makeup × sin(π/2 × gain)`, where `delayed_input` is the input from the pre-delay line.

**Initial state:** detector average 0, gain 1, delay line zeros, write index = pre-delay.

**Allowed optimisation, if the A/B test (section 5) still passes:** for |x| < `linear_threshold` the attenuation is
exactly 1, so the detector step is a constant and needs no transcendental. When the gain is exactly 1, the warp is
exactly 1. The compressor is the largest single cost: 14.0 M of the 33.1 M instructions per second on the storm
(section 4).

**Test hook:** `set_master_stage(bool)`, default on. Off means master gain only, with no compressor and no
pre-delay. The timing tests use it (5.4).

### 3.7 Chromium quirks: not replicated (decision)

Chromium 135 renders a note's first, partial 128-frame quantum differently from the rest. `web_port.hpp` models
this under `quirks`, because it is needed for the sample-exact harness match:
- An a-rate oscillator's first `min(qoff, 128 − qoff)` frames run at the default 440 Hz. `qoff` is the start frame's
  offset inside its quantum.
- A noise source reads playbackRate 1.0 until the first quantum boundary after the start, and its rate ramp starts
  at that boundary.
- A noise source's read index starts at `(ceil(ts) − ts) × rate`, a sub-sample offset.

**These are systematic, not random.** `currentTime` advances in whole quanta, and `audio.js` starts every note
12 ms later, so every note has the same `qoff` and offset:

| Web rate | Lead in frames | `qoff` | Sub-sample offset |
|---|---|---|---|
| 44.1 kHz | 529.2 | 18 | 0.8 |
| 48 kHz | 576 | 64 | 0 |

Checked over 5,000 ticks.

So the web sounds slightly different on a 44.1 kHz machine and on a 48 kHz one. The clearest case is the hat:
- The noise rate is clamped at exactly 4, so the 0.8 offset makes every read a fixed 0.2/0.8 mix of two samples.
- That is a −1.67 dB variance loss.
- So the web's hat is 1.3 dB quieter at 44.1 kHz than at 48 kHz (2.6).

Native notes start on whole samples at a voice-relative grid, which is the clean case.

Measured cost of not replicating the quirks (the section 3.2 port, `--no-quirks --no-tail`):

| Compared with | Tonal \|dRMS\| | Hat | noise_step | Streams (dA, shape) |
|---|---|---|---|---|
| web at 44.1 kHz | ≤ 0.09 dB | +1.56 dB | +1.02 dB | +0.06 / +0.02 dB, 0.39 / 0.33 dB |
| web at 48 kHz | ≤ 0.16 dB | −0.05 dB | +0.58 dB | (not rendered) |

**Decision: do not replicate.** The port's deviation is within the web's own difference between the two common
device rates.

If the user listens to the web at 44.1 kHz and wants that hat exactly, the prototype's `--noise-subsample` start
offset brings the hat to −0.05 dB of web44. Making it native means adding a fixed 0.8-sample start offset to noise
voices.

### 3.8 What does not change

- `AudioScheduler`'s target sample computation, lead, anchoring, catch-up, `EMBER_POCKET_EVEN_AUDIO=0` fallback and
  `muted` flag.
- The SDL callback, the 44.1 kHz rate and the buffer size.
- The record format.

## 4. CPU budget

**Method.**
- `pocket_audio_render --bench` (render only, no output), built with
  `aarch64-linux-gnu-g++ -O2 -mcpu=cortex-a35 -static`.
- Run under `qemu-aarch64` 9.2.3 with the `libinsn` plugin, which counts executed instructions.
- Fixed costs are measured with an empty render of the same stream and subtracted: 19 M (native: JSON parsing), 139 M
  (port: parsing plus the wavetable build).
- Host timings are on a Ryzen 7 7700X.
- qemu wall-clock times are not used.

| Workload | Today's engine | Port, recommended (no quirks, no tail) | Recommended, compressor off | Port, web-exact options |
|---|---|---|---|---|
| Last Ember storm stream, 80.1 s of audio | **9.7 M instr/s** (14.6 ns/frame on host) | **33.1 M instr/s** | 19.1 M instr/s | 38.1 M instr/s (55.7 ns/frame on host) |
| 8 voices always on (synthetic: thunder, crash, burst, hat, saw, pulse, square sweep, kick; 900 ms each, restarted every 54 ticks), 60.6 s | 39.6 M instr/s | **59.1 M instr/s** | | 60.1 M instr/s |
| polyBLEP instead of tables, storm | | | | 35.7 M instr/s |
| Startup (wavetables, once) | 0 | about 120 M instructions | | |

**Cortex-A35 estimate.**
- **Assumptions, not measurements:** the RK3326's A35 cores run at about 1.3 GHz, at 0.5 to 1.0 instructions per
  cycle for this in-order core on floating-point code with transcendental calls.

| Workload | Port | Today's engine |
|---|---|---|
| storm average | 2.5 to 5.1% of one core | 0.7 to 1.5% |
| 8-voice worst case | 4.5 to 9.1% of one core | 3.0 to 6.1% |

- Per callback period (about 21.3 ms on the device, about 940 frames at 44.1 kHz), the worst case is about 1.26 M
  instructions, which is 1.0 to 1.9 ms. That is at least 10 times inside the deadline.

**Whole SDL audio thread.**
- Today it is about 5% of one A35 core (measured on the device 2026-12-20). That includes ALSA `plug` resampling and
  `dmix`, not only the synth.
- Replacing today's synth share with the port's projects to about 6 to 9% on average.
- The upper bound, if the whole 5% were synth and scaled by the 3.4x instruction ratio, is about 17%.

**Caveat: cache misses.** Instruction counts do not show them.
- Each table voice reads two adjacent tables (32 KB).
- At high pitch each sample touches a new cache line in each table, against a 32 KB L1D and a shared 256 KB L2.
- A rough bound is two L2 hits of about 15 cycles per voice-sample: at 8 voices about 10.6 M cycles/s, roughly 0.8%
  of a core.
- This must be measured on the device: the thread's CPU and any underruns, as the TODO item already requires.

## 5. A/B test (committed)

### 5.1 Shape

**No new CMake target.** `CMakeLists.txt` is a stamped web-module input, and a new target forces a web rebuild and
restamp. Instead:
- Extend `console/tests/pocket_audio_test.cpp`, which is already built and run in CI (`ci.yml` line 653), with a
  parity section that `#include`s two new headers in `console/tests/` (not a stamped input):
  - `audio_metrics.hpp`: RMS, peak, FFT, 1/3-octave bands with A-weighting, the Blackman-Harris aliasing metric and
    the tail share, ported from `dsp.cjs` and `compare.cjs`;
  - `audio_parity_ref.inc`: generated reference numbers.
- If the implementer prefers a separate target, the cost is a restamp (`tools/build_console_web.sh --no-test` and
  `--fallback --no-test`, commit `console/web_module_inputs.txt`).

**Reference.** `audio_parity_ref.inc` holds numbers, not WAVs, generated by a new `compare.cjs ref` mode from the
Chromium renders:
- the 35-probe stream's records;
- for each probe: RMS, A-level, 30 band levels, LF share, tail share, energy above the cutoff (noise), aliasing on
  the tap (constant-pitch tonal);
- the normal-play Last Ember stream's records (1,034 records, 24 KB as JSON);
- for each of its 151 windows: A-level and 30 band levels (about 40 KB as text).

The generating commands go in the file header. Regenerate the reference only when `audio.js` changes.

**The test renders through the real `AudioScheduler`,** fed one queue per tick and rendered in 512-frame callbacks
(as `pocket_audio_render --engine native` does).

**Alignment.** Each probe is measured in its own window, opened at that engine's own start sample:
- native: the scheduler's target sample, `anchor + 735 × (tick − anchor tick)`;
- web: `ceil(ceil128(T·sr) + 0.012 sr)`, stored in the reference.

The two grids drift apart by up to ±127 frames (735 per tick against 128-frame quanta). Windows shared between the
engines would cost a 13 ms note a few tenths of a dB, which is P1's whole margin.

The stream's 400 ms windows are shared, anchored at the first audible start. That drift is under 1% of a window.

The web reference is taken after its 264-frame compressor pre-delay; the native output with the master stage on has
the same pre-delay.

### 5.2 Checks and thresholds

The thresholds sit above the web's own seed spread and the recommended port's deviation (the section 3.2 port,
`--no-quirks --no-tail`, against the 44.1 kHz Chromium render), and below every single-element regression. The
"Fails it" figures are each element switched to native in the web-exact port. The aliasing check runs with `set_master_stage(false)`; all other checks use the full
output.

| # | Check | Threshold | Recommended port | Web seed spread | Fails it |
|---|---|---|---|---|---|
| P1 | tonal probes: \|RMS − web\| | ≤ 0.3 dB | 0.09 | 0.00 | naive osc 10.55, polyBLEP 0.47, native envelope 0.54, native levels 1.16, clip 3.66, today 12.17 |
| P2 | noise probes: \|RMS − web\| | ≤ 2.0 dB | 1.56 (hat; 3.7) | 0.84 | LFSR 9.69, clip 3.66, today 11.19 |
| P3 | tonal probes: band distance (A-weighted mean) | ≤ 1.0 dB | 0.65 | 0.00 | naive 20.8, polyBLEP 10.7, native envelope 4.85, native levels 1.14, clip 3.66, today 22.4 |
| P4 | noise probes: band distance | ≤ 3.5 dB | 2.77 | 3.14 | LFSR 14.3, no k-rate 3.71, clip 3.66, today 15.1 |
| P5 | all probes: LF (<30 Hz) share − max(web, −60 dB) | ≤ +10 dB | +6.8 | +1.8 | naive 54, polyBLEP 34.6, LFSR 18.1, no k-rate 17.4, today 54 |
| P6 | all probes: \|tail share − web\| (energy after 0.7 d) | ≤ 1.5 dB | 0.67 | 0.69 | native envelope 5.07, LFSR 1.88, today 5.07 |
| P7 | noise probes: \|share above the cutoff − web\| | ≤ 3.0 dB | 2.23 (noise_step) | 1.79 | LFSR 12.1, today 12.1 |
| P8 | constant-pitch tonal probes: aliasing, master stage off | ≤ −70 dB | −89.7 | (web ≤ −90) | polyBLEP −26.5, naive −10.3, today −10.3 |
| S1 | normal stream: mean A-level difference | within ±0.3 dB | +0.06 | −0.03 | native envelope +0.49, naive osc +1.24, native levels +1.19, clip −3.50, LFSR +0.40, today +3.28 |
| S2 | normal stream: mean level-removed band distance | ≤ 0.6 dB | 0.39 | 0.31 | LFSR 2.25, naive 0.81, today 2.57 |
| S3 | normal stream: share of windows with band distance > 3 dB | ≤ 2% | 0% | 0% | LFSR 40%, today 95% |

Every single-element regression fails at least one check. The two exceptions pass on purpose: no tail and no quirks
(they are the recommended configuration). Today's engine fails P1 to P8 and S1 to S3.

### 5.3 Harness re-check (manual, before merging the engine change)

1. Re-render the two streams and the probes with the new engine: `pocket_audio_render --engine native`.
2. Run `compare.cjs probes` and `compare.cjs stream` against the committed Chromium renders' statistics.
3. Make the listening clips (5.5).

### 5.4 Keeping `pocket_audio_test`'s timing tests green

These tests find onsets as the first nonzero sample after more than 200 zeros, and expect `onsets[0] − 1 == now0 +
lead`, exact 735 × N spacing, and stealing at the start sample.

With the port:
- The compressor's 264-frame pre-delay shifts every onset, and its gain smoothing changes amplitudes. **The timing
  tests call `set_master_stage(false)`.**
- With no tail, the output between notes is exactly 0 again. The web envelope is 0 at the start frame and nonzero
  from the next frame for every shape:
  - tables start at phase 0;
  - noise starts at `buf[0]` through a biquad.
  So the `−1` convention holds.
- If the implementer finds a waveform whose second frame rounds to 0 (a triangle at phase 0 has value 0, and its
  next value at 20 Hz is about 1e-5 × peak), switch the onset rule to a threshold of 5e-4. A vol-15 square passes
  that by its second frame: 0.105/132.3 = 7.9e-4 at the master tap.

### 5.5 Listening clips (not committed)

Thunder and normal play, web against native against port, written by `compare.cjs clip` (written under a scratch directory, not committed).
After the engine change, the same clips come from the new engine for the user's A/B, then the user listens on the
ANS13 (the TODO item's done-criterion).

## 6. Out of scope this round (with the measured reason)

- **48 kHz device rate (TODO point 5): excluded this round, done afterwards in section 10.**
  - Timbre is the same at either rate: web at 48 kHz against web at 44.1 kHz is within the web's own seed spread
    (2.6).
  - The rate changes the scheduler's 735 samples per tick, its lead and its anchoring, which is PR #64's code and
    excluded this round.
  - The ALSA `plug` resampler's own effect (44.1 to 48 kHz on the ANS13) is **not measured**: open question 1.
  - The port is written rate-agnostic (3.0), so the later change is a constant plus the tables' rate.
- **A dedicated render thread (TODO point 6; the user's question).**
  - SDL already runs the synth on its own audio thread, off the game thread.
  - The port's estimated cost is about 2.5 to 5% of one A35 core on average and 4.5 to 9% in an 8-voice worst
    case. That is 1 to 2 ms of work per about 21 ms callback period (section 4).
  - A render thread plus ring buffer would add latency and a second clock for the scheduler to follow, for no
    timbre gain.
  - Do it only if the on-device check shows underruns or more than about 25% of a core.
- **Chromium's quirks** (3.7): not replicated, by decision.
- **A volume preference natively:** the master stays at the web default 0.42. Mute is unchanged.
- **The Market and the missing games** (the same user message): unrelated to audio; tracked as their own item on
  `docs/ans13-device-results`.

## 7. Implementation stages (for the implementer)

Each stage ends with `pocket_audio_test` green and `tools/console_inputs_hash.sh . wasm|wasm2js` unchanged:
`console/native/` and `console/tests/` are not stamped inputs.

1. **Noise** (3.2): the buffer, rate and biquad; remove the LFSR. Check: P2, P4, P5, P7 pass for noise probes.
2. **Wavetables** (3.3): build at init; the per-sample pick and interpolation; the running sweep. Check: P1, P3,
   P5, P8.
3. **Envelope** (3.4) and duration rule (3.5). Check: P6.
4. **Master stage** (3.6): master 0.42, the compressor, `set_master_stage`; remove the ±0.95 clip. Check: S1 to
   S3, and the timing tests with the master stage off.
5. **The committed test** (5.1, 5.2): `audio_metrics.hpp`, `audio_parity_ref.inc` (the `compare.cjs ref` mode) and
   the parity section in `pocket_audio_test.cpp`.
6. **Device:**
   - `tools/package_ans13.sh`;
   - the thread's CPU (`top -H`, `SDLAudioP2`) and underruns over a storm run;
   - the user listens to thunder and normal play.

## 8. Open questions

1. **ALSA `plug` resampling** (44.1 to 48 kHz) on the ANS13: how much does it colour or band-limit the output? Find
   out by recording the device's output, or by comparing `dmix` at 48 kHz with a native 48 kHz render. This decides
   whether TODO point 5 is worth its scheduler change. *Answered 2026-12-21 (section 10): the device's `plug` resamples
   by linear interpolation (no rate plugin, no `rate_converter` set), so the change was made and now bypasses it.*
2. **On-device CPU and cache behaviour** of the table oscillators (section 4 caveat), and whether underruns appear
   in the storm.
3. **Which browser, and at which sample rate, does the user hear the web version?** Chromium is the reference here.
   - Firefox's DynamicsCompressor and oscillators differ: no first-quantum quirks, and its own compressor. If it is
     Firefox, the S1 to S3 thresholds still apply, but the "parity" target should be re-measured there.
   - Chromium at 44.1 kHz plays the hat 1.3 dB quieter than at 48 kHz (3.7). This plan matches the 48 kHz case and
     keeps a switch for the other.
4. **The web's 1 to 2 ms note behaviour** (3.4) is probably unintended in `audio.js`: the note holds at full level
   to `d + 20 ms`. No game uses ms < 13 today. Fix it in both engines later, or keep it as the reference?

## Appendix A. Reproducing

All commands run from the repository root. `$O` is a fresh `mktemp -d`; nothing deletes anything.

```sh
# streams
node console/tools/audio_parity/record_stream.cjs --cart last_ember --seed 1 --ticks 3600 --out $O/stream_normal.json
node console/tools/audio_parity/record_stream.cjs --cart last_ember --seed 1 --ticks 4800 --start-score 19000 --out $O/stream_storm.json
node console/tools/audio_parity/probe_stream.cjs --out $O/probes.json

# web reference (Chromium; the job format is in web_render.cjs's header)
node console/tools/audio_parity/web_render.cjs --job $O/job.json --out $O/web

# native and port renders
g++ -O2 -std=c++17 -Iconsole/native -Iconsole/tests -Iconsole/tools/audio_parity \
    console/tools/pocket_audio_render.cpp -o $O/par -lpthread
$O/par --stream $O/stream_storm.json --engine native --out $O/storm_native44.wav
$O/par --stream $O/stream_storm.json --engine port --no-quirks --no-tail --out $O/storm_port44.wav
$O/par --verify-comp $O/web/comp44.wav          # compressor port against Chromium
$O/par --bench $O/stream_storm.json --engine port

# comparisons (native: --shift 264 removes the web compressor's pre-delay)
node console/tools/audio_parity/compare.cjs probes --web $O/web/probes_web44.wav --other $O/probes_native44.wav --probes $O/probes.json --shift 264
node console/tools/audio_parity/compare.cjs probes --web $O/web/probes_web44.wav --other $O/probes_native44.wav --probes $O/probes.json --ch 1
node console/tools/audio_parity/compare.cjs stream --web $O/web/storm_web44.wav --other $O/storm_native44.wav --shift 264
node console/tools/audio_parity/compare.cjs clip --in $O/web/storm_web44.wav --from 12.6 --to 16.6 --out $O/thunder_web.wav

# A35 instruction counts
aarch64-linux-gnu-g++ -O2 -mcpu=cortex-a35 -static -std=c++17 -Iconsole/native -Iconsole/tests \
    -Iconsole/tools/audio_parity console/tools/pocket_audio_render.cpp -o $O/par_a64 -lpthread
qemu-aarch64 -plugin <qemu-build>/tests/tcg/plugins/libinsn.so -d plugin $O/par_a64 --bench $O/stream_storm.json --engine port --tail 0
```

Port ablation switches: `--noise lfsr`, `--osc naive|blep`, `--env native`, `--level native`,
`--master clip|none`, `--no-tail`, `--no-quirks` and `--no-krate`.

## 9. Implementation results (branch `feat/native-audio-parity`, stages 1 to 5 done)

**What changed.**
- `console/native/pocket_audio_dsp.hpp` (new): `Mulberry32` and the noise buffer, `WaveTables` (Chromium's band-limited tables),
  `lowpass_coeffs`, `Envelope`, and the `Compressor` (a port of Chromium's, with two exact shortcuts: below the linear
  threshold the detector rate is a constant, and an idle gain skips the sine).
- `pocket_audio.hpp`: `Voice`, `start_voice`, `mix` and the level constants. The scheduler, anchoring, stealing and
  `EMBER_POCKET_EVEN_AUDIO` are untouched. `set_master_stage(bool)` exists as 3.6 specifies. The shared tables are built by
  the `AudioScheduler` constructor (once per process, never on the audio thread).
- Decisions as planned: wavetables (not polyBLEP), no 20 ms tail (except the 1 to 2 ms case), no Chromium quirks, master 0.42 and
  the compressor, 44.1 kHz, no render thread.

**Tests** (all inside `pocket_audio_test`, so no CMake change and no web-module restamp; CI's linux-console job already builds
and runs it as the `pocket_audio` ctest):
- `console/tests/audio_metrics.hpp`: the metrics of `dsp.cjs` and `compare.cjs`, in C++.
- `console/tests/audio_parity_ref.inc`: generated by `compare.cjs ref` from the Chromium renders (35 probes, 60 s of Last Ember).
- `console/tests/audio_parity_test.hpp`: P1 to P8 and S1 to S3 with the thresholds of 5.2.
- `console/tests/audio_dsp_test.hpp`: the biquad against the WebAudio response, the noise buffer and voice spectra,
  band-limiting, the envelope, the compressor.

**A/B result, old synth against new, same test** (worst probe in brackets; limits from 5.2):

| Check | Limit | Old synth | New synth |
|---|---|---|---|
| P1 tonal RMS | 0.3 dB | 12.17 (pulse3520) | 0.08 |
| P2 noise RMS | 2.0 dB | 11.19 (noise_step) | 1.56 (hat) |
| P3 tonal band distance | 1.0 dB | 22.27 | 0.67 |
| P4 noise band distance | 3.5 dB | 14.09 (thunder) | 2.77 |
| P5 sub-30 Hz excess | +10 dB | +53.98 | +6.78 |
| P6 tail share | 1.5 dB | 7.16 | 0.69 |
| P7 above-cutoff share | 3.0 dB | 12.11 (thunder) | 2.23 |
| P8 aliasing (master stage off) | -70 dB | -10.30 | -89.67 |
| S1 stream level | +-0.3 dB | +3.25 | +0.07 |
| S2 stream shape | 0.6 dB | 2.55 | 0.40 |
| S3 windows over 3 dB | 2 % | 96.7 % | 0 % |

The old synth fails all eleven checks; the new one passes all of them. The storm stream (80 s, six claps, not in the committed
test) is at dA +0.05 dB, shape 0.36 dB, 0 % of windows over 1 dB, peak -9.69 dBFS against the web's -9.45.

**CPU** (aarch64 instruction counts of a static stock-toolchain build, `-O2 -mcpu=cortex-a35`, under `qemu-aarch64 -cpu cortex-a35`
with `libinsn`, fixed costs subtracted):

| Workload | Old synth | New synth |
|---|---|---|
| Last Ember storm, 82.1 s of audio | 9.56 M instr/s | 24.4 M instr/s |
| 8 voices always on, 62.6 s | 38.3 M instr/s | 46.4 M instr/s |
| Startup (tables, once) | 0 | about 130 M instructions |
| Host (Ryzen 7 7700X), storm | 0.67 ms per audio second | 1.8 ms per audio second |
| Host, 8 voices | 3.4 ms per audio second | 3.5 ms per audio second |

At 1.3 GHz and 0.5 to 1.0 IPC (assumed, not measured) the new synth is 1.9 to 3.8 % of one A35 core on the storm and 3.6 to 7.1 %
in the 8-voice worst case, which is 0.8 to 1.5 ms per 21.3 ms callback. The compressor shortcuts took the storm from the plan's
33.1 M instr/s to 24.4. Cache misses are not in these counts. The device binary (`ember_pocket_native`, old-glibc toolchain)
builds, with a maximum GLIBC symbol version of 2.27, and `console/linux/test_qemu_oldglibc.sh` (steps 1 to 5) passes with it.
`pocket_audio_test` itself does not link in the old-glibc CMake build, before or after this change: its target has no
`glibc_compat.c`, so libstdc++'s `__libc_single_threaded` is undefined. It was run under qemu from a static stock-toolchain build instead.

**Deviations from the task text and the plan, deliberate.**
- No 20 ms tail (plan 3.5): the thresholds were calibrated without it and it is measured inaudible; only the 1 to 2 ms notes keep it.
- `muted` keeps the old behaviour (the clock advances, the compressor is not run, and `mix()` is skipped, so voices are left
  untouched and resume on unmute; review correction 2026-12-21), not "master 0 with the compressor running" (3.1): on unmute
  the compressor's delay line holds up to 6 ms of stale audio. The web instead keeps voices running into a 0 master gain.

**Still open.** The listening check on the ANS13, the thread CPU and underruns over a storm run (`top -H`, `SDLAudioP2`), the 48 kHz
and render-thread items (6), and the questions in section 8. The TODO item and ROADMAP section named in the header live on
`docs/ans13-device-results`; they should record this section's decisions and numbers there.

## 10. Device rate (48 kHz): rendering at the audio device's own rate (branch `feat/native-audio-48k`)

**Why.** Measured on the ANS13 (RK3326, EmuELEC, SDL 2.28.5) on 2026-12-21 with the section 9 synth:
- the game opened 44,100 Hz, and ALSA's hardware stream ran at 48,000 Hz, S16_LE, 2 channels, period 1,024, buffer 4,096
  (`/proc/asound/card0/pcm0p/sub0/hw_params` during play);
- the ALSA chain is default -> asym -> plug -> softvol -> dmix (48 kHz) -> hw:0,0. `defaults.pcm.rate_converter` is commented
  out in `/storage/.config/asound.conf`, `alsa.conf` does not set it and `/usr/lib/alsa-lib` has no rate plugins, so `plug`
  resamples 44.1 to 48 kHz by **linear interpolation**: it loses high frequencies and adds images the web path does not have;
- the SDL audio thread used 5.0% of one core over 60 s of Last Ember;
- the user said the new synth is "so much smoother" than the old one; the remaining device gap is this resampling.

**Decisions.**
1. **Which rate to open** (`pocket_sdl.cpp`, `pick_audio_rate`), in this order:
   - `EMBER_POCKET_AUDIO_RATE` (32,000 to 96,000, or `auto`), opened without `SDL_AUDIO_ALLOW_FREQUENCY_CHANGE`. 32,000 is the lowest
     tested rate: below about 30,100 Hz the burst cap (`1500 * rate / 44100`) falls under two 512-sample callbacks and the scheduler is
     not sample-exact, so `kMinRate` was raised from 22,050 (review R2-3);
   - else `SDL_GetDefaultAudioInfo` (SDL 2.24 or later, checked at compile time against the headers and at run time against
     the library), opened with the allow flag;
   - else **48,000**;
   - **on ALSA, then the hardware rate** (review R2-2): SDL cannot see it, but it is known right after `SDL_OpenAudioDevice`, through
     plug -> dmix -> hw, before the device is unpaused. When the driver is `alsa`, the rate did not come from the env var, and the
     game's own hardware stream (decision 2) runs at a rate in range that differs from `have.freq`, the device is closed and opened
     once at that rate (`source=alsa-hw`) before the scheduler is built. So an ALSA handheld whose dmix runs at 44,100 gets a 44,100 synth
     with no setting, instead of a 48,000 guess that `plug` would resample linearly; the 48,000 default stays for when the stream
     cannot be identified (no `/proc/asound`, a dmix another client already holds). Only the env case keeps a warning.

   The synth renders at the rate SDL returns (`have.freq`). If that is outside 32,000 to 96,000 Hz, the device is reopened at
   48,000 without the flag and SDL converts. The WASAPI and CoreAudio behaviour is not verified (no such host here); the
   design does not depend on it.
   - Measured on the build host (SDL 2.26.5, review): on pulseaudio `SDL_GetDefaultAudioInfo` returns the default sink's real
     rate (44,100 here, whatever `pactl list sinks short` shows); on pipewire it returns success with a frequency of 0, which
     falls through to the plain 48,000; ALSA's `default` returns -1 ("not supported"), and on ALSA through `plug` SDL echoes
     whatever rate is requested, with or without the allow flag (even 192,000). So on ALSA nothing in SDL reveals the device
     rate. The ANS13 build links the sysroot's **SDL 2.0.9** headers, where the function does not exist (`objdump -T` shows 0
     references), so it takes the 48,000 default. That equals the ANS13's dmix rate (measured), so `plug` should insert no rate
     converter; this is **expected, not yet confirmed on the device**.
   - Why 48,000: alsa-lib's dmix default, the ANS13's dmix (measured), PulseAudio and PipeWire defaults, and most WASAPI and
     CoreAudio devices. A wrong guess costs one resampling step, today's situation reversed; the env var fixes it per device.
   - Linking rule: on Linux with GCC or Clang, `SDL_GetDefaultAudioInfo` is declared weak, so a build against SDL 2.24 or later
     headers still runs on an older libSDL2 even when bound eagerly (`-z now`, `LD_BIND_NOW=1`): the reference resolves to null
     and the default of 48,000 is used. (A plain reference made the binary need SDL 2.24 at load time under eager binding; the
     PortMaster zip is built on `ubuntu-latest` against the distribution's SDL headers, which are newer than 2.0.9.)
     `release.yml` checks that the aarch64 binary's reference is `WEAK`. Other platforms keep the version check at run time.
2. **A new stdout line** `AUDIO driver=... rate=... requested=... have=... hw=... source=env|sdl-default|default|fallback|alsa-hw buffer=...`,
   printed once after the device opens (not with `--quiet`). `rate=` is the scheduler's own rate (what the synth renders at),
   `have=` what SDL reports (on ALSA this only echoes the request), `hw=` the ALSA hardware stream's rate read from
   `/proc/asound/card*/pcm*p/sub*/hw_params` right after the open, before the device is unpaused (0 = unknown, other drivers), and `buffer=` the
   requested callback size (SDL keeps it without `SDL_AUDIO_ALLOW_SAMPLES_CHANGE`; it is not the device period). `rate=` equal
   to `hw=` means nothing resamples.
   - **The `hw=` rule** (`console/native/alsa_hw.hpp`). The `/proc/asound` files describe every process's streams, so the first open
     one can belong to someone else (seen on the build host: PipeWire's 44,100 on card0 while the game's own stream went to a null
     device). The host snapshots every playback substream (rate from `hw_params`, `owner_pid` from `status`) before the open and
     again after it, and takes, in order: a substream that went from closed to open (preferring one owned by this process), then
     one owned by this process, then, only when nothing identifies the game's own stream (a dmix another client already holds is open
     before and after), the first open stream. The first two are "own" and may trigger the reopen above; the last is "a hardware
     stream", it only prints `hw=` and a warning worded "a hardware stream runs at N Hz (it may be another program's)", and never
     reopens.
   - **The limit:** this is a heuristic over files the kernel does not label by process. A stream that opens at the same moment in
     another process can be mistaken for ours, and where `/proc/asound` is missing or unreadable nothing is found. Named ALSA
     devices that end in a null plugin have no `/proc` entry, so the host cannot test the reopen itself (the picker is unit-tested
     on in-memory snapshots, and a null chain on the host shows the fallback and its wording); the reopen is for the device run. `test_qemu_oldglibc.sh` step 4 asserts `rate=48000` by default and
   `rate=32000` with `EMBER_POCKET_AUDIO_RATE=32000`.
3. **The scheduler at any rate.** The rate is a required constructor argument (no default, so a caller cannot silently get 44,100; 44.1 kHz behaviour is bit-identical):
   - a note k ticks after the anchor starts `ceil(k * rate / 60)` samples later, in exact integer arithmetic: 735 per tick at
     44.1 kHz, 800 at 48 kHz, and 534/533/533 at 32 kHz with no drift (every 60 ticks add exactly `rate`);
   - lead, burst cap and re-anchor window scale with the rate: 529 / 1500 / 4410 at 44.1 kHz, 576 / 1632 / 4800 at 48 kHz,
     384 / 1088 / 3200 at 32 kHz (the invariant `lead + 2 * burst < re-anchor window` holds at every rate);
   - wavetables and noise are built once per rate (`detail::shared_for`) in the constructor, on the main thread, and the
     scheduler caches the pointer. The scheduler is built after the device opens, so the tables exist only when audio is on.
4. **The DSP needed no change** beyond the rate plumbing: `make_noise_buffer`, `WaveTables::build`, `lowpass_coeffs`,
   `Envelope::init` and `Compressor::init` already took the rate. At 48 kHz the web uses the same table size (4096 x 36), a
   288-frame compressor delay and a 48,000-sample noise buffer.
5. **P3 limit 1.0 dB for every tonal probe, plus P3q 1.6 dB for `arp_pulse784` at 48 kHz.** Cause, measured: at 48 kHz Chromium plays each note's first 64 frames at the
   oscillator's default 440 Hz (18 frames at 44.1 kHz; none at 32 or 96 kHz). The 13 ms `arp_pulse784` is 624 frames, so the
   quirk is a visible share of it. The measurement prototype with the quirk copied reads 0.0 against the web, and without it 1.4;
   native reads 1.38 (P3q); the other tonal probes stay within P3's 1.0 (worst 0.57). Chromium's quirks stay unreplicated (3.7).

**The web at 48 kHz** (`audio.js` unmodified in headless Chromium, fresh renders): first-quantum start offset per note 64 frames
(344 of 524 stream plays) or 65 (180), against 18 at 44.1 kHz; the oscillator then runs its first 64 frames at 440 Hz.
`compare.cjs ref` guards that every probe's logged web start sits on the model's start frame (`play + 0.012 sr`, 0.01 frame
tolerance).

**A/B results.** `audio_parity_ref.inc` now holds both rates; the 44.1 kHz data lines are byte-identical to the previous file
(regenerated from fresh renders, probes and stream records equal). Native against Chromium at the same rate:

| Check | Limit | 44.1 kHz | 48 kHz |
|---|---|---|---|
| P1 tonal \|RMS - web\| | 0.3 | 0.08 (kick_tri) | 0.16 (arp_pulse784) |
| P2 noise \|RMS - web\| | 2.0 | 1.56 (hat) | 0.59 (noise_step) |
| P3 tonal band distance | 1.0 | 0.67 | 0.57 (coin_pulse) |
| P3q arp_pulse784 (48 kHz only) | 1.6 | | 1.38 |
| P4 noise band distance | 3.5 | 2.77 | 1.32 |
| P5 sub-30 Hz excess | +10 | 6.78 | 5.35 |
| P6 tail share | 1.5 | 0.69 | 0.38 |
| P7 above-cutoff share | 3.0 | 2.23 | 0.81 |
| P8 aliasing (master stage off) | -70 | -89.67 | -81.87 (saw110: the web reads -82 there too) |
| S1 stream level | +-0.3 | +0.07 | -0.02 |
| S2 stream shape | 0.6 | 0.40 | 0.38 |
| S3 windows over 3 dB | 2 % | 0 % | 0 % |

At 32 and 96 kHz Chromium's quirks vanish and the planner's earlier runs of the port read within 0.0 to 0.56 dB of the web at
every check (the unmodified synth at 32 kHz with the old drifting grid slid 37 ms over 60 s; `tick_offset` removes that). These
two rates are not in the committed reference.

Single-element regressions at 48 kHz (port ablations, planner's measurement, not re-run in this change): `--osc naive`,
`--osc blep`, `--env native`, `--level native`, `--master clip` and `--noise lfsr` each still fail at least one check with P3q at
1.6. `--no-krate` passes at 48 kHz (the k-rate grid counts frames, independent of the rate) and still fails P4 and P5 at 44.1 kHz,
which keeps covering it.

**Checks the A/B cannot make.** A noise filter or a compressor running at the wrong rate passes the 48 kHz A/B (measured: no
check beyond the baseline P3 moves). Direct checks in `audio_dsp_test.hpp`, run at three rates (44.1, 48 and 32 kHz):
- the noise voice (1760 Hz, 2 s, rate clamped at 4, so it wraps the buffer about 8 times) equals a reference built from the
  dsp pieces at that rate **bit for bit** (0 samples differ);
- the first nonzero output sample with the master stage on is at the compressor's pre-delay + 1: **265** at 44.1 kHz, **289** at
  48 kHz (literals, so a formula mutation fails);
- the wavetable geometry (4096 x 36, `lowest` = 0.5 sr / 2048, `rate_scale` = 4096 / sr), the pre-delay (264 / 288), the noise
  buffer length, and every existing DSP check now at three rates;
- **the compressor's time constants** (review R2-4; the pre-delay literal pins only one): step responses at fixed times in seconds
  against the same response at 44.1 kHz, for the attack (3 ms, from 4 ms on, since the 32-frame divisions move the first ms by up
  to 0.9 dB), the saturation release (2.5 ms) and the release (0.25 s). Honest difference: 0.16 dB attack, 0.02 dB the others;
  tolerances 0.3, 0.08 and 0.08 dB. Each of the three constants left at 44,100 fails its own check (table below).

**Timing tests** (`pocket_audio_test`) run at 44,100, 48,000 and 32,000 Hz, with literal anchors for `tick_offset(1)`,
`base_lead`, `max_burst` and `reanchor_ahead`, a spacing check that allows the 32 kHz grid (floor or ceil of `n * rate / 60`, no
drift), a known-anchor exact-grid test (the expected value computed in the test, not with `tick_offset`, which an early version
compared against itself), and a `tick_offset` unit test against `num / 60 + (num % 60 > 0)`. Two setups were tied to 44.1 kHz and
now scale with the rate: the stall test (200 blocks at 44.1 kHz) and the stealing test (its pre-roll).

**Compressor idle skip** (TODO e). On silence the compressor's detector and gain converge to a fixed point that is not gain 1, so
the "gain == 1 skips the sine" shortcut never fires at idle. `Compressor::idle()` is true after at least 1,024 bitwise `+0.0f`
inputs with the five carried state floats bit-identical at two consecutive 32-frame division starts; `skip(n)` then only moves the
counters. The scheduler skips a block with no active voice. It is bit-exact: the probe stream rendered with and without it is
bitwise equal at both rates, and 86.5 % (44.1 kHz) and 86.6 % (48 kHz) of its samples are skipped. In real play only about 2.8 %
(planner, measured), because the music is continuous: this is an idle and menu saving, not an in-game one.

**Other TODO (e) items done:** the tables pointer is cached (the per-sample static-guard check is gone); the tables are built
only when audio is on (`--no-audio`, a failed `SDL_INIT_AUDIO` or a failed open never construct a scheduler); `pocket_audio_render`
`--verify-comp` and `--verify-tap` run the shipped `dsp::Compressor` (comp44 -153.0 dB, comp48 -152.4 dB; the tap residual is below -146 dB and
varies by render), and its native engine now takes `--rate`.

**Mutations, all run in this change** (each against the full `pocket_audio_test`; "fails" lists what failed):

| Mutation | Result |
|---|---|
| `tick_offset` floors instead of ceil | fails: unit test at 32,000, the constants at 32 kHz, exact grid at 32 kHz |
| `tick_offset` = `k * (sr / 60)` | fails: 39 checks (every 32 kHz spacing, the unit test, the constants, the grid) |
| `tick_offset` = `k * 735` | fails: 131 checks (every 48 and 32 kHz spacing, the catch-up runs) |
| `base_lead_(529)` | fails: the constants at 48 and 32 kHz only (test (3)'s `now + lead` is self-consistent, hence the literals) |
| `max_burst_(1500)` | fails: the constants, and "lead leaves room" at 32 kHz |
| `reanchor_ahead_(4410)` | fails: the constants at 48 and 32 kHz |
| wavetables built for 44,100 | fails: P3 37.92, P8, S1 +0.40, S2 2.98, S3 43 %, and every dsp aliasing check |
| `env.init(..., 44100)` | fails: P1 0.51, P3 1.89, P6 14.26, S1 -0.37, timing checks, and the bit-exact noise voice |
| noise biquad at 44,100 | fails: the bit-exact noise voice only (95,999 of 96,000 samples differ); the A/B passes |
| `comp_.init(44100)` | fails: the onset check only (265 at 48 kHz); the A/B passes |
| `make_noise_buffer(44100)` | fails: the bit-exact noise voice only (84,975 samples differ) |
| `attack_frames_` computed with 44,100 | fails: the attack step response only (0.52 dB at 32 kHz, tolerance 0.3) |
| `release_frames` computed with 44,100 | fails: the release and the saturation release step responses (0.16 dB at 48, 0.64 dB at 32 kHz) |
| `sat_release_frames_` computed with 44,100 | fails: the release and the saturation release step responses (0.27 and 0.34 dB at 32 kHz) |
| idle skip with a zero run of 1, not 1,024 | fails: bit-exactness at both rates |
| `skip()` does not advance `frame_` | fails: bit-exactness at 44.1 kHz only (the division phase happens to survive at 48 kHz) |
| the idle skip never engages | fails: "more than 50 % skipped" at both rates |
| `voice_sample` clamps the pitch at `0.5 * 44100` | **not detected**: the clamp is `min(f, 0.5 sr)` and no tonal note above 22,050 Hz exists at the tested rates, so it is equivalent at 44.1 and 48 kHz and would only matter below 44.1 kHz (an untested rate in the oscillators) |

**CPU on the host** (`pocket_audio_render --bench`, 60 s of Last Ember): 39.2 ns per frame at 44.1 kHz and 39.2 at 48 kHz, i.e.
0.173 % and 0.188 % of one core. The idle skip does not change these (the music plays continuously). On the device the planner's
estimate is 5.0 % of one core growing by 48 / 44.1 to about 5.4 %. That is far below the plan's 25 % threshold for a render thread,
so **item 6 (the render thread) and open item (d) stay open and unneeded**; the +4 dB excess in the 11 to 22 Hz octave is unrelated
to the rate and stays open.

**Old-glibc / ANS13 build.** The aarch64 old-glibc `ember_pocket_native` builds with a maximum GLIBC symbol version of 2.27 and
0 references to `SDL_GetDefaultAudioInfo` (the SDL 2.0.9 headers compile that path out). Configure line: `cmake -S . -B <dir> -G Ninja
-DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=console/linux/toolchain-aarch64-rk3326-oldglibc.cmake
-DEMBER_AARCH64_SYSROOT=~/sysroots/debian-buster-arm64 -DEMBER_BUILD_LINUX_CONSOLE=ON -DEMBER_GLIBC_COMPAT=ON
-DSDL2_DIR=console/linux/sdl2-sysroot -DEMBER_BUILD_VST3=OFF`, then `bash console/linux/test_qemu_oldglibc.sh --build-dir <dir>
--host-bin <host>/ember_pocket_native` ends `test_qemu_oldglibc: PASS (steps 1-5; step 6 skipped)`, including the AUDIO-line check. `pocket_audio_test` does not link in that CMake build (plan section 9: no
`glibc_compat.c` in its target) and is not run under it. The web-module stamp is unchanged
(`tools/console_inputs_hash.sh . wasm` 8c07874a..., `wasm2js` be0c9d5f...): no stamped input changed.

**Open items after review round 2** (also in `TODO.md` and the ROADMAP status):
- the `hw=` rule above and its limit; the reopen at the hardware rate has run only through unit tests of the picker, not against a
  real dmix at 44,100 (device run);
- `release.yml`'s check that the aarch64 binary's `SDL_GetDefaultAudioInfo` reference is `WEAK` has not yet run in CI;
- no workflow runs `console/linux/test_qemu_oldglibc.sh` (the AUDIO-line and old-glibc checks are manual);
- the 88,200 Hz hat reads +2.7 dB against Chromium (outside the committed reference rates, 44.1 and 48 kHz);
- the `0.5 * 44100` clamp mutant above stays undetected.

**Device checklist (the maintainer runs it; agents do not connect to the ANS13).**
1. Build with `tools/package_ans13.sh` from the old-glibc build.
2. Start the game from a terminal. Expect `AUDIO driver=alsa rate=48000 requested=48000 have=48000 hw=48000 source=default buffer=512` (`hw=` is the ALSA hardware stream's
   own rate; a `hw=` other than `rate=` also prints a warning; with a dmix at another rate, say 44,100, the line reads `rate=44100 ... hw=44100 source=alsa-hw` and the device was reopened once).
3. Check `top -H` over 60 s of Last Ember, storm included: `SDLAudioP2` at about 5 to 6 % of one core, and no underruns (no `XRUN`
   or dropout logs).
4. Listen A/B: `EMBER_POCKET_AUDIO_RATE=44100` (the old path through the linear `plug`) against the default 48 kHz; thunder and
   the hat first.
5. Optional: `/proc/asound/card0/pcm0p/sub0/hw_params` reads 48000 in both cases (dmix). With `EMBER_POCKET_AUDIO_RATE=44100` the `AUDIO` line
   shows `rate=44100 hw=48000` and the warning (the linear `plug` path); with the default it shows `rate=48000 hw=48000`.

## 11. Is it still true? Measured again on 2027-01-02 (`fix/open-twenty`)

**When a note starts.** A model of the main loop (accumulator, at most four ticks a turn) against a device that asks for its blocks as the ANS13's dmix does; the distance between two notes against one tick, in ms:

| loop | notes at the next callback (December) | anchored, before | now |
|---|---|---|---|
| 60 pictures a second | 10.8 (at most 33) | 0 | 0 |
| 45 to 60, 30, 20 pictures a second | 10.5 to 23.7 | 0, one step in 15 s | the same |
| 20 pictures, a device block of 256 (a PC) | | 583 of 875 notes late | 3 late, all in the first half second |
| a turn of 50 ms in every four, block of 256 | | 292 of 875 late | 2 late |
| a turn of 66 ms every 1.5 s, dmix | 13.2 | 4.2 (73 wrong distances) | 2.5 (11) |
| the page in Chromium as it plays today | 6.3 (half of them over 4.7, one in twenty over 15) | | |
| the page with `?even=1` | 0 (on the loaded build machine a few jumps of 100 ms, when Chromium's audio thread itself got no time) | | |

So the handheld is the even one of the two, and the web is not. The switch `?even=1` of the page is off "until the user rules" (`plan_MUSIC_KIT.md` 2.7).

**How it sounds.** `console_run --audio --audio-mix`, `filter_stream.cjs` and `web_render.cjs` (which now plays the reverb, the glue and the ducking, too) against `pocket_sound_cost` with the handheld's settings; 0.4 s windows, mean distance of the thirds of an octave in dB, and the level:

| | before | now |
|---|---|---|
| fast drums and arpeggio | 0.35, level +0.05 | the same |
| Last Ember's storm with its thunder | 0.31, +0.01 | the same |
| Ridge Run, Cinder Run, Glasskey Hall, Steamworks, Warmlings, Spire Flight, Romi's Castle, Cairnlight by day and by night | 0.21 to 0.91 (0.91 is one window in which one of the two was still silent, 0.35 without it), level within 0.12 | the same |
| a tune with Howl on lead, bass and arpeggio | 2.05, -0.5 | 0.58, -0.1 |
| the same with Cascade | 3.71, +2.1 | 0.55, -0.15 |
| a tune with the glue | 2.48, -2.4 | 0.71, +0.04 |
| filter, reverb, glue and ducking together | 1.78, -1.6 | 0.53, +0.2 |

What was wrong was only to be heard in tunes that people write with the music kit; no game of ours uses these on the lead or the arpeggio:

- The handheld filtered ONE lane and played the others with their plain wave (a lane took 45 % of a core in December). It filters all three now.
- The glue at quality 0 went by the peaks alone and took 2.4 dB more than the web's. One logarithm every 32 samples was all that saved. The reverb had no diffusers at quality 0. Both are the web's on every machine now, and so is the pads' detune of 6 cents, which costs nothing.

Millions of ARM instructions for a second of sound, handheld's settings, before and after: Ridge Run 63.7 and 63.7, Cinder Run 67.3 and 67.3, a night in Cairnlight 58.1 and 58.1; the glue 56.8 to 57.5, a tune with everything 94.1 to 97.4; three lanes of Howl 61 to 91, of Cascade 75 to 134, of Prism 130 to 270 (a million is about half a millisecond a second on the ANS13, so the dearest tune one can write stays below what Ridge Run took in December; the safety cut is still there).
