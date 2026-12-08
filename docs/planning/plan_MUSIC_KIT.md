# plan_MUSIC_KIT: the Music tool, a procedural chiptune kit for Ember Pocket

Status: implementation spec, 2026-12-08. This document is **the contract** for the music-kit worker (called MK
below) and the integrator I. It builds on `docs/planning/plan_RETRO_CONSOLE.md` (**RC**) and
`docs/planning/plan_CART2_LIFESIM.md` (**CART2**). "RC 2.8" means section 2.8 of RC; plain numbers such as "2.3"
mean sections of this plan. Every RC and CART2 rule stays in force unless a section here changes it.

**The request.** The user asked to research ways of procedurally generating chiptunes in a given key, so the
page's game-editor tools gain a music-making kit for background music. The kit must have a very simple way to
add music to game code, and it must use no audio files. (The same message asked for a sprite editor for the
palette system; that is `docs/planning/plan_SPRITE_EDITOR.md`, written separately. Section 6 covers the seams
between the two plans.)

Paths written `$SCRATCH/...` or `$SESSION_FIXKIT/...` are the author's local scratch folders, which are
not in the repository: set SCRATCH and SESSION_FIXKIT, or write the literal paths, before running a
block that uses them.

Repo root (`REPO/` below): the root of this repository
(branch `claude/wasm-retro-console`). **Nobody commits, pushes, switches branches or runs `git stash`,
`git checkout`, `git reset` or `git clean`.** **HARD RULE: never run `arch -x86_64` or any x86_64 binary.**
`node` and `python3` are in `/opt/homebrew/bin` (run python with `-I`); macOS has no `timeout` command.

**Start condition.** The page's editor files (`web/console/editor.js`, `app.js`, `index.html`, `console.css`,
the `ide_*.js` parts) and `tools/check_console_web.sh` are being changed by CART2 right now. MK's wave 0
(scratch only) may start at once. Wave 1, the repo edits, starts only after CART2's integration (CART2 section
6, wave 2) has landed (section 6 of this plan).

**Scratch layout.** `W = $SCRATCH/musickit`. MK writes only
`W/mk_work/`. The prototype files in `W` are read-only evidence. Shell variables do not survive between Bash
calls, so write the literal paths in every command.

**Evidence (read-only; it may vanish on a reboot, so nothing load-bearing lives only there).**

- `W/music_demo.ember`, `W/compose.mjs`, `W/verify.mjs`, `W/verify_lib.mjs`, `W/render_wav.mjs`: the first
  prototype. It has an in-cart generator (`music_start` / `music_tick`) and a 64-char-per-row text player, and
  a node composer whose events matched the cart's exactly for four pieces. `W/out/*.wav` are listening aids
  only; they are never shipped and never committed.
- `W/review/player_tw.ember`: **the player pinned in 2.3**, byte for byte (4,442 bytes, 125 lines, ASCII,
  FNV-1a 32 `0xa7e7be71`). It measures row length with the `textw` native (2.3).
- `W/plan_probe/player_v1.ember`: the first draft of the player (4,405 bytes, 125 lines), which counted row
  length with a `for (c in v)` loop. It is superseded (section 12, review item 4) and kept only as the "first
  draft" rows of the measured table.
- `W/plan_probe/twin.mjs`: a JS twin of the first draft. It builds a cart with three tunes and a 1,200-tick script
  (tune switches, a second tune call in the same frame, `music_sfx` ducking, `music_volume` 6 / 0 / 15, a
  deliberately malformed tune with short rows, junk characters, a bad chord, an out-of-range key and mode and
  `tps` 1). It runs the cart through a copy of the committed module, reads every audio record through the ABI,
  and compares them with the twin's events. Result: **605 events, identical, no trap.** `W/review/twin_tw.mjs`
  is the same script on the pinned player: 605 of 605.
- `W/planner_rev/twin_rev.mjs`: the twin as pinned in 2.3 and 2.6 (row length = the longest run without a
  newline; the native clamps on every event, wave included), on the pinned player, 1,800 ticks at text scale 3.
  It adds tune C with lead wave 7 and volume 40, and tune D with lead wave -1 and `\n` escapes inside every row.
  Result: **794 of 794 events identical, no trap.** `W/planner_rev/sizes.py` (tune block sizes) and
  `W/planner_rev/golden.py` (the 5.1 golden table, with its coverage asserts) are the other planning scripts.
- `W/plan_probe/measure.mjs`, `conc.mjs`: units per tick, events per tick and voice concurrency in the
  `audio.js` model. `W/plan_probe/cost_a.ember`, `cost_b.ember`, `swap_b4.ember`: the budget and hot-swap
  carts. `W/plan_probe/shape.ember`: the exact printed block of 2.2, with comments, compiled and played.
  `W/plan_probe/timing.cjs`, `lean_a.ember`, `lean_b.ember`: wall time per tick on copies of both committed
  modules (`W/plan_probe/mods/`), first draft vs lean player; `measure.mjs` on the same two carts gives the lean
  player's units. `W/review/tw_a.ember`, `tw_b.ember`: the budget carts on the pinned player.
- Runner used for every number: `W/console_run` (arm64 Release build, a copy of the published CLI). MK's own
  checks use the published runner itself (5.3).

**Measured while planning** (arm64 `console_run` and node on a copy of the committed wasm EH module; unit
counts are exact and the same on both modules). Tune A: 4 bars, A aeolian, tense, 7 ticks per step, arpeggio
in bars 1 and 3. Tune B: 8 bars, G major pentatonic, 6 ticks per step, arpeggio at 2 ticks, hand-written fills.
Each runs 3,600 ticks with an `@on_tick` that does nothing else.

| What | Result |
|---|---|
| **Pinned player (2.3, `textw` row length)** + tune A | avg 399, p50 209, max 2,001 units/tick; `@entry` 3; max 5 events in one tick; max 5 voices sounding |
| **Pinned player** + tune B | avg 495, p50 242, max 2,421 units/tick; max 4 events/tick; max 6 voices (back-to-back snare fills at 6 ticks per step; the 2.9 voice pass prevents this in generated tunes) |
| First draft (`for (c in v)` row counting), same tunes | A: avg 613, max 3,495; B: avg 1,013, max 5,525; event streams identical to the pinned player's (1,337 and 2,013 events) |
| The "lean" player (`W/plan_probe/lean_a.ember`, `lean_b.ember`): the first draft's shape with the bar count passed as an argument, and with no row-length check, no clamps, no 2,000 ms cap and no `music_volume` scaling | tune A: avg 315, p50 197, max 1,388; tune B: avg 385, p50 230, max 1,808; event streams identical to the pinned player's. It traps on a short row (`@on_tick: bounds check: index out of range`, tune C). Its saving over the pinned player (about 85 units on A, 110 on B) is an upper bound on what the row check costs, since the clamps and volume scaling are missing too |
| Hot swap from tune B (8 bars) to the same tune cut to 4 bars, at tick 500 (step 83 of 128) | no trap; `kept=11 added=0 reset=0`; playback wraps to step 0 |
| JS twin vs cart | 605 of 605 events identical on the 1,200-tick script (first draft and pinned player); **794 of 794** on `W/planner_rev/twin_rev.mjs` (pinned player, text scale 3, out-of-range lead wave and volume, `\n` inside rows) |
| First prototype (in-cart generator, arrays) | generation at `@entry` 52,978 to 56,808 units; +60 to 110 units/tick average; a regeneration tick about +52,000 |
| Wall time, node 26, warm minimum of 3 runs, load average about 5 (machine shared with other agents: treat as +-2x) | **pinned player, wasm2js: tune A mean 0.038 ms/tick (p99 0.25), tune B 0.044 (p99 0.27)**; wasm EH (one run): 0.017 (p99 0.13) and 0.023 (p99 0.22). First draft, wasm2js: 0.11 (p99 0.84) and 0.23 (p99 1.84). Worst single ticks ranged from 0.6 to 128 ms in the same runs: machine noise, so the worst tick is information only (2.5). An empty cart: 0.001 / 0.002 ms |
| The same tunes on the lean player | wasm EH 0.012 to 0.013 ms mean; wasm2js 0.027 to 0.032 ms mean (p99 0.17 to 0.28). `for (c in v)` was the slow part of the first draft on wasm2js (about 170 to 200 ns per unit there, against about 14 for LAST EMBER, the same slice slowdown CART2 recorded); `textw` removes it |
| Sizes | player 4,442 bytes; a tune block as printed by 2.2 (comments included): 1 bar 458 bytes, 2 bars 528, 4 bars 666, 8 bars 942; the longest possible 8-bar block (24-char name, id 999, seed 999999, roll counters 999, the longest key, mode and wave names) about 1,060 |
| Ember facts found | forward references to functions defined later compile; a 9-parameter call with 5 `u8[]` slices works; string literals pass straight to `u8[]` params; `slice_length()` is **not** available on the console (no array natives); `for (c in v)` works and costs about 6 units per element; `textw(v)` returns `s * (4n - 1)` for an `n`-byte row without a newline at text scale `s` and charges about `n / 4` units; a string literal cannot initialise a fixed `u8[N]` (no compile-time length check) |

---

## 0. Contents

1. Overview: what ships, architecture, originality and source rules, decisions, research summary
2. Pinned interfaces: constants, the tune block, the player (source pinned), the creator API and cart rules,
   budgets, the JS surfaces, the app.js host hook, insert and round-trip rules, the generator, moods and
   presets, DOM/CSS/keys/XSS, deltas to the RC and CART2 specs (2.12)
3. Files and ownership
4. Work spec: sequence, the tool UI, audition, manual edits, docs, done-when
5. Test plan
6. Sequencing and coordination (HOMEFIRE, the sprite editor)
7. Risks and mitigations
8. Pre-decided contingencies
9. Deferred
10. Decisions for the user
11. Results (filled in at integration)
12. Review notes

---

## 1. Overview

### 1.1 What ships

- **The Music tool**: a new **Music** panel in the page, under the editor (next to Log and Docs). A creator picks
  a preset or a key, mode, mood, tempo and length. **Generate** writes a short looping tune (lead, bass,
  arpeggio, noise drums) from a seed. **Play** auditions it through the page's own synth (`audio.js`), so it
  sounds exactly as it will in the game. The creator can re-roll one lane, change chords per bar, place and
  erase notes on a small piano roll, or edit the lane text directly. **Insert into code** writes the tune into
  the cart as plain ember text. On the first insert it also adds the player and, if the box is ticked, the call
  from `@on_tick`. The whole insert is **one undo step**. Tunes already in the cart are listed and can be
  opened back into the tool, edited and updated in place.
- **The kit in the cart**: a fixed ember **player** of about 4.4 KB (2.3) plus one small **tune block** per tune
  (2.2). The creator's whole integration is one line per frame:

  ```ember
  @on_tick
  fn tick() {
      tune_town();     // plays the tune "town"; call it every frame
      ...
  }
  ```

  Optional extras: `music_volume(v)`, `music_quiet(ticks)` and `music_sfx(wave, f0, f1, ms, vol)` (2.4).
- **No audio files anywhere.** A tune is four short strings and a few numbers in the cart source. The player
  turns them into `voice`/`tone` calls at run time. The page synthesises every sound with WebAudio
  oscillators and noise (RC 4.B.12).
- **Docs**: a "Background music" subsection in the creator guide (4.5) and the regenerated docs embed.
- **Tests**: `console/tests/music_kit_test.cjs` (pure generator, format, parser and insert tests, plus
  event-for-event checks of the JS twin against the real player on both committed modules), wired into
  `tools/check_console_web.sh`.

No new natives, no core, interpreter or `audio.js` change, no module rebuild, and no change to a shipped cart
(10, decision 2).

### 1.2 Architecture

```
 web/console/  (page)                                           the cart (ember text, any cart)
 +----------------------------------------------------------+   +-----------------------------------------+
 | index.html  + <details id="musicPanel"> (empty body)      |   | @on_tick fn tick() { tune_town(); ... } |
 | app.js      + lazy load on first open; host object (2.7) |   |                                         |
 | console.css + .mk-* styles (tokens only)                  |   | // @tune town begin ... end   (2.2)     |
 | music_kit.js  (lazy, pure: EP.Music)                      |   |   fn tune_town() { mu_wait; mu_play }  |
 |   generate / reroll / revoice / print / parse /           |   |                                         |
 |   findBlocks / planInsert / PLAYER text / JS twin /       |-->| // music kit player v1 begin ... end    |
 |   voices                                                  |   |   (2.3: mu_wait, mu_play, music_*)      |
 | ide_music.js  (lazy, UI: EP.MusicUI.mount)                |   +-----------------------------------------+
 |   panel DOM, roll canvas, audition loop --> audio.play()  |          |  voice()/tone() events
 |   Insert --> editor.ext.apply(..., 'music')  (1 undo)     |          v
 | audio.js (unchanged), editor.js (unchanged)               |   RC 2.8 queue -> app.js drainAudio -> audio.js
 +----------------------------------------------------------+
 console/tests/music_kit_test.cjs (node)   tools/check_console_web.sh (+1 line)   guide 7 (+subsection)
```

The audition path and the cart path end in the same `audio.play(Int32Array)` call with the same records. The
JS twin (in `music_kit.js`) and the ember player (2.3) produce identical event streams; that equality is the
first test (5.2).

### 1.3 Originality and source rules (binding)

- **Ideas only.** No code, data tables, melodies or patterns are copied from any source in 1.5. Every table in
  this plan (scales, chord loops, rhythm and bass templates, drum masks) was written for this project, either
  derived from public music theory (equal temperament, the church modes) or by hand in the prototype. No
  existing song or tune is reproduced. Presets and moods have our own names.
- **No commercial console or game names or marks** in the product: not in `music_kit.js`, `ide_music.js`, the
  CSS, `index.html`, the guide, test names or the generated code. Section 1.5 of this plan may name other
  tools as research references. Say "chiptune", "8-bit style", "noise drums" and "arpeggio", never a console
  brand.
- **Private-source rule** (CART2 1.4) applies unchanged: the private editor product is never named, and
  nothing from it is ported. This plan needs nothing from it.
- Files are **ASCII only** (RC 4.B.1 `tr` check).

### 1.4 Decisions (one line of why each)

| Topic | Decision | Why |
|---|---|---|
| Where generation runs | in the page (JS), at edit time; the cart holds only the result as text | the cart stays small and cheap (no 53k-unit generation, no 8 KB generator); the tune is visible and editable code |
| Tune storage | one tune block per tune: four step rows (lead, bass, arpeggio, drums) as string literals, one char per 16th-note step, `\|` between bars, plus a chord string and four numbers (2.2) | tracker-like and readable; no parser in the cart; one position = one step; edits are plain text |
| Notes | scale degrees, not pitches; key and mode are two numbers in the call | always in key; "same tune in minor" or a transpose is one number |
| Grid | 16 steps per bar, 4/4, bars 1, 2, 4 or 8 | one fixed grid keeps the player and the text simple; 3/4 and swing deferred (9) |
| Tempo | `tps` = ticks per 16th step; bpm = 900 / tps; the tool offers 5..16 | the console has only the 60 Hz tick (RC 2.12); integers only |
| Integration | `tune_<name>();` once per frame; switching = calling another tune; pausing = not calling | the simplest thing a creator can type; no ids or handles in creator code |
| Player robustness | the player measures every row's length with the `textw` native on each step and treats reads past the end as rests; all numbers are clamped | a hand-edited or damaged tune can never trap the game; it costs at most about 85 more units per tick on average than the lean player on the 4-bar tune (399 against 315) and 110 on the 8-bar tune (495 against 385), and the lean player also leaves out the clamps and volume scaling; it runs at about 0.04 ms per tick on wasm2js (the measured table at the top) |
| Voice budget | music keeps <= 5 of the 8 synth voices sounding; drums and arpeggio duck during `music_sfx` | `audio.js` steals the oldest voice with no priority; 3 free voices keep sound effects whole |
| Audition | the JS twin steps at 60 Hz in the page and feeds `audio.play`; the console is paused while auditioning | what you hear is what the cart plays; the game's own sounds do not mix in |
| Insert | one `ext.apply(..., 'music')` covering one contiguous range; the player goes right after the new tune when missing | one undo step (CART2 4.E.3); a small diff range keeps the highlighter fast |
| Page loading | `music_kit.js` and `ide_music.js` are lazy, loaded on the first open of the Music panel | zero boot cost (CART2 2.14 "Boot" row) |
| Player in the cart | pinned source text (2.3), versioned by its marker line; the tool upgrades it only on request | the twin must match a known player; carts keep working if the tool changes later |
| In-cart generator | not shipped in v1 (10, decision 1) | the prototype exists and works; it is 8 KB and 53k units per generation, and most carts want one fixed tune |
| Audio files, WAV export | none, never | the user's requirement |

### 1.5 Research summary and what we port

Licences marked "fetched" were checked on the project page on 2026-12-08 during this planning pass. The two
paper rows from Fernandez and Vico and from Voss and Clarke were added in the follow-up pass (section 12, F9),
and their citations were checked by fetch on the same day. The others are as reported by the research pass and
were not re-fetched. Wikipedia text is CC BY-SA. We cite it and port only facts and ideas; no text is copied.
Papers are read only.

| Source | Licence | What it says | What we port (idea only) |
|---|---|---|---|
| https://en.wikipedia.org/wiki/Equal_temperament | CC BY-SA | f(n) = 440 * 2^((n-69)/12) | a 12-entry octave table times 16, shifted by octave: `hz(m) = ((T[m%12] << (m/12)) + 64) >> 7`; integers only (2.3) |
| https://en.wikipedia.org/wiki/Mode_(music) | CC BY-SA | step patterns of the seven modes; mood labels are convention | six modes as semitone tables (Locrian left out as unstable for loops); mood mapping is our own taste (2.10) |
| https://en.wikipedia.org/wiki/Pentatonic_scale | CC BY-SA | major 2-2-3-2-3, minor 3-2-2-3-2; no semitone clashes | two pentatonic "modes": the parent scale with two melody degrees masked out; the safest choice for calm tunes |
| https://en.wikipedia.org/wiki/Chord_progression | CC BY-SA | very common loops (I-V-vi-IV, I-vi-IV-V, i-VI-III-VII, and others) | chord loops as scale degrees, two per mood and per major/minor quality (2.9 table) |
| Rochester ECE 477 report (https://hajim.rochester.edu/ece/sites/zduan/teaching/ece477/projects/2019/MichaelFinley_GavinBaker_MelodyGeneration_FinalReport.pdf) and https://arxiv.org/pdf/1812.04186 | report: none stated; paper: read only | rule-based chords start on I; Markov melodies lack long-term structure | phrase plans (A B A C) with motif repetition on top of a random walk |
| Cornell ECE 4760 PIC32 Markov melody (https://people.ece.cornell.edu/land/courses/ece4760/FinalProjects/s2021/wrs225_rk524_rs872/wrs225_rk524_rs872/FinalWebsiteWriting.html) | none stated | small integer transition tables run on a microcontroller | considered; v1 uses a weighted interval walk instead (simpler, same cost class); Markov tables are a possible v2 |
| https://arxiv.org/pdf/2512.12834, https://arxiv.org/pdf/1907.01154 | papers, read only | rule-based game music is easy to control; a "drunk contour" walk with a step size and range; chord tones weighted | bounded degree walk (-2..+2) with chord-tone snapping on strong beats |
| J. D. Fernandez and F. Vico, "AI Methods in Algorithmic Composition: A Comprehensive Survey", Journal of Artificial Intelligence Research 48 (2013), pp. 513-582, https://doi.org/10.1613/jair.3908 (also https://arxiv.org/abs/1402.0585) | paper, read only | a survey of the main families: grammars, rule-based systems, Markov and other probabilistic models, neural networks, constraint programming and evolutionary methods | context only. v1 keeps hand-written rules because they are small, deterministic, run in JS at edit time and can be pinned by golden hashes (2.9). Learned and evolutionary methods need training data or a fitness loop, so v1 does not use them |
| R. F. Voss and J. Clarke, "'1/f noise' in music: Music from 1/f noise", Journal of the Acoustical Society of America 63(1), pp. 258-263 (1978), https://doi.org/10.1121/1.381721; the generator that sums several random sources updated at halving rates (the Voss-McCartney algorithm) is described at https://en.wikipedia.org/wiki/Pink_noise | paper, read only; Wikipedia CC BY-SA | pitch and loudness in music fluctuate roughly as 1/f noise; tunes driven by a 1/f source were judged more pleasing than tunes from white noise (too random) or 1/f^2 noise (too correlated) | not used in v1: a 1- to 8-bar loop gets its shape from the phrase plan (A B A C) and chord snapping, and a bounded walk is simpler to pin with golden hashes. A 1/f degree source is a candidate for a later melody engine (9) |
| https://www.nesdev.org/wiki/Arpeggio and a forum note (https://nesdev.nes.science/f6/t16517.xhtml) | none stated | a chip arpeggio cycles 2 to 4 pitches at the frame rate; stepping every 2 frames sounds cleaner; muddy below middle C | arpeggio lane: chord tones at 2, 3 or 4 ticks per note, in the lead octave, short non-overlapping notes |
| https://www.nesdev.org/wiki/APU_Noise | none stated | LFSR noise with period settings; drums are general practice | kick = triangle sweep 140 to 45 Hz (noise at low Hz is weak, found in the prototype), snare = noise 1400 to 500 Hz, hat = noise 9000 Hz 25 ms |
| https://en.wikipedia.org/wiki/Linear-feedback_shift_register, https://en.wikipedia.org/wiki/Xorshift | CC BY-SA | xorshift32 `x^=x<<13; x^=x>>17; x^=x<<5`, non-zero state | the generator's PRNG (JS, masked to 32 bits) |
| https://en.wikipedia.org/wiki/Euclidean_rhythm (G. T. Toussaint, BRIDGES 2005, pp. 47-56) | CC BY-SA / paper | spread k hits over n steps as evenly as possible; Bresenham gives the same | hat patterns: step s is a hit when `(s*k) % 16 < k` |
| https://en.wikipedia.org/wiki/Swing_(jazz_performance_style) | CC BY-SA | swing ratios | deferred (9): alternate step lengths in ticks |
| https://en.wikipedia.org/wiki/Music_Macro_Language | CC BY-SA | one text string per voice, note letters, lengths, octaves | considered and rejected for the cart (it needs a parser and costs units every note); fixed per-step rows need none |
| https://en.wikipedia.org/wiki/Music_tracker | CC BY-SA | patterns of parallel tracks with fixed rows; an order list | the per-step row layout; an order list of patterns is deferred (9) |
| BeepBox, https://github.com/johnnesky/beepbox | MIT (fetched) | a browser sketching tool that keeps the whole song as compact text in the URL; synth, editor and player are separate folders | a song as short copyable text; the pure kit (`music_kit.js`) separate from the UI (`ide_music.js`) |
| jsfxr, https://github.com/chr15m/jsfxr | Unlicense (fetched) | a browser sound-effect generator with presets | deferred "SFX maker" tool (9) |
| Pently, https://github.com/pinobatch/pently | zlib (fetched) | a small music engine whose scores are edited as files and rebuilt | reference for a text-first music workflow |
| Furnace, https://github.com/tildearrow/furnace | GPLv2 or later / GPLv3 (fetched) | a large multi-system tracker | reference only; nothing ported |
| Sonic Pi, https://github.com/sonic-pi-net/sonic-pi | AGPL-3.0 (fetched) | live-coded music | reference only; nothing ported |
| TIC-80, https://github.com/nesbox/TIC-80 | MIT (as reported by the sprite research) | an open fantasy console with built-in code, sprite, map, sfx and music editors in one tool | confirms the "editors inside the page" shape; nothing ported |

The search found little written about procedural chiptune specifically. The melody and drum rules in 2.9 are
general practice, tuned by measurement in the prototype, and they still need a listening review by the user
(7, risk 1).

---

## 2. Pinned interfaces

### 2.1 Constants

| Name | Value |
|---|---|
| Steps per bar | 16 (16th notes, 4/4) |
| Bars per tune | tool: 1, 2, 4 or 8; parser and player accept 1..8 |
| Row length | `bars * 17 - 1` characters, with `\|` at offsets 16, 33, 50, ... |
| Ticks per step `tps` | tool: 5..16 (bpm = 900 / tps: 5 = 180, 6 = 150, 7 = 129, 8 = 113, 9 = 100, 10 = 90, 12 = 75, 16 = 56); the player clamps to 2..30 |
| Key | 0..11 = C, C#, D, D#, E, F, F#, G, G#, A, A#, B |
| Mode | 0 ionian (major), 1 dorian, 2 phrygian, 3 lydian, 4 mixolydian, 5 aeolian (minor), 6 major pentatonic, 7 minor pentatonic |
| Lead wave / volume | 0 square, 1 pulse, 2 triangle, 3 saw; volume 1..15 |
| Tune id | 1..999, unique per cart (the tool assigns the smallest unused) |
| Seed | 0..999999 (so `seed * 2654435` stays below 2^53 and JS arithmetic is exact before the 32-bit mask) |
| Re-roll counters | 0..999 each; the tool wraps 999 to 0 |
| Tune name | `^[a-z][a-z0-9_]{0,23}$`; the function is `tune_<name>` |
| Music voice budget | at most **5** voices sounding at once in the `audio.js` model (2.5) |
| Music events | at most 6 in one tick (lead, bass, arpeggio, kick, snare, hat) |
| Longest note | 16 steps and 2,000 ms (whichever is shorter) |
| Generator version | `gen=1` (written into every tune header) |
| Player version | `v1` (in the player's marker lines) |
| Reserved cart names | `MU_SC`, `MU_HZ`, every `mu_*`, `music_volume`, `music_quiet`, `music_sfx`, every `tune_*` that is not inside a tune block |

### 2.2 The tune block (pinned format; printed by `EP.Music.print`, read by `EP.Music.parse`)

Exact printed form (LF line endings, 4-space indent, ASCII). Compiled and played as `W/plan_probe/shape_dot.ember`
(its events are identical to `shape.ember`, which writes `0` for empty drum steps):

```ember
// @tune town begin  gen=1 mood=tense seed=777 rolls=0.0.0.0.0
// A aeolian, 129 bpm, 4 bars, lead saw vol 5. Call tune_town(); once per frame.
fn tune_town() {
    if (mu_wait(1, 7)) { return; }
    mu_play(
        "7...7.9.b...b.9.|2...2...2.3.5...|8...8.a.a...a.8.|4...4...4.5.6...",   // lead
        "r..r..r.r..r..o.|r..r..r.r..r..o.|r..r..r.r..r..o.|r..r..r.r..r..o.",   // bass
        "3...............|-...............|3...............|-...............",   // arpeggio
        "5..524141.4.6.4.|5..52414114.6.4.|5..524141.4.6.4.|5..52414114.6.62",   // drums
        "0564", 9, 5, 3, 5);   // chords, key, mode, lead wave, lead volume
}
// @tune town end
```

The example shows the format only. Its rows are a fixed probe tune (tune A of the measured table, with `.` for
empty drum steps), not output of the 2.9 generator, and its header fields are illustrative. A generated tense
tune has no arpeggio (2.9) and walks the bass back in its last bar, so `generate` with these header fields
cannot give these rows. Header fields never change playback (below), so the block parses and plays as shown.

- **Line 1**: `// @tune <name> begin` then two spaces and `gen=<n> mood=<word> seed=<int> rolls=<a.b.c.d.e>`
  (the five per-lane re-roll counters of 2.9, in lane order lead, bass, arpeggio, drums, chords). These fields
  are information for "regenerate a variation". They never change playback. A missing, unreadable or
  out-of-range field (2.1 ranges) takes its default (`mood=calm seed=1 rolls=0.0.0.0.0`).
- **Line 2**: a human summary, rewritten on every print; the parser ignores it. Its exact template (it is
  inside the golden `print()` hashes) is
  `// <KEY> <MODE>, <BPM> bpm, <BARS> <bar|bars>, lead <WAVE> vol <LV>. Call tune_<name>(); once per frame.`
  with `KEY` from `C C# D D# E F F# G G# A A# B`, `MODE` from `ionian dorian phrygian lydian mixolydian aeolian`,
  `major pentatonic`, `minor pentatonic` (mode 0..7), `BPM = Math.round(900 / tps)`, the word `bar` when `BARS`
  is 1 and `bars` otherwise, and `WAVE` from `square pulse triangle saw` (lead wave 0..3).
- `mu_wait(<id>, <tps>)`, then `mu_play(` with five string literals and four integers, in this order: lead,
  bass, arpeggio, drums, chords, key, mode, lead wave, lead volume. Line comments after an argument are allowed
  and ignored. `print` writes plain decimal integers; `parse` accepts `-?[0-9]+` for every integer (the id and
  `tps` too), so a hand-edited `-1` still opens and `validate` flags it.
- Last line: `// @tune <name> end`.

Row characters (anything else plays as "nothing new on this step" in the player and is flagged by the tool):

| Row | Characters |
|---|---|
| lead | `0`-`9`, `a`-`e`: scale degree 0..14 (0 = the tonic of the lead octave, 7 = one octave up) starts a note; `.` holds the previous note (or keeps a rest silent); `-` rest (ends a held note) |
| bass | `r` root, `t` third, `f` fifth, `o` octave of the **bar's chord**; `.` hold; `-` rest |
| arpeggio | `2`, `3`, `4`: arpeggio on, one chord tone every 2, 3 or 4 ticks, from this step until a `-`; `-` off; `.` no change |
| drums | `1`-`7`: bits, 1 kick, 2 snare, 4 hat (so `5` = kick + hat); `.` or `0` nothing |
| chords | one digit per bar, `0`-`6`: the scale degree the bar's triad is built on (0 = I or i, 4 = V or v, 5 = vi or VI, ...) |

`|` sits only at offsets 16, 33, ... and is skipped by holds. The printer writes `.` (not `0`) for an empty
drum step. The parser accepts both.

### 2.3 The player (pinned source; inserted by the tool, byte for byte `EP.Music.PLAYER`)

```ember
// ======== music kit player v1 begin (added by the Music tool; do not edit) ========
const MU_SC: u8[56] = [0, 2, 4, 5, 7, 9, 11, 0, 2, 3, 5, 7, 9, 10, 0, 1, 3, 5, 7, 8, 10, 0, 2, 4, 6, 7, 9, 11, 0, 2, 4, 5, 7, 9, 10, 0, 2, 3, 5, 7, 8, 10, 0, 2, 4, 5, 7, 9, 11, 0, 2, 3, 5, 7, 8, 10];
const MU_HZ: i64[12] = [1047, 1109, 1175, 1245, 1319, 1397, 1480, 1568, 1661, 1760, 1865, 1976];
global mu_id: i64 = 0;
global mu_s: i64 = 0;
global mu_k: i64 = 0;
global mu_f: i64 = -1;
global mu_q: i64 = 0;
global mu_mv: i64 = 15;
global mu_tps: i64 = 8;
global mu_ar: i64 = 0;
global mu_a0: i64 = 0;
global mu_a1: i64 = 0;
global mu_a2: i64 = 0;

fn mu_len(v: u8[]) -> i64 {
    let one: i64 = textw("a");
    if (one <= 0) { return 0; }
    return (textw(v) * 3 / one + 1) / 4;
}
fn mu_at(v: u8[], n: i64, i: i64) -> i64 {
    if (i >= 0 && i < n) { return v[i] as i64; }
    return 45;
}
fn mu_run(v: u8[], n: i64, i: i64) -> i64 {
    let mut r: i64 = 1;
    let mut j: i64 = i + 1;
    while (r < 16 && j < n) {
        let c: i64 = v[j] as i64;
        if (c == 46) { r += 1; } else if (c != 124) { break; }
        j += 1;
    }
    return r;
}
fn mu_hz(m: i64) -> i64 { return ((MU_HZ[m % 12] << (m / 12)) + 64) >> 7; }
fn mu_deg(mode: i64, d: i64) -> i64 { return (MU_SC[mode * 7 + d % 7] as i64) + 12 * (d / 7); }
fn mu_ms(r: i64) -> i64 {
    let ms: i64 = (r * mu_tps * 50) / 3 - 20;
    if (ms < 30) { return 30; }
    if (ms > 2000) { return 2000; }
    return ms;
}
fn mu_tone(w: i64, v: i64, f0: i64, f1: i64, ms: i64) {
    let vv: i64 = (v * mu_mv) / 15;
    if (vv <= 0) { return; }
    voice(w, vv); tone(f0, f1, ms);
}
fn mu_arp(j: i64) {
    let mut f: i64 = mu_a0;
    if (j % 3 == 1) { f = mu_a1; }
    if (j % 3 == 2) { f = mu_a2; }
    let mut ms: i64 = (mu_ar * 50) / 3 - 20;
    if (ms < 10) { ms = 10; }
    mu_tone(1, 4, f, f, ms);
}
fn music_volume(v: i64) { mu_mv = clamp_i64(v, 0, 15); }
fn music_quiet(ticks: i64) { if (ticks > mu_q) { mu_q = ticks; } }
fn music_sfx(wave: i64, f0: i64, f1: i64, ms: i64, vol: i64) {
    voice(wave, vol); tone(f0, f1, ms);
    music_quiet((ms * 3) / 50 + 1);
}
fn mu_wait(id: i64, tps: i64) -> bool {
    let f: i64 = frame();
    if (f == mu_f) { return true; }
    let t: i64 = clamp_i64(tps, 2, 30);
    if (id != mu_id) { mu_id = id; mu_s = 0; mu_k = 0; mu_ar = 0; }
    mu_f = f;
    mu_tps = t;
    if (mu_q > 0) { mu_q -= 1; }
    let k: i64 = mu_k % t;
    mu_k = (k + 1) % t;
    if (k == 0) { return false; }
    if (mu_ar > 0 && mu_q == 0 && k % mu_ar == 0 && k + mu_ar <= t) { mu_arp(k / mu_ar); }
    return true;
}
fn mu_play(mel: u8[], bas: u8[], arp: u8[], drm: u8[], chd: u8[], key: i64, mode: i64, lw: i64, lv: i64) {
    let nb: i64 = clamp_i64(mu_len(chd), 1, 8);
    let mut s: i64 = mu_s;
    if (s >= nb * 16) { s = 0; }
    mu_s = (s + 1) % (nb * 16);
    let i: i64 = s + s / 16;
    let md: i64 = clamp_i64(mode, 0, 7);
    let k: i64 = clamp_i64(key, 0, 11);
    let c: i64 = clamp_i64(mu_at(chd, mu_len(chd), s / 16) - 48, 0, 6);
    let mut tm: i64 = 60 + k;
    if (k >= 6) { tm = 48 + k; }
    let nm: i64 = mu_len(mel);
    let m: i64 = mu_at(mel, nm, i);
    let mut dg: i64 = -1;
    if (m >= 48 && m <= 57) { dg = m - 48; }
    if (m >= 97 && m <= 101) { dg = m - 87; }
    if (dg >= 0) {
        let f: i64 = mu_hz(tm + mu_deg(md, dg));
        mu_tone(lw, lv, f, f, mu_ms(mu_run(mel, nm, i)));
    }
    let nbs: i64 = mu_len(bas);
    let b: i64 = mu_at(bas, nbs, i);
    let mut off: i64 = -1;
    if (b == 114) { off = 0; }
    if (b == 116) { off = 2; }
    if (b == 102) { off = 4; }
    if (b == 111) { off = 7; }
    if (off >= 0) {
        let f: i64 = mu_hz(36 + k + mu_deg(md, c + off));
        mu_tone(2, 10, f, f, mu_ms(mu_run(bas, nbs, i)));
    }
    let a: i64 = mu_at(arp, mu_len(arp), i);
    if (a == 45) { mu_ar = 0; }
    if (a >= 50 && a <= 52) { mu_ar = a - 48; }
    if (mu_ar > 0) {
        mu_a0 = mu_hz(tm + mu_deg(md, c));
        mu_a1 = mu_hz(tm + mu_deg(md, c + 2));
        mu_a2 = mu_hz(tm + mu_deg(md, c + 4));
        if (mu_q == 0) { mu_arp(0); }
    }
    if (mu_q == 0) {
        let d: i64 = mu_at(drm, mu_len(drm), i) - 48;
        if (d > 0 && d < 8) {
            if ((d & 1) != 0) { mu_tone(2, 12, 140, 45, 80); }
            if ((d & 2) != 0) { mu_tone(4, 9, 1400, 500, 90); }
            if ((d & 4) != 0) { mu_tone(4, 4, 9000, 9000, 25); }
        }
    }
}
// ======== music kit player v1 end ========
```

**Semantics (what the JS twin reproduces; any change bumps the player version and the twin together):**

- **Frame gate** (`mu_wait`): the first tune call in a frame does the work and any later call in the same frame
  returns at once, even for a different tune. A call whose id differs from the playing id **switches**: step 0,
  tick 0, arpeggio off, on that frame. Not calling pauses the position; the next call resumes it. `tps` is
  clamped to 2..30. `mu_q` (quiet ticks) counts down once per called frame, before anything plays.
- **Step ticks**: tick 0 of every `tps` is a step tick and runs `mu_play`; the other ticks may play an
  arpeggio note only.
- **Row length** (`mu_len`): the length of a row is the longest run of bytes in it that contains no newline
  (byte 10). `textw` returns `s * (4n - 1)` for that longest run of `n` bytes at text scale `s` (1..4) and 0
  for an empty row, and `textw("a")` is `3s`, so `(textw(v) * 3 / textw("a") + 1) / 4` is exactly `n` at
  every scale. For a row without a newline (every row the tool prints) `n` is the row's byte length. A newline
  can only make `n` smaller, so a read is never past the real end: the player cannot trap on any row. The
  twin computes `n` the same way (longest newline-free run), not as the string length. This couples the
  player to the pinned `textw` row of RC 2.5 ("widest line, no trailing gap; 0 if empty") and the RC 2.7
  metrics (a 4-pixel advance and 3-pixel glyphs, times the scale; RC pins `textscale(2); textw("LAST EMBER")
  == 78`). `twin_equal` (5.2) runs on both committed modules at text scales 1 to 4, so a change to `textw`
  fails the gate.
- **Position**: `nb` = the chord row's length (as above), clamped 1..8; the loop is `nb * 16` steps; a stored
  step at or beyond the loop end (after a hot swap to a shorter tune) restarts at 0. Row index
  `i = s + s / 16`. A read at or past a row's length is `-` (rest).
- **Pitch**: lead base MIDI `tm = 60 + key` for keys C..F, `48 + key` for F#..B; bass base `36 + key`.
  `deg(mode, d) = MU_SC[mode*7 + d%7] + 12*(d/7)`. The two pentatonic modes play the parent major and minor
  tables; the masks only steer the generator (2.9). `hz(m) = ((MU_HZ[m%12] << (m/12)) + 64) >> 7`.
- **Lengths**: a note lasts `r` steps (1 + the `.` after it, skipping `|`, at most 16); `ms = clamp(r * tps *
  50 / 3 - 20, 30, 2000)`. The 20 ms gap equals `audio.js`'s stop tail, so consecutive notes of one lane do
  not overlap.
- **Event order in a step tick**: lead, bass, arpeggio note 0, kick, snare, hat. Lead: `voice(lw, lv')`
  `tone(f, f, ms)`. Bass: triangle, volume 10, degree `c + {0, 2, 4, 7}` for `r t f o`. Arpeggio: pulse,
  volume 4, chord tones `c, c+2, c+4` cycling, `ms = max(10, rate * 50 / 3 - 20)`; between steps a note plays
  at step-tick `k` when `k % rate == 0` and `k + rate <= tps` (no arpeggio note spills into the next step).
  Drums: kick triangle 140 to 45 Hz 80 ms vol 12; snare noise 1400 to 500 Hz 90 ms vol 9; hat noise 9000 Hz
  25 ms vol 4.
- **Volume**: every music event's volume is `v * mu_mv / 15` (integer, truncated); a result of 0 or less emits
  nothing (no voice used). `music_sfx` is not scaled.
- **Native clamps** (part of the semantics; the twin applies them to every event it emits, music and
  `music_sfx` alike): `voice` clamps the wave to 0..4 and the volume to 0..15; `tone` clamps `f0` and `f1` to
  20..20000 Hz and `ms` to 1..2000 (`console/core/console_device.cpp`, `n_voice` and `n_tone`). The player
  passes the lead wave `lw` and volume `lv` through unchanged, so a hand-edited lead wave 7 plays noise (4)
  and volume 40 plays at 15, in the game and in the audition alike. `validate` flags both (2.6). The queue
  holds 32 records per tick and `tone` drops the rest; the twin does not model that limit, so every test cart
  stays far below it (music queues at most 6 records per tick).
- **Quiet**: while `mu_q > 0` (after the frame's decrement) the arpeggio and drums emit nothing; lead and bass
  play on.
- The player never calls `rnd`, `seed`, `save` or any drawing native. It calls `textw`, which only measures
  text at the current text scale and changes no device state (no pixel, cursor, pen or scale). Adding music
  never changes a cart's random sequence, saves or framebuffer.

### 2.4 Creator API and cart rules (pinned; the guide says the same in plain words)

| Call | Meaning |
|---|---|
| `tune_<name>();` | play this tune; call it **once every frame** from `@on_tick` (anywhere in the tick) |
| `music_volume(v)` | music loudness 0..15 (default 15; 0 = silent and uses no voices); sound effects are not affected |
| `music_quiet(ticks)` | mute the music's drums and arpeggio for at least `ticks` frames (lead and bass keep playing); for jingles |
| `music_sfx(wave, f0, f1, ms, vol)` | a sound effect: `voice(wave, vol); tone(f0, f1, ms);` plus `music_quiet(ms * 3 / 50 + 1)` |

Rules:

1. **One tune at a time.** To switch, call a different `tune_*` (it starts from its first step). To pause,
   stop calling it; held notes ring out (at most 2 s) and the next call resumes where it stopped. Two tune calls
   in one frame: the first wins.
2. **Every `tone` or `beep` in your own code needs its own `voice()` right before it.** The player changes the
   current voice (it is sticky device state, RC 2.5). The carts do this today: in LAST EMBER, HELLO and the
   HOMEFIRE work copy, every `tone` and `beep` call follows a `voice()` call in the same function (checked on
   2026-12-08; section 12, row F3). The CART2 spec does not require it, so this plan's `shipped_carts` gate
   (5.2) is the enforcement: it compares every sound the embedded carts make in its 1,300 ticks with no input,
   with and without a tune. Sounds that need input are covered only by this rule and the check above.
3. **Voices.** The synth has 8 voices and steals the oldest when a ninth starts (RC 4.B.12), with no priority
   between music and effects. Generated music keeps at most 5 sounding, which leaves 3 for effects. `music_sfx`
   ducks the drums and arpeggio (usually 1 to 3 voices) for the effect's length. More than 3 effects at once
   steal the oldest voice, usually a held lead or bass note, which drops out early. The music never steals an
   effect unless the effect is older than every music voice.
4. **Jingles over music** (a level-up fanfare on a sequencer such as HOMEFIRE's): call `music_quiet(n)` for the
   jingle's length, or stop calling the tune while it plays.
5. **Hot swap.** Editing a tune or the cart keeps the position (globals migrate, RC 2.13). An edited tune
   plays from the current step; a tune cut shorter wraps to step 0. Cold start resets everything.
6. **Names.** Do not define the reserved names of 2.1 yourself.
7. **Cost.** About 400 units per tick for a 4-bar tune and 500 for 8 bars on average, under 2,500 on a step
   tick (2.5): about 0.05% of the 1,000,000-unit tick budget, or about 0.02 ms per tick on the main module and
   0.04 ms on the wasm2js fallback. Stop calling the tune when you want no music: `music_volume(0)` silences it
   but still costs the same units.

### 2.5 Budgets (pinned gates; MK measures, I re-measures and records)

| Limit | Value | How measured |
|---|---|---|
| Units per tick, music only | every tune of the 5.1 golden set, each at its pinned `tps`: avg <= 350 + 3,000 / tps (integer division: 950 at tps 5, 778 at tps 7, 537 at tps 16) and max <= 4,000 (measured: 399 and 495 avg, 2,001 and 2,421 max, on two hand-written tunes). MK0 measures all 16 golden tunes; if one exceeds a gate, the gate is re-pinned with the goldens (reported to I) rather than left unpassable | `music_kit_test.cjs` through `ec_stat(1)`, a cart whose `@on_tick` only calls the tune, 3,600 ticks |
| ms per tick, music only (node, warm minimum of 3 runs) | wasm EH mean <= 0.1 ms; **wasm2js mean <= 0.25 ms and p99 <= 2 ms**; the worst single tick is printed as information only (machine noise reached 128 ms while planning) | `music_kit_test.cjs` timing lines (information in the test, a gate in 4.6; re-run once on a quiet machine before failing) |
| Events per tick | <= 6 from the music | the same run, `ec_audio_count()` |
| Voices sounding | generated tunes: <= 5 in the `audio.js` model, at the tune's own `tps` | the model below, two loops |
| Player size | the 2.3 text exactly (4,442 bytes, 125 lines, FNV-1a 32 `0xa7e7be71`) | `EP.Music.PLAYER.length` and its hash (5.1 `player_text`) |
| Tune block size | <= 1,100 bytes for 8 bars, including the comments of 2.2 (measured 942 typical; about 1,060 for the longest name, id, seed, roll counters, key, mode and wave names of 2.1 and 2.2) | `print()` length, for the golden 8-bar tunes and for a worst-case tune built in the test |
| Page boot | nothing music-related loads or runs before the Music panel opens | browser network list (5.5) |
| Generate + print | <= 20 ms per tune in node (information only) | `music_kit_test.cjs` timing line |
| Audition tick | <= 0.5 ms per 60 Hz tick in the page | `performance.now()` around the twin step (5.5) |

**The voice model** (shared by the generator, the tool's meter and the tests): a record queued on tick `t`
starts at `t / 60 + 0.012` s and ends at `start + ms / 1000 + 0.02` s. A voice is sounding at a new start time
`st` if its end is later than `st + 0.001` (1 ms tolerance for float edges). This follows `audio.js` and
ignores rAF batching (7, risk 5).

### 2.6 JS surfaces (pinned)

Both files are classic scripts: an IIFE that attaches to `window.EP`, ASCII only, `'use strict'`. Neither file
touches the DOM at load time, and both are loadable by node `vm` (as CART2 2.13.1 requires of every page
file). Neither file uses `eval`, `new Function`, `innerHTML`, `insertAdjacentHTML`, `outerHTML`,
`document.write`, `alert`, `confirm`, `prompt` or `window.open`.

**`EP.Music`** (`web/console/music_kit.js`, pure, no DOM):

| Member | Contract |
|---|---|
| `GEN`, `PLAYER_VERSION` | `1`, `1` |
| `KEYS`, `MODES`, `MOODS`, `WAVES`, `PRESETS` | name tables of 2.1 and 2.10 (`MODES[i] = {id, name, label, minor, mask}`) |
| `PLAYER` | the 2.3 source text, exactly, ending with one LF |
| `generate(p) -> tune` | `p = {name, id, key, mode, mood, tps, bars, seed, drums, arp, lw, lv, rolls}` (every field defaulted); deterministic (2.9) |
| `reroll(tune, lane) -> tune` | `lane` 0 lead, 1 bass, 2 arpeggio, 3 drums, 4 chords; bumps `rolls[lane]` and regenerates that lane only (chords also refit the lead's snapping) |
| `revoice(tune, {key, mode, tps, lw, lv}) -> tune` | changes the numbers only; rows untouched (a mode change keeps the degrees: "same tune in minor") |
| `fitVoices(tune, opts) -> {tune, ok, removed, msg}` | the 2.9 voice pass on the current rows and `tps`; `opts.maxRounds` (default 2,000) caps it; `removed` counts the deleted events; `ok` is false only when the pass stops early, and then `msg` is `Could not fit: <n> voices at bar <b> step <s>; remove a note there` (1-based bar and step) |
| `validate(tune) -> [{lane, col, msg}]` | the 2.2 row rules (`lane` 0..4, `col` the 0-based character index), plus the numbers (`lane` = `'id'`, `'tps'`, `'key'`, `'mode'`, `'lw'` or `'lv'`, `col` -1): id 1..999, `tps` 2..30, key 0..11, mode 0..7, **lead wave 0..3 and lead volume 1..15**; empty array when valid |
| `editCell(tune, cell, tool) -> tune` | the pure roll edit of 4.4: `cell = {row, step, deg}` with `row` one of `'lead'`, `'bass'`, `'arp'`, `'kick'`, `'snare'`, `'hat'`, `step` the logical step 0..bars*16-1 (the row index is `step + step / 16`, so `\|` is never touched), `deg` 0..14 for lead; `tool` one of `'note'`, `'hold'`, `'erase'`; returns a new tune (the table in 4.4) |
| `setChord(tune, bar, deg) -> tune` | sets chord character `bar` (0-based) to the digit `deg` (0..6); rows untouched |
| `setRow(tune, lane, text) -> tune` | replaces row `lane` (0..4) with `text` as typed; no checks (the panel runs `validate`) |
| `makeUndo(limit) -> U` | the tool's snapshot stack: `U.push(tune)`, `U.undo() -> tune or null`, `U.redo() -> tune or null`, `U.size()`; it keeps at most `limit` (50 in the panel) snapshots and drops the oldest; a push after an undo clears the redo side |
| `print(tune) -> string` | the 2.2 block; throws if `validate` is not empty or the name is invalid (the printer never emits a quote, backslash or newline inside a string) |
| `parse(text) -> {tune, error}` | text = one block from `// @tune` to `// @tune ... end`; `error = {line, msg}` (1-based within the block) or `null`; whitespace and `//` comments are free, everything else must match 2.2 |
| `findBlocks(src) -> [{name, id, start, end, line, ok, error}]` | every `// @tune <name> begin` ... `// @tune <name> end` pair; `end` is after the end line's LF; unmatched begins are listed with `ok: false`. **Marker rule** (also used by `findPlayer`): a marker counts only when it starts at column 0 of a line and `EP.Lex.ctxAt(hl, src, lineStart) === 'code'`, where `hl = EP.Lex.Highlighter(); hl.update(src)`. So a marker inside a block comment, a string or a raw string (sprite text included) is ignored |
| `findPlayer(src) -> {found, version, start, end, damaged}` | the marker lines of 2.3 (any version number), under the same marker rule; `damaged` when the begin has no matching end |
| `planInsert(src, caret, tune, opts) -> {ok, at, del, ins, caret, msg}` | 2.8; pure; `opts = {addCall: bool, sym}` where `sym = EP.Sym.index(src)` |
| `createPlayer() -> P` | the JS twin of 2.3: `P.call(frame, tune) -> events`, `P.sfx(frame, w, f0, f1, ms, vol) -> events`, `P.quiet(n)`, `P.volume(v)`, `P.state`; an event is `[wave, f0, f1, ms, vol, lane]` with `lane` 0 lead, 1 bass, 2 arpeggio, 3 drums, 4 effect; the first five fields are exactly the RC 2.8 record. **Row length is the longest newline-free run** (2.3), never `string.length`, and **every event gets the native clamps of 2.3** (wave 0..4, volume 0..15, `f0`/`f1` 20..20000, `ms` 1..2000) after the `v * mu_mv / 15` scaling and its `<= 0` check |
| `simulate(tune, ticks) -> [{t, ev}]` | a fresh player calling `tune` on frames 1..ticks |
| `voices(sim) -> {max, at}` | the 2.5 model |
| `hz(m)`, `deg(mode, d)`, `bpm(tps)` | as in 2.3; `bpm = Math.round(900 / tps)` |

JS integer rule (from the prototype): every 32-bit PRNG step uses `>>> 0` and `>>>` (never `>>`) on unsigned
values, and every division that ember does on `i64` is `Math.trunc` in JS.

`music_kit.js` reads `EP.Lex` (`ide_lex.js`) and `EP.Sym` (`ide_sym.js`) when its functions run, never at
load. Both are eager page files, so they are always loaded before the lazy kit; the node test loads them too.

**`EP.MusicUI`** (`web/console/ide_music.js`): `mount(root, ext, host) -> {show(), hide(), stop(), destroy()}`. `root`
is the panel body element; `ext` is `editor.ext` (CART2 2.13.3); `host` is 2.7. `mount` builds the DOM once;
`stop` ends any audition (calling `host.hold(false)`); `hide` stops and stops drawing; `destroy` removes every
listener (used by tests and a future cart reload). Every tune change in the panel goes through the pure
`EP.Music` functions above (`generate`, `reroll`, `revoice`, `fitVoices`, `editCell`, `setChord`, `setRow`,
`makeUndo`), so `ide_music.js` holds only DOM, drawing, event wiring and the audition loop.

### 2.7 The app.js host hook (pinned)

app.js gains one lazy panel hook (about 30 lines). The file names are string literals, so the CART2 4.E.12
`loadScript` gate covers them:

```js
// ---- Music panel (plan_MUSIC_KIT 2.7): lazy, mounted on first open ----
let musicUI = null, musicLoading = false, musicHeld = false, musicWasPaused = false;
const musicHost = {
  audio: {
    play: function (ev) { if (audio) audio.play(ev); },          // ev: Int32Array of RC 2.8 records
    running: function () { return !!audio && audio.running(); },
    muted: function () { return !!prefs.muted; }
  },
  hold: function (on) {                                          // pause the console while auditioning
    if (on && !musicHeld) { musicHeld = true; musicWasPaused = paused; paused = true; refreshChip(); }
    else if (!on && musicHeld) { musicHeld = false; paused = musicWasPaused; refreshChip(); }
  },
  readOnly: function () { return editor.ext.ta.readOnly; },
  cartId: function () { return cartId; },
  log: function (m) { addLog(m, 'warn'); },
  palette: palette                                               // shared with the sprite editor (below)
};
el.musicPanel.addEventListener('toggle', function () {
  if (!el.musicPanel.open) { if (musicUI) musicUI.hide(); return; }
  if (musicUI) { musicUI.show(); return; }
  if (musicLoading) return;
  musicLoading = true;
  loadScript('music_kit.js').then(function () { return loadScript('ide_music.js'); }).then(function () {
    musicUI = EP.MusicUI.mount(el.musicBody, editor.ext, musicHost);
    if (el.musicPanel.open) musicUI.show();                      // the panel may have closed while loading
  }).catch(function (e) {
    musicLoading = false;
    el.musicBody.textContent = 'The Music tool could not load: ' + String((e && e.message) || e);
  });
});
```

Also in app.js:

- **One palette getter, shared with the sprite editor.** The sprite plan passes the same function to
  `EP.IDE.attach` as `opts.palette()` (plan_SPRITE_EDITOR 2.8), with the same return shape. Whichever plan lands
  first adds it to app.js; the other reuses it and adds no second copy:

  ```js
  function palette() {   // a copy of the module's 16 RGBA colours, or null before the module loads
    const p = M ? M._ec_palette_rgba() : 0;
    return { rgba: M ? M.HEAPU8.slice(p, p + 64) : null, names: PALETTE_NAMES };
  }
  ```

- `el` gains `musicPanel: $('musicPanel')` and `musicBody: $('musicBody')`.
- The Run/Pause click handler begins with
  `if (musicHeld) { musicHeld = false; if (musicUI) musicUI.stop(); paused = false; refreshChip(); handBack(ev); return; }`.
  A click during an audition ends the audition and leaves the console **running**, whatever its state was
  before (`stop()` then finds `musicHeld` false, so `hold(false)` does nothing).
- A cart switch calls `musicUI.hide()` (which stops the audition) before the switch.
- If CART2 or the sprite editor has already added a generic lazy-panel helper by then, use it with the same
  file list and host instead of this block (section 6).

**`audio.js` is not changed.** `play()` already takes a flat Int32Array of records. It drops events silently
when muted, locked or without a context, so the tool reads `muted()` and `running()` to show its note (4.3).
The cart's own voices are not cut when the audition starts: they ring out (at most 2 s) because the console is
paused and queues nothing new.

### 2.8 Insert and round-trip rules (pinned; all in the pure `planInsert`, so node tests cover them)

The tool never edits the textarea directly. It computes the new text, takes the single changed range (common
prefix and suffix, as `EP.History.diff` does) and calls
`ext.apply(at, at + del.length, ins, caret, caret, 'music')` **once**. `apply` records one history step
(CART2 4.E.3; `music` is a new single-step kind; `editor.js` needs no change because only `type`, `del-back`
and `del-fwd` coalesce). The 450 ms compile and hot swap follow as for any edit. Insert is disabled while
`host.readOnly()` is true.

Checks first (any failure: no edit, the message is shown in the panel):

- the name is valid (2.1) and no symbol named exactly `tune_<name>` exists outside the block being updated.
  The check scans every entry of `sym.syms`, never `sym.byName` (which keeps only the first symbol of each
  name and also maps short names to namespaced symbols). A namespaced symbol (its name contains `::`, such as
  `a::tune_town`) never collides;
- no reserved name of 2.1 is defined outside a tune block or the player block (the same `sym.syms` scan,
  exact names);
- `findPlayer` is not `damaged`, and every `@tune` begin has its end (a broken block must be fixed or deleted
  by hand first; the tool says which line). Both use the 2.6 marker rule, so a marker inside a comment block or
  raw string is not a block;
- the tune validates (2.2, 2.6).

Cases:

1. **Update** (a block with this name exists): replace exactly `[block.start, block.end)` with `print(tune)`.
   The id is kept. Nothing else changes, not even when the player is an older version (the panel then offers
   a separate **Upgrade player** button: one more undo step that replaces the old player block with `PLAYER`).
2. **New tune, "Play it from @on_tick" ticked, exactly one top-level `@on_tick` function**: the call goes into
   that function and the tune goes right after it, so the change is one contiguous range:
   - the call line is `<indent>tune_<name>();` with the indent of the function's first non-blank body line (4
     spaces if the body is empty);
   - existing calls: a **tune call** is an `id` token matching `^tune_[a-z][a-z0-9_]*$`, followed by the tokens
     `(`, `)`, `;` and preceded by `{`, `}` or `;`, anywhere between the body's braces (from `sym.toks`, so
     comments and strings never count). Its depth is the number of unclosed `{` tokens from the body's opening
     brace (1 = directly in the body).
     - **None**: the call is inserted as the first body line; when the opening `{` has code after it on the
       same line (a one-line body such as `fn tick() { step(); }`), the call goes right after the `{` on that
       line as ` tune_<name>();`.
     - **Exactly one, at depth 1**: that statement is replaced, and the Insert message names it
       ("Replaced tune_old(); in tick() with tune_town();").
     - **Otherwise** (two or more, or one nested inside an `if`, a loop or an inner block): the body is not
       touched, and the panel says "tick() already calls a tune inside a block or in more than one place; add
       tune_town(); where you want it". The tune and the player are still inserted;
   - after the function's closing line: one blank line, `print(tune)`, and when `findPlayer` finds nothing, one
     blank line and `PLAYER`.
3. **New tune otherwise** (box unticked, or zero or several top-level `@on_tick`): the anchor is the start of
   the first top-level declaration whose range ends at or after the caret. Its start is the first of the
   contiguous lines directly above it that begin with `@` or `//` (annotations and doc comments). With no such
   declaration, the anchor is the end of the text. Insert there `print(tune)`, plus `PLAYER` when missing,
   each followed by one blank line. Declaration ranges come from `EP.Sym.index(src)` (`syms`, `toks`; read in
   `web/console/ide_sym.js`): a `fn`, `struct` or `enum` ends at its `body[1]`; a `global` or `const` ends
   after the first `;` token past its name (`toks` holds no comments, so a `;` in a comment or string never
   counts). **Namespaces**: `EP.Sym` lists the symbols inside a namespace with `::` in their names and has no
   symbol for the namespace itself. `planInsert` skips every symbol whose name contains `::` and adds one
   declaration per top-level namespace, which it finds in `sym.toks`: an `id` token `namespace` at brace depth
   0, followed by an `id` and `{`, ranging to the matching `}`. So a caret inside a namespace anchors before
   the namespace, and the tune and the player never become `foo::tune_x` or `foo::mu_*`. The caret can sit
   inside a function, a namespace, a comment or a raw string, and the anchor still lands between top-level
   declarations. `@on_tick` is the `fn` whose `anns` contains `'@on_tick'`; one whose name contains `::` does
   not count for case 2 (the panel then says "Add tune_town(); to your @on_tick function").
4. **New id**: the smallest integer >= 1 not used by any `findBlocks` entry.
5. The caret after the edit is at the start of the tune block's first line, and `apply` reveals it.

**Round trip.** The panel lists `findBlocks(src)` as "Tunes in this cart": name, bars, bpm and a warning badge
when `ok` is false or `validate` fails. Each has an **Open** button. When the panel opens with the caret inside
a block, that block opens automatically. Open parses the block: the five strings and four numbers are the tune,
and the header gives mood, seed and rolls for "Generate a variation". A block the parser cannot read is shown
with its error line and is never overwritten by Insert (case 1 refuses; the user fixes or deletes it). Re-print
is stable: `print(parse(print(t)).tune) === print(t)` for every valid `t`.

**Copy** (a button next to Insert): puts `print(tune)` on the clipboard, plus `PLAYER` when the current cart
has no player. It uses `navigator.clipboard.writeText` inside the click handler, with the RC 4.B.1
select-all fallback (a read-only textarea in the panel, text selected).

### 2.9 The generator, version 1 (pinned rules; golden checksums are written once at implementation, 5.1)

Integers only, deterministic, no `Math.random` (the page's **New seed** button is the only caller of
`Math.random`, and only to pick a seed). The tables below were written for this project; the prototype's
values (`W/compose.mjs`) are the starting point and may be retuned during wave 0, but they freeze when the
goldens are written.

**Proven vs new.** The playback side is proven: the player, the arpeggio timing, ducking, tune ids and
switching all match the twin event for event (the measured table at the top). On the generator side the
prototype proved the chord loops, the 4-bar lead with A B A B motifs, the bass and drum rules and the
pentatonic snapping (`W/compose.mjs`, event-matched with its cart). **New in this plan and not yet proven:** the
phrase plans for 1, 2 and 8 bars and the A B A C form, the cadence and drone rules, the last-bar bass walk,
the arpeggio placement per mood, per-lane PRNG streams and `fitVoices`. MK0 implements and measures them
(`music_rules`, `fit_voices`) before the goldens freeze. The twin's newline-aware row length and native clamps
(2.3) are probed (794 of 794 events) and become permanent in `twin_equal`.

**PRNG per lane.** Lanes: 0 lead, 1 bass, 2 arpeggio, 3 drums, 4 chords. Each lane has its own xorshift32 stream:
`x = ((seed * 2654435 + lane * 40503 + rolls[lane] * 9973 + 7) & 0xFFFFFFFF) >>> 0` (exact in JS: the sum
stays below 2^53 for the 2.1 seed and roll ranges), then `x = 1` if it is 0, then 8 warm-up draws.
`rnd(n) = (next() >>> 8) % n`. Re-rolling a lane changes only that lane's stream.

**Chords (lane 4).** The loop table is indexed by mood, by quality (minor when `MODES[mode].minor`: dorian,
phrygian, aeolian, minor pentatonic) and by variant `v = rnd(2)`. Each entry holds 4 chord degrees:

| Mood | Major loops | Minor loops |
|---|---|---|
| calm | `0 5 3 4`, `0 3 0 4` | `0 5 2 6`, `0 3 6 2` |
| tense | `0 2 5 4`, `5 4 3 4` | `0 5 6 4`, `0 6 5 4` |
| upbeat | `0 4 5 3`, `0 3 4 0` | `0 6 2 3`, `0 2 6 5` |
| wistful | `5 3 0 4`, `0 2 3 0` | `0 3 5 6`, `0 2 5 6` |

Bars 1: `[L0]`. Bars 2: `[L0, L3]`. Bars 4: `L`. Bars 8: variant `v` then variant `1 - v`.

**Lead (lane 0).** These are the prototype's rules, extended to phrase plans. Tables (written for this
project in the prototype `W/compose.mjs`, copied here so nothing lives only in scratch):

- `RHY`, 12 rhythm templates of 16 steps (`x` = an onset at that step, step 0 first):

  ```
   0 x.......x.......    1 x.....x.x.......    2 x.......x.x.....    3 x...x...x.....x.
   4 x...x...x.x.x...    5 x..x..x.x...x...    6 x.x...x.x..x....    7 x...x.x.x...x.x.
   8 x.x.x.x.x.x.x.x.    9 xx.xx.x.xx.xx.x.   10 x.xxx.x.x.xxx.x.   11 x.x.xxx.x.x.xxx.
  ```

  Each mood uses the four templates `DB[mood] .. DB[mood] + 3` with `DB = [0, 4, 8, 2]` (calm, tense, upbeat,
  wistful), so the onsets per bar are 2 to 4 (calm), 5 to 6 (tense), 8 to 10 (upbeat) and 3 to 5 (wistful).
- `MASK`, the melody degrees allowed per mode (bit `d` = degree `d` of the parent scale): modes 0..5 `127`
  (all seven), mode 6 major pentatonic `55` (degrees 0, 1, 2, 4, 5), mode 7 minor pentatonic `93` (degrees 0,
  2, 3, 4, 6). `MODES[i].mask` holds these values.
- `IVS = [-2, -1, -1, 0, 1, 1, 2]` (interval walk, in degrees).

Rules, in this order (the draw order from the lead stream is part of the contract):

1. **Rhythms.** `ta = DB + rnd(4)`; `tb = DB + rnd(4)`, and if `tb == ta` then `tb = DB + ((ta - DB + 1) % 4)`.
2. **Phrase plan by bars**: 1 = `A`; 2 = `A B`; 4 = `A B A C`; 8 = `A B A C A B A' D`. A motif is a rhythm, a
   start degree and 16 intervals (one per step position, used at onsets). `A` has rhythm `ta`; `B`, `C` and `D`
   have rhythm `tb`. For each motif the plan uses, in the order A, B, C, D: start `4 + rnd(3)`, then 16 draws
   `IVS[rnd(7)]`. For 8 bars, two more draws `IVS[rnd(7)]` follow, for `A'`.
3. **Each bar** `b` is realised from its motif and its own chord `c = chords[b]` (so a repeated motif can snap
   differently). Start with `d` = the motif's start degree. For each onset step `s` of the rhythm, in order:
   1. **walk**: `d += iv[s]`, clamped to 0..11;
   2. **mask step**: up to 3 times, if degree `d % 7` is not in the mask, `d += (iv[s] >= 0 ? 1 : -1)`,
      clamped to 0..11;
   3. **drone fix** (best effort): if the last three onsets written in the loop so far (across bars) all have
      degree `d`, move one step toward degree 5 (`dir = d < 5 ? 1 : -1`, `d += dir`) and repeat the mask step
      in direction `dir`. The snap below may bring a repeat back; no test checks drones;
   4. **strong-beat snap**: if `s % 4 == 0` or `s` is the bar's last onset, move `d` to the first degree in
      0..11 found in the search order `d, d-1, d+1, d-2, d+2, d-3, d+3` that is a tone of the bar's chord (`dd
      % 7` in `{c, c+2, c+4} mod 7`) **and** allowed by the mask. If none is found, `d` stays. This is the
      prototype's pentatonic fix;
   5. write `d` at step `s`; the walk goes on from it.
4. **`A'`** (8 bars only, bar 6): realise `A` as in rule 3, then re-draw its last two onsets: each one walks
   from the previous written onset with the next `A'` interval and then runs rules 3.2 to 3.5.
5. **Cadence, last of all**: the loop's last onset moves to the first degree found in the same search order
   that has `dd % 7` in `{0, 2, 4}` (a tonic-triad tone) and is allowed by the mask. Every mask holds degrees
   0, 2 and 4, so one is always found within +-2. The cadence wins over the strong-beat snap.
6. **Holds**: after an onset, the steps up to the next onset are `.` while the note (onset included) is at
   most 8 steps long; the step after that is `-`, and the rest of the gap is `.` (a held rest). The last
   onset's gap ends at the loop's end. `|` is written at offsets 16, 33, ... and never counts as a step.

**Bass (lane 1).** Two 16-step patterns per mood, `BPT[mood * 2 + rnd(2)]`, repeated every bar (`.` holds):

| Mood | Pattern 0 | Pattern 1 |
|---|---|---|
| calm | `r.......f.......` | `r.....f.r.......` |
| tense | `r.r.r.r.r.r.o.r.` | `r..r..r.r..r..o.` |
| upbeat | `r.o.r.o.r.o.r.f.` | `r.r.o.o.r.r.f.o.` |
| wistful | `r.......f...r...` | `r...f...r...o...` |

In the last bar, for every mood but calm, step 12 becomes `f` and step 14 becomes `t` (a walk back to the
root).

**Arpeggio (lane 2; only when `p.arp`).** The rate digit goes at a bar's step 0 and `-` at an off bar's step 0;
every other position is `.`. No draws.

| Mood | Arpeggio |
|---|---|
| calm | rate 3 on bars where the lead has <= 4 onsets |
| tense | off (also when `p.arp` is set) |
| upbeat | rate 2 on every bar |
| wistful | rate 3 on even bars (0-based: bars 0, 2, ...) |

**Drums (lane 3; only when `p.drums`).** These are the prototype's rules. Kick mask per mood `[0x0101, 0x0149,
0x1111, 0x0401]` (bit s = step s), snare mask `[0x1000, 0x1010, 0x1010, 0x1000]`, hats Euclidean `(s * k) % 16 <
k` with `k = [4, 7, 8, 5]`. Moods other than calm also get an extra kick on every odd bar at step `3 + rnd(12)`
(one draw, shared by all odd bars) and a snare fill on steps 14 and 15 of the last bar.

**Voice pass (`fitVoices`, always last).** Simulate two loops at the tune's `tps` (the 2.5 model, `voices`).
While the maximum is above 5: take the first tick where it is exceeded and the events sounding at that tick
(the new one included). Remove one of them, the first that exists in this order: a hat; a snare on a fill step
(steps 14 and 15 of the last bar); an arpeggio note; a kick; any snare. Removing a drum event clears its bit at
its step. Removing an arpeggio note sets the arpeggio digit in effect for it to `-` (the last digit at or
before its step, searching back and wrapping from the row's end), which silences that run of the arpeggio.
Then simulate again. Lead and bass are never removed. Each round deletes at least one event and adds none, so
the pass ends. In the tool's `tps` range (5..16), lead, bass and arpeggio each sound at most one voice at a time
(2.3: every note ends when the next note of its lane starts), so removing drums and arpeggio always reaches 5.
Below that range a hand-edited tune can overlap: lead and bass at `tps` 2 (the 30 ms minimum note against 33 ms
steps), and the arpeggio whenever its rate is above `tps` (for example rate 4 at `tps` 3: 46 ms plus the 20 ms
tail against 50 ms steps). Lead plus bass still sound at most 4 voices, and the arpeggio is removable. Still, the pass stops after `opts.maxRounds` rounds (default
2,000), or when no sounding event at the over-budget tick is removable, and then returns `ok: false` with the
2.6 message. The tool runs it after Generate, after a re-roll and when the user presses **Fit voices** (on
hand-edited rows too). Hand edits are otherwise only measured.

**Lead voice per mood** (`MW` wave, `MV` volume) and suggested `tps` (`MTPS`):

| | calm | tense | upbeat | wistful |
|---|---|---|---|---|
| `MW` lead wave | 1 pulse | 3 saw | 0 square | 1 pulse |
| `MV` lead volume | 7 | 5 | 6 | 6 |
| `MTPS` suggested `tps` (bpm) | **10** (90) | 7 (129) | 6 (150) | 10 (90) |

These are the prototype's values, except calm `tps`: the prototype suggested 9; this plan uses 10, the Hearth
preset's tempo (section 12, review item 2). Presets keep their own `tps` (2.10).

**Golden set** (5.1): the 16 parameter sets pinned in the 5.1 table: 4 moods x 4 sets, covering all 8 modes,
1, 2, 4 and 8 bars in every mood, drums on and off in every mood, all four drums/arpeggio combinations, seeds
0 and 999999, and `tps` at the mood's `MTPS` except two sets at 5 and two at 16 (the tool's range ends). For
each the test holds the FNV-1a 32 of `print(tune)` and the event-stream FNV, written once by MK0. Changing any
rule after the goldens are written needs `GEN` bumped to 2. Old blocks keep playing, because the text is the
tune.

### 2.10 Moods and presets (pinned names; UI text)

Moods: **Calm**, **Tense**, **Upbeat**, **Wistful**. Presets set every control and then Generate. Names are our
own:

| Preset | Key | Mode | Mood | tps (bpm) | Bars | Drums | Arpeggio |
|---|---|---|---|---|---|---|---|
| Hearth (cozy home) | F | major pentatonic | calm | 10 (90) | 4 | off | on |
| Night Walk | D | dorian | wistful | 10 (90) | 4 | on | on |
| Trailhead (adventure) | G | mixolydian | upbeat | 6 (150) | 4 | on | on |
| Danger | E | phrygian | tense | 7 (129) | 4 | on | off |
| Deep Cave | A | aeolian | wistful | 9 (100) | 8 | off | on |
| Title Screen | C | ionian | upbeat | 7 (129) | 8 | on | on |

### 2.11 DOM, CSS, keys and XSS (pinned)

- **Markup in `index.html`** (static and empty, after the Docs panel `#apiPanel`):
  `<details class="panel" id="musicPanel"><summary>Music</summary><div class="mk" id="musicBody"></div></details>`.
  No script tag is added: both files are lazy.
- **DOM** is built in `mount()` with `createElement`, `textContent`, `value`, `title` and `aria-*` only. There is
  no `innerHTML`. Cart-derived text (tune names, parse errors, block lists) is set only through `textContent`.
  The piano roll is a `<canvas>` drawn with 2D calls. Palette colours come from `host.palette().rgba` (2.7, a
  copy of the module's `ec_palette_rgba()` bytes; no copy of the palette hex table is written into
  `ide_music.js`). Theme tokens are read once per draw with `getComputedStyle`. When `rgba` is null (no module
  loaded), the roll draws with theme tokens only.
- **CSS** (`console.css`): `.mk`, `.mk-row`, `.mk-roll`, `.mk-lane`, `.mk-list`, `.mk-note`, `.mk-meter` and
  their states. They use only existing tokens or black or white with alpha (RC 4.B.1). They add no `--hl-*`
  token and widen nothing past 360 px: the roll sits in an `overflow-x: auto` box, and controls wrap. Lane text
  inputs use the mono font at `font-size: 16px` (no iOS zoom on focus).
- **Keys** act only while focus is inside the panel. The tool adds no global shortcut and steals no editor or
  game key.

  | Key | Where | Action |
  |---|---|---|
  | Space or Enter | Play button (native) | play / stop |
  | Esc | anywhere in the panel | stop the audition (focus stays) |
  | Arrows | roll canvas | move the cell cursor (step, row) |
  | Enter or Space | roll canvas | apply the current roll tool (Note / Hold / Erase) at the cursor |
  | Delete or Backspace | roll canvas | Erase at the cursor |

- **Accessibility**: real `<button>`, `<select>`, `<input>` and `<label>` elements. Play has `aria-pressed`. The roll
  canvas has `tabindex="0"`, `role="application"` and an `aria-label`, and a polite live region announces the
  cursor cell ("bar 2 step 5, lead degree 4 (E), note"). The lane text inputs are the full non-visual
  equivalent of the roll. Every lane, mute, tool and preset control has a visible text label (state is never
  colour alone, WCAG 2.2 SC 1.4.1). Targets are at least 24 px on fine pointers and 44 px on
  `(pointer: coarse)`.
- **Code-injection rule**: only `print()` writes cart text. It writes validated names (`^[a-z][a-z0-9_]{0,23}$`),
  integers it formats itself and row strings made only of the 2.2 characters. A quote, backslash, newline or
  any other byte never reaches a string literal.

### 2.12 Deltas to the RC and CART2 specs (written into those plans by I at integration; MK edits neither)

| Spec section | Delta |
|---|---|
| RC 4.B.1 and CART2 2.13.1 (files and load order) | the static script order is unchanged; the lazy files gain `music_kit.js` and `ide_music.js`, loaded by app.js's `loadScript()` the first time the Music panel opens (its `toggle` event with `open === true`), `music_kit.js` first. Both follow every 2.13.1 file rule (classic IIFE on `window.EP`, ASCII, no DOM at load, node `vm`-loadable, no `innerHTML`) |
| CART2 2.13.2 (`window.EP` surfaces) | two rows: `EP.Music` (`music_kit.js`, pure; 2.6 of this plan) and `EP.MusicUI` (`ide_music.js`; `mount(root, ext, host)`) |
| CART2 2.13.3 (`EP.Editor.create`, edit kinds) | the single-step edit kinds gain `music` (no code change: only `type`, `del-back` and `del-fwd` merge). The matching comment line in `editor.js` is section 6, rule 3 |
| RC 4.B.3 (layout) | the panels below the status bar are **Log**, **Docs** (CART2's rename of Console API) and **Music**, in that order; Music is a `<details>` whose body the Music tool builds on first open (2.11, 4.2) |
| CART2 2.14 ("Boot" row) | unchanged: nothing music-related loads before the panel opens (2.5 "Page boot") |
| CART2 4.E.12 (page gates) | `tools/check_console_web.sh` gains the 5.4 step (`music_kit_test.cjs` on both committed modules) |
| RC 2.5 (`textw` row) and RC 2.7 (font metrics) | no change, but both are now load-bearing for the music player (2.3 "Row length"); a note in RC 2.7 says so, pointing at `twin_equal` |

The sprite plan lists its own deltas to the same sections (its 2.8). When both plans land, I writes both sets,
in the order the plans landed.

---

## 3. Files and ownership

One worker, MK, owns every file below during waves 0 and 1 (section 6). A file not listed is read-only to MK.

| File | Change |
|---|---|
| `web/console/music_kit.js` | new (2.6 `EP.Music`, the 2.3 `PLAYER` text, the JS twin, the generator) |
| `web/console/ide_music.js` | new (2.6 `EP.MusicUI`, 4.2 to 4.4) |
| `web/console/index.html` | the 2.11 panel markup only |
| `web/console/app.js` | the 2.7 hook, the Run-button hold release and the cart-switch `hide()` only, plus the shared `palette()` getter of 2.7 when the sprite editor has not added it yet |
| `web/console/console.css` | the 2.11 `.mk-*` rules only |
| `web/console/README.md` | the two lazy files in its scripts list, one line on the Music panel |
| `web/console/dev/mock_console.js` | nothing, unless the mock lacks `ec_audio_ptr`/`ec_audio_count` (check; the panel must open under `#mock`) |
| `tools/check_console_web.sh` | one gate: `node console/tests/music_kit_test.cjs "$ROOT" <both modules>` prints `music_kit_test: PASS` |
| `console/tests/music_kit_test.cjs` | new (5.1, 5.2) |
| `docs/guide/40-console/00-ember-pocket.md` | the "Background music" subsection of 4.5 only |
| `web/console/ide_docs_data.js` | regenerated with `node tools/embed_console_docs.cjs` after the guide edit (never by hand) |
| `docs/planning/plan_MUSIC_KIT.md` | section 11 (results) only, at integration |
| `docs/planning/plan_RETRO_CONSOLE.md`, `docs/planning/plan_CART2_LIFESIM.md` | changed by I only, at integration: the 2.12 deltas |

**Nobody touches** (under this plan): `src/`, `console/core/*`, `console/tools/*`, `CMakeLists.txt`, the
generated modules `web/console/ember_console*.js`, `web/console/audio.js`, `web/console/render.js`,
`web/console/editor.js` (except the one comment line of section 6, rule 3), the
`ide_lex/history/sym/assist/nav/find/md.js` parts, the sprite plan's `ide_sprite*.js`, every cart in `console/carts/`,
`console/tests/golden.txt`, `.github/workflows/*`. If MK finds it needs one of these, it stops and reports.

---

## 4. Work spec

### 4.1 Sequence

- **MK0 (wave 0, now, scratch only, `W/mk_work`)**: write `music_kit.js` and `music_kit_test.cjs` there. Start
  from the twin in `W/planner_rev/twin_rev.mjs` (the 2.3 and 2.6 twin semantics) and the generator in
  `W/compose.mjs`, rewritten to the 2.6 API and the 2.9 rules (2.9 holds every table; scratch is only a
  convenience). Run the tests against **copies** of the committed modules (`cp` them into `W/mk_work/`; never
  write in `web/`). Tune the 2.9 tables by measurement: onset counts per mood, pitch ranges, voice maxima.
  Every value MK0 changes is listed in its report, and I copies it into 2.9 at integration, so this plan stays
  the record. Write the goldens. Optionally make listening renders with a scratch renderer such as
  `W/render_wav.mjs` and offer them to the user. They are review aids in scratch only and are never
  committed. Build and test `ide_music.js` against a copy of the page in `W/mk_work/page/` (served by
  `python3 -m http.server` from there, outside the repo).
- **MK1 (wave 1, after CART2 integration has landed and the sprite-editor order is settled, section 6)**: first
  write a manifest of the paths MK may touch, which git does not track yet:
  `find web/console console tools docs/guide/40-console -type f -not -path '*/build*' -print0 | xargs -0 shasum -a 256 | sort -k2 > W/mk_work/manifest_before.txt`
  (from `REPO/`), plus `git diff --stat > W/mk_work/gitdiff_before.txt` for the tracked files. Then copy the
  two JS files and the test into the repo, make the `index.html`, `app.js`, `console.css`, `README.md` and
  `check_console_web.sh` edits of section 3, and run `bash tools/check_console_web.sh .`.
- **MK2**: write the guide subsection (4.5), then `node tools/embed_console_docs.cjs` and `--check`.
- **MK3**: browser checks (5.5), then report. Integration (section 6) re-runs the gates and publishes the
  page.

### 4.2 The tool UI

Top to bottom inside `#musicBody` (desktop; on phones every row stacks and wraps):

1. **Settings row** (each control is a labelled native control): Preset (select of 2.10, plus "Custom"); Name
   (text input, default `town`, or the next free `song2`, `song3`, ... when taken); Key (C..B); Mode
   (8 labels such as "major (ionian)", "minor (aeolian)", "dorian", "major pentatonic"); Mood; Tempo (select
   5..16 shown as "129 bpm (7 ticks)"); Bars (1, 2, 4, 8); Seed (number input 0..999999) with a **New seed**
   button; Drums and Arpeggio checkboxes; Lead wave (select of 4) and Lead volume (range 1..15).
   - Key, Mode, Tempo, Lead wave and Lead volume call `revoice` (no regeneration; the notes stay).
   - Mood, Bars, Seed, Drums, Arpeggio and Preset call `generate`.
2. **Transport row**: **Play/Stop**, **Generate** (New seed + generate), **Insert into code** (or **Update in
   code** when the tune came from a block that still exists), **Copy**, **Fit voices**, and a status line: `Voices:
   4 of 5` (it goes amber above 5), the bpm and the loop length in seconds. The note area shows "Sound is
   off..." or "Tap to enable sound" (4.3), the last Insert result ("Inserted tune_town, the player and a call
   in tick(). Ctrl+Z undoes it.") and, when Fit voices stops early, its "Could not fit" message (2.6).
3. **Roll** (canvas, horizontally scrollable): 15 lead rows (degrees 0..14, labelled with the note names of the
   current key and mode, tonic rows shaded), then one row each for bass, arpeggio, kick, snare and hat. Bar
   lines, a play cursor while auditioning, and the chord of each bar above it (a Roman numeral, upper case for
   a major triad and lower case for minor in the current mode). A roll tool toggle (radio buttons **Note /
   Hold / Erase**) sits above it.
4. **Lanes**: for each of Lead, Bass, Arpeggio, Drums, Chords: a label, a mono text input holding the row
   exactly as in code, a **Re-roll** button and a **Mute** checkbox (mutes apply to the audition only and are
   never written into code). Invalid characters set `aria-invalid` and show a one-line message
   ("Lead, bar 2 step 7: 'x' is not a degree (use 0-9, a-e, . or -)").
5. **Tunes in this cart**: the 2.8 list with Open buttons, warnings and, when relevant, **Upgrade player**.

### 4.3 Audition

- The twin (`createPlayer`) steps once per 60 Hz tick on a `requestAnimationFrame` accumulator: `TICK_MS =
  1000/60`, at most 4 ticks per frame, the extra time dropped (the RC 4.B.7 rule). Each tick's events (lanes not
  muted) go to `host.audio.play(Int32Array)`. Edits during playback take effect on the next step, like a hot
  swap (2.4 rule 5).
- Play calls `host.hold(true)` and Stop calls `host.hold(false)`. Stop happens on the Stop button, Esc, panel
  close (`hide()`), a cart switch (`host.cartId()` changed), `document.hidden`, and `mount`'s `destroy()`.
- If `host.audio.muted()`, the note says "Sound is off. Turn on Sound in the toolbar to hear the tune." Play still
  runs and moves the cursor. If `!host.audio.running()` one frame after the click (the app's global gesture
  handlers try to unlock on the same click, RC 4.B.12), the note says "Tap to enable sound". The tool never
  unmutes or creates an AudioContext itself.
- The loop restarts at step 0 when it ends; Play always starts at step 0 (v1).

### 4.4 Manual edits

- **Roll**: every click, tap or Enter/Space/Delete key calls `EP.Music.editCell(tune, cell, tool)` (2.6) with
  the current roll tool (Delete and Backspace always use `'erase'`). The pinned result, where `c` is the
  row's current character at that step:

  | Row | `'note'` | `'hold'` | `'erase'` |
  |---|---|---|---|
  | lead (the clicked row gives `deg` 0..14) | the degree's character (`0`-`9`, `a`-`e`): a new onset, which ends the previous note's hold | `.` (extends the note before it) | `-` |
  | bass | cycles `- r t f o`: the next character after `c` in `-rtfo`, wrapping; any other `c` (`.` included) gives `r` | `.` | `-` |
  | arpeggio | cycles `. 2 3 4 -`: the next character after `c` in `.234-`, wrapping; any other `c` gives `2` | `.` | `-` |
  | kick, snare, hat (bit 1, 2, 4) | toggles the bit | toggles the bit | clears the bit |

  For drums, `c` is read as `0` when it is not `1`-`7`; a result of 0 is written `.`. Steps are logical (the
  row index is `step + step / 16`), so `|` is never edited. Touch uses Pointer Events with
  `touch-action: pan-x` on the canvas, so horizontal panning still scrolls the box. A tap edits and a
  horizontal drag scrolls.
- **Chords**: a select per bar above the roll (the 7 degrees with their Roman numerals) calls
  `EP.Music.setChord`. The bass and the arpeggio follow automatically; the lead is not re-snapped (use Re-roll
  on the lead for that).
- **Text**: typing in a lane input calls `EP.Music.setRow`; the tune is used when it validates. Every edit
  re-runs the voice meter.
- **Undo inside the tool**: `EP.Music.makeUndo(50)`, a snapshot stack of the tune (Ctrl/Cmd+Z and
  Ctrl/Cmd+Shift+Z only while focus is in the panel and not in a text input, which keeps its native undo). Every
  change above, Generate, Re-roll, Fit voices and a settings change push one snapshot. The code editor's undo
  covers each Insert as one step.

### 4.5 Docs (`docs/guide/40-console/00-ember-pocket.md`)

The paragraph in "## 7. Sound" that starts "To play a tune, keep a sequencer in globals" is replaced by a
subsection **"### Background music"** (no renumbering of later sections). It covers:

1. A three-step quick start: open **Music**, pick a preset, press **Insert into code**.
2. The one-line integration and the 2.4 table and rules, in plain words (voices, `voice()` before your own
   `tone`, switching, pausing, jingles).
3. The 2.2 row characters as a table, with the `town` example (called a format example, as in 2.2), and how to
   edit a row by hand. Rows must keep their length; a broken row plays rests instead of crashing.
4. Costs in units and bytes (2.5), and that no audio files are involved.

It contains no console brand names (1.3). Then regenerate `ide_docs_data.js`.

### 4.6 Done when (MK)

- [ ] `node console/tests/music_kit_test.cjs "$PWD" "$PWD/web/console/ember_console.js" "$PWD/web/console/ember_console_js.js"`
      prints `music_kit_test: PASS`, with every 5.1 and 5.2 section listed and the timing lines.
- [ ] `bash tools/check_console_web.sh .` exits 0 (CART2's gates, the module checks and the new line).
- [ ] The published runner `$SCRATCH/cart2/tools/console_run` (5.3) on a
      cart built from each preset's output plus the player prints `load rc=0` and no records, and the swap run
      of 5.3 prints no `TRAP`.
- [ ] The 2.5 ms rows hold on copies of both committed modules (means and p99, warm minimum of 3 runs; re-run
      once on a quiet machine before failing; the worst single tick is reported, not gated).
- [ ] The ASCII check (RC 4.B.13 `tr` loop) passes on both new JS files, the test and the guide.
- [ ] `grep -nE 'innerHTML|insertAdjacentHTML|outerHTML *=|document\.write|eval\(|new Function|alert\(|confirm\(|prompt\(|window\.open\(' web/console/music_kit.js web/console/ide_music.js`
      prints nothing.
- [ ] The originality grep (1.3) on the new files, the guide subsection and the panel markup prints nothing. The
      grep pattern lives only in MK's task prompt, so no brand name is written into a repo script. The
      private-name check of CART2 1.4 is run by hand with the name from the task prompt.
- [ ] Every 5.5 browser check passes, or is reported as **deferred to integration** if no browser tool was
      available.
- [ ] The changed-file list equals section 3. `git status` cannot show it (`web/console/`, `console/`, `tools/`
      and `docs/guide/40-console/` are untracked, so it prints whole `??` directories). After MK1 and MK2, MK
      re-runs the 4.1 manifest command into `W/mk_work/manifest_after.txt` and
      `diff W/mk_work/manifest_before.txt W/mk_work/manifest_after.txt` lists exactly the section 3 files MK
      created or changed (new files appear as added lines). MK changes no tracked file, so any change in
      `git diff --stat` against `W/mk_work/gitdiff_before.txt` belongs to another worker. Any such file, or
      any manifest line outside section 3, is named in MK's report with the reason.

---

## 5. Test plan

### 5.1 `console/tests/music_kit_test.cjs <REPO> [module.js ...]`: pure sections (no module needed)

It loads `web/console/ide_lex.js`, `web/console/ide_sym.js` and `web/console/music_kit.js`, in that order, with
node `vm` into a fake `window`. Every section prints `ok <name>` or `FAIL <name>: <detail>`, and the last line
is `music_kit_test: PASS` or `FAIL` (exit 1). Sections are named, and other parts of this plan cite them by name.

1. **`player_text`**: `EP.Music.PLAYER` is 4,442 bytes and 125 lines, ASCII, ends with LF, and its FNV-1a 32 is
   `0xa7e7be71` (the hash of `W/review/player_tw.ember`, which is the 2.3 text byte for byte).
2. **`determinism`**: `generate(p)` twice gives identical `print()`; the 16 golden sets below match their two
   FNV values; the generator never calls `Math.random` (temporarily replace it with a throwing function). The
   event-stream FNV is the FNV-1a 32 of the text `t,wave,f0,f1,ms,vol\n` for every event of
   `simulate(tune, 3600)`, in order.

   **Golden sets** (pinned; built and coverage-checked by `W/planner_rev/golden.py`). Every set has `rolls`
   `0.0.0.0.0` and the mood's lead wave and volume (`MW`, `MV`, 2.9). Tense sets with the arpeggio on still get
   none (2.9). MK0 fills the two hash columns once and they then freeze (`GEN` rule, 2.9):

   | # | name (id) | mood | key | mode | bars | seed | tps | drums | arp | `print` FNV | events FNV |
   |---|---|---|---|---|---|---|---|---|---|---|---|
   | 1 | `g01` (1) | calm | F (5) | major pentatonic (6) | 4 | 1 | 10 | off | on | MK0 | MK0 |
   | 2 | `g02` (2) | calm | C (0) | ionian (0) | 1 | 42 | 5 | on | on | MK0 | MK0 |
   | 3 | `g03` (3) | calm | A (9) | minor pentatonic (7) | 8 | 777 | 10 | on | off | MK0 | MK0 |
   | 4 | `g04` (4) | calm | D (2) | lydian (3) | 2 | 123456 | 16 | off | off | MK0 | MK0 |
   | 5 | `g05` (5) | tense | E (4) | phrygian (2) | 4 | 777 | 7 | on | off | MK0 | MK0 |
   | 6 | `g06` (6) | tense | A (9) | aeolian (5) | 8 | 31337 | 7 | on | on | MK0 | MK0 |
   | 7 | `g07` (7) | tense | C# (1) | dorian (1) | 1 | 9 | 16 | off | on | MK0 | MK0 |
   | 8 | `g08` (8) | tense | B (11) | mixolydian (4) | 2 | 2024 | 7 | on | off | MK0 | MK0 |
   | 9 | `g09` (9) | upbeat | G (7) | mixolydian (4) | 4 | 5 | 6 | on | on | MK0 | MK0 |
   | 10 | `g10` (10) | upbeat | C (0) | ionian (0) | 8 | 64 | 6 | on | on | MK0 | MK0 |
   | 11 | `g11` (11) | upbeat | F# (6) | major pentatonic (6) | 2 | 999999 | 5 | off | on | MK0 | MK0 |
   | 12 | `g12` (12) | upbeat | D# (3) | aeolian (5) | 1 | 0 | 6 | on | off | MK0 | MK0 |
   | 13 | `g13` (13) | wistful | D (2) | dorian (1) | 4 | 11 | 10 | on | on | MK0 | MK0 |
   | 14 | `g14` (14) | wistful | A (9) | aeolian (5) | 8 | 808 | 10 | off | on | MK0 | MK0 |
   | 15 | `g15` (15) | wistful | G# (8) | minor pentatonic (7) | 2 | 3 | 10 | on | off | MK0 | MK0 |
   | 16 | `g16` (16) | wistful | E (4) | phrygian (2) | 1 | 65535 | 10 | off | off | MK0 | MK0 |

3. **`format`**: for every golden tune, 200 random parameter sets (seeded loop) and one worst-case tune (a
   24-character name, id 999, seed 999999, roll counters 999, key A#, major pentatonic, lead triangle volume
   15, `tps` 16, 8 bars): `validate` is empty, every row is `bars * 17 - 1` long with `|` at 16, 33, ...,
   `parse(print(t)).tune` deep-equals `t`, the re-print is identical, and every 8-bar `print()` is at most
   1,100 bytes (2.5).
4. **`music_rules`**, on the golden and random tunes: lead pitch classes are in the mode's melody mask;
   strong-beat lead onsets are chord tones of their bar (unless no chord tone is in the mask within +-3),
   **except the loop's last onset**, where the cadence rule wins; bass pitch classes are in the parent scale;
   the loop's last lead onset has `d % 7` in `{0, 2, 4}`; the onset density `n64 = trunc(onsets * 64 / steps)`
   (steps = `bars * 16`) is in 8..48 for every tune and at least 10 for calm tunes of 2 bars or more (the 2.9
   templates give 8..16 for calm, 20..24 tense, 32..40 upbeat and 12..20 wistful; MK0 adjusts these limits
   with the tables if it retunes them); `voices(simulate(t, 2 loops)).max <= 5`; at most 6 events per tick.
5. **`parse_rejects`**: a table of broken blocks gives a non-null error with the right line: missing end
   marker; extra or missing argument; a name with a capital, a dash or a quote; a row containing `"`; `\n` in
   a row; non-integer key; a different function name than the marker. Rows with wrong lengths or bad
   characters parse but `validate` flags them, and so does an integer such as `-1` (it parses).
6. **`validate_numbers`**: each of id 0 and 1000, `tps` 1 and 31, key -1 and 12, mode 8, lead wave -1 and 4,
   lead volume 0 and 16 gives exactly one error with the right `lane`; lead wave 0..3 and volume 1..15 give
   none.
7. **`insert`**: `planInsert` expected-output cases, as exact before/after strings in the test:
   - an empty cart;
   - a cart with only `@on_tick` (the call is added and the tune and player go after it), and the same with a
     one-line body `fn tick() { cls(1); }`;
   - an `@on_tick` that already calls `tune_old();` at depth 1 (replaced, and `msg` names `tune_old();`); one
     that calls a tune only inside an `if` (body untouched, with the message); one that calls two tunes
     (untouched, with the message);
   - the caret inside a function, inside a `/* */` comment and inside a sprite raw string (case 3 anchor);
   - the caret inside `namespace foo { fn a() {} }` (the anchor is before the namespace and the inserted text
     is outside it); a cart whose only `@on_tick` is inside a namespace (case 3, with the "Add tune_town();"
     message);
   - an update of an existing block (only that block changes);
   - an existing v1 player (not duplicated) and a fake `v0` player (Upgrade path, a separate result);
   - collisions: a user `fn music_sfx`, a user `global mu_s`, an existing `fn tune_town` outside a block, and
     a user `global tune_town: i64 = 0;` placed after the block's own `fn tune_town` (refused, although
     `sym.byName` holds only the first); `namespace a { fn tune_town() {} }` is **not** a collision;
   - a damaged player (begin without end);
   - markers that do not count (2.6 marker rule): a whole `// @tune x begin` ... `// @tune x end` pair inside
     a `/* */` comment and inside a sprite raw string (`findBlocks` lists neither), and a player begin marker
     inside a block comment (`findPlayer` finds nothing, so the player is inserted).

   For each case, the applied result is `src.slice(0, at) + ins + src.slice(at + del.length)`, and that result
   equals the expected text.
8. **`injection`**: names `a"b`, `x(); evil`, `Town`, a 25-character name, and rows containing `"`, `\`, `\n` or
   `/*` are refused by `print` (it throws), and `planInsert` returns `ok: false`.
9. **`edits`**: `editCell` for every row and tool of the 4.4 table, starting from `.`, `-`, a digit and a junk
   character, against expected strings; five `'note'` clicks on a bass cell starting at `-` and on an
   arpeggio cell starting at `.` return to the start; two drum toggles restore the row; steps 15 and 16 edit
   the characters on either side of the first `|`, which never changes. `setChord` changes one chord
   character only; `setRow` stores the text as given. `makeUndo(50)`: 60 pushes keep the last 50; undo and
   redo return snapshots in order; a push after an undo clears the redo side.
10. **`fit_voices`**: every golden tune is already fitted (`ok` true, `removed` 0). Three hand-made tunes that
    the first draft's rule could not fit all end `ok` true with `voices(...).max <= 5` and unchanged lead and
    bass rows: (a) an arpeggio digit at step 5 of a bar (step 0 is `.`), with a hat and a snare on every step
    at `tps` 5; (b) `tps` 2 with a lead and a bass onset on every step and a snare (no other drum) on every step
    except the fill steps; (c) `tps` 2 with a lead and a bass onset and all three drum bits on every step.
    Tune (c) with `opts.maxRounds = 1` returns `ok` false and a message matching the 2.6 template
    (`/^Could not fit: \d+ voices at bar \d+ step \d+; remove a note there$/`).
11. **`ui_load`**: `vm`-load `web/console/ide_music.js` into a context whose `window` holds only `EP` (with
    `EP.Music`) and which has no `document`: loading throws nothing, defines `EP.MusicUI.mount`, and adds no
    other key to `window` or `window.EP` (key lists compared before and after).
12. **Timing lines** (information): generate+print ms per tune, average and worst.

### 5.2 Module sections (run once per module argument)

13. **`twin_equal`**: the `W/planner_rev/twin_rev.mjs` scheme, made permanent. One cart holds the player, the
    16 golden tunes (ids 1..16) and the four probe tunes below (ids 17..20), copied into the test as literals.
    A and B are the measured-table tunes; C is malformed (short rows, junk characters, chord `0x9`, key 15,
    mode 9, `tps` 1, **lead wave 7 and volume 40**); D has **lead wave -1** and a `\n` escape inside every row
    and the chord string. The test writes D's cart text with its own escaper, since `print` refuses such rows,
    and gives the twin the same rows with a real newline (byte 10) where the cart text has `\n`. The probes'
    scratch ids were 1 to 4; only the ids differ here.

    ```
    A  id 17  tps 7  key 9  mode 5  lead wave 3  volume 5   chords "0564"
       lead  "7...7.9.b...b.9.|2...2...2.3.5...|8...8.a.a...a.8.|4...4...4.5.6..."
       bass  "r..r..r.r..r..o.|r..r..r.r..r..o.|r..r..r.r..r..o.|r..r..r.r..r..o."
       arp   "3...............|-...............|3...............|-..............."
       drums "5005241410406040|5005241411406040|5005241410406040|5005241411406062"
    B  id 18  tps 6  key 7  mode 6  lead wave 1  volume 6   chords "03450314"
       lead  "4...2...0...----|4.5.4...2.......|0...1...2...4...|5.......4.......|4...2...0...----|4.5.4...2.......|7...5...4...2...|0..............."
       bass  "r...f...o...f...|r...f...o...f...|r...f...o...f...|r...t...f...r...|r...f...o...f...|r...f...o...f...|r...f...o...f...|r.......r......."
       arp   "2...............|................|2...............|-...............|2...............|................|2...............|-..............."
       drums "1040204010402044|1040204010402044|1040204010402044|1040204010402266|1040204010402044|1040204010402044|1040204010402044|1040204010426677"
    C  id 19  tps 1  key 15  mode 9  lead wave 7  volume 40  chords "0x9"
       lead "0..1..2zz|3"   bass "rqfo"   arp "4"   drums "7777|8"
    D  id 20  tps 3  key 2  mode 1  lead wave -1  volume 9  chords "04\n5"
       lead "0.2.\n4...5.6.7.|8.."   bass "r.f.\no...|t"   arp "2\n3...|-"   drums "5.\n2.4.7|1"
    ```

    With `N` tunes (20), the `@on_tick` script plays each tune for 120 frames in turn and then B for 300 more,
    so it runs `120 * N + 300` ticks (2,700). It calls `textscale` 1, 2, 3, 4 in turn every 600 frames (the
    2.3 row-length rule at every scale), makes a second tune call in the same frame every 50 frames, calls
    `music_sfx` twice (once with wave 9 and volume 20, which the natives clamp), and `music_volume` 6 / 0 / 15.
    Read every record after each `ec_tick` through the ABI and compare it with the twin's events for the same
    script: identical, in order. Zero traps.
14. **`budget`**: for each golden tune, a cart with only `tune_x();` in `@on_tick`, 3,600 ticks: the 2.5 avg,
    max and events gates; `@entry` units <= 10; and on every tick the records equal the events of
    `simulate(tune, 3600)` for that tick, in order. 3,600 ticks cover at least two whole loops of every golden
    tune (the longest loop is 8 bars at `tps` 10, 1,280 ticks), so later bars, chord changes, cadences and loop
    wraps are all compared. The 2.5 timing lines (mean, p99 and worst ms per tick, warm minimum of 3 runs)
    come from the golden tune with the highest average units.
15. **`hot_swap`**: load an 8-bar tune, tick to step 100, hot-swap (keep-state load) to the same tune cut to 2
    bars, tick 300 more: no trap and events continue. Swap again to a version with one row cut short in the
    middle: no trap.
16. **`shipped_carts`**: for each cart embedded in the module (`ec_cart_*`), run `planInsert` (case 2 when it has
    one top-level `@on_tick`, else case 3) with the "Hearth" preset tune and `addCall` on. Load the result **in
    the module only** (nothing is written to disk) with the test seed, next to a baseline run of the
    unmodified cart. Both runs get 1,300 ticks with no input (two Hearth loops: 4 bars at `tps` 10 is 640
    ticks). Expect load rc 0, no diagnostics and no trap. On every tick, the modified cart's records must
    equal, as a multiset, the baseline's records plus the twin's events for that tick (`simulate(tune,
    1300)`). The framebuffer FNV after each tick must equal the baseline's. This proves the reserved names do
    not collide with LAST EMBER, HELLO or HOMEFIRE. It also proves the music changes neither the cart's own
    sounds (rule 2 of 2.4, sticky voice) nor its picture or random sequence.

### 5.3 `console_run` checks (MK's done-when and integration; scratch carts only)

The runner is CART2's published CLI, `$SCRATCH/cart2/tools/console_run`
(arm64), which receives the CART2 11.1 item 7 fixes. `W/console_run` is a private copy used while planning and is
not used for these checks.

```
# 1. each preset: a cart = PLAYER + the tune + "@on_tick fn tick() { tune_x(); }"
$SCRATCH/cart2/tools/console_run W/mk_work/preset_<n>.ember --ticks 3600 --quiet      # load rc=0, no records, avg/max within 2.5
# 2. hot swap to a shorter tune mid-loop
$SCRATCH/cart2/tools/console_run W/mk_work/preset_6.ember --ticks 1200 --quiet --swap W/mk_work/preset_6_short.ember@500   # no TRAP line
```

### 5.4 Gates in `tools/check_console_web.sh`

These are CART2's 4.E.12 gates, unchanged. They already cover the new files: `node --check`, ASCII, the
forbidden-API grep, and `loadScript` targets exist. One new step runs before the module checks:

```bash
node "$ROOT/console/tests/music_kit_test.cjs" "$ROOT" "$ROOT/web/console/ember_console.js" \
     "$ROOT/web/console/ember_console_js.js" > "$LOGDIR/music.log" 2>&1 || rc=1
cat "$LOGDIR/music.log"
grep -q '^music_kit_test: PASS$' "$LOGDIR/music.log" || { echo '::error::music_kit_test failed'; rc=1; }
```

### 5.5 Browser checks (Browser pane on `python3 -m http.server 8767 -d web/console`, run in the background from `REPO/`)

1. Boot: the network list shows no `music_kit.js` or `ide_music.js` before the Music panel opens. After the
   first open, both are loaded exactly once (closing and reopening the panel loads nothing).
2. `#mock` and the real module: the panel renders at desktop width and at 375 px, and
   `document.documentElement.scrollWidth <= innerWidth`.
3. With Sound on: Play changes the chip to PAUSED, and `audio.play` receives events. Check this with a
   temporary wrapper installed from the Browser pane's JS console (never committed): about 4 to 6 records per
   step at the preset's rate. Stop restores the previous run state. Pressing Run while auditioning wins. A cart
   switch stops the audition.
4. With Sound off: Play shows the "Sound is off" note, the cursor moves and no error appears.
5. Insert on LAST EMBER (in the page only; the repo cart is never saved): one Ctrl+Z removes the tune, the
   player and the call together; Ctrl+Shift+Z restores them. Within 2 s of the compile the cart queues music
   records, checked by sampling `EP.App.M._ec_audio_count()` after ticks from the JS console. The game keeps
   running at its usual units (perf readout up by under 2k).
6. Round trip: with the caret in the inserted block, opening the panel opens that tune. Change a chord and
   press Update: only the block changes, as one undo step. Edit a row by hand so it is too short: the list shows
   a warning, the game keeps running (no trap) and Update refuses until the row is fixed.
7. Roll: mouse and keyboard edits (arrows, Enter, Delete) and the live-region text. At 375 px on a coarse
   pointer, taps edit, horizontal drags scroll, targets are at least 44 px, and focusing a lane input does not
   zoom the page.
8. Dark, light and both `data-theme` overrides: the panel uses the right tokens. No console errors anywhere.
9. Audition timing: the worst twin step is <= 0.5 ms (`performance.now()` from the JS console).

---

## 6. Sequencing and coordination

- **After HOMEFIRE.** MK1 starts only after CART2's wave 2 has landed. By then `editor.ext`, `EP.IDE`,
  `EP.Sym`, the `loadScript` gate, the Docs panel and the docs embed exist and are stable. MK0 (scratch) can run
  now.
- **With the sprite editor** (`plan_SPRITE_EDITOR.md`, read on 2026-12-08). It adds an eager `ide_sprite.js`
  (an `EP.IDE` part with a toolbar **Sprite** button and Alt+P), a lazy `ide_sprite_ui.js` overlay panel over
  the editor box, the edit kind `sprite`, `ext.peek` in `editor.js` and `h.peek` in `ide_history.js`, and four
  new `EP.IDE.attach` options. Its wave S1 starts after CART2 integration, as MK1 does. The two plans share
  `index.html`, `app.js`, `console.css`, `README.md`, the guide and the docs embed, and touch nothing else of
  each other's. Rules:
  1. They never run wave 1 at the same time on those shared files. Either one worker owns the shared files
     for both plans, or the plans run one after the other. The integrator picks the order (10, decision 5).
     The suggested order is sprite editor first, because it replaces a daily pain (drawing sprites as text).
  2. No shared loading helper is required: the sprite UI loads through its own memoised `loadSpriteUI()` option
     and the Music panel through the 2.7 `toggle` hook. Each adds its own `loadScript('<file>')` literals, and
     both are covered by the CART2 4.E.12 gate. MK does not use the `EP.IDE` options the sprite plan adds. The
     one shared piece is the app.js `palette()` getter (2.7): the sprite plan passes it as `opts.palette` and
     the Music panel as `musicHost.palette`. Whichever plan lands first writes it once.
  3. Edit kinds: `music` here and `sprite` there. Both are single-step kinds. The sprite plan edits the kind-list
     comment in `editor.js`. If it has landed, MK adds `music` to that comment (a comment-only edit, the one
     exception to "MK does not touch editor.js"); if not, the integrator does.
  4. Layout: the sprite panel overlays the editor box, and the Music panel is a `<details>` below the editor
     after Docs (order: Log, Docs, Music). An Insert from the Music panel while the sprite overlay is open is an
     ordinary edit, which the sprite panel already follows through its `edit` handler.
- **Integration (one agent, after MK reports):** re-run 4.6 and 5.5. Run `node tools/embed_console_docs.cjs
  --check`, `bash tools/check_console_web.sh .` and the 1.3 and CART2 1.4 greps. Fill in section 11 (measured
  units, sizes, the golden FNVs, browser results), copy any 2.9 table values MK0 retuned into 2.9, and write
  the 2.12 deltas into RC and CART2. Then, when the user asks, publish the page (Pages, Cloudflare
  Pages and the claude.ai artifact, as RC and CART2 describe; the artifact must include both lazy files, which
  `index.html` does not name). No module rebuild is needed, because no core or cart file
  changed.

---

## 7. Risks and mitigations

| # | Risk | Mitigation |
|---|---|---|
| 1 | Nobody in the automated loop can listen; the music may be dull (the prototype's calm and wistful pieces had 14 to 16 onsets in 64 steps; bars 1 and 3 nearly repeat) | the A B A C phrase plans, per-lane re-roll and manual edits; the 4.4 tools; a listening review by the user in the page before goldens freeze (MK0), and the 2.9 tables may be retuned until then |
| 2 | Music and effects steal each other's voices (`audio.js` has no priority) | the 5-voice budget and `fitVoices`; `music_sfx` ducking; rule 3 of 2.4 tells creators what gets cut |
| 3 | A hand-edited tune traps the game | the player measures row lengths with `textw` (a newline can only shorten the measured length) and clamps everything; tested with malformed tunes C and D, every text scale and a shorter hot swap (`twin_equal`, `hot_swap`) |
| 4 | JS twin and ember player drift apart (for example `>>` vs `>>>`, `Math.floor` vs truncation, a missing native clamp) | `twin_equal` and the per-tick compare in `budget` on both modules in every gate run; the twin applies the native clamps to every event (2.3); the player text is pinned and compared with this plan (`player_text`) |
| 5 | rAF batching: on a slow or throttled page several ticks drain in one frame, so their notes start together and concurrency briefly rises | the budget of 5 leaves 3 spare voices; the twin model ignores batching on purpose (same as the game) |
| 6 | The sticky `voice()` changed by the player breaks a cart that sets a voice once and then only calls `beep` | rule 2 of 2.4 and the guide; the `shipped_carts` gate (5.2) on the embedded carts (1,300 ticks with no input, so sounds that need input are not exercised). Today every `tone` and `beep` call in LAST EMBER, HELLO and HOMEFIRE's work copy follows a `voice()` call in the same function (checked 2026-12-08); CART2 does not pin this |
| 7 | Reserved-name collisions with a creator's code | `planInsert` refuses with the clashing name; `shipped_carts` test |
| 8 | Insert lands inside a function or comment | the anchor rules of 2.8 use `EP.Sym` ranges from the lexer; insert tests cover comments and raw strings |
| 9 | One-step undo across three places makes a large diff and a slow re-highlight | case 2 puts the tune right after `@on_tick`, so the range is the `@on_tick` body plus the new text; case 3 is one contiguous insert |
| 10 | Cost in a tight cart. HOMEFIRE targets a 40,000-unit mean and, per CART2 2.12, a wasm2js mean <= 4.0 ms and worst <= 100 ms | music costs about 400 to 500 units on average and under 2,500 on a step tick; in time, about 0.02 ms (wasm EH) and **about 0.04 ms on wasm2js** (about 1% of HOMEFIRE's 4 ms row), p99 about 0.3 ms; the 2.5 ms gates; contingency 8.3 |
| 11 | Source size: HOMEFIRE's work copy was 156,581 bytes at review time (the snapshot of section 12, row F4) and 159,128 bytes at 09:04 on 2026-12-08, and CART2 wave 1 is still editing it; its own cap is 160,000 bytes (CART2 2.12). The player plus one tune and its call is about 5.1 KB (4-bar) to 5.4 KB (8-bar), which would take the snapshot to about 161.7 KB and the 09:04 copy to about 164.2 KB | no shipped cart changes under this plan; decision 2 in section 10; the cap figure is re-derived from HOMEFIRE's final size at integration |
| 12 | Shared page files with the sprite editor | section 6 rules |
| 13 | Autoplay policy and mute: the audition is silent with no visible reason | the 4.3 notes; the app's gesture unlock runs on the Play click itself |
| 14 | The player's row length depends on `textw` (2.3); a change to the font metrics or to `textw` would change it | RC 2.5 and 2.7 pin `textw`; `twin_equal` runs at text scales 1 to 4 on both modules in every gate run; the 2.12 delta adds a note to RC 2.7 |

---

## 8. Pre-decided contingencies

1. **The arpeggio sounds harsh** (user review): set it off by default in every mood and preset. The lane, the
   player and the format stay, so creators can still switch it on.
2. **Roll editing runs late or misbehaves on phones**: ship the roll read-only (cursor and display), with the
   lane text inputs, chord selects and Re-roll as the editing surface. Report the cut.
3. **The player is too slow on wasm2js** (an integrated cart misses its CART2 2.12 ms rows because of the music,
   or 2.5's wasm2js rows fail on a quiet machine). The pinned player already measures rows with `textw`, which
   brings it within about 1.3 times the lean player's units (399 against 315 on tune A, 495 against 385 on
   tune B; the lean player also has no clamps or volume scaling). Its `mu_play`
   measures each row once per step tick, except the chord row (twice), and each `mu_len` makes two `textw`
   calls (one for `"a"`), so a step tick makes 12. A v2 player would measure `textw("a")` and the chord row
   once per step tick and pass them on (6 `textw` calls); `mu_run` is the other remaining cost. That needs the
   player version bumped, a new pinned text and hash, the twin unchanged (same semantics), and `twin_equal`,
   `budget` and `hot_swap` re-run. The lean player without any length check is **not** shipped, because it
   traps on a broken row (decision 3 in section 10). The guide recommends 4-bar tunes, and stopping the tune
   call when no music is wanted (`music_volume(0)` silences the music but costs the same units).
4. **`fitVoices` cannot reach 5** for a generated tune or a preset: this should not happen, since lead, bass
   and arpeggio sound at most one voice each in the tool's `tps` range (2.9). Treat it as a generator bug, and
   MK fixes the rule before the goldens are written. For hand-edited rows the pass may stop early
   (`opts.maxRounds` or nothing removable at the over-budget tick); the panel then shows the 2.6 "Could not
   fit" message, and the user edits the named step.
5. **The lazy hook conflicts with an app.js helper that landed first** (from CART2 or the sprite plan): use
   that helper and adapt the 2.7 host object to it. The host members stay as pinned, and `palette` stays the
   one shared getter of 2.7.
6. **No browser tool is available to MK**: every 5.5 item is reported as deferred to integration, and node
   tests and `console_run` still gate.
7. **CART2 cut the docs embed** (`tools/embed_console_docs.cjs` or `ide_docs_data.js` absent at MK1): MK edits
   only the guide and skips the regeneration step, and 4.6 drops that check.

---

## 9. Deferred (later work; not part of this build)

- **Live generator in the cart** (MK-LIVE): the prototype's `music_start` / `music_tick` (about 8 KB of source,
  53k units per generation, measured), producing the same rows at run time, for example a new tune every
  in-game day from the day number as the seed. It needs the twin-equal test extended to the generator. This is
  decision 1 in section 10.
- **Swing** (odd steps longer by 1 or 2 ticks), **3/4 time** (12-step bars), and **tempo or key changes inside
  a song**.
- **Song form beyond 8 bars**: an order list of patterns (verse / chorus) and switching on a bar boundary.
- **More voices per tune**: a counter-melody lane, per-tune drum volumes and kits, slides or vibrato from the
  `tone` f0 to f1 sweep, an echo lane (repeat at a lower volume).
- **An SFX maker** in the same panel family: presets for jump, coin, hit and explosion, with mutation, writing
  `music_sfx` calls (the idea comes from jsfxr, 1.5).
- **More moods and presets** (decision 4), such as Spooky or Heroic. Each needs its own 2.9 table rows and
  golden tunes.
- **An editor lint part** that marks a broken tune row in the gutter while typing.
- **Markov melody tables** or a **1/f degree source** as a second melody engine (1.5).
- **Background music in the shipped carts** (decision 2): a cozy tune for HOMEFIRE (Hearth preset) and a title
  tune for LAST EMBER. It needs the carts' owners, the golden rules and the module rebuild.
- Never: audio files, WAV or MIDI export, sample playback.

---

## 10. Decisions for the user

**Ruling (user, 2026-12-08): use the defaults.** The generator runs in the tool only. No background music is
added to the shipped carts this round. The player is the robust one of 2.3. The four moods and six presets of
2.10 ship as they are, with more moods deferred (9). The sprite editor goes first: MK1 starts after its wave S1
and S2 have landed. MK0 (scratch) may run now.

1. **Generator in the tool only (default), or also in the cart?** In the tool only, carts stay small and
   cheap. In the cart as well, a game could make new tunes while it runs (about 8 KB more, and a 53k-unit spike
   each time it generates).
2. **Background music in the shipped carts this round?** Default: no; the tool ships first and the user
   auditions. The player and a 4-bar tune add about 5.1 KB. HOMEFIRE's work copy was 156,581 bytes at review
   time (about 161.7 KB with the tune) and 159,128 bytes at 09:04 on 2026-12-08 (about 164.2 KB), and CART2
   wave 1 is still editing it. Either way it would pass its 160,000-byte self-cap, so the cap would rise or the
   cart would be trimmed. The new cap figure is re-derived from HOMEFIRE's final size at integration, with room
   for the tune. LAST EMBER and HOMEFIRE changes also mean new golden lines and rebuilt modules.
3. **Player robustness (default: robust).** The pinned player never traps on a broken tune row. Since it now
   measures rows with the existing `textw` native, it costs about 400 to 500 units per tick on average (about
   0.04 ms on the wasm2js fallback, 0.02 ms on the main module). A lean player without the check (measured
   without the clamps and volume scaling too) would save at most about 85 units per tick on a 4-bar tune and 110
   on an 8-bar tune, and would trap the game on a miscounted row. The recommendation is to keep the robust
   player; the choice now costs almost nothing.
4. **Moods and presets.** Four moods (Calm, Tense, Upbeat, Wistful) and six presets (2.10). Add more, such as
   Spooky or Heroic, now or later?
5. **Order with the sprite editor.** Suggested: sprite editor first, then music. Alternatively one worker owns
   the shared page files for both.

---

## 11. Results (filled in at integration)

(empty)

---

## 12. Review notes

Independent review of 2026-12-08 (verdict "needs fixes"; its scratch evidence is in `W/review/`). Every blocker
and major is fixed. The minors are fixed too, three of them in a different way from the review's suggestion,
as noted below. The review text this planner received was cut off inside the evidence of the spec-document
deltas minor (row 12). The two minors after it (stale or mis-attributed numbers, and implementer nits,
numbered 12 and 13 in the text the follow-up received) were applied in a follow-up pass on 2026-12-08. Rows F1
to F9 record them; the F labels avoid a clash with this table's own row 12. A second follow-up review on the
same day led to the changes listed after the table.

| # | Severity | Item | What changed |
|---|---|---|---|
| 1 | major | The 2.5 size gate (900 bytes for 8 bars) could never pass; the Sizes row was wrong | Gate set to 1,100 bytes for 8 bars, comments included. Measured sizes pinned (458 / 528 / 666 / 942 bytes for 1 / 2 / 4 / 8 bars; worst case about 1,060, `W/planner_rev/sizes.py`). To make the gate provable, the summary-line template is now pinned (2.2), seeds are bounded to 0..999999 and roll counters to 0..999 (2.1), and `format` checks a worst-case tune. Byte estimates in risk 11 and decision 2 corrected (about 5.1 to 5.4 KB for the player plus one tune) |
| 2 | major | Generator data lived only in scratch | 2.9 now holds `RHY` (12 templates), `BPT` (8 patterns), `MASK` (55, 93), `MW`, `MV` and `MTPS`, and 5.1 holds the 16 golden parameter sets (coverage asserted by `W/planner_rev/golden.py`). Calm `tps` is **10** (the prototype's `MTPS` said 9); 10 is the Hearth preset's tempo, and the plan already used it. The four `twin_equal` probe tunes (A to D) are pinned in 5.2 as well |
| 3 | major | The twin and the cart disagreed on an out-of-range lead wave | Fixed in the twin, not the player: the twin applies the native clamps to every event (2.3, 2.6). The twin must model the clamps anyway for `music_sfx`, whose wave and volume come from the creator, and leaving the player text alone keeps every measurement valid. `validate` flags lead wave outside 0..3 and volume outside 1..15 (and the other numbers). `twin_equal` gets tune C with wave 7 and volume 40, and tune D with wave -1. Probe: 794 of 794 events identical (`W/planner_rev/twin_rev.mjs`) |
| 4 | major | `textw` gives a trap-free row length at a fraction of the cost | **Adopted** before freezing v1. 2.3 is now `W/review/player_tw.ember` (4,442 bytes, 125 lines, `0xa7e7be71`; checked by extracting the fenced text from this plan). The measured table, 1.4, 2.4 rule 7, 2.5 gates, decision 3, contingency 8.3 and risks 3 and 10 are updated, and risk 14 and the RC 2.7 note (2.12) record the coupling. The 2.3 "never calls a drawing native" sentence now says `textw` only measures. One addition the review did not spell out: the twin's row length must be the longest newline-free run, not the string length, or it would disagree with the cart on a row holding a `\n` escape; this is pinned in 2.3 and 2.6 and covered by tune D and by `twin_equal` at text scales 1 to 4 |
| 5 | minor | Twin-vs-cart coverage was thin | `twin_equal` runs `120 * N + 300` ticks (N = 20 tunes, so 2,700) and steps through text scales 1 to 4. `budget` compares every tick with `simulate(tune, 3600)`, which covers at least two loops of every golden tune (no golden tune is 8 bars at `tps` 16; the longest golden loop is 1,280 ticks). `shipped_carts` runs 1,300 ticks |
| 6 | minor | The wasm2js worst-tick gate measured machine noise | The gate is now wasm2js mean <= 0.25 ms and p99 <= 2 ms (warm minimum of 3 runs); the worst tick is information only. This planner's re-run (load about 5) saw worst ticks from 0.6 to 128 ms on the same carts |
| 7 | minor | `fitVoices` could loop forever on hand-edited rows | The removal rule now removes an event **sounding at the over-budget tick** (hat, fill snare, arpeggio via the digit in effect, kick, any snare), so every round deletes an event; plus `opts.maxRounds` and a stop when nothing at that tick is removable, with the pinned "Could not fit" message (2.6, 2.9, 8.4). Different from the review's suggestion: it asked for a test with a row that cannot be fitted. Under the new rule no such row exists (lead plus bass sound at most 4 voices), so `fit_voices` tests the stop path with `opts.maxRounds = 1` and tests three hand-made rows that the first draft's rule could not fit |
| 8 | minor | The lead rule order and the onset limits were not pinned | 2.9 pins the order: walk, mask step, drone fix (best effort), strong-beat snap, the `A'` re-draw (which re-runs the mask step, drone fix and snap), and the cadence last, together with the draw order. `music_rules` exempts the loop's last onset from the strong-beat check, because the cadence wins. The onset limits are normalised as `trunc(onsets * 64 / steps)`. The lower bound is 8, not 6, because that is the templates' true floor (a 1-bar calm tune on template 0); calm needs at least 10 from 2 bars up |
| 9 | minor | Some `planInsert` details were ambiguous | (a) Only one tune call at depth 1 is replaced, and the message names it; a nested call or two calls leave the body untouched. (b) Collision checks scan `sym.syms` by exact name. (c) Symbols with `::` are skipped, and namespaces become top-level declarations found from `sym.toks`. Different from the review's suggestion: the anchor lands **before** the namespace rather than after its closing brace. That is the general case 3 rule (the declaration that contains the caret), and either way the text stays outside the namespace. A namespaced `@on_tick` does not count for case 2. (d) The marker rule uses `EP.Lex.ctxAt` at column 0 (2.6), so the test also loads `ide_lex.js`; a node `vm` probe (`W/planner_rev/ctx_probe.cjs`) confirmed it returns `code`, `com` and `raw` at the right line starts. Each has an `insert` case |
| 10 | minor | `git status` cannot show the changed files | 4.1 and 4.6 use a `shasum` manifest of the untracked paths, taken before MK1 and diffed after MK2, plus a `git diff --stat` comparison |
| 11 | minor | The UI edit rules had no node test | `editCell`, `setChord`, `setRow` and `makeUndo` moved into `EP.Music` (2.6), with the 4.4 table pinned; `edits` tests them; `ui_load` `vm`-loads `ide_music.js` and checks it adds nothing but `EP.MusicUI` |
| 12 | minor | The spec-document deltas were not listed | New 2.12 lists them for RC 4.B.1, 4.B.3, 2.5 and 2.7 and for CART2 2.13.1, 2.13.2, 2.13.3, 2.14 and 4.E.12. I writes them at integration (section 3 row, section 6) |
| F1 | minor (review 12) | The lean-player numbers came from probe p6, an older player shape | Re-measured with `W/plan_probe/measure.mjs`, 3,600 ticks: `lean_a.ember` avg 315, p50 197, max 1,388; `lean_b.ember` avg 385 (mean 384.7; the review's 384 truncates it), p50 230, max 1,808, the same on the wasm2js module copy. The pinned player's `W/review/tw_a.ember` and `tw_b.ember` re-measured at 399 / 209 / 2,001 and 495 / 242 / 2,421, and the event streams are identical. p6 (284 / 154 / 1,428) also played a sound effect at frame 300 and had 1,332 events, so it was a different cart. The lean carts also lack the clamps, the 2,000 ms cap and the `music_volume` scaling, so their saving (about 85 units on A, 110 on B) is an upper bound on the row check's cost. Updated: the measured table, 1.4 "Player robustness", 8.3 (about 1.3 times, was 1.4) and decision 3 (about 85 and 110, was 115). The trap was re-checked with the published runner: the lean player on tune C prints `TRAP t1 ... @on_tick: bounds check: index out of range` |
| F2 | minor (review 12) | The 2.2 example says `mood=tense` but has an arpeggio, which 2.9 turns off for tense | Marked as a format example: a paragraph after it says the rows are a fixed probe tune (tune A), not generator output, and that the header fields are illustrative; 4.5 item 3 asks the guide to say so. The block is unchanged, so its 666-byte size, the `shape_dot.ember` match and 5.2 tune A stay valid. Not confirmed: whether tune A was first written by hand or by the prototype composer, so the plan does not say "hand-written" |
| F3 | minor (review 12) | 2.4 rule 2 and risk 6 said the HOMEFIRE spec pairs `voice()` with `tone()`; CART2 4.G.6 does not pin that | Re-ran the check (a scratch script that strips comments and strings and finds top-level functions by brace matching). On the 156,581-byte snapshot of HOMEFIRE's work copy (`W/review_sprite/homefire_work_snapshot.ember`) it finds 34 `tone` and `beep` calls (32 and 2) on 27 lines in 12 functions, and every call follows a `voice()` call in the same function; the review's "27" counts lines. The live work copy is still being edited by CART2 wave 1 (row F4); at 09:04 on 2026-12-08 it had 35 calls (33 and 2) in 15 functions, and every one still followed a `voice()` call. LAST EMBER (10 calls) and HELLO (1) pass too. Rule 2 and risk 6 now cite this check and name the `shipped_carts` gate (5.2) as the enforcement |
| F4 | minor (review 12) | Use HOMEFIRE's size consistently | The 156,581 bytes used in this plan are the snapshot `W/review_sprite/homefire_work_snapshot.ember` (`wc -c`, 2026-12-08). The live work copy, `$SCRATCH/cart2/g_work/homefire.ember`, is still being edited by CART2 wave 1: it was 159,128 bytes at 09:04 on 2026-12-08. Risk 11, decision 2 and the note below give the snapshot size as a review-time figure and the live size with its time; "about 161.7 KB" (156,581 plus about 5.1 KB) is the snapshot figure. The cap figure in decision 2 is re-derived from HOMEFIRE's final size at integration |
| F5 | minor (review 13a) | If the panel closes while the lazy scripts load, the mount callback still calls `show()` | 2.7: after `mount`, `show()` runs only when `el.musicPanel.open` |
| F6 | minor (review 13b) | The piano roll copied the 16 palette hex values | 2.7 adds one app.js `palette()` getter, a copy of the module's `ec_palette_rgba()` bytes plus `PALETTE_NAMES`, with the same name and return shape as the sprite plan's `opts.palette()` (its 2.8), so the two plans share one function. `musicHost.palette` is that getter; 2.11 draws from it and uses theme tokens only when `rgba` is null. Section 3 (app.js row), section 6 rule 2 and 8.5 updated |
| F7 | minor (review 13c) | 4.6 and 5.3 pointed at the private runner copy `W/console_run` | Both now name the published runner `$SCRATCH/cart2/tools/console_run`, which receives the CART2 11.1 item 7 fixes. Checked: it is arm64, accepts `--quiet` and `--swap FILE@TICK`, and on `W/review/tw_a.ember` prints avg 399 and max 2,001. The evidence line still names `W/console_run`, because that copy produced the planning numbers |
| F8 | minor (review 13d) | The 2.9 seed mix needs `>>> 0` after the 32-bit mask | Already there: 2.9 reads `(... & 0xFFFFFFFF) >>> 0`, then the zero check, as `W/compose.mjs` does. No change |
| F9 | minor (review 13e) | The research table cited no algorithmic-composition survey and no 1/f melody method | 1.5 gains two rows: the Fernandez and Vico survey (JAIR, 2013) and Voss and Clarke on 1/f noise in music (JASA, 1978), with the Voss-McCartney generator as described on Wikipedia's "Pink noise" page. Each row says why v1 does not use it; section 9 names a 1/f source as a possible second melody engine. Checked on 2026-12-08 against the JAIR article page, the arXiv record (volume 48, pages 513-582), Crossref for DOI 10.1121/1.381721 (volume 63, issue 1, pages 258-263) and the Wikipedia article. Ideas only; nothing copied |

Also corrected from the review's notes: the first-draft player is 125 lines (not 124); HOMEFIRE's work copy was
156,581 bytes at review time (row F4); and `music_volume(0)` saves no units (the old 8.3 advice), so the guide
recommends not calling the tune instead.

**Second follow-up review (2026-12-08).** It found stale HOMEFIRE figures and two layout problems. All are fixed:

- **HOMEFIRE figures.** CART2 wave 1 is still editing the live work copy, which was 159,128 bytes at 09:04.
  Rows F3 and F4, risk 11 and decision 2 now name the 156,581-byte snapshot as the measured file and give the
  live figures with their time. Decision 2 no longer names a new cap; it is re-derived at integration.
- **Table cells.** Three rows (1.4 "Tune storage", 2.1 "Row length" and 2.6 `editCell`) had a bare pipe inside
  a code span, which splits the cell in GitHub-flavoured Markdown. The pipe is now escaped.
- **Wrapping.** The 1.5 and section 12 intros were re-wrapped to the file's width.
