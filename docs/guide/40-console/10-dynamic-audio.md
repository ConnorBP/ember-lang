# Dynamic Audio & Music

Ember Pocket ships with a built-in 5-voice chiptune synthesizer and a programmable dynamic music engine.
Every tune lives as plain text inside your `.ember` cart -- no WAV or MP3 files are needed -- and can
adapt live to gameplay state (weather, boss phases, speed boosts, slow motion, combos, or quiet safe rooms).

For quick setup and the full native summary table, see also [Ember Pocket](00-ember-pocket.md).

## 1. Two Layers: Sound Effects vs. Music

Your cart can play sound in two independent ways:

- **Sound effects (`voice`, `tone`, `beep`)** fire one-shot tones directly from your game logic (never reverb-sent or ducked by `bus_glue`).
- **Background music (`music` and `music_*`)** runs a 5-lane step sequencer after `@on_tick` every frame
  without changing your cart's current `voice` setting. Regular voices share an 8-note pool; `pad` chords
  use a dedicated 3-voice pool so SFX are never cut by pads.

| Wave | ID | Character |
|---|---|---|
| Square | `0` | crisp retro lead, menu clicks, jump chirps |
| Pulse (25%) | `1` | bright nasal chiptune melody, gem pickups |
| Triangle | `2` | warm bass, soft chimes, clockwork melodies |
| Sawtooth | `3` | gritty synth lead, alarms, engine rumble |
| Noise | `4` | drums, explosions, footsteps, water splashes |
| the same, soft | `8`..`12` | wave + 8: swells and fades over its whole length, up to 10 s: wind, water, a far call ([Ember Pocket](00-ember-pocket.md), section 7) |

```ember
fn sfx_pickup() {
    voice(1, 8);
    tone(660, 990, 70);
}
```

## 2. Writing a Tune (`music`)

A tune is a raw string (`r"""..."""`) passed to `music(...)`. Put it inside a helper function wrapped in
`// @tune NAME begin` and `// @tune NAME end` so the **Music** editor panel can open and round-trip it:

```ember
// @tune theme begin  gen=1 mood=upbeat seed=1 rolls=0.0.0.0.0
fn tune_theme() {
    music(r"""tune theme tps 8 key D mode dorian lead pulse 7
lead   0...2.4.6...4.2.|3...4.6.4...----|7...6.4.3...2.0.|2...4.3.0...----
bass   r.......f...o.--|r.......t...f.--|r.......o...f.--|r...f...r...----
arp    3...----3...----|3...----2...----|4...----3...----|3...------------
drums  5...4.2.1...4.2.|5...4.2.1.1.4.2.|5.4.4.2.1...4.2.|5...4.2.1.2.62..
chords 0354
    """);
}
// @tune theme end
```

### Header settings

The first line always starts with `tune NAME` (lowercase letter, then up to 23 lowercase letters, digits
or `_`). Remaining settings can appear in any order:

| Setting | Values | Default | Notes |
|---|---|---|---|
| `tps N` | `2..30` | `8` | ticks per 16th-note step at 60 Hz (`bpm = 900 / tps`, so `tps 6` = 150 bpm, `tps 10` = 90 bpm) |
| `key K` | `C C# D D# E F F# G G# A A# B` or `0..11` | `C` | root note of the scale |
| `mode M` | `major` (`0`), `dorian` (`1`), `phrygian` (`2`), `lydian` (`3`), `mixolydian` (`4`), `minor` (`5`), `pentatonic` (`6`), `minor_pentatonic` (`7`) | `major` | scale intervals for `lead`, `bass` and `arp` |
| `lead W V` | wave `square`/`pulse`/`triangle`/`saw`, volume `1..15` | `square 8` | timbre and loudness of the `lead` lane |
| `bass W V` | wave `square`/`pulse`/`triangle`/`saw`, volume `1..15` (the volume may be left out: `10`) | `triangle 10` | timbre and loudness of the `bass` lane. A triangle has almost no harmonics, so a low-pass filter on it changes little: give a filtered bass a `saw` or `square` |
| `pad W [V]` | wave `square`/`pulse`/`triangle`/`saw`, volume `1..15` | `triangle 6` | sustained scale triads in octave 3-4 on a dedicated 3-voice pool |
| `glide G` | `0..1000` | `60` | milliseconds a slide (`~`, below) takes to reach the next pitch; a section inherits it and may set its own |

*(Line cap: at most **16** whitespace-separated words per header or directive line; max 4,096 bytes per tune.)*

### Filters (`filter`)

A lane can run through one of the filters of the Filter Lab (the Ember scripts in `examples/filters`). A `filter` line
goes after the header, before the rows, and names the lane (`lead`, `bass` or `arp`; the drums take none), the sound,
and any of the words below in any order:

```text
filter bass howl cut 250 res 6 env 7 dec 170 drive 5 key 3
filter lead howl cut 2500 res 2
```

| Word | Values | Default | Meaning |
|---|---|---|---|
| sound | `howl` `howl_hp` `howl_late` `cascade` `cascade12` `prism` `prism_bp` `squelch`, or `off` | none | `howl`: a two-pole low-pass with a screaming resonance peak (`howl_hp` its high-pass, `howl_late` the variant that saturates late); `cascade`: a transistor ladder, 24 dB per octave (`cascade12` 12 dB); `prism`: a clean state-variable low-pass (`prism_bp` its band-pass); `squelch`: a diode ladder, the one for acid growls |
| `cut` | `20..20000` Hz | `1000` | where the filter starts to close |
| `res` | `0..15` | `0` | resonance, the ring at the cutoff |
| `env` | `0..15` | `0` | how far each note opens the filter above `cut`, 0 to 6 octaves (15 = 6) |
| `dec` | `1..5000` ms | `200` | how long that opening takes to fall back |
| `drive` | `0..15` | `0` | how hard the signal pushes into the filter (saturation) |
| `key` | `0..15` | `0` | key tracking: how much the cutoff follows the note's pitch, so higher notes open the filter more (`0` ignores pitch) |

- One filter per lane: its memory carries across the notes of the lane, so a note's tail rings through the next one. The
  envelope restarts at each new note. A slid note (`~`) continues the old note: the envelope is not restarted.
- A `section` takes the tune's `bass` word, `fallback` line and `filter` lines when it is made and may give its own; `filter lead off` in a
  section turns the tune's filter off there.
- A tune without these words sounds exactly as before.
- The console runs the filter scripts as Ember: native, on the audio thread, as machine code that the build made from the
  scripts (nothing is compiled when a cart starts, the first note is filtered); on the web as WebAssembly in an audio
  worklet. If a machine is too slow, the console drops to the unfiltered sound for a while rather than stutter, and the
  handheld (aarch64) filters one lane at once, in the order bass, lead, arp; a PC filters all three.
- `fallback WAVE [VOL]` (a line of its own, after the header; at most once per tune and section) says how the bass sounds
  while its filter is not running; the default is `triangle 10`, the bass as it was before filters. Without a filter the bass sounds so: a note that
  starts while the filter is not ready, after the safety cut, or on the web where there is no audio worklet. The switch
  happens at a note's start, never inside a note. A lead or an arpeggio without its filter plays its own wave, as before.
- Try them in the Music panel: it has a filter row for each lane, with presets.

### Shared Room Reverb, Bus Glue & Kick Ducking

Optional per-tune or per-section mix directives run on the **music bus only** (SFX bypass both `reverb_room` and `bus_glue`; tunes without these lines stay byte-identical):

- `reverb <size 0..15> <damp 0..15> <mix 0..15>` -- shared room reverb (`reverb_room.ember`). Default sends: `lead=5`, `bass=0`, `arp=4`, `pad=10`, `drums=2` (kick skips reverb).
- `send <lead|bass|arp|pad|drums> <0..15>` -- override one lane's reverb send.
- `glue <off|gentle|warm|punch> [mix 0..15]` -- music-bus glue compressor (`bus_glue.ember`, default `mix 15`; `off` allows kick ducking without compression).
- `duck <amount 0..15> [rel 20..500]` -- kick-triggered sidechain ducking (default release `140` ms).

Handheld (aarch64) runs both effects at Eco `Quality = 0` with idle skip and safety-cut bypass.

### Lane notation

Each bar has **16 steps** separated by `|` between bars (1 to 8 bars total, determined by `chords`).
Omitting a lane leaves it silent.

| Lane | Characters |
|---|---|
| `lead` | `0`-`9`, `a`-`e` trigger a note on that scale degree (`0` = root, `7` = octave up); `.` sustains; `~` is a sustain that slides into the next note (below); `-` rests |
| `bass` | `r` root, `t` third, `f` fifth, `o` octave of the current bar's chord; `.` sustains; `-` rests |
| `arp` | `2`, `3`, or `4` cycles the bar's chord notes every 2, 3, or 4 ticks until `-`; `.` continues |
| `drums` | bitmask `1` kick + `2` snare + `4` hi-hat (`3` = kick+snare, `5` = kick+hat, `6` = snare+hat, `7` = all); `.` rests |
| `pad` | `0`-`6` triad degree or `c` (follows bar chord); `.` holds; `-` rests (octave 3-4, 3-voice pool) |
| `chords` | one scale-degree digit `0..6` per bar (required; sets bar count) |

### Slides (`~`)

A `~` in the `lead` lane takes the place of one `.` and means "this note does not stop here: slide into the next one".
Write it as the **last step** of the note: a note, optionally some `.` holds, then `~`, and a note on the very next step.

```text
lead   0..~4...5..~7...
```

Here the `0` sounds for three steps and then glides up to the `4` without a new attack; the `5` slides into the `7`
the same way. The slide takes the `glide` time (default 60 ms, `glide 0` jumps straight to the new pitch, still without
re-attacking) and is smooth in pitch, so it sounds like one player bending the note. Rules:

- A `~` must follow a note and at most 14 of its holds (`music: lead: '~' must follow a note or its holds`), and a note
  must come right after it (`music: lead: '~' must come right before a note`). A note after `~` can itself end in `~`,
  which chains slides. At the end of a row the next note is the row's first step (the tune loops).
- A slide only continues the voice while it is still sounding (a note longer than 2 seconds is not slid out of); if it has
  ended, the slide starts a fresh note that glides in. The lead wave must stay the same.
- Only the `lead` lane slides; `bass`, `arp` and `drums` do not accept `~`.
- A varied lead bar (`vary`) keeps a `~` only where a note still follows it; elsewhere it becomes a plain hold.
- Records the cart sees are unchanged for tunes without `~`; a tune with `~` sends the lead's records with a few extra
  bits in the wave field (bits 3 to 21), which the Pocket's synths read and `console_run --audio` prints as they are.

```ember
// @tune slides begin  gen=0
fn tune_slides() {
    music(r"""tune slides tps 8 key D mode dorian lead triangle 9 glide 90
lead   0..~4...5..~7...|7..~5...4..~2...
bass   r.......f.......|r.......t.......
arp    ----------------|----------------
drums  ................|................
chords 04
    """);
}
// @tune slides end
```

**Rules to remember:**
- Call `tune_NAME()` when a scene starts and in `@on_reload`, **never** every tick inside `@on_tick`.
- Calling `music()` with the **same** tune name keeps the current playhead and applies updated rows;
  calling it with a **different** tune name restarts cleanly from step 0.
- A tune string can be up to 4,096 bytes. Invalid syntax logs one `music:` error line and leaves the
  current tune playing.

## 3. Procedural Variation (`vary`)

Add one or more `vary` lines inside a tune (or inside a `section`) to make loops evolve automatically
and optionally return to the written piano roll after a set number of bars:

```
vary LANE every X [for Y] [mode M] [seed S]
```

- `LANE`: `lead`, `bass`, `arp`, or `drums`.
- `every X`: trigger variation every `X` bars (`1..64`).
- `for Y`: stay varied for `Y` bars (`0..64`) before returning to the written piano roll (`0` or omitted = vary continuously).
- `mode M`: variation algorithm (`0..4`):
  - `scramble` (`0`): shuffles note order and rhythmic accents within the scale.
  - `motif` (`1`): transposes and echoes melodic phrases by scale steps.
  - `ornament` (`2`): adds neighbor tones, passing notes, and grace hits.
  - `fill` (`3`): turns end-of-phrase bars into energetic drum fills or bass runs.
  - `drift` (`4`): gently shifts arpeggio/melody contour for ambient movement.
- `seed S`: deterministic seed (`0..9999`) so every run hears the same crafted variations.

```ember
fn tune_cavern() {
    music(r"""tune cavern tps 8 key E mode dorian lead triangle 7
lead   0...2.4.6...4.2.|3...4.6.4...----|7...6.4.3...2.0.|2...4.3.0...----
bass   r.......f...o.--|r.......t...f.--|r.......o...f.--|r...f...r...----
arp    3...----3...----|3...----2...----|4...----3...----|3...------------
drums  5...4.2.1...4.2.|5...4.2.1.1.4.2.|5.4.4.2.1...4.2.|5...4.2.1.2.62..
chords 0354
vary lead every 4 for 2 mode motif seed 4201
vary drums every 4 for 1 mode fill seed 4219
    """);
}
```

You can also toggle or override variation at runtime with `music_vary(lane, every, for_bars, mode_seed)`:
- `every = 0` disables variation on that lane (`0=lead`, `1=bass`, `2=arp`, `3=drums`).
- `every = -1` clears the runtime override and restores the tune's written `vary` directive.
- `mode_seed` is `0..4` for mode alone, or `((seed + 1) << 3) | mode` to set both seed and mode.

## 4. Multi-Section Tunes (`section` and `order`)

Instead of writing separate tunes that restart abruptly when gameplay intensity changes, define up to **4
named alternate sections** inside a single tune. Any lane or `chords` omitted from a section inherits
automatically from `main` (along with its `vary` rules).

```ember
fn tune_journey() {
    music(r"""tune journey tps 8 key D mode dorian lead pulse 7
lead   0...2.4.6...4.2.|3...4.6.4...----
bass   r.......f...o.--|r.......t...f.--
arp    3...----3...----|3...----2...----
drums  1...4...2...4...|1...4...2...4.1.
chords 03
section storm tps 6 key D mode phrygian lead saw 7
lead   0.1.3.4.7.4.3.1.|4.3.1.0.1.3.4.--
drums  5.4.2.4.5.1.2.4.|5.1.2.4.3.2.624.
chords 01
order main:4 storm:2
    """);
}
```

- `section NAME [tps N] [key K] [mode M] [lead W V]` defines an alternate section (lowercase name up to 16 chars, not `"main"`).
- `order SEC[:BARS] ...` arranges sections automatically on bar boundaries (e.g. 4 bars of `main`, then 2 bars of `storm`, repeating).
- Calling `music_section("storm", 1)` pins playback to `"storm"` starting cleanly on the **next bar boundary** (`quantized = 1`), or switches immediately keeping the current step phase (`quantized = 0`).
- Calling `music_section("", 1)` returns control to the tune's `order` schedule.

## 5. Runtime Game-State Control

Every dynamic music native applies live without restarting the beat. All runtime overrides reset cleanly
when you start a different tune with `music()` or call `music_stop()`.

| Native | Purpose |
|---|---|
| `music_lane(lane, vol)` | Set volume `0..15` on lane `0` (lead), `1` (bass), `2` (arp), `3` (drums), `4` (pad), or `-1` (all). Pass `vol = -1` to reset to `15`. |
| `music_filter(lane, cut, res)` | Move the filter of lane `0` (lead), `1` (bass), `2` (arp) or `-1` (all) to cutoff `cut` `20..20000` Hz and resonance `res` `0..15`. The tune's own sound, envelope, drive and key tracking stay; a lane with no filter gets a plain `howl`. It holds across sections, and each section keeps its own sound and envelope under it. `(lane, 0, 0)` turns the lane's filter off; a negative `cut` gives the lane back to the tune's `filter` line. It is cheap: move the cutoff with the speed of a car or the height of a boss, not per frame. |
| `music_tempo(tps)` | Override ticks-per-step (`2..30`) live; `0` restores the section's default `tps`. |
| `music_transpose(semi, mode)` | Transpose live by `-24..24` semitones and optionally remap scale to `mode` `0..7` (`-1` keeps the tune's mode). |
| `music_vary(lane, every, for_bars, mode_seed)` | Enable, change, disable (`every = 0`), or restore (`every = -1`) procedural variation on a lane. |
| `music_section(name, quantized) -> i64` | Switch to `"main"` or a named section (`""` resumes `order`). `quantized != 0` waits for the next bar; returns `1` if found. |
| `music_queue(tune) -> i64` | Queue another full tune string to begin seamlessly on the next bar boundary (`1` if parsed). |
| `music_cue(tune, quantized) -> i64` | Play a one-shot stinger tune (immediately or on next bar) and automatically resume the main tune afterward. |
| `music_duck(ms)` | Temporarily silence `arp` and `drums` for `ms` milliseconds (`0..10000`) so a dramatic SFX stands out. |
| `music_volume(v)` | Master music volume `0..15` (does not affect `voice`/`tone`/`beep`). |
| `music_pause(on)` | Freeze (`1`) or resume (`0`) playback in place. |
| `music_pos() -> i64` | Current step index (`0 .. bars*16 - 1`), or `-1` when stopped. |

### Recipe: Stormy area, slow motion, and danger mixing

```ember
fn apply_music_state(in_storm: bool, slow_mo: bool, danger: bool) {
    if (in_storm) {
        music_section("storm", 1);
        music_transpose(0, 2);      // shift scale to phrygian
    } else {
        music_section("main", 1);
        music_transpose(0, -1);     // restore tune mode
    }

    if (slow_mo) {
        music_tempo(12);            // stretch tempo during slow motion
    } else {
        music_tempo(0);             // restore default section tempo
    }

    if (danger) {
        music_lane(2, 15);          // swell arpeggio at high danger
        music_lane(3, 15);          // full drums
    } else {
        music_lane(2, 9);           // calmer arpeggio
        music_lane(3, 12);
    }
}
```

### Recipe: Bar-quantized victory stinger (`music_cue`)

```ember
fn play_level_clear_stinger() {
    music_cue(r"""tune fanfare tps 6 key C mode major lead pulse 9
lead   0.2.4.7.9...----|
bass   r...f...o...----|
chords 0
    """, 1);
}
```

## 6. Best Practices for Smooth Groove

- **Save `music_duck()` for big moments** (game over, boss defeat, dramatic hits). Calling `music_duck()` on
  frequent gameplay actions like jumping, collecting coins, or turning corners mutes the drums and makes
  the groove feel like it skipped a beat. Use a short crisp `tone()` without ducking instead.
- **Avoid calling `music()` inside `@on_tick` every frame.** Track your active scene/tier in a global and
  only call `tune_*()`, `music_section()`, or `music_tempo()` when state actually changes.
- **Use `music_section(..., 1)` for gameplay transitions.** Switching sections on bar boundaries keeps the
  beat locked when moving between calm exploration, stormy zones, and boss arenas.
- **One tune for each region, and nobody hears a cut.** Let the tunes share their notes (a major scale begun on another of
  its notes is another mode). At a border lower the lanes with `music_lane` a step at a time, `music_queue` the next tune,
  which begins at a bar line, and raise the lanes again. The volumes of the lanes stay when a queued tune begins; `music()`
  would put them back and start at once. A section without drums is the same tune at night: `music_section(name, 0)` goes
  over to it from the step one is at (`console/carts/cairnlight/long_voices.ember` does all of it).
- **Use the Web IDE Music panel** to audition piano rolls, test `vary` and section switches live, re-roll
  individual unlocked lanes, transpose/re-target mood onto existing rolls, and insert clean `@tune` blocks.
- **Slide the lead instead of stepping it.** In the Music panel pick the **Slide** tool (key `4`), click the note you
  want to arrive at, and the step before it becomes a `~`; click again to take it off. The roll draws a line from a
  slid note to the next, and the **Glide ms** field sets how long the glide takes. Use it for a few phrase ends or
  leaps, not every note: a lead that slides everywhere sounds smeared.
