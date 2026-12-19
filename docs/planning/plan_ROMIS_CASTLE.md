# plan_ROMIS_CASTLE: ROMI'S CASTLE (a four-wing fairy adventure cart) for Ember Pocket

Status: implementation spec, 2026-12-19. The read-only design step is done (an engine research pass and a design draft,
reconciled here). No cart code exists yet. This document is **the contract** for the cart `romis_castle`. It builds on
`docs/planning/plan_RETRO_CONSOLE.md` (**RC** below) and follows the shape of `docs/planning/plan_CART3_WARMLINGS.md`.
Plain numbers such as "3.3" mean sections of this plan. Every RC rule about carts stays in force unless a section here
changes it. The queue entries are `TODO.md` ("New Game — Romi's Castle") and the "Romi's Castle" section at the end of
`docs/ROADMAP.md`.

**The request** (user, 2026-12-19, verbatim): "Let's add a new game called Romi's Castle." Asked which style the
library lacks, the user chose all four gaps: "Let's do all of these actually. And for the rhythm one, make it sort of
like 'white tiles' where there are white and black tiles like a piano". Romi is the hero. Then: "Romi is a fairy".

**What that means here.** One embedded cart, id `romis_castle`, with four wings and Romi, an original fairy, as the
player character in each:

1. a side-view castle platformer, which is the hub: explore the castle room by room, and new wing abilities (flutter,
   glide, dash, hover) open the other wings;
2. a rhythm hall with piano-key lanes: dark keys must be struck on time and light keys never;
3. a castle defence wing: walls, archers and traps against waves of night creatures;
4. a scrolling shoot-'em-up over the castle towers, where Romi flies with no mount and shoots fairy magic.

Each wing awards a crest, and the finale needs all four.

**Rules for every step (binding).**
- Work only in `/home/connor/ember-lang-romi`, on branch `feat/romis-castle`. Commit small, as each piece finishes;
  stage by path; never stage `.claude/`; never `git stash`. Commit messages carry no attribution trailers of any kind.
  Do not push; do not touch other worktrees or branches.
- **No recursive deletes, ever**, in commands or in code (a hook blocks them). Scratch work goes in fresh
  `mktemp -d /tmp/claude-1000/s/266555428560/scratchpad/romi.XXXX` directories.
- **Never run `tools/check_console_web.sh` itself**: its line 12 sets a trap that deletes a tree recursively. Run a
  scratch copy instead:
  `G=$(mktemp -d /tmp/claude-1000/s/266555428560/scratchpad/gate.XXXX); sed '12s/.*/trap : EXIT/' tools/check_console_web.sh > $G/gate.sh; bash $G/gate.sh <root>`.
- Node: `export PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH`. emsdk: `source /home/connor/emsdk/emsdk_env.sh`.
- **No new natives, no cart-wide APIs, no core or host change.** The cart uses only what carts can call today.
- **Romi's pronouns are unknown.** Game text, docs, comments, test names and commit text use "Romi" or they/them, never
  a gendered pronoun. A lint (8.3) enforces it on the cart source.

**Evidence (read-only scratch; it may vanish on a reboot, so every number that matters is copied into this plan).**
- Engine research: `/tmp/claude-1000/s/266555428560/scratchpad/romi.vgSF/` (`beat.ember` + `beat.cjs`, `input.ember`,
  `layout.ember` + `layout.cjs`, `plat*.ember`, `rhythm.ember`, `defence*.ember`, `shmup*.ember`, `viewcost.*`,
  `sprdef.ember`, `apos.ember`, `run.cjs`, `ms.cjs`). Probes ran on the committed `web/console/ember_console.js` at
  `e4b61c3`.
- Design draft: `/tmp/claude-1000/s/266555428560/scratchpad/romi.twC5/` (`DESIGN.md`; `songs.cjs` and `songs.txt`, the
  song authoring and validation; `reach.cjs`, the platformer reach model; `maps2.py`, the defence map BFS check;
  `probe.cjs` and `probe2.cjs`; `romi2.png`, the Romi sprite render).

---

## Contents

0. Overview: what ships, originality, how the two design inputs were reconciled, decisions
1. Romi the fairy
2. The Castle (hub platformer)
3. Glasskey Hall (rhythm wing)
4. The Lantern Watch (defence wing)
5. Spire Flight (shoot-'em-up wing)
6. Progression, finale, replay, locked wings
7. Audio
8. Tests: the harness, the per-wing bot tests, negative controls, the sweeps, the time budgets
9. Architecture: part files, size budgets, the shared core, mode dispatch, input, saves, sprites, coding rules
10. Engine facts and budgets (measured)
11. The new-cart checklist
12. Build steps (six, sequential) and the closing ritual of every step
13. Risks and mitigations
14. Decisions for the user (each has a default; work proceeds on the default unless told otherwise)
15. Assumptions still to verify, and in which step
16. Results (filled in at each step)

---

## 0. Overview

### 0.1 What ships

**ROMI'S CASTLE** (`console/carts/romis_castle.ember`, generated from the parts in `console/carts/romis_castle/`; cart
id, page key, save key and leaderboard cart `romis_castle`). Romi, the castle's lantern-keeper fairy, wakes on the
night a grey hush called the Gloam has put the castle to sleep. Romi explores the castle room by room, regains the
wing abilities one by one, and opens three wings, each a game of its own:

| wing | genre | crest | opened by |
|---|---|---|---|
| The Castle | side-view platformer, the hub: 28 flip-screen rooms, 4 abilities, 7 enemy kinds, 2 bosses | Castle Crest (Bellmaw) | (start) |
| Glasskey Hall | rhythm, piano-key lanes: strike the ink keys, spare the glass; 4 songs | Key Crest (clear song 3) | Flutter |
| The Lantern Watch | castle defence on the ramparts: 10 nights on 3 maps | Watch Crest (clear night 10) | Glide |
| Spire Flight | horizontal shoot-'em-up over the towers: 3 stages, 3 bosses | Flight Crest (stage 3 boss) | Dash |
| The Gloam (finale) | three phases, one per wing crest, in the hub engine | the ending | all four crests |

Plus a 63-star completion layer (6.4), 12 starmotes and 4 secret hearts in the hub, wing select from the title, and
four leaderboards (`main`, `keys`, `watch`, `flight`; 14.7).

One cart, one test harness with one test file per wing, one guide section, and the registration commit of 11. No new
natives, no core change, no host change.

### 0.2 Originality (binding; checked at every step's done-when and again at the last step)

Romi's Castle uses genre mechanics only. It recreates no specific existing game: not its name, characters, art,
music, levels or look.

- **Romi** is an original fairy: amber hair with a star clip, a poppy-petal tunic, two-lobed glass wings (1). No hood,
  hat, cape, pointed cap, wand-staff or green tunic; Romi resembles no famous fairy, storybook or game character.
- **The rhythm wing** takes the mechanic alone (dark keys to strike, light keys to avoid, lanes scrolling to a hit
  line). It has its own name (Glasskey Hall), its own look (ink keys with amber rims and a glowing wick, glass keys with
  a mist half, an organ-loft hall), its own rules detail (harmony, glass panes, holds; 3.4) and four original songs
  written for the tune system (3.5). It never draws a plain white-and-black tile grid, never ends a song on the first
  wrong tap, and has no endless "speed up" mode.
- **The platformer** borrows nothing from any famous castle or platform series: no whips, vampires, crosses, holy
  water, candles that drop hearts, pipes, mushrooms, power-up flowers, coins in blocks, stomping heads, a princess in
  another castle, or a map that copies a known castle. Romi casts sparkles and dashes; enemies are original (2.5).
- **The defence wing** uses its own creatures, builds and names (4.3, 4.4); **the shooter** uses its own enemies,
  bosses and patterns (5.2), and Romi flies on fairy wings, never a ship or a mount.
- **Forbidden words lint** (8.3): the cart source must not contain, as whole words in any case, the names of the
  series above or of their characters, nor the names of the well-known piano-tile games. The list lives in the test.

### 0.3 How the two design inputs were reconciled

The research pass verified engine facts by probing; the design draft proposed the game. Where they disagreed, the
verified fact won and the design moved. Every row below is binding.

| topic | draft said | verified fact | decision |
|---|---|---|---|
| Rhythm lanes | LEFT, RIGHT, B, A; never chart LEFT+RIGHT | a physical D-pad rocker, an SDL hat and the touch d-pad cannot send LEFT+RIGHT or UP+DOWN; orthogonal pairs (a diagonal) are always possible | **LEFT, DOWN, B, A** (3.2). Every two-lane chord is playable, including LEFT+DOWN as a diagonal. Accidental diagonals are made harmless by lint R8 (3.6) |
| Judgement windows | BRIGHT ±3, GOOD ±7, miss at +8 | host jitter is up to one rAF; research recommends ±3 / ±6 at 16.7 ms tick resolution | **BRIGHT ±3, GOOD ±6, MISS at kt + 7**; lag 4 plus jitter 1 still lands in GOOD |
| Song end and fanfare | `music_cue` stinger at the last step | `music_cue` stops main stepping while it plays: `mu.last` freezes and the beat shifts (`console_music.inc:1440-1450`) | **no `music_cue` anywhere in the Glasskey code** (lint). At the last step the cart calls `music_stop()`; the results screen plays a short `keys_fanfare` tune with `music()` |
| Retry | not covered | `music()` with the same tune name keeps its place (`console_music.inc:1232`) | a retry calls `music_stop()` before `music()` |
| Ducking during a song | `music_duck` on a crack | `n_music_duck` only sets the mute counter `m.q`; `device_music_tick` still steps (`console_music.inc:1274-1278, 1451-1456`); `music_lane` only sets lane volumes | allowed during a song |
| Pause | `music_pause(1)` and freeze the clock | `music_pause` returns before the phase counter moves, so the phase is kept | as drafted; a test proves resume-in-phase (8.5) |
| Music state leaking into a song | not covered | the hub raises `music_tempo`, the Watch transposes, and WING SELECT can jump from any pause menu straight to a song; `music_stop()` and `music()` of a new tune both run `mu_reset_dyn`, clearing tempo, transpose and lane volumes | every song start is `music_stop()` then `music()` (3.3); `mode_enter` also calls `music_stop()` before a wing's first tune (9.4); a test covers the jump (8.5) |
| Hot reload mid-song | assumption A2 | `@on_reload` re-calling `music()` keeps the place, but host hot-swap of the tune text is unprobed | on `@on_reload` during a song, the song **restarts** (stop, reset the clock and judgement) |
| Inactive wings' cost | assumption A1 | each function is charged its whole body at entry; untaken branches inline cost 16,825 units a tick, dispatch to functions 37 | **resolved**: every wing and every wing state is its own function; the top-level tick only dispatches (9.4) |
| Slice views | use only after a wasm2js bench (A7) | a global fixed array indexed directly in a loop costs 352 units per entity, an `i64[]` view 32; a struct pool 1,662 against 62 through a view | **views are mandatory**, taken once per function and passed down; one wasm2js spot check in step 1 (15) |
| Per-tick asserts | max < 600k, p99 < 300k | 1M units is 15-30 ms of desktop wasm; the web loop drops the backlog past 8 ms of tick work | **p99 ≤ 150k and max ≤ 300k** on every wing, setup ticks included (10.3) |
| Cost estimates | hub 60-110k, Flight 90-200k | prototypes measured: platformer 26.5k, rhythm 7k, defence 65k mean / 123k BFS tick, shooter 27-37k | the measured table is the plan's budget (10.2) |
| Save layout | checksum at 23, harness ops 54..57, scoreboard tag 58..63 | research proposed ops at 56..59 and checksum at 63, but `scoreboard.ember` (copied from UPDRAFT) owns 58..63 (`LB_SAV_TAG0 = 58`) | the draft's ranges, with the cart block widened to 0..31 and the checksum at 31 (9.6) |
| Source size | 450-500 KB, ceiling 600 KB | the Docs Insert fuzz costs about size^1.7 to size^2.3: 296 KB took 1,211 CPU-s in one worker; CI's fuzz step is 1,023 s wall with a 45-minute job timeout, and workers all start at once, so CI wall follows total CPU | **target 400 KB, hard ceiling 450 KB**, per-step checkpoints and a stop rule (9.2, 13.2) |
| Fuzz approach | a stride, or fuzz part files | the test already splits a cart into byte ranges across workers (`HOMEFIRE_WORKERS`) | extend that split to `romis_castle` (8 workers); no stride, no part-file mode (11, item 9) |
| Fuzz pin style | not covered | only ONE extra call refusal kind per cart is accepted (`docs_insert_fuzz_test.cjs:141`) | the cart uses **no** `switch`, `match`, multi-line `struct`/`enum` bodies, lambdas, or one-line functions with a nested block (9.7) |
| Title outside the cart | add a host override? | embedded titles come from the id (`format_title`: "Romis Castle"; IDE picker: "ROMIS CASTLE"); an override is host code | **no override**: in-cart title "ROMI'S CASTLE"; host surfaces show "Romis Castle"; market title decision in 14.1 |
| Wing setup | at wing entry | `@entry` and `@on_reload` get 10M units; a tick gets 1M; MOSSKEEP's `@entry` already uses 8.77M | `@entry` ≤ 2M (boot, shared bank, title only); each wing's setup runs at its entry fade, ≤ 300k in any one tick (9.4) |
| Test harness slots | ops at 54..57 | UPDRAFT's harness uses 50..53, STEAMWORKS 60..62; the cart must never write the harness slots | ops at **54..57**; the cart never reads or writes them (lint) |

### 0.4 Decisions (one line of why each)

1. **One cart, four wings, Romi in each** (the user's choice). Wings are separate code paths sharing one core.
2. **The hub is flip-screen, not scrolling.** A room draws at fixed cost, and the bot reasons per room.
3. **Abilities come in a fixed order** (Flutter, Glide, Dash, Hover) and no ability depends on a wing crest, so a
   locked or unfinished wing never blocks the hub.
4. **Rhythm lanes LEFT, DOWN, B, A** with a saved SWAP for B and A (0.3).
5. **Hand-placed charts, linted against the tunes** (3.6): designed difficulty, no silent drift.
6. **The defence wing uses a fresh board and budget each night** (4.5): nights are self-contained, testable and need
   no board in the save.
7. **The shooter's B is a Starbloom bomb** that does nothing to bosses; the hitbox is always shown (5.1).
8. **Every wing has a structural loss for mash and spam plays**, proven by a negative control with a margin (8).
9. **Every timer is room- or stage-local**; nothing reads `frame()` or `rnd()` for an outcome, so entry parity and the
   page seed decide nothing (8.1).
10. **Six build steps**, each shippable with unfinished wings shown sealed (12).

## 1. Romi the fairy

**Who Romi is.** Romi is the castle's lantern-keeper: a pocket-sized fairy who lights the night-lanterns and hums while
working. Romi is curious, a little clumsy on foot, brave in small steps, and friendly with every lantern. Romi never fights
with a weapon; everything Romi does is fairy magic. Game text, docs and comments use "Romi" or they/them, never a gendered
pronoun.

**Look.** Romi uses a 12x12 frame (facing right; flip-x faces left). The look is drawn from the fixed palette:
- **Wings:** two-lobed glass wings, a big upper lobe and a smaller lower lobe, behind the shoulders. TIDE (f) outline,
  FROST (7) fill and MIST (6) veins.
  - TIDE is reserved for Romi's wings in every wing of the cart, so it always means "Romi". No enemy, tile, key or
    bullet uses TIDE; water and ink use SLATE, STEEL and VOID.
- **Hair:** AMBER (c), a tousled crop with one GLOW (d) star clip.
- **Face:** SPARK (e), with a 1-px VOID (0) eye.
- **Tunic:** a poppy-petal tunic, FLAME (a) with EMBER (9) folds.
- **Legs and boots:** SLATE (3) legs and VOID (0) boots.
- **Wing dust:** while hovering or gliding, a trail of 1-px GLOW and SPARK dust falls from the wings.

The warm body against cool wings reads as a fairy at 1x. The draft frames were rendered at 1x and 10x on NIGHT
(`romi2.png` in the draft scratch), and the two-lobed wing is what makes the silhouette. A one-lobe wing read as a blade or a fan.

There is no hood, hat, cape or wand-staff, so Romi resembles no famous fairy or storybook character.

Hitbox: 6x10 px, frame columns 5..10 and rows 2..11; the feet are on row 11. The wings never hurt and are never hurt.

Draft frames (`.` is transparent). These are the design reference; the art pass polishes them.
```
idle A (wings up)   idle B (wings down)  wings level (glide/mid-flap)
.ff....000..        .......000..         .......000..
f77f..0ccd0.        ......0ccd0.         ......0ccd0.
f767f0cccee0        .....0cccee0         .....0cccee0
.f7760cce0e0        .fff.0cce0e0         fff..0cce0e0
..f760ceeee0        f7776fceeee0         f7776fceeee0
...ff.0ee0..        .ff77f0ee0..         .f6777fee0..
...ff.0aa0..        ...ff60aa0..         ..fff60aa0..
..f76f0aae0.        ..f76f0aae0.         .f777f0aae0.
.f776f0a99a0        .f776f0a99a0         f7766f0a99a0
.fff..0aaa0.        f776f.0aaa0.         .ffff.0aaa0.
......3..3..        .ff...3..3..         .......3.3..
.....00..00.        .....00..00.         ............
```

**Shared Romi bank: sprite ids 0..15, loaded once at boot and in `@on_reload`.**

| id | frame | size | used by |
|---|---|---|---|
| 0 | idle A, wings up | 12x12 | all |
| 1 | idle B, wings down | 12x12 | all |
| 2 | wings level | 12x12 | glide, mid-flap, shooter cruise |
| 3, 4 | run 1 and 2 (legs apart / together; the wings bob 1 px) | 12x12 | hub |
| 5 | rise (arms up, wings up) | 12x12 | hub |
| 6 | fall (wings flared, legs dangling) | 12x12 | hub |
| 7 | glide (body tilted 1 px forward, wings spread) | 12x12 | hub, shooter |
| 8 | flutter burst (wings slammed down, 2 dust px) | 12x12 | hub |
| 9 | hover (idle A plus a dust trail) | 12x12 | hub, defence cursor |
| 10 | dash streak (body level, wings swept back, a FROST trail) | 16x8 | hub, finale |
| 11 | hurt (FOG wings, eyes shut) | 12x12 | all |
| 12 | cast (arm out, a GLOW star at the hand) | 12x12 | hub, rhythm hit pose |
| 13 | rest (sitting, wings folded) | 12x12 | intro, ending, save lantern |
| 14 | dew heart, the HUD HP icon | 7x7 | all |
| 15 | crest socket, recoloured per crest with `pal()` | 9x9 | all |

**Wing animation.** The flap cycle is A, level, B, level.

| state | wing frames |
|---|---|
| idle | one cycle every 48 ticks; Romi floats a little on foot, bobbing 1 px every 24 ticks |
| running | 8 ticks per frame |
| flutter | frame 8 for 6 ticks, then the cycle at 4 ticks per frame |
| hover | 4 ticks per frame, with dust |
| glide | frame 7, held |
| rhythm hall | the flap locks to the beat: wings down on every beat, on the cart tick clock |

**Intro story (one screen, typed out, START skips):**

    ROMI KEEPS THE LANTERNS OF A SMALL
    CASTLE ON THE HILL. ONE NIGHT THE
    GLOAM DRIFTED IN: A GREY HUSH THAT
    EATS SONG AND LIGHT. THE HALLS FELL
    QUIET AND THE FOUR CRESTS WENT DARK.
    ROMI'S WINGS ARE DUSTED GREY, GOOD
    FOR A HOP AND LITTLE MORE.
    WAKE THE CASTLE, ROOM BY ROOM,
    AND LIGHT THE FOUR CRESTS AGAIN.

Every line is at most 40 columns, and the screen uses no pronoun for Romi. The screen shows Romi asleep on frame 13 by a
guttering lantern. Romi wakes on the last line.

## 2. The Castle (hub platformer)

### 2.1 Screen and rooms
- **Rooms flip whole screens.** A room is 20x16 tiles of 8x8 px (160x128). The HUD is the top 16 px. There is no
  scrolling camera, so a room draws at fixed cost and the bot reasons per room.
  - Leaving by an edge enters the neighbour at the mirrored edge, with the same y (or the same x for vertical exits).
  - The entry point is recorded as the room's **safe point**, for the pit and spike bounce-back.
- **Tile storage.** Rooms are hex rows loaded with MOSSKEEP's `tm_load_row` pattern into a `u8[320]`; a copy of
  MOSSKEEP's `tilemap.ember` engine is cut to the subset in use, **without its two one-line structs** (results go
  through globals; 9.7). That is 32 tile kinds, enough for the list below. Every function that reads the room takes
  one `u8[]` view of it at the top and passes it down (9.7): the research prototype of a 64x18 scrolling room with 12
  walkers fell from 32,094 to 26,573 units a tick from that alone.
- **Per-room entities** live in const tables (kind, tx, ty, param), with up to 6 per room.
- **Persistent per-room state** is packed into save bits: chalk walls broken, motes taken, sockets lit, shortcuts open.

**Tile kinds (8x8, bank ids 16..39):**
- **Solid and deco:** stone, stone lip, dark brick, banner, window (deco), bookshelf (deco).
- **Passable:** one-way plank (DOWN+A drops through), cobweb (halves speed and jump; a sparkle burns it away).
- **Hazards:**
  - thorn spikes (1 damage plus bounce-back);
  - ink pool (1 damage plus bounce-back; never TIDE);
  - **Hush veil** (1 damage plus bounce-back to the safe point, but harmless while dashing). A veil is always exactly
    2 tiles wide and spans its corridor from floor to ceiling.
- **Breakables:** chalk brick (2 sparkle hits break it).
- **Sockets and gates:**
  - hover socket (a lantern bracket in mid-air: 45 ticks **in the hover state** inside its 16x16 zone light it, which
    opens its linked light-gate);
  - light-gate (solid until its socket is lit).
- **Movers:** wind vent column (+0.5 px/tick upward while gliding; only in post-glide rooms).
- **Fixtures:** save lantern, wing door (a 16x24 arch made of 6 tiles), crest gate.

### 2.2 The map (7 columns x 5 rows, 28 rooms)
```
        c0            c1            c2             c3             c4            c5            c6
r0      .             R1 Gutter     R2 Spire       R3 Belfry      R4 Sky Door   .             .
                      Walk [HOVER]  Stair (SAVE)   (BOSS Bellmaw) (SPIRE FLIGHT door)
r1      L4 Reading    L3 Map Room   B1 Bell Loft   B2 Bell Crown  F1 Crown Gate F2 Throne     .
        Nook [GLIDE]  (SAVE, map)                  [FLUTTER]      (SAVE, 4 sockets) (FINALE)
r2      L2 Stacks     L1 Library    H2 Gallery     H1 Great Hall  H3 Banner     D2 Broken     D1 Rampart Gate
                      Door          (GLASSKEY door)               Hall          Bridge        (LANTERN WATCH door)
r3      U4 Cold Vault U3 Cistern    U2 Wine Cellar H0 Foyer (SAVE) G2 Courtyard G3 Old Well   .
r4      U5 Cobweb     U6 Root       U1 Cellar      G1 Garden Gate G0 Moat Garden .            .
        Hall (BOSS)   Tunnel        Stair (SAVE)                  (START)
```

The rooms come in eight zones:
- **Garden:** G0..G3.
- **Halls:** H0..H3.
- **Bells:** B1, B2.
- **Library:** L1..L4.
- **Undercroft:** U1..U6.
- **Roof:** R1..R4.
- **Ramparts:** D1, D2.
- **Crown:** F1, F2.

Each zone has its own palette, set with `pal()` remaps of the shared tiles, and its own backlight. A tune holds only
main plus 4 sections, so the zones share 5 music sections:

| section | zones |
|---|---|
| `main` | Garden, Halls, Ramparts |
| `library` | Library |
| `cellar` | Undercroft |
| `heights` | Bells, Roof |
| `crown` | Crown |

**Route and gates.** Gates use the ability icons:
- **F** is Flutter (double jump);
- **G** is Glide;
- **D** is Dash;
- **H** is Hover.

1. **Start.** G0 Moat Garden, then G1 Garden Gate, then H0 Foyer, which has save lantern 1 and a tutorial for jumping and
   sparkle-casting. G2 Courtyard and G3 Old Well are optional and hold a mote. The well's heart sits on a 5-tile ledge
   (**F**).
2. **To the first wing ability.** H0 leads to H1 Great Hall and then H2 Gallery.
   - From H2, a staircase of 3-tile steps climbs to B1 Bell Loft and on to B2 Bell Crown, where the **FLUTTER** shrine is.
   - B2 has a one-way floor down into H1, which is the shortcut home.
3. **What Flutter opens:**
   - the Glasskey Hall door on H2's balcony, a 5-tile ledge;
   - L1 Library Door, a 5-tile shelf entrance off H2.
   - The library leads on: L1, then L3 Map Room (save lantern 2 and the map scroll), then L4 Reading Nook, where the
     **GLIDE** shrine stands at the top of book-stack climbs guarded by Thimble Guards.
   - L2 Stacks holds a heart behind chalk bricks.
4. **What Glide opens:**
   - D2 Broken Bridge, a 14-tile gap that lands 2 tiles lower (**G**), and past it D1 Rampart Gate with the Lantern Watch
     door;
   - U3 Cistern, a 14-tile ink pool (**G**), reached from H0 through U2 Wine Cellar and on from U1 Cellar Stair, which
     has save lantern 3 and the cellar hatch shortcut to G1.
   - From U3 the route runs to U4 Cold Vault and down to U5 Cobweb Hall: the **Cobwarden** boss, who grants **DASH**.
5. **What Dash opens:**
   - the U6 Root Tunnel veil, a shortcut from U5 back to U1;
   - the veil in B2's upper corridor, past which a stair climbs to R3 Belfry (the bell sleeps until Romi has Hover);
   - R4 Sky Door, with the Spire Flight door;
   - R2 Spire Stair (save lantern 4), then R1 Gutter Walk, where the **HOVER** shrine sits past a veil alcove that also
     holds a heart.
6. **What Hover opens:**
   - In R3, the bell rope wakes **Bellmaw**. The fight is built on three hover sockets. Winning gives the **Castle Crest**.
   - U1's socket-gated heart.
7. **The finale gate.** H3 Banner Hall leads to F1 Crown Gate (save lantern 5), which has 4 crest sockets. With all four
   crests the gate opens to F2 Throne: **The Gloam**.

**Room edges** (every other neighbour pair is closed by solid tiles). Gates are marked F, G, D, H, C4 (four crests) or
"one-way", and a gate written "inside X" lies inside room X:

| edges | gate |
|---|---|
| G0-G1, G0-G2 (up), G2-G3, G2-H0, G1-H0 (up), H0-H1 (up), H0-U2, H1-H2, H1-H3, H2-B1 (up; 3-tile steps), B1-B2, L2-L1, L1-L3 (up), L3-L4, H3-D2, H3-F1 (up), U2-U1 (down), U2-U3, U3-U4, U4-U5 (down), U5-U6, R2-R1, R2-R3, R3-R4 | open |
| H2-L1 | F (inside H2) |
| D2-D1 | G (inside D2) |
| U3 west half | G (inside U3) |
| U6-U1 | D (inside U6) |
| B2-R3 (up) | D (inside B2's upper corridor) |
| B2-H1 (down) | one-way plank |
| U1-G1 | one-way hatch, opened from U1 |
| F1-F2 | C4 |

**Closed on purpose:**
- **F1-R4:** F1's ceiling is solid, so the Flight door cannot be reached before Dash.
- **U3-U6:** closed.
- **L3-B1:** closed.
- **L3-R1:** closed.

Inside-room gates:
- the Glasskey door balcony in H2 (F);
- the shrine climb in L4 (F);
- Bellmaw's sockets in R3 (H);
- the heart ledges: G3 (F), L2 (chalk), U1 (H) and R1 (D).

Wings can be played in any order once their doors are open. Abilities come in a fixed order (Flutter, Glide, Dash,
Hover), and no ability depends on a wing's crest. A wing that is stuck or locked therefore never blocks the hub (see
section 6.3).

### 2.3 Physics targets
Units are FP 256 sub-px per px, at 60 ticks/s, with y down. All are `const`, so a hot swap applies them.

| quantity | value | result |
|---|---|---|
| run top speed | `VX_MAX 320` (1.25 px/t = 75 px/s) | |
| ground acceleration / friction | `ACC_G 40`, `FRIC_G 48` | 8 ticks to top speed, 7 to stop |
| air acceleration / friction | `ACC_A 28`, `FRIC_A 12` | |
| jump launch | `JUMP_V 672` | |
| gravity while rising with A held | `G_RISE 28` | |
| gravity while rising after A is released | `G_CUT 64` | variable jump height |
| gravity while falling | `G_FALL 40`; terminal fall `VY_MAX 768` (3 px/t, under one tile, so a step never tunnels) | |
| full jump | | apex **30.2 px** (3.8 tiles); same-level reach **55 px** in 44 ticks |
| tap hop (A released at once) | | apex **12.5 px**; reach 29 px |
| coyote time | **6 ticks** after walking off a ledge | |
| jump buffer | **6 ticks** (an A press up to 6 ticks before landing jumps on landing) | |
| corner nudge | **2 px**: a head bump within 2 px of a ceiling corner slides Romi around it | |
| Flutter (A in the air, once per airtime) | sets `vy = -512` | jump plus flutter apex **47.5 px**; same-level reach **85 px** |
| Glide (hold A while falling) | fall speed capped at `GLIDE_VY 128` (0.5 px/t) | jump plus glide reach: **107 px** same level, **147 px** landing 2 tiles lower |
| Dash (B in the air, once per airtime) | `DASH_V 768` (3 px/t) for `DASH_T 12` ticks, no gravity, harmless in Hush veils | +36 px; jump plus dash at the apex reaches **91 px** |
| Hover (hold UP in the air) | `vy = 0`, horizontal top speed 0.75 px/t | 90 ticks per airtime, shown as 3 wing-dust pips (30 ticks each) that refill on landing |
| damage | 1 per hit; 60 i-frames; knock-back 1.5 px/t horizontally away for 8 ticks, with `vy = max(vy, 0)` | **knock-back never adds height** |
| starting health | 3 dew hearts, rising to 7 with the 4 secret hearts | |

The numbers come from the draft's reach model (`reach.cjs`), a scratch replica of these constants. The gate rules use
them with a margin of at least 6 px either way:
- **Jump-only ledges** rise at most 3 tiles (24 px): a margin of 6.2.
- **Flutter ledges** rise exactly 5 tiles (40 px). A jump misses by 9.8 px; a flutter clears with 7.5 px to spare. The
  level kit has **no 4-tile rises** on the main route.
- **Jump gaps** are at most 5 tiles flat (40 px against 55).
- **Glide gates** are 14-tile gaps that land 2 tiles lower (112 px). Flutter alone reaches 91 px and fails by 21; glide
  reaches 147 px with 35 to spare.
- **Dash gates** are Hush veils exactly 2 tiles (16 px) wide, spanning floor to ceiling. Crossing one unhurt means
  carrying the 6-px hitbox 22 px while harmless:
  - the dash covers 36 px, and 4 ticks of afterglow grace add about 5 px, so there is **19 px of slack**;
  - walking or jumping always touches a veil;
  - contact bounces Romi back to the safe point, so a veil cannot be tanked with health.
  The dash is horizontal only, so every veil sits in a horizontal corridor.
- **Hover gates** are sockets, and a socket charges **only while Romi is in the hover state** (airborne, UP held, pips
  left). Mere presence is not enough. Without that rule, the last 16 px of a jump's rise takes about 17 ticks in the
  zone, and a glide fall through it about 33. Every socket also sits at least 3 tiles above any floor.
- **Height sources:** the reach envelope counts every source of height: jump, flutter, and the wind vents (in post-Glide
  rooms only). Enemies give no bounce (contact only hurts), and knock-back adds none.

### 2.4 Controls
- **D-pad:** LEFT/RIGHT move.
- **A:** jump. In the air, A flutters; held while falling, A glides.
- **B:** sparkle on the ground, dash in the air.
  - On the ground, B casts a **sparkle** bolt: 2 px/t, 48 px range, an 18-tick cooldown, 1 damage. It burns cobweb and
    chips chalk brick.
  - UP+B on the ground casts the sparkle straight up.
  - Before Dash is learned, B in the air also casts a sparkle. After Dash is learned, B in the air dashes and does
    1 damage to anything the streak touches. The ability scroll says this in one line: "ON THE GROUND B CASTS. IN THE AIR
    B DASHES."
- **UP in the air:** hover (once learned).
- **UP at a door or save lantern:** enter it or save.
- **DOWN+A on a plank:** drop through.
- **START:** pause (Resume / Map / Wing Select / Quit to Title).
- **SELECT:** the map.

### 2.5 Enemies (original, 7 kinds; no `rnd` in any behaviour)
| enemy | look | behaviour | HP | how to beat it |
|---|---|---|---|---|
| Dustling | a grey dust puff with two dot eyes, 8x8 | walks 0.5 px/t and turns at walls and ledge ends | 1 | sparkle or dash; touching it hurts |
| Candlesnail | a snail with a lit candle on its shell, 12x10 | crawls 0.25 px/t; the flame on top hurts | 2 | sparkle from the side; dashing from above hurts Romi |
| Paper Kite | a folded-paper bird, 10x8 | flies a fixed sine across the room (amplitude 12 px, period 120 t) and wraps at the edges | 1 | UP+B sparkle or dash |
| Thimble Guard | a tiny soldier in a thimble with a pin spear, 10x12 | patrols; when Romi is on its row within 32 px it raises its shield for 20 ticks (the tell), then thrusts 16 px | 2 | the front blocks sparkles; strike from behind or after the thrust (an 18-tick window) |
| Rattlekey | a living iron key, 10x10 | hops toward Romi every 60 ticks (an arc of 3 tiles up and 4 tiles across) | 2 | punish the landing |
| Mothling | a grey moth, 8x8 | drifts at 0.4 px/t toward Romi when within 64 px; contact also drains a hover pip | 1 | sparkle; roof and Belfry only |
| Inkspout | a wall-mounted ink tap, 8x8 | drips a drop every 90 ticks; it cannot be killed | n/a | timing |

Enemies respawn when a room is re-entered; bosses, hearts and motes do not.

**Room timers.** Every hub timer is room-local, reset on room entry: the Kite sine phase, Inkspout drips, Thimble
patrols, Rattlekey hops, Bellmaw's pendulum and the Cobwarden's loop. None reads `frame()`, so no outcome depends on
the global tick parity.

### 2.6 Bosses
Each boss has a telegraph of at least 24 ticks before any attack, and a single arena screen.

- **Cobwarden (U5 Cobweb Hall; grants DASH).** A cellar giant of dust and cobweb, 32x32 drawn at 2x from 16x16 frames.
  It has 9 HP in 3 phases. The loop:
  - (a) It raises an arm (a 30-tick tell) and slams. A floor shockwave runs 1.5 px/t both ways, and Romi jumps it.
  - (b) It spits 2 web balls that land as cobweb tiles for 300 ticks. Romi sparkles them or avoids them.
  - (c) After a slam its back-lantern is exposed for 60 ticks, and 3 sparkle hits end the phase.

  Each phase speeds the slam tell by 6 ticks and adds 1 web ball.
  - **Decision:** where to stand for the slam, and when to burn webs versus hit the lantern.
  - **Mash control:** holding RIGHT+A+B is hit by the first shockwave.
- **Bellmaw (R3 Belfry; grants the CASTLE CREST).** A cracked bell possessed by the Gloam, 24x24, swinging on a fixed
  pendulum (period 180 t).
  - **Its attacks:** sound rings (expanding circle outlines at 1 px/t, with a 10-px gap facing the bell's swing
    direction) and Mothlings from its mouth.
  - **Romi's job:** light the 3 hover sockets around the belfry. Each needs 45 ticks of hover inside its zone.
    A lit socket chimes, which stuns the bell and opens its clapper for 90 ticks. 2 sparkles per stun crack it, and
    3 stuns win.
  - **Pressure:** the sockets go dark after 300 ticks if the clapper is not hit.
  - **Decision:** which socket to light given the ring gap and the swing phase; hover pips are scarce.
  - **Mash control:** holding UP+A+B hovers out the pips and is hit by rings.

### 2.7 Secrets, saves, map
- **4 dew hearts** (+1 max HP each), in G3 (**F**), L2 (chalk), U1 (socket, **H**) and R1 (veil alcove, **D**).
- **12 starmotes**, 2 per zone pair. They feed completion and the 100% ending line (section 6). Motes and hearts save
  the moment they are taken.
- **5 save lanterns**, in H0, L3, U1, R2 and F1. UP at a lantern saves and refills HP.
  - The game also saves automatically on an ability, a crest, a boss kill and a heart.
  - On death Romi wakes at the last lantern with full HP. Nothing collected is lost, so death costs position only.
- **Map (SELECT).** The 7x5 grid at 12x8 px a room shows visited rooms, the current room blinking, lanterns, wing doors
  and crests.
  - The L3 map scroll reveals unvisited rooms.
  - The motes left in a zone show as a count.

### 2.8 Wing doors
Each wing door is an arch with its crest socket above it:
- dark until the door is reachable;
- dim when open but not cleared;
- lit in the crest's colour when cleared.

UP at the door fades out over 12 ticks, swaps the sprite bank in one tick (measured at about 4k units) and enters the
wing's own menu. Leaving a wing returns Romi to that door, standing.

## 3. Glasskey Hall (rhythm wing)

**Name and fiction.** The castle's organ loft has a keyboard as tall as a tower. The Gloam has mixed glass keys in among
the ink keys, and a glass key shatters if struck. Romi plays each song back to life. The motto, shown on the song list,
is "STRIKE THE INK. SPARE THE GLASS." Only the mechanic is borrowed: dark keys to hit and light keys to avoid, in lanes
that scroll to a hit line. The name, look, rules detail and music are original.

### 3.1 Look (160x144)
- **HUD (top 12 px):**
  - score on the left;
  - combo in the centre;
  - three glass panes on the right, each cracking in turn.
- **Harmony meter:** 12 pips in a vertical column at x 4..8, y 20..116.
- **Lanes:**
  - 4 lanes, each 22 px wide, with 2-px FOG separators, at x 33..127;
  - each lane floor is DUSK with a faint SLATE centre stripe;
  - a moonlit arch window fills x 130..156 as decoration.
- **Romi:** perched on a music stand at x 14..26. The wings flap down on every beat of the cart clock. Romi strikes the
  cast pose (frame 12) on a hit and the hurt pose (frame 11) on a crack.
- **Ink keys (hit these):** an 18-px-wide VOID body with a 1-px AMBER rim at the top and bottom and a 2-px GLOW wick-notch
  in the centre. Hold keys extend the body, with a GLOW centre line.
- **Glass keys (never hit):** a FROST body with a MIST lower half and a 1-px STEEL edge. They carry no TIDE and no warm
  pixel.
- **Warm means strike, cold means leave.** The rule is carried by hue as well as by brightness. Glass keys carry no warm
  pixel, and ink keys no cool one.
- **Hit line:** at y 120, a FROST line over a SLATE shadow. Under each lane, at y 126..138, sits a socket with its button
  glyph: `<`, `v`, `B`, `A` (the live mapping, 3.2). A socket flashes GLOW when its button is pressed.
- **Lighting:** the hall sits at backlight 70. Keys, glyphs and the HUD are drawn at `light(100)`, so they stay crisp.
- **Judgements** pop above the lane: BRIGHT (GLOW), GOOD (AMBER), MISS (FOG), CRACK (FROST). A crack also shakes the
  camera 2 px for 6 ticks.

### 3.2 Lanes and buttons (reconciled: orthogonal D-pad lanes, 0.3)
- **The default mapping:**

  | lane | button | glyph |
  |---|---|---|
  | 1 | LEFT | `<` |
  | 2 | DOWN | `v` |
  | 3 | B | `B` |
  | 4 | A | `A` |

  The left thumb plays the left half and the right thumb the right half. LEFT and DOWN are orthogonal, so any two-lane
  chord is physically possible on every input: a D-pad rocker, an SDL hat, the touch d-pad (one horizontal plus one
  vertical bit per pointer) and the keyboard. LEFT+DOWN is a diagonal.
- **The SWAP option** (SELECT on the song list) makes lanes 3 and 4 A and B. The shell places B left of A; the keyboard
  (Z/J is A, X/K is B) places A on the left, so SWAP mirrors it back. The glyphs at the hit line always show the live
  mapping. The option is saved (9.6).
- **RIGHT, UP and SELECT** do nothing during play, so they are neither hits nor strays; START pauses. A sloppy LEFT press
  that also registers UP is therefore harmless. A sloppy LEFT press that also registers DOWN (or the reverse) is an
  accidental diagonal: lint R8 (3.6) keeps glass far enough from D-pad ink keys that it can never crack.
- **Chord rule:** a chord is at most 2 keys, and chords begin in song 3. Any two lanes may chord, LEFT+DOWN included.

### 3.3 Beat clock and judgement (reconciled, 0.3)
- **The clock** is cart-side and counted in ticks:
  - `g_k_rt` counts ticks from the tick `music()` was called in `@on_tick`. That tick is rt 0, the tick step 0 sounds
    (probed by both passes: from `@on_tick` at tick T the step-0 audio records come out in tick T; from `@entry` they
    come out in tick 1, so songs are only ever started from `@on_tick`).
  - Step k sounds at rt = k * tps exactly. The research probe ran a tune with a tempo-changing section for 21,600 ticks
    against the model "step k sounds at T0 + k*tps" with 0 mismatches; the draft probe checked 186 steps. The sequencer
    is stepped by the tick itself (`runtime_tick` calls `device_music_tick()` after `@on_tick`), outside the cart's
    budget, so the music and the tick counter cannot drift; a dropped host tick slows both together.
  - `music_pos()` is never used for judging. It reports a step one tick after its audio, restarts at 0 in every section
    and wraps at bars*16, so it serves only as a debug drift readout.
  - `frame()` is never used either.
- **Music rules inside a song (lint-enforced, 8.5):** no `vary` in any rhythm tune; no `music_tempo`,
  `music_transpose`, `music_section`, `music_queue` or `music_cue` anywhere in the Glasskey code. `music_duck` and
  `music_lane` are allowed: they change volume only and the sequencer keeps stepping.
- **Start, retry, end, pause, reload:**
  - start: `music_stop()`, then `music(song)` in `@on_tick`, and set `g_k_rt = 0` in the same tick. Both calls run
    `mu_reset_dyn` (`console_music.inc:565-575, 1236-1238, 1260-1262`), which clears the tempo override, transpose,
    mode override, vary overrides and lane volumes, so nothing the hub or another wing set (the hub raises
    `music_tempo` while hovering low; the Watch transposes) can leak into a judged song. Only `music_volume` survives,
    and it does not move the clock;
  - retry: the same (without the stop, `music()` with the same name would keep its place);
  - end: at rt = total_steps * tps the cart calls `music_stop()` and opens the results; the results screen plays the
    short `keys_fanfare` tune with `music()`;
  - pause (START): `music_pause(1)` and the clock freezes; resume calls `music_pause(0)` (the phase is kept: the
    sequencer returns before its phase counter moves while paused);
  - `@on_reload` during a song restarts the song from rt 0 with fresh judgement (hot reload is a dev action).
- **OFFSET calibration** runs from -12 to +12 ticks (default 0) and moves every judge time to `k*tps + OFFSET`. It exists
  for audio output latency (web: each tick's notes start at `ctx.currentTime + 12 ms` at the moment the tick ran, with
  jitter up to one rAF; native audio latency is unmeasured, 15). The options row shows it with a metronome tick to tap
  along to.
- **Windows,** about the key's judge tick kt:

  | press (a `btnp` rising edge in a lane) | result |
  |---|---|
  | an ink key in that lane with \|d\| <= 3 ticks (50 ms) | BRIGHT |
  | an ink key in that lane with \|d\| <= 6 ticks (100 ms) | GOOD |
  | else, a glass key in that lane with \|d\| <= 4 ticks | CRACK |
  | anything else | STRAY |

  - An ink key still unjudged at kt + 7 is a MISS.
  - A glass key that passes untouched is fine.
  - A hold key's head is judged like a tap. The button must then stay held until 4 ticks before the tail; an early
    release is a DROP, which breaks the combo and loses the tail bonus but costs no harmony. Release is tracked by the
    cart (`!btn` after `btn`); there is no release native.
  - Input reaches the wing through the shared input layer (9.5): a press carried over from the song card never counts,
    because the lanes arm only after each button has been seen up.
- **Spacing rule:** keys in the same lane are at least 16 ticks apart (ink to ink needs more than 2 x 6; ink to glass
  more than 6 + 4). A press can then match at most one key, and judging is never ambiguous.
- **The lag sweep** (8.5) runs 0..4 ticks with ±1 jitter, at most 5, which is inside the GOOD half-window of 6. A bot
  with up to 2 ticks of lag and jitter still earns BRIGHT on every key.

### 3.4 Harmony, glass, combo and score
- **Harmony** runs 0..12 and starts at 8:
  - +1 for every 4 consecutive hits (combo % 4 == 0);
  - -2 for a MISS;
  - -1 for a STRAY.
- **Glass:** 3 panes. Each CRACK breaks one.
- **Song over** comes when harmony reaches 0 (the hall falls silent) or on the 3rd crack (shatter). The screen then
  offers RETRY or BACK.
- **Clear:** reach the last step with harmony above 0 and at most 2 cracks.
- **Score per key:**

  | event | points |
  |---|---|
  | BRIGHT | 100 + 2 x min(combo, 50) |
  | GOOD | 50 + min(combo, 50) |
  | a completed hold tail | 50 |

- **Accuracy** = (100 x BRIGHT + 60 x GOOD + 100 x held tails) / (100 x (ink keys + hold tails)).
- **Stars:** 1 for a clear; 2 for accuracy >= 80%; 3 for accuracy >= 95% with 0 cracks.
- **Crest condition:** clear song 3, TURRET REEL. Songs unlock in order. Song 4, HUSH NOCTURNE, is the encore and unlocks
  with the crest.

### 3.5 Songs (original, written for the tune system; all four parse with `music()` = 1)
| # | song | tempo | key / mode | bars | length | scroll | dark keys/s cap | glass keys (min) |
|---|---|---|---|---|---|---|---|---|
| 1 | CANDLESTEP | tps 9 (100 bpm) | F major, triangle lead | 32 | 4,608 t (76.8 s) | 1.00 px/t (108 t lead) | 2.0 | 6 |
| 2 | INK AND GLASS | tps 8 (112.5 bpm) | D dorian, pulse lead | 36 | 4,608 t (76.8 s) | 1.25 px/t (86 t) | 3.5 | 12, plus the first holds |
| 3 | TURRET REEL | tps 7 (128.6 bpm) | A minor, square lead | 40 | 4,480 t (74.7 s) | 1.50 px/t (72 t) | 5.0 | 16, plus two-hand chords |
| 4 | HUSH NOCTURNE | tps 6 (150 bpm) | E phrygian, then E minor in `veil`; saw lead | 44 | 4,224 t (70.4 s) | 1.75 px/t (62 t) | 7.0 | 24 |

- **Song structure.** Each song is one tune with `section`s and an `order` that plays the song once. The cart stops it at
  the last step with `music_stop()` (3.3); the fanfare is a separate short tune. No `music_cue` is ever used here.
- **No `vary`** in any rhythm tune: variation would detach the music from the chart. A lint test greps for it.
- **Size:** the longest song is 44 bars x 16 = 704 steps, under the cart's `u8[768]` chart buffer of 48 bars.

The tune texts (validated):
```
-- candlestep
tune candlestep tps 9 key F mode major lead triangle 8
lead   0...2...4...2...|3...5...7...5...|4...6...4...2...|0.......--------|0...2...4...7...|5...4...3...5...|4...4...6...4...|2.......0.......
bass   r.......f.......|r.......f.......|r.......f.......|r.......f.......|r.......f.......|r.......f.......|r.......f.......|r.......f.......
arp    4...............|4...............|4...............|4...............|4...............|4...............|4...............|4...............
drums  1...4...2...4...|1...4...2...4...|1...4...2...4...|1...4...2...4...|1...4...2...4...|1...4...2...4...|1...4...2...4...|1...4...2...4...
chords 03400340
section intro
lead   ----------------|----------------|----------------|--------4...7...
bass   r...............|r...............|r...............|r...............
arp    4...............|4...............|4...............|4...............
drums  1...............|1...............|1...............|1...............
chords 0340
section bloom
lead   7...7...9...7...|5.......4.......|6...6...8...6...|4.......--------|7...9...b...9...|7...5...4...2...|4...6...5...4...|4.......--------
bass   r...f...r...f...|r...f...r...f...|r...f...r...f...|r...f...r...f...|r...f...r...f...|r...f...r...f...|r...f...r...f...|r...f...r...f...
arp    2...............|2...............|2...............|2...............|2...............|2...............|2...............|2...............
drums  1...4...2...4.4.|1...4...2...4.4.|1...4...2...4.4.|1...4...2...4.4.|1...4...2...4.4.|1...4...2...4.4.|1...4...2...4.4.|1...4...2...4.4.
chords 53405344
order intro:4 main:8 bloom:8 main:8 intro:4

-- inkglass
tune inkglass tps 8 key D mode dorian lead pulse 7
lead   0.2.4...3.2.0...|2.4.5...4.2.1...|0.2.4.5.7...5.4.|3.......--------|0.2.4...3.2.0...|2.4.5...7.5.4...|5.4.3.2.1.2.3...|0.......--------
bass   r...r...f...o...|r...r...f...o...|r...r...f...o...|r...r...f...o...|r...r...f...o...|r...r...f...o...|r...r...f...o...|r...r...f...o...
arp    3.......--------|3.......--------|3.......--------|3.......--------|3.......--------|3.......--------|3.......--------|3.......--------
drums  1.4.2.4.1.4.2.4.|1.4.2.4.1.4.2.4.|1.4.2.4.1.4.2.4.|1.4.2.4.1.4.2.4.|1.4.2.4.1.4.2.4.|1.4.2.4.1.4.2.4.|1.4.2.4.1.4.2.4.|1.4.2.4.1.4.2.4.
chords 03540354
section intro
lead   ----------------|----------------|----------------|--------0.2.4.5.
bass   r.......f.......|r.......f.......|r.......f.......|r.......f.......
drums  1.......2.......|1.......2.......|1.......2.......|1.......2.......
chords 0354
section glass
lead   7...7.9.a...9.7.|5...5.7.9...7.5.|4.5.7.5.4.2.4...|5.......--------|7...7.9.a...c.a.|9...7.5.4...2...|3.4.5.4.3.2.1...|2.......--------
bass   r.f.r.f.o.f.r...|r.f.r.f.o.f.r...|r.f.r.f.o.f.r...|r.f.r.f.o.f.r...|r.f.r.f.o.f.r...|r.f.r.f.o.f.r...|r.f.r.f.o.f.r...|r.f.r.f.o.f.r...
arp    2.......2.......|2.......2.......|2.......2.......|2.......2.......|2.......2.......|2.......2.......|2.......2.......|2.......2.......
drums  5.4.6.4.5.4.6.44|5.4.6.4.5.4.6.44|5.4.6.4.5.4.6.44|5.4.6.4.5.4.6.44|5.4.6.4.5.4.6.44|5.4.6.4.5.4.6.44|5.4.6.4.5.4.6.44|5.4.6.4.5.4.6.44
chords 35043504
order intro:4 main:8 glass:8 main:8 glass:8

-- turretreel
tune turretreel tps 7 key A mode minor lead square 7
lead   0.2.4.0.2.4.7.4.|5.4.2.5.4.2.0...|3.4.5.3.4.5.7.5.|4...2...4...----|0.2.4.0.2.4.7.9.|a.9.7.5.4.2.0...|2.3.4.2.3.4.5.4.|0.......--------
bass   r..r..f.r..r..f.|r..r..f.r..r..f.|r..r..f.r..r..f.|r..r..f.r..r..f.|r..r..f.r..r..f.|r..r..f.r..r..f.|r..r..f.r..r..f.|r..r..f.r..r..f.
arp    3...............|3...............|3...............|3...............|3...............|3...............|3...............|3...............
drums  1..1..2.1..1..2.|1..1..2.1..1..2.|1..1..2.1..1..2.|1..1..2.1..1..2.|1..1..2.1..1..2.|1..1..2.1..1..2.|1..1..2.1..1..2.|1..1..2.1..1..2.
chords 05340534
section reel
lead   7.7.5.7.9.7.5.4.|5.5.4.5.7.5.4.2.|4.4.2.4.5.4.2.0.|2...4...5...----|7.7.5.7.9.7.5.4.|9.9.7.9.a.9.7.5.|4.5.7.5.4.2.4.5.|7.......--------
bass   r.r.f.r.r.r.f.o.|r.r.f.r.r.r.f.o.|r.r.f.r.r.r.f.o.|r.r.f.r.r.r.f.o.|r.r.f.r.r.r.f.o.|r.r.f.r.r.r.f.o.|r.r.f.r.r.r.f.o.|r.r.f.r.r.r.f.o.
arp    2...............|2...............|2...............|2...............|2...............|2...............|2...............|2...............
drums  5.4.2.4.5.4.2.42|5.4.2.4.5.4.2.42|5.4.2.4.5.4.2.42|5.4.2.4.5.4.2.42|5.4.2.4.5.4.2.42|5.4.2.4.5.4.2.42|5.4.2.4.5.4.2.42|5.4.2.4.5.4.2.42
chords 05340530
section drop
lead   0...----0...----|3...----3...----|4...----4...----|7.5.4.2.0...----
bass   r...----r...----|r...----r...----|r...----r...----|r...----r...----
drums  1...2...1...2.22|1...2...1...2.22|1...2...1...2.22|1...2...1...2.22
chords 0534
order main:8 reel:8 drop:4 reel:8 main:8 drop:4

-- hushnocturne
tune hushnocturne tps 6 key E mode phrygian lead saw 6
lead   0.1.3.1.0...4.3.|1.3.4.3.1...0...|0.1.3.4.7.4.3.1.|0.......--------|7.6.4.3.4...3.1.|3.4.6.4.3...1...|0.1.0.1.3.4.3.1.|0.......--------
bass   r.r.r.r.f.f.r.r.|r.r.r.r.f.f.r.r.|r.r.r.r.f.f.r.r.|r.r.r.r.f.f.r.r.|r.r.r.r.f.f.r.r.|r.r.r.r.f.f.r.r.|r.r.r.r.f.f.r.r.|r.r.r.r.f.f.r.r.
arp    2...............|2...............|2...............|2...............|2...............|2...............|2...............|2...............
drums  1.4.2.4.1.414.2.|1.4.2.4.1.414.2.|1.4.2.4.1.414.2.|1.4.2.4.1.414.2.|1.4.2.4.1.414.2.|1.4.2.4.1.414.2.|1.4.2.4.1.414.2.|1.4.2.4.1.414.2.
chords 01300130
section veil key E mode minor
lead   7...5...4...2...|4...2...0...2...|3...4...5...7...|5.......--------|7.9.7.5.4.5.7.9.|a.9.7.5.4.2.0.2.|3.4.5.4.3.2.1.2.|0.......--------
bass   r...f...r...o...|r...f...r...o...|r...f...r...o...|r...f...r...o...|r...f...r...o...|r...f...r...o...|r...f...r...o...|r...f...r...o...
arp    3...............|3...............|3...............|3...............|3...............|3...............|3...............|3...............
drums  1...4...2...4...|1...4...2...4...|1...4...2...4...|1...4...2...4...|1...4...2...4...|1...4...2...4...|1...4...2...4...|1...4...2...4...
chords 05340534
section storm
lead   0101310101317431|1313431313438743|0.1.3.4.7.8.7.4.|3.1.0...--------|7676437676438743|4343104343101310|0.1.3.4.7.4.3.1.|0.......--------
bass   r.r.r.r.r.r.r.r.|r.r.r.r.r.r.r.r.|r.r.r.r.r.r.r.r.|r.r.r.r.r.r.r.r.|r.r.r.r.r.r.r.r.|r.r.r.r.r.r.r.r.|r.r.r.r.r.r.r.r.|r.r.r.r.r.r.r.r.
drums  5.4.6.4.5.4.6.46|5.4.6.4.5.4.6.46|5.4.6.4.5.4.6.46|5.4.6.4.5.4.6.46|5.4.6.4.5.4.6.46|5.4.6.4.5.4.6.46|5.4.6.4.5.4.6.46|5.4.6.4.5.4.6.46
chords 01300130
section coda
lead   7...............|4...............|1...............|0...............
bass   r...............|r...............|r...............|r...............
arp    4...............|4...............|4...............|4...............
chords 0130
order main:8 veil:8 storm:8 main:8 storm:8 coda:4
```

### 3.6 Charts: hand-placed, linted against the tune
- **Format.** Each song section has a chart block in the same 16-step bar grid as its tune rows, so the two line up
  column for column:
  ```
  chart candlestep main
  k1  x...............|x...............|...
  k2  ....x...........|....x...........|...
  k3  ........x.......|........o.......|...
  k4  ............x...|............x...|...
  ```
  - `x` is an ink tap;
  - `h` followed by `=` is an ink hold, the `=` steps continuing it;
  - `o` is a glass key;
  - `.` is empty.
- **Parsing.** Each block goes to `chart_sec(id, r"""...""")` at song start, and the parser indexes the literal as a
  `u8[]`, as `tm_load_row` does. The parser expands the song's section order into a `u8[768]` timeline with one byte per
  step: 2 bits per lane, where 0 is empty, 1 ink, 2 glass and 3 hold continuation.
  - Parsing is one-off work of about 3 KB of text per song, well under one tick's budget.
  - The order is a const array that must equal the tune's `order` line (a test parses both).
  - Each tick scans only the visible window of about 12 steps.
- **Why hand-placed and not generated.**
  - **A generated chart** (every lead onset becomes an ink key, its lane chosen by pitch contour, glass keys seeded)
    stays in sync for free and costs no bytes. It cannot be designed, though: hand patterns, rests, where the glass tempts
    a press, and the difficulty curve all come out by accident. A tune edit would also silently change the chart and
    every star a player has earned.
  - **A hand chart** costs about 3 KB per song and can drift from its tune.
  - **The choice:** hand charts plus a lint test that removes the drift risk. A dev-only drafting tool
    (`tools/romi_chart_draft.cjs`, never shipped in the cart) may seed a first draft from the lead onsets for an author
    to edit.
- **Lint rules (romis_castle_keys test):**
  - **R1:** every ink key and hold head falls on a lead onset or a kick or snare hit of its tune section.
  - **R2:** same-lane keys of any colour are at least 16 ticks apart.
  - **R3:** at most 2 keys at once; no chords before song 3.
  - **R4:** during a hold there are no keys in the held lane, and no keys in any other lane before song 3. From song 3
    a hold may overlap ink in one other lane (LEFT+DOWN is a diagonal, B+A two buttons).
  - **R5:** after the intro, every 4 bars hold at least one glass key, and each song meets its glass minimum in the
    table.
  - **R6:** the density caps in the table hold over any 2-second window.
  - **R7:** the chart's section order equals the tune's `order`, and the total steps equal the tune's.
  - **R8 (accidental diagonals):** no glass key in lane 1 within ±12 ticks of an ink key in lane 2, and the reverse. A
    diagonal slip at a press up to 6 ticks off an ink key then lies more than 4 ticks from any glass key in the other
    D-pad lane, so it can only be a STRAY, never a CRACK.
  - **R9 (two hands):** from song 2, lanes 1-2 carry at least 40% of the ink keys and lanes 3-4 at least 40%, so the
    one-hand controls (8.5) lose on harmony.
  - **R10:** the first key of a song is at rt >= 2 bars (a lead-in), and the last key at least 1 bar before the end.

## 4. The Lantern Watch (castle defence wing)

**Fiction.** At night the Gloam's creatures climb the east ramparts to snuff the Great Lantern. Romi flies the walls,
setting the castle's little helpers and traps. The Watch lasts ten nights.

### 4.1 Board, phases and Romi's role
- **Board:** 10x8 cells of 16x16 px (160x128) under a 16-px HUD. The HUD shows the glimmers (money), the lantern's glow
  (10 pips), the night and wave, and the speed toggle.
- **Phases:**
  - **Dusk (planning):** the clock is stopped. Romi builds, sells and upgrades. START ends Dusk.
  - **Night:** the waves run in real time. Building and upgrading stay allowed but cost +25% ("a rush job"). Pausing is
    allowed.
  - **Dawn:** results, stars, and the glimmer bonus.
- **Romi is the cursor.** Romi hovers on frame 9 and moves cell by cell with the D-pad, with an 8-tick repeat.
  - **A** opens the build wheel on an empty cell, or the upgrade/sell card on a building. LEFT and RIGHT choose, A
    confirms, B cancels.
  - **B** outside a menu is Romi's own **fairy spark**: 1 damage to the nearest enemy within 24 px of Romi, with a
    30-tick cooldown. It is a small help, and its worth is capped (section 4.6).
  - **SELECT** toggles 1x/2x speed during Night.
  - **START** pauses.
  - **Input precedence:** in every menu, B (cancel) wins over A when both are pressed on the same tick.
- **Placement rule.** A build that would cut any entrance off from the lantern is refused with a buzz and the message
  "THAT WOULD SEAL THE PATH". The check is a BFS over 80 cells, run only on a build attempt.

### 4.2 Maps (verified with a scratch BFS; `#` rampart, `.` walkable floor, `+` tower pad, `E` entrance, `L` the Great Lantern, `~` moat)
```
A EAST RAMPART (nights 1-3)   B TWIN STAIRS (nights 4-6)   C MOAT COURT (nights 7-10)
##########                    #####E####                   ~~~~~~~~~~
#####....E                    ####+.+###                   #........E
####+.+###                    ##++#.#+##                   #........#
#####....#                    L........E                   L........#
##+#+##+.+                    ###+#.#+##                   #........#
#........#                    ####+.+###                   #........#
L.#+##+###                    #####E####                   #........E
##########                    ##########                   ~~~~~~~~~~
```
- **A, East Rampart:** one entrance and a serpentine 20-cell path. Its 8 pads cover between 6 and 11 path cells each
  within archer range, so the choice of pad matters.
- **B, Twin Stairs:** three entrances (top, right, bottom) that merge at the central cross. The paths are short (8-9
  cells), and fliers come straight in over the walls.
  - **Decision:** stack the merge, or thin each stair.
- **C, Moat Court:** two entrances and an open 8x6 court with no pads. Towers and hedges are built on the floor and
  **are** the maze. Fliers cross the moat.

Ground enemies follow a BFS distance field to L. The field is rebuilt only when a building is placed, sold or destroyed.
Ties break by a fixed direction order (W, N, S, E), never by `rnd`.

### 4.3 Builds
| build | cost | where | effect | L2 / L3 (cost) |
|---|---|---|---|---|
| ARCHER LOFT | 30 | pad (A, B) or floor (C) | 1 damage every 24 t; range 3 cells; targets the enemy nearest the lantern; **hits fliers** | L2 (+25): 2 damage. L3 (+40): 2 damage every 12 t |
| CHIME BELL | 40 | pad or floor | rings every 60 t: every enemy within 2 cells is slowed 50% for 90 t (fliers too); 0 damage | L2 (+30): +1 damage per ring, ignoring armour. L3 (+40): radius 3 |
| GLOW LANTERN | 50 | pad or floor; aimed N/E/S/W when placed | a beam 4 cells long: 1 damage every 8 t to every ground enemy in it, piercing and ignoring armour; never hits fliers | L2 (+35): 5 cells. L3 (+50): 1 damage every 5 t |
| PIXIE NEST | 45 | pad or floor | **anti-air only**: 2 damage every 30 t to fliers within 4 cells | L2 (+30): 3 damage. L3 (+40): two pixies |
| HEDGE WALL | 8 | floor, **map C only** | blocks walking; 12 HP; Mop Rams bash it | none |
| BRAMBLE TRAP | 15 | walkable floor | 2 damage to each ground enemy that steps on it; 6 charges; **Rattlekeys hop over it** | none |
| SAP POOL | 12 | walkable floor | 60% slow while inside; permanent. Slows do not stack: the strongest applies | none |
| SPRING TRAP | 20 | walkable floor | flings the first ground enemy back 2 cells along its path; 4 charges, +1 charge every 300 t | none |

- **Armour:** a Thimble Guard has armour 1, which takes 1 off every hit (the minimum is 0). A level-1 Archer therefore
  does nothing to Thimbles. Chime L2, the Glow Lantern and the Bramble ignore armour.
- **Selling** refunds 50%. Night-time builds cost 125%.

### 4.4 Enemies (scripted; no `rnd`)
| enemy | HP | speed | trait | glimmers | leak |
|---|---|---|---|---|---|
| Dustling | 5 | 0.50 px/t | basic walker | 3 | 1 |
| Rattlekey | 4 | 1.00 px/t | hops over traps | 4 | 1 |
| Thimble Guard | 12 | 0.40 px/t | armour 1 | 8 | 2 |
| Paper Kite | 4 | 0.75 px/t | **flier**: a straight line from its spawn edge to L, ignoring the maze, traps and beams | 4 | 1 |
| Mop Ram | 24 | 0.35 px/t | routes as if hedges were floor and bashes any hedge in its way (4 damage every 30 t); routes round towers | 12 | 3 |
| Hollow Ram (night 10 boss) | 160 | 0.30 px/t | **armour 2**; breaks a hedge in one hit; spawns 2 Dustlings every 300 t | 50 | 10 (the night is lost) |

### 4.5 Nights
Each night is 3 to 5 waves, scripted as (tick, entrance, kind, count, spacing).

| night | map | budget | new idea | what single strategy it punishes |
|---|---|---|---|---|
| 1 | A | 90 | Dustlings; Archers | (tutorial) |
| 2 | A | 100 | Rattlekeys, fast and hopping traps | trap-only |
| 3 | A | 120 | Thimble Guards | Archer L1 spam; teaches Lanterns and Chime L2 |
| 4 | B | 140 | three entrances; first Paper Kites | Lantern/trap-only (no anti-air) |
| 5 | B | 150 | Thimbles from one stair, Rattlekeys from another | merge-only stacking (Rattlekeys at 1 px/t pass a merge-only line) |
| 6 | B | 170 | Kite flocks plus a mixed march | Archer-only (armour) and Nest-only (ground) |
| 7 | C | 180 | the open court; hedges unlock | towers in a line with no maze |
| 8 | C | 190 | Mop Rams | hedge-only mazes |
| 9 | C | 210 | everything, with two-sided Kite flocks | any one-type build |
| 10 | C | 240 | the Hollow Ram and escorts | everything that is not layered |

- **Fresh board each night.** Each night starts with its own fixed budget and an empty board. That makes every night a
  self-contained decision, testable and replayable on its own, and the save needs no board layout.
- **REBUILD LAST** (in the Dusk menu) re-places the previous night's layout on the same map, as far as the budget allows,
  so a player is not forced into tedium. It lives in globals and is not saved.
- **Economy within a night:** kills pay glimmers; there is no interest.
- **Glow:** the lantern starts each night at 10 glow and loses the enemy's leak value for each enemy that reaches it. The
  night is lost at 0, and a retry restarts the night at Dusk.
- **Stars per night:**
  - 1 star for a clear;
  - 2 stars with 7 or more glow left;
  - 3 stars with 10 glow left.
- **Between-night upgrades ("Watch perks").** Stars earned in the Watch buy 4 permanent perks:

  | perk | stars |
  |---|---|
  | +1 Archer range | 4 |
  | +2 Bramble charges | 3 |
  | +20 starting glimmers | 5 |
  | Chime slow lasts +30 t | 4 |

  The perks are saved as 4 bits. They make the Watch easier; they are never needed. The positive-control bot clears
  with **zero perks**.
- **Crest condition:** clear night 10. Nights unlock in order; any night can be replayed from the night list.

### 4.6 Why no single spam strategy clears it (each is a negative control in 8.6)
- **All archers:**
  - Level-1 Archers do no damage through Thimble armour (nights 3, 5, 6, 9).
  - **Even level-3 Archers (2 damage) do 0 through the Hollow Ram's armour 2,** and so does Romi's spark. All-Archer
    therefore loses night 10 by structure, not by tuning.
  - The night-10 script keeps the Ram's leak at 10.
- **All Lanterns, traps, chimes or hedges:** none of these damages fliers.
  - **Tuning inequality the night scripts must meet:** nights 4, 6 and 9 each send at least 10 glow of Kites (count x
    leak 1). Kites fly straight, so with no anti-air every one leaks, and the night is lost by structure.
  - Chimes slow Kites but never damage them.
- **All Nests:** they never hit ground enemies.
- **All hedges in map C:** Mop Rams (nights 8-10).
- **All traps:** Rattlekeys hop them, and charges run out.
- **Cheapest-item spam** (hedges, Sap, Brambles): Kites and Rams.
- **Romi's spark alone:** at most 2 damage a second against nights with more than 400 enemy HP. Its armour rules match
  the Archer's.
- **Button mash:**
  - With all buttons held or pressed at once, LEFT/RIGHT and UP/DOWN cancel, so the cursor stays put. B wins over A in
    the wheel, so nothing is ever built. START starts the night with an empty board, and night 1 is lost.
  - A seeded random-button walker must lose by night 4. The test reports the night reached.
- **Placement matters:** the winning build of each night, moved to the 3 worst-covered pads or cells, must lose at
  least one night (a control).

## 5. Spire Flight (shoot-'em-up wing)

**Fiction and direction.** Romi flies out of the Sky Door and over the castle's towers at night, chasing the Gloam's
heralds. The stage **scrolls horizontally, right to left**: Romi flies right, in side view.
- **Why horizontal:** the wings are drawn in side view and read best that way, and the towers rise from the bottom as
  silhouettes.
- **Parallax:** the moon and clouds (DUSK) move 0.25 px/t, the tower silhouettes (SLATE) 0.5 px/t, and the near spires
  and rooftops (STEEL, VOID) 1 px/t.
- **Screen:** a 10-px HUD (score, lives, Starblooms, power level), with play below it at 160x134.

### 5.1 Romi in flight (no mount)
- **The body:** Romi is drawn with frames 0/2/1/2 as a 4-tick-per-frame flap, and frame 7 while moving forward.
- **Hitbox:** 2x2 px at Romi's heart, always shown as a pulsing SPARK pixel, so the rule is visible.
- **Movement:** 8-way, 1.5 px/t; diagonals 1.06 px/t per axis (fixed-point 272).
- **A (hold): fairy bolts.** Autofire, a bolt every 6 ticks at 4 px/t, 1 damage.
- **B: STARBLOOM.** Romi's bloom of fairy magic clears every enemy bullet, deals 20 damage to every non-boss enemy on
  screen and **0 to bosses**, and gives 45 i-frames. **Autofire pauses during the bloom** (Romi is casting), so a bloom
  buys time but never damage on a boss.
  - Romi starts each life with 3, holds at most 5, and gets a pickup for more. The bloom fires on a `btnp(B)` rising
    edge only, so holding B blooms once.
  - The design keeps B for the bloom rather than a focus button: two clean buttons, and the hitbox is always shown.
- **Power-ups**, dropped by Petal Pods (carrier enemies, 3 HP, 2 to 4 per stage half, at fixed script ticks):

  | pickup | effect |
  |---|---|
  | **S** Seed | spread shot, level 1-3: 1, 3 or 5 bolts in a fan of 8 degrees |
  | **L** Lance | a piercing narrow beam, level 1-3: 2, 3 or 4 damage per 10 t, passing through enemies |
  | **W** Wisp | an orbiting helper firing forward 1 damage every 12 t, at most 2 |
  | **Dew** | +1 life (once per stage) |
  | **Star** | +1 Starbloom |

  - Picking up S or L switches to that weapon. Picking up the same letter again raises the level, up to 3.
  - A death drops 1 weapon level and 1 Wisp.
- **Lives and continues:** 3 lives. A continue restarts at the stage's checkpoint (mid-stage, or the boss door) with the
  score reset to 0 for that stage. Continues are unlimited.

### 5.2 Stages and bosses
Each stage is about 3,600 ticks of script (about 60 s) followed by its boss. Enemies, spawn ticks and patterns are
**const scripts keyed to the stage tick**. No `rnd` reaches gameplay; cosmetic sparkle uses a cart-local LCG that never
feeds state.

| stage | name | enemies | twist | boss |
|---|---|---|---|---|
| 1 | MOONRISE BATTLEMENTS | Paper Kite flocks (sine), drifting Dustling puffs, Inkspout turrets on the roofs (an aimed single shot every 90 t) | open sky; teaches dodging and power-ups | **The Weathercock**: an iron weathervane on the tallest spire. Its patterns are a rotating 4-arm spiral (a bullet every 8 t per arm, turning 11.25 degrees each burst), an aimed 3-burst from its beak, and a wind phase that pushes Romi left at 0.5 px/t under slow rings. 300 HP |
| 2 | LANTERN SPIRES | Mothlings out of tower windows, lantern turrets (a ring of 12 with one gap facing away from Romi), Rattlekey bombers (dropping bombs that split into 3) | wind gusts (telegraphed by streaks 30 t ahead) push Romi up or down 0.5 px/t | **The Kitebinder**: a huge paper kite with 3 ribbon tails. Its patterns are tail sweeps (curtains with a moving gap of at least 16 px) and ribbon lines (a 30-t outline telegraph, then 20 t lethal). In phase 2 it splits into 3 kites. 450 HP |
| 3 | STORM CROWN | Hush clouds (sponges, 12 HP, a ring of 6 on death), Thimble flyers (aimed fans), Kite flocks | rain; the backlight dips to 45 during storm bars. **Every bullet, enemy and Romi are drawn at `light(100)`**, so nothing becomes invisible | **The Grey Lamplighter**: a tall grey figure with a snuffer. Its patterns are snuffer cones (5-way fans), lamp orbs that burst into rings of 10, a dark phase (backlight 40, bullets still lit) with a slow spiral-in, and a last-stand double spiral. 700 HP |

- **Bullet rules (lint-tested):**
  - speeds 0.75 to 2 px/t;
  - at most 64 enemy bullets (an `i16` pool) and 24 of Romi's;
  - every bullet is at least 3x3 px with a VOID outline, and dots never use the background colour;
  - no bullet ever spawns within 24 px of Romi's hitbox;
  - aimed shots use Romi's position on the firing tick;
  - every curtain leaves a gap of at least 12 px (6x the hitbox).
- **Direction tables:** 32 directions held as a `const` of sin/cos x 256 integers. There is no float maths in gameplay.
- **Boss timeouts:** each boss leaves after 90 s (5,400 t) if not beaten. That is a **stage fail** and offers a retry
  from the boss door. A dodge-only play therefore cannot earn the crest.
- **Stars per stage:**
  - 1 star for a clear;
  - 2 stars for a clear without a continue;
  - 3 stars for a clear without losing a life.
- **Score:** 10 per small enemy, 100 per Petal Pod, 1,000 x the stage number per boss, 5 per graze tick
  (an enemy bullet within 6 px of the hitbox), and 2,000 per Starbloom left at the stage's end.
- **Crest condition:** defeat the Grey Lamplighter, stage 3. Stages unlock in order and any can be replayed.

**Why sit-still and mash lose by structure, with unlimited continues:**
- **One credit decides.** A control "loses" if it does not clear within **one credit**: 3 lives, and the Starblooms of
  those lives. The test also runs 3 credits to report the margin.
- **Holding every button is sitting still.** LEFT+RIGHT and UP+DOWN cancel, so it gives no net movement.
- **A still Romi dies early.** From stage tick 300 onward, stage 1 always has an aimed shooter on screen, at least one
  aimed shot every 60 ticks. An aimed shot at a still 2x2 hitbox always hits.
- **The arithmetic.** One credit then lasts at most about 3 x (60 i-frames + 60) + 9 blooms x 45 = 765 ticks. That is
  far short of the 3,600-tick stage before the Weathercock, and the bosses take nothing from blooms.
- **Dodge-only** play loses by the boss timeout.

## 6. Progression, finale, replay

### 6.1 Order
1. **Castle:** Flutter (B2), which opens **Glasskey Hall** (H2) and the Library.
2. **Castle:** Glide (L4), which opens **the Lantern Watch** (D1) and the Undercroft.
3. **Castle:** the Cobwarden (U5) grants Dash, which opens **Spire Flight** (R4) and the Roof.
4. **Castle:** Hover (R1), which lets Romi fight Bellmaw (R3) for the **Castle Crest**.
5. **The finale:** the four crests open F1's gate to F2, **The Gloam**.

The wings can be cleared in any order once their doors are open, and the wing crests are not needed for any hub ability.

### 6.2 The finale: The Gloam (F2 Throne, in the hub engine)
The Gloam is a great grey moth of dust, 32x24 drawn at 2x where needed, with 3 phases. Each phase borrows one wing's
mechanic and is lit by that wing's crest.

1. **The Song (Key Crest).** Ink keys and glass keys fall in 4 columns across the throne floor, using Glasskey Hall's key
   renderer and spacing rules.
   - Romi sparkles or dashes the ink keys before they land (each lands as a Dustling) and leaves the glass keys alone
     (a struck glass key bursts into 3 slow shards).
   - After 12 ink keys, the Gloam's wing-scales crack and the phase ends.
2. **The March (Watch Crest).** Dust creatures march from both sides toward the throne lantern in the centre.
   - Romi may place 3 chime totems on 6 fixed sockets (UP at a socket). The totems use the Watch's Chime rules: slow,
     plus 1 damage.
   - Romi survives 3 waves while sparkling the Gloam's exposed heart, 6 hits.
   - **Decision:** which 3 of the 6 sockets.
3. **The Flight (Flight Crest).** The floor falls away and Romi flies free in 8 ways with Spire Flight's controls (A fires
   bolts, B is a Starbloom, given 1). The Gloam fires two of the Lamplighter's patterns, a spiral and a ring burst.
   - Its HP is 180, and it has no timeout.
   - A death restarts phase 3 at full HP, with phases 1 and 2 kept, so damage never adds up across attempts.
   - **The Gloam sways vertically** (a sine of amplitude 40 px, period 150 t). It fires an aimed burst every 30 ticks.
   - **A still or mashing Romi loses by structure.** Holding every button gives no net movement. With 7 hearts at most
     (60 i-frames each), such a Romi survives at most about 7 x 90 = 630 ticks per attempt. Its horizontal bolts hit the
     swaying Gloam at most about 40% of the time: about 630 / 6 x 0.4 = 42 damage, against 180 HP.

Then comes the ending. Romi lights the Great Lantern. The Gloam, out of hunger at last, settles into the lantern as a
gentle night-light moth, so the castle keeps its dark and its song. The credits roll over Romi's room-by-room route with
the stats:
- time;
- deaths;
- stars per wing;
- motes (n/12);
- hearts (n/4).

All 12 motes add the line "EVERY STAR IN THE CASTLE IS LIT." No line uses a gendered pronoun for Romi or the Gloam.

### 6.3 Locked wings (the roadmap's fail-twice rule)
- **The switch:** the pinned line `const WINGS_ON: i64 = 7;` in `constants.ember`, with bit 0 for Glasskey, bit 1 for the
  Watch and bit 2 for Flight, and the pinned line `const FINALE_ON: i64 = 1;`. Tests patch both lines by exact text. Each
  build step ships with the values in 12.1 (the wings not built yet are sealed; the finale is sealed until step 6).
- **The finale gate while `FINALE_ON` is 0:** F1's gate shows "THE THRONE STILL SLEEPS" and the crest sockets; nothing
  past it is reachable. With the Castle Crest and every enabled wing's crest, the title shows "TO BE CONTINUED".
- **A locked wing's door** shows "SEALED FOR NOW". It awards no crest and is left out of the finale's count.
- **Crests needed** = 1 (the Castle) + popcount(WINGS_ON). The F1 gate draws only the sockets of the enabled wings.
- **The finale** skips a locked wing's phase. If all three are off, a platformer-only phase takes their place: sparkle
  the Gloam's heart while dodging dust, 9 hits.
- **Wing select and stars** grey out a locked wing.
- **Tests:** the finale test runs the late-game route under all 8 masks (8.8), so turning a wing off can never
  softlock the cart.

### 6.4 Wing select, stars, replay
- **WING SELECT,** from the title once the save has seen the wing's door, or from the pause menu, is a 2x2 card grid.
  Each card shows the wing's art, its crest, stars x/max and its best score.
  - Choosing a card jumps to that wing's menu and back without walking the hub.
  - The Castle card resumes at the last lantern.
- **Maximum stars:**

  | wing | stars |
  |---|---|
  | Glasskey | 12 (4 songs x 3) |
  | the Watch | 30 (10 nights x 3) |
  | Flight | 9 (3 stages x 3) |
  | the Castle | 12 (one per mote; a star each) |

  The total of 63 shows on the title.
- **Scores:**
  - Glasskey's best is the sum of its song bests.
  - The Watch's best is the sum of each night's best, where a night scores glow x 100 + glimmers left.
  - Flight's best is the sum of its stage bests.
  - The Castle's best is the finale time.

## 7. Audio

### 7.1 Music
Each tune lives in an `@tune` block, so the Music panel can round-trip it. Each is called once at a scene change and in
`@on_reload`, never every tick.

**Rule for every wing:** `music_duck` is kept for big moments (a boss hit, a crack, a Starbloom, a crest).

| scene | tune | dynamic use |
|---|---|---|
| title / intro / ending | `romi_title`: lydian, a triangle lead, a music-box feel | ending: `music_transpose(+5, -1)` for the last loop |
| Castle (hub) | `castle`: one tune, five sections (`main`, `library`, `cellar`, `heights`, `crown`; zone mapping in section 2.2) | `music_section(zone, 1)` on a zone change, bar-quantized so the beat never breaks; `music_lane(2, 8)` in save rooms (a softer arp); `music_tempo(tps+2)` while hovering low on pips. Hub tunes may `vary` (lead `motif`, drums `fill`), since nothing is judged |
| hub bosses | `boss_hub`: phrygian, a saw lead; sections `p1`, `p2`, `p3` | the section steps at each phase; `music_cue` stinger on the kill (nothing is judged in the hub) |
| Glasskey Hall | menu tune `keys_menu`, then the 4 songs of section 3.5 | **no `vary`, no `music_tempo`, no `music_transpose`** during a song. A crack calls `music_lane(0, 6)` for 1 bar ("the melody falters"), and harmony at 3 or less dims the arp; volume changes do not move the clock (verified, 0.3). **No `music_cue`, `music_section` or `music_queue`.** The end of a song calls `music_stop()`; results play `keys_fanfare` with `music()` |
| Lantern Watch | `watch_dusk` (calm, pentatonic) and `watch_night` (minor, drums up; sections `calm`, `press`, `siege`) | Dusk and Night swap with `music_queue`; the section follows the count of enemies on the board (0-5 `calm`, 6-14 `press`, 15+ `siege`) with hysteresis of 3, quantized; the lantern at 3 or less glow plays `music_lane(3, 15)` drums full; night 10 uses `siege` with `music_transpose(-2, 5)` |
| Spire Flight | `flight1`, `flight2`, `flight3`, plus `boss_flight` | the stage tunes `vary` the arp (`drift`) for movement; the boss door plays `music_queue(boss_flight)`; in storm bars of stage 3, `music_section("storm", 1)`; a death calls `music_duck(400)` |
| finale | `gloam`: sections `song`, `march`, `flight` | the section per phase; entering F2 calls `music_tempo(0)` (the hub may have raised it while hovering) and nothing changes the tempo during the fight; the phase 1 keys are timed off the cart clock in the same way as section 3.3 |

### 7.2 SFX (`voice`/`tone`, never ducking routine actions)
| sfx | sound |
|---|---|
| jump | square 330 to 520 Hz, 60 ms |
| flutter | pulse 520 to 880 Hz, 50 ms, plus a triangle 1,040 Hz blip |
| glide (start) | triangle 700 to 600 Hz, 120 ms |
| dash | noise 2,400 to 600 Hz, 90 ms |
| hover pip tick | triangle 880 Hz, 20 ms |
| sparkle cast | pulse 990 to 1,320 Hz, 40 ms |
| hit enemy | square 220 to 110 Hz, 50 ms |
| hurt | saw 300 to 120 Hz, 150 ms |
| save lantern | a 3-note triangle chime (660, 880, 1,320) |
| ability / crest | a `music_cue` fanfare (outside Glasskey Hall; the Key Crest plays on the results screen, after `music_stop()`, as part of `keys_fanfare`) |
| key BRIGHT | **silent**: the song carries it. A per-key sound would be a second clock, and audio latency would make it lie |
| key GOOD | silent |
| key CRACK | noise 3,000 to 800 Hz, 180 ms, plus `music_duck(300)` |
| stray | soft pulse 200 Hz, 30 ms |
| build | square 440 then 660 |
| sell | 660 then 440 |
| refused build | square 160 Hz, 120 ms |
| tower fire | archer: noise 4,000 Hz 15 ms; chime: triangle 1,175 Hz 200 ms; lantern: pulse hum 110 Hz while firing, at most one voice |
| leak | saw 200 to 80 Hz, plus a backlight dip |
| bolt | none (too frequent); a quiet hit tick instead |
| Starbloom | noise plus triangle sweep 200 to 2,000 Hz, `music_duck(600)` |

**Voice budget.** The synth sounds 8 notes at once and cuts the oldest, and a tune uses up to 6. So SFX start at most
2 new notes a tick, and a jingle that needs more pauses or ducks the music first.


## 8. Tests

### 8.1 Principles (lessons from STEAMWORKS, binding)

STEAMWORKS grew to 20 chambers through two review rounds. Its lessons are rules here:

1. **Every stage needs a real decision, and pressing every control at once must lose.** Each wing names its decisions
   (2.6, 3.4, 4.6, 5.2) and proves them with controls.
2. **Mash plays and plausible wrong plays are negative controls from day one**, written in the same step as the wing,
   never added at the end. **Each control reports its near-miss margin** (how close it came to winning), so a control
   that only loses by luck shows up as a small margin.
3. **No outcome may depend on entry parity or frame-timing luck.** Every timer is room-, song-, night- or stage-local;
   nothing reads `frame()`; nothing reads `rnd()` (cosmetic sparkle uses a cart-local LCG that never feeds state).
   **A robustness sweep with input lag must win every time.**
4. **Avoid near-duplicate stages.** Each wing has a distinctness check (8.4-8.7).
5. **Reviewers fix controls; they never delete them.** A control that is wrong is corrected and its margin re-recorded.
6. **A one-pass end-of-run review cannot fix design problems, so each wing gets its own review** at the end of its step
   (12). A wing that fails its second review is sealed with `WINGS_ON` and queued in `TODO.md` and the ROADMAP section,
   not flattened.

### 8.2 The harness: `console/tests/romis_castle_bots/lib.cjs` (step 1)

Written fresh, modelled on `console/tests/updraft_test.cjs` (`instrument()`, `setSlot`, `readEm`) and the STEAMWORKS
harness (`steamworks_bots/lib.cjs` exists only on the unmerged `feat/steamworks-*` branches; read it with
`git show feat/steamworks-followups:console/tests/steamworks_bots/lib.cjs`, never check it out here).

- **Load and instrument.** The harness loads the real bundle `console/carts/romis_castle.ember` and renames the single
  `@on_tick\nfn tick() {` to `fn rc_inner() {` (the cart must contain that string exactly once; a lint checks it). It
  appends a driver `@on_tick` that reads an op from **save slots 54..57** (op, arg0, arg1, arg2; the cart never reads or
  writes them), calls `rc_inner()`, and emits a compact state dump for the current mode through the numeric record
  channel UPDRAFT's `readEm` reads.
- **Ops.** 0 = plain tick. Unit-level ops call the same functions the menus call (`mode_enter`, `k_song_start(i)`,
  `w_night_start(n)`, `f_stage_start(s)`) or run a wing's simulation step without drawing (`hub_sim_step`, `w_sim_step`), for unit tests
  and for long negative controls only. **Every "completable" claim is also proven from the real title menu with button
  masks**, from a save prefilled with `setSlot` before boot where the claim starts late in the game.
- **Inputs:** real button masks (L 1, R 2, U 4, D 8, A 16, B 32, START 64, SELECT 128) through `_ec_tick(mask)`, with
  `_ec_set_limits(1000000, 10000000, 256)`: the real tick and entry budgets, so a budget overrun traps the test.
- **Adapters:** a lag queue (inputs delayed L ticks), seeded ±1 jitter, an entry offset (k idle ticks before a room,
  song, night or stage starts), and a seed (`_ec_set_seed(s)` at boot).
- **Seed invariance:** gameplay dumps must be identical for seeds {1, 7, 1234, 99991}.
- **Bookkeeping:** per mode, `maxUnits` and `p99Units` from `_ec_stat(1)`; `@entry` units; logs that are not numbers are
  collected and must be empty.
- **Cost replay:** every wing test records its input masks, replays them on the **un-instrumented** bundle and asserts
  the budgets of 10.3 on that replay.
- **Hardware model:** bots never press LEFT+RIGHT or UP+DOWN together except in the mash controls, which exist to show
  the cart's cancel rule (9.5) works; that keeps a bot from passing on a keyboard-only chord.

### 8.3 Shared core test: `console/tests/romis_castle_test.cjs` (step 1; extended every step)

- **Bundle and files:** `bundle_carts.cjs --check` clean; every part at most 600 lines, LF, ending in a newline; exactly
  one `@on_tick\nfn tick() {`; bundle size at or under the step's checkpoint (9.2).
- **Lints over the cart source.** The pronoun and forbidden-word lints read everything (code, strings, comments).
  The construct, `frame()`/`rnd(`, slot and music lints read code only, with comments and string literals stripped
  first (MOSSKEEP's `tilemap.ember` has the word "switch" in a comment; neither it nor UPDRAFT's `scoreboard.ember`
  calls `frame()` or `rnd(`):
  - no gendered pronoun as a whole word (`he`, `him`, `his`, `himself`, `she`, `her`, `hers`, `herself`), any case;
  - the forbidden-words list of 0.2;
  - no `switch`, `match`, multi-line `struct` or `enum` body, lambda, or one-line function with a nested block (9.7);
  - no `frame()` and no `rnd(` anywhere; no `save(` or `load(` whose slot can be 54..57 (the slot constants are named
    and checked);
  - in Glasskey parts: no `music_cue`, `music_tempo`, `music_transpose`, `music_section`, `music_queue`; no `vary` line
    in any rhythm tune.
- **Saves (9.6):** a fresh boot writes nothing until an event; every slot stays in 0..2^31-1; a one-bit flip in 0..30
  fails the checksum and boots "NEW SAVE" without trapping; every field is clamped on load (out-of-range values
  planted by `setSlot` come back in range); slots 32..63 are never written except the scoreboard tag 58..63 by the
  scoreboard screen.
- **Input layer (9.5):** opposite directions cancel; a press held across a mode change does not fire in the new mode;
  B wins over A in menus.
- **Title and menus by masks:** NEW GAME, the intro (START skips), CONTINUE from a prefilled save, OPTIONS, WING SELECT
  (sealed wings show "SEALED FOR NOW" and refuse entry).
- **Mash control (shared):** all 8 buttons toggled every tick, then held, each with and without START/SELECT, from the
  title, 4 runs of 5,000 ticks (default) or 20,000 (full): no trap, no non-number log, the save stays valid, and (from step 2) the Flutter shrine is
  not reached. Margin: the farthest room and the largest x reached.
- **Cost:** `@entry` ≤ 2,000,000 units; title and wing-select p99 ≤ 150k.
- **Seed invariance** over the title, the intro and a scripted G0..H0 walk.

### 8.4 The Castle: `console/tests/romis_castle_hub_test.cjs`, `romis_castle_bots/hub_model.cjs`, `hub_route.cjs` (step 2)

**Proofs.**
- **Model equality:** a JS replica of the physics (constants parsed from `constants.ember`) matches the cart tick for
  tick on seeded input scripts in a lab room (50 scripts in default mode, 200 in full).
- **Gate proof:** every gate in the cart's const gate table matches its geometry template (RISE n, GAP w/drop, VEIL,
  SOCKET), checked by a tile lint for footholds, ceiling and span. The reach envelope then proves each gate
  **unpassable** without its ability and **passable** with it, each by at least 6 px (2.3). SOCKET gates get a unit test:
  seeded jump, flutter and glide passes through every socket zone leave its charge at 0.
- **Room graph:** the rooms reachable per ability set equal the designed sets (2.2), and every reachable room has a
  return path to a lantern (no softlock), for every ability prefix.
- **Route:** a closed-loop waypoint follower (walk to x, jump when x is in a window, flutter at the apex, glide to x,
  dash, hover in a zone) goes from TITLE > NEW GAME > intro through all four abilities and both bosses to the Castle
  Crest with real masks. A save and resume mid-run (re-boot with the slots kept) continues the run. Wing doors are
  entered and left through their real menus once those wings exist (steps 3-5 extend this).
- **Distinctness:** no two rooms share more than 70% of their tile cells; no two rooms have the same gate template and
  the same enemy set.

**Negative controls (each reports its margin).**
- The shared mash control (8.3): margin is the farthest room and x.
- **Run-right-and-jump** (hold RIGHT, A every 20 ticks, B every 30): must not reach the Library (L1). Margin: the
  farthest room.
- **No-ability explorer:** seeded random walkers per gate (8 of 600 ticks in default mode, 64 in full), with the
  ability masked, never cross. Margin: the closest approach in px.
- **Hold RIGHT+A+B** against the Cobwarden and **UP+A+B** against Bellmaw lose. Margin: boss HP left.
- **Tank the veil:** walking into a Hush veil with full hearts never crosses it (bounce-back to the safe point).

**Robustness sweep.** Each gated room segment and both boss fights win under lag × entry offset: default lags {0, 2, 4}
× offsets {0, 1}; full lags 0..4 × offsets 0..15; seeds {1, 7, 1234, 99991} in full.

### 8.5 Glasskey Hall: `console/tests/romis_castle_keys_test.cjs`, `romis_castle_bots/keys_bot.cjs` (step 3)

**Proofs.**
- **Chart lint** R1-R10 (3.6), against an independent JS parse of the tune texts.
- **Parse equality:** the cart's timeline dump equals the JS parse of the chart and tune texts, step for step.
- **Clock equality:** for every song, the step at which the cart judges each key equals the step whose audio record the
  sequencer emits on that tick (the research model "step k sounds at T0 + k*tps"), from start to `music_stop()`.
- **Pause and retry:** pausing for 1..37 ticks at 5 points of a song resumes in phase (identical judgement to an
  unpaused run); RETRY after a fail restarts at step 0.
- **No leaked music state:** pause the hub while hovering low on pips (tempo raised) and while the Watch's night 10
  transpose is set, jump through WING SELECT to song 1, and the clock equality still holds.
- **Bot play** from the hub door > song list > song with masks: 3 stars on every song at lag 0, a clear at every lag of
  the sweep. **OFFSET test:** OFFSET +k with lag k gives exactly the lag-0 result, for k in 1..4.
- **Crest:** clearing song 3 puts the Key Crest in the save; song 4 unlocks.
- **Distinctness:** no section chart repeats across songs; every song meets its own glass minimum and density cap.

**Negative controls (each reports its margin).**
- **Mash** all four lanes every other tick: fails. Margin: the tick of failure and the harmony left.
- **Colour-blind** (presses every key on time, glass too): fails on the 3rd crack. Margin: % of the song survived.
- **Chord-spam** (both lanes of a pair at every ink key): fails.
- **One-hand left** (lanes 1-2 only) and **one-hand right** (lanes 3-4 only): fail on harmony from song 2 (R9).
- **Late by 7 ticks:** all MISS, fails. Its companion margin: the largest constant lateness that still clears (expected
  6, the GOOD half-window; must be above the sweep's 4 + 1).
- **Idle:** fails. **Hold all buttons:** fails.
- **Diagonal slips.** A slip (a lane 1 or lane 2 press that also presses the other D-pad lane) is a STRAY, never a
  CRACK (R8), and is never forgiven: forgiving it would let a diagonal hit either D-pad lane. Two runs: **occasional
  slips** (1 D-pad press in 8, seeded) must still clear song 3, with no crack; **every press slips** must fail on
  harmony. Margins: the closest glass key in ticks, and the harmony left.

**Robustness sweep.** Default: every song at lag 0; song 3 at lag 4 with jitter; song 1's first 16 bars at entry offsets
{0, 1, 5} before START on the song card. Full: lags 0..4 with seeded ±1 jitter × every song × SWAP on/off; entry
offsets 0..15.

### 8.6 The Lantern Watch: `console/tests/romis_castle_watch_test.cjs`, `romis_castle_bots/watch_plans.cjs` (step 4)

**Proofs.**
- **Plans:** a hand-authored build plan per night, placed by moving the cursor with real masks in Dusk, clears nights
  1-10 from the wing menu with **zero perks**. Each plan's glow left is recorded.
- **Speed:** 1x and 2x give identical outcomes (nights 1 and 10 in default mode, all in full), and 2x stays inside the
  budget of 10.3.
- **Paths:** the cart's BFS field equals a JS BFS after every build. A build that would seal the path is refused, with
  "THAT WOULD SEAL THE PATH".
- **Tuning inequalities** (asserted consts, so later tuning cannot break the structural controls): nights 4, 6 and 9
  each send at least 10 glow of Kites; the Hollow Ram's armour is at least the Archer's maximum damage.
- **Distinctness:** the (map, entrances used, enemy kinds, new idea) tuple differs for every night.

**Negative controls (each reports the first night lost and its glow margin).** Run with the driver's no-draw night op
for speed; the cost replay covers the drawn path.
- **Button mash** (all buttons at once) loses night 1 by structure; a seeded random-button walker loses by night 4.
- **Spam plans:** all-Archer (max level; structural loss on night 10), all-Lantern, all-Chime, all-Nest, all-trap,
  all-hedge (map C), cheapest-item spam, spark-only, idle. Default mode runs each on the nights it is designed to lose
  (4.5's table); full mode runs each over all 10 nights.
- **Placement control:** each night's winning build mix, moved to its 3 worst-covered pads or cells, loses that night.
  Margin: glow.
- **Rush control:** the winning plans built only at Night (+25%) lose at least one night.

**Robustness sweep.** Lag 0..4 on the Dusk input path; mid-night upgrades shifted ±30 ticks from their wave start;
4 seeds (full mode); default lags {0, 4} on nights 1, 5 and 10.

### 8.7 Spire Flight: `console/tests/romis_castle_flight_test.cjs`, `romis_castle_bots/flight_bot.cjs` (step 5)

**Proofs.**
- **Clears:** a dodge planner (16-tick lookahead over the dumped bullets, which all move linearly after spawn, plus
  enemy hitboxes) clears stages 1-3 from the wing menu with autofire.
- **Fairness:** the planner clears every stage **without a Starbloom**, and at no tick finds zero safe moves. Margin:
  the minimum count of safe moves.
- **Bullet lint** (5.2): no spawn within 24 px of Romi's hitbox, every curtain gap at least 12 px, speeds in range.
- **Crest:** the Lamplighter's defeat puts the Flight Crest in the save.
- **Distinctness:** the stages' enemy-kind sets and boss pattern sets differ.

**Negative controls.** Each loses if it fails to clear within **one credit** (5.2); the test also reports the margin
over 3 credits.
- **Sit still** plus autofire: dies in stage 1. Margin: ticks survived against the bound of 765.
- **Mash** all buttons: loses (no net movement).
- **Dodge without firing:** the boss timeout gives a stage fail. Margin: boss HP left.
- **Hug the bottom edge** and **best fixed row** (the planner's most-used y held still with autofire): die.
- **Bomb-spam with no dodging:** dies.

**Robustness sweep.** Default: stage 1 at lag 3 and entry offsets {0, 1}. Full: lags 0..3 (the planner predicts with
the lag) × entry offsets 0..15 × 4 seeds.

### 8.8 Finale and the whole game: `console/tests/romis_castle_finale_test.cjs` (step 6)

- From a save with all crests (prefilled), the finale is won with real masks through all three phases, and the ending
  and credits run to the title with the stats line correct.
- **WINGS_ON masks:** for each of the 8 values (the pinned line patched), the late-game route from F1 completes: the
  gate counts only enabled crests, locked phases are skipped, and mask 0 plays the platformer-only phase. No mask
  softlocks.
- **Controls:** finale mash loses (margin: the phase reached); phase 3 sit-still loses (margin: Gloam HP left against
  180).
- **Sweep:** each phase at lags 0..4 (full) or {0, 4} (default).
- **Full campaign (full mode only):** TITLE > NEW GAME through every wing, by bots, to the ending, with a save and resume
  in each wing.

### 8.9 Time budgets and modes

Measured speeds on desktop node wasm (research `ms.cjs`): the platformer prototype 0.77 ms a tick, defence 0.93, the
shooter 0.81; the rhythm prototype (7k units) about 0.1-0.2 ms. The instrumented driver adds its dump. Budgets are in
ticks so they do not depend on machine load; each test prints its tick count and wall time.

| test | default mode (CI and the gate) | full mode (`ROMI_SWEEP=full`, at each review) |
|---|---|---|
| `romis_castle_test` | mash 4 x 5,000 + menus and walk ≈ 25k ticks (≈ 15 s) | mash 4 x 20,000 |
| `romis_castle_hub_test` | model 50 scripts x 200 (10k) + gate segments with and without abilities (8k) + explorers 8 x 600 per gate (≈ 60k on no-draw ticks, about 2x faster) + route (≈ 25k) + boss controls (6k) + sweep {0,2,4} x {0,1} (≈ 14k) ≈ 70k drawn ticks (≈ 55-60 s) | model 200 scripts, 64 explorers, lags 0..4 x offsets 0..15 x 4 seeds: about 15 minutes |
| `romis_castle_keys_test` | 4 songs at lag 0 (18k) + song 3 at lag 4 (4.5k) + offsets (3.5k) + pause (5k) + leak (5k) + controls (≈ 30k) ≈ 70k ticks (≈ 15-25 s) | lags 0..4 x jitter x 4 songs x SWAP: about 10 minutes |
| `romis_castle_watch_test` | 10 plans at 2x with masks (≈ 20k drawn ticks) + 1x equality on nights 1 and 10 (≈ 7k) + controls on their target nights via the no-draw op ≈ 60 s | every control over all 10 nights, all 1x/2x pairs, lag 0..4, 4 seeds: about 15 minutes |
| `romis_castle_flight_test` | 3 stages at lag 0 (≈ 18k) + controls (≈ 10k, one credit each; the boss timeout once, 5.4k) + stage 1 at lag 3 x offsets {0,1} (≈ 12k) ≈ 45k ticks (≈ 40-60 s) | lags 0..3 x offsets 0..15 x 4 seeds: about 15 minutes |
| `romis_castle_finale_test` | 3 phases + ending + the 8 masks from F1 + controls ≈ 50k ticks (≈ 45 s) | plus the full campaign: about 30 minutes |

- A default run over 60 s locally is split into two files, each its own wave-2 block in `tools/check_console_web.sh`,
  rather than trimmed of its controls.
- **CI impact.** `console-web-modules` has a 30-minute timeout and takes about 14 minutes today; wave 2 is bounded by
  `warmlings_test` at 208 s (UPDRAFT: 96 s on CI, about 40 s locally). Six CPU-bound jobs of about 150 s each on CI share
  about 4 cores with the wave's other jobs, so wave 2 grows by roughly 900 CPU-s / 4 ≈ 4 minutes, and the job to about
  18 minutes. Step 6 measures it on the gate copy and records it in 16; past 24 minutes, the full-mode-only parts move
  out of the default mode first.
- Full-mode results (every margin, every sweep cell) are recorded in 16 at each review.

### 8.10 Reviews

Each wing step ends with a review of that wing alone: design (does every stage have a decision?), controls and margins,
the sweep, originality, pronouns, budgets. The reviewer fixes controls and never deletes them. A second review follows
any review that found design problems. **A wing that fails its second review is sealed (`WINGS_ON` bit cleared) and
queued in `TODO.md` and the ROADMAP section, not flattened.** The cart stays shippable either way (6.3).

## 9. Architecture

### 9.1 Part files

All parts live in `console/carts/romis_castle/`, flat names matching `^[a-z0-9_-]+\.ember$`, at most 600 lines each,
LF only, ending in a newline. Every part is imported by `main.ember` with a line that reads exactly
`import "name.ember";`, and `main.ember` holds only the header comment (controls, remix notes, the save-slot map) and the
flat import list, as in UPDRAFT and HOMEFIRE. `icon.bmp` is 24x24. All parts share one global namespace, so names carry
a wing prefix: functions `hub_`, `k_`, `w_`, `f_`, `fin_`; globals `g_hub_`, `g_k_`, `g_w_`, `g_f_`, `g_fin_`; shared
code has no prefix.

| group | parts (KB budget) | KB |
|---|---|---|
| shared core (step 1) | `main` (4), `constants` (12), `input` (4), `save` (8), `romi_art` (10), `ui` (10), `title` (8), `audio` (8), `scoreboard` (copied from UPDRAFT; 9) | 73 |
| the Castle (steps 1-2) | `hub_tiles` (the tilemap subset; 8), `hub_physics` (16), `hub_rooms_a` and `hub_rooms_b` (14 rooms each: 16 hex rows plus entity tables; 22), `hub_entities` (12), `hub_enemies` (14), `hub_boss_cob` (10), `hub_boss_bell` (10), `hub_art_tiles` (8), `hub_art_foes` (8), `hub_render` (8), `hub_map` (map and pause; 6) | 122 |
| Glasskey Hall (step 3) | `k_play` (14), `k_songs` (5 tunes, about 9 KB of text; 10), `k_charts_a` and `k_charts_b` (4 charts, about 12 KB; 14), `k_ui` (10), `k_art` (6) | 54 |
| the Lantern Watch (step 4) | `w_core` (grid, BFS, placement, economy; 16), `w_units` (16), `w_nights` (3 maps, 10 night scripts; 10), `w_ui` (12), `w_art` (12) | 66 |
| Spire Flight (step 5) | `f_core` (14), `f_enemies` (14), `f_stages` (10), `f_bosses` (16), `f_art` (14) | 68 |
| finale and ending (step 6) | `fin_play` (12), `fin_ending` (5) | 17 |
| **total** | about 39 parts | **400** |

### 9.2 Size budget and the stop rule

- **Target 400 KB; hard ceiling 450 KB** (`kMaxSourceBytes` is 1,048,576; HOMEFIRE, the largest today, is 218 KB).
  32 KB of string literals per function at most, so sprite banks, songs and chart sections are each their own function.
- **Checkpoints** (bundle bytes at the end of each step): step 1 ≤ 130 KB (the shared core, 73 KB, plus the hub engine
  and three rooms), step 2 ≤ 210 KB, step 3 ≤ 265 KB,
  step 4 ≤ 335 KB, step 5 ≤ 410 KB, step 6 ≤ 450 KB.
- **Why:** the Docs Insert fuzz cost grows as about size^1.7 to size^2.3. One worker took 1,211 CPU-s on a 296 KB cart.
  CI's fuzz step is 1,023 s of wall today, which matches the local total CPU of about 4,092 s spread over about 4 cores;
  all workers start at once, so CI wall follows total CPU, not the split. Projected for this cart:

  | bundle | romis CPU-s (exponent 1.7) | CI fuzz wall | romis CPU-s (exponent 2.3) | CI fuzz wall |
  |---|---|---|---|---|
  | 350 KB | about 1,610 | about 24 min | about 1,780 | about 25 min |
  | 400 KB | about 2,020 | about 25 min | about 2,420 | about 27 min |
  | 450 KB | about 2,470 | about 27 min | about 3,170 | about 30 min |
  | 500 KB | about 2,950 | about 29 min | about 4,040 | about 34 min |

  (CI fuzz wall ≈ (4,092 + romis CPU-s) / 4; the job's timeout is 45 minutes.)
- **The stop rule:** at each step, measure the romis CPU-s of a `DOCS_FUZZ_ONLY=romis_castle` run (`/usr/bin/time`
  user + sys). If the projection passes 35 minutes (romis CPU-s above about 4,300), or a checkpoint is exceeded by more
  than 10%, stop adding content and cut, in this order, before the step closes:
  1. the finale phase art beyond reused pieces;
  2. Spire Flight's Wisp helper and the Kitebinder's split phase;
  3. the Watch's star-bought perks (the save bits stay reserved);
  4. merge zone palettes in the hub;
  5. song 4 (HUSH NOCTURNE) moves to a TODO entry;
  6. the optional room pair G2/G3 (its heart moves to H3).

### 9.3 The shared core (step 1)

- `constants`: physics and tuning consts (all `const`, so a hot swap applies them), the pinned `WINGS_ON` and
  `FINALE_ON` lines, mode ids, save-slot constants, palette names.
- `input`: the input layer (9.5).
- `save`: the layout of 9.6, pack/unpack helpers, the checksum, clamp-on-load, event writes.
- `romi_art`: the shared bank, ids 0..15 (1), defined in `@entry` and `@on_reload`.
- `ui`: text helpers (centred text, the typed-out story box, 3x5 font widths), fades, the HUD hearts, menus with the
  B-over-A rule, the crest sockets, the "SEALED FOR NOW" card.
- `title`: the title (ROMI'S CASTLE drawn at scale 2, `textw` = 102), NEW GAME / CONTINUE / WING SELECT / OPTIONS /
  SCORES, the intro story, the ending hook.
- `audio`: SFX (7.2) and the title and castle tunes.
- `scoreboard`: UPDRAFT's `scoreboard.ember`, copied (tag in slots 58..63), with the board picker of 9.9.

### 9.4 Mode dispatch and the wing lifecycle

```
@on_tick
fn tick() {
    in_begin();
    if (g_mode == M_TITLE) { title_tick(); }
    else if (g_mode == M_HUB) { hub_tick(); }
    else if (g_mode == M_KEYS) { k_tick(); }
    else if (g_mode == M_WATCH) { w_tick(); }
    else if (g_mode == M_FLIGHT) { f_tick(); }
    else if (g_mode == M_FINALE) { fin_tick(); }
    else { ui_scene_tick(); }
}
```

- **Every branch body is one call** (verified: three untaken 400-statement wing bodies inline cost 16,825 units a tick;
  dispatching them to functions costs 37). The same rule applies one level down: each wing's tick dispatches its states
  (menu, play, pause, results) to functions, and big per-state bodies are split again so a function's static body stays
  small. Every function is charged its whole body at entry.
- **`mode_enter(m, arg)`** is the only way to change mode: it disarms inputs (9.5), starts a 12-tick fade, and on the
  dark frame calls `music_stop()` (clearing every dynamic music setting) and runs the wing's `*_enter()`: redefine sprite ids 16..63 for the wing (measured: 16 sprites of 16x16 cost
  1,338 units; 48 of 16x16 cost 4,300), build the wing's tables, and start its music. Any setup over about 100k units
  (a chart parse, a night's tables) is spread over the fade's ticks; **no single tick exceeds 300k**.
- **`@entry`** does only: load and validate the save, define the shared bank and the title bank, start the title tune.
  Budget ≤ 2M units (the limit is 10M; MOSSKEEP's `@entry` uses 8.77M).
- **`@on_reload`** redefines the shared bank and the current wing's bank and re-calls the current tune with `music()`
  (same name keeps its place), except that a Glasskey song restarts (3.3).
- **Leaving a wing** returns to its hub door, standing, with the hub music; or to the title if entered from WING SELECT.

### 9.5 The input layer (`input.ember`)

- **Cancel rule:** `in_dx = btn(R) - btn(L)` and `in_dy = btn(D) - btn(U)`; with both of a pair held the axis is 0.
  Hardware cannot send opposite directions (a D-pad rocker, an SDL hat and the touch d-pad give at most one horizontal and
  one vertical bit), but a keyboard and the console ABI can, and the mash controls rely on the cancel.
- **Arm-on-release latch** (STEAMWORKS `g_arm_a`/`g_arm_b`, `steamworks/main.ember:71-74, 386-387, 418-438`), for every
  button: `in_disarm()` clears all arms on every mode change; a button re-arms only when seen up; an action needs
  `armed && btnp`. A press carried over from a menu never fires in the new mode.
- **Precedence:** in every menu, B (cancel) wins over A on the same tick.
- **Repeat:** menus and the Watch cursor repeat a held direction after 16 ticks, then every 8.
- **Edges:** `btnp(b)` is `now & ~prev` (`console_device.cpp:571-573`), so any combination is readable in one tick; a tap
  shorter than a tick is held for at least one tick. Releases are tracked by the cart.
- **Host chords:** the web host swallows START+SELECT (both held for 24 ticks returns to the launcher), so no cart
  action uses that pair.

### 9.6 Save layout, version 1 (pinned)

64 int32 slots per cart (`kSaveSlots = 64`); `save()` saturates to int32; out-of-range slots are ignored on write and
read 0. Every value the cart writes is in 0..2^31-1.

| slot | contents |
|---|---|
| 0 | magic and version: `0x524D4301` ("RMC", v1) |
| 1 | progress: bits 0-3 abilities (Flutter, Glide, Dash, Hover); 4-7 crests (Castle, Key, Watch, Flight); 8 map scroll; 9 finale cleared; 10 intro seen; 11-13 wing doors seen (Glasskey, Watch, Flight); 14 the G1 hatch; 15 the B2 plank; 16 the U6 veil route; 17-18 bosses beaten (Cobwarden, Bellmaw) |
| 2 | hub position: bits 0-2 last lantern (0-4); 3-5 max HP - 3 (0-4); 6-15 deaths (capped at 1,023) |
| 3 | rooms visited (28 bits) |
| 4 | secrets: bits 0-3 hearts; 4-15 motes; 16-23 chalk walls broken; 24-27 sockets lit |
| 5 | play time in seconds (capped) |
| 6 | finale best time in seconds (0 = none) |
| 7-10 | Glasskey: best score per song (at most 999,999 each) |
| 11 | Glasskey: bits 0-7 stars (2 bits per song); 8-10 songs unlocked; 11 SWAP; 12-16 OFFSET + 12 (0..24) |
| 12 | Watch: bits 0-3 nights cleared (0-10); 4-7 perks |
| 13 | Watch: stars per night, 2 bits each (20 bits) |
| 14-18 | Watch: best score per night, 2 nights a slot at 15 bits each (glow x 100 + glimmers left, capped at 32,767) |
| 19 | Flight: bits 0-1 stages cleared; 2-7 stars per stage (2 bits each) |
| 20-22 | Flight: best score per stage (at most 999,999 each) |
| 23 | options: bits 0-3 music volume (`music_volume`); 4-6 last wing played |
| 24-30 | reserved for the cart, zero (a later use bumps the version) |
| 31 | checksum of slots 0..30 (FNV-1a style, masked to 31 bits) |
| 32-53 | **free for remixers** (22 slots), documented in the guide like HOMEFIRE's 48..62 |
| 54-57 | **test-harness op channel**: the cart never reads or writes these (lint) |
| 58-63 | the scoreboard player tag (`scoreboard.ember`, as in UPDRAFT) |

- **Load:** a bad magic or checksum starts a new save; the title says "NEW SAVE" and never traps. Every field is clamped
  on load.
- **Writes** happen only on events (a lantern, an ability, a crest, a boss, a pickup, a song/night/stage result, an
  options change), never every tick. Play time is written with those events.
- **Totals** (each wing's best, the castle total for the `main` board, stars) are computed from the parts, never stored.
- **Isolation:** web `localStorage` key `saves:official:romis_castle` (with `market:` and `local:` variants); native
  `.epsav` per cart. A save file carries all 64 slots.

### 9.7 Coding rules (binding; each measured)

- **Never index a global fixed array in a loop.** Take a view once per function (`let v: i16[] = g_w_hp[..];`) and pass
  the slice down: a global `i64[64]` indexed directly costs 352 units per entity per update, an `i64[]` view 32, an
  `i16[]` view of one field 16.
- **No struct pools.** Use parallel typed arrays: a struct pool `Ent[64]` indexed directly costs 1,662 units per entity,
  62 through a view; parallel views are cheaper still.
- **A view costs bytes/8 each time it is taken** (`i64[8]` 14 units, `u8[1152]` 151, `i64[1024]` 1,030): hoist it.
- **Every aggregate-typed expression is charged its copy size**, so return scalars or write into globals.
- **Dispatch, never inline,** wing and state bodies (9.4).
- **Natives are cheap:** `spr` costs drawn pixels >> 4 (an 8x8 tile is 4 units); 378 tile `spr` calls cost about 1,440 in
  total; the loop around them is the real cost.
- **Docs Insert fuzz style:** the cart uses none of `switch`, `match`, multi-line `struct` or `enum` bodies, lambdas, or
  one-line functions containing a nested block (each produces an extra refusal kind, and the pin at
  `docs_insert_fuzz_test.cjs:141` accepts only one). If a step proves one is needed, `switch` is the only kind allowed,
  and the pin records its refusal text "move the caret into a case block or out of the switch".
- **No `frame()`, no `rnd()`** (8.1). Cosmetic randomness uses a cart-local LCG in `ui` that never feeds state.
- **Strings:** at most 32 KB of literals per function; apostrophes are fine in strings and comments (the glyph exists,
  `kFont3x5[7] = 0x2400`, and shipped carts pass the fuzz pins with them).

### 9.8 Sprite slots (64)

**Shared, ids 0..15:** Romi and the HUD (1), defined in `@entry` and `@on_reload`.

**Wing banks, ids 16..63 (48 slots),** redefined on wing entry and in `@on_reload`:

| bank | contents |
|---|---|
| hub | tiles 24 (16..39); enemies 7 x 2 frames (40..53); pickups, lantern, door, scroll, mote and socket 8 (54..61); 2 spare. Boss rooms swap 40..53 for boss frames (the Cobwarden 3 x 16x16 drawn at 2x; Bellmaw 2 x 24x24), because a boss room has no regular enemies |
| Glasskey | about 18: window art 6, sparkle and shard 6, song-card icons 4, socket 2; the keys are `rect` calls |
| Watch | about 44: tiles 8, builds 4 x 3 levels (12) plus hedge and 3 traps (4), enemies 6 x 2 (12), projectiles 4, cursor and wheel icons 4 |
| Flight | stage sub-banks of about 46: enemies 7 x 2 (14), boss 3-4 frames up to 32x32, bullets 4, pickups 5, background pieces 8, Petal Pod 2, Starbloom 2 |
| finale | about 30, built from hub, keys and flight pieces |

### 9.9 Leaderboards

The cart calls `lb_*` (so `leaderboard_test.cjs` lists it; 11). Boards: `main` (the castle total: the sum of the three
wing bests), `keys`, `watch`, `flight` (`lb_board(name)` accepts 1..16 chars of `[a-z0-9_-]`). Step 1 verifies that the
market backend and `leaderboard_test.cjs` accept several boards for one cart (A8, 15); if not, the cart uses `main` only
and the wing bests show locally. SELECT on WING SELECT opens the board for the highlighted wing. Submissions happen only
from the results screens, never during play.

## 10. Engine facts and budgets (measured)

### 10.1 Facts the design rests on

- **Beat clock** (3.3): from `@on_tick` at tick T, step 0 sounds in tick T; step k at T + k*tps, 0 mismatches over
  21,600 ticks including tempo-changing sections. `music_pos()` lags one tick, restarts per section, wraps at bars*16.
  A tune is `main` plus at most 4 sections (at most 40 unique bars) and at most 4,096 bytes of text
  (`console_music.inc:982`), with at most 16 `order` entries; `order` may repeat sections. The four songs are 1.5 to 2.0
  KB each; the five-section `castle` tune is the one near the byte cap, and if it passes it the hub splits into two tunes
  swapped with `music()` at a room flip. `music_cue` freezes main
  stepping; `music_pause` keeps the phase; `music_duck` and `music_lane` change volume only. The sequencer runs outside
  the cart budget (0 units a tick); a `music()` call costs about len/8 once.
- **Host jitter:** the web host runs a fixed 60 Hz accumulator with at most 4 ticks per rAF and drops the backlog after
  more than 8 ms of tick work (`web/console/app.js:1912-1971`); music and game slow together. Each tick's notes start at
  `ctx.currentTime + 12 ms` (`web/console/audio.js:142-150`). The native host queues audio per tick.
- **Input:** 8 bits (L, R, U, D, A, B, START, SELECT); `btnp` is a rising edge; no release native; opposite directions
  are impossible on physical pads and the touch d-pad; START+SELECT is the web host's menu chord.
- **Saves:** 64 int32 slots, saturating; per-cart isolation on web and native.
- **Apostrophe:** `text("'")` draws a 2-pixel tick; `textw("ROMI'S CASTLE")` is 51 at scale 1 and 102 at scale 2.
  Host-derived titles drop it (`format_title`: "Romis Castle"; IDE picker "ROMIS CASTLE"); the market index title is
  free text (sanitised to printable ASCII, at most 32 chars), and `catalog_upsert_cart` overwrites the launcher title
  with the market title once a market update is installed (`console_catalog.cpp:645-655`).
- **The id** `romis_castle` passes every rule: `is_safe_cart_name`, the market and saves slug regex
  `^[a-z][a-z0-9_-]{0,31}$`, the share `ID_RE`, and leaderboard names.
- **Load (compile) time:** HOMEFIRE 145 ms, MOSSKEEP 147 ms; a 400 KB bundle is unmeasured (A6).

### 10.2 Prototype costs (research probes, `ec_stat(1)`, views used)

| wing prototype | what it runs | units per tick |
|---|---|---|
| platformer, room view hoisted | 64x18-tile room, camera scroll, 21x18 visible tiles drawn, Romi with gravity and 4-corner collision, 12 walkers, HUD | 26,573 mean, 26,756 max |
| platformer, view taken per call | the same | 32,094 mean, 32,748 max |
| rhythm | 512-key chart in i32/u8 views, 4 lanes, 24 visible keys, flashes, judging, tune playing, a mash every 8 ticks | 6,951 mean, 9,319 max |
| defence, steady state | 20x15 grid, BFS every 120 ticks, 30 walkers, 15 towers x 30 walkers, 48 bolts, drawing | 65,515 mean, 123,270 max (the BFS tick) |
| defence, BFS every tick | the same | 121,622 mean, 135,449 max |
| defence, a BFS per walker | 30 BFS a tick | 1,765,618 mean: **over budget** (never do this) |
| shooter, 60-bullet pool full | 15 enemies with 8-way rings, 16 sparks, 120 + 240 collision pairs, parallax, sprites, HUD | 26,825 mean, 32,239 max |
| shooter, 120-bullet pool, 106 live on average | the same | 36,785 mean, 42,199 max |

One BFS over 300 cells costs about 57,000 units; the Watch's board is 80 cells (about 15,000). The design sizes sit
inside these prototypes: the hub draws 320 tiles with at most 6 entities; the Watch has at most 24 enemies and 20
builds; Flight pools 64 enemy bullets and 24 of Romi's.

### 10.3 Asserted budgets (every wing test, on its un-instrumented replay)

| measure | limit |
|---|---|
| `@entry` | ≤ 2,000,000 units |
| any tick (setup and fade ticks included) | ≤ 300,000 units |
| p99 per mode | ≤ 150,000 units |
| Watch at 2x | the same limits (two sim steps a tick) |

Why so far under 1M: on desktop node wasm a unit costs 15-30 ns (the platformer prototype 0.77 ms a tick, defence 0.93,
the shooter 0.81). A tick near 1M would take 15-30 ms, past the web loop's 8 ms cutoff, and the game would slow. The
R36S (Cortex-A35) speed per unit is unmeasured; nothing is raised before it is measured there.

## 11. The new-cart checklist

Every item comes from the UPDRAFT PR (#40, `git show --stat d74a0f4^1..d74a0f4`), at current line numbers. A diff of
the files that register older carts against UPDRAFT's set found no other list. `romis_castle` sorts to host index 10,
after `ridge_run`. Step 1 does items 1-19; later steps redo items 1 (re-bundle), 9 (re-pin), 18 and 19.

**Cart and test files.**
1. `console/carts/romis_castle/`: `main.ember` plus parts (9.1), `icon.bmp` 24x24 (`build_index` `validateBmp24x24`),
   exactly one `@on_tick\nfn tick() {`. Run `node tools/bundle_carts.cjs .` to write `console/carts/romis_castle.ember`,
   then `--check` (exit 1 on a stale bundle, 2 on a malformed directory).
2. `CMakeLists.txt:3073`: add `${CMAKE_CURRENT_SOURCE_DIR}/console/carts/romis_castle.ember` after updraft and before
   `launcher.ember` (:3074). The embedded order is the `ec_cart_name` order.
3. `console/tests/console_abi_test.cjs:218-221`: insert `'romis_castle'` before `'launcher'`, in the CMake position
   (:222 and :515 derive their counts from the list).
4. `console/tests/console_headless_test.cpp:6203-6206`: the same insert.
5. `console/tests/cart_files_test.cjs:150`: add `'romis_castle'`.
6. `console/tests/cart_bundle_test.cjs:50`: 16 to 17 shipped bundles.
7. `console/tests/cart_market_test.cjs:148`: 15 to 16.
8. `console/tests/docs_ui_test.cjs:391` and `:395`: add `'romis_castle.ember'`; 15 to 16 and the "fifteen" text.
9. `console/tests/docs_insert_fuzz_test.cjs`:
   - `:33`: add `'romis_castle.ember': { call: N, decl: M }` with values from one full narrowed run (no `callRefusal`,
     9.7);
   - `:98-101`: generalise the HOMEFIRE split to a per-cart worker table, HOMEFIRE 4 and `romis_castle` 8, so a pin
     re-run takes minutes rather than about 20.
10. `console/tests/leaderboard_test.cjs:449`: add `'romis_castle'` (the cart calls `lb_*`).

**Shell scripts.**
11. `console/linux/test_headless.sh:319`: `catalog=15` to 16.
12. `console/linux/test_live_run.sh`:
    - :112, :118, :167 and :245: `catalog=15` to 16;
    - :121: "all 15" to 16;
    - :123-137: add `#  10: romis_castle (2x Down, 2x Right, A)` and renumber 11-15;
    - :138: insert `romis_castle` into `CARTS` after `ridge_run`;
    - `INPUTS` (:139-155) is positional: keep the rows and append one for index 15,
      `"10:8,11:0,14:8,15:0,18:8,19:0,22:2,23:0,26:2,27:0,30:2,31:0,36:16,37:0"` (3x Down, 3x Right, A);
    - :157: add 15 to the loop; the PortMaster line :245 (`last_ember` idx=7) is unchanged.
13. `console/linux/test_qemu_aarch64.sh:255-262`: the pairs are keyed by name and their navigation moves one cell:
    steamworks `"10:8,11:0,14:8,15:0,18:2,19:0,22:2,23:0,26:2,27:0,32:16,33:0"`; sunward
    `"10:8,11:0,14:8,15:0,18:8,19:0,24:16,25:0"`; tidewatch takes the old updraft spec; updraft the old warmlings spec;
    warmlings the 3x Down, 3x Right spec above; add `romis_castle` with the old steamworks spec. (The check compares host
    and ARM FNVs and does not assert the target, so it would pass mislabelled; fix it anyway.)

**Docs, market and gate.**
14. `docs/guide/40-console/12-cart-market.md:36`: "All 15" to 16; add `romis_castle` to the list.
15. `tools/market/build_index.cjs:26`: add `romis_castle: { title: ..., tag: ..., summary: ... }` (title per 14.1).
16. `tools/check_console_web.sh`: a `wave2_romis_castle()` block per test file of 8 (modelled on `wave2_updraft`,
    :218-229), each added to `run_wave` at :308. Never run the script directly (rules above).
17. New: `console/tests/romis_castle_test.cjs`, the wing tests, and `console/tests/romis_castle_bots/` (8). The harness
    op slots are **54..57**.

**Rebuilt artifacts.**
18. Rebuild `web/console/ember_console.js` and `ember_console_js.js` (`tools/build_console_web.sh`, with emsdk) and
    re-stamp `console/web_module_inputs.txt` (`tools/console_inputs_hash.sh`). The committed bundle is a build input;
    the part files are not.
19. Regenerate `web/console/ide_docs_data.js` with `tools/embed_console_docs.cjs` after any `docs/guide` edit.
20. Step 6: a remix section in `docs/guide/40-console/00-ember-pocket.md` (like HOMEFIRE's section 13 and WARMLINGS'
    14): the save-slot map (32..53 free), the `WINGS_ON` switch, how to add a hub room (the hex-row format; the IDE
    tilemap `// @map NAME WxH tile=8` format fits 20x16), a song and chart, a night, a stage.
21. `TODO.md` and the ROADMAP section: progress at every step.

`ci.yml` has no cart list, and `golden.txt` pins only `last_ember`, `hello` and `homefire`.

## 12. Build steps

Six steps, strictly in order, in this one worktree. **Each step leaves the cart shippable:** it boots, saves, never
traps or softlocks, and every wing not built yet is shown sealed.

### 12.1 The switch values per step

| after step | `WINGS_ON` | `FINALE_ON` | what a player can finish |
|---|---|---|---|
| 1 | 0 | 0 | the opening rooms G0, G1, H0 and a save; the way on is sealed |
| 2 | 0 | 0 | the whole Castle, both bosses, the Castle Crest; three wing doors sealed; F1 "THE THRONE STILL SLEEPS"; "TO BE CONTINUED" |
| 3 | 1 | 0 | plus Glasskey Hall and the Key Crest |
| 4 | 3 | 0 | plus the Lantern Watch and the Watch Crest |
| 5 | 7 | 0 | plus Spire Flight and the Flight Crest |
| 6 | 7 | 1 | the finale and the ending |

A wing sealed by the fail-twice rule (8.10) keeps its bit cleared from then on; the steps after it go on.

### 12.2 The closing ritual of every step

1. `node tools/bundle_carts.cjs .` and `node tools/bundle_carts.cjs . --check`.
2. Record the bundle size against the checkpoint (9.2).
3. `DOCS_FUZZ_ONLY=romis_castle` narrowed fuzz run under `/usr/bin/time`; re-pin `call` and `decl`; apply the stop rule.
4. Rebuild both web modules and re-stamp `console/web_module_inputs.txt` (11, item 18); regenerate the docs bundle if a
   guide page changed (item 19).
5. Run every `romis_castle_*` test in default mode, then the step's wing test in full mode; record the numbers in 16.
6. Build and run the console ctests (`console_headless`, `console_abi`, the cart lists) and the scratch copy of the gate.
7. The wing's review (8.10); fix; a second review if the first found design problems.
8. Update `TODO.md` and the ROADMAP section; commit by path with a `romis_castle:`, `test:`, `console:` or `docs:`
   prefix and no trailers.

### 12.3 Step 1: the shared core, the hub skeleton, registration

- **Build:** the shared core (9.3), the input layer, the save layout, Romi's shared bank (all 16 frames), the title,
  intro, options, wing select (three sealed cards), the title and castle tunes, SFX, the scoreboard copy; the hub engine
  at its final physics (2.3: run, jump, coyote time, buffer, corner nudge, sparkle; abilities exist in code but are not
  yet granted), rooms G0, G1 and H0, H0's save lantern, the pause menu and map for those rooms. The way on from H0 is a
  sealed arch.
- **Register everywhere:** checklist items 1-19 (the fuzz split and pin included).
- **Verify:** A6 (compile time and `@entry` of the bundle; QEMU aarch64 loads it), A7 (one wasm2js spot check of a view
  loop on `ember_console_js.js`), A8 (several boards accepted), the in-cart apostrophe.
- **Tests:** `romis_castle_test.cjs` (8.3) and the harness `romis_castle_bots/lib.cjs` (8.2), with the mash control.
- **Done when:** the closing ritual passes; size ≤ 130 KB.

### 12.4 Step 2: the Castle

- **Build:** all 28 rooms (2.2), tiles and zones with palettes, the 7 enemies (2.5), Flutter, Glide, Dash and Hover and
  their shrines, the Cobwarden and Bellmaw (2.6), hearts, motes, chalk, sockets, the 5 lanterns, the map scroll, the
  wing doors (sealed), the F1 gate (sleeping), the Castle Crest.
- **Tests:** `romis_castle_hub_test.cjs` (8.4) with its controls and sweep; the shared mash control now asserts the
  Flutter shrine is not reached.
- **Review:** the Castle review (8.10).
- **Done when:** the closing ritual passes; size ≤ 210 KB.

### 12.5 Step 3: Glasskey Hall (`WINGS_ON = 1`)

- **Build:** the wing menu (song list, SWAP, OFFSET with its metronome), the play screen (3.1), judgement, harmony,
  glass and holds (3.3, 3.4), the four songs and their charts (3.5, 3.6), results and stars, the Key Crest, the `keys`
  board.
- **Verify first:** that each song, played once from `music_stop()` + `music()`, sounds its last step where the chart
  ends (A3), and the restart-on-reload behaviour (A2), before charting.
- **Tests:** `romis_castle_keys_test.cjs` (8.5); the hub route now enters Glasskey Hall through its door and returns.
- **Done when:** the closing ritual and the Glasskey review pass; size ≤ 265 KB.

### 12.6 Step 4: the Lantern Watch (`WINGS_ON = 3`)

- **Build:** the three maps, Dusk/Night/Dawn, the cursor and wheel, the 8 builds with upgrades, the 6 enemies, the
  BFS field and the placement refusal, the 10 night scripts with the asserted inequalities, stars, perks, REBUILD LAST,
  2x speed, the Watch Crest, the `watch` board.
- **Tests:** `romis_castle_watch_test.cjs` (8.6).
- **Done when:** the closing ritual and the Watch review pass; size ≤ 335 KB.

### 12.7 Step 5: Spire Flight (`WINGS_ON = 7`)

- **Build:** flight controls, autofire and the Starbloom, the parallax towers, the three stage scripts, the power-ups,
  the three bosses, checkpoints and continues, the boss timeout, stars and scores, the Flight Crest, the `flight` board.
- **Verify first:** A5 (`light(100)` cost with the backlight at 40).
- **Tests:** `romis_castle_flight_test.cjs` (8.7).
- **Done when:** the closing ritual and the Flight review pass; size ≤ 410 KB.

### 12.8 Step 6: the finale, ending, polish and docs (`FINALE_ON = 1`)

- **Build:** F2 and the Gloam's three phases plus the platformer-only fallback (6.2, 6.3), the ending and credits with
  stats, the 100% line, the 63-star title total, the final icon, polish passes on art and sound.
- **Tests:** `romis_castle_finale_test.cjs` (8.8), the 8 `WINGS_ON` masks, the full campaign in full mode; every wing
  test re-run in full mode.
- **Docs:** the remix section (11, item 20), the market summary, `TODO.md` ticked and the ROADMAP section closed.
- **Done when:** the closing ritual passes; size ≤ 450 KB; the last originality and pronoun sweep is clean.

## 13. Risks and mitigations

1. **The cart is about twice HOMEFIRE.** Mitigation: per-wing parts and budgets (9.1), checkpoints and the cut list
   (9.2), a wing sealed rather than flattened (8.10).
2. **Docs Insert fuzz time.** The cost is superlinear and content-dependent, local numbers were taken at load 7-9, and
   the CI projection assumes about 4 hosted cores near local speed. Every cart edit invalidates the pin, so each step
   needs a narrowed re-run (minutes with 8 workers). Mitigation: the stop rule (9.2); the split lands in step 1.
3. **Fuzz pin style trap.** A second construct kind fails the pin. Mitigation: the lint in 8.3 catches it before the
   fuzz does.
4. **Rhythm sync on real hosts.** Audible latency cannot be measured headless and differs per host. Mitigation: the
   OFFSET option (±12), GOOD ±6, no per-key sounds (7.2), the clock equality test (8.5). Real-device feel is checked by
   the user (14.2).
5. **Hardware chords.** A chart or bot that needs LEFT+RIGHT would pass on a keyboard and fail on a pad. Mitigation:
   orthogonal lanes (3.2), the bot hardware model (8.2), R8 for diagonal slips.
6. **Real time against the unit budget.** 1M units is 15-30 ms on desktop wasm, and the R36S is unmeasured.
   Mitigation: p99 ≤ 150k and max ≤ 300k (10.3); no limit raised before an R36S measurement.
7. **Setup cost.** A wing set up inside `@on_tick` has 1M units. Mitigation: the fade-spread setup and the 300k tick
   cap (9.4); `@entry` ≤ 2M.
8. **Shared resources.** 64 sprite slots (banks per wing), one global namespace across about 39 parts (prefixes, 9.1),
   64 save slots (9.6 leaves 22 free for remixers and 7 reserved), 32 KB of strings per function.
9. **Merge conflicts with unmerged branches.** `feat/steamworks-followups` and `feat/steamworks-more-levels` edit
   `check_console_web.sh` near :192, the steamworks pin in `docs_insert_fuzz_test.cjs:30`, `build_index.cjs`, the web
   modules and `web_module_inputs.txt`; `feat/glacier-more-levels` edits `check_console_web.sh` :192. The web modules
   and the input stamp conflict on every merge: rebuild and re-stamp after each merge of master.
10. **The launcher grid.** 16 carts fill the 4x4 launcher grid exactly; with the web CART MARKET tile there are 17, which
    scrolls. Unprobed; step 1 checks the web launcher page by hand once (screenshots), since `test_live_run.sh` covers
    the headless case only.
11. **The title outside the cart** loses its apostrophe (10.1). Mitigation: none without a host change; see 14.1.
12. **Finale coupling.** The finale reuses all three wing engines, so it is built last; the `WINGS_ON` fallback covers a
    sealed wing.
13. **Not verified here:** per-cart frame cost on the native aarch64 build; music records under `music_queue` chains
    (the Watch uses `music_queue` between Dusk and Night; nothing is judged there).

## 14. Decisions for the user (each has a default; work proceeds on the default unless told otherwise)

1. **The title outside the cart.** The launcher shows "Romis Castle" and the IDE picker "ROMIS CASTLE" (derived from the
   id; fixing that is a host change, outside this plan's rules). **Default:** the market index title is "Romi's
   Castle"; once a market update is installed, the launcher shows "Romi's Castle" too. The alternative is "Romis Castle"
   everywhere outside the cart. A host-side title override for shipped carts would be a separate TODO item if wanted.
2. **Rhythm lane mapping.** **Default:** LEFT, DOWN, B, A, with SWAP for keyboards. Real-device feel (R36S, phone
   touch) is a user check after step 3.
3. **Scope.** **Default:** the full design at a 400 KB target and 450 KB ceiling, with the cut list of 9.2. The
   trimmed alternative is 22 rooms, 8 nights and 2 shooter stages, near 350 KB.
4. **Defence economy.** **Default:** a fresh board and budget each night, REBUILD LAST, and star-bought perks. The
   alternative, a persistent board per map, would need about 16 save slots and couple the nights in the tests.
5. **Shooter B.** **Default:** a Starbloom bomb that does nothing to bosses, with the hitbox always shown; no focus mode.
6. **Names.** **Default:** the wings Glasskey Hall, The Lantern Watch and Spire Flight; the villain the Gloam; the bosses
   the Cobwarden, Bellmaw, the Weathercock, the Kitebinder, the Grey Lamplighter and the Hollow Ram; Romi's look (amber
   hair, poppy-red tunic, glass wings in TIDE and FROST).
7. **Leaderboards.** **Default:** four boards (`main`, `keys`, `watch`, `flight`) if step 1 shows the backend accepts
   them, else `main` only.

## 15. Assumptions still to verify, and in which step

| id | assumption | status / step |
|---|---|---|
| A1 | inactive wings cost nothing | **resolved** by the research probe: dispatch to functions (9.4) |
| A2 | hot reload mid-song keeps the phase | **sidestepped**: a song restarts on `@on_reload` (3.3); pause keeps the phase (code read; tested in step 3) |
| A3 | the cap on `order` entries; a song played once ends cleanly | **cap resolved**: `kMaxTuneOrder = 16` (`console_internal.hpp:25`), the longest order uses 6; the clean end is the cart's own `music_stop()` at the last step, tested in step 3 |
| A4 | OFFSET ±12 covers native audio latency | the web side is bounded by the code; native needs a device; user check after step 3 |
| A5 | `light(100)` on every bullet with the backlight at 40 has no cost cliff, and the light plane survives `cls` | step 5, first |
| A6 | a 400-450 KB bundle compiles in good time, fits `@entry`, embeds in the web modules and loads under QEMU aarch64 | step 1 with a padded scratch bundle; re-checked every step |
| A7 | slice views are not slow on the wasm2js module | step 1, one spot check (no `bench.cjs` exists in this tree; a scratch driver on `ember_console_js.js`) |
| A8 | several leaderboard boards per cart | step 1 |
| A9 | fuzz scaling | **measured** (exponent about 1.7-2.3); re-measured at every step (9.2) |

## 16. Results (filled in at each step)

### Step 1
(not started)

### Step 2
(not started)

### Step 3
(not started)

### Step 4
(not started)

### Step 5
(not started)

### Step 6
(not started)
