# plan_MUSIC_SLIDE: a smooth slide lead for the music engine, and new Cinder Run melodies

**Status:** implementation plan, 2026-12-21. Branch `feat/music-slide-lead` (from master `3a12698`), worktree
`/home/connor/ember-lang-music`. Line numbers are at `3a12698`. Renders go to `/home/connor/music_work/`.

**The request, verbatim (the user, 2026-12-21):** "I want our music engine to have a smooth slide type of synth. I
believe our cinder run lead could benefit from that because it just sounds like an amateur playing up and down the
scale constantly at the moment."

**Tracking:** ROADMAP section "Ember Pocket Music: a Smooth Slide Lead and New Cinder Run Melodies (user-requested
2026-12-21)" and the TODO item of the same name. This plan builds on `docs/planning/plan_MUSIC_KIT.md` (**MK**: tune
text 2.2, sequencer 2.3, insert and round-trip rules 2.8; its section 9 deferred "slides and vibrato") and
`docs/planning/plan_NATIVE_AUDIO_PARITY.md` (**NAP**: the web/native parity tooling and the A/B test). Every MK
and NAP rule stays in force unless a section here changes it.

## 0. Summary

**What ships:**
1. **A slur mark `~` in the lead row.** It replaces a `.` hold step, so rows keep their exact width. `4..~7...`
   means: degree 4 sounds for 4 steps (the `~` is its last hold), then degree 7 is played **legato** with
   **portamento**. The pitch glides from 4 to 7, evenly in log frequency, over the tune's glide time. The
   oscillator keeps running (phase continuous) and the envelope is not retriggered, so a chain of slurred notes
   sounds like one singing voice. Notes without `~` play exactly as today.
2. **A header word `glide <0..1000>`:** milliseconds per slide, default 60. Sections inherit it and may override it.
   `glide 0` gives a legato note change with no glide (a hammer-on).
3. **A header word `vibrato <0..100>`:** cents of delayed vibrato on held lead notes (stage S7). It is gated on
   the user's ear (section 8) and isolated in its own commits so it can be dropped.
4. **Flags in the audio record's spare bits.** The record stays 5 ints. Field 0 keeps the wave in bits 0-2 and
   gains HOLD, SLIDE, the vibrato depth and the glide time (section 5). Every reader masks the wave. Cart
   `tone`/`beep` records never carry flags.
5. **The web synth (`audio.js`) and the native synth (`pocket_audio.hpp`) continue the held lead voice the same
   way.** NAP's tooling, extended with a pitch-track metric and slide probes, checks that they match.
6. **The Music tool:** a Slide tool on the piano roll, a Glide field (and Vibrato in S7), and the docs. The
   generator is unchanged.
7. **Cinder Run's title, chase and vault leads are recomposed.** They use phrasing (held notes and rests), slides
   into target notes, leaps, call and response, and a hook. The bass, drums, arpeggio, chords, keys, modes, tempi
   and section structure stay.
8. **Old music is unchanged.** Every existing cart's record stream is byte-identical, and every flagless record
   takes today's synth path exactly (section 11, T1/T2/T7/T8h). Cinder Run opts in and is the only change.

**Decisions taken here (one line of why each):**

| # | Decision | Why |
|---|---|---|
| D1 | `~` is a hold character, not a prefix and not a separate lane | Rows are fixed width (`bars*17-1`, `\|` at `k%17==16`), so a prefix cannot fit. A parallel `slide` row would need its own inheritance and vary rules and a 6th printed line. `~` sits in the lead row, so it inherits, prints and round-trips with that row for free, and it reads like a slur |
| D2 | A slid note needs a predecessor of at least 2 steps (the onset plus the `~`) | It follows from D1. A 16th-note slur into a 16th note is a trill effect the lead does not need. An eighth-note pickup (`3~7`) works |
| D3 | Portamento starts at the slid note's onset and lasts `min(glide, ms)` | This is real portamento (the user's ask). The clamp means a glide always ends before the next onset, so a continuation never meets a running ramp in nominal timing |
| D4 | The departing note carries HOLD (look-ahead at its onset), and the arriving note carries SLIDE | Today a note ends 20 ms before the next step and decays from 70% of its length (`mu_ms`, the web envelope, `stop(dur + 0.02)`), so the voice is gone when the next record arrives. Legato must be decided when the departing note is emitted |
| D5 | Every record self-terminates: a HOLD voice holds until `ms + 60 ms`, then releases over 30 ms | The look-ahead cannot see section switches, stops, pauses, mutes, steals or a late tick (4.4). A held voice that is never continued ends by itself |
| D6 | A SLIDE with no live held voice starts a normal attacked note that glides from `f0` | This is the fallback for every case of D5, and it is musically a scoop into the note |
| D7 | Glide time is in milliseconds, not steps | It matches the record and `music_duck(ms)`, and a slide keeps its feel under `music_tempo` (Cinder Run's slow motion) |
| D8 | Flags go in field 0's spare bits; the record stays 5 ints, and `ec_abi_version()` stays 1 | `*5` is hard-coded in about 15 readers, and the `--audio` line format and its hashes must not gain a column |
| D9 | A continuation makes the voice the newest for stealing, on both sides | Otherwise a long slurred phrase becomes `voices[0]` (native: oldest `born`) and the melody is the first victim |
| D10 | The web uses `cancelAndHoldAtTime` when present, else `cancelScheduledValues` | This was measured in Chromium 135 (section 1.3): cancelling mid-ramp reverts the unrendered part of the ramp, and cancel-and-hold does not. Firefox lacks cancel-and-hold, and D3 makes the plain cancel safe in nominal timing |
| D11 | Vibrato is its own stage (S7), after slide parity passes, and the user's ear decides whether it stays | The deferred list pairs vibrato with slides. It is cheap (one header word, 7 bits and an LFO per lead voice) and it helps held notes sing, but LFO parity must not block the slide |
| D12 | Cinder Run drops `vary lead` from title, chase and vault | `motif`/`ornament` rewrite a composed hook bar by bar (transpose, invert, add neighbour tones), which brings back the busy runs. Drums, arpeggio and bass keep their `vary` lines |

## 1. What is wrong today (measured 2026-12-21)

### 1.1 The engine has no legato

`mu_step` (`console/core/console_music.inc` 740-845) emits one record per lead onset:
`[lw, f, f, ms, vol]`, with `ms = clamp(r * tps * 50 / 3 - 20, 30, 2000)`. `audio.js` `playOne()` turns every record
into a new oscillator. It applies a 3 ms linear attack, holds to 70% of `ms`, ramps exponentially to 1e-4 at `ms`,
and stops at `ms + 20 ms`, which is exactly the next step. The native synth copies this (NAP 3.4). So every lead
note is a separate pluck with a ~30% decay tail, and the next note re-attacks from silence. `f0 != f1` exists, but
it sweeps over the whole note: it is a sound-effect sweep, not portamento.

### 1.2 The Cinder Run leads (`console/carts/cinder_run/audio.ember` 124-164)

| Tune / section | Tempo | Lead | Notes in 8 bars | Note lengths (steps: count) | Intervals between notes (scale degrees: count) | Rest steps |
|---|---|---|---|---|---|---|
| `title` | tps 9, 100 bpm, D phrygian | pulse 6 | 41 | 2: 26, 4: 15 | 0: 1, 1: 23, 2: 12, 3: 2, 4: 1, 7: 1 | 16 |
| `chase` main | tps 6, 150 bpm, E phrygian | square 6 | 59 | 2: 56, 4: 3 | 0: 4, 1: 30, 2: 17, 3: 6, 4: 1 | 4 |
| `chase` section `vault` | tps 5, 180 bpm, A phrygian | saw 6 | 61 | 2: 60, 4: 1 | 1: 30, 2: 18, 3: 10, 4: 1, 6: 1 | 4 |

The same leads through `lead_stats.py` (`/home/connor/music_work/slide_before/lead_stats.py`, the measures 12.1
uses). Columns:
- **held share:** the share of sounding steps that belong to notes of 4 or more steps.
- **short chain:** the longest chain of back-to-back notes of 2 steps or less, with no rest or held note between
  them.
- **step or repeat:** the share of intervals of 0 or 1 degree.
- **fifth+ / octave:** intervals of 4 or more degrees, and of 7 or more.

| Tune / section | Held share | Short chain | Step or repeat | Fifth+ / octave | Slides |
|---|---|---|---|---|---|
| `title` | 54% | 6 | 60% | 2 / 1 | 0 |
| `chase` main | 10% | **30** | 59% | 1 / 0 | 0 |
| `vault` | 3% | **60** | 50% | 2 / 0 | 0 |

- Chase and vault are 95% eighth notes. The vault plays all 60 of its short notes back to back, and the chase plays
  30 in a row.
- No rest is longer than a 16th until bar 8.
- Six intervals in ten are a step or a repeat, and there is one fifth and no octave in the chase.
- With 1.1's detached articulation, this is the "amateur playing up and down the scale" the user hears.
- The title is milder (54% held, a chain of 6) but just as scalar.
- `vary lead every 4 for 2 mode motif` (chase, vault) and `mode ornament` (title) rework two bars in every six and
  keep the same rhythm.

### 1.3 Web Audio facts measured for this plan

Chromium 135 headless, `OfflineAudioContext` at 48 kHz, with changes made at `suspend()` points as `web_render.cjs`
does. The probe page is kept, uncommitted, in `/home/connor/music_work/slide_before/webaudio_probe/`: `probe.html`,
and `run.cjs`, which serves it and prints its results. Run it with node 22 on the PATH.

| Question | Result |
|---|---|
| A second `stop(t2)` after `stop(t1)`, made before `t1` | The later call wins. The tone sounds to `t2`, then silence |
| `cancelScheduledValues(t)` on gain during a hold, then a new hold and release | The gain is continuous across `t`: RMS is 0.354 before, across and after the joint |
| `exponentialRampToValueAtTime` 440 -> 880 Hz over 100 ms | The midpoint measures 622.9 Hz (log midpoint 622.3; a linear ramp would give 660) |
| `cancelAndHoldAtTime(t)` during an ongoing ramp, then a new ramp | It holds the ramp's value at `t` (565.8 Hz measured over the window, expected about 563). It exists in Chromium |
| `cancelScheduledValues(t)` during an ongoing ramp | **It reverts.** The unrendered part before `t` plays the ramp's start value (440 Hz instead of about 590). This is why D10 and D3 exist |
| An LFO (sine 5.5 Hz) -> gain (30) -> `osc.detune` | The pitch swings 432.5..447.6 Hz (expected ±30 cents: 432.5..447.7) |

**Harness note.** `web_render_page.js` and `fake_audio.cjs` count a steal only for `stop()` with no argument.
A continuation calls `stop(t)` with a later time, so it is never counted as a steal.

## 2. The feature, musically

- **Slide (portamento).** From the slid note's onset `t`, the frequency moves from `f0` (the previous lead pitch)
  to `f1` (the new note) along `f(t') = f0 * (f1/f0)^((t' - t)/G)` for `t' in [t, t + G]`, then holds `f1`.
  `G = min(glide, ms)` (D3). `glide 0`: the pitch steps at `t`, still legato.
- **Legato.** The held lead voice continues. There is no new oscillator, the phase continues and there is no
  attack. The gain stays at its peak; if the new record's peak differs, it moves linearly over 5 ms. The voice's
  end moves to the new note's end.
- **The last note of a slur chain** (SLIDE without HOLD) ends like any note: it holds to 70% of its `ms`, then
  ramps exponentially to 1e-4 at `ms`. A note that is slurred onward (HOLD) holds its peak until `ms + 60 ms`,
  then releases exponentially over 30 ms unless a SLIDE continues it first.

**Constants (one table, shared by both synths; changing one changes both, the parity reference and the docs):**

| Name | Value |
|---|---|
| `kGlideDefaultMs` | 60 (a tune that uses `~` without a `glide` word) |
| glide range | 0..1000 ms |
| `kTieHoldMs` | 60: a HOLD voice holds its peak until `start + ms + 60 ms`. The nominal next onset is `start + ms + 20 ms`, which leaves 40 ms of jitter margin |
| `kTieReleaseMs` | 30: exponential to 1e-4. Web stop: `holdEnd + 0.030 + 0.020` (today's 20 ms tail rule) |
| `kLegatoRampMs` | 5: the peak change on a continuation |
| Vibrato (S7) | sine LFO 5.5 Hz; onset delay 150 ms after the note's start; linear rise over 120 ms to the depth; on a continuation the depth ramps to 0 over 20 ms and the delay restarts; it applies only to lead notes whose record `ms >= 300`; depth 0..100 cents |

## 3. The tune text

### 3.1 The slur mark `~` (lead rows only, main and sections)

- `~` is a hold. Everywhere the core, the twin or the tool counts a note's length, `~` counts like `.`. This covers
  `sv_run`, `active_run`, `rowRun`, `sustain`/`sustainBar16`, the voice model and the tool's cell readout.
- `~` means: this note is slurred into the next one. The next note is played legato with portamento.
- **Validity (written rows; both parsers, same order and messages).** Each `~` is checked, left to right in the row,
  after the `|` position check and the character-set check:
  - **V1:** scanning back from the `~` over `.` and `|` only, a degree must be reached within 15 steps. This rejects
    a `~` after a rest, at the row start, after another `~`, or past a note's 16-step cap. Message T26.
  - **V2:** the next step (skipping `|`, and wrapping from the row's end to its start) must be a degree. Message T27.
- **Examples.**
  - `0.....~4...1.0.-` E for 7 steps, then a slide up to B on the "and" of beat 2.
  - `3~7.` an eighth-note pickup into a slide.
  - `4.~~7` is rejected by V2 (the first `~` is not before a note).
  - `-~4` is rejected by V1.
  - A row ending in `~` is valid when its first step is a degree: the slide happens on the loop.
- **A tie:** `~` into the same degree (`7......~7.......`) is a legal slide with `f0 == f1`. The voice continues
  with no attack and no pitch change, so a tone can sound longer than one note's 16-step and 2,000 ms cap. The
  title's long tones use this (12.2).
- **The 2-second limit on slurring onward:** HOLD is set only when the departing note's unclamped length
  `r * tps * 50 / 3 - 20` is 2,000 ms or less (4.2). Its record `ms` is clamped to 2,000, so a longer note's held
  voice would time out before the next onset. Examples: 16 steps at tps 8 is 2,113 ms, and 14 steps at tps 9 is
  2,080 ms. A slower `music_tempo` (Cinder Run's slow motion) reaches the limit with fewer steps. Such a `~` plays
  as a plain note change: no HOLD, so no slide.

### 3.2 Header words

| Word | Value | Default | Notes |
|---|---|---|---|
| `glide` | 0..1000 (ms) | 60 | Used only by `~` slides. A tune with `glide` and no `~` plays exactly as without it |
| `vibrato` (S7) | 0..100 (cents) | 0 | Applies to lead notes with `ms >= 300` |

- Both words are allowed on the `tune` line and on `section` lines, in any order with the other header words.
- A section starts from the main tune's values (as `tps key mode lead` do today), and its own words override them.
- **Word count.** The full header is `tune chase tps 6 key E mode phrygian lead square 6 glide 60 vibrato 20`: 15
  words, under the 16-word line limit. A section line with every word is also 15 words.
- Number format: as today (1-4 decimal digits).

### 3.3 Log lines (the MK 2.3 templates; both parsers byte-identical)

Changed:

| # | Template |
|---|---|
| T11 | `music: line N: unknown header word (use tps, key, mode, lead, glide)`, with `, vibrato` added in S7. Sections: `unknown section word (...)` with the same list. In the twin this is `HDR_WORDS` |
| T22/T23 | lead help: `is not a degree (use 0-9, a-e, ., ~ or -)` |

New:

| # | Template |
|---|---|
| T24 | `music: line N: glide must be 0..1000 (milliseconds a slide takes)` |
| T25 (S7) | `music: line N: vibrato must be 0..100 (cents of delayed vibrato on held lead notes)` |
| T26 | `music: <prefix>lead, bar B step S: '~' must follow a note or its holds (it slurs that note into the next)` |
| T27 | `music: <prefix>lead, bar B step S: '~' must come right before a note (the note it slides into)` |

- `<prefix>` is `section NAME ` exactly as `validate_sec_rows` builds it.
- `~` in the bass, arp or drums rows keeps today's per-lane "is not a ..." message.
- The pinned reject lists (`music_kit_test` `parse_rejects`, `validate_numbers`, the headless `sec_music` reject
  table) change on purpose for T11 and T22/T23. Record this in the commit message.

### 3.4 `vary` and `~`

- The vary engine never writes `~`; it moves or keeps the bytes it is given.
- **Post-pass `vary_fix_slurs(out[16])`** runs after `vary_generate_bar_sec` for the lead lane, in the core and
  identically in the twin (`varyBar`): a `~` whose next byte in the bar is not a degree becomes `.`. A `~` at step
  15 is kept, and the runtime rule (4.2) resolves it.
- Position-preserving modes (scramble's pitch shuffle, motif) keep every slur.
- Scramble's cell permutation and ornament/fill/drift may break some slurs. The post-pass makes them plain holds.
- The post-pass is a no-op on rows without `~`, so every vary output in existing tunes is byte-identical.
- It is a separate function, so the queued vary rewrite (ROADMAP "Procedural Music: Modern Generation Techniques
  for `vary`") keeps calling it.

### 3.5 Printing and round trip (MK 2.2, 2.8)

- `printText` prints rows as they are, so `~` survives.
- Header: after `lead W V`:
  - the main line adds ` glide G` only when `G != 60`, and ` vibrato D` only when `D != 0`;
  - a section line adds ` glide G` only when it differs from the main tune's glide, and the same for vibrato.

  So re-parsing restores both the values and the inheritance. A tune without the words prints byte-identically to
  today (every `printFnv` and preset hash stays).
- MK's stability rules hold for the new texts: `printText(parseText(printText(t)).tune) === printText(t)` and
  `print(parse(print(t)).tune) === print(t)`.
- A hand-written `glide 60` is normalised away on re-insert, as a hand-ordered header is normalised today.
- Block line 2 (the summary) is unchanged. `planInsert` is unchanged: the printed block simply carries the new text.

## 4. The sequencer (`console/core/console_music.inc`)

### 4.1 State and parse fields

- `Tune` and `TuneSection` gain `int glide = 60` (and `vibrato = 0` in S7). The parser sets them; `SecView` carries
  them.
- `sec_same_content` compares them (a same-name re-call with a new glide is new content).
- `Music` gains:
  - `int ls_f = 0`: the last lead frequency emitted;
  - `bool ls_tie = false`: the last lead onset carried HOLD;
  - `bool ls_slur = false`: the lead step just played was `~`.

### 4.2 One lead emitter for every path

Replace the lead blocks of `mu_step` (802-816) and `mu_cue_step` (705-714) with one helper. The cue path then obeys
the same rules:

```
mu_lead(sv, ch, run_r, run_last):              // ch = this step's lead byte (vary buffer or row)
    if ch is a degree d:
        f    = mhz(tm + mdeg(md, d))
        ms   = mu_ms(run_r)                    // run counts '.' and '~', skips '|', caps at 16 (unchanged arithmetic)
        hold = run_r >= 2 && run_last == '~'   // run_last: the byte of the note's final step
               && run_r * eff_tps * 50 / 3 - 20 <= 2000   // 3.1: the clamped ms must still reach the next onset
        sl   = m.ls_slur && m.ls_tie
        g    = sl ? min(sv.glide, ms) : 0
        vib  = (S7) sv.vibrato > 0 && ms >= 300 ? sv.vibrato : 0
        w    = sv.lw | (hold ? kAudioHold : 0) | (sl ? kAudioSlide : 0) | (vib << kAudioVibShift) | (g << kAudioGlideShift)
        mu_emit_lane(0, w, sl ? m.ls_f : f, f, ms, sv.lv)
        m.ls_f = f; m.ls_tie = hold
    else if ch == '-': m.ls_tie = false
    m.ls_slur = (ch == '~')
```

- `sv_run`/`active_run` return the run's last byte as well as its length (a second out-parameter). Their length
  arithmetic is unchanged.
- `mu_emit_lane` packs: `e[0] = clamp(w & 7, 0, 4) | (w & kAudioFlagMask)`. Bass, arp and drums pass flagless
  waves, so their records are bit-identical.
- The state updates whether or not a record is emitted (volume 0, full queue). The synths handle a missing half of
  a slur (4.4).
- Units: none added (MK 2.5: the sequencer charges nothing).

### 4.3 Resets

- `ls_f = 0`, `ls_tie = ls_slur = false` at:
  - `music()` with another name (the `!same` branch);
  - `music_stop()`, and so the ghost rule;
  - the queued-tune swap in `mu_step`;
  - a cue's start (both the immediate and the pending path);
  - a cue's end, when it resumes the main tune.
- **Not** reset by:
  - a same-name `music()`;
  - section switches (quantized, immediate or `order`) and the loop wrap: a `~` at the end of a bar slides into
    whatever note plays next;
  - vary refresh;
  - `music_tempo`, `music_transpose`, `music_lane`, `music_volume`, `music_duck`;
  - `music_pause` (D5 and D6 cover it).

### 4.4 What the look-ahead cannot know, and how each case ends

| Case | Records | What sounds |
|---|---|---|
| The next step comes from another section, a queued tune, a varied bar or a cue, and is not a degree | HOLD with no SLIDE after it | The held voice releases at `ms + 60` over 30 ms (D5): a slightly long note |
| `music_stop`, the ghost rule or a cue start before the slid note | HOLD, then state reset | Same |
| `music_pause` during the hold | No steps until resume | The hold times out; after resume the SLIDE finds no voice and plays an attacked note gliding from `f0` (D6) |
| Lead lane or music volume 0 for the HOLD or the SLIDE | That record is missing | A missing HOLD means the SLIDE falls back (D6); a missing SLIDE means the hold times out (D5) |
| `music_tempo` slows the music during the hold, so the next onset comes after `ms + 60` | Both | Hold timeout, then the fallback |
| The departing note is longer than 2,000 ms unclamped (3.1) | No HOLD, so no SLIDE | A plain note change. Ties (`~` into the same degree) avoid it |
| Web: Music switch off (option B drops music), Sound muted, a muted lane in the audition | Not played | As volume 0 |
| Web default timing (`now + 12 ms` per drain): a stall delays the continuation past the deadline, or a tick batch brings it early | Both | Late: the fallback re-attacks. Early: cancel-and-hold keeps a running glide continuous. Firefox (plain cancel) can blip the pitch for the early part (risk R1) |
| The held voice is stolen (a ninth voice) | Both | Fallback |
| The SLIDE's wave differs from the held voice's (a slur across sections with different lead waves) | Both | Fallback: a fresh voice with the new wave |

**Invariant (tested):** no record keeps a voice sounding past `start + ms + 90 ms` (+20 ms web tail) unless a later
SLIDE record takes that voice over. Every SLIDE either continues a live, same-wave, not-yet-released held voice,
or starts a fresh voice.

## 5. The record

### 5.1 Field 0 layout (documented in `console/core/ember_console.hpp` next to `kAudioFields`)

| Bits | Name | Meaning |
|---|---|---|
| 0-2 | wave | 0..4, as today (`kAudioWaveMask = 7`) |
| 3 | `kAudioHold = 8` | Slurred onward: hold the peak past `ms` until continued, else release at `ms + 60 ms` |
| 4 | `kAudioSlide = 16` | Continue the held lead voice (legato), gliding `f0 -> f1` over the glide time; fall back to a fresh voice |
| 5-11 | vibrato depth, cents 0..100 (`kAudioVibShift = 5`) | S7; 0 before S7 |
| 12-21 | glide, ms 0..1000 (`kAudioGlideShift = 12`) | Only on SLIDE records |

- `kAudioFlagMask = ~7 & ((1 << 22) - 1)`. Bits 22-31 are always 0, so the value is a positive int32 below 2^22.
- Flags appear only on music lead records (lanes 0 of main, sections, queued and cue tunes). The wave part of a lead
  record is 0..3: `lead` cannot be noise.
- **The first record of a voice:** HOLD without SLIDE has `f0 == f1`. A SLIDE record has `f0 = ls_f`.
- `pocket_audio.hpp` stays independent of the console core. It defines the same constants, and `pocket_sdl.cpp`
  adds `static_assert`s next to the existing `kFields` one.

### 5.2 Every reader

| Reader | Change |
|---|---|
| `console/core/console_music.inc` `mu_emit_lane` | Packs (4.2) |
| `console/core/console_device.cpp:583` (cart `tone`/`beep`) | None. Cart records never carry flags (asserted by the headless test at 1238) |
| `web/console/app.js` `drainAudio` | None (it slices raw int32s). Add a one-line comment pointing here |
| `web/console/audio.js` | Decodes and implements (section 6) |
| `web/console/music_kit.js` `createVaryPlayer` `emit`, `simulate`, `scanVoices` | Packs. `simulate`'s `needsVary` predicate also takes any `~`, `glide` or `vibrato`, so the hash-pinned `createPlayer` never plays a slide tune. The voice model: a HOLD voice ends at `ms + 90 + 20` ms, and a SLIDE that continues a live HOLD voice extends that voice instead of adding one. `createPlayer`'s span (5,222 bytes, FNV `14cf697f`) must not change |
| `web/console/ide_music.js` `tickOnce` | None (it passes `e[0]` to `host.audio.play`); the audition plays slides |
| `web/console/dev/mock_console.js`, `tools/page_check/music_check.mjs`, `console/tools/audio_parity/record_stream.cjs`, `web_render_page.js` | None (raw). Verify that none reinterprets field 0 |
| `console/native/pocket_audio.hpp` (`queue`, `start_voice`, `voice_sample`), `pocket_audio_dsp.hpp` (`Envelope`) | Decode and implement (section 7). Today `p.wave = e[0]` is unmasked and maps unknown values to square |
| `console/native/pocket_sdl.cpp` | `static_assert`s on the constants |
| `console/tools/console_run.cpp --audio` | None: it prints field 0 raw, so old lines and hashes are unchanged. Update the usage comment at 348: "wave is field 0 as queued: bits 0-2 the wave, higher bits the lead's slide flags (plan_MUSIC_SLIDE 5)" |
| `console/tools/pocket_audio_render.cpp` | Native engine: raw to the scheduler. Port engine: raw to `web_port.hpp` |
| `console/tools/audio_parity/web_port.hpp` | Mask the wave and implement HOLD/SLIDE (and S7 vibrato) exactly as `audio.js` does, so `--engine port` renders of slide streams stay a web model |
| `console/tools/audio_parity/compare.cjs`, `dsp.cjs`, `console/tests/audio_metrics.hpp`, `audio_parity_test.hpp` | Mask wherever a probe is classified by wave (tonal vs noise). Add the pitch-track metric (section 9) |
| `console/tests/console_abi_test.cjs` 260 and 454 | `w > 4` becomes `(w & 7) > 4 \|\| (w & ~kAudioFlagMask & ~7) \|\| (flags on a record before ec_audio_music())`. This check becomes the "cart records never carry flags" check on the web module |
| `console/tests/music_kit_test.cjs` `kinds` (1089), `console/tests/audio_test.cjs`, `console/tests/fake_audio.cjs`, `console/tests/music_model.cjs` | Mask, or extend (section 11) |

## 6. The web synth (`web/console/audio.js`)

- **Plain records** (field 0 is 0..4) take **exactly today's code path**, with no extra node calls. `audio_test.cjs`'s
  pinned node-call logs (presets, games, options A and B) must stay byte-identical. That is the web half of "old
  music unchanged".
- **Decode:** `wave = e & 7`, `hold = e & 8`, `slide = e & 16`, `vib = (e >> 5) & 127`, `G = ((e >> 12) & 1023) /
  1000`. `play()` passes `events[i] | 0` raw, so `playOne` gets the packed value and decodes it.
- **State:** `let tie = null`, the held lead voice. `killVoice(v)` clears it when `v === tie`, and so does `drop()`.
  Voice objects gain `wave`, `peak`, `holdEnd` and, in S7, `lfo`/`depth`.
- Let `P = max(0.0002, vol/15*0.25)`, `dur = ms/1000`, `holdEnd = t + dur + 0.060`, `R = 0.030`, and
  `hold(param, t)` = `param.cancelAndHoldAtTime(t)` when it is a function, else `param.cancelScheduledValues(t)`.

**A new voice for a HOLD record, or for a SLIDE with no live tie** (the fallback):
- The oscillator is today's.
- `frequency.setValueAtTime(f0, t)`. Then, when SLIDE and `f1 != f0`: `G > 0 ? exponentialRampToValueAtTime(f1, t +
  G) : setValueAtTime(f1, t)`.
- `gain.setValueAtTime(0, t); linearRampToValueAtTime(P, t + 0.003)`.
- If HOLD: `setValueAtTime(P, holdEnd); exponentialRampToValueAtTime(0.0001, holdEnd + R); stop(holdEnd + R +
  0.02)`.
- Else: today's tail (`setValueAtTime(P, t + 0.7 dur); exponentialRampToValueAtTime(0.0001, t + dur); stop(t + dur +
  0.02)`).
- The voice limit runs as today. `tie = hold ? v : null`.

**A continuation:** a SLIDE with `tie` listed, `tie.wave === wave` and `t < tie.holdEnd`. Let `v = tie`:
- `hold(v.src.frequency, t); v.src.frequency.setValueAtTime(f0, t)`. Then `G > 0 && f1 != f0 ?
  exponentialRampToValueAtTime(f1, t + G) : setValueAtTime(f1, t)`.
- `hold(v.gain.gain, t); setValueAtTime(v.peak, t)`. If `P != v.peak`: `linearRampToValueAtTime(P, t + 0.005)`.
- Then if HOLD: `setValueAtTime(P, holdEnd); exponentialRampToValueAtTime(0.0001, holdEnd + R)`, and `end = holdEnd +
  R`.
- Else: `setValueAtTime(P, t + 0.7 dur); exponentialRampToValueAtTime(0.0001, t + dur)`, and `end = t + dur`.
- `v.src.stop(end + 0.02)`. The later `stop` wins (1.3).
- `v.peak = P; v.end = end + 0.02; v.holdEnd = hold ? holdEnd : null`. Move `v` to the end of `voices` (D9).
- No node is created and no voice is added, so the limit loop does not run. `tie = hold ? v : null`.

**Other rules:**
- Options A and B work unchanged: a continuation keeps `v.start` and `v.music`.
- `fake_audio.cjs` gains `cancelAndHoldAtTime` in its param method list. A test switch makes it absent, to exercise
  the Firefox path.

## 7. The native synth (`console/native/pocket_audio.hpp`, `pocket_audio_dsp.hpp`)

The same semantics, applied when the record's target sample is reached (`start_voice` runs inside `render()`):

- **`Pending`** keeps the raw field 0 and decodes `wave`, `hold`, `slide`, `glide_frames = round(G * sr)` and `vib`.
  `queue()` stores `p.wave = e[0] & 7` and the flags.
- **Tie slot.** `tie_` (voice index or -1) and `tie_born_`. A SLIDE continues it when all of these hold:
  - `voices_[tie_].active`;
  - `born == tie_born_` (not stolen and reused);
  - `wave` equal and not 4;
  - `n < env.hold_end` (not released yet).

  Otherwise it starts a fresh voice (D6).
- **Continuation.**
  - Keep `vri` (the phase) and `is_music`.
  - Set `n = 0`.
  - `env.init_legato(from = current level, peak, ms, hold, sr)`: no attack; a linear move from `from` to `peak` over
    5 ms; then either today's hold-to-0.7d and exponential tail, or (HOLD) hold to `d + 0.060 sr` and an
    exponential release to 1e-4 over `0.030 sr`.
  - `f = f0`; `fmul = (f1/f0)^(1/glide_frames)`; `sweep_end = glide_frames`; `pitch`/`pstep` as today. Glide 0
    sets `f = f1` at once.
  - `born = ++seq_`. `tie_ = hold ? slot : -1`.
- **Fresh HOLD voice:** today's attack, then the HOLD hold-and-release. A fresh SLIDE voice glides over
  `sweep_end = glide_frames`, not over `d`.
- **Bit-exact old path.**
  - A new `Voice::sweep_end` is set to `d` for plain notes, and the sweep end test becomes `double(n) + 1 >=
    sweep_end`, which is today's arithmetic.
  - `Envelope::init` (the plain path) is untouched, and the new modes are separate functions.
  - **Gate (manual, S4):** build `pocket_audio_render` from master and from the branch on the same machine, render
    NAP's probe stream and the Last Ember normal stream at 44.1 and 48 kHz (NAP appendix A commands), and `cmp` the
    WAVs: they must be byte-identical.
  - No platform-independent float pin is committed: CI compilers may contract FMAs differently on arm64.
- CPU: a continuation is cheaper than a new voice. S7 adds one `sin` and one `exp2` per sample for a voice with
  vibrato (at most the lead).

## 8. Vibrato (stage S7, gated)

- **Sequencer:** the `vibrato` word (T25) and the VIB bits on lead records with `ms >= 300` (4.2).
- **Web:** a voice with `vib > 0` and no LFO gets:

  ```
  lfo = createOscillator() (sine, 5.5 Hz) -> dg = createGain() -> src.detune
  lfo.start(t)   (phase 0 at the voice's first VIB record)
  lfo.stop()     re-called with every src.stop
  ```

  Depth schedule at a record starting at `t` with depth `D`:
  - continuation: `hold(dg.gain, t); linearRampToValueAtTime(0, t + 0.020)`;
  - fresh: `setValueAtTime(0, t)`;
  - then, if `D > 0`: `setValueAtTime(0, t + 0.150); linearRampToValueAtTime(D, t + 0.270)`.

  Plain records never create an LFO, so the pins stay.
- **Native:** per voice, `lfo_phase` (starting at 0 on the first VIB record) and a depth envelope with the same
  breakpoints. Each sample:
  - `f_eff = f * exp2(depth * sin(2 pi lfo_phase) / 1200)`, which is Chromium's a-rate detune;
  - the table pick and read increment use `f_eff`;
  - `lfo_phase += 5.5 / sr`.
- **Firefox:** with no cancel-and-hold, the depth can drop to 0 at `t` without the 20 ms ramp. It is masked by the
  new note's onset. Documented.
- **The gate (user):** S8 renders the chase and title with vibrato 0, 15 and 25 cents. If the user does not want
  it, S7's commits are reverted before the PR, and the word stays unknown (T11 without `vibrato`).

## 9. Parity (NAP tooling, extended)

- **`probe_stream.cjs --slides`** adds a slide probe group. Each probe is 2 s apart, as NAP's probes are:
  1. triangle 440 HOLD 200 ms, then SLIDE to 880 (octave up), glide 60, 300 ms;
  2. square 330 -> 494 -> 440: HOLD, SLIDE+HOLD, SLIDE, glide 40, 180 ms each (a chain);
  3. saw 660 -> 392 (down a sixth), glide 100;
  4. pulse 523 -> 587, glide 0 (a hammer-on);
  5. a SLIDE with no held voice (the fallback);
  6. a HOLD with no continuation (the timeout);
  7. a continuation with a peak change (vol 8 -> 12);
  8. a SLIDE with another wave (fallback);
  9. (S7) a triangle 600 ms at vibrato 25, and a 2-note slur with vibrato;
  10. a tie (`f0 == f1`, glide 60) across 3 records of 1,500 ms each.

  Add a 30 s slide stream from the new Cinder Run chase (S8) to the stream checks.
- **Alignment per record, not per probe.** NAP 5.1 opens each probe's window at its first start sample, but a slide
  probe has several records, and the two engines' grids drift apart by up to 127 frames per record. Native uses
  exact tick offsets, the web 128-frame quanta: at 20 cents/ms (an octave over 60 ms) that is up to about 55 cents.
  So every pitch-track and joint window is opened at **that record's own start sample in each engine**:
  - **native:** the scheduler's target for the record's tick, `anchor + tick_offset(tick - anchor tick)`;
  - **web:** `ceil((currentTime at that tick's play() + 0.012) * sr)`, taken from the render's play log.

  A continuation never calls `start()`, so the `starts` log has no entry for it. `web_render_page.js` must log the
  `currentTime` of every `play()` call (NAP 1.5 already proposes this). The reference stores the web start sample
  of every record next to its numbers.
- **A separate reference file.** The slide numbers go in a new generated `console/tests/audio_parity_slide_ref.inc`
  (made by `compare.cjs ref --slides`). `audio_parity_ref.inc` is not regenerated, so "the existing numbers are
  unchanged" does not depend on today's Chromium reproducing the old renders.
- **Pitch-track metric** (`dsp.cjs` and the C++ `audio_metrics.hpp`, the same algorithm):
  - rising zero crossings, linearly interpolated, of the pre-compressor tap;
  - one period estimate per crossing;
  - resampled on a 2 ms grid from the probe's own start sample (NAP 5.1 alignment), as cents relative to `f1`.

  `compare.cjs ref --slides` writes the tracks for the slide probes into `audio_parity_slide_ref.inc`.
- **Checks in `audio_parity_test.hpp`** (native against Chromium, at 44.1 and 48 kHz, each engine aligned at its own
  start sample):

  | # | Check | Threshold |
  |---|---|---|
  | L1 | the pitch track, every 2 ms point after the first 2 ms of each probe | within ±15 cents of the web |
  | L2 | RMS per probe | within ±0.5 dB |
  | L3 | 5 ms envelope distance over the joint window (from 20 ms before to 40 ms after the continuation) | ≤ 1.5 dB |
  | L4 | the joint level: minimum 1 ms RMS across the joint divided by the held level | within 0.1 of the web's |
  | L5 (S7) | vibrato peak deviation | within ±4 cents; the track within ±8 cents |

  **Control:** the same test run with a switch that masks the flags on the native side (every slide record plays
  as a plain note) must fail L1, L3 and L4. Record the failing numbers in section 17.
- **The harness re-check (manual, NAP 5.3):** `--engine port` with the new `web_port.hpp` against Chromium on the
  slide probes, with a residual of −60 dB or better, as the other probes have.

## 10. The Music tool

**UI (`web/console/ide_music.js`, `console.css`):**
- **The Slide tool** is a fourth tool (key `4`) after Note/Hold/Erase.
  - Clicking a lead note's onset cell toggles the step before it between `.` and `~`.
  - When that step is not a hold of a sounding note, nothing changes and the panel says: "A slide needs the note
    before it to last at least 2 steps (an eighth)."
- **The roll draws** a `~` step as a hold cell plus a connector line from the end of the departing note's bar to
  the onset of the target note.
- **The cell readout** says, for example, `lead degree 4 (B), hold, slides into 7 (E)`.
- **The mix band's lead controls** (next to Lead wave and volume, per section) gain a Glide field (0..1000 ms), and
  in S7 a Vibrato field (0..100 cents).

**Pure functions (`web/console/music_kit.js`):**
- `editCell(..., 'slide')`.
- `fixSlides(row)`: after any lead edit (`editCell`, `paintSpan`, re-roll, revoice, snap to mode, transpose), a
  `~` that breaks V1 or V2 becomes `.`. `parseText` and `validate` still reject such rows in typed text.
- `validate` gains V1, V2, T24 and T25 with the parser's exact messages.
- `clone`, `tuneSig` and the section copy carry `glide`/`vibrato`.
- So does `ide_music.js`'s own `tuneText(t)` signature (line 170), which decides whether an edit is committed.
  Without it, a Glide field change is dropped.

**Unchanged:**
- The generator (`generate`, presets, re-roll's lead generator: no `~`, no words). Every `printFnv`/`eventsFnv`
  golden and preset pin stays.
- `planInsert` and its cases.

**Docs.** There is no new native, so no row is added to the natives table. These places describe the tune text and
are updated:
- `docs/guide/40-console/00-ember-pocket.md`:
  - the `music(tune)` row of the API table (line 312, "a header line, up to four lanes ...") mentions the slur mark;
  - "### Music": the lead row in the lane table gains `~`, and the header table gains `glide` (and `vibrato`). Add
    a short "Smooth leads" paragraph with a 2-bar example, the tie, and the 2-second rule;
  - the lane description at line 682.
- `web/console/editor.js` line 54, the `music` hint, when it lists the tune text's parts.
- `docs/guide/40-console/10-dynamic-audio.md`: the header settings and lane notation tables, plus a section "Smooth
  leads: slides and vibrato". It shows a before/after lead (detached eighths against a phrased, slurred line), the
  2-step rule, the glide clamp and the timeout behaviour.
- Regenerate `web/console/ide_docs_data.js` with `node tools/embed_console_docs.cjs` (its `--check` runs in the
  gate).
- `docs/planning/plan_MUSIC_KIT.md`: one "amended by plan_MUSIC_SLIDE" note each in 2.2, 2.3 and section 9.

## 11. Tests (each with the control that makes it fail when the feature is removed)

| # | Test (file) | Checks | Control |
|---|---|---|---|
| T1 | **Old carts unchanged.** New `sec_music_streams` in `console/tests/console_headless_test.cpp`, pins in `console/tests/music/cart_audio_pins.txt` (committed in S0, on master's code) | For every embedded cart: 3,600 ticks of the pinned `scripted` mask (START at 30, then the presses `music_kit_test` `shipped_carts` uses). FNV-1a of the music records (`t,field0,f0,f1,ms,vol` lines, `console_run --audio`'s summary format) and of the cart records separately, equal to the pins. If the suite slows by more than 10 s, use 1,800 ticks | Any change to a flagless record (for example a mutant that ORs `kAudioHold` into every lead record, or counts `~` wrongly) fails a pin. Only `cinder_run`'s line changes, in S8, with its reason in the commit |
| T2 | Existing pins: `music_kit_test` `module_equal` (22 pinned streams), `format`/`presets` (`printFnv`), `audio_test` (node-call logs), `player_identity` | Unchanged, byte for byte | These are existing pins |
| T3 | **Slide records.** `sec_music` (core) and `music_kit_test` `slide_records` (twin and module) | A hand-written 2-bar tune (`lead 0.....~4...1.0.-\|--3.5..~8.......`, glide 50, tps 6) gives the hand-computed record list: HOLD on 0 and 5, SLIDE on 4 and 8 with `f0` the previous pitch, glide `min(50, ms)`, and `ms` unchanged. The same tune with `~` turned into `.` gives the same records with flags 0 and `f0 == f1`. A tie (`~` into the same degree) gives SLIDE with `f0 == f1`. A slur off a 16-step note at tps 8 (2,113 ms unclamped) gives no HOLD and no SLIDE; the same at tps 6 (1,580 ms) gives both | Treating `~` as `.` fails the first list. Dropping HOLD's look-ahead fails the HOLD bits. Dropping the 2-second rule fails the tps 8 case |
| T4 | **Core against twin with slides.** `music_kit_test` `module_equal`, a new set | 40 random tunes: generator output plus a seeded pass that places `~` at valid positions and draws glide 0..300. Edge texts: a slur across `\|`; across the loop wrap; at the 16-step cap; into a section switch (quantized and immediate) and an `order` advance; into a varied bar (each of the 5 modes); through `music_tempo`, `music_lane(0, 0)`, `music_pause`, `music_stop` and a cue; a queued tune. Equal streams per tick, both call styles | Removing the twin's slide logic, or the core's, gives a mismatch |
| T5 | Parse rejects, both parsers | T24, T26 and T27 with exact strings and positions (a `~` after `-`, at the row start, `~~`, past 15 holds, before `-` or `.`, at the row end before a non-degree first step, in a section, in bass/arp/drums); T11 and T22/T23 updated | These are pins of messages |
| T6 | Round trip (`music_kit_test` `format`, `parse_text`) | `printText(parseText(x))` for slide tunes, sections with inherited, overridden and default-equal glide, and `vibrato`; old tunes print byte-identically | Dropping or always printing the glide word fails |
| T7 | **Web synth.** `audio_test.cjs` `slides`, with `fake_audio.cjs`: cancel-and-hold present, and absent | A continuation creates no oscillator or gain; it calls hold, `setValueAtTime(f0, t)` and `exponentialRampToValueAtTime(f1, t + G)` on the frequency, the gain hold and re-schedule, and a later `stop(t)` (not counted as a steal); it moves the voice to the newest position. A HOLD voice stops at `holdEnd + 0.05`. The fallback creates a voice with an attack and a glide of `G`, not `dur`. A wave mismatch falls back. The voice count does not grow over a 16-note slur | Decoding flags as plain fails every assertion. The T2 pins prove the plain path |
| T8 | **Native synth.** `pocket_audio_test.cpp` `slide_tests`, master stage off where a test reads raw voices | (a) **no retrigger:** 1 ms RMS across each joint ≥ 0.8 × the held RMS; (b) **phase continuity:** for a triangle joint at a phase far from 0, max \|Δx\| across the joint ≤ 1.5 × the steady max; (c) **glide curve:** the log2 frequency against time is linear within 10 cents; (d) **glide time:** within 5 cents of `f1` from `t + G` (±1 ms) and not before `t + G − 2 ms`; (e) **hold timeout:** no energy after `ms + 95 ms` for an uncontinued HOLD; (f) **fallback:** the first 2 ms RMS < 0.5 × steady (an attack is present) and the glide is present; (g) the continued voice is the last steal victim; (h) the manual bit-exact gate of section 7; (i) **tie:** a 3-record tie at `f0 == f1` keeps the level within 0.8 of held at both joints, with a constant pitch | Restarting the envelope fails (a). Resetting `vri` fails (b). A linear-Hz glide fails (c): 102 cents off at an octave's midpoint. Ignoring the glide clamp or time fails (d). Ignoring HOLD fails (a) and (e) |
| T9 | **Web/native parity** (section 9, L1-L5) | Native against Chromium on the slide probes | Native with flags masked fails L1, L3 and L4 |
| T10 | **The tool.** `music_ui_test.cjs` and `music_kit_test` `edits` | The Slide tool toggles `~`; it refuses a 1-step predecessor with the message; `fixSlides` repairs after an erase, a paint and a re-roll; the readout text; a connector is drawn (the fake canvas call log); the Glide field writes the header word | Removing the tool or `fixSlides` fails |
| T11 | Docs | `embed_console_docs.cjs --check`. The guide's slide example parses: add it to the docs example check that `docs_ui_test.cjs`/`music_kit_test` already run, or to `parse_text` | An example that does not parse fails |
| T12 | Records stay valid | `console_abi_test.cjs` (260, 454) and the headless record-range checks, with masks: field 0 below 2^22, wave 0..4, flags only on music records | A cart record with a flag fails |

The S7 rows are T3/T4/T7/T8/T9 extended with vibrato, and T5 with T25.

## 12. The Cinder Run music (S8)

### 12.1 What the new leads must do (measurable; the implementer reports these numbers per tune)

Measured with `lead_stats.py` (1.2). Today's values are in brackets.

| Criterion | Chase main | Vault | Title |
|---|---|---|---|
| Notes in 8 bars | 24-36 [59] | 28-40 [61] | 16-28 [41] |
| Held share (steps in notes of 4 or more steps) | ≥ 50% [10%] | ≥ 40% [3%] | ≥ 65% [54%] |
| Short chain (back-to-back notes of 2 steps or less) | ≤ 6 [30] | ≤ 8 [60] | ≤ 4 [6] |
| A rest of 2 or more steps (a breath) | in every 2-bar phrase | in every 2-bar phrase | in every 2-bar phrase |
| Slides (`~`) | 6-12, at least 70% landing on beat 1 or 3, or on a syncopation that is then held | 6-12 | 4-10 |
| Step or repeat share of intervals | ≤ 45% [59%] | ≤ 45% [50%] | ≤ 45% [60%] |
| Fifth+ / octave intervals | ≥ 3 / ≥ 1 [1 / 0] | ≥ 4 / ≥ 1 [2 / 0] | ≥ 2 / ≥ 1 [2 / 1] |
| The hook (bar 1) recurs, exact or transposed | at least once (bar 5) | in A, at least once | stated slowly (augmented) |
| Range | degrees 0..c, mostly 3..a | same | same |

These are guard rails for a draft, not the goal. The user's ear decides (12.3).

### 12.2 Form: call and response, 8 bars, with a hook

The chords stay (chase `01063410`: Em F Em D Am B° F Em).

| Bars | Role | Contour and slides |
|---|---|---|
| 1 | **The hook (call):** a long tonic, then a slide up a fifth, then the phrygian b2 sigh | E held about a dotted quarter, `~` up to B on a syncopation, held; F-E |
| 2 | The call goes on and leaves tension open | A breath, a pickup, `~` up to a high F (b2, the F chord's root), held over beats 3-4 |
| 3-4 | **Response:** falling, leaps down, resolves | A leap down from E', a slide down a third into a held G, D-E cadence, a breath, then a pickup slide into bar 5 |
| 5 | The hook again, transposed or re-voiced over Am | The same rhythm, so the ear catches it |
| 6 | Tension over B°: diminished leaps (B-D-F) | Syncopated stabs, then one held note (where vibrato blooms in S7) |
| 7 | **The climax:** the octave leap, the highest note of the loop | A slide down a third off the top |
| 8 | **The cadence:** a slide into the low tonic, held | A rest at the end: the loop breathes before bar 1's pickup |

- **Vault** (A phrygian, saw, tps 5) is the same hook in A. It has more octave leaps and shorter breaths, but still
  has rests, and the slides are on climaxes. It must be heard as the chase theme at a higher intensity.
- **Title** (D phrygian, pulse, tps 9) states the hook slowly, in half and whole notes, with slides between long
  tones. The title then previews the chase theme, which gives the game one melodic identity.
  - At tps 9 a note that slurs onward may last at most 13 steps (1,930 ms). Longer tones are written as ties,
    `~` into the same degree (3.1).
  - In the chase under slow motion, a long note that slurs onward plays as a plain change when its unclamped
    length passes 2 s. That is acceptable: it only happens in slow motion.
- **Grammar illustration** (chase bars 1-2, not the final music):

  ```
  lead   0.....~4...1.0.-|--3.5..~8.......|...
  ```

  - Bar 1: E (7 steps) slides to B on step 8, B (4 steps), then F and E eighths and a 16th rest.
  - Bar 2: a breath, then A, then C (4 steps), sliding to F' on beat 3, held 8 steps.

**What stays:**
- All bass, arp, drums and chords rows, `tps`, keys, modes and the lead waves (square chase, saw vault, pulse
  title). A pulse chase is an option render (decision U4).
- The `vault` section, its `section`/`music_section`/`music_tempo` (slow motion) and `music_lane(2, ...)` logic in
  `sync_music*`.
- `vary` on drums, arp and bass. `vary lead` lines are removed (D12).
- **Levels:** a legato lead is more continuous, so its perceived level rises. Check the lead against the bass in the
  renders, and lower `lead ... 6` to 5 if it masks the bass.
- **Header:** `glide 60` (a decision for the user, U1) and, with S7, `vibrato 20` (U2).
- **Size:** `~` replaces `.`, so a row does not grow. The chase text (1,594 bytes today) gains about 20 header bytes,
  well under the 4,096 limit.

### 12.3 Process

1. Compose in `console/carts/cinder_run/audio.ember`, then run `node tools/bundle_carts.cjs` (and `--check`).
2. Report the 12.1 numbers from `python3 -I /home/connor/music_work/slide_before/lead_stats.py
   console/carts/cinder_run/audio.ember`. It reads `~` as a hold and counts slides.
3. Make the renders (section 13) and get the user's verdict. If the second listening round still fails, the user
   picks the direction (the standing rule for listening gates).
4. Update T1's `cinder_run` pin and rebuild the web modules (the bundled cart is a module input).

## 13. Renders for the user

**Before: done while planning (2026-12-21, master `3a12698`), in `/home/connor/music_work/slide_before/`:**
- `jukebox_before.ember`: Cinder Run's two tune blocks, verbatim, in a music-only cart.
  - `@entry` plays `tune_title()`;
  - tick 2304 switches to `tune_chase()` (the title's 16 bars);
  - tick 3840 calls `music_section("vault", 1)` (the chase main's 16 bars);
  - the vault then plays 16 bars to tick 5120.

  Sixteen bars cover the chase's 6-bar `vary` cycle 2.7 times.
- `jukebox_before.json`: the record stream (2,428 records).
- `before_{title,chase,vault}_native48.wav`: 32-bit float, ch0 output, ch1 tap.
- `before_{title,chase,vault}.wav`: 16-bit mono listening clips of 40.5 s, 27.7 s and 23.4 s.
- `pocket_audio_render_master`.

Commands (verified):

```
W=/home/connor/music_work/slide_before; cd /home/connor/ember-lang-music
export PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH
g++ -O2 -std=c++17 -Iconsole/native -Iconsole/tests -Iconsole/tools/audio_parity console/tools/pocket_audio_render.cpp -o $W/pocket_audio_render_master -lpthread
node /home/connor/romi_work/splash/capture.cjs /home/connor/ember-lang-music $W/jukebox_before.ember $W/jukebox_before 5160 '{"noframes":1}'
$W/pocket_audio_render_master --engine native --rate 48000 --stream $W/jukebox_before.json --from 2304 --to 3839 --out $W/before_chase_native48.wav
node console/tools/audio_parity/compare.cjs clip --in $W/before_chase_native48.wav --from 0 --to 60 --out $W/before_chase.wav --ch 0
```

(The title uses `--from 1 --to 2303`, the vault `--from 3840 --to 5120`.)

**After (S8), in `/home/connor/music_work/slide_after/`:**
- `jukebox_after.ember`: the same harness with the new blocks.
- Capture it with `capture.cjs` against this worktree (with its rebuilt web module).
- Render with a `pocket_audio_render` built from **this branch** (the synth changed).
- Also render the web reference: `web_render.cjs` with a job at 48 kHz, the clips from ch0.

| File | Content |
|---|---|
| `after_{title,chase,vault}.wav` | The new music, native 48 kHz |
| `after_{title,chase,vault}_web.wav` | The same through `audio.js` in Chromium (they should sound the same) |
| `option_glide{40,60,90}_chase.wav` | 8 bars of chase per glide value (U1) |
| `option_vib{0,15,25}_{chase,title}.wav` | S7 (U2) |
| `option_pulse_chase.wav` | The chase lead on pulse (U4) |
| `game_{before,after}.wav` (optional) | `capture.cjs` on `cinder_run` with SFX: a scripted plan that starts the run and keeps it alive for at least 30 s (adjust the plan JSON until the capture shows the chase playing) |

## 14. Stages (one or more commits each; plain messages, no attribution lines)

The house gates apply to every stage that names them:
- **Web rebuild and restamp** (for console/core, carts, `src/` or `CMakeLists.txt` changes):
  ```
  source /home/connor/emsdk/emsdk_env.sh
  export PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH
  bash tools/build_console_web.sh --no-test
  bash tools/build_console_web.sh --fallback --no-test
  ```
  Then check `bash tools/console_inputs_hash.sh . wasm|wasm2js` against `console/web_module_inputs.txt`.
- **The web gate, run only as a scratch copy:**
  ```
  G=$(mktemp -d); sed '12s/.*/trap : EXIT/' tools/check_console_web.sh > $G/gate.sh
  bash $G/gate.sh /home/connor/ember-lang-music > $G/gate.log 2>&1
  ```
  It must exit with rc 0 and print no `::error` lines.
- **Native tests:** a build directory in the worktree (or `mktemp -d`) with `-DEMBER_BUILD_POCKET_NATIVE=ON`;
  `console_headless_test` and `pocket_audio_test`.

| Stage | Content | Files | Gates |
|---|---|---|---|
| S0 | **Baseline on master's code.** T1 (`sec_music_streams` plus the pins). The before renders (done) | `console_headless_test.cpp`, `console/tests/music/cart_audio_pins.txt` | Native tests pass |
| S1 | **Core:** the parser (`~` V1/V2, `glide`, T11/T22-T24/T26/T27), fields, the lead emitter (4.2), resets (4.3), `vary_fix_slurs`, same-content, the record constants (5.1), the `console_run` comment; headless T3/T5/T12 | `console_music.inc`, `console_internal.hpp`, `ember_console.hpp`, `console_run.cpp`, `console_headless_test.cpp`, `console_abi_test.cjs` | Web rebuild and restamp; native tests; T1 unchanged |
| S2 | **Twin:** `parseText`, `validate`, `printText`, `clone`/`tuneSig`, `createVaryPlayer` lead emitter and resets, `varyBar` post-pass, the `simulate` predicate, `scanVoices`; T3-T6 | `music_kit.js`, `music_model.cjs`, `music_kit_test.cjs` | Web gate (T2 pins unchanged; `createPlayer` hash unchanged) |
| S3 | **Web synth** (section 6); T7 | `audio.js`, `fake_audio.cjs`, `audio_test.cjs`, `app.js` (comment) | Web gate (`audio_test` pins unchanged) |
| S4 | **Native synth** (section 7); T8; the bit-exact `cmp` gate | `pocket_audio.hpp`, `pocket_audio_dsp.hpp`, `pocket_sdl.cpp`, `pocket_audio_test.cpp` | Native tests; the `cmp` gate recorded in 17 |
| S5 | **Parity** (section 9): slide probes, the pitch metric, per-record alignment (and the web play log), the new slide reference, L1-L4 and the control, `web_port.hpp`, the harness re-check | `probe_stream.cjs`, `compare.cjs`, `dsp.cjs`, `web_render_page.js`, `audio_metrics.hpp`, `audio_parity_test.hpp`, new `audio_parity_slide_ref.inc`, `web_port.hpp` | Native tests; the manual re-check recorded |
| S6 | **Tool and docs** (section 10); T10, T11 | `ide_music.js`, `music_kit.js`, `console.css`, `music_ui_test.cjs`, the two guide pages, `ide_docs_data.js`, `plan_MUSIC_KIT.md` notes | Web gate (the `embed_console_docs` check) |
| S7 | **Vibrato** (section 8) across every layer, with its tests, probes and docs. Its own commits | All of the above, as needed | Web rebuild and restamp; web gate; native tests |
| S8 | **Cinder Run** (section 12): compose, bundle, renders, the user's listening, T1's `cinder_run` pin, results; tick ROADMAP and TODO | `cinder_run/audio.ember`, `cinder_run.ember`, `cart_audio_pins.txt`, plan 17 | Web rebuild and restamp; web gate; native tests; the user's verdict |

After S8: a review (the orchestrator's reviewer), then push and PR, which only the user's go-ahead starts.

## 15. Risks

| # | Risk | Mitigation |
|---|---|---|
| R1 | Firefox has no `cancelAndHoldAtTime`. Under tick batching, a continuation earlier than its nominal time cancels a glide that is still running, and the pitch blips for the cancelled part | D3's clamp makes this impossible in nominal timing; Chromium and Safari are exact; documented in the guide. If it is ever heard, read the param's current value at `currentTime` and re-ramp |
| R2 | Web timing jitter over 40 ms: a late continuation falls back and re-attacks (an audible re-articulation) | It is the same class as today's stall artefacts. The native timing is tick-exact. 40 ms is the margin; raising `kTieHoldMs` lengthens uncontinued notes |
| R3 | Chromium's per-sample exponential automation against the native running product | Measured in S5 (L1 at ±15 cents is loose for numeric error; it is there for timing grids). If L1 fails at the start of a glide, check the start sample convention first (NAP 1.5) |
| R4 | The 16-word header limit | 15 words with every option today. A future header word must count this |
| R5 | The vary rewrite queued on ROADMAP touches `vary_generate_bar_sec` | `vary_fix_slurs` is a separate call. Whichever lands second rebases |
| R6 | The new melodies do not please | The listening gate (12.3), with two rounds and then the user's call. The engine work stands on its own (other carts can use slides) |
| R7 | The bit-exact native claim cannot be a committed cross-platform pin | The manual `cmp` gate plus NAP's threshold checks, which still run in CI |

## 16. Decisions for the user (each has a default; nothing blocks on them before S8)

| # | Question | Default |
|---|---|---|
| U1 | Glide time for Cinder Run | 60 ms (renders at 40/60/90) |
| U2 | Vibrato: keep it, and at what depth | Keep at 20 cents on held notes (renders at 0/15/25). "No" reverts S7 |
| U3 | `vary lead` removed from Cinder Run's three leads | Removed (D12). It can come back on the title as `ornament every 8 for 1` if the user wants motion |
| U4 | The chase lead wave | Keep square (a pulse option render) |
| U5 | The new melodies | Approved by ear after the S8 renders |

## 17. Results (filled in by the implementer, per stage)

- S0: `console/tests/music/cart_audio_pins.txt` (the FNV of each embedded cart's music and cart record streams, 1,800 scripted ticks, 16 carts) was generated on master's sequencer before any engine edit (two runs, identical). `sec_music_streams` (headless section 47) compares them and checks that cart records carry no flags.
- S1 (core): `~`, `glide`, field 0 = wave | HOLD 8 | SLIDE 16 | glide ms << 12 (`kAudioFlagMask = ~7 & (2^22 - 1)`), one emitter `mu_lead` for the main, section, queued and cue paths, resets at the same points as the other lead state, `vary_fix_slurs`. `console_headless_test --repo . --music-only`: 11,918 checks, 0 failed (all 16 pins hold). Reject pins changed on purpose: T11 (now lists `, glide`), T22/T23 (lead help now `use 0-9, a-e, ., ~ or -`); new T24, T26, T27.
- S2 (twin): `music_kit.js` has the same grammar and emitter; `createPlayer`'s pinned span (5,222 bytes, 14cf697f) is untouched, slide tunes route through `createVaryPlayer`. `music_kit_test.cjs`: pure sections and `slides_dynamic` (lane, transpose, pause, tempo, vary, section, cue, queue, stop; core against model, 760 ticks) on both modules.
- S3 (web synth): `audio.js` `playLead`; plain records take the unchanged path (`audio_test` pins unchanged). `audio_test.cjs` section `slides` (T7). Control (flags decoded as plain): `FAIL slides: a HOLD voice stops at ms + 60 ms release + 30 ms + 20 ms`.
- S4 (native synth, with the `cmp` gate): `pocket_audio_test` passes (slide tests at 44.1, 48 and 32 kHz: no retrigger, phase continuity, glide curve within 10 cents, glide time within 5 cents, hold timeout, fallback, steal order, three-record tie). Controls: flags masked on the native side fails 36 lines over three rates (tie joint level 0.000 against 0.032 held, glide worst 461 cents); linear-Hz glide fails `the glide is linear in log frequency: worst 35.4 cents`; phase reset fails `no phase break at the joint`; envelope restarted from zero fails the level checks. Bit-exact gate: `pocket_audio_render` built from master and from this branch render NAP's probe stream, Last Ember's 3,600-tick stream at 44.1 and 48 kHz and Cinder Run's chase (jukebox, 48 kHz) to byte-identical WAVs (`cmp`).
- S5 (parity, done in part): `probe_stream.cjs --slides` (nine slide probes; `--mask` for the control), `slide_compare.cjs` (L1 to L4 against a real Chromium render at 44.1 and 48 kHz; each window is opened at the record's own start sample in each engine: the web's from the render's play log, the native's from `pocket_audio_render --starts`). Final result: PASS at both rates. L1 worst over the scored probes 1.0 to 3.8 cents at 44.1 kHz and 0 to 10.7 cents at 48 kHz (the 10.7 is the saw drop, a saw's edge makes the zero-crossing estimate coarse; every other probe is under 4 cents); 0 estimator misses in every scored probe; L2 within 0.03 dB; L3 at most 0.75 dB (joint windows -20 to +40 ms); L4 within 0.011 of the web (tie 0.787/0.788 web against 0.794 native at 44.1 kHz, 0.788 against 0.798 at 48 kHz; the hold-timeout probe has no held level to compare, both NaN). Deviations from section 9, stated: (1) the tap is the post-compressor channel of both engines (both carry the 264-frame pre-delay), not the pre-compressor tap; (2) the pitch track is interpolated to the 2 ms grid and the first 12 ms after every note that starts a voice are skipped (not 2 ms), since an attack has no stable pitch in either engine; (3) the points within 3 ms of a glide-0 step are left out (the step is a discontinuity, 0.3 ms of timing between the engines is 17 cents there; L3 and L4 cover it); (4) points where the two tracks differ by more than 400 cents are counted as estimator misses and left out (0 in every passing probe; more than 2 percent would fail L1); coverage must be at least 40 percent of the grid points; (5) the pulse and saw are box-filtered (a third of the highest period) before the crossings are taken; (6) `sl_wave_mismatch` (two voices sound at once) is not scored on L1, L3 and L4 (its L2 is scored), because two simultaneous voices have no single pitch. Control (native flags masked): 17 checks fail at each rate, among them L1 (up to 86 estimator misses of 101 points), L3 (58 to 63 dB) and L4 (joint level 0.04 against 0.88). The renders and logs are in `/home/connor/music_work/cmp/`, the result tables in `/home/connor/music_work/slide_cmp_{44100,48000}.txt` and `slide_ctl_*.txt`. Not done: the C++ `audio_parity_test.hpp` checks, `audio_metrics.hpp`, the generated `audio_parity_slide_ref.inc`, `web_port.hpp` slide modelling (the port engine masks field 0 and plays plain notes) and the `--engine port` harness re-check, and the Cinder Run stream check (S8). The record readers were swept: `record_stream.cjs` (the `byWave` count) and `pocket_audio_render --engine port` now mask the wave; `console_abi_test`, `app.js`, `console_run`, `audio.js` and the native scheduler decode or pass field 0 as documented; `compare.cjs`, `dsp.cjs`, `audio_metrics.hpp`, `audio_parity_test.hpp` and `web_render_page.js` only handle plain probe waves or pass records through.
- S6 (Music tool and docs): Slide tool (key 4, radio), the roll draws a line from a slid note to the next, the cell readout says "slide into the next note", a Glide ms field, `editCell(..., 'slide')`, `fixSlides`/slur repair after any lead edit, `glide` kept by `revoice`, `getSectionTune`/`setSectionTune`; docs in the pocket guide and the dynamic-audio guide (a slide section and a tune that parses), `editor.js` hint, `ide_docs_data.js` regenerated; `plan_MUSIC_KIT.md` carries "amended by" notes at 2.2, 2.3 and its reject tables. `music_ui_test.cjs`: `slide_tool_and_glide`.
- S7 (L5; the user's U2):
- S8 (12.1 numbers per tune; U1-U5; render paths): **composed 2026-12-22; it waits for the user's ear, so U1-U5 stay open.**
  - **The leads** (`console/carts/cinder_run/audio.ember`, bundle regenerated; bass, arp, drums, chords, tps, keys, modes, waves and lead volume 6 unchanged):
    ```
    title  0......~4.....7.|8......~5...----|9......~7...4...|3.......6...--0~|3......~7.....a.|c......~a..--6..|d.......a...8..~|7...4..~0.....--
    chase  0....~4.....7.8.|......5.3...----|9..7..4.6....~3.|....1.....----0~|3....~7.....a.b.|..--8.-6..4...5.|c....~a...8....~|7...4..~0...----
    vault  7....~b.....e.c.|....a.8...--3..~|a...7.a.5....~4.|....6.8.b...--0~|7....~b.....e.d.|..--a.-8..6...5.|c....~a...8....~|7...4..~0.....--
    ```
    - Chase: the hook (bar 1) is E held, a slide up a fifth to B on the "and" of 2, then E-F, the F tied over the F chord. Bar 2 falls F-C-A and breathes. Bars 3-4 answer: G-E-B in dotted eighths, D slid down to A, F, a breath, and an E pickup slid up into bar 5. Bar 5 is the hook a fourth up over Am, ending on B for the B° bar. Bar 6 has stabs on B°'s tones (B-F tritone, D, B), then a C pickup. Bar 7 leaps an octave to a high C (the loop's top), slides down to A, and holds F. Bar 8 is the F-E sigh slid onto the downbeat, then B slid down to the low E, and a breath.
    - Vault: the same hook an octave higher in relation to its key (A4 slid to E5, then A5 and F5 into the Bb bar). It has octave slides (D4 to D5 into bar 3, A3 to A4 into the hook's return), a rising E-G-Bb-E over E°, shorter breaths, and bars 7-8 in the chase's degrees.
    - Title: the hook stated slowly, in half notes. D slides up to A, then D, Eb over the Eb chord, Eb slid down to Bb, and a breath. F slides to D, then A and G-C, and a D pickup slid up to G. G slides to D, then G and Bb slid to G. C-C' (the octave) makes the climb to a high C. The Eb-D sigh is slid onto bar 8, then A slid down to the low D.
  - **12.1 numbers** (`lead_stats.py`; before in brackets): title 23 notes [41], held share 90% [54%], short chain 1 [6], 8 slides, step or repeat 14% [60%], fifth+ 7 / octave 1 [2/1]. Chase 27 [59], 80% [10%], chain 1 [30], 7 slides, 19% [59%], 5/1 [1/0]. Vault 30 [61], 81% [3%], chain 2 [60], 8 slides, 14% [50%], 9/4 [2/0]. Range: the chase stays in 0..c (its top is the bar-7 high C). The title's bar-7 climax is `d` (C6), and the vault's hook reaches `e` (A5) and `d` (G5), beyond the 12.1 row's 0..c. Because the vault's tonic is A3, the hook needs degree 7 and up to sound above the chase, and its fourth note is F5 (`c`) rather than the b2 (Bb5 would be degree 15). Every 2-bar phrase has a rest of 2 or more steps. Every slide lands on beat 1 or 3, or on a syncopation that is then held for 4 steps or more (23 of 23). Every note of 4 or more steps is a triad tone of its bar, except the 2-step anticipations of the next bar's chord and one Em7 (D over Em in chase bar 3).
  - **U1 (glide), chosen per tempo instead of 60:** title `glide 140` (100 bpm, long tones), chase `glide 90` (150 bpm), vault section `glide 70` (180 bpm). 60 ms is short for a slide the ear follows at 100-150 bpm. Option renders at other values were not made.
  - **U3:** the three `vary lead` lines are removed (D12). The drums, arp and bass `vary` lines and seeds are unchanged. In the jukebox run, all 3,027 non-lead music records are identical before and after.
  - **U4:** the square chase is kept. U2 (vibrato) waits for S7.
  - **Stream audit** (the jukebox stream, `slide_after/audit.cjs`): every SLIDE record follows a HOLD lead record of the same wave whose `f1` is the SLIDE's `f0` (title 16, chase 22, vault 25; no fallbacks). Every glide field equals the tune's glide.
  - **Level:** measured on lead-only stems against the old leads, the lead RMS rose 1.2 dB (title), 0.5 dB (chase) and 0.8 dB (vault). The backing is identical, so lead volume 6 stays.
  - **Web against native on the new music** (`web_render.cjs` in Chromium against `pocket_audio_render --engine native`, 48 kHz; `compare.cjs stream`): for title, chase and vault, the A-weighted level difference averages 0.01 to 0.02 dB (sd 0.12 to 0.26). 0 to 1% of the 400 ms windows differ by more than 1 dB, and none by more than 3 dB. This is a manual check, not the committed stream check of section 9.
  - **Pins:** T1 `cinder_run` music `931 f930ed4d` -> `864 cfe8c413`. The cart records are unchanged (`143 71f443be`). `docs_insert_fuzz_test` `cinder_run` declaration refusals `91681` -> `91571` (the three `vary lead` lines out, the `glide` words in). `console_headless_test --repo .`: 14,543 checks, 0 failed; the count dropped by 67 because there are 67 fewer music records. `pocket_audio_test`: ok.
  - **Renders** (native, 48 kHz, `/home/connor/music_work/bin/pocket_audio_render` built from this branch; `cmp`-identical to a fresh build of 4bec987):
    - Harness: `slide_after/jukebox_{before,after}.ember`, music only. It plays the title from boot (16 bars), then `tune_chase(); music_lane(2, 10);` at tick 2304 (25 bars; the arp lane at 10, as `sync_music` sets it at a run start), then `music_section("vault", 1)` at tick 4704 (24 bars). It was captured with `capture.cjs` against this worktree. Clip windows: title ticks 1-1260, chase 2304-4703, vault 4704-6623, each with a 1.5 s tail.
    - Files: `/home/connor/music_work/cinder_{title,chase,vault}_{before,after}.ogg` (22.6 s, 41.6 s and 33.6 s) and `slide_demo.ogg` (the guide's `slides` tune, four loops). Each is ch0 only, mono to stereo, libvorbis q5, with a 1.5 s fade. Each clip has one static gain that brings it to -18 LUFS (measured mono), so a before and after pair is loudness-matched (about -15 LUFS as stereo files).
    - The clips are music only. An in-game capture (with SFX, the start jingle and the crash duck) was not attempted.
  - **Not done:** S7 (vibrato) and its option renders, the glide and pulse option renders, and S5's C++ parity checks, slide reference and committed Cinder Run stream check.

## 18. Ridge Run (composed 2026-12-22; it waits for the user's ear)

**The request (the user, 2026-12-22):** "Btw the driving games music could use some improvement also with slides and filters". Branch `feat/ridge-run-music`, from this branch. This is the slides and the writing; filters are the next step (18.6).

### 18.1 The idea

- **One hook for the whole game: a dip and a jump.** Tonic, one step down, drop to the fifth, slide back up and hold, in a 3-3-2 rhythm (`7..6..4~7.......`). Even bars answer it.
  - It is not Cinder Run's hook (a held tonic, a slide up a fifth, then the b2 sigh). `ngram.py` (interval and length patterns) finds no run of four or more notes in any Ridge Run lead that is also in a Cinder Run lead.
- **Each stage is its own tune with an `order` form.** Before, the stages were sections of `drive`, pinned with `music_section`, so a run heard one 8-bar loop for minutes. A tune holds four extra sections at most, which is too few for a second part per stage. A run never changes stage, so `set_stage_tune()` picks `drive`, `crater` or `basalt` when the run starts. The lane, tempo, pause and duck logic is unchanged.
- `vary lead` is gone from every tune (as D12). `vary` on the bass and drums is timed to the form: a fill in the last bar of an 8- or 16-bar block, and a changed bass on the second pass.

| Tune | Form | Loop | Character |
|---|---|---|---|
| `title` (D mixolydian, 112 bpm) | main 8, view 8 | 34 s | The hook at an easy pace, off-beat strums, a half-time beat; `view` is the calm half (triangle). The title previews the stages by moving the tune to lydian or phrygian, so its chords keep to degrees 0, 1, 5 and 6, which have no diminished triad in any of the three modes |
| `drive` (G mixolydian, 150 bpm) | main 8, open 8, main 8, coast 8 | 51 s | `main`: the hook, a run up to a crest, the hook again with a bigger jump, a tumble down the far side, and a stop before the next downbeat. `open`: the 3-3-2 rhythm twice as slow (6-6-4), a soaring line over rolling octaves. `coast`: the lead rests for half the time and the bass leads |
| `crater` (D lydian, 129 bpm) | main 8, hover 8 | 30 s | `main`: the hook at half speed, stepping up to the raised fourth (G#), then one slow octave slide, a low-gravity jump. `hover`: the hook at its own speed, higher |
| `basalt` (F# phrygian, 180 bpm) | main 8, surge 8 | 21 s | `main`: a half-time riff. The hook's step turns up to the flat second and drops a tritone; the bass and kick play it too, and growls an octave down answer. `surge`: long moaning slides over a galloping bass |

- **Basalt moved from E to F#.** The engine puts a lead in E at E4 and up, and one in F# at F#3 and up, so the lead drops 10 semitones and the bass rises only 2. It also moves away from Cinder Run's chase (E phrygian).

### 18.2 The lines

```
    title main    lead   7..6..4~7.......|....a.8.....----|5..4..2~5.......|....3.8.....----|7..6..4~9.....8.|a.......8...----|8...7.5.....4..~|6.........------
                  bass   r.....r.f...o...|r.....r.t...r.--|r.....r.f...t...|r.....f.o...f.--|r.....r.f...o...|r.....r.t...f...|r...f...o...f.t.|r.....t.f...----
    title view    lead   2.......5.....4.|6......~8...----|9.....8.7.......|4..~7.......----|2.......5...--4.|6......~a...8...|....5...--3.5..~|6.......3...----
                  bass   r.......f.....t.|r.......t.......|r.....f.o.......|r...f...o...f...|r.......f.....t.|r.......t.....r.|r...f...o...f...|r.......f...----
    drive main    lead   7..6..4~7.......|..8.a..~d.....--|c..b..9~c.......|..b.9...4...----|7..6..4~9.......|..b.9..~e.....--|e...c.a...--8..~|a...8.6...------
                  bass   r..r..f.o...f.t.|r..r..r.t...r...|r..r..f.o...f.t.|r...o.r.f...r.t.|r..r..f.o...f.t.|r..r..f.r...t...|r...f.o...f.t.r.|r...t.r...------
    drive open    lead   9.....b.....c..~|e.......c...--a.|b.....9.....4..~|8.......a...----|9.....b.....c..~|e.....d.c...--a.|d.....c.a...8..~|b.......4...----
                  bass   r...r.f.r.r.t.f.|r.f.o.f.r.f.t.r.|r.f.o.f.r.f.o.t.|r...r.t.r.r.t.r.|r...r.f.r.r.t.f.|r.f.o.f.r.f.t.f.|r...r.t.r.r.t.r.|r.f.r.t.f...r.t.
    drive coast   lead   ----------------|----------4.7.9.|a......~c.......|....a...--------|----------------|----------9.7.4.|6......~8.......|b.....a.8.6.----
                  bass   r..r..--f..o..f.|r..r..--t...r...|r..r..--f..o..f.|r..r..--t...f...|r..r..--f..o..f.|r..r..--t...f.r.|r.....r.t.....r.|r...f...o...f.t.
    crater main   lead   7.....6.....4..~|8...........----|9.....8.....6..~|a...........----|b.......9...--4.|5......~c.......|....9...7...5..~|3.......1...----
                  bass   r.....o.....f...|r.....o...f.....|r.....o.....f...|r.....o...t...--|r.....f...o.....|r.......o.......|r.....f.....t...|r.....o...f...--
    crater hover  lead   7..6..4~7.......|....8.a.....----|7..6..4~9.......|....a.c.....----|c......~9.......|..8.9...6...----|5..~8......~a...|....8...6...----
                  bass   r..r..f.o.......|r.....f...o...--|r..r..f.o.......|r.....f...t...--|r.......f.......|r.....f...o.....|r...f...o...f...|r.....t...f...--
    basalt main   lead   7..8..4~7.......|..--0.0.1...0...|8..9..5~8.......|..7...4.....----|7..8..4~7.......|..--a..~c.......|c..b..8~a.......|--0.0.1.0...----
                  bass   r..r..r.o...--r.|r...r.r.f...r...|r..r..r.o...--r.|r.r.--r.f...r.t.|r..r..r.o...--r.|r.r.--r.o...f.t.|r..r..r.t...f...|r.r.r.f.r...----
    basalt surge  lead   b..........~c...|....b...8...----|9......~b......~|c.......8...----|a..........~c...|....b...9...----|8......~c......~|d...c.8.....----
                  bass   r.rrf.rro.rrf.rr|r.rrf.rrt...r...|r.rrf.rro.rrf.rr|r.rrf.rrt...f...|r.rrf.rro.rrf.rr|r.rrf.rrt...r...|r.rro.rrf.rro.rr|r.rro.rrf.t.f...
```

- Glide: title 140 ms, drive 90 (open 120, coast 140), crater 200 (hover 160), basalt 70 (surge 110).
- **Bass:** the old lines were mostly repeated roots. Now the bass plays the hook's 3-3-2 with the lead and walks down (octave, fifth, third) while the lead holds; it rolls through octaves in `open`, takes the solo in `coast`, leaps with the lead in the crater, and gallops in `surge`.
- **Arpeggio:** off-beat strums in `drive` main, a held wash in `open`, chords on the riff's accents in `basalt`. It is quiet at low speed as before (`music_lane(2, 5)`).

### 18.3 Numbers (`lead_stats.py`, the 12.1 measures; per 8 bars)

| Section | Notes | Held share | Short chain | Slides | Step or repeat | Fifth+ / octave | Rest steps |
|---|---|---|---|---|---|---|---|
| before: `title` | 27 | 25% | 12 | 0 | 50% | 0 / 0 | 0 |
| before: `drive` | 28 | 25% | 12 | 0 | 30% | 1 / 0 | 0 |
| before: `crater` | 23 | 56% | 6 | 0 | 14% | 1 / 0 | 0 |
| before: `basalt` | 29 | 19% | 14 | 0 | 50% | 2 / 0 | 0 |
| `title` main | 24 | 71% | 1 | 4 | 35% | 2 / 0 | 18 |
| `title` view | 21 | 93% | 1 | 4 | 30% | 2 / 0 | 16 |
| `drive` main | 28 | 70% | 1 | 6 | 26% | 3 / 0 | 16 |
| `drive` open | 24 | 93% | 1 | 4 | 30% | 3 / 1 | 12 |
| `drive` coast | 15 | 72% | 3 | 2 | 21% | 0 / 0 | 64 |
| `crater` main | 18 | 98% | 1 | 4 | 29% | 4 / 1 | 14 |
| `crater` hover | 22 | 80% | 1 | 5 | 38% | 1 / 0 | 16 |
| `basalt` main | 28 | 63% | 3 | 5 | 44% | 6 / 3 | 14 |
| `basalt` surge | 17 | 98% | 1 | 6 | 50% | 3 / 0 | 16 |

- Every 2-bar phrase has a rest of 2 or more steps, and every slide lands on a beat and is held for 4 steps or more.
- `basalt` surge is over the 45% step guard rail on purpose: its half-step moans are the phrygian colour.
- Held notes of 3 or more steps that are not chord tones are sevenths, sixths, ninths and suspensions, and in `basalt` also the flat second and the tritone.
- **Loops, on the real sequencer:** over 64 bars, no two neighbouring 8-bar blocks are the same. The second pass of each tune differs from the first in bass or drums.
- **Slides, on the real sequencer:** every SLIDE record continues a live held voice (0 fallbacks).
- **Voices:** at most 6 at once, as before.

### 18.4 Levels

- At the same volume number, the engine's pulse is about 8 dB quieter than its square. The old title lead (pulse 5) sat 10 dB under its bass.
- The new lead volumes (pulse 9 and 10, square 4, triangle 6, saw 6) put every section's lead at -31.8 to -30.3 LUFS on its own stem. The old drive lead read -31.0. The bass is within 0.4 dB of before.

### 18.5 Pins, tests and renders

- **Pins moved:** T1 `ridge_run` music `1180 87582c47` -> `751 aad9bc7a`; the cart records are unchanged (`230 94f3441b`). `docs_insert_fuzz_test` `ridge_run` refusals: calls 8486 -> 8546, declarations 114000 -> 118520, because the cart grew by 5,771 bytes (147,756 -> 153,527); no insert is misplaced.
- **Native tests:** `console_headless_test --repo .`: 14,114 checks, 0 failed (429 fewer than before, one per music record no longer in the pinned run). `pocket_audio_test`: ok.
- **Web:** both modules rebuilt and re-stamped. The web gate (scratch copy) ends with rc 0 and no `::error` line.
- **In the game** (scripted runs on all three stages): each stage starts its own tune on the downbeat, and the engine and effect records are identical to the old cart's.
- **Round trip:** every tune's text prints back unchanged from the Music tool's parser.
- **Renders:** `/home/connor/music_work/ridge_{title,drive,crater,basalt}_{before,after}.ogg` (40 to 45 s, music only, 48 kHz native engine, each at -18 LUFS measured mono), and `ridge_drive_after_full.ogg` (the whole 32-bar form; the 38 s pair ends before `coast`). The stage clips hold the arp lane at 10 and the drums at 12, as at cruising speed. The scripts are in `/home/connor/music_work/ridge/` (`render.sh`).
- **For the user's ear:** whether the hook sticks, whether the slides feel right at these glide times, whether the mix sits well under the engine and effects, and whether `basalt` is heavy rather than muddy. None of that is measured.

### 18.6 Where a filter would help (for the next step)

The names follow `plan_FILTER_LAB.md` 6.1 (branch of the filter lab): `filter <lane> <type> cut res env dec drive key` and `music_filter(lane, cut, res)`. Settings are starting points to try by ear.

- **First: the bass wave.** The bass lane is always a triangle, whose third harmonic is already 19 dB down, so a low-pass has almost nothing to remove. A bass filter needs a saw or square bass (a new header word), or drive before the filter.
- **`drive`, bass (the most useful one):** a low-pass near 250 Hz with an envelope pluck of 150 to 200 ms on each 3-3-2 hit. Move the cutoff with the car's speed through `music_filter`, so the bass opens up as the player accelerates. `coast`, where the bass is alone, shows it best.
- **`drive`, lead:** a gentle low-pass near 2.5 kHz to take the edge off the pulse, opened for `open`.
- **`basalt`, bass:** the dirtiest setting: low cutoff, high resonance and drive, so the gallop growls. **Lead:** a low-pass whose envelope opens on each slide in `surge`, for a vocal moan.
- **`crater`, arpeggio:** a slow sweep over 8 bars, up and back, for the floating feel. The bass stays dark (cutoff near 200 Hz). The triangle lead needs nothing.
- **`title`, lead:** start muffled and open over the 8 bars of `main`, so `view` arrives bright. A soft pluck on the bass.
- **All stages:** close the filters when the fuel runs out, next to the slower tempo the game already sets.
