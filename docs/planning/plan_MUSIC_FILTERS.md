# plan_MUSIC_FILTERS: the Filter Lab filters in the console's music (tune text, `music_filter`, native and web paths)

**Status:** built 2026-12-22, branch `feat/music-filters` (stacked on `feat/wasm-backend`, PR #83); third round 2026-12-22 (section 10): the native filters are machine code made at build time, so the first note is filtered; a bass without its filter plays its `fallback` sound; the handheld filters one lane; master merged. The designs are
`plan_FILTER_LAB.md` 6.1, `plan_WASM_BACKEND.md` 4, 5.7 and 7, and `plan_MUSIC_SLIDE.md` 18.6.

**The user, 2026-12-22:** "for the filter usage, I want you to use the filters directly in ember form. On platforms with
JIT, that will be perfectly fine, and for Wassam. you were gonna need to extend our compiler tooling to allow us to pre
compile straight to WASM"; "the driving games music could use some improvement also with slides and filters".

So the four filter scripts in `examples/filters` run as Ember on both paths. There is no C++ or JavaScript translation of
them: the native synth JIT-compiles the script and calls it from the audio thread; the web compiles it ahead of time to
WebAssembly (`ember_cli emit-wasm --profile audio`) and runs it in an AudioWorklet.

## 1. What is new

### 1.1 The tune text

```
tune NAME [tps N] [key K] [mode M] [lead W V] [bass W [V]] [glide G]
filter <lead|bass|arp> <type|off> [cut 20..20000] [res 0..15] [env 0..15] [dec 1..5000] [drive 0..15] [key 0..15]
```

- `bass W [V]`: the bass wave (square, pulse, triangle, saw) and volume 1..15. Default `triangle 10`, which is what the bass
  always was. A triangle leaves a low-pass nothing to remove; a filtered bass wants a saw or square.
- `filter`: one line per lane (lead, bass, arp; the drums take none), at most once per lane and scope. Types, in order,
  `howl howl_hp howl_late cascade cascade12 prism prism_bp squelch` (type numbers 1..8), or `off`. Defaults: cut 1000,
  res 0, env 0, dec 200, drive 0, key 0. A line has at most 16 words (the 2.2 limit).
- Meaning: `cut` is the cutoff in Hz; `res` and `drive` are 0..15 mapped to the filter's 0..1; `env` is how far each note
  opens the cutoff, 0..15 for 0 to 6 octaves, falling back with time constant `dec` ms; `key` is key tracking, 0..15 for 0 to
  100 percent of the note's pitch (relative to A4).
- `fallback WAVE [VOL]` (a line after the header, at most once per tune and per section; section 10.2): the sound of the bass while its filter is not
  running. Default `triangle 10`, the bass as it was before filters.
- A `section` copies the tune's bass word, fallback line and filter lines when it is made and may override them, `filter lead off`
  included.
- Rejects (one `music:` log line, as every tune text error): `filter lane must be lead, bass or arp (drums take no
  filter)`, `filter X is given twice`, `filter needs a type: ...`, `filter type must be ...`, `a filter word needs a value`,
  `filter cut must be 20..20000 (Hz)`, and the same for res, env, dec, drive, key, `unknown filter word (use cut, res, env,
  dec, drive, key)`, `bass needs a wave (square pulse triangle saw) and optionally a volume 1..15`. The header word list in
  the unknown-word error is now `use tps, key, mode, lead, bass, glide`.
- A tune without these words is byte for byte what it was (the headless pins and the cart stream pins show it).

### 1.2 The native

`music_filter(lane: i64, cut: i64, res: i64)`, console native 129. Lane 0..2 (lead, bass, arp) or -1 for all three.
`cut` 20..20000 and `res` 0..15 move the cutoff and resonance on the tune's own filter (a lane with none gets a plain
howl); `(lane, 0, 0)` turns the lane's filter off; a negative `cut` gives the lane back to the tune's line. A new tune or
`music_stop()` clears the overrides, as `music_lane` is cleared. The override is the cutoff and resonance only: when the
section changes, the new section's type, envelope, drive and key tracking come in under it (until 2026-12-22 the whole filter
of the section that was playing at the call stayed in force). Registered in the editor hints, the lexer, the docs
(`10-dynamic-audio.md`, `00-ember-pocket.md`) and the market allow-lists (`ai_reviewer.cjs`, `functions/api/v1`).

### 1.3 The audio stream and the ABI

- A music record's field 0 gains bits 22..23: lane + 1 of a lane that has a filter now (1 lead, 2 bass, 3 arp), and a filtered bass record whose `fallback` differs from its own wave and volume
  carries bits 24..26 (the fallback wave + 1) and 27..30 (its volume, scaled like the record's own). Old
  carts and tunes never set them. `kAudioLaneShift`, `kAudioLaneMask`, `kAudioDryShift`, `kAudioDryVolShift`, `kAudioDryMask` in `ember_console.hpp`. The web page and the native
  synth strip them before they reach a voice.
- `const int32_t* ec_audio_filters(void)`: 3 rows of 8 int32 (type, cut, res, env, dec, drive, key, 0), the filter each lane
  has at the end of the tick; all zero when no music plays or a lane has none. Exported as `_ec_audio_filters`.
- The offline parity stream (`console/tools/audio_parity`) gets an optional `filters` map, tick to 24 ints.

### 1.4 What the filter scripts needed

`examples/filters/parts/shared_b.ember` (assembled into the four `*_vst.ember`) gets the music's per-note control in the
Ember glue itself, not in host code: parameters 11..15 are EnvDepth (octaves), EnvDecay (ms), KeyTrack (0..1), NoteHz and
Trig (a counter; a change restarts the envelope). They are read with `audio_get_parameter`, which gives 0 past
`parameter_count`, and the state lives in three of the free `fx_sm` slots, so the saved state layout is unchanged. With
all five at 0 the output is bit-identical to before: `filter_bench` hashes for 4 filters x quality 0/1 x scene 0/1 are
the same before and after.

## 2. The native path

- `console/native/pocket_audio.hpp` (`AudioScheduler`) stays header-only and free of any JIT. It has a `LaneHook`
  interface (`prepare`, `available`, `start`, `process`). Filtered voices (lane bits set, filter row present, hook ready)
  sum into one bus per lane; the hook filters the bus in place; the buses join the dry sum before the master gain and the
  compressor. Unfiltered voices take the old path, so a render without lane bits is bit-identical (`pocket_audio_test`).
- `console/native/pocket_filters.{hpp,cpp}` (`EmberLaneFilters`) is the hook. Since the third round (section 10) it does not compile
  anything: `ember_aot` (`examples/filter_plugin/aot`, the build step of Cinderbox) turned the four filter scripts into machine
  code at build time, and the hook makes one `fp::aot::Instance` per lane and script (a context, a table and the script's own
  globals, a few microseconds) when the synth starts. The audio thread never compiles, allocates or blocks; a script that
  traps marks its instance dead and the lane plays dry (a bass with its fallback sound). The denormal guard covers the filter
  call only. The JIT is not used for the filters any more (carts still run on it).
- **Settings to parameters** (native `start()` and the worklet's `apply()` agree): p0 cut, p1 res/15, p2 drive/15, p3 mode
  (howl_hp, cascade12, prism_bp: 1), p4 the filter's own fifth parameter (howl_late 1, squelch default), p5 quality,
  p11 env*6/15, p12 dec, p13 key/15, p14 note Hz, p15 trigger counter.
- A lane stays "ringing" after its last voice until its output peak is under 1e-5 for 100 ms, then it costs nothing.
  A legato continuation (a slid or held note) does not retrigger the envelope.
- **Safety cut.** The synth measures the time the filters take against the time the callback has. It cuts to dry (a
  256-sample crossfade) when the filter share of the callback stays over 0.6 for 12 calls, or
  when callbacks keep running longer than their buffer (a decaying overrun score reaches 1.9). The clock is injectable, so
  the tests drive it. The cut is not for good: 6 s of audio
  after it tripped, once no filtered voice is left, it is lifted for one retry per cart (a trip while the cart's JIT and the
  twelve filter compiles were still running must not cost the rest of the session); a second trip stays until the next
  cart (`clear_voices()` re-arms it). Every trip writes a stderr line with its time and what happens next; the exit line is
  `FILTERS quality= compile_ms= dead= cut= trips= first_trip_s=` (`pocket_filter_timing` prints when it tripped).
  A note that does not join a lane (not ready, cut, over the lane limit) plays its record's fallback sound from its first sample, and never switches inside a note (section 10.2).
  Web: a filter processor that dies (WebAssembly off, a failed compile or instantiation) leaves the lanes dry with one log
  line (`node.onprocessorerror`; the worklet passes the input through instead of throwing).
- **Per-machine defaults** (`pocket_sdl.cpp`): quality 1 and 3 lanes on a PC; quality 0 and, since 2027-01-02, all 3 lanes on aarch64 (the
  handheld took ONE lane while that cost 45 percent of a core, section 10.3; `plan_SOUND_THREAD.md` made a lane five to ten times cheaper). With fewer lanes than filters
  the preference is bass, then lead, then arp (`AudioScheduler::queue`); the others play without a filter. Overrides: `EMBER_POCKET_FILTERS=0`,
  `EMBER_POCKET_FILTER_QUALITY`, `EMBER_POCKET_FILTER_LANES`. The first lanes to sound are the ones filtered.

## 3. The web path

- `web/console/filter_worklet.js` is the `ember-lane` AudioWorkletProcessor. One node per lane; a-rate parameters
  trig, note, type, cut, res, env, dec, drive, key, set with `setValueAtTime` at each note's start time. It splits a render
  quantum where a parameter changes, runs the wasm per segment, skips idle time, and passes the sound through if the wasm
  traps. `Math.tan`, `Math.exp` and `Math.log` are the module's imports.
- `web/console/filter_modules.js` is generated (`tools/build_filter_modules.sh`; `--check` regenerates and compares, a
  ctest): the processor, the four base64 wasm modules (22.7 to 24.5 KB each) and the parameter defaults. It is loaded
  lazily, and the worklet module is added through a Blob URL, so there is no new file for the page to serve.
- `web/console/audio.js`: lane voices route into their lane's node instead of the master. Until the modules are ready, or
  with no AudioWorklet, they play dry (a filtered bass with its fallback bits plays the fallback wave and volume) and `onLog` gets one line. `prepareFilters()` is there for the offline renderer.
  Unfiltered calls are unchanged.

## 4. The twin, the Music panel

`web/console/music_kit.js` parses, prints and validates `bass` and `filter` lines, plays them (lane bits, a filter table,
`music_filter` through `P.filter` and `P.filters`) and carries them through sections. `music_kit_test` checks it against the
core: `filters_dynamic` runs 480 ticks of a tune with sections, a cue, `music_filter` calls and `music_stop` and compares
every record and every filter row with the core, and 17 reject texts. The Music panel has a bass wave and volume, and a row
per lane with the type, six numbers and a preset menu (`FILTER_PRESETS`: bass pluck, growl, dark; lead soft, muffled, moan,
wah; arp shimmer, pluck). A bass preset on a triangle bass moves it to a saw. The audition passes the filter table to the
audio, so the panel plays what the console will.

## 5. Where the games use it: the basslines of Ridge Run and Cinder Run (2026-12-22, second round)

**Only the bass is filtered.** The user had approved both games' leads unfiltered ("I like the new ridge run music"), so the
lead and arpeggio filters of the first round are gone again: the lead, chord and drum records are identical to the approved
carts', which was checked on real runs of all three Ridge Run stages and of Cinder Run up to the vault. One filtered lane is
also what the handheld can afford at quality 0.

| Tune | Bass sound | What moves it |
|---|---|---|
| Cinder `title` | embers: `saw 9`, `cascade cut 170 res 5 env 3 dec 900 drive 9` | a slow breath over the tune's 8 bars, 170 to 340 Hz and back, darkest at the seam |
| Cinder `chase` | growl: `saw 6`, `howl cut 200 res 9 env 5 dec 80 drive 7` | opens with the running speed (200 to 340 Hz by 685, more in a boost) and with the Sentinel (up to +130 Hz, one step more resonance), at most 480 Hz |
| Cinder `vault` | acid: `saw 7`, `squelch cut 300 res 10 env 4 dec 100 drive 6` | the same two, 300 to 440 Hz; Time Slow closes both sections as under water |
| Ridge `title` | warm pluck: `saw 9`, `cascade12 cut 280 res 4 env 3 dec 240 drive 6 key 6`; `view` darker and longer | the stage preview: crater rounder (190 Hz), basalt more nasal (340 Hz) |
| Ridge `drive` | rubber: `square 6`, `howl res 9 env 5 dec 100 key 6`; `open` longer, `coast` (the bass solo) wider | speed, 180 to 380 Hz; +60 Hz in the air, +40 Hz with nitro |
| Ridge `crater` | float: `saw 8`, `howl_late res 9 env 1 dec 1200 drive 2` | a slow sweep, 150 to 376 Hz over 8 bars and back over 8, counted in the tune's steps so it stays on the bars at any tempo; hang time lifts it |
| Ridge `basalt` | heavy and dirty: `saw 4`, `howl res 7 env 5 dec 110 drive 14`; `surge` `env 6 dec 60` for the gallop | speed, 140 to 254 Hz; +30 Hz with nitro |

An empty tank chokes the bass in every stage (130 Hz). The cutoff glides, 1/16 of the way per tick, and a note takes the value
it finds when it starts. The code is `sync_bass_filter` (Ridge Run) and `tick_bass_filter` (Cinder Run). Counters are used,
not `music_pos()`, because `music_kit_test` requires that no shipped cart reads it.

**How it was set.** By measurement: the games' own audio code ran on a scripted drive (speed, hang time, a stumble), the lead,
bass and the rest were rendered apart (`pocket_audio_render --raw`) and compared with the old triangle bass. *Lead audible*
is the lead's partial loudness in the presence of the bass over its loudness alone (Bark bands, a spreading function, mean over the
frames where the lead sounds): a masking estimate, not a listening test. The first round's settings scored 0.35 to 0.48 in `drive`,
`basalt` and `vault`, which is why they were replaced.

| Section | Bass minus lead, LU (old -> new) | Same above 300 Hz (a small speaker) | Lead audible (old -> new) | Bass 98% roll-off, Hz |
|---|---|---|---|---|
| Cinder `title` | +6.5 -> +5.1 | -9.9 -> -2.8 | 0.90 -> 0.91 | 316 to 585 (old 105 to 269) |
| Cinder `chase`, calm / Sentinel close | -1.2 -> -1.5 / -1.4 | -17.0 -> -9.2 / -7.9 | 0.90 -> 0.85 / 0.81 | 492 to 738 (140 to 257) |
| Cinder `vault`, calm / Sentinel close | +3.7 -> +2.3 / +2.3 | -5.6 -> +0.4 / +0.7 | 0.84 -> 0.80 / 0.78 | 667 to 890 (234 to 410) |
| Ridge `title`, main / view | +4.1 -> +3.3 / +3.4 -> +2.4 | -13.0 -> -7.8 / -13.3 -> -13.2 | 0.89 -> 0.90 / 0.79 -> 0.85 | 234 to 398 (164 to 210) |
| Ridge `drive`, main / open / main fast / coast | +3.8 -> +2.9 / +3.1 -> +2.2 / +3.7 -> +2.8 / +3.1 -> +2.2 | -9.0 -> -8.7 / -9.2 -> -7.2 / -6.7 -> -4.8 / -8.9 -> -5.8 | 0.85 -> 0.90 / 0.85 -> 0.85 / 0.85 -> 0.82 / 0.75 -> 0.73 | 246 to 785 (140 to 351) |
| Ridge `crater`, main / hover | +2.9 -> +1.8 / +2.8 -> +1.7 | -14.6 -> -8.0 / -14.6 -> -7.4 | 0.85 -> 0.86 / 0.86 -> 0.85 | 257 to 585 (140 to 199) |
| Ridge `basalt`, main / surge / fast | +3.7 -> +3.6 / +2.8 -> +2.9 / +3.7 -> +3.9 | -11.7 -> -6.2 / -13.3 -> -6.1 / -10.8 -> -4.4 | 0.87 -> 0.82 / 0.89 -> 0.81 / 0.86 -> 0.77 | 375 to 738 (128 to 269) |

- **Loudness of the whole mix:** the loudest 400 ms and the loudest 3 s of every tune, and of the extremes (standing still, flat
  out, Sentinel at 100, empty tank), are 0.0 to 2.6 LU below the old mix's, never above. At one and the same moment the new mix is
  at most 0.9 LU above the old one, and still under the old mix's loudest.
- **The lowest lead scores** are at the extremes: `coast` flat out and the title's basalt preview in `view` (0.71 and 0.72; 0.75 and
  0.77 before; in `coast` the bass is the soloist and the lead rests half the time), `vault` in a boost with the Sentinel at 100 (0.72;
  0.84 before) and `chase` with the Sentinel at 100 (0.75; 0.90 before).
- **Each note moves:** in `drive` the share above 350 Hz falls 9 dB within a note (the old bass: 0), which is the bounce.
- **Quality 0 against quality 1** (the handheld against the PC): within 0.1 dB up to 3.2 kHz and 0.5 dB above, every tune.
- **Cost at quality 0:** six of the seven are a howl or a cascade and take 2.3 to 3.1 percent of one core of this PC, the vault's
  squelch 4.6 (the old bass 0.2). On the handheld `filter_bench` measured 23 (howl), 32 (cascade) and 42 (squelch) percent of one core.
  The crater first had a `prism`: since its rewrite it costs 2.9 times a howl at quality 0 on this PC, which would be about two
  thirds of a handheld core and over the 0.6 safety cut, so no shipped tune uses it.
- **Dry, before the third round (no AudioWorklet, or after a safety cut)** the bass was the plain saw or square (since then it is the tune's fallback, the old triangle bass: section 10.2; this paragraph measured the raw case). The volumes are low and the drive
  makes up for it, so the dry bass is 1 to 5 LU quieter than the old triangle (9 in `basalt`) and the mix no louder. Its unfiltered
  buzz covers the lead more, though (lead audible 0.48 to 0.68), so a machine that cannot run the filter gets the poorer mix.
- Clips, old against new, each at -18 LUFS: `music_filters/{cinder_title,cinder_chase,cinder_vault,ridge_title,ridge_drive,ridge_crater,ridge_basalt}_{before,after}.ogg`;
  the scripts and the full numbers are in `tools/` there.

## 6. Tests

| Test | What it proves |
|---|---|
| `pocket_audio` | the unfiltered scheduler render is bit-identical to before the lane buses |
| `pocket_filters` | through the real scheduler, at quality 0 and 1: a plain stream with the hook set equals no hook; lane bits with no hook equal dry; a filtered stream differs, is finite and has fewer highs; a higher cutoff is brighter; two runs equal; envelope 15 brighter at the onset than late and than env 0; max 2 lanes: 2 filtered, 1 dry; a slow clock trips the cut and the tail equals dry within 0.01; a fast clock never trips; an idle lane stops costing time |
| `filter_lane` | the worklet on the committed modules equals the native lane filters on the same input and settings (8 types, quality 0 and 1, 3 events with a legato one): largest difference 0 for six types, 1.5e-8 for Prism (libm last bits); controls: a wrong cutoff, a dropped retrigger and a missing key tracking each change over 12,000 samples |
| `filter_modules_current` | the committed `filter_modules.js` is what the build script writes |
| `console_headless_test` | 129 natives; section 48: lane bits, the table, rows per section, `music_filter` (set, off, back, all lanes, plain tune), the cue, `music_stop`, 10 rejects, the bass wave; every golden hash unchanged |
| `music_kit_test`, `music_ui_test` | the twin against the core, the Music panel's filter row |
| `console_abi_test` | lane bits allowed in music records; `_ec_audio_filters` exported |

Controls come first in each: every "differs" check has an "equals" check on the same inputs.

## 7. Parity: web against native

The same filtered stream (`console/tests/fixtures/music_filter_demo.ember`, 1500 ticks) rendered by Chromium's
`OfflineAudioContext` (the worklet) and by `pocket_audio_render` (the native scheduler with the Ember filters), compared
by `console/tools/audio_parity/compare.cjs` with `--shift 288`:

| Render | level diff mean | band diff mean | shape mean | shape p90 | windows over 3 dB |
|---|---|---|---|---|---|
| dry | -0.06 dB | 0.80 dB | 0.84 | 1.79 | 0 |
| filtered (quality 1) | 0.02 dB | 0.65 dB | 0.72 | 1.39 | 0 |

RMS web -24.39 dB, native -24.66 dB filtered (dry -23.95 and -24.27). The filtered render is as close as the dry one, so
the difference is the existing synth gap and not the filters. At the filter level the two paths are bit-equal
(`filter_lane`).

## 8. Costs

`pocket_filter_timing` (headless; the real scheduler and the real Ember lane filters; a built-in tune; 512-frame callbacks at
48 kHz; pinned to one core) on this PC, which was busy (load average 14 to 40, so the figures are upper bounds and the
spread is large). Percent of the time a callback has, average / median / p99:

| Scenario | Quality 0 | Quality 1 |
|---|---|---|
| dry | 0.27 / 0.25 / 0.52 | 0.78 / 0.26 / 0.56 |
| 1 lane (bass) | 8.98 / 6.65 / 48.9 | 17.7 / 12.95 / 88 |
| 2 lanes | 12.0 / 9.9 / 48.3 | 34.3 / 21.3 / 133.8 |
| 3 lanes | 20.2 / 16.95 / 56.5 | (not recorded) |

Cost per filtered lane on this PC: about 4 to 9 percent of one core at quality 0 and 9 to 18 percent at quality 1 on average
(a lane costs nothing while it has no voice). `pocket_audio_render --bench` on the demo stream, two filtered lanes (lead howl,
bass squelch): 9.5 percent of one core at quality 0, 18.8 percent at quality 1. Script compile time (JIT on a worker thread, all
12 plans; second round): about 0.5 s at quality 0 and 1 s at quality 1 here, 5,475 ms on the handheld; since the third round there is no compile (section 10.1). The handheld costs are in `plan_WASM_BACKEND.md` 10.1
(23 to 42 percent of one A35 core for a lane at quality 0 in `filter_bench`, 54 to 90 at quality 1); the device run of
`pocket_filter_timing` is the script `music_filters/device/RUN.sh` (to be run by the main session; its second half plays the real
drive tune of Ridge Run and chase tune of Cinder Run and prints when the first filtered note sounds).
The aarch64 binaries start under QEMU with the glibc 2.28 sysroot; their `objdump -T` needs glibc 2.27 at most.

## 9. Open

- The user's ear on the new basslines (section 5 has the clips). None of the measurements says whether they are liked.
- The second device run (section 10.5): one lane at quality 0 should stay near the 45 percent that was measured, now with no compile at start.
- Quality 1 with three lanes on the handheld does not fit (plan_WASM_BACKEND 10.1); the handheld default is quality 0 and one lane,
  then the safety cut.
- Filters on drums, per-section `music_filter` state, and a fourth lane are not in scope.
- The Music panel has no control for the `fallback` line (it prints and keeps it; a tune made there gets the default).

## 10. The third round (2026-12-22): a filtered start, the fallback, one lane

**What the device said** (ANS13, Cortex-A35 at 1.3 GHz, quality 0, `device/ANS13_RESULT.txt`): dry 4.2 percent of a core; one filtered lane 45
percent on average, 54 at p99, never cut; two lanes tripped the safety cut within 0.4 s, three at once; quality 1 tripped with one lane. The
four scripts took 5,475 ms to compile (12 plans, about 450 ms each), and for those 5.5 s after a cart started the filtered bass played its raw
saw or square: louder and buzzier than the tune was made to sound, and it covered the lead.

### 10.1 The start: build-time machine code (decision)

Options weighed by effort: (a) keep the JIT and cut the compile (parse the shared source once, only `process_f32`, no f64, the needed
lane and type first, keep plans across carts): saves part of 5.5 s, still leaves a raw start of about half a second on the handheld, and
adds ordering code; (b) compile ahead of time with the tool Cinderbox already has. **Chosen: (b).** `ember_aot` runs at build time on the
same Ember scripts (`examples/filters/*_vst.ember`, nothing copied, no C++ or JS twin of a filter), and the console links the result.
Nothing is compiled when a console starts: `EmberLaneFilters::init` takes 0.2 ms on this PC (JIT: 235 to 283 ms for the same twelve), about
7 ms under qemu-aarch64 (which is an emulation, so a few ms on the A35), and the first note of a tune is filtered. Results across carts are
trivially kept: there is nothing to compile.

The work was small: the two targets (`ember_aot`, `fp_aot`) moved to `examples/filter_plugin/aot/CMakeLists.txt` so the console builds
them without the VST3 pieces, and a cross build runs the generator under `qemu-aarch64 -cpu cortex-a35 -L <sysroot>` (the generator emits code
for the machine it runs on; the old-glibc toolchain needs `EMBER_GLIBC_COMPAT_SRC` linked into it, done). The old embedded copies of the
scripts (`filter_scripts.hpp`, `embed_filters.cmake`) are gone.

**A fault found on the way:** `ember_aot` compiled without the audio JIT's pass recipe, register allocation and audio code generation that the
wrapper's JIT uses, although its comment said "the same options". Its code was 24 percent slower (this PC: 3.76 percent of a core against 4.67
for one lane at quality 0), which on the handheld would have put one lane at about 56 percent (an estimate from the x86-64 ratio), within reach of the safety cut at 60. It now builds the same way
(`examples/vst3_wrapper/audio_jit_recipe.hpp` holds the recipe for both; the passes never change a float result). Measured back to back on
one core: JIT 4.33 percent, AOT 4.43 (within noise). Cinderbox gets the faster code too, with bit-identical output (`fp_aot_equal`, the `fp_*`
and `hb_*` tests).

**Proof that the filtered sound did not move:** the streams of Cinder Run and Ridge Run (title tunes, 1,500 ticks, and a scripted run, 3,000 ticks)
were rendered with the filters before the change (JIT, records without fallback bits) and after (build-time code, new records), at quality 0
and 1: all eight WAV files have the same SHA-256. `filter_lane` (the worklet against the native filter on the same input) and `pocket_filters`
pass on x86-64 and, under qemu, on aarch64.

### 10.2 The fallback: a bass that has no filter sounds as it did

A record of a filtered bass whose `fallback` differs from its own wave and volume carries the fallback in field 0 (section 1.3). The
scheduler (`pocket_audio.hpp`) and `audio.js` use it for a note that does not join a lane, from the note's first sample: not ready, after the
safety cut, over the lane limit, a dead script, no AudioWorklet, modules not loaded yet. A note already sounding in the lane is not switched
(the cut crossfades it as before); the next note is the fallback. The default is `triangle 10`, which is what every bass was before filters,
so no cart needed an edit: with the filter off the tune is the old tune. Tests: the fallback render after a safety cut equals the old triangle
bass render to 1e-6 (`pocket_filters` 10), no hook gives the old render bit for bit, a running filter ignores the bits (same render with and
without them), `console_headless` section 48 (bits, scaling by `music_lane`, sections, rejects), `music_kit_test` (the twin), and
`audio_filters_test` (web). The records of Ridge Run and Cinder Run changed (only their music pins moved; cart streams and every other pin did not).

### 10.3 One lane on the handheld

`pocket_sdl.cpp` allows one filtered lane on aarch64, and `queue()` hands it out in the order bass, lead, arp (not first come first served).
A PC still filters all three. The guide says so (`10-dynamic-audio.md`).

### 10.4 Master merged

The palette natives took 91 to 94 and the block natives (merged 2026-12-23) 95 to 128, so `music_filter` is native 129 and is in `native_is_overridable`; the count tests, cart lists and pins follow.
Hearthbox's sequencer includes the same music core, so its device struct got the filter table (no filters there, output unchanged: `hb_*`).

### 10.5 What the handheld should show

Run `device/RUN.sh` again. Expected: no compile at start (`lane filters ready` under 10 ms), the first filtered note at the first bass note of
the tune (about 0.04 s into the tune for both streams), one lane at quality 0 near 45 percent as before (same code speed), no safety cut.
