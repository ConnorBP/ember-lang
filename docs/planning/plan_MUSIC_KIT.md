# plan_MUSIC_KIT: the Music tool and the console's music natives (v2)

Status: implementation spec **v2**, 2026-12-09, revised the same day after an adversarial review (12.4 maps each
of its 20 issues and 15 missing items to the section, test and commit that answer it). It replaces the v1 spec of
2026-12-08 (git `81ef31a`), whose in-cart player is retired before it ever shipped. This document is **the contract** for the music workers (the
core worker **CW**, the page worker **PW**, the twin worker **MW**; section 6) and the integrator **I**. It builds
on `docs/planning/plan_RETRO_CONSOLE.md` (**RC**) and `docs/planning/plan_CART2_LIFESIM.md` (**CART2**). "RC 2.8"
means section 2.8 of RC; plain numbers such as "2.3" mean sections of this plan. Every RC and CART2 rule stays in
force unless a section here changes it. The commit-by-commit order of phase 2 (the sprite editor, this plan and
the game music) is `docs/planning/plan_PHASE2.md` (landed in commit S0); section 6 summarises it and I copies
the landed commits into section 11.

**The request.** v1 (2026-12-08): research procedural chiptunes in a given key, add a music kit to the page's
editor tools, give game code a very simple way to add music, and use no audio files. v2 (the user, 2026-12-09,
verbatim): "we need to finish up the editor work and a music synth system (to avoid using audio files) for our
console api. After that we can start adding music to both games." So playback moves into the console API (six
natives), every sound the user approved stays exactly as it was, and the games get music after the tools.

**How to read the v2 markers.** Every section heading carries one tag: **[kept]** (v1 text, unchanged),
**[revised]** (v1 text with the edits listed under it), **[rewritten]** or **[new]**. The table "What changed
from v1 and why" below lists each section with its reason.

Paths written `$SCRATCH/...` or `$SESSION_FIXKIT/...` are the author's local scratch folders, which are
not in the repository: set SCRATCH and SESSION_FIXKIT, or write the literal paths, before running a
block that uses them.

Repo root (`REPO/` below): the root of this repository (branch `claude/wasm-retro-console`). **Commits:** each
worker makes a small local commit as each piece passes its gates (the user's standing rule); pushing asks the user
first. Nobody runs `git stash`, `git reset --hard`, `git clean`, or switches the shared worktree to another branch.
**HARD RULE: never run `arch -x86_64` or any x86_64 binary.** node 26.5.0 and 20.18.1 are under
`$HOME/.nvm/versions/node/`; run python with `-I`; macOS has no `timeout` command.

**Start condition.**

1. The display build (natives 40 `backlight` and 41 `light`; its commits `0a2af9c` ... `c5222e0` at the time of
   writing, still in review) has landed on the branch, rebased on the current HEAD with both modules rebuilt. The
   music natives are numbered from 42 (contingency 8.6 otherwise).
2. The sprite editor goes first (v1 decision 5, still the user's ruling). The core commit M1 is prepared in
   parallel and lands between sprite commits, at a hand-over of the shared page files (section 6).

**Evidence (read-only scratch; it may vanish on a reboot, so nothing load-bearing lives only there; phase 2
step P2 copies it to the local branch `wip/editor-tools-wave0`).**

- `W = $SCRATCH/musickit` (also on `wip/editor-tools-wave0` under `wip/music_kit/`): wave 0 of v1:
  `mk_work/web/console/music_kit.js` (generator, voice pass, twin `createPlayer`, print, parse, `planInsert`),
  `ide_music.js`, `ide_music.css`, `console/tests/music_kit_test.cjs`, `music_ui_test.cjs`, `fake_dom.cjs`,
  `dev/host_hook.js`, `goldens.json` (16 `printFnv` and `eventsFnv`), `render_mk.cjs` (an offline model of
  `audio.js`, used for the WAVs the user heard), `renders/` (listening aids, never committed).
- `DNS = $SCRATCH/phase2/design_native_sequencer`: the core prototype. `proto/music_core.diff` (the sequencer, the
  parser and the natives), `proto/console_run_audio.diff` (`--audio FILE`), the arm64 runner
  `proto/console_run_music`, the 22 tune carts (`carts/`), the random and edge tunes (`rand/`), the lifecycle
  harness (`life/`), the game measurements (`games/`), the display-build check (`dcheck/`), the language probes
  (`lang/`).
- `$SCRATCH/phase2/design_synth_channels`: `fake_audio.cjs` (a recording `AudioContext`), `probe_f*.cjs`
  (node-call logs of `audio.js`), `probe_g_wasm2js.cjs` (the timing method of 2.5).
- `$SCRATCH/phase2/design_minimal_api`: the ragged-text list and the `--audio-out` time scheme (5.3).
- `$SCRATCH/phase2/spec_work/ragged/`: 38 strict-format texts (the ragged list plus one text per log template)
  run through `DNS/proto/console_run_music`; `out.txt` is the source of the 5.3 table.
- `$SCRATCH/phase2/crit/probe_node20.cjs`: the reviewer's re-run of the synth design's wasm2js timing under node
  20.18.1 and 26.5.0 (measured table).
- `$SCRATCH/phase2/spec_work/rev2/`: the revision's probes: `floor.cjs` (the cost floor of a tune literal per tick
  on today's two modules), `u_*.ember` and `v_*.ember` (a rejected same-length text charges what an accepted one
  does), `cw_node20.log` (today's `check_console_web.sh` under node 20). Phase 2 step P2 copies them with the rest.

**What changed from v1 and why.**

| Section | v2 | What changed, and why |
|---|---|---|
| header | rewritten | commit as you go (user rule); start condition is the display build plus sprite-first; evidence is the phase 2 prototypes |
| measured table | rewritten | v1's numbers describe the retired in-cart player; v2's come from the core prototype |
| 1.1, 1.2, 1.4 | rewritten | playback moves from a 4,442-byte in-cart player to six natives (the 2026-12-09 request) |
| 1.3 | kept | |
| 1.5 | kept, one note | the MML row's reason now refers to a per-call core parser |
| 2.1 | rewritten | no tune id, no player version, no reserved cart names; queue 32 + 8; native numbers |
| 2.2 | rewritten | the tune is one raw-string text passed to `music()`; the marker line is byte-identical; the summary line changes its last sentence (12, deviation D1) |
| 2.3 | rewritten | the core sequencer replaces the pinned player step for step; the accept path has no hash (must-fix 3); a 4-entry bad-text ring (must-fix 4); the ghost rule at hot swap (must-fix 1); no measurement code (must-fix 6); the 23 log templates with byte-safe echoes (must-fix 9); a duck needs a playing tune and a stop clears it (review) |
| 2.4 | rewritten | natives 42-47 including `music_pause` (must-fix 2); the lifecycle table; cart rules; the per-tick call cost under node 20 (review) |
| 2.5 | rewritten | 0 units per tick; CI gates only exact things and prints time as WARNING lines; time limits live in a local bench, pinned by M1 from its own measurement of this core (review); the voice gate runs the real `audio.js` (review); the gate run time |
| 2.6 | revised | `PLAYER`, `findPlayer`, `planUpgradePlayer`, ids and reserved names removed; `parseText`, `printText` added; `createPlayer` byte-identical, pinned by hash; the lifecycle model carries `mv` and the duck exactly as the core does (review) |
| 2.7 | revised | the hook is wave 0's `installMusicHook(env)` factory, inline in `app.js` between markers so a node test runs the shipped text; the cart-switch call site and the Run/Pause line pinned; options A and B behind query-parameter switches that combine with `#js` (review) |
| 2.8 | rewritten | insert v2, cases 1-5 kept by number; calls in `@entry` and `@on_reload` only when the cart has no music calls (must-fix 5) |
| 2.9 | kept, one note | the generator and the voice pass are the approved sound; `printFnv` is re-frozen |
| 2.10 | kept, hashes and seeds added | the six preset `eventsFnv` are pinned; every preset pins seed 1 and rolls 0.0.0.0.0, and the panel resets them when a preset is picked (review) |
| 2.11 | revised | Esc stops propagation; CSS lives in `console.css`; the injection rule names `"""` |
| 2.12 | rewritten | RC 2.1, 2.5, 2.8, 2.12, 2.13, 2.15 deltas (must-fix 7) |
| 3 | rewritten | core files, modules and (for the options) `audio.js` are now touched; files listed per commit |
| 4.1, 4.5, 4.6 | rewritten | commits M1-M7; the guide's "### Music"; done-when per commit |
| 4.2, 4.3 | revised | wording only (no player, no Upgrade button, no ids) |
| 4.4 | kept | |
| 5 | rewritten | headless `sec_music`, `console_run --audio`, `module_equal`, `parse_text`, `lifecycle_model`, `audio_test` (with a pinned clock), the muted-copy baseline for the games, the local bench `music_bench.cjs`, real-page checks in headless Chrome with one HTTP and one CDP port each |
| 6 | rewritten | the phase 2 order and the shared-file hand-over |
| 7, 8 | rewritten | risks and contingencies of the natives |
| 9 | revised | instrument words wait until the user hears them; re-parse at hot swap added |
| 10 | revised | v1 ruling status; three open choices for the user |
| 11 | empty | |
| 12 | appended | the phase 2 judge's must-fixes and grafts traced to sections, tests and commits; corrections; the adversarial review of this spec (12.4) |

**Measured while planning (v2).** On the core prototype (`DNS`), arm64 native, unless a row says otherwise. The
v1 table (the in-cart player) is in git history at `81ef31a`.

| What | Result |
|---|---|
| Six presets and 16 goldens, `music()` once in `@entry`, and `music()` every tick | 22 of 22 equal the pinned `eventsFnv` in both call styles; record counts equal the v1 player's |
| Random and edge tunes, core against the twin, 1,200 ticks | 206 of 206 equal (200 random; edge: tps 2 and 30, silent and absent lanes, arpeggio rate 4 at tps 5, rests, 16-step holds across `\|`, CRLF and tab indentation) |
| The same code on a copy of the display build's core (natives 40-41 present) | 22 of 22 equal; a cart calling `backlight`, `light` and `music` runs; `validate_native_shapes` passes |
| Lifecycle probes (`DNS/life`) | 16 hash checks, the idle cart and log-once pass: hot swap with the same source (`@entry`-only and per tick), edited rows under the same name, another name, a failed compile, a cold load, `ec_reset`, a trap at tick 100 then resume, volume 7, duck 900, stop and `music_pos`, a full queue, the sticky voice untouched |
| Units | 0 per tick: LAST EMBER and HOMEFIRE avg and max units, frame FNV, `saves0` and their own records are byte-identical with and without a tune. `music()` charges `len >> 3` (a 4-bar text is 359-364 bytes: 45 units); `@entry` with one call rose by 104 units; a call through `tune_x()` costs about 100 units in all (45 charge plus the two calls and the literal) |
| A rejected text of the same length (`tunx` for `tune`) | charges exactly what the accepted text does: `music()` every tick, 1,200 ticks: `entry_units` 107 and 107, avg 1,616 and 1,616, max 1,617 and 1,617, frame FNV equal; the rejected one logs one line at t0 and queues no music (`$SCRATCH/phase2/spec_work/rev2/v_*.ember`). This is the baseline of the game gates (5.2); M1 confirms it per tick in `sec_music` |
| Native time | 64-131 us per 3,600 ticks (18-36 ns per tick, timer included; the timer was prototype-only, 2.3) |
| Sizes | a printed block is 344-851 bytes (about 105 less than v1's); HOMEFIRE + Hearth (block and two calls) +617 bytes, + Danger +604, + Title Screen (8 bars) +924; LAST EMBER + Hearth +621 |
| Voices in the games' scripted runs (`std`, `home`; the 2.5 model, which ignores rAF batching) | LAST EMBER + Title Screen: at most 8 sounding (5 music, 3 cart), 0 starts over 8; HOMEFIRE + any preset: at most 6. The real `audio.js` was not run on these; the game commits do (2.5 voices row). HOMEFIRE wave 4 adds the scenes `nightfix(2)`, `nightfix(3)` and `nightfix(4)` with the dream round script, and a tenth-catch fireflies scene (the `jingle(0)` bonus) |
| Native load time, HOMEFIRE with and without a tune | about 142 ms both; wasm and wasm2js compile were not measured (M1 measures, 2.5) |
| **Not measured: this core on wasm or wasm2js** | the native sequencer was only built natively. Every web number below is a proxy (another design's module, or a cart function standing in for the native); M1 measures the real core (2.5) |
| Proxy 1: the synth design's `song()` native (its own text format, called every tick), wasm2js, warm minimum of 3 (`probe_g`; re-run by the reviewer, `crit/probe_node20.cjs`) | node 26.5.0: empty cart 0.0011 ms, a stub native that only takes the literal 0.0044, `song_title` 0.0062, `song_hearth` 0.0034. **node 20.18.1: empty 0.0013, stub 0.0269, `song_title` 0.0327, `song_hearth` 0.0208.** The synth design's own run (node 26): LAST EMBER 0.562-0.593 ms, HOMEFIRE 0.834-0.871 ms; the v1 in-cart player 0.0391 ms |
| Proxy 2: today's modules (display build), a cart passing a 4-bar tune literal (360 bytes) to a cart function, warm, 40 carts x 1,200 ticks (`rev2/floor.cjs`) | literal every tick: wasm2js 0.0241 ms (node 20), 0.0040 (node 26); wasm EH 0.0051 (node 20), 0.0019 (node 26). Literal once in `@entry`: wasm2js 0.0030 / 0.0023; wasm EH 0.0015 / 0.0010. `ec_load` of that small cart: wasm2js 1.9-5.8 ms, wasm EH 0.2-1.2 ms. So under node 20 most of a per-tick call's cost is building the literal, not the native |
| Today's games per tick in `console_abi_test` (display build, this Mac, node 20.18.1, load average about 3) | wasm EH: HOMEFIRE 0.343 ms, LAST EMBER 0.219; **wasm2js: HOMEFIRE 3.270 ms (82% of CART2 2.12's 4.0 ms row), LAST EMBER 2.389 ms** (the test's own 2 ms WARNING line fired) |
| Today's `check_console_web.sh`, this Mac (arm64), node 20.18.1 | 1 min 55 s wall (119 s user) for the whole script; not a CI figure (`rev2/cw_node20.log`) |
| `audio.js` node-call logs (synth design `probe_f`, `fake_audio.cjs`; its `audio_orig.js` is byte-identical to the display build's `audio.js`) | today's `play()` against a channel-aware copy with its new paths off: 22 of 22 tunes identical with 1, 2 and 4 ticks per drain. Music alone, over the 22 tunes: 18 steals at 1 tick per drain, 18 at 2, 0 at 4; all 18 in g10, each one 8 ms into its silent tail |
| Scenes the scripted inputs reach (prototype runner, HEAD carts, `--watch`) | LAST EMBER `std`: title t1-29, play from t30, game over at about t650 and t1550 (a tap restarts at t700 and t2400). The input `30:64,31:0,200:64,201:0,320:64,321:0` (600 ticks): paused t200-319, game over at about t475. HOMEFIRE `home`: title t1-29, day t30-699, design mode t700-839. The input `30:64,31:0,10500:1,10501:0` (13,000 ticks): dusk t7950, night t8670, the dream panel (`g_panel` 10) t10650-11329, dawn t12810 |
| Strict-format ragged texts (`$SCRATCH/phase2/spec_work/ragged`, 38 texts) | the lines of the 5.3 table; one prototype bug: a non-ASCII byte in `chords` printed as `'?'` (2.3 pins `byte 0x..`) |
| Where a tune text may live (`DNS/lang`) | a raw literal at the call, or a `let` local, works; a `const` or `global` `u8[]` string ("slice global ... initializer must be an array literal") and a returned literal ("cannot return a slice/view derived from a stack local") are refused by the compiler |

---

## 0. Contents

1. Overview: what ships, architecture, originality and source rules, decisions, research summary
2. Pinned interfaces: constants, the tune text and block, the core sequencer, the creator API and lifecycle,
   budgets, the JS surfaces, the app.js host hook and the audio options, insert and round-trip rules, the
   generator, moods and presets, DOM/CSS/keys/XSS, deltas to the RC and CART2 specs (2.12)
3. Files and ownership
4. Work spec: sequence, the tool UI, audition, manual edits, docs, done-when
5. Test plan
6. Sequencing and coordination (the display build, the sprite editor, the games)
7. Risks and mitigations
8. Pre-decided contingencies
9. Deferred
10. Decisions for the user
11. Results (filled in at integration)
12. Review notes

---

## 1. Overview

### 1.1 What ships [rewritten]

- **Six console natives** (42-47, 2.4): `music(tune)`, `music_stop()`, `music_pause(on)`, `music_volume(v)`,
  `music_duck(ms)` and `music_pos()`. The core's sequencer plays one tune at a time. After every tick's
  `@on_tick` it appends that tick's notes to the RC 2.8 queue, after the cart's own records, at 0 units. There
  is no player code in the cart.
- **The tune text** (2.2): one raw string with a `tune` header line, up to four 16th-step lane rows (lead, bass,
  arpeggio, drums) and a chord row. The rows and their characters are v1's. A cart plays a tune with one line,
  usually where a scene starts:

  ```ember
  @entry
  fn boot() -> i64 {
      tune_town();     // starts the tune "town"; it loops until another tune, music_stop() or a Reset
      return 1;
  }
  ```

- **The Music tool** (as v1): a **Music** panel under the editor. Presets, key, mode, mood, tempo and length;
  **Generate**; per-lane re-roll; chords per bar; a piano roll and the lane text; **Play** auditions through the
  page's own synth (`audio.js`), exactly as the cart will sound; **Insert into code** writes the 2.2 block as one
  undo step. For a cart that plays no music yet, Insert also adds `tune_<name>();` to `@entry` and `@on_reload`
  (2.8). Tunes already in the cart are listed and can be opened, edited and updated in place.
- **No audio files anywhere.** The page synthesises every sound with WebAudio oscillators and noise (RC 4.B.12).
- **Docs**: six rows in the guide's natives list, a "### Music" subsection in "## 7. Sound", and the regenerated
  docs embed.
- **Tests**: headless `sec_music` (C++), `console_run --audio`, `music_kit_test.cjs` (pure sections and the module
  against the twin on both modules), `music_ui_test.cjs` (with the app.js hook block itself), `audio_test.cjs`
  (pins `audio.js`'s node calls before any change to it), and real-page checks in headless Chrome. CI gates only
  exact things (records, units, hashes); time is printed there and gated by a local bench, `music_bench.cjs`
  (2.5).
- **Two options for the user, built but off until chosen by ear** (2.7): even tick timing, and "music loses
  voices first" with a page Music on/off switch.

v1 said: "No new natives, no core, interpreter or `audio.js` change, no module rebuild". v2 adds six natives and
one export (`ec_audio_music`), rebuilds both modules once (commit M1) and again only when a cart changes (the game
music), and changes `audio.js` only for the two options. The interpreter (`src/`) is unchanged.

### 1.2 Architecture [rewritten]

```
 the cart (ember text)                              console core (C++; both web modules, console_run)
 +--------------------------------------------+     +------------------------------------------------------+
 | // @tune town begin ... (2.2)               |     | n_music: parse, copy into Device::mu (2.3)           |
 | fn tune_town() { music(r"""tune town ...    | --> | runtime_tick: @on_tick, then device_music_tick()      |
 |   lead ... bass ... arp ... drums ...       |     |   appends <= 6 records after the cart's (8 reserved)  |
 |   chords 0534 """); }                       |     | runtime_load, hot: ring emptied, ghost rule, then     |
 | @entry fn boot() { tune_town(); ... }       |     |   @on_reload                                          |
 | @on_reload fn reloaded() { tune_town(); }   |     | ec_audio_ptr / ec_audio_count / ec_audio_music        |
 +--------------------------------------------+     +------------------------------------------------------+
                                                             | RC 2.8 records: the cart's first, then the music's
 web/console/ (page)                                         v
 +--------------------------------------------------------------------------------------------------------+
 | app.js drainAudio -> audio.js play()   (unchanged by default; options A and B behind switches, 2.7)     |
 | app.js Music panel hook (2.7, lazy) -> music_kit.js  EP.Music: generator, fitVoices, printText,         |
 |                                                       parseText, print, parse, findBlocks, planInsert,  |
 |                                                       createPlayer (the twin, unchanged from wave 0)    |
 |                                      -> ide_music.js EP.MusicUI: panel DOM, roll, audition loop         |
 |   audition: createPlayer at 60 Hz -> host.audio.play (the same records the core makes)                   |
 |   Insert -> editor.ext.apply(..., 'music')  (one undo step)                                             |
 +--------------------------------------------------------------------------------------------------------+
 tests: console_headless_test sec_music; console_run --audio; music_kit_test (module_equal, parse_text,
 lifecycle_model, shipped_carts); music_ui_test; audio_test (fake_audio); tools/page_check/music_check.mjs
```

The core sequencer and the JS twin produce identical record streams. That equality is gated in C (5.3) and on
both modules (5.2), and the twin's source is pinned by hash (2.6).

### 1.3 Originality and source rules (binding) [kept]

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

### 1.4 Decisions (one line of why each) [rewritten]

| Topic | v2 decision | v1 | Why |
|---|---|---|---|
| Where playback runs | the core, after `@on_tick` (2.3) | a 4,442-byte ember player pasted into every cart | the user asked for it in the console API; 0 units per tick instead of 250-530 on average; 4.4 KB saved per cart (56% of HOMEFIRE's spare room); the cart's sticky `voice()` is never touched; no coupling to `textw` |
| Where generation runs | in the page, at edit time; the cart holds the result as text | same | carts stay small; the tune is visible, editable code |
| Tune storage | one raw-string text per tune: a header line of named words and five lane lines (2.2); rows and row characters unchanged | five strings and four integers in a `mu_play` call | a native takes one `u8[]` (RC 2.5 shape rule); the approved rows are reused byte for byte |
| Identity | the tune's name; the same name keeps its step (live edits), another name restarts | a numeric id | names are already unique per cart; ids added nothing |
| Integration | `tune_<name>();` once, where a scene starts; `music_stop()`; `music_pause(1)` / `music_pause(0)` | `tune_x();` every frame; pause by not calling | a stateful native needs one call; pause becomes explicit (must-fix 2) |
| Robustness | a strict core parser: a bad text is rejected with one log line and the music plays on as it was; it never traps | the player read past a row's end as rests | exact, early errors; a typo never half-plays |
| Same text again | parsed again; an identical text gives identical state, so it is a no-op by construction | (design draft) FNV-1a 32 plus length | must-fix 3: no hash ever decides what plays |
| Voice budget | music keeps <= 5 of the 8 voices: the fitted rows, never re-fitted; `music_duck(ms)` frees the arpeggio and drums | the same, through `music_sfx` | the rows the user approved; effects keep 3 |
| Queue | 32 cart records plus 8 slots for the sequencer per tick window | 32 shared | music never crowds out effects; the device probe's "40 calls queue 32" stays true |
| Audition | the twin at 60 Hz in the page, console held paused | same | what you hear is what the cart plays |
| Insert | one `ext.apply(..., 'music')`; the hook calls only when the cart has no music calls yet (2.8) | a call in `@on_tick` plus the player | one undo step; never fights a cart that manages its own music |
| `audio.js` | unchanged by default; options A (even ticks) and B (music loses first, Music switch) built behind switches | unchanged | the user approved today's sound; changes go to the user by ear |
| Gates | CI (`check_console_web.sh`, node 20) fails only on exact things; time limits live in the local bench `music_bench.cjs`, run by hand per core or cart commit with the quiet-machine rule | - | timing on a shared or loaded runner is noise; CART2 measured -8.3% to +4.2% for a near-zero change |
| In-cart generator | not shipped (9) | same | |
| Audio files, WAV export | none, never | same | the user's requirement |

### 1.5 Research summary and what we port [kept, one note]

Licences marked "fetched" were checked on the project page on 2026-12-08 during this planning pass. The two
paper rows from Fernandez and Vico and from Voss and Clarke were added in the follow-up pass (v1 section 12, F9; in git history at `81ef31a`),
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

**v2 note.** The Music Macro Language row says MML "needs a parser and costs units every note". That was about a
parser written in ember. v2's parser is in the core and runs once per `music()` call, never per note. MML stays
rejected because the generator, the voice pass and the roll all work on fixed per-step rows.

---

## 2. Pinned interfaces

### 2.1 Constants [rewritten]

| Name | Value |
|---|---|
| Steps per bar | 16 (16th notes, 4/4) |
| Bars per tune | tool: 1, 2, 4 or 8; parser: 1..8 (the length of the chord row) |
| Row length | exactly `bars * 17 - 1` characters, with `\|` at offsets 16, 33, 50, ...; any other length is rejected |
| Ticks per step `tps` | tool: 5..16 (bpm = 900 / tps, shown as `Math.round`); parser: 2..30; default 8 |
| Key | `C C# D D# E F F# G G# A A# B` or 0..11; default C |
| Mode | text names `major dorian phrygian lydian mixolydian minor pentatonic minor_pentatonic`, or 0..7; these are v1's modes 0..7 (ionian, dorian, phrygian, lydian, mixolydian, aeolian, major pentatonic, minor pentatonic); default `major` |
| Lead wave and volume | `square pulse triangle saw` or 0..3; volume 1..15; default square 8 |
| Tune name | `^[a-z][a-z0-9_]{0,23}$`; the block function is `tune_<name>` |
| Tune text | 1..4,096 bytes; lines split on LF; CR, space and tab separate words; at most 16 words on a line |
| Seed, re-roll counters, generator version | as v1: seed 0..999999, counters 0..999, `gen=1`; they live only in the block's marker line |
| Music voice budget | at most 5 sounding at once in the 2.5 model |
| Music records | at most 6 per tick (lead, bass, arpeggio, kick, snare, hat), in 8 slots after the cart's 32 (`kMaxAudioEvents` stays 32 in `ember_console.hpp`; M1 adds `kMusicEvents = 8`, and the queue holds `kMaxAudioEvents + kMusicEvents` records) |
| Longest note | 16 steps and 2,000 ms, whichever is shorter |
| Music volume | 0..15, default 15 |
| Duck | `music_duck(ms)`: ms clamped to 0..10,000; the arpeggio and drums are silent for `ms * 3 / 50` ticks, counting the current one. It needs a playing, unpaused tune (otherwise nothing happens); `music_stop()` and the ghost rule clear it; a switch to another name keeps it |
| Dev switches (options A and B, 2.7) | query parameters read once at boot: `even=1`, `mfirst=1`; they combine with each other and with the exact-match hash switches (`#js`, `#mock`, `#nostore`, `#no-webgl`), for example `index.html?even=1&mfirst=1#js` |
| Natives | 42 `music`, 43 `music_stop`, 44 `music_pause`, 45 `music_volume`, 46 `music_duck`, 47 `music_pos` (40-45 if the display build has not landed, 8.6) |
| Bad-text ring | 4 entries of (FNV-1a 32, length) |
| Removed from v1 | the tune id, the player version, the reserved cart names (`MU_SC`, `MU_HZ`, `mu_*`, `music_quiet`, `music_sfx`); `music_volume` is now a native |

### 2.2 The tune text and the tune block [rewritten]

> **Amended by `plan_MUSIC_SLIDE.md` (2026-12-21):** a lead row may also hold `~` (a hold that slurs into the next note; 3.1 there), the header takes
> `glide 0..1000` (default 60), and the reject texts changed: the lead row help is "is not a degree (use 0-9, a-e, ., ~ or -)", the header word list is "(use tps, key, mode, lead, glide)", and T24/T26/T27 are new (3.3 there).

**The tune text** is what `music()` takes:

```
tune hearth tps 10 key F mode pentatonic lead pulse 7
lead   4.......7.9.....|5...7...7.....7.|5.......7.7.....|4...1...1.....0.
bass   r.......f.......|r.......f.......|r.......f.......|r.......f.......
arp    3...............|3...............|3...............|3...............
drums  ................|................|................|................
chords 0534
```

- **Lines.** Split on LF. CR, spaces and tabs separate words, so indentation and CRLF are fine. Blank lines
  (nothing but separators) are skipped. A line has at most 16 words.
- **First line:** `tune <name>`, then any of these header words, in any order; a repeated word takes its last
  value:

  | Word | Value | Default |
  |---|---|---|
  | `tps` | 2..30 | 8 |
  | `key` | `C C# D D# E F F# G G# A A# B`, or 0..11 | C |
  | `mode` | `major dorian phrygian lydian mixolydian minor pentatonic minor_pentatonic`, or 0..7 | `major` |
  | `lead` | a wave (`square pulse triangle saw`, or 0..3) and a volume 1..15 | square 8 |

  A number is 1 to 4 decimal digits; a longer one is out of range.
- **Lane lines:** `lead`, `bass`, `arp` or `drums`, then one row with no spaces; or `chords`, then 1 to 8 digits
  0-6, one per bar. Each lane appears at most once. `chords` is required and sets the bar count. A missing lane
  plays as `-` everywhere (silent). Every given row is exactly `bars * 17 - 1` characters.
- **Row characters** (v1 2.2, unchanged):

  | Row | Characters |
  |---|---|
  | lead | `0`-`9`, `a`-`e`: scale degree 0..14 (0 = the tonic of the lead octave, 7 = one octave up) starts a note; `.` holds the previous note (or keeps a rest silent); `-` rest (ends a held note) |
  | bass | `r` root, `t` third, `f` fifth, `o` octave of the **bar's chord**; `.` hold; `-` rest |
  | arp | `2`, `3`, `4`: arpeggio on, one chord tone every 2, 3 or 4 ticks, from this step until a `-`; `-` off; `.` no change |
  | drums | `1`-`7`: bits, 1 kick, 2 snare, 4 hat (so `5` = kick + hat); `.` or `0` nothing |
  | chords | one digit per bar, `0`-`6`: the scale degree the bar's triad is built on |

  `|` sits only at offsets 16, 33, ... and is skipped by holds.
- A rejected text produces exactly one of the 23 log lines of 2.3.

**The block** the Music panel prints (exact; LF line endings; ASCII):

```ember
// @tune hearth begin  gen=1 mood=calm seed=1 rolls=0.0.0.0.0
// F major pentatonic, 90 bpm, 4 bars, lead pulse vol 7. Call tune_hearth(); to play it.
fn tune_hearth() {
    music(r"""tune hearth tps 10 key F mode pentatonic lead pulse 7
lead   4.......7.9.....|5...7...7.....7.|5.......7.7.....|4...1...1.....0.
bass   r.......f.......|r.......f.......|r.......f.......|r.......f.......
arp    3...............|3...............|3...............|3...............
drums  ................|................|................|................
chords 0534
    """);
}
// @tune hearth end
```

- **Line 1**: v1's marker line, byte for byte: `// @tune <name> begin`, two spaces, `gen=<n> mood=<word>
  seed=<int> rolls=<a.b.c.d.e>`. These fields never change playback; a missing or unreadable field takes its
  default (`mood=calm seed=1 rolls=0.0.0.0.0`).
- **Line 2**: v1's summary template, `// <KEY> <MODE>, <BPM> bpm, <BARS> <bar|bars>, lead <WAVE> vol <LV>.`, then
  ` Call tune_<name>(); to play it.` (v1 ended with `once per frame.`). `MODE` uses v1's labels (`ionian` ...
  `aeolian`, `major pentatonic`, `minor pentatonic`); `WAVE` is `square pulse triangle saw`. This is deviation D1
  from the judge's graft 8 (byte-identical summary line), recorded in 12: the v1 sentence would tell creators to
  call the tune every frame, which v2 does not need.
- **Line 3**: `fn tune_<name>() {`. **Line 4**: four spaces, `music(r"""`, then the header line with all four
  words in the order `tps key mode lead`: `tune <name> tps <tps> key <KEY> mode <MODE> lead <WAVE> <LV>`, with
  `KEY` from `C C# ...`, `MODE` from the text names and `WAVE` from the wave names.
- **Lines 5-9**: the five lanes in the order lead, bass, arp, drums, chords, each label padded with spaces to 7
  columns (`lead   `, `bass   `, `arp    `, `drums  `, `chords `), then the row. All five are printed; an empty
  drum step is `.`.
- **Line 10**: four spaces and `""");`. **Line 11**: `}`. **Line 12**: `// @tune <name> end`.
- The name in the text equals the block's name: `print` guarantees it and `parse` reports a mismatch.
- Measured size: 344-851 bytes for the 22 pinned tunes; the gate is <= 1,000 bytes for the worst-case 8-bar tune
  (2.5).

`printText(t)` is lines 4-9 without the leading `    music(r"""` (the header line and the five lane lines, each
ending in LF); `print(t)` wraps it as above. The text `music()` receives therefore ends with a line of four
spaces, which the parser skips.

### 2.3 The core sequencer [rewritten; replaces v1's pinned player]

> **Amended by `plan_MUSIC_SLIDE.md`:** the lead lane has one emitter (`mu_lead`) for the main, section, queued and cue paths; the audio record's field 0 may carry HOLD, SLIDE and the glide time above the wave (bits 3 to 21, plan_MUSIC_SLIDE 5.1). Tunes without `~` emit the same records as before (pinned per cart in `console/tests/music/cart_audio_pins.txt`).

**State** (`Device::mu`, in `console/core/console_internal.hpp`; about 650 bytes):

```
struct Tune  { char name[24]; int name_len; int tps, key, mode, lw, lv, bars;
               uint8_t row[4][135]; int len[4];          // lead, bass, arp, drums; len 0 = lane absent
               uint8_t chords[8]; };
struct Music { bool on, paused; Tune t;
               int s, k, q, mv, ar, a0, a1, a2, last;      // v1's mu_s mu_k mu_q mu_mv mu_ar mu_a0..2, last step
               uint32_t ring_h[4]; int32_t ring_len[4]; int ring_n; };   // the bad-text ring
Device: int32_t aq[(32 + 8) * 5]; int aq_n; int aq_music; Music mu;
```

Tables (the v1 player's `MU_SC` and `MU_HZ`, same values): `kSC[56] = {0,2,4,5,7,9,11, 0,2,3,5,7,9,10,
0,1,3,5,7,8,10, 0,2,4,6,7,9,11, 0,2,4,5,7,9,10, 0,2,3,5,7,8,10, 0,2,4,5,7,9,11, 0,2,3,5,7,8,10}` and
`kHZ[12] = {1047, 1109, 1175, 1245, 1319, 1397, 1480, 1568, 1661, 1760, 1865, 1976}`. Modes 6 and 7 play the
parent major and minor tables, as in v1.

**Where it runs.** `runtime_tick`: `device_clear_audio()`; the status checks; `device_begin_tick()` (latch input,
`aq_n = 0`, `aq_music = 40`, `frame++`); `@on_tick`; if the hook trapped, record the trap and return (no music
step on that tick); otherwise `device_music_tick()` and return. That is one added line in
`console/core/console_runtime.cpp`.

```
device_music_tick():
    aq_music = aq_n
    if (!on || paused) return
    if (q > 0) q--
    kk = k % tps; k = (kk + 1) % tps
    if (kk == 0) step()                                          // lead, bass, arpeggio note 0, kick, snare, hat
    else if (ar > 0 && q == 0 && kk % ar == 0 && kk + ar <= tps) arp(kk / ar)
```

- `step()` is v1's `mu_play`: `p = s`, or 0 when `s` is at or past `bars * 16` (a shorter tune after a swap);
  `s = (p + 1) % (bars * 16)`; `last = p`; row index `i = p + p / 16`; chord `c = chords[p / 16] - '0'`; lead base
  MIDI `tm = 60 + key` for keys C..F and `48 + key` for F#..B; bass base `36 + key`;
  `deg(mode, d) = kSC[mode * 7 + d % 7] + 12 * (d / 7)`; `hz(m) = ((kHZ[m % 12] << (m / 12)) + 64) >> 7`; a note
  lasts `r` steps (1 plus the `.` after it, `|` skipped, at most 16) and `ms = clamp(r * tps * 50 / 3 - 20, 30,
  2000)`. A read past a row's end (or in an absent lane) is `-`.
- Event order and voices (v1): lead `(lw, lv)`; bass triangle volume 10, degree `c + {0, 2, 4, 7}` for `r t f o`;
  arpeggio pulse volume 4, chord tones `c, c+2, c+4` cycling, `ms = max(10, rate * 50 / 3 - 20)`; kick
  triangle 140 to 45 Hz 80 ms volume 12; snare noise 1400 to 500 Hz 90 ms volume 9; hat noise 9000 Hz 25 ms volume
  4. While `q > 0` (after the decrement) the arpeggio and drums emit nothing; lead and bass play on.
- `emit(w, v, f0, f1, ms)`: `vv = v * mv / 15`; nothing when `vv <= 0` or the queue holds 40 records; otherwise
  one record `[clamp(w, 0, 4), clamp(f0, 20, 20000), clamp(f1, 20, 20000), clamp(ms, 1, 2000), clamp(vv, 0, 15)]`.
- The sequencer never reads or writes the current voice (`vwave`, `vvol`), never calls `rnd`, never draws and
  never saves.

**`music(p, len)`** (native 42):

```
charge len >> 3 units (a Work object, as sprite() does)
parse(p, len) -> ok, tune, line                          // never logs by itself
if (!ok) {
    h = fnv1a32(p, len)
    if (!ring_has(h, len)) { log(line); ring_push(h, len) }   // the hash only decides whether a line is logged
    return 0                                              // whatever was playing plays on, unchanged
}
same = on && tune.name == t.name                           // byte compare of the names
t = tune
if (!same) { s = 0; k = 0; ar = 0; last = -1; paused = false }
on = true
return 1
```

There is no hash and no text compare on the accept path (must-fix 3): an identical text parses to an identical
`Tune` under the same name, so the state does not change. A text that differs in any byte is parsed and played
from the current step. Several accepted calls in one tick: the last one wins.

**The ring.** 4 entries, filled in order, the oldest replaced first. It is emptied by `device_reset` (cold start)
and by every successful `ec_load`, hot or cold, before the hook runs, so each build logs each bad text once. Two
bad texts alternating every frame give 2 lines; five cycling give a line every call (the ring size is visible in
the test, 5.3).

**The ghost rule** (must-fix 1). In `runtime_load`, on the hot path only: after a successful compile, after
`migrate`, before `start_module(false)` runs `@on_reload`:

```
if (mu.on && !source_names_tune(src, len, t.name)) { on = false; paused = false; last = -1; q = 0; }   // = music_stop()
```

`source_names_tune` is true when the new source holds the bytes `tune`, preceded by the start of the source or a
byte outside `[a-z0-9_]`, followed by one or more of space, tab or CR, then exactly the playing name, then the end
of the source or a byte outside `[a-z0-9_]`. A comment that mentions it counts (the check keeps music rather than
cut it). A failed compile returns before this point, so it never stops the music. A cold load resets everything
anyway. As after `music_stop()`, the volume is kept and a running duck is cleared.

**The parser.** It works on bytes. It logs nothing itself; `music()` logs the one line it returns. Check order:

1. Length 0: `empty tune`. More than 4,096 bytes: `tune too large (max 4096 bytes)`.
2. Lines in order (split on LF; words split on space, tab, CR; a line with no words is skipped). On each line, a
   17th word fails first. The first line with words must be the header: the word `tune`, then the name, then the
   header words left to right. Each later line: the lane word, then "given twice", then exactly two words, then
   for `chords` the digit count and each digit left to right, for the other lanes the 135-byte cap.
3. After the last line: no header at all is `empty tune`; no `chords` line is `chords is missing`.
4. Lanes in the order lead, bass, arp, drums, each that was given: its length, then each byte left to right (a
   `|` position first, then the character set).

The 23 line templates (`N` a 1-based line number, `B` a bar, `S` a step within the bar, `<lane>` one of `lead bass
arp drums chords`, `<help>` the lane's help text below):

| # | Log line |
|---|---|
| 1 | `music: empty tune` |
| 2 | `music: tune too large (max 4096 bytes)` |
| 3 | `music: line N: too many words on the line` |
| 4 | `music: line N: the first line must start with 'tune <name>'` |
| 5 | `music: line N: the name must be a lowercase letter then up to 23 letters, digits or _` |
| 6 | `music: line N: a header word needs a value` |
| 7 | `music: line N: tps must be 2..30 (ticks per step; 10 = 90 bpm)` |
| 8 | `music: line N: key must be C C# D D# E F F# G G# A A# B (or 0..11)` |
| 9 | `music: line N: mode must be major dorian phrygian lydian mixolydian minor pentatonic minor_pentatonic (or 0..7)` |
| 10 | `music: line N: lead needs a wave (square pulse triangle saw) and a volume 1..15` |
| 11 | `music: line N: unknown header word (use tps, key, mode, lead)` |
| 12 | `music: line N: a line must start with lead, bass, arp, drums or chords` |
| 13 | `music: line N: <lane> is given twice` |
| 14 | `music: line N: <lane> needs one row with no spaces` |
| 15 | `music: line N: chords needs 1 to 8 digits, one per bar` |
| 16 | `music: line N: chords: bar B: 'x' is not a chord (use 0-6)` (a printable byte 0x20..0x7e) |
| 17 | `music: line N: chords: bar B: byte 0xHH is not a chord (use 0-6)` (any other byte; **new**, the prototype printed the raw byte) |
| 18 | `music: line N: <lane>: the row is longer than 8 bars` |
| 19 | `music: chords is missing (one digit 0-6 per bar)` |
| 20 | `music: <lane>: the row has L characters, need R for B bar` / `bars` (`R = bars * 17 - 1`; `bar` when B is 1) |
| 21 | `music: <lane>, bar B: expected '\|' between bars` |
| 22 | `music: <lane>, bar B step S: 'x' <help>` (a printable byte) |
| 23 | `music: <lane>, bar B step S: byte 0xHH <help>` (any other byte) |

Help texts (lead amended by plan_MUSIC_SLIDE: now `use 0-9, a-e, ., ~ or -`): lead `is not a degree (use 0-9, a-e, . or -)`; bass `is not a bass note (use r, t, f, o, . or -)`; arp
`is not an arpeggio code (use 2, 3, 4, . or -)`; drums `is not a drum code (use 1-7, . or 0)`. `0xHH` is two
lowercase hex digits. No template ever echoes a byte outside 0x20..0x7e, so the log stays ASCII. (The design
draft said "21 error lines"; the prototype has 22 templates and v2 adds number 17.)

**The other natives.** `music_stop()`: `on = false; paused = false; last = -1; q = 0` (the volume is kept; the
next `music()` starts at step 0 with no duck). `music_pause(on)`: `paused = (on != 0) && mu.on`.
`music_volume(v)`: `mv = clamp(v, 0, 15)`. `music_duck(ms)`: `if (!on || paused) return; n = clamp(ms, 0, 10000)
* 3 / 50 + 1; if (n > q) q = n`. `music_pos()`: `on ? last : -1`.

**Why a duck needs a playing tune** (review). In the prototype a duck called while nothing played was stored and
never counted down (the decrement runs only inside the sequencer step), so the next tune started with its
arpeggio and drums silent for the stale count: LAST EMBER's thunder (`music_duck(900)`) after a game-over
`music_stop()` would have silenced the next title tune's drums for 54 ticks. Paused or stopped music sounds no
voice, so a duck then has nothing to free. A duck running when a pause starts is frozen with the rest of the state
and finishes after `music_pause(0)`. A duck running when `music()` switches to another name keeps counting: the
effect it made room for is still sounding. The twin (`createPlayer`, pinned byte for byte) is not changed; the
rule lives in the core and in the lifecycle model (2.6).

**Queue.** `tone` and `beep` still stop at 32 records (`aq_n >= 32`), so a cart's 40 calls still queue 32. The
sequencer appends up to 40. `ec_audio_count()` is at most 40 in a tick window; load and reset windows never hold
music records.

**The export `ec_audio_music()`** (`console_abi.cpp`, declared in `ember_console.hpp`, added to `EC_EXPORTS` in
`CMakeLists.txt`): the number of cart records at the front of the current window, `aq_music < aq_n ? aq_music :
aq_n`. Records `[ec_audio_music(), ec_audio_count())` are the sequencer's. It equals `ec_audio_count()` in every
load and reset window and on every tick without music. `ec_abi_version()` stays 1; no `ec_stat` selector is
added, so the display build's `ec_stat(14) == 0` asserts stay. C++ tests may also use a `debug::` twin of it (the
`debug` namespace is declared in `ember_console.hpp` and defined in `console_device.cpp`).

**Existing asserts retargeted in M1.** Four asserts check "at most 32 audio records per tick" on the shipped
carts, which after the game music would also count music records and pass only by margin: `console_abi_test.cjs`
(two `a.length / 5 > 32` loops, lines 257 and 416 in the display build) and `console_headless_test.cpp` (the
`ac > 32` loops and their checks at lines 312/327 and 1745/1809). Each becomes two checks: the cart window
`ec_audio_music() <= 32` and the whole window `ec_audio_count() <= 40`. The totals next to them ("at least 50
audio events" for `std`, "at least 3" for HOMEFIRE) count the cart window, so they keep meaning "the game makes
its own sounds". The headless "exactly the 41 natives of 2.5" check (line 402) becomes 47, with the six names
added to its set. `console/tests/golden.txt` pins frame FNVs only, which the music never changes: a game commit
that changes a golden line has a bug.

**Removed from the prototype** (must-fix 6): `#include <time.h>`, `clock_gettime`, `g_music_ns` and
`debug::music_ns()`. 4.6 greps for them.

### 2.4 Creator API, lifecycle and cart rules [rewritten]

| # | Native | Meaning | Ranges | Extra charge |
|---|---|---|---|---|
| 42 | `music(tune: u8[]) -> i64` | parse the text and copy it into the console. Returns 1 if this tune now plays, 0 if the text was rejected (one log line, 2.3; the music plays on as it was). The same name keeps its place with the new rows (a shorter tune wraps at its next step); another name, or nothing playing, starts at step 0 and clears a pause | 1..4,096 bytes, 2.2 | `len >> 3` |
| 43 | `music_stop()` | stop and forget the tune and any running duck; queued notes ring out (2 s at most); the next `music()` starts at step 0 | - | 0 |
| 44 | `music_pause(on: i64)` | `on != 0` freezes the sequencer: no records; step, tick, arpeggio and duck counter all kept; `music_pos()` frozen. `0` resumes on the next sequencer run. With no tune playing it does nothing. Kept by `music()` of the same name; cleared by another name, `music_stop()`, the ghost rule and a cold start. A `music_duck()` called while paused does nothing | - | 0 |
| 45 | `music_volume(v: i64)` | music loudness: every music record's volume becomes `vol * v / 15`, and a record at 0 is not queued. Effects are not touched. Kept across `music()` and `music_stop()` | 0..15, default 15 | 0 |
| 46 | `music_duck(ms: i64)` | the arpeggio and drums rest for `ms * 3 / 50` ticks counting this one (under 17 ms: nothing); lead and bass play on. A longer duck already running is kept. Frees up to 4 voices for an effect. Does nothing while no tune plays or the tune is paused (the music then sounds no voice); cleared by `music_stop()`; kept when `music()` switches to another name | 0..10,000 | 0 |
| 47 | `music_pos() -> i64` | the step played last, 0 .. `bars * 16 - 1`, or -1 when stopped or before the first step. Inside `@on_tick` it is the step of an earlier tick (the sequencer runs after the hook). Measured at tps 10 with `music()` in `@entry`: t1 -1, t2 0, t11 0, t12 1, t499 49 | - | 0 |

**When a call takes effect.** The sequencer runs after `@on_tick`, so any music native called in `@on_tick`
affects that same tick's step. `music()` in `@entry` plays step 0 on tick 1; in `@on_reload`, on the next tick.

**Lifecycle.**

| Event | Music state (tune, step, pause, volume, duck, ring) | Records |
|---|---|---|
| Cold start (first load, FORCE_COLD edit, Reset, cart switch, crash reboot, Keep unchecked) | reset in `device_reset`: stopped, unpaused, volume 15, no duck, ring empty | none until a tick; `@entry` may call `music()` |
| `ec_reset` (saves import, Reset on a broken source) | reset, then `@entry` | same |
| Hot swap, the new source still names the tune (`tune <name>`) | kept; the ring is emptied; then `@on_reload` runs and may call `music()` (same text: no change; same name, new rows: they play from the current step; another name: restart) | the same stream as without the swap |
| Hot swap, rows edited, nothing calls `music()` in `@on_reload` | kept: the **old** rows keep playing (the console holds its own copy) until something calls `music()` with the new text, or a Reset. The panel's case 1 message and the guide say so | the pre-swap stream |
| Hot swap, the new source no longer names the tune (the ghost rule) | stopped, unpaused and the duck cleared before `@on_reload` (volume kept), as `music_stop()` | no music records after the swap unless `@on_reload` starts one |
| Failed compile | untouched; the old program ticks on | unchanged |
| A tick that traps | no sequencer step; the step does not advance | the cart's records queued before the trap |
| `ec_tick` while trapped | nothing | none |
| `ec_resume` | kept; the next tick plays the step that was due | the tune is one tick late from there, deterministically |
| `music_pause(1)` | frozen until `music_pause(0)` | none from the music |
| `music_stop()` | stopped; the duck cleared; volume kept | none until a `music()` |
| `music_duck(ms)` while stopped or paused | nothing: no duck is stored, so the next tune starts with its arpeggio and drums | unchanged |
| `music()` of another name while a duck runs | the new tune starts at step 0; the duck keeps counting down | the new tune's lead and bass at once, its arpeggio and drums after the duck |
| Run/Pause button, hidden tab | no ticks, so the music halts; queued notes ring out | none |
| Muted, or locked before a gesture | the core still ticks and the position advances; `audio.js` drops the records | unmuting resumes at the next note |
| Idle cart (no `@on_tick`, or `@entry` declined) | no ticks, no music | none |
| Music panel audition | the console is held paused; the cart's music halts and continues after Stop | the twin's records only |
| Page reload | music state is not saved; `@entry` starts the music again | |

**Rules** (the guide says the same in plain words):

1. **One tune at a time.** `music()` with another name switches at step 0. The same name continues from its step
   with the new rows, which is what makes live editing work; so two different tunes must have different names
   (the panel enforces it).
2. **Your sounds are unchanged.** The music never touches `voice()`; a cart's `tone`/`beep` calls queue exactly as
   before (at most 32 per tick).
3. **Voices.** The synth has 8 voices and steals the oldest when a ninth starts (RC 4.B.12). The music keeps at
   most 5, so effects have 3. For a burst of effects or a long one, `music_duck(ms)` frees up to 4 more. Option B
   (2.7) makes the music lose voices first.
4. **Jingles over music.** `music_duck(ms)` for the jingle's length keeps lead and bass; `music_pause(1)` and
   `music_pause(0)` around it give silence; `music_volume(n)` lowers the music under dialogue. A duck only acts
   on a playing tune: called while the music is stopped or paused it does nothing, so it never carries into the
   next tune.
5. **Hot swap.** Put `tune_x();` in `@on_reload` as well as where the scene starts, so edited rows are heard at
   once (the panel does this for a cart's first tune). Delete the tune's block and its calls, and the music stops
   at the next hot swap (the ghost rule).
6. **Names.** The six native names are taken. A cart function with one of these names is shadowed or fails to
   compile, because natives resolve first.
7. **Cost.** 0 units per tick. Each call costs `len >> 3` units (45 for 4 bars, about 100 with the call itself).
   Calling every tick works and changes nothing in the sound, but it costs those units every tick, and time: on
   the wasm2js module under node 20 about 0.02-0.03 ms per tick, mostly for building the literal each tick (a
   cart function taking the same literal costs 0.024 ms per tick there; under node 26 about 0.004 ms). Call where
   the scene starts.
8. **Errors.** A rejected text logs one `music: ...` line (once per text per build; up to 4 different bad texts
   are remembered) and returns 0. The music that was playing keeps playing.

### 2.5 Budgets (the worker measures, I re-measures and records in 11) [rewritten]

**Where limits live** (review). `tools/check_console_web.sh` runs on CI (job `console-web-modules`: ubuntu,
node 20, a 15-minute limit) and before every Pages deploy, so it fails only on exact things: records, units,
hashes, sizes. Every time it measures is printed as a number, with a `WARNING:` line when it is over the limit
below, as `console_abi_test.cjs` already does; it never fails on time. The time limits are gated by
**`console/tests/music_bench.cjs <REPO> <module.js> ...`**, a tracked local bench that the gate script does not
run. The worker runs it by hand on both modules under node 26.5.0 and 20.18.1 for every commit that changes the
core or a cart (M1, G1, G2), with nothing else heavy running. A miss is re-run once after `uptime` shows a
1-minute load average below 4; a second miss fails the commit. The numbers go in the commit message and, for M1,
G1 and G2, into 11.

**M1 measures before any limit is pinned.** No web timing of this core exists (the measured table has only
proxies). M1 runs `music_bench.cjs` on its two new modules under both node versions (warm minimum of 3 runs,
`process.hrtime` around each `_ec_tick`) and records this matrix:

| Case | What runs |
|---|---|
| a. music once | each preset's `music()` once in `@entry`, an empty `@on_tick`, 3,600 ticks |
| b. music every tick | the same with `tune_x();` in `@on_tick` (the case rule 7 warns about) |
| c. bare | the same cart with no music call (the floor) |
| d. the games | LAST EMBER (`std`, 3,600 ticks) and HOMEFIRE (`home`, 1,300 ticks): with Hearth inserted (case 2) against the muted copy of the same text (5.2), runs interleaved (muted, music, muted, music, ...) so load drift hits both |
| e. load | `ec_load` of HOMEFIRE as shipped and with Hearth: FORCE_COLD and an identical hot swap, warm minimum of 5 (the CART2 2.12 method) |

M1 then writes the limits into this section: for cases a and b, and for the case d delta (with music minus the
muted copy), **2x its own warm-minimum measurement, rounded up to 0.001 ms**, per module and node version. The
proxies suggest case a near 0.002-0.004 ms and case b near 0.03 ms on wasm2js under node 20. If case a is above
0.01 ms on wasm2js, or the case d delta is above 0.01 ms on wasm EH, M1 stops and profiles `device_music_tick`
before pinning anything (contingency 8.3).

**M1 pinned these limits** (`music_bench.cjs`, `LIMITS`; measured on this Mac at a 1-minute load of 4.6-5.5, warm
minimum of 3, the cases a and b figures being the mean over the six presets; the measurements themselves are in
11). Cases a and b are 2x the measurement rounded up to 0.001 ms. The case d delta came out under this machine's
noise on every module (negative on 5 of the 8 game deltas, HOMEFIRE on three of the four module and node pairs), so
2x would pin 0.000 on those and 0.002-0.127 ms on the three positive ones (all noise): the limit is the larger of
that and a noise floor, 0.010 ms on wasm EH (the stop threshold above) and 0.130 ms on wasm2js (2x the largest delta
seen, 0.063, rounded up to 0.01). Neither stop rule fired (case a on wasm2js was 0.0006 and 0.0011 ms; the wasm EH
delta was under 0.01).

| Module / node | a: once in `@entry` | b: every tick | d: delta, music against its muted copy |
|---|---|---|---|
| wasm EH / 26.5.0 | 0.001 | 0.006 | 0.010 |
| wasm EH / 20.18.1 | 0.001 | 0.008 | 0.010 |
| wasm2js / 26.5.0 | 0.002 | 0.012 | 0.130 |
| wasm2js / 20.18.1 | 0.003 | 0.053 | 0.130 |

Case e (load and hot swap) pins the delta at **10 ms**: with Hearth inserted the loads moved by 0-5 ms (noise).
On wasm EH under node 20, HOMEFIRE **as shipped** (no music) loads in 142-147 ms at 1-minute loads of 4.4-5.7,
while node 26 takes 56-58 ms at loads of 4.8-7.3. So the 100 ms row is not met under node 20 and the cause is not
machine load (not re-measured on a quiet machine). The bench gates the with-Hearth load against the row only where
the as-shipped load meets it on that machine and module; elsewhere (today wasm EH under node 20) the row is printed
as information. The delta is gated at 10 ms on the four pinned module and node pairs (under any other node major
the bench prints figures only).

| Limit | Value | Where gated |
|---|---|---|
| Units per tick from the music | **0**: on every tick, `ec_stat(1)` of a cart with a tune equals that of its muted copy (5.2) | CI: headless `sec_music` (5.3); `shipped_carts` (5.2) on both modules |
| Units per `music()` call | `len >> 3`: 45 for a 4-bar text, at most 512 for 4,096 bytes; a rejected text charges the same | CI: `sec_music` |
| Records per tick from the music | <= 6, after the cart's; `ec_audio_music() <= 32` and `ec_audio_count() <= 40`; `tone`/`beep` still stop at 32 | CI: `sec_music` (full queue case), the ABI test, `module_equal` |
| ms per tick, cases a and b | the limits M1 pinned (the table above; ms per tick, mean over the six presets) | local: `music_bench.cjs`; CI: `music_kit_test` `budget` prints the numbers and WARNING lines |
| ms per tick, the games with their music | CART2 2.12's rows (wasm EH mean <= 1.0 ms; wasm2js mean <= 4.0 ms, worst tick <= 100 ms) under both node versions, **and** the case d delta within M1's limit. Today, under node 20 on wasm2js, HOMEFIRE is at 3.27 ms per tick (82% of its row), and still 3.27 ms with Hearth in (M1 case d; worst tick 11.6 ms); the bench prints the margin | local: `music_bench.cjs` case d (G1, G2) |
| Load and compile time | CART2 2.12: FORCE_COLD and hot swap <= 100 ms on wasm EH and <= 350 ms on wasm2js (warm minimum of 5; 130 and 450 for a cart over 30,000 ops); the delta against the source without music is printed and limited to 10 ms (above: the row gates only where the as-shipped load meets it; on wasm EH under node 20 HOMEFIRE as shipped takes 142-147 ms, so there only the delta gates) | local: `music_bench.cjs` case e (M1, G2) |
| Voices | generated tunes: <= 5 in the voice model below, at the tune's own `tps`. A game with music: **no cart voice killed by a music start** in the real `audio.js` (5.4 section 5) at 1, 2 and 4 ticks per drain, over scene scripts that reach every scene of the game; otherwise the commit records the by-ear decision (option B, a `music_duck`, or accepted as heard) | CI: `music_kit_test.cjs` `presets`, `timing_generate`; local: `audio_test.cjs --voices` in the game commits |
| Tune block size | <= 1,000 bytes for a worst-case 8-bar tune (24-character name, the longest key, mode and wave words); measured 344-851 for the 22 pinned tunes | CI: `print()` length in `music_kit_test.cjs` |
| HOMEFIRE size | within 45,000 code ops and 40,000 literal bytes (CART2 2.12) after its music; 32,626 and 19,488 with its music (G2, 11.3); a tune is at most 4,096 literal bytes | `ec_stat(14)` and `(15)` in the headless test |
| Page boot | nothing music-related loads or runs before the Music panel opens | `tools/page_check/music_check.mjs` (5.5) |
| Generate + print | information only (wave 0 measured 23.6-26.4 ms worst case in node; re-measure on a quiet machine) | `music_kit_test.cjs` timing line |
| Audition tick | <= 0.5 ms per 60 Hz tick in the page | `performance.now()` around the twin step (5.5) |
| Gate run time | `check_console_web.sh` under node 20 on this Mac: 1 min 55 s today. After phase 2, **at most 6 minutes** on this Mac, so a CI runner at half its speed stays well inside the 15-minute job. Every new gate line prints its own elapsed seconds, and S1.2, S1.3, M2, M3 and M4 put them in their commit messages. After M3 the M3 commit message gives 176 s under node 20 (`music_kit_test` 55-60 s, `audio_test` 5 s) and 104 s under node 26; no log keeps a wall time for that run (the only logged wall times are 168 s under node 20 and 95 s under node 26, from a run before M3), so time gate C again at the next row. The ctest `console_headless` has `TIMEOUT 600` (M1 raised it from 300: the wasm2js module run of the whole test took 195-217 s at a load of 5-8, `sec_music` being 5.9 s of the 217 s run) | by hand at those commits |

**Keeping the gate fast** (pinned from the start, not a contingency). Estimated from the proxies under node 20:
`module_equal` on wasm2js for all 228 tunes is about 2 s with `music()` in `@entry` and about 9 s with it every
tick (326,400 ticks each, plus 228 loads); `shipped_carts` costs about 2.8 ms per game tick on wasm2js (three
copies of two games at 1,300 ticks: about 22 s on wasm2js, about 4 s on wasm EH with and without input). So on the
**wasm2js module** `module_equal` runs the 22 pinned tunes, the 8 edge tunes and every fifth random tune (40 of
200), and `shipped_carts` runs the scripted input only; on the **wasm EH module** both run in full. The C++ code
is the same in both modules, and the ABI test's golden FNVs prove the two builds agree. If the 6-minute budget
is still missed, the wasm2js random set drops to none (22 + 8 tunes); the wasm EH full set is never cut. CI's
`wasm` job (it builds the wasm EH console module and runs `ctest -R '^console_'`, a 30-minute limit) also runs
`sec_music` on that build.

**The voice model** (shared by the generator, the tool's meter and the generator tests): a record queued on tick
`t` starts at `t / 60 + 0.012` s and ends at `start + ms / 1000 + 0.02` s. A voice is sounding at a new start
time `st` if its end is later than `st + 0.001` (1 ms tolerance for float edges). This follows `audio.js` and
ignores rAF batching (7, risk 5).

The model is what the generator was tuned against and what the user approved by ear. The page today batches up
to 4 ticks into one frame, every record of which starts at the same `currentTime + 0.012`, and it counts a voice
until its `onended` (7, risk 5); option A (2.7) makes the page follow the model. The game commits therefore do
not gate on the model: their voice gate runs the real `audio.js` through `fake_audio.cjs` with the batching
modelled (5.4 section 5).

### 2.6 JS surfaces (pinned) [revised]

The file rules are v1's: both files are classic scripts, an IIFE that attaches to `window.EP`, ASCII only,
`'use strict'`. Neither touches the DOM at load time, and both are loadable by node `vm` (as CART2 2.13.1
requires of every page file). Neither uses `eval`, `new Function`, `innerHTML`, `insertAdjacentHTML`,
`outerHTML`, `document.write`, `alert`, `confirm`, `prompt` or `window.open`.

**`EP.Music`** (`web/console/music_kit.js`, pure, no DOM). v2 edits to the wave 0 file, in this order:

1. **Removed**: `PLAYER_VERSION`, `PLAYER`, `findPlayer`, `findPlayerIn`, `planUpgradePlayer`, the player-block
   cases of `planInsert`, the `id` checks of `validate` and the reserved-name list.
2. **Kept byte for byte**: `createPlayer` (the twin), from the line `  function createPlayer() {` through its
   closing line `  }` and the LF after it: **5,222 bytes, 128 lines, FNV-1a 32 `0x14cf697f`**, pinned by the
   test `player_identity` (5.1). Also kept: the generator (`generate`, `reroll`, `canReroll`, `revoice`,
   `fitVoices` and their tables, 2.9), `simulate`, `voices`, `editCell`, `setChord`, `setRow`, `makeUndo`,
   `presetParams`, `hz`, `deg`, `bpm`.
3. **The tune object** keeps its fields `{name, id, gen, mood, seed, rolls, tps, key, mode, lw, lv, lead, bass,
   arp, drums, chords}`, with **`id` always equal to `name`**. The twin restarts when `T.id` changes, so with
   `id = name` it follows the core's "same name continues, another name restarts" rule with no change to its
   code. A lane absent from a text is `''` (the twin reads past a row's end as `-`, like the core).
4. **Added**: `printText`, `parseText`, and a new `print`/`parse` pair for the v2 block (2.2).

| Member | Contract |
|---|---|
| `GEN` | `1` |
| `KEYS`, `MODES`, `MOODS`, `WAVES`, `PRESETS` | name tables of 2.1 and 2.10 (`MODES[i] = {id, name, label, minor, mask}`); v2 adds `MODES[i].word`, the text name of 2.1 |
| `generate(p) -> tune` | `p = {name, key, mode, mood, tps, bars, seed, drums, arp, lw, lv, rolls}` (every field defaulted; `id` is set to `name`); deterministic (2.9) |
| `reroll(tune, lane) -> tune` | `lane` 0 lead, 1 bass, 2 arpeggio, 3 drums, 4 chords; bumps `rolls[lane]` and regenerates that lane only (chords also refit the lead's snapping) |
| `revoice(tune, {key, mode, tps, lw, lv}) -> tune` | changes the numbers only; rows untouched (a mode change keeps the degrees: "same tune in minor") |
| `fitVoices(tune, opts) -> {tune, ok, removed, msg}` | the 2.9 voice pass on the current rows and `tps`; `opts.maxRounds` (default 2,000) caps it; `removed` counts the deleted events; `ok` is false only when the pass stops early, and then `msg` is `Could not fit: <n> voices at bar <b> step <s>; remove a note there` (1-based bar and step) |
| `canReroll(tune) -> bool` | true when the tune has 1, 2, 4 or 8 bars (the bar counts the generator makes); the panel disables Re-roll otherwise |
| `validate(tune) -> [{lane, col, msg}]` | the 2.2 row rules (`lane` 0..4, `col` the 0-based character index), plus the numbers (`lane` = `'name'`, `'tps'`, `'key'`, `'mode'`, `'lw'` or `'lv'`, `col` -1): name `^[a-z][a-z0-9_]{0,23}$`, `tps` 2..30, key 0..11, mode 0..7, lead wave 0..3, lead volume 1..15; empty when valid. A tune that validates is accepted by the core parser (`parse_text`, 5.1) |
| `editCell(tune, cell, tool) -> tune` | the pure roll edit of 4.4: `cell = {row, step, deg}` with `row` one of `'lead'`, `'bass'`, `'arp'`, `'kick'`, `'snare'`, `'hat'`, `step` the logical step 0..bars*16-1 (the row index is `step + step / 16`, so `\|` is never touched), `deg` 0..14 for lead; `tool` one of `'note'`, `'hold'`, `'erase'`; returns a new tune (the table in 4.4) |
| `setChord(tune, bar, deg) -> tune` | sets chord character `bar` (0-based) to the digit `deg` (0..6); rows untouched |
| `setRow(tune, lane, text) -> tune` | replaces row `lane` (0..4) with `text` as typed; no checks (the panel runs `validate`) |
| `makeUndo(limit) -> U` | the tool's snapshot stack: `U.push(tune)`, `U.undo() -> tune or null`, `U.redo() -> tune or null`, `U.size()`; it keeps at most `limit` (50 in the panel) snapshots and drops the oldest; a push after an undo clears the redo side |
| `printText(tune) -> string` | the six text lines of 2.2 (header with all four words, five padded lanes), each ending in LF; throws if `validate` is not empty |
| `parseText(text) -> {tune, error}` | the core parser in JS, on the UTF-8 bytes of `text` (the twin's `u8` helper): the same acceptance and, on rejection, `error` is exactly the core's log line without the `music: ` prefix (one of the 23 templates of 2.3). The tune gets `id = name`, absent lanes `''`, and `gen`, `mood`, `seed`, `rolls` defaulted |
| `print(tune, meta) -> string` | the 2.2 block; `meta = {mood, seed, rolls}` defaults to the tune's own fields; throws if `validate` is not empty |
| `parse(blockText) -> {tune, error}` | one block from `// @tune <name> begin` to `// @tune <name> end`: reads the marker fields (a bad field takes its default), finds the `music(r"""` ... `""")` literal and runs `parseText` on its content; `error = {line, msg}` (1-based within the block) or `null`. It also reports a block whose text names another tune, and a block whose body is not exactly one `music(r"""...""");` call plus whitespace and `//` comments |
| `findBlocks(src) -> [{name, start, end, line, ok, error}]` | as v1, without `id`; the v1 marker rule (`EP.Lex.ctxAt(hl, src, lineStart) === 'code'`, column 0) unchanged |
| `planInsert(src, caret, tune, opts) -> {ok, at, del, ins, caret, msg}` | 2.8; pure; `opts = {start: bool, sym}` where `sym = EP.Sym.index(src)` and `start` is the "Start it when the game starts" box |
| `createPlayer() -> P` | the twin, unchanged: `P.call(frame, tune)`, `P.sfx(...)`, `P.quiet(n)`, `P.volume(v)`, `P.state`; an event is `[wave, f0, f1, ms, vol, lane]` |
| `simulate(tune, ticks) -> [{t, ev}]` | a fresh player calling `tune` on frames 1..ticks |
| `voices(sim) -> {max, at}` | the 2.5 model |
| `hz(m)`, `deg(mode, d)`, `bpm(tps)` | as in 2.3; `bpm = Math.round(900 / tps)` |
| `presetParams(i, extra) -> p` | the `generate` parameters of preset `i` (2.10), with the fields of `extra` laid over them |

JS integer rule (v1): every 32-bit PRNG step uses `>>> 0` and `>>>` on unsigned values, and every division that
the core does on integers is `Math.trunc` in JS.

**The lifecycle model** (`console/tests/music_model.cjs`, test-only, never loaded by the page) wraps
`createPlayer` to model the natives, with state `{P, on, paused, mv}`:

- `music(text)`: `parseText`; on rejection nothing changes. On acceptance: if nothing plays (first call, or after
  `music_stop()` or the ghost rule), make a **fresh** player, call `P.volume(mv)`, and start it (its duck is 0,
  because a stop cleared it and a duck is never stored while stopped). If a tune plays, keep the same player:
  the twin itself restarts on another name (`T.id` changes; it resets `s`, `k`, `ar` and keeps its `mv` and its
  current duck count `P.state.q`), and continues on the same name. Another name clears `paused`.
- `music_stop()`: `on = false; paused = false`; the player is dropped (the next `music()` makes a fresh one, so
  the same name after a stop starts at step 0).
- `music_pause(on)`: `paused = on != 0 && this.on`; `P.call` is skipped while paused (so the twin's tick, step,
  arpeggio and duck counters freeze, as the core's do).
- `music_volume(v)`: `mv = clamp(v, 0, 15)`, and `P.volume(mv)` when a player exists.
- `music_duck(ms)`: nothing while `!on || paused`; otherwise `P.quiet(clamp(ms, 0, 10000) * 3 / 50 + 1)` (the twin
  keeps the longer of the two counts, as the core does).
- `music_pos()`: `-1` while stopped, else derived from `P.state.s` (the step played last).

`lifecycle_model` (5.1) and `module_equal` (5.2) gate it against the core; `lifecycle_model` includes a duck that
spans a switch to another name and a duck called while stopped.

`music_kit.js` reads `EP.Lex` (`ide_lex.js`) and `EP.Sym` (`ide_sym.js`) when its functions run, never at load.

**`EP.MusicUI`** (`web/console/ide_music.js`): as v1. `mount(root, ext, host) -> {show(), hide(), stop(),
destroy()}`. It uses only `ext.ta`, `ext.version` and `ext.apply(start, end, text, selStart, selEnd, 'music')`,
plus `EP.Sym.index`, and the host members of 2.7. Every tune change goes through the pure `EP.Music` functions,
so `ide_music.js` holds only DOM, drawing, event wiring and the audition loop. v2 removes the Upgrade player
button and the id field, and adds the "Start it when the game starts" box (2.8).

### 2.7 The app.js host hook and the audio options [revised]

**The hook** is wave 0's `installMusicHook(env)` factory (`dev/host_hook.js`, 56 lines), copied **inline into
`app.js`** between two marker lines, so the page runs it and the node test (`music_ui_test.cjs`, 5.1) runs the very
same text:

```js
// ---- Music panel hook (plan_MUSIC_KIT 2.7): begin ----
function installMusicHook(env) {
  // the body of wave 0's dev/host_hook.js installMusicHook, unchanged: musicUI, musicLoading, musicHeld and
  // musicWasPaused; musicHost {audio {play, running, muted}, hold, readOnly, cartId, log, palette}; the panel's
  // 'toggle' listener (lazy loadScript('music_kit.js') then loadScript('ide_music.js'), mount, show only while
  // open, the load-failure text and retry); onRunPause(); onCartSwitch(); returns
  // { musicHost, onCartSwitch, onRunPause, ui(), held() }
}
// ---- Music panel hook: end ----
```

The block uses nothing but its `env` argument and the globals `Promise` and `String`; the test runs it in a `vm`
context that holds only those, so a stray reference to an `app.js` variable fails in CI. `app.js` wires it once,
right after `editor = EP.Editor.create(...)` (display `app.js:1618`; `env.editor` is read as a value, and `editor`
is null before that line). The `let` sits with the other module-level `let`s (display `app.js:123`):

```js
let musicHook = null;
musicHook = installMusicHook({ EP: EP, el: el, loadScript: loadScript,
  getAudio: function () { return audio; }, getPrefs: function () { return prefs; },
  getPaused: function () { return paused; }, setPaused: function (v) { paused = v; }, refreshChip: refreshChip,
  editor: editor, getCartId: function () { return cartId; }, addLog: addLog, palette: palette });
```

Pinned call sites (display build line numbers, which move when S1.2 lands first):

- **Run/Pause.** v1's prefix was the exact line
  `if (musicHeld) { musicHeld = false; if (musicUI) musicUI.stop(); paused = false; refreshChip(); handBack(ev); return; }`.
  In v2 it lives in the factory as `onRunPause()` (without `handBack`, which belongs to `app.js`), and the
  handler (display `app.js:1351`) becomes
  `el.run.addEventListener('click', function (ev) { if (musicHook && musicHook.onRunPause(ev)) { handBack(ev); return; } paused = !paused; refreshChip(); handBack(ev); });`.
  A click during an audition ends it and leaves the console **running**, whatever its state was before.
- **Cart switch.** In `coldLoadCart` (display `app.js:820`), the line right after
  `editor.setBuffer(cartId, src);` is `if (musicHook) musicHook.onCartSwitch();`. Every cart switch goes through
  `coldLoadCart` before its early returns: the cart picker (`el.cart` change listener, `:1387-1396`),
  `putInEditor` for another cart (saves import and restore, draft restore, Log links; `:879`) and the boot load
  (`:1700`, where `musicHook` is still null or the panel is not mounted). `onCartSwitch()` hides the panel (which
  ends any audition and calls `hold(false)`) and shows it again when it is open, so it lists the new cart's
  tunes. Revert and the stuck-draft restore replace the text of the same cart without a switch; the panel
  follows `ext.version` for those (wave 0).
- **`el`** gains `musicPanel: $('musicPanel')` and `musicBody: $('musicBody')`. `palette()` is the one getter shared
  with the sprite editor (its plan lands first and adds it; this plan reuses it). The display build edits the
  `el` literal, the `prefs` object and the listener below the Run handler, so M4 is written on the rebased file.

**`audio.js` by default: unchanged.** M1-M5 do not touch it. `audio_test.cjs` (5.4, commit M3) pins its node
calls before any option is written, and both options must reproduce that log exactly while switched off.

**The dev switches** (review: the page's hash switches are exact strings, `app.js:7`, `:17`, `:43`, `:1289` and
`render.js:23`, so `#even-ticks` could never be combined with `#js`). Options A and B are read from **query
parameters**, once at boot, next to `HASH`: `const QS = new URLSearchParams(location.search);`, `even=1` for A and
`mfirst=1` for B. `app.js` passes them where it creates the synth (display `app.js:1617`):
`EP.Audio.create({ onState: onAudioState, evenTicks: QS.get('even') === '1', musicFirst: QS.get('mfirst') === '1' })`. They combine with each other and with every hash switch:
`index.html?even=1#js`, `index.html?even=1&mfirst=1#js`. The hash switches and `render.js` are not touched. The
display harness's static server drops the query when it maps a path (`page_check.mjs:28`), and so do the new
checks' servers (5.5). The README's debug-switch lines gain the two parameters (M6, M7).

**Option A, even tick timing** (commit M6; built off). Today each `drainAudio` starts every record at
`now + 12 ms`, so the up to 4 ticks a frame can run land on the same instant. Option A:

- `app.js` passes the frame (as built: `audio.play(records, frame, musicFrom)`; `frame` is `ec_stat(0)`, the frame counter,
  passed only for tick calls and only with `?even=1`; `musicFrom` is option B's). A load or reset window passes no frame
  and keeps today's timing. Without either option the call is `audio.play(records)`.
- `audio.js`: `t = anchorT + (frame - anchorF) / 60`. Re-anchor (`anchorT = now + 0.012`, `anchorF = frame`) when
  `t` is in the past, more than 100 ms ahead, or the frame went backwards.
- The 8-voice cap counts only the voices still sounding at the new start `t`.
- On only with `?even=1`. Measured (synth design probe F, 22 tunes) with 1, 2 and 4 ticks per drain: 21, 8 and 4
  tunes give exactly today's node calls; the others move start times or, in g10, steals. Music alone then steals
  no voice (today 18, all in g10, each 8 ms into a silent tail).
- The A/B for the user: Trailhead and Title Screen in a throttled tab, with and without `?even=1`.

**Option B, music loses first** (commit M7; built off):

- `drainAudio` reads `ec_audio_music()` and tags records `[n, count)` as music.
- When a ninth voice starts, the victim is the oldest **music** voice if one is sounding, else the oldest voice.
  With only one class sounding this is exactly today's rule; `audio_test` proves music-alone and effects-alone
  logs identical. A new music note is dropped when every sounding voice is an effect: when it would be the ninth voice
  and the other eight are effects, the oldest music voice is the note itself, so `audio.js` stops it at once and cuts no
  effect (`audio_test` `option_b` pins it). `musicFrom` is `ec_audio_music()` clamped to the record count, passed only
  with `?mfirst=1`. The panel host's `audio` gains `musicOff()` (true when `?mfirst=1` is on and the Music switch is off;
  the hook's `env` gains `getMusicOff()`), and the panel's sound note then adds "Music is off in the toolbar; the audition
  still plays."
- A **Music** on/off switch in the toolbar (pref `music` in `ember-pocket:v1:prefs`, default on; `savePrefs()`
  writes a fixed field list, so M7 adds `music: prefs.music` to it; it takes effect only with `?mfirst=1`). Off: `drainAudio` drops records
  `[n, count)`; effects play.
- **The audition is not affected by the switch**: it plays through `musicHost.audio.play`, not `drainAudio`, and
  pressing Play in the Music panel is an explicit request to hear the tune. When the switch is off the panel's
  note adds "Music is off in the toolbar; the audition still plays."
- On only with `?mfirst=1`; the toolbar control appears only then, until the user rules (10).

### 2.8 Insert and round-trip rules (pinned; all in the pure `planInsert`) [rewritten]

The tool never edits the textarea directly. It computes the new text, takes the single changed range (common
prefix and suffix) and calls `ext.apply(at, at + del.length, ins, caret, caret, 'music')` **once**. `apply`
records one history step (CART2 4.E.3; `music` is a single-step kind; `editor.js` needs no change because only
`type`, `del-back` and `del-fwd` coalesce). The 450 ms compile and hot swap follow as for any edit. Insert is
disabled while `host.readOnly()` is true.

Checks first (any failure: no edit, the message is shown in the panel):

- **The name** (case 4; replaces v1's "new id"): valid (2.1); no other block has this name; and no symbol named
  exactly `tune_<name>` exists outside the block being updated. The scan covers every entry of `sym.syms`,
  never `sym.byName`, and skips names containing `::` (a namespaced `a::tune_town` never collides).
- Every `@tune` begin has its end, under the v1 marker rule (a marker in a comment block or raw string is not a
  block); a broken block must be fixed or deleted by hand first, and the tool names its line.
- The tune validates (2.6).

Cases (numbered as v1; old-to-new: 1 to 1, 2 to 2 with `@entry`/`@on_reload` in place of `@on_tick`, 3 to 3, 4
"new id" to the name check above, 5 to 5):

1. **Update** (a block with this name exists): replace exactly `[block.start, block.end)` with `print(tune)`.
   Nothing else changes. The message: "Updated tune_<name>. It plays at the next hot swap if @on_reload calls
   tune_<name>(); otherwise press Reset."
2. **New tune, "Start it when the game starts" ticked, and the cart is safe**: the cart is **safe** when
   `sym.toks` (code only, so comments and strings never count) holds no call to any of the six music natives and
   no call to a `tune_*` function outside tune blocks, and no top-level hook is namespaced (else case 3 with the
   message "This cart already starts its own music; add tune_<name>(); where it should start").
   - The block goes before the first top-level hook declaration (`@entry`, `@on_tick`, `@on_reload`, ...),
     including the `@` and `//` lines directly above it; with no hook, at the end of the text.
   - `tune_<name>();` becomes the first statement of the `@entry` function and of the `@on_reload` function:
     a new line with the indent of the body's first non-blank line (4 spaces when the body is empty); in a
     one-line body (`{` followed by code on its line) it goes right after the `{` as ` tune_<name>();`.
   - A missing hook is created right after the block: `@entry` then `fn start_music() -> i64 {`,
     `    tune_<name>();`, `    return 1;`, `}`; or `@on_reload` then `fn reload_music() {`, `    tune_<name>();`,
     `}`, each followed by one blank line. A taken function name gets a digit (`start_music2`, ...).
   - The whole change, block and both hook edits, is the one range from the first changed byte to the last, so
     it is one `ext.apply` and one undo step. The message: "Added tune_<name> and started it in @entry and
     @on_reload".
3. **New tune otherwise** (box unticked, or not safe): the block only, at v1's caret anchor (the start of the
   first top-level declaration whose range ends at or after the caret, with its `@` and `//` lines; the end of
   the text when there is none; namespaces treated as one top-level declaration). The message: "Added
   tune_<name>. Call tune_<name>(); where it should start".
4. **The name check** (above).
5. The caret after the edit is at the start of the tune block's first line, and `apply` reveals it.

v1's rules for replacing an existing tune call inside `@on_tick`, and their depth counts, are dropped: v2 never
edits a cart that already manages its music.

**Round trip** (as v1). The panel lists `findBlocks(src)` as "Tunes in this cart": name, bars, bpm and a warning
badge when `ok` is false or `validate` fails. Each has an **Open** button; with the caret inside a block when the
panel opens, that block opens. Open runs `parse`: the text is the tune, and the marker line gives mood, seed
and rolls for "Generate a variation". A block the parser cannot read is shown with its error line and is never
overwritten by Insert (case 1 refuses). Re-print is stable: `print(parse(print(t)).tune) === print(t)` and
`printText(parseText(printText(t)).tune) === printText(t)` for every valid `t`.

**Copy** (a button next to Insert): puts `print(tune)` on the clipboard, with the RC 4.B.1 select-all fallback.

### 2.9 The generator, version 1 (pinned rules; golden checksums in 5.1) [kept, one note]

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
preset's tempo (v1 section 12, review item 2; in git history). Presets keep their own `tps` (2.10).

**Golden set** (5.1): the 16 parameter sets pinned in the 5.1 table: 4 moods x 4 sets, covering all 8 modes,
1, 2, 4 and 8 bars in every mood, drums on and off in every mood, all four drums/arpeggio combinations, seeds
0 and 999999, and `tps` at the mood's `MTPS` except two sets at 5 and two at 16 (the tool's range ends). For
each the test holds the FNV-1a 32 of `print(tune)` and the event-stream FNV, written once by MK0. Changing any
rule after the goldens are written needs `GEN` bumped to 2. Old blocks keep playing, because the text is the
tune.

**v2 note.** Everything above is the wave 0 generator the user approved by ear, and it is not changed: the same
tables, draw order and voice pass, `GEN` stays 1, and the rows of every golden tune and preset are byte-identical
(their `eventsFnv` are unchanged, 5.1). Where the text says "the player" it now means the core sequencer of 2.3,
which plays the same events. The only frozen value that changes is each golden's `printFnv`, because the block of
2.2 differs from v1's; it is re-frozen once at commit M2 (5.1). The fitted rows are never re-fitted for v2.
"MK0" above is wave 0 of v1, which is done; its tables and measurements are the ones written here.

### 2.10 Moods and presets (pinned names; UI text) [kept, hashes added]

Moods: **Calm**, **Tense**, **Upbeat**, **Wistful**. Presets set every control and then Generate. Names are our
own:

| Preset | Key | Mode | Mood | tps (bpm) | Bars | Drums | Arpeggio | Seed | Rolls |
|---|---|---|---|---|---|---|---|---|---|
| Hearth (cozy home) | F | major pentatonic | calm | 10 (90) | 4 | off | on | 1 | 0.0.0.0.0 |
| Night Walk | D | dorian | wistful | 10 (90) | 4 | on | on | 1 | 0.0.0.0.0 |
| Trailhead (adventure) | G | mixolydian | upbeat | 6 (150) | 4 | on | on | 1 | 0.0.0.0.0 |
| Danger | E | phrygian | tense | 7 (129) | 4 | on | off | 1 | 0.0.0.0.0 |
| Deep Cave | A | aeolian | wistful | 9 (100) | 8 | off | on | 1 | 0.0.0.0.0 |
| Title Screen | C | ionian | upbeat | 7 (129) | 8 | on | on | 1 | 0.0.0.0.0 |

**Seed and rolls are part of each preset** (review). The renders the user approved used seed 1 and rolls
0.0.0.0.0 (`render_mk.cjs` calls `presetParams(i, { seed: 1 })`), but wave 0's `PRESETS` had no seed and the
panel's preset handler left the Seed field as it was, so after **New seed** a preset gave a different tune. M2
adds `seed: 1` to every `PRESETS` entry, and `presetParams(i)` returns it; rolls are always 0 on Generate (the
panel's `readParams` passes none, and `generate` defaults them). M4's preset handler sets `ctl.seed.value =
String(pr.seed)` (and clears the seed's `aria-invalid`) before it calls `generate()`. Tests: `presets` (5.1)
checks `presetParams(i)` with no extra fields against the hashes below; `music_ui_test` presses New seed, then
picks each preset, and checks the tune's `eventsFnv`.

**Preset event hashes** (frozen; the `eventsFnv` of 5.1 for each preset with seed 1 and rolls 0.0.0.0.0; the twin
and the native core prototype give the same values, and so did the synth design's wasm2js module): Hearth `2fb99783`, Night Walk `f36837b9`,
Trailhead `9dc441b0`, Danger `4dd4b3a7`, Deep Cave `e6f4880c`, Title Screen `ddf862d6`.

### 2.11 DOM, CSS, keys and XSS (pinned) [revised]

- **Markup in `index.html`** (static and empty, after the Docs panel `#apiPanel`, so the panels below the
  status bar are Saves, Log, Docs, Music):
  `<details class="panel" id="musicPanel"><summary>Music</summary><div class="mk" id="musicBody"></div></details>`.
  No script tag is added: both files are lazy.
- **DOM** is built in `mount()` with `createElement`, `textContent`, `value`, `title` and `aria-*` only. There is
  no `innerHTML`. Cart-derived text (tune names, parse errors, block lists) is set only through `textContent`.
  The piano roll is a `<canvas>` drawn with 2D calls. Palette colours come from `host.palette().rgba` (2.7, a
  copy of the module's `ec_palette_rgba()` bytes; no copy of the palette hex table is written into
  `ide_music.js`). Theme tokens are read once per draw with `getComputedStyle`. When `rgba` is null (no module
  loaded), the roll draws with theme tokens only.
- **CSS** (`console.css`; wave 0's `ide_music.css` is inlined there, fenced by the comments `/* ---- Music panel
  (plan_MUSIC_KIT 2.11): begin ---- */` and `/* ---- Music panel: end ---- */`, and no separate CSS file ships):
  `.mk`, `.mk-row`, `.mk-roll`, `.mk-lane`, `.mk-list`, `.mk-note`, `.mk-meter` and their states. They use only
  existing tokens or black or white with alpha (RC 4.B.1). They add no `--hl-*`
  token and widen nothing past 360 px: the roll sits in an `overflow-x: auto` box, and controls wrap. Lane text
  inputs use the mono font at `font-size: 16px` (no iOS zoom on focus).
- **Keys** act only while focus is inside the panel. The tool adds no global shortcut and steals no editor or
  game key.

  | Key | Where | Action |
  |---|---|---|
  | Space or Enter | Play button (native) | play / stop |
  | Esc | anywhere in the panel | stop the audition (focus stays); the handler calls `preventDefault()` and `stopPropagation()`, so the page's own Escape listeners (Revert popover, keymap card, Screen popover) do not also run |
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
  integers and the fixed key, mode and wave words it formats itself, and row strings made only of the 2.2
  characters, one lane per line inside one raw string. No row character is `"`, so the raw string's `"""`
  can never close early; a quote, backslash, CR or any byte outside the 2.2 sets never reaches the literal
  (`injection`, 5.1).

v2 edits to 2.11, applied above: the panel order note, Esc's `stopPropagation`, the CSS file and the injection
rule for the raw-string block.

### 2.12 Deltas to the RC and CART2 specs (written into those plans in the commit that makes them true) [rewritten]

| Spec section | Delta | Commit |
|---|---|---|
| RC 2.1 (constants) | "Audio events" row: at most 32 records from the cart per call window, plus at most 8 from the music sequencer in a tick window (2.3); load and reset windows hold cart records only | M1 |
| RC 2.5 (natives) | rows 42-47 of 2.4 with their shapes, ranges and charges; the natives count becomes 47 | M1 |
| RC 2.8 (audio queue) | the queue holds 40 records: the cart's first (at most 32; `tone`/`beep` drop the 33rd as today), then the sequencer's (at most 6, in 8 reserved slots). New export `ec_audio_music()`: records `[ec_audio_music(), ec_audio_count())` are music. The read recipe is unchanged | M1 |
| RC 2.12 (timing, limits, traps) | the music sequencer charges 0 units; `music()` charges `len >> 3`; a tick that traps runs no sequencer step | M1 |
| RC 2.13 (lifecycle, hot reload) | the 2.4 lifecycle table: music state resets with the device on a cold start; a hot swap keeps it, empties the bad-text ring and applies the ghost rule (a stop, duck cleared) before `@on_reload`; `music_duck` acts only on a playing tune | M1 |
| (no RC text) the headless and ABI tests' per-tick audio asserts | "at most 32 audio records per tick" becomes `ec_audio_music() <= 32` and `ec_audio_count() <= 40`; the native count assert becomes 47 (2.3) | M1 |
| RC 2.15 (C ABI) | `ec_audio_music` row (`int(void)`, 2.8); `EC_EXPORTS` gains `_ec_audio_music`; `ec_abi_version()` stays 1 | M1 |
| RC 4.B.1 and CART2 2.13.1 (files and load order) | the static script order is the sprite plan's; the lazy files gain `music_kit.js` and `ide_music.js`, loaded by `loadScript()` the first time the Music panel opens, `music_kit.js` first | M4 |
| CART2 2.13.2 (`window.EP` surfaces) | `EP.Music` (pure; 2.6) and `EP.MusicUI` (`mount(root, ext, host)`) | M4 |
| CART2 2.13.3 (edit kinds) | the single-step edit kinds gain `music` (no code change: `editor.js` has no kind list to edit) | M4 |
| RC 4.B.3 (layout) | the panels below the status bar are **Saves**, **Log**, **Docs** and **Music**, in that order | M4 |
| RC 4.B.12 (synth) | options A and B of 2.7, each "off until the user rules", switched by the query parameters `even=1` and `mfirst=1` (combinable with the hash switches) | M6, M7 |
| CART2 2.14 ("Boot" row) | unchanged: nothing music-related loads before the panel opens | - |
| CART2 4.E.12 (page gates) | `check_console_web.sh` gains `music_kit_test.cjs` (M2), `audio_test.cjs` (M3) and `music_ui_test.cjs` (M4); its time rows print numbers and WARNING lines only; time limits live in the local `music_bench.cjs` (2.5); the script's run time under node 20 stays at most 6 minutes on this Mac | M2-M4 |
| CART2 2.12 (HOMEFIRE size and time) | unchanged limits; the game commits record the new size and the with-music timing | G2 |
| RC 2.5 `textw` row, RC 2.7 | v1's note ("load-bearing for the music player") is **not** added: the core never calls `textw` | - |

The sprite plan writes its own deltas to RC 4.B.1 and CART2 2.13 first (it lands first); M4 adds the music rows
after them.

---

## 3. Files and ownership [rewritten]

Ownership is per commit (section 6 and `plan_PHASE2.md`): one writer holds each shared file at a time. **CW**
(core worker) owns the core and module files in M1; **MW** (twin worker) owns `music_kit.js` and its tests in
M2-M3; **PW** (page worker) owns the shared page files in M4-M7. A file not listed is read-only.

| File | Change | Commit |
|---|---|---|
| `console/core/console_internal.hpp` | `Tune`, `Music`, `aq[(32 + 8) * 5]`, `aq_music`, `mu` in `Device` | M1 |
| `console/core/console_device.cpp` (it holds `device_reset`, `device_clear_audio`, `n_tone` and `reg()`; there is no `console_natives.cpp`) | the parser, the sequencer, the six natives and their `reg()` lines; `device_clear_audio`/`device_begin_tick` set `aq_music = 40`; `device_reset` resets `mu`; `tone`/`beep` keep `aq_n >= kMaxAudioEvents` (32) | M1 |
| `console/core/console_runtime.cpp` | `device_music_tick()` after the trap check in `runtime_tick`; the ring clear and the ghost rule in `runtime_load`'s hot path | M1 |
| `console/core/console_abi.cpp`, `console/core/ember_console.hpp`, `CMakeLists.txt` | `ec_audio_music` and its `EC_EXPORTS` entry; `kMusicEvents = 8` next to `kMaxAudioEvents` in `ember_console.hpp`; `debug::audio_music()` (the `debug` namespace is declared in `ember_console.hpp` and defined in `console_device.cpp`) if the C++ tests need it | M1 |
| `console/tools/console_run.cpp` | `--audio FILE` (5.3), re-cut on the display build's file (it gained `--dump-lit` and 35 changed lines there; the prototype's `console_run_audio.diff` is cut against the file before it) | M1 |
| `console/tests/console_headless_test.cpp` | `sec_music` (5.3); the per-tick audio asserts retargeted (2.3: `ec_audio_music() <= 32`, `ec_audio_count() <= 40`); the native count 41 becomes 47 with the six names in its set; the device probe's "40 calls queue 32" kept | M1 |
| `console/tests/music/` | the fixtures of 5.3: the 22 pinned tune texts (`<name>.tune`) with `pinned.txt` (name and event FNV), and the 14 lifecycle carts `life_*.ember`; the ragged-text table and the pause, duck and ghost scenarios are generated in `sec_music` | M1 |
| `console/tests/console_abi_test.cjs` (and whatever lists the exports) | `_ec_audio_music` present on both modules; its two per-tick `> 32` loops retargeted as in 2.3 | M1 |
| `console/tests/music_bench.cjs` | new: the local time bench of 2.5 (cases a-e); not run by `check_console_web.sh` | M1 (G1, G2 add the games' own music) |
| `web/console/ember_console.js`, `web/console/ember_console_js.js`, the module stamp | rebuilt once with `tools/build_console_web.sh` and `--fallback` | M1 (again at G1, G2 when a cart changes) |
| `web/console/editor.js` NATIVES table, `web/console/ide_lex.js` NATIVES set | the six natives, as the display build added its two: `['music', 'music(tune: u8[]) -> i64', 'play a tune text; 1 = playing, 0 = rejected (see Music)']`, `['music_stop', 'music_stop()', 'stop and forget the tune']`, `['music_pause', 'music_pause(on: i64)', 'freeze (1) or resume (0) the music']`, `['music_volume', 'music_volume(v: i64)', 'music loudness 0..15; effects unchanged']`, `['music_duck', 'music_duck(ms: i64)', 'rest the arpeggio and drums for ms']`, `['music_pos', 'music_pos() -> i64', 'the step played last, or -1']` | M1 |
| `web/console/dev/mock_console.js` | `_ec_audio_music` returning `_ec_audio_count()` | M1 |
| `console/tests/ide_logic_test.cjs` | one special call `music("tune a\nchords 0");` in the natives coverage (a plain string; a raw string would keep `\n` literally) | M1 |
| the cheat line in `docs/guide/40-console/00-ember-pocket.md` "### Sound" and the "Notes per tick" row | the six natives; "32 + 8 for music" | M1 |
| `web/console/ide_docs_data.js` | regenerated with `node tools/embed_console_docs.cjs` after every guide edit (never by hand) | M1, M5 |
| `web/console/music_kit.js` | wave 0 file with the 2.6 v2 edits | M2 |
| `console/tests/music_kit_test.cjs`, `console/tests/music_model.cjs` | wave 0 test with the 5.1/5.2 v2 sections; the lifecycle model | M2 |
| `console/tests/audio_test.cjs`, `console/tests/fake_audio.cjs` | new (5.4) | M3 (M6 and M7 add their sections to `audio_test.cjs`) |
| `web/console/ide_music.js` | wave 0 file with the 2.6/2.8 UI edits | M4 `01e1300`; M7 `29fe4e1` (the panel's sound note reads `host.audio.musicOff()`) |
| `console/tests/music_ui_test.cjs`, `console/tests/music_fake_dom.cjs` | wave 0 tests. The three hook sections (`lazy_load_race`, `run_pause_with_the_panel`, the cart switch of `review_fixes`) load the `installMusicHook` block cut from `app.js` by its two marker lines (2.7) instead of `dev/host_hook.js`; `source_hygiene` reads that block, the fenced Music panel block of `console.css` (2.11; the test slices between the two fence comments and fails if either is missing) instead of `ide_music.css`, and `music_fake_dom.cjs`, and drops wave 0's `dev/index.html`; a new case: New seed, then each preset, gives the 2.10 `eventsFnv`. The fake DOM is renamed so it cannot collide with the sprite editor's | M4 (M7: the panel note; M5: the Esc case on the summary line) |
| `web/console/index.html` | the 2.11 panel markup (M4 `01e1300`); the hidden Music button `#btnMusic` in the toolbar's `tb-sound` span (M7 `29fe4e1`) | M4, M7 |
| `web/console/app.js` | the 2.7 hook block between its markers, its wiring after `editor` is created, the Run/Pause line and the `coldLoadCart` call (M4 `01e1300`); `QS` and `?even=1`: `audio.play(records, frame)` (M6 `5d5eef0`); `?mfirst=1`, `musicFrom` for `audio.play`, the Music switch, the `music` pref in `savePrefs` and `getMusicOff` for the hook (M7 `29fe4e1`); a `keydown` listener on the panel so Esc on its summary line stops an audition (M5) | M4, M5, M6, M7 |
| `web/console/console.css` | the `.mk-*` rules (wave 0's `ide_music.css`, inlined) | M4 |
| `web/console/audio.js` | option A (M6 `5d5eef0`) and option B (M7 `29fe4e1`), each behind its switch (the options are `EP.Audio.create({ onState, evenTicks, musicFirst })`) | M6, M7 |
| `web/console/README.md` | the lazy files, one line on the Music panel (M4); the `even=1` and `mfirst=1` switches (M6, M7); the `music` pref (M7) | M4 `01e1300`, M6 `5d5eef0`, M7 `29fe4e1` |
| `tools/check_console_web.sh` | one gate line per new test (M2, M3, M4), each printing its elapsed seconds; no line fails on time | M2-M4 |
| `tools/page_check/music_check.mjs` | the real-page checks of 5.5 (headless Chrome over CDP); the option runs (M6, M7); the `--games` mode (G1) | M4 `01e1300`, M5 (Esc on the summary line, the `.mk-chk` labels in the coarse-pointer sweep), M6 `5d5eef0`, M7 `29fe4e1`, G1 |
| `docs/guide/40-console/00-ember-pocket.md` | "### Music" (4.5) | M5 |
| `docs/planning/plan_MUSIC_KIT.md` | this text (M0), section 11 (M5, G3) | M0, M5, G3 |
| `docs/planning/plan_RETRO_CONSOLE.md`, `docs/planning/plan_CART2_LIFESIM.md` | the 2.12 deltas, in the commit that makes each true | M1, M4-M7, G2 |

**Nobody touches** (under this plan): `src/` (the interpreter), `web/console/render.js`, `display*.js`,
`web/console/editor.js` beyond its NATIVES rows, the `ide_history/sym/assist/nav/find/md.js` parts, the sprite plan's files, the
shipped carts (until G1 and G2), `console/tests/golden.txt` (until G1 and G2), `.github/workflows/*`. A worker
that finds it needs one of these stops and reports.

---

## 4. Work spec

### 4.1 Sequence [rewritten]

Commits, each small and local, each with its gates (4.6, `plan_PHASE2.md`):

- **M0** (docs only): this plan replaces `docs/planning/plan_MUSIC_KIT.md`.
- **M1, the core commit** (CW): the core diff re-cut on the landed display build (the prototype diff applies to
  pre-display HEAD; renumber the natives 42-47; drop the measurement code), `music_pause`, the ring, the ghost
  rule, byte-safe chord echoes, the export, `console_run --audio`, `sec_music` and its fixtures, the ABI test,
  the NATIVES lists of `editor.js` and `ide_lex.js`, the `ide_logic_test` special call, the mock, the guide's
  natives rows and "Notes per tick" row, the docs embed, the RC deltas of M1, the retargeted audio asserts and the
  native count 47 (2.3), `music_bench.cjs` with its first measurement and the limits it pins into 2.5, and both
  modules with the stamp, all in one commit (as the display build did). CW prepares the core part in a separate
  worktree while the sprite editor lands; it lands at a hand-over of the shared page files (section 6).
- **M2** (MW): `music_kit.js` v2 (with `seed: 1` in every preset) and `music_kit_test.cjs` v2 (5.1, 5.2) with
  `music_model.cjs`, plus the gate line. Lands right after M1 (it tests the new modules).
- **M3** (MW): `audio_test.cjs` and `fake_audio.cjs` (5.4, with the pinned clock and bounded memory), passing on
  the unchanged `audio.js`, plus the gate line. It must land before any `audio.js` edit.
- **M4** (PW): the Music panel: `ide_music.js` (the preset handler resets the seed), the CSS, the markup, the
  app.js hook block and its wiring (2.7), `music_ui_test.cjs` (running the hook block cut from `app.js`) and
  `music_fake_dom.cjs`, the README lines, `tools/page_check/music_check.mjs`, the RC/CART2 deltas of M4.
- **M5** (PW): the guide's "### Music" (4.5), the embed, section 11 of this plan.
- **M6** (PW): option A behind `?even=1`, off. **M7** (PW): option B and the Music switch behind `?mfirst=1`, off.
  Both are A/B'd by the user (10).

### 4.2 The tool UI [revised]

Top to bottom inside `#musicBody` (desktop; on phones every row stacks and wraps):

1. **Settings row** (each control is a labelled native control): Preset (select of 2.10, plus "Custom"); Name
   (text input, default `town`, or the next free `song2`, `song3`, ... when taken); Key (C..B); Mode
   (8 labels such as "major (ionian)", "minor (aeolian)", "dorian", "major pentatonic"); Mood; Tempo (select
   5..16 shown as "129 bpm (7 ticks)"); Bars (1, 2, 4, 8); Seed (number input 0..999999) with a **New seed**
   button; Drums and Arpeggio checkboxes; Lead wave (select of 4) and Lead volume (range 1..15).
   - Key, Mode, Tempo, Lead wave and Lead volume call `revoice` (no regeneration; the notes stay).
   - Mood, Bars, Seed, Drums, Arpeggio and Preset call `generate`.
2. **Transport row**: **Play/Stop**, **Generate** (New seed + generate), **Insert into code** (or **Update in
   code** when the tune came from a block that still exists), **Copy**, **Fit voices**, the checkbox **Start it when the game starts** (2.8 case 2; on by
   default), and a status line: `Voices:
   4 of 5` (it goes amber above 5), the bpm and the loop length in seconds. The note area shows "Sound is
   off..." or "Tap to enable sound" (4.3), the last Insert result (the 2.8 case message, then "Ctrl+Z undoes
   it.") and, when Fit voices stops early, its "Could not fit" message (2.6).
3. **Roll** (canvas, horizontally scrollable): 15 lead rows (degrees 0..14, labelled with the note names of the
   current key and mode, tonic rows shaded), then one row each for bass, arpeggio, kick, snare and hat. Bar
   lines, a play cursor while auditioning, and the chord of each bar above it (a Roman numeral, upper case for
   a major triad and lower case for minor in the current mode). A roll tool toggle (radio buttons **Note /
   Hold / Erase**) sits above it.
4. **Lanes**: for each of Lead, Bass, Arpeggio, Drums, Chords: a label, a mono text input holding the row
   exactly as in code, a **Re-roll** button and a **Mute** checkbox (mutes apply to the audition only and are
   never written into code). Invalid characters set `aria-invalid` and show a one-line message
   ("Lead, bar 2 step 7: 'x' is not a degree (use 0-9, a-e, . or -)").
5. **Tunes in this cart**: the 2.8 list with Open buttons and warnings.

v2 edits to 4.2, applied above: the **Upgrade player** button is gone; the transport row gains the checkbox
**Start it when the game starts** (on by default; 2.8 case 2); the Insert note shows the message of the 2.8 case
that ran.

### 4.3 Audition [kept]

- The twin (`createPlayer`) steps once per 60 Hz tick on a `requestAnimationFrame` accumulator: `TICK_MS =
  1000/60`, at most 4 ticks per frame, the extra time dropped (the RC 4.B.7 rule). Each tick's events (lanes not
  muted) go to `host.audio.play(Int32Array)`. Edits during playback take effect on the next step, like a hot
  swap (2.4 rule 5).
- Play calls `host.hold(true)` and Stop calls `host.hold(false)`. Stop happens on the Stop button, Esc, panel
  close (`hide()`), a cart switch (`host.cartId()` changed), `document.hidden`, and `mount`'s `destroy()`.
- If `host.audio.muted()`, the note says "Sound is off. Turn on Sound in the toolbar to hear the tune." Play still
  runs and moves the cursor. If `!host.audio.running()` one frame after the click (the app's global gesture
  handlers try to unlock on the same click; they are on whenever the context is not running, RC 4.B.12), the note says "Tap to enable sound". The tool never
  unmutes or creates an AudioContext itself.
- The loop restarts at step 0 when it ends; Play always starts at step 0 (v1).

### 4.4 Manual edits [kept]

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
  covers each Insert as one step. Right after an Insert or Update, until the tune or the code changes,
  Ctrl/Cmd+Z in the panel undoes that code change through the editor's undo (`ext.undo`) and Ctrl/Cmd+Shift+Z
  redoes it; an Update that changes no text is not applied and opens no such window.

### 4.5 Docs (`docs/guide/40-console/00-ember-pocket.md`) [rewritten]

M1 adds the six natives to the "### Sound" cheat lines and changes the "Notes per tick | 32" row to "32, plus 8
for the music". M5 replaces the paragraph in "## 7. Sound" that starts "To play a tune, keep a sequencer in
globals" with a subsection **"### Music"** (no renumbering of later sections):

1. Quick start: open **Music**, pick a preset, press **Insert into code**. For a cart's first tune the music
   starts with the game (`@entry`) and after every edit (`@on_reload`).
2. The 2.4 table and the 8 rules in plain words: one tune at a time, your sounds unchanged, voices, jingles
   (`music_duck`, `music_pause`, `music_volume`; a duck only acts on a playing tune), cost (call where the scene
   starts, not every frame).
3. **Live editing**: "Put `tune_x();` in `@on_reload` too, or press Reset, to hear edited rows. Delete a tune's
   block and its calls, and the music stops at the next hot swap."
4. The tune text: the header words and the row characters as tables, with the Hearth block as the example, and
   what a rejected text logs.
5. No audio files are involved; tunes are text in the cart.

It contains no console brand names (1.3). Then regenerate `ide_docs_data.js` and run `--check`.

### 4.6 Done when (per commit) [rewritten]

Every commit (all of `plan_PHASE2.md`'s common gates):

- [ ] `cmake --build build --target console_headless_test console_run && ./build/console_headless_test --repo .`
      passes (M1 and every later commit that touches the core or a cart).
- [ ] When the core or a cart changed: `tools/build_console_web.sh` and `tools/build_console_web.sh --fallback`
      succeed (each runs the headless test on its module) and the module stamp matches.
- [ ] `bash tools/check_console_web.sh .` exits 0 under node 26.5.0 **and** node 20.18.1 (each by PATH prefix,
      `PATH="$HOME/.nvm/versions/node/v20.18.1/bin:$PATH"`).
- [ ] `node tools/embed_console_docs.cjs --check` passes.
- [ ] The ASCII check, the forbidden-API grep on the new page files, the originality grep and the private-name
      check (by hand, the pattern from the task prompt only) print nothing.
- [ ] `git status` shows only the commit's files (section 3); the commit is local; pushing asks the user.

Per commit:

- [ ] **M1**: `sec_music` passes in all three builds; `grep -nE 'clock_gettime|g_music_ns|music_ns|<time.h>'
      console/core` prints nothing; the device probe still queues 32 of 40 calls; `console_run` without
      `--audio` prints byte-identical output on the shipped carts; `ec_stat(14) == 0` asserts pass; the
      retargeted audio asserts and the native count 47 pass; `music_bench.cjs` ran on both modules under node
      26.5.0 and 20.18.1 (cases a-e of 2.5), its numbers are in the commit message, and the limits it pins are
      written into 2.5.
- [ ] **M2**: `music_kit_test: PASS` on both modules, with `player_identity`, `parse_text`, `lifecycle_model`,
      `module_equal`, `budget` (exact rows only; its time lines print, and never fail) and `shipped_carts`
      listed; the 16 `printFnv` confirmed and frozen in 5.1 (a different measurement would be written there); the
      line's elapsed seconds on node 20 in the commit message.
- [ ] **M3**: `audio_test: PASS` on the unchanged `audio.js`, in node's default heap (no `--max-old-space-size`);
      its harness check reproduces probe F's music-alone steal counts (18, 18 and 0 at 1, 2 and 4 ticks per
      drain over the 22 tunes).
- [ ] **M4**: `music_ui_test: PASS` (with the hook block cut from `app.js`); `node tools/page_check/music_check.mjs`
      passes on both modules (the main module, then the same page with `#js`); the display build's
      `page_check.mjs` still passes.
- [ ] **M6, M7**: `audio_test: PASS` with the option off (logs identical to M3's) and its own sections with the
      option on; `music_check.mjs` passes on both modules with the option off and with `?even=1` (M6) or
      `?mfirst=1` (M7), and M7 also with `?even=1&mfirst=1`.

---

## 5. Test plan [rewritten]

### 5.1 `console/tests/music_kit_test.cjs <REPO> [module.js ...]`: pure sections

As wave 0 (it loads `ide_lex.js`, `ide_sym.js`, `music_kit.js` and, from M2, `music_model.cjs` with node `vm`;
every section prints `ok <name>` or `FAIL <name>: <detail>`; the last line is `music_kit_test: PASS` or `FAIL`,
exit 1). Wave 0's sections and their v2 changes:

| Section | v2 |
|---|---|
| `player_text` | replaced by **`player_identity`**: the `createPlayer` source span (2.6) is 5,222 bytes, 128 lines, FNV-1a 32 `0x14cf697f` (confirmed at M2) |
| `format_example` | the 2.2 Hearth block, printed from the Hearth preset, equals the fenced text of 2.2 byte for byte |
| `determinism` | unchanged; `eventsFnv` must equal the table below; `printFnv` is the v2 value |
| `format` | `parse(print(t))` and `parseText(printText(t))` round trips for the goldens, 200 random sets and the worst case (24-character name, seed 999999, rolls 999, key A#, `minor_pentatonic`, triangle 15, tps 16, 8 bars); every 8-bar block <= 1,000 bytes |
| `music_rules`, `edits`, `fit_voices`, `reroll_revoice`, `presets`, `timing_generate` | unchanged (v1 text below for the first three); `presets` also checks that every `PRESETS` entry has `seed: 1` and that `generate(presetParams(i))`, with no extra fields, gives the 2.10 hashes |
| `parse_rejects` | block-level errors: missing end marker; the name in the text differs from the marker; two `music(` calls; a body that is not one call; a non-raw string |
| **`parse_text`** (new) | the 38 ragged texts of 5.3 and one text per template: `parseText` returns exactly the line the core logs (without `music: `), including both byte forms (`'x'` and `byte 0xHH`) for `chords` and for each lane; accepts exactly what the core accepts (CRLF, tabs, blank lines, any header word order, a repeated header word). At M2 the section checks the 38 ragged and 60 template texts, the acceptance table and 3 lone surrogates (each parses like its `TextEncoder` bytes, `EF BF BD`) |
| `validate_numbers` | the name in place of the id; the rest as wave 0 |
| `insert` | v2's cases, as exact before/after strings: an empty cart (case 2 creates both hooks); `@entry` and `@on_reload` present, multi-line and one-line bodies; only `@entry` present (creates `reload_music`); `start_music` already taken (gets `start_music2`); a cart that calls `music_stop()` or a `tune_*` function (case 3 with its message); a namespaced hook (case 3); the box unticked (case 3 at the caret anchor); the caret in a function, a comment, a sprite raw string and a namespace; update (only the block changes); a name taken by another block, by `fn tune_town` outside a block and by a later `global tune_town` (refused), `namespace a { fn tune_town() {} }` (not a collision); markers in a comment and in a raw string (not blocks); HOMEFIRE itself (case 2 on a cart of its size, with its own hooks). For case 2 the test asserts one contiguous range |
| `injection` | names `a"b`, `x(); evil`, `Town`, 25 characters, and rows containing `"`, `\`, a newline, `"""` or `/*` are refused by `print` and `printText`; `planInsert` returns `ok: false` |
| `ui_load`, `source_hygiene` | unchanged (v1 text of `ui_load` below; hygiene also bans the strings `PLAYER` and `mu_wait`) |
| **`lifecycle_model`** (new) | the model (2.6) on the scripted lifecycle of `DNS/life` (same name, edited rows, another name, stop, pause, a duck called while paused, a duck running when a pause starts, a duck called while stopped and then a new tune, a duck spanning a switch to another name, a stop during a duck then the same name, volume, `music_pos`) gives the stream hashes the core gives in `sec_music` 4 (5.3), copied into the test as literals. At M2 the model reproduces the ten hashes listed in 5.3 on the `life_*` tunes over 3,600 ticks, and a lane at volume 15 tells `music_volume(0)` from `music_volume(1)`. The core's scripted calls run **before** `ec_tick(t)`, so a swap "at 1800" takes effect in tick 1800 and the model's script for it is `[1800, ...]` |

v1's text of four sections that v2 keeps unchanged (the numbers are v1's item numbers):

4. **`music_rules`**, on the golden and random tunes: lead pitch classes are in the mode's melody mask;
   strong-beat lead onsets are chord tones of their bar (unless no chord tone is in the mask within +-3),
   **except the loop's last onset**, where the cadence rule wins; bass pitch classes are in the parent scale;
   the loop's last lead onset has `d % 7` in `{0, 2, 4}`; the onset density `n64 = trunc(onsets * 64 / steps)`
   (steps = `bars * 16`) is in 8..48 for every tune and at least 10 for calm tunes of 2 bars or more (the 2.9
   templates give 8..16 for calm, 20..24 tense, 32..40 upbeat and 12..20 wistful; MK0 adjusts these limits
   with the tables if it retunes them); `voices(simulate(t, 2 loops)).max <= 5`; at most 6 events per tick.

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

**Golden sets.** The parameter table is v1's (block names `g01`..`g16`; every set has rolls `0.0.0.0.0` and the
mood's lead wave and volume, 2.9; mode labels as in v1):

| # | name | mood | key | mode | bars | seed | tps | drums | arp |
|---|---|---|---|---|---|---|---|---|---|
| 1 | `g01` | calm | F (5) | major pentatonic (6) | 4 | 1 | 10 | off | on |
| 2 | `g02` | calm | C (0) | ionian (0) | 1 | 42 | 5 | on | on |
| 3 | `g03` | calm | A (9) | minor pentatonic (7) | 8 | 777 | 10 | on | off |
| 4 | `g04` | calm | D (2) | lydian (3) | 2 | 123456 | 16 | off | off |
| 5 | `g05` | tense | E (4) | phrygian (2) | 4 | 777 | 7 | on | off |
| 6 | `g06` | tense | A (9) | aeolian (5) | 8 | 31337 | 7 | on | on |
| 7 | `g07` | tense | C# (1) | dorian (1) | 1 | 9 | 16 | off | on |
| 8 | `g08` | tense | B (11) | mixolydian (4) | 2 | 2024 | 7 | on | off |
| 9 | `g09` | upbeat | G (7) | mixolydian (4) | 4 | 5 | 6 | on | on |
| 10 | `g10` | upbeat | C (0) | ionian (0) | 8 | 64 | 6 | on | on |
| 11 | `g11` | upbeat | F# (6) | major pentatonic (6) | 2 | 999999 | 5 | off | on |
| 12 | `g12` | upbeat | D# (3) | aeolian (5) | 1 | 0 | 6 | on | off |
| 13 | `g13` | wistful | D (2) | dorian (1) | 4 | 11 | 10 | on | on |
| 14 | `g14` | wistful | A (9) | aeolian (5) | 8 | 808 | 10 | off | on |
| 15 | `g15` | wistful | G# (8) | minor pentatonic (7) | 2 | 3 | 10 | on | off |
| 16 | `g16` | wistful | E (4) | phrygian (2) | 1 | 65535 | 10 | off | off |

| # | `eventsFnv` (frozen in wave 0; unchanged) | `printFnv` v2 (frozen at M2) |
|---|---|---|
| g01 | `2fb99783` | `4b02a6d3` |
| g02 | `f4206566` | `d025f339` |
| g03 | `56214cf7` | `a068eeab` |
| g04 | `1f962eb6` | `6b3f3adf` |
| g05 | `6b1532d5` | `ee87960d` |
| g06 | `e5bb8d25` | `955e197b` |
| g07 | `1401740c` | `e5669b05` |
| g08 | `16460a29` | `058f1356` |
| g09 | `aaf93ed9` | `ee20adb3` |
| g10 | `da1fa944` | `ce8dc8df` |
| g11 | `8d0ab2c7` | `06c4db8d` |
| g12 | `69b5c837` | `1210e5b8` |
| g13 | `088a0922` | `de524cf1` |
| g14 | `52407849` | `1a0b7eaf` |
| g15 | `7de0fa86` | `d1714299` |
| g16 | `ba4afff3` | `95d80029` |

`eventsFnv` is the FNV-1a 32 of `t,wave,f0,f1,ms,vol\n` for every event of `simulate(tune, 3600)`; it is the
contract between the generator, the twin and the core. M2 measured the 16 v2 `printFnv` (`determinism`, the print of
each golden tune) and every one equals the column above, so nothing was re-frozen: both columns are the frozen set.
A different `printFnv` would be written here with a note in its commit message; an `eventsFnv` change is a failure,
never a re-freeze.

### 5.2 Module sections (run once per module argument)

| Section | Contract |
|---|---|
| **`module_equal`** (replaces `twin_equal`) | For the 22 pinned tunes (16 goldens and 6 presets), 200 random tunes (seeded) and 8 edge tunes (tps 2 and 30, silent and absent lanes, arpeggio rate 4 at tps 5, rests, holds across `\|` of 8 and exactly 16 steps, a 17-step hold at tps 7, CRLF and tab indentation): a cart that calls `music(text)` once in `@entry`, 1,200 ticks (3,600 for the 22), and the same with `music(text)` every tick. Every tick's records `[ec_audio_music(), ec_audio_count())` equal the lifecycle model's events, in order; the 22 equal their pinned `eventsFnv`; `ec_audio_music()` equals the cart's own record count. On the wasm2js module the random set is every fifth tune (40 of 200; 2.5 "Keeping the gate fast"); on the wasm EH module all 200. The 17-step edge tune shows the hold cap in the record (1846 ms, not 1963: the note is cut at 16 steps and the next onset lands on step 17); a twin with a 17-step cap fails it on both modules |
| **`parse_text`** (module) | the 5.1 texts (38 ragged, 60 template, 2 lone surrogates: 100) run against the module: for each of the 100 texts a cart calls `music(text)` in `@entry`; the core's one `music: ` log line equals the twin's error and the call returns 0 with no record for 20 ticks; an accepted text logs nothing and returns 1; a high byte in a text is echoed as `byte 0xHH` and the log line holds only bytes 0x20..0x7e |
| **`lifecycle`** | 21 scenarios as carts (same name with new rows, another name, stop, pause, duck cases, volume and the others of 5.1 `lifecycle_model`): the records, `music_pos()` before the sequencer and the stream hash equal the model's, tick by tick. The ring of 4 (5.3 item 3): 1, 2 and 4 bad texts called every tick log 1, 2 and 4 lines; 5 cycling log on every call; a hot swap of the same source and a cold load each log once more |
| `budget` | exact rows (fail): units 0 per tick (a music-only cart against its muted copy), <= 6 music records per tick, `ec_audio_music() <= 32`, `ec_audio_count() <= 40`. Time rows (print only): cases a and b of 2.5 on this module (the mean over the six presets, absolute ms per tick like the bench, and the bare floor printed beside them), warm minimum of 3, one line each, `budget: <case> <module> <ms> ms per tick (limit <L>)`, plus `WARNING: ...` when over M1's limit. They never fail the test |
| `hot_swap` | an 8-bar tune at step 100 hot-swapped to the same name cut to 2 bars: no trap, the step wraps; to a source with the block deleted: music records stop from the next tick (ghost rule); to a source that fails to compile: unchanged stream; a tune name that appears only in a comment keeps the music; a tune started by `@on_reload`; a pause kept across a swap |
| **`shipped_carts`** v2 | Three copies of each embedded cart (`ec_cart_*`), built in memory and loaded in the module only (never written to disk), each run 1,300 ticks with wave 0's scripted input (and, on the wasm EH module, also without input). **music**: before G1, the cart with Hearth inserted by `planInsert` case 2 (no shipped cart starts music of its own, so the test asserts case 2 and that the cart holds no `music` or `music_pos` token; G1 adds the second branch, case 3 with the 2.8 message, and narrows the token check to the rule below: no `music_pos`; `music(` only as a statement inside a tune block); from G1 on, the shipped cart itself. **muted**: the music copy with every `music(r"""tune ` replaced by `music(r"""tunx ` (same length; the test asserts the count equals `findBlocks(src).length`). The parser rejects each muted text at line 1, so the muted copy makes the same native calls with the same charges (`len >> 3` is charged before parsing; measured, top table) and never plays: `music_duck`, `music_pause`, `music_stop` and `music_volume` then change nothing (2.3). **bare**: the music copy with every tune block, every `tune_<name>();` statement and every music-native call statement removed. Checks: load rc 0, no trap, and no diagnostics except, in the muted copy, one `music: line 1: the first line must start with 'tune <name>'` log line per tune text. Against **muted**, on every tick (and for `@entry`, `ec_stat(13)`): `ec_stat(1)` equal, the framebuffer FNV equal, the cart records `[0, ec_audio_music())` equal. Against **bare**, on every tick: the framebuffer FNV and the cart records equal (units differ only by the calls). The music records equal the lifecycle model's for the calls the cart made. The comparison is valid only if the cart never branches on `music()`'s return value or on `music_pos()`; the test fails if the cart's code tokens (`sym.toks`) hold `music_pos` or use `music(` other than as a statement inside a tune block |

**The scene scripts and `shipped_carts`** (as built, G1 and G2). The four scene scripts of `plan_PHASE2.md` section 5
are fixtures in `console/tests/music/scenes.txt`, one line each (cart, `--input`, ticks, watched variables, what it
reaches, the transitions); the voice gate V replays them through `console_run --audio` and `audio_test.cjs
--voices`. `shipped_carts` is a different run: 1,300 ticks per cart, LAST EMBER through its title, play, pause,
resume, game over and a restart, HOMEFIRE through its pinned `home` taps (title, day, a jingle, design mode). Both
games are now their own music copy (case 3, the 2.8 message), the muted copy matches them on every tick, and the bare
copy (tune blocks, tune calls and music-native statements removed) matches on the framebuffer and the cart records.
A cart edit that moves a scene fails the V gate until its line in `scenes.txt` is re-derived (8, item 11).

### 5.3 Native checks: `sec_music` and `console_run --audio`

**`sec_music`** (in `console/tests/console_headless_test.cpp`, fixtures in `console/tests/music/`):

1. The 22 tune carts, `music()` in `@entry` and per tick: the eventsFnv of each equals the pinned value.
2. The ragged texts, each in its own cart (`r = music(text)` in `@entry`, `log` of `r`): the exact log line
   below, `r == 0`, no records. And the accepted ones play.
3. The ring: one bad text called every tick logs once; two alternating log 2 lines; five cycling log on every
   call; a hot swap of the same source logs again once; a cold load logs again once.
4. Lifecycle (`DNS/life`, made permanent): same source hot swap (stream unchanged, `@entry`-only and per-tick
   calls); edited rows under the same name with no `@on_reload` call (the old rows keep playing); edited rows
   with the call (the new rows from the current step); another name (restart); the ghost rule (block deleted:
   stop before `@on_reload`; the name left in a comment: kept; a CR or tab between `tune` and the name: kept); a
   failed compile (unchanged); cold load, `ec_reset`, FORCE_COLD (reset); a trap at tick 100 then `ec_resume`
   (the step not advanced on the trap tick); volume 7; duck 900 (arpeggio and drums silent for 54 ticks);
   `music_duck(16)` (nothing); stop and `music_pos`; pause: no records, `music_pos` frozen, `music()` of the
   same name keeps the pause, another name clears it. The duck rules of 2.3: `music_duck(900)` while paused
   stores nothing (after `music_pause(0)` the arpeggio and drums play at once); a duck running when the pause
   starts freezes and finishes after `music_pause(0)`; `music_duck(900)` after `music_stop()`, then `music()`:
   the new tune's arpeggio and drums play from its first step (the LAST EMBER thunder case); `music_stop()`
   during a duck, then the same name: no duck; a duck spanning `music()` of another name keeps counting (the new
   tune's lead and bass at once, its arpeggio and drums after the duck); the ghost rule during a duck clears it.
   Each case's stream hash is copied into `lifecycle_model` (5.1). Pinned at M1 (the stream hash over
   `t,wave,f0,f1,ms,vol\n` of 3,600 ticks of `life_frame` and its siblings): the base (music in `@entry`, and every
   tick) and the hot swap of the same source (`@entry`-only and every-tick) `2fb99783`; edited rows called at the
   swap or every tick `c2e01887`; edited rows with no call `2fb99783` (the old rows keep playing); another name
   `a85a3b59`; cold load or `ec_reset` at 1800 `b03b8ba6`; a trap at tick 100 then resume `d756425c`;
   `music_volume(7)` `4b531766`; `music_duck(900)` at tick 200 `ff0ab16f`; `music_stop()` at 500 `d6f0334d` (this
   one is from `console_run --audio`: `sec_music` pins only the `music_pos` values and record counts of its cart).
   The pause, duck-while-paused or stopped, duck-spanning-a-switch and ghost cases are asserted structurally (tick
   windows, the first drum or arpeggio tick) on the d and e test tunes; `lifecycle_model` reproduces those
   expectations and pins no hash for them.
5. The queue: a cart that calls `tone` 40 times per tick queues 32, and the music's records follow at 32..37;
   `ec_audio_count() <= 40`; `ec_audio_music()` is the cart's count; load and reset windows have
   `ec_audio_music() == ec_audio_count()`.
6. The sticky voice: a cart that sets `voice()` once and then calls `beep` gets identical records with and
   without a tune.
7. Units: LAST EMBER and HOMEFIRE avg and max units, frame FNV and `saves0` identical with and without a tune.
8. The muted copy (5.2): a cart calling `music()` with an accepted text every tick and its copy with `tunx`
   give identical `ec_stat(1)` on every tick and identical `ec_stat(13)` (the `@entry` units); the copy logs one
   line and queues no music record.
9. The retargeted asserts of 2.3: on both shipped carts with a tune inserted, every tick has
   `ec_audio_music() <= 32` and `ec_audio_count() <= 40`; the natives are exactly 47.

**The ragged lines** (pinned; from the 38-text probe):

| Text | `music:` log line |
|---|---|
| canonical, CRLF with tabs, blank lines between lanes | none (accepted, returns 1) |
| no lane labels, no indentation | `line 2: a line must start with lead, bass, arp, drums or chords` |
| a row one character short | `lead: the row has 15 characters, need 16 for 1 bar` |
| `tps` with no value | `line 1: a header word needs a value` |
| `lead pulse` with no volume; `lead 4 7`; volume 20 | `line 1: lead needs a wave (square pulse triangle saw) and a volume 1..15` |
| header only | `chords is missing (one digit 0-6 per bar)` |
| empty; only blank lines | `empty tune` |
| an extra line `tempo 5` | `line 3: a line must start with lead, bass, arp, drums or chords` |
| `tps 99`; `tps 1`; a 12-digit `tps` | `line 1: tps must be 2..30 (ticks per step; 10 = 90 bpm)` |
| `key 15`; a 12-digit key | `line 1: key must be C C# D D# E F F# G G# A A# B (or 0..11)` |
| `mode 9` | `line 1: mode must be major dorian phrygian lydian mixolydian minor pentatonic minor_pentatonic (or 0..7)` |
| bass `x` | `bass, bar 1 step 4: 'x' is not a bass note (use r, t, f, o, . or -)` |
| a UTF-8 letter in the lead row | `lead, bar 1 step 3: byte 0xc3 is not a degree (use 0-9, a-e, ., ~ or -)` (amended by plan_MUSIC_SLIDE) |
| chords `0x` | `line 2: chords: bar 2: 'x' is not a chord (use 0-6)` |
| a UTF-8 letter in chords | `line 2: chords: bar 2: byte 0xc3 is not a chord (use 0-6)` (v2; the prototype echoed the raw byte) |
| a 240-character row | `line 2: lead: the row is longer than 8 bars` |
| `tune Town`; a 25-character name | `line 1: the name must be a lowercase letter then up to 23 letters, digits or _` |
| `song a` | `line 1: the first line must start with 'tune <name>'` |
| `speed 5` | `line 1: unknown header word (use tps, key, mode, lead)` |
| `chords` twice | `line 3: chords is given twice` |
| a space inside a row | `line 2: lead needs one row with no spaces` |
| 9 chord digits | `line 2: chords needs 1 to 8 digits, one per bar` |
| chord `7` | `line 2: chords: bar 2: '7' is not a chord (use 0-6)` |
| a bar separator replaced | `lead, bar 1: expected '\|' between bars` |
| 18 words on the header | `line 1: too many words on the line` |
| 4,097 bytes | `tune too large (max 4096 bytes)` |
| drums `8`; arp `5`; lead `f` | `drums, bar 1 step 1: '8' is not a drum code (use 1-7, . or 0)`; `arp, bar 1 step 1: '5' is not an arpeggio code (use 2, 3, 4, . or -)`; `lead, bar 1 step 1: 'f' is not a degree (use 0-9, a-e, ., ~ or -)` (lead text amended by plan_MUSIC_SLIDE) |

**`console_run --audio FILE`** (in M1): writes one line per record, `t,wave,f0,f1,ms,vol,M` or `...,C` (music or
cart, from `ec_audio_music`), with `t = 0` for the `@entry` window, `t = -T` for a `--swap` load at tick `T`, and
`t >= 1` for ticks. At the end it prints one summary line, only with the flag: `audio music=N music_fnv=H
cart=N cart_fnv=H max_tick=N max_music=N max_cart=N`, the hashes over `t,wave,f0,f1,ms,vol\n` for `t >= 1`. The
music FNV of the 22 pinned tunes equals `pinned.txt`. The tool's final `ticks=... audio=N` line still counts every
record of a tick, cart and music, so it differs from before only on carts that call `music()`. The audio file is also
written when `@entry` traps.
Without the flag the output is byte-identical to today's for carts that do not call `music()`. The game work uses
it twice: the G0 adapter turns dumps into the WAVs the user picks from (`plan_PHASE2.md` section 5), and `audio_test.cjs --voices` runs the
same dumps through the real `audio.js` for the voice gate (5.4).

### 5.4 `console/tests/audio_test.cjs` and `fake_audio.cjs` (M3)

`fake_audio.cjs` is the synth design's recording `AudioContext` (oscillators, buffer sources, gains, filters, the
compressor; every node call logged as text, numbers rounded to 1e-9), with two changes for bounded memory: each
log line is folded into a running FNV-1a 32 and a line count instead of being kept (the design's probe held every
line in arrays and needed a 12 GB heap), and a source is dropped from the clock's list once its `onended` has
fired. `audio_test.cjs` loads the real `web/console/audio.js` with it in a `vm` context (with a seeded
`Math.random`, as the design's `loadAudio` did) and runs in node's default heap; its last line before the verdict
prints `heapUsed`, which must stay under 512 MB (11-17 MB at M3).

**The clock** (pinned, copied from the design's probe F so its counts reproduce). A run feeds ticks `t = 1 .. T`
with `K` ticks per drain (K = 1, 2 or 4; the page runs up to 4 ticks in one frame and every record of that frame
starts at the same `currentTime + 0.012`, `app.js:1198-1209`). Before tick `t`'s records are played, the test calls
`advance(floor((t - 1) / K) * K / 60)`: `currentTime` becomes that value, and every source whose scheduled stop
time is at or before it gets its `onended` (earliest stop first), which runs `audio.js`'s own `killVoice`. The
clock never moves inside a drain. Then `play()` gets tick `t`'s records as one `Int32Array`. The `@entry` window
(t = 0) is played at `currentTime` 0 before tick 1.

**Steals and classes.** `audio.js` creates exactly one source per record (`playOne`), in record order, so the
test maps the n-th source created to the n-th record played and knows its class: music (`M`) for records
`[ec_audio_music(), ec_audio_count())`, cart (`C`) for the rest, or as tagged in a dump (5.3). A steal is a
`stop()` with no argument on a source whose scheduled stop time is later than `currentTime` (that is how
`killVoice` cuts a voice; `onended` only fires after the stop time, so it never counts). The stealer is the
record whose `playOne` is running at that moment. Each steal is reported as `C<-M`, `M<-C`, `C<-C` or `M<-M`,
and as **audible** when the victim's `start + ms / 1000` is later than `currentTime` (otherwise it was in its
silent 20 ms tail).

Sections:

1. The six presets through the twin, 3,600 ticks, drained 1, 2 and 4 ticks at a time: 18 hashes, pinned at M3
   on the unchanged file. Harness check: over the 22 pinned tunes, music alone steals 18, 18 and 0 voices at
   K = 1, 2 and 4 (probe F's counts on the same `audio.js`); at M3 every steal (18 at K = 1, 18 at K = 2) is
   `M<-M` and none is audible.
   Pinned (`<hash of every node call>:<node calls>`):

   | Preset | K = 1 | K = 2 | K = 4 |
   |---|---|---|---|
   | hearth | `ae7fb378:18042` | `82e956a4:18042` | `7edaddc4:18042` |
   | night_walk | `90c4763d:14720` | `8bc1b7a4:14720` | `607f826a:14720` |
   | trailhead | `67094f17:45467` | `bee03f25:45464` | `407cde47:45464` |
   | danger | `06ad90dd:14734` | `74e61a81:14728` | `e5bb0009:14728` |
   | deep_cave | `b0a31f1b:12402` | `c9e30aa7:12402` | `bda79d55:12402` |
   | title_screen | `4a342583:39028` | `b2df1d59:39022` | `c0335477:39022` |
2. Both games' **cart windows** only, records `[0, ec_audio_music())` of the `std` (LAST EMBER, 3,600 ticks) and
   `home` (HOMEFIRE, 1,300 ticks) runs, from the wasm EH module, K = 1: 2 hashes pinned at M3 (`std`
   `254cc43b:2568`, `home` `0ad31ea5:635`). Before G1 the cart
   window is the whole window; after G1 and G2 these hashes still hold, because the cart's own records do not
   change (5.2), so no game commit re-pins them.
3. Mute, locked context and no context: no node calls.
4. From M6: option A off gives the hashes of sections 1-2; on, its own hashes (pinned at M6) and no steal in the
   music-alone runs. From M7: option B off gives the pinned hashes; on, music-alone and effects-alone logs equal
   the off logs; a mixed run steals music voices first; the Music switch off drops music records only.
5. **From G1 (LAST EMBER) and G2 (HOMEFIRE): the game with its music.** The whole window `[0, ec_audio_count())`
   of the same runs (the wasm EH module), K = 1, 2 and 4: 3 hashes per game, pinned by the game commit; the steal
   table printed. (CI; no time limit; estimated at a few seconds per game under node 20.) The long scene scripts of
   `plan_PHASE2.md` section 5 (up to 13,000 ticks) are not run here: they run only in `--voices`, locally.

**`audio_test.cjs --voices <dump> ...`** (local, by hand, in the game commits; it needs `console_run`, which CI's
web job does not build): reads `console_run --audio` dumps (5.3: `t,wave,f0,f1,ms,vol,M|C`) of the scene scripts
of `plan_PHASE2.md` section 5, plays each at K = 1, 2 and 4 under the clock above, and prints per dump and K the
steal table, the maximum sounding voices and the ticks of every `C<-M` steal. It exits 1 on any `C<-M` steal
unless it is run with `--accept <file>`, a short text naming the scene, the steals and the user's by-ear decision,
which the commit message quotes.

### 5.5 Real-page checks (`tools/page_check/music_check.mjs`; headless Chrome over CDP)

The harness follows the display build's `tools/display/gl/page_check.mjs`: the script starts its own node
`http` static server on one port and a headless shell (the `HS` environment variable) whose CDP debugging port is
a second port, and stops both at the end. (In `page_check.mjs`, 9541 is its HTTP server and 9543 Chrome's CDP
port; neither is "a module".) Music check: **HTTP 9561, CDP 9563** by default, overridable with `PORT` and `DBG`
as `page_check.mjs` allows; never 8765-8768; never the user's browser or the Browser pane. Each run writes under
its own `OUT` directory, which also holds the shell's profile (`OUT/.profile`). The server maps a request path to
a file and ignores the query string (as `page_check.mjs:28` does).

**Both modules.** Every check below runs twice: on `web/console/index.html` (the main wasm EH module) and on
`index.html#js` (the wasm2js fallback, which `app.js` loads when the hash is exactly `#js`). The options run on
top: `?even=1` (M6 on), `?mfirst=1` (M7 on) and `?even=1&mfirst=1` (both), each also with `#js`.

Checks:

1. Boot: no `music_kit.js` or `ide_music.js` request before the panel opens; after the first open, each loaded
   once (close and reopen: nothing loads). The lazy-load race (close the panel while loading) leaves no mount.
2. Desktop width and 375 px: the panel renders and `scrollWidth <= innerWidth`.
3. Play with a stubbed `audio.play` (installed by the script on the page, never committed): records at the
   preset's rate; the chip shows PAUSED; Stop restores the run state; Run during an audition ends it and leaves
   the console running; a cart switch through the cart picker ends the audition and the panel lists the new
   cart's tunes; the same through a saves import of another cart (`putInEditor`).
4. Insert on LAST EMBER in the page (the repo cart is never saved): one undo removes the block and the hook
   calls together, one redo restores them; within 2 s of the compile `ec_audio_music() < ec_audio_count()` on
   step ticks; the perf readout rises by less than 2k units. The same insert on HOMEFIRE prints the time of
   `apply` and of the re-highlight that follows (risk 17; printed, no limit).
5. Round trip: open the inserted block, change a chord, Update: one undo step, only the block changes; a row
   made too short shows the warning and the game keeps running.
6. Esc in the panel stops the audition and the Screen popover, the Revert popover and the keymap card stay as
   they were.
7. Themes and console errors: none.
8. Audition tick <= 0.5 ms (printed; a WARNING line when over, like every time row).
9. **The quality ladder** (the display build steps the Screen look down after 30 slow frames, `render.js:13`,
   `:296`): with the panel open on the Soft look, 10 s of audition (the roll redraws every frame while the console
   keeps drawing): `EP.App.renderer().ladder` is unchanged.
10. Preset seeds: press New seed, then pick each preset: the panel's tune has the preset's 2.10 `eventsFnv`
    (read through `EP.Music` on the page).
11. The options (M6, M7): with `?even=1` the page boots, LAST EMBER with an inserted tune runs 10 s with no
    console error and the stubbed `audio.play` receives a frame number; with `?mfirst=1` the Music switch is
    shown, and off drops exactly the records `[ec_audio_music(), ec_audio_count())` while the audition still plays.
    With `?even=1&mfirst=1` both hold at once. Without either parameter, no Music switch is shown and
    `audio.play` receives no frame number.

**Games mode** (`music_check.mjs --games`, added in G1 and run by G1 and G2 as gate Pg of `plan_PHASE2.md`; HTTP
9571, CDP 9573), on both modules, for each game that has music:

1. Pick the game in the cart picker, press START: the stubbed `audio.play` receives music records (indices at or
   above `ec_audio_music()`) within 2 s, and no console error appears in 10 s.
2. Run/Pause: no records while paused; after Run, music records again. Pick the other cart and back: the
   music restarts from the game's own call (MK 2.4 cart switch).
3. LAST EMBER's in-game pause, as the user picked it (U3): with the default (`music_pause(1)`/`(0)`), after a
   START press during play no music records arrive until the next START press, then they resume; with another
   pick, the check states that pick's behaviour.

**Running the page checks.** The display check (Pd, `page_check.mjs`, defaults 9541/9543), the sprite check (Ps,
9551/9553) and this one (Pm, 9561/9563) are run at landing by the orchestrator, one at a time. A worker that
pre-runs a check in its own worktree sets its own pair (`PORT`/`DBG`, `plan_PHASE2.md` section 4) and its own
`OUT`, so no two shells share a port or a profile. The display build's own `page_check.mjs` runs in every commit
that touches `app.js`, `index.html` or `console.css`. Listening is the user's; the checks never judge sound.

---

## 6. Sequencing and coordination [rewritten]

The full commit table, the file locks and the gates are in `docs/planning/plan_PHASE2.md`; I copies the landed
commits into section 11. In short:

1. **Preconditions.** The display build lands first, rebased on the current HEAD, with both modules rebuilt
   (natives 40-41). The phase 2 evidence (this plan's `DNS`, the ragged texts, the synth design's probes) is
   copied to the local branch `wip/editor-tools-wave0` before anyone relies on it.
2. **The sprite editor goes first** (the user's ruling): its commits S1.1-S1.5 own the shared page files
   (`app.js`, `index.html`, `console.css`, `README.md`, `check_console_web.sh`, the guide, the embed,
   `ide_logic_test.cjs`).
3. **In parallel**, CW prepares M1's core part (`console/core`, `console_run`, `sec_music`, fixtures) in its own
   worktree; it touches no shared page file until its turn.
4. **M1 lands at a hand-over**: after S1.3 (the sprite UI) and before S1.4 (the sprite docs), the page worker
   releases the shared files; CW adds the NATIVES rows, the `ide_logic_test` call, the guide rows, the embed and
   both modules in one commit, then hands the files back. If the sprite track is already past S1.4, M1 lands
   after it instead; the order of the two docs edits does not matter as long as each regenerates the embed.
5. **M2 and M3** follow M1 (they test the new modules and the unchanged `audio.js`); they touch only their own
   files plus one gate line each, under the lock.
6. **M4-M7**, the page work, start after the sprite track has finished (its last commit S2), with PW owning the
   shared files.
7. **The games (G0-G3)** come after M5: renders of the candidate tunes for each scene, the user picks by ear,
   then one commit per cart with its module rebuild and gates. Options A and B can be A/B'd before or alongside
   G0; the games do not depend on them.

Rules carried over from v1: no generic lazy-panel helper is invented here (the sprite plan's lands first if it
adds one, and 2.7 then uses it, contingency 8.9); `palette()` is written once (by the sprite track).

---

## 7. Risks and mitigations [rewritten]

| # | Risk | Mitigation |
|---|---|---|
| 1 | Nobody in the automated loop can listen | the approved rows are byte-identical (`eventsFnv`); every new sound decision (options A and B, tunes in the games) goes to the user as rendered options (G0, 10) |
| 2 | Music and effects steal each other's voices; the page steals more than the model, because it batches up to 4 ticks into one start time and counts a voice until `onended` | the 5-voice budget and the fitted rows; `music_duck`; the game commits' voice gate runs the real `audio.js` at 1, 2 and 4 ticks per drain over scene scripts that reach every scene, and fails on any cart voice killed by a music start unless the user decided by ear (2.5, 5.4); the G0 renders include a 2-ticks-per-drain variant; option B ready (must-fix 10) |
| 3 | A hand-edited tune breaks the game | the strict parser rejects it with one exact log line and the music plays on; it never traps (`sec_music` 2) |
| 4 | Twin and core drift | `player_identity`, `parse_text`, `lifecycle_model` and `module_equal` on both modules in every gate run; `sec_music` 1 on the native build |
| 5 | rAF batching starts several ticks' notes together | as today (the approved sound); the voice gate and the G0 renders model it; option A fixes it if the user prefers it |
| 6 | Ghost music: a deleted tune keeps playing after a hot swap | the ghost rule (2.3). Known limit: a block left in the source keeps the music alive (deferred re-parse, 9) |
| 7 | Edited rows are not heard because only `@entry` calls the tune | insert case 2 puts the call in `@on_reload` too; the case 1 message and the guide say to add it or press Reset; `sec_music` 4 pins the behaviour |
| 8 | Native numbers clash with another branch | natives are resolved by name; the numbers are the order of `reg()` and the docs. M1 is cut on the landed display build (contingency 8.6) |
| 9 | Module drift: a core change without a rebuild | M1 commits the core, both modules and the stamp together; `check_console_web.sh` fails on a stale stamp |
| 10 | Shared page files with the sprite editor | one writer per file at a time (6, `plan_PHASE2.md`) |
| 11 | HOMEFIRE size | 32,626 of 45,000 ops, 19,488 of 40,000 literal bytes with its music (G2, 2026-12-10: budgets are compiled size, not source bytes); it was 32,523 and 18,116 before |
| 12 | Calling `music()` every tick costs units and time | about 100 units per call for 4 bars and about 0.02-0.03 ms per tick on wasm2js under node 20 (the literal), no change in sound; the guide says call where the scene starts; insert never adds a per-tick call |
| 13 | The bad-text ring hides errors | each bad text logs once per build; more than 4 distinct bad texts in rotation log every call, which is visible |
| 14 | Autoplay and mute make the audition silent with no reason | the 4.3 notes |
| 15 | The Music panel's Esc also triggers the page's popovers | `stopPropagation` (2.11); page check 6 |
| 16 | The scratch evidence vanishes | precondition P2 copies it to the wip branch; this plan pins every value the tests need (hashes, ragged lines, templates) |
| 17 | Insert case 2 is one range from the new block to the `@on_reload` edit; in a large cart the hooks can be far apart, so the range (and the re-highlight after `apply`) covers much of the text | the block goes right before the first hook, so the range is the hooks' span; `insert` has a HOMEFIRE-sized case; page check 4 times the apply on HOMEFIRE and prints it. If it is slow, case 2 is still one undo step; the numbers go to the user |
| 18 | Timing gates flake on CI or a loaded machine (CART2 measured -8.3% to +4.2% for a near-zero change) | CI fails only on exact things and prints time with WARNING lines; time limits live in the local `music_bench.cjs` with a re-run on a quiet machine (2.5) |
| 19 | The new gate lines push the CI job toward its 15-minute limit | the 6-minute budget on this Mac under node 20; wasm2js runs reduced sets, wasm EH full sets (2.5); each line prints its seconds |
| 20 | A stale duck silences the next tune's drums | a duck needs a playing tune and a stop clears it (2.3); `sec_music` 4 and `lifecycle_model` pin it |
| 21 | The page hook is untested in CI once it is inline in `app.js` | the hook is a factory between markers, and `music_ui_test` runs the text cut from `app.js` (2.7) |

---

## 8. Pre-decided contingencies [rewritten]

1. **The arpeggio sounds harsh** (user review): set it off by default in every mood and preset (v1 8.1).
2. **Roll editing misbehaves on phones**: ship the roll read-only, with the lane inputs, chord selects and
   Re-roll as the editing surface (v1 8.2).
3. **M1's measurement looks wrong, or a later bench run misses a 2.5 limit.** Case a (`music()` once): the
   sequencer is a few array reads per tick, so a case a time above 0.01 ms on wasm2js means a bug; profile
   `device_music_tick` (and `emit`) before pinning anything. Case b (`music()` every tick): under node 20 its
   cost is mostly building the literal in the interpreter (a cart function taking the same literal costs
   0.024 ms per tick on wasm2js, the same as the synth design's stub native), so a core fast path (skipping the
   parse when the bytes equal the last accepted text, a `memcmp`) would save only the parse; add it only if
   M1's numbers show the parse matters. Either way rule 7 stays: call where the scene starts, and insert never
   adds a per-tick call.
4. **A game misses a time row in the bench** (CART2 2.12's absolute rows, or the case d delta): move its
   `music()` calls out of `@on_tick` into scene changes; if it still misses, report the numbers to the user with
   the tune left out. CI is not involved (it only prints the numbers).
5. **`fitVoices` cannot reach 5** for a generated tune: a generator bug (v1 8.4).
6. **The display build has not landed when M1 is ready**: M1 lands on HEAD with natives 40-45, and the display
   build renumbers `backlight` and `light` to 46-47 when it rebases (its owner's call); every NATIVES list and
   the guide are regenerated in that rebase.
7. **The user rejects option A or B**: it stays off; a later commit removes its code if the user prefers no
   dormant code.
8. **No headless Chrome shell is available**: 5.5 is reported as not run; the node tests and `console_run` still
   gate (the hook's logic is covered in CI by `music_ui_test`, 2.7). Workers never use the user's Browser pane
   or ports 8765-8768.
9. **The lazy hook conflicts with a helper that landed first** (v1 8.5): use it, keeping the 2.7 host members.
10. **The gate script is over its 6-minute budget** after a commit: the wasm2js random set of `module_equal`
    drops to none (the 22 pinned and 8 edge tunes stay), then `shipped_carts` on wasm2js drops to LAST EMBER
    only; the wasm EH full sets are never cut (2.5).
11. **A scene script stops reaching its scene** (a later cart edit changes the game): re-derive it with the scan
    of `plan_PHASE2.md` section 5 and update the fixture in the same commit; the voice gate fails until it
    does.

---

## 9. Deferred (later work; not part of this build) [revised]

- **Live generator in the cart** (MK-LIVE; v1 decision 1).
- **Instrument header words** (graft 6): optional `bass`/`arp`/`drums` wave and volume words in the header, only
  after the user hears them; `GEN` 1 and every pinned hash stay free of them.
- **Re-parse from source at hot swap**: so that edited rows play without an `@on_reload` call, and a block left
  in the source no longer keeps the music alive.
- **Music state in saves**.
- **Swing, 3/4 time, tempo or key changes inside a song; song form beyond 8 bars; a counter-melody lane; slides
  and vibrato.** (Slides: merged 2026-12-22, PR #77; vibrato is still open. See `docs/planning/plan_MUSIC_SLIDE.md`.)
- **An SFX maker** in the same panel family, writing `tone` calls with a `music_duck` (1.5).
- **More moods and presets** (v1 decision 4).
- **An editor lint part** that marks a broken tune text while typing (it can call `parseText`).
- **Markov melody tables** or a **1/f degree source** (1.5).
- Never: audio files, WAV or MIDI export, sample playback.

---

## 10. Decisions for the user [revised]

**Status of the 2026-12-08 ruling ("use the defaults").** The generator stays in the tool only; the moods and
presets ship as they are; the sprite editor goes first. "No background music in the shipped carts this round"
is superseded by the 2026-12-09 request (the games get music after the tools, steps G0-G3). The player
robustness choice is moot: the core parser rejects a broken tune and never traps.

Open, each with a default (nothing waits on them until the step named):

1. **Even tick timing** (option A, M6). Default: built and off. Recommendation: turn it on if, in the A/B
   (Trailhead and Title Screen in a throttled tab, `?even=1` against no parameter), it sounds closer to the
   renders the user approved.
2. **Music loses voices first, and a Music on/off switch** (option B, M7). Default: built and off. Recommendation:
   turn it on after the A/B (`?mfirst=1`); with only music or only effects sounding it is identical to today, the
   switch defaults to music on, and the Music panel's audition plays even with the switch off (2.7). Needed
   before G2 if a game's voice gate shows cart voices cut by music.
3. **Which tunes play where in the games, and how many HOMEFIRE bytes to spend** (G0; the scene table of
   `plan_PHASE2.md` section 5). Defaults: LAST EMBER title Title Screen, play Danger, game over silent, the game's
   pause also pauses the music; HOMEFIRE title and day Hearth, dusk keeps the day tune, night Night Walk, the
   dream keeps the night tune, design mode keeps the current tune (about 1.2 KB of HOMEFIRE's 7,972 spare bytes).
   The user picks by ear from rendered options per scene.

---

## 11. Results (filled in at integration)

### 11.1 M1, M2 and M3 (landed)

| Commit | Subject | Result |
|---|---|---|
| M1 `936bf1c` | console: music natives 42-47, the core sequencer | native headless 1,625 checks, 0 failed; both module builds; ABI test 112 checks on both modules and both node versions; `check_console_web.sh` passes on node 26.5 and 20.18 |
| M2 `0918744` | console web: music kit v2, the twin of the core | `music_kit_test: PASS` on both modules; the 16 `printFnv` confirmed (5.1) |
| M3 `bded18a` | console tests: pin the synth's node calls | `audio_test: PASS` in node's default heap; pins in 5.4; gate C: node 20.18.1 176 s, node 26.5.0 104 s |

`music_bench.cjs`, M1, ms per tick (warm minimum of 3; the case a and b figures are the mean over the six presets;
this Mac, 1-minute load 4.6-5.5). Case c is the bare floor, a is `music()` once in `@entry`, b is every tick, d is
the delta with Hearth inserted against the muted copy of the same text:

| Module / node | c floor | a once | b every tick | d delta LAST EMBER | d delta HOMEFIRE |
|---|---|---|---|---|---|
| wasm EH / 26.5.0 | 0.0004 | 0.0003 | 0.0026 | -0.006 | -0.001 |
| wasm EH / 20.18.1 | 0.0004 | 0.0004 | 0.0040 | -0.006 | -0.020 |
| wasm2js / 26.5.0 | 0.0010 | 0.0006 | 0.0057 | +0.033 | -0.063 |
| wasm2js / 20.18.1 | 0.0013 | 0.0011 | 0.0262 | +0.001 | +0.063 |

The limits pinned from these are in 2.5. Case e, `ec_load` of HOMEFIRE (warm minimum of 5), FORCE_COLD and an
identical hot swap: wasm EH, node 26: 58 ms and 57 ms; node 20: 146 and 147 ms; wasm2js, node 26: 157-159 ms; node
20: 255-263 ms. With Hearth inserted the loads moved by 0-5 ms. The games with their music (case d, absolute): wasm
EH LAST EMBER 0.15-0.20 ms and HOMEFIRE 0.26-0.33 ms per tick; wasm2js under node 20 HOMEFIRE 3.27 ms (82% of its
4.0 ms row; worst tick 11.6 ms). Gate Pd (the display page check) passed; `ec_stat(14) == 0` asserts pass. M2's
module sections ran every tune set of 5.2 on both modules; M3's harness check reproduced the steal counts 18, 18, 0.

The Music panel, the option switches and the guide (M4-M7, 11.2) and the game commits (G1, G2, 11.3) add their own rows below.

### 11.2 M4 to M7: the Music panel, the guide and the options (landed)

| Commit | Subject | Result |
|---|---|---|
| M4 `01e1300` | console web: the Music panel | `music_ui_test: PASS` (1 s on node 20.18.1 and on node 26.5.0); `music_check.mjs` 176 checks (88 per module), 0 failed, both modules (load about 7). Audition rate 50.3 records per second measured, 48.9 modelled, the records exactly the first records of the twin's stream; twin tick 0.0005-0.0011 ms average over 3,600 ticks (limit 0.5), worst 0.1-0.3. Insert on LAST EMBER: 28,224 units per tick before, 28,214 after (limit +2,000), music records within 2 s of the compile, one Undo restores the exact text. Insert on HOMEFIRE (182,631 characters after), `ext.apply` / the whole Insert click / the second animation frame after it: 28.7-38.2 / 52.5-76.6 / 74.5-97.3 ms over five runs (load 2-7; printed, no limit). 10 s of audition left the renderer's ladder at 0. The framebuffer FNV after 240 ticks from a reset (1826759636 on LAST EMBER) is the same before the panel exists, with a tune inserted and playing, and after open, audition and close. New seed, then each preset, gives the six 2.10 `eventsFnv` |
| M5 | docs/guide: music in your cart | The guide's "### Music" (4.5): the quick start, the Hearth block with its two calls, how a tune plays, live editing, one tune for each scene, pausing, ducking and volume, the two tables of the tune text, and the six names the natives take. The old "To play a tune, keep a sequencer in globals" paragraph is kept as the lead-in (it now says it is for short sounds such as jingles) instead of being replaced. The four code examples were loaded through both committed modules inside a few lines of scaffolding and compile; the Hearth block plays in both modules once the cart has an `@on_tick` (music records from tick 1; the sequencer only steps after one, so the example carries an empty one and the guide says so). `?even=1` and `?mfirst=1` are not named: the plan does not ask for it. Embed version 3bfde780, `--check` passes. It also closes the two gaps M4 left: Esc with focus on the panel's summary line stops a running audition (with none running, it passes on to the page), and the coarse-pointer size sweep of `music_check.mjs` covers the `.mk-chk` labels. The panel's result note says "Ctrl+Z undoes it.", so right after an Insert or Update, until the tune or the code changes, Ctrl/Cmd+Z in the panel undoes that code change through the editor's own undo (Ctrl+Shift+Z redoes it); then Ctrl+Z is the tune undo again. An Update that changes no text is not applied, says "already up to date" and opens no such window. `music_ui_test` and `music_check` (the key, with focus on the panel's button) pin it. Gates: C rc 0 on node 26.5.0 (377 s, load 21-23) and node 20.18.1 (627 s, load 23-29), 116 ABI checks each, `music_ui_test` 1 s and 3 s; Pm: `music_check` full run (plain and the three option runs, both modules) on node 26.5.0, 856 checks, 0 failed (547 s, load 13-22) |
| M6 `5d5eef0` | console web: even tick timing, off by default | `audio_test` PASS on both nodes (8-10 s, heap 23-68 MB), the 18 pinned preset logs unchanged with the option off; with it on, 21, 8 and 4 of the 22 tunes (K = 1, 2, 4) keep today's node calls and music alone steals 0 voices at every K (today 18, 18, 0). Pinned logs with the option on: at K = 1 the six presets give today's logs; at K = 2 hearth, night_walk, deep_cave and trailhead are unchanged; at K = 4 all six differ. Page: 600 ticks of LAST EMBER with the inserted tune gave 180-181 plays of 201-202 records, each tick play carrying the frame number |
| M7 `29fe4e1` | console web: music gives up voices first, off by default | `audio_test` PASS on both nodes: music alone and effects alone with the option on give the pinned logs; in a mixed dump a music voice is cut where today's rule cuts the cart's. `music_check.mjs` runs every section on both modules under `?even=1`, `?mfirst=1` and both (2 plain runs and 6 option runs, 816 checks, 0 failed, load 4.7); with the switch off a game sound made 11 cart records of about 120, exactly the records before `ec_audio_music()`; the Music pref survives a reload |

**Deviations from the text above, as built (M4, M6, M7).**

- 5.5 check 1: the panel is mounted, not shown, when the files finish after a close (the hook of 2.7 says exactly that;
  `music_check` pins it: mounted, roll blank, panel closed, drawn at the reopen). Check 3 names a saves import as a
  `putInEditor` route, but in `app.js` only the Log's two Restore links (stuck draft, previous) call it, and it switches
  carts only when the link belongs to another cart; `music_check` stages a stuck HOMEFIRE draft, picks LAST EMBER, plays
  and presses Restore.
- 2.7: the list "Tunes in this cart" follows the code at the panel's next interaction (focus into the panel, Open, Insert),
  not at once; a restore into another cart goes through `coldLoadCart` first, so the list shows the restored text at the
  next interaction. A panel that polled `ext.version` would show it at once and was not built (cost on a 182 kB cart).
- 2.7 `audio.play`: the shape is `play(records, frame, musicFrom)` (option B needs a second number), and `app.js`'s
  `drainAudio(tick)` gained its argument. Without either option the call is `play(records)`.
- 2.11: the roll cells are 14 x 12 px on a fine pointer and 24 x 22 on a coarse one (the text says 24 and 44); every cell is
  also editable as text in the lane inputs. Every other control, the Lead volume slider included, meets 24 px fine and 44 px
  coarse. The coarse size is chosen when the roll is laid out (mount, show, any edit), not on a media-query change.
- 4.2 item 4: Mute boxes exist for the four voices, lanes 0 to 3 (Lead, Bass, Arpeggio, Drums); the Chords lane has Re-roll
  but no Mute, because the chord row is not a voice. (If five are wanted, it is a small follow-up.)
- 2.8 and 4.2: the warning badge for a block that parses but fails `validate` cannot occur, because the v2 parser holds every
  number and row to its range; a hand-edited block is valid or listed as unreadable with its error line, and Open and Insert
  over it refuse. The badge code stays. Copy writes `print(tune)` only ("Copied the tune."); the Insert note is the 2.8 case
  message followed by "Ctrl+Z undoes it.".
- 5.4 section 4: the Music switch's drop of music records lives in `app.js`'s `drainAudio`, so `audio_test.cjs` cuts that
  function out of `app.js` and runs it in a `vm` (`drain_audio`; the cut follows the text `  function drainAudio(`), and
  `music_check` repeats the check on the real page.
- 2.7 option A: the victim is the oldest voice among those sounding at the new start (a voice that ended by then, or starts after it,
  is not counted or cut); under option B the oldest music voice among those. The re-anchor test is `t < now`, `t > now + 0.1` or
  `frame < lastF` (the frame is lower than the previous one); a frame that is not a finite number >= 0 uses today's timing.
- Node 20 has no global `WebSocket`, so `music_check.mjs` needs node 26; the module and audio tests run on both.
- The audition keeps its own 60 Hz pacing and `audio.play(ev)`, so the A/B for `?even=1` needs a tune inserted into a cart.

### 11.3 G1 and G2, the games' music (landed)

| Commit | Subject | Result |
|---|---|---|
| G1 `76f491a` | last_ember: background music | the cart grows from 26,450 to 28,520 bytes; compiled 3,692 ops and 3,250 literal bytes; golden.txt untouched; the cart's own audio hash is as before (`audio_test` std `254cc43b:2568`) |
| G2 `f3ce5d8` | homefire: background music | the cart grows from 182,028 to 184,736 bytes; compiled 32,626 ops and 19,488 literal bytes (it was 32,523 and 18,116 at `29fe4e1`) against the 45,000 and 40,000 budget; golden.txt untouched; cart audio hash as before (`audio_test` home `0ad31ea5:635`) |

**What the user picked** (by title, each a shipped preset at seed 1): LAST EMBER plays Title Screen on the title and
Danger in play, is silent in game over, and pauses the music with its in-game pause. HOMEFIRE plays Title Screen on
the title, Hearth by day, at dusk and at dawn, and Night Walk at night; the dream panel keeps the night tune and
design mode keeps the current one (neither makes a call). Both games write the blocks as `planInsert` does, before
`@entry`. The calls sit where the scene changes (`music_scene()` in LAST EMBER, `music_phase()` in HOMEFIRE), in
`@entry` and in `@on_reload`. Neither cart reads `music()` or `music_pos()`.

**Ducks.** LAST EMBER's `play_seq()` ducks for the jingle's length and its thunder ducks 900 ms. HOMEFIRE's jingles
duck for their length, and the duck is taken when a jingle starts to sound, not when it is queued: `jingle()` ducks
when the sequencer is idle and `seq_tick()` ducks when it takes the next jingle from the queue (`jing_ms()` counts
100 ms a note). This differs from the copy the user heard.

**Voices and steals** (gate V: the four scene scripts of `console/tests/music/scenes.txt`, the real `audio.js`
through `fake_audio.cjs`, K = 1, 2 and 4 ticks per drain; the table is `audio_test --voices`'s print, audible steals
in brackets):

| Script | Ticks | C<-M | M<-C | C<-C | M<-M at K = 1, 2, 4 | Most voices sounding |
|---|---|---|---|---|---|---|
| LAST EMBER `std` | 3,600 | 0 | 0 | 0 | 0, 0, 0 | 8 |
| LAST EMBER pause script | 600 | 0 | 0 | 0 | 0, 0, 0 | 8 |
| HOMEFIRE `home` | 1,300 | 0 | 0 | 0 | 1 (1), 3 (2), 2 (2) | 8 |
| HOMEFIRE dusk, night, dream, dawn | 13,000 | 0 | 0 | 0 | 1 (1), 3 (2), 2 (2) | 8 |

No cart voice is killed by a music start (`C<-M` is 0 everywhere at every K), so option B (`?mfirst=1`) was not
needed. The user has not yet ruled on U1 (`?even=1`) or U2 (`?mfirst=1`); both ship off. HOMEFIRE's one to three
`M<-M` steals are music voices only. `audio_test` section 5 pins the whole window of each game run with its music at K
= 1, 2 and 4: LAST EMBER `44de3da3`, `e69356a0`, `355988d3` (12,980 node calls), HOMEFIRE `41c86693`, `a0f203f4`,
`20ddfe74` (6,989 to 6,995 node calls).

**Other gates on the final tree** (1-minute load in brackets): `console_headless_test` 1,656 checks, 0 failed [4.7-5.0];
both module builds and their ctest pass, the stamp is current [7-13]; `check_console_web.sh` rc 0 on node 26.5.0
[4.9-9] and node 20.18.1 [8-14], 116 ABI checks each; Pd 180 ok [9-16]; Ps 410 ok [6.5] (a first run at load 12-16
missed only the two ladder-after-40-strokes checks, a known flake under headless GL load); Pm 816 ok [12-15]; Pg 49
ok [15-22]; `audio_wake_check` 39 ok [8-22]; `audio_test` PASS on both nodes, no pin moved.

**Timing** (gate T, `music_bench.cjs` case d, ms per tick, and case e for the HOMEFIRE load column; the music against
the bare or muted copy; the quiet figures are the verdict, the loaded ones are noise of both signs):

| Module / node | LAST EMBER delta | HOMEFIRE delta | HOMEFIRE load, FORCE_COLD / hot swap, music / bare (ms) | 1-minute load |
|---|---|---|---|---|
| wasm EH / 26.5.0 | -0.0001 | 0.0060 | 57.1 / 56.2 and 56.4 / 55.4 | 2.9-3.5 |
| wasm2js / 26.5.0 | -0.0020 (load 6.9) | 0.0009 | 154.7 / 154.9 and 155.5 / 154.6 | 2.9-3.5 |
| wasm EH / 20.18.1 | -0.0001 | 0.0045 | 144.1 / 142.5 and 144.7 / 143.6 | 3.3-4.3 (LAST EMBER 3.8-4.3) |
| wasm2js / 20.18.1 | -0.0282 (load 7.0-8.2) | -0.0017 | 259.6 / 270.8 and 257.2 / 261.7 | 3.3-4.3 |

The two wasm2js LAST EMBER figures come from that commit's own runs at the loads shown, not from quiet runs.
The delta limit is 0.010 ms on wasm EH and 0.130 ms on wasm2js (2.5), and the case e delta limit is 10 ms: every
quiet figure is inside both. The CART2 2.12 load rows (100 ms on wasm EH, 350 ms on wasm2js) hold under node 26 and
for wasm2js under node 20. Under node 20 wasm EH the bare cart is already over the 100 ms row (142.5 ms), so there
only the delta gates, as 2.5 says. Row means with the music in LAST EMBER, from the runs at load 4 to 8: wasm EH
0.158 ms and wasm2js 0.623 ms on node 26, 0.255 and 2.683 on node 20 (rows 1.0 and 4.0). HOMEFIRE's per-tick row mean
with its music has no quiet figure: the run at load 20 read 4.28 ms with the music and 4.31 muted on wasm2js under
node 20, which is the load, not the music; M1's figure for it with Hearth, 3.27 ms, stands. Runs at loads of 9 to 36
read deltas up to +0.0435 on EH and deltas of both signs elsewhere; seven interleaved runs of the same pair gave a
minimum delta of 0.0001 ms.

---

## 12. Review notes

### 12.1 Phase 2 judge (2026-12-09): traceability

The phase 2 design round compared three music designs; the judge picked the native sequencer, with 10
must-fixes and 10 grafts. Each is traced to this plan:

| Item | Where in this plan | Test | Commit |
|---|---|---|---|
| Must-fix 1: ghost music on hot swap | 2.3 ghost rule; 2.4 lifecycle | `sec_music` 4; `hot_swap` | M1, M2 |
| Must-fix 2: no pause/resume | 2.4 native 44 `music_pause` | `sec_music` 4; `lifecycle_model` | M1, M2 |
| Must-fix 3: exact compare, not FNV + length | 2.3 accept path (parse every call, no hash) | `sec_music` 4 (edited rows, same name); `module_equal` per-tick calls | M1, M2 |
| Must-fix 4: the 4-entry bad-text ring, tested | 2.3 ring | `sec_music` 3 | M1 |
| Must-fix 5: insert rule 2 only when safe; insert v2 tests | 2.8 cases 2-4 | `insert`; page check 4 | M2, M4 |
| Must-fix 6: remove the measurement-only code | 2.3 "Removed from the prototype" | 4.6 M1 grep | M1 |
| Must-fix 7: queue 32 + 8; RC 2.1, 2.8, 2.12; asserts; 40 calls queue 32 | 2.3 Queue; 2.12 | `sec_music` 5; ABI asserts | M1 |
| Must-fix 8: re-cut after the display build; natives 42+; one rebuild; time against CART2 2.12 | 4.1 M1; 2.5 | `music_bench.cjs` (local gate, cases a-e, measured first at M1); CI's `budget` prints only | M1; G1, G2 |
| Must-fix 9: twin drift (UTF-8 error lines, `module_equal` 22 + 200 + 6, `parse_text`, `createPlayer` unchanged) | 2.6; 5.1; 5.2 | `parse_text`; `module_equal`; `player_identity` | M2 |
| Must-fix 10: voice headroom by ear; option B ready | 2.5 voices row; 2.7 option B; 5.4; 10.2 | `audio_test` 4, 5 and `--voices` (the real `audio.js`, K = 1, 2, 4); G0 renders at K = 1 and 2 | M7; G0-G2 |
| Graft 1: the 4-entry ring | 2.3 | `sec_music` 3 | M1 |
| Graft 2: even tick timing, off, A/B on Trailhead and Title Screen | 2.7 option A; 10.1 | `audio_test` 4 | M6 |
| Graft 3: music loses first via `ec_audio_music()`; Music pref | 2.3 export; 2.7 option B | `audio_test` 4; page check | M1 (export), M7 |
| Graft 4: `fake_audio.cjs` and `audio_test.cjs` (six presets, both games' one-shots, bounded memory) | 5.4 (pinned clock; lines folded into an FNV; ended sources dropped) | `audio_test` 1-3 | M3 |
| Graft 5: the `probe_g` timing method as a gate after the rebuild | 2.5 (the method of `music_bench.cjs`; a local gate, since CI timing is noise) | `music_bench.cjs`; CI prints | M1; G1, G2 |
| Graft 6: instrument header words later, `GEN` 1 free of them | 9 | - | - |
| Graft 7: the minimal design's pause semantics | 2.4 native 44 | `sec_music` 4; `lifecycle_model` | M1, M2 |
| Graft 8: `planInsert` cases 1-5; marker and summary lines byte-identical | 2.8; 2.2 (deviation D1 below) | `insert`; `format_example` | M2 |
| Graft 9: ragged texts with exact log lines | 5.3 (38 texts) | `sec_music` 2; `parse_text` | M1, M2 |
| Graft 10: the `console_run` audio dump and its time scheme | 5.3 | used by G0 | M1 |

**Deviation D1 (graft 8).** The marker line is byte-identical to v1. The summary line keeps v1's template up to
`vol <LV>.` and replaces the last sentence, "Call tune_<name>(); once per frame.", with "Call tune_<name>(); to
play it.", because in v2 a per-frame call is unnecessary and costs units (2.4 rule 7).

### 12.2 Corrections to the phase 2 design text

- The parser has **23** log templates (the prototype's 22 plus the byte form for `chords`), not 21; the
  prototype echoed a raw non-ASCII byte for `chords`, which v2 replaces with `byte 0xHH`.
- The design's `ide_logic_test` special call `music(r"""tune a\nchords 0\n""")` would pass a literal backslash
  and `n` (raw strings keep escapes as written). The call is `music("tune a\nchords 0");`.
- The published `cart2/tools/console_run` predates natives 33-41 and cannot load today's HOMEFIRE; M1 builds the
  runner from the repo (`cmake --build build --target console_run`) and every check uses that build.
- HOMEFIRE is 182,028 of 190,000 bytes at `81ef31a` (v1 said 156,581 of 160,000).
- The shasum manifest of v1 4.1 and 4.6 is gone: the files are tracked, so `git status` and `git diff` list
  changes.

### 12.3 v1 review notes

The v1 review of 2026-12-08 and its two follow-ups are in git history (`docs/planning/plan_MUSIC_KIT.md` at
`81ef31a`, section 12). They concern the in-cart player, which v2 retires; their generator items (the 2.9
tables, the golden sets, `fitVoices` termination) still hold and are part of the kept sections above.

### 12.4 Adversarial review of this spec (2026-12-09): where each item is answered

Issues (in the review's order; "PH" is `plan_PHASE2.md`, "SD" the sprite delta, "Pm N" check N of 5.5):

| # | Issue | Answer | Test | Commit |
|---|---|---|---|---|
| 1 | blocker: the G1/G2 units gate could never pass (music calls charge units) | the baseline is the **muted copy** (`tune` -> `tunx`, same length, same charges, never plays; measured equal on the prototype runner), compared on every tick for units, frame FNV and cart records; a **bare** copy (music removed) is compared for frame FNV and cart records (5.2; PH section 4) | `shipped_carts`; `sec_music` 8 | M1, M2, G1, G2 |
| 2 | timing limits as hard failures in CI | CI prints numbers and WARNING lines only; limits live in the local `music_bench.cjs` with the quiet-machine re-run (2.5) | `budget` (print only); `music_bench.cjs` | M1, M2, G1, G2 |
| 3 | limits taken from another design on node 26 | M1 measures this core on both modules and both node versions (cases a-e) and pins 2x its own numbers; rule 7 and 8.3 give the node 20 per-tick cost (0.02-0.03 ms, mostly the literal: `rev2/floor.cjs` 0.024 ms with a cart function) | `music_bench.cjs` | M1 |
| 4 | presets pin no seed; the panel keeps a New seed | `seed: 1` (rolls 0) in every preset and in 2.10; the preset handler resets Seed (2.10) | `presets`; `music_ui_test`; Pm 10 | M2, M4 |
| 5 | music can cut the games' effects unseen | the voice gate runs the real `audio.js` via `fake_audio` at K = 1, 2, 4 over scene scripts reaching every scene; any `C<-M` steal fails unless decided by ear (2.5, 5.4); G0 renders add K = 2 (PH section 5). Partly corrected: LAST EMBER's `std` does reach game over (about t650 and t1550, measured); the pause, HOMEFIRE's night and the dream need the scene scripts, now measured and pinned in PH | `audio_test --voices`; `audio_test` 5 | G0, G1, G2 |
| 6 | dev switches cannot combine with `#js` | query parameters `even=1`, `mfirst=1`; hash switches and `render.js` untouched (2.7) | Pm 11 on both modules | M6, M7 |
| 7 | a duck set while stopped waits for the next tune | a duck needs a playing, unpaused tune; `music_stop()` and the ghost rule clear it; a switch keeps it (2.3, 2.4) | `sec_music` 4; `lifecycle_model` | M1, M2 |
| 8 | the model's "re-applies volume and duck" was unclear | the model text of 2.6: fresh player only after a stop (mv carried, duck 0); otherwise the twin keeps `mv` and `P.state.q` itself | `lifecycle_model` (duck across a switch) | M2 |
| 9 | `console_natives.cpp` does not exist | `console/core/console_device.cpp` (3) | - | - |
| 10 | the lock table missed shared files | PH section 2 adds `console_run.cpp`, `console_abi_test.cjs`, `mock_console.js`, `lit.hpp`, `ide_history.js`; `--audio` is re-cut on the display build's `console_run.cpp` (3) | - | P1, S1.1, M1 |
| 11 | ports misread (9541 HTTP, 9543 CDP) | one HTTP and one CDP port per check, the fallback by `#js`, own `OUT`, landing runs serialised (5.5; PH section 4; SD E19) | Pm, Ps | M4, S1.3 |
| 12 | the Run/Pause prefix and the cart-switch call site unpinned | the exact v1 line and the v2 handler line; `onCartSwitch()` after `editor.setBuffer` in `coldLoadCart` (2.7) | `music_ui_test` (hook block); Pm 3 | M4 |
| 13 | SD E12/E16: the UI test reads a deleted CSS file, and its z-index check would match other rules | SD E12/E16/E18: the test reads `console.css` and checks the `.ide-spr` rule block for `z-index: 8` and the phone rule for 45 | `ide_sprite_ui_test` | S1.3 |
| 14 | the `<= 32` asserts and the native count 41 | retargeted to `ec_audio_music() <= 32`, `ec_audio_count() <= 40`; 47 natives (2.3, 3) | ABI test; headless; `sec_music` 9 | M1 |
| 15 | `audio_test` game hashes: which window | section 2 pins the cart window (unchanged by the games); section 5 pins the whole window at G1/G2 (5.4) | `audio_test` 2, 5 | M3, G1, G2 |
| 16 | P0 restores the user's files after only telling them | PH: P0 asks the user first (decision U0), with what the patch holds | - | P0 |
| 17 | no quality-ladder check during audition | Pm 9 (5.5) | Pm | M4 |
| 18 | the hook loses CI coverage | the hook is the wave 0 factory between markers in `app.js`; `music_ui_test` runs that text in CI (2.7) | `music_ui_test` | M4 |
| 19 | the G0 adapter is undefined | PH section 5: the dump reader, the K = 1 and K = 2 start-time mapping, peak, clipped samples, voices and steals per WAV, and the compressor note sent with the renders | - | G0 |
| 20 | HOMEFIRE has 5,343 lines | SD E4, E17 | - | S0 |

Missing items:

| # | Missing item | Where |
|---|---|---|
| 1 | M1 times this core on both modules and node 20 and 26; limits from those runs | 2.5 (matrix a-e); 4.6 M1 |
| 2 | where timing limits live | 2.5 "Where limits live"; 1.4 Gates row; 2.12 CART2 4.E.12 row |
| 3 | preset seed and rolls, the handler reset, the UI test | 2.10; 5.1 `presets`; `music_ui_test` (3); Pm 10 |
| 4 | a voice-steal gate with the real `audio.js`, and scene scripts that reach every scene | 2.5 voices row; 5.4 (clock, classes, `--voices`); PH section 5 (the scripts, measured) |
| 5 | a G0 render variant with rAF batching | PH section 5 (K = 2 WAVs) |
| 6 | combinable dev flags, Pm runs per module with each option | 2.1, 2.7 "The dev switches"; 5.5 check 11; 4.6 M6/M7 |
| 7 | HOMEFIRE's title and design mode; LAST EMBER's pause | PH section 5 scene table; 10.3 |
| 8 | the Run/Pause line and the cart-switch call sites | 2.7 |
| 9 | retargeted audio asserts and the native count 47 | 2.3; 3; 4.6 M1; `sec_music` 9 |
| 10 | the gate run time against CI's 15 minutes and the doubled local gate | 2.5 "Gate run time" and "Keeping the gate fast"; 8.10 (CI runs node 20 only; the two-node run is local) |
| 11 | a node test of the inline hook | 2.7; 3 (`music_ui_test`) |
| 12 | a quality-ladder check | 5.5 check 9 |
| 13 | a pinned `fake_audio` clock | 5.4 "The clock" |
| 14 | the Music switch and the audition; a duck set while stopped | 2.7 option B (the audition plays); 2.3 (no duck is stored) |
| 15 | the dump-to-WAV adapter with peak and clip reporting | PH section 5 |

## State of the boxes (checked 2026-12-26)

11 boxes of this plan are done, although they were never ticked: Gate lists of a finished job: 8b0fa0e0, e448dc45, c3010bc9; music_kit_test, audio_test, music_ui_test, sec_music; the switches even=1 and mfirst=1 are in web/console/app.js:9.
