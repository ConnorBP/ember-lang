# plan_CART3_WARMLINGS: WARMLINGS (a swap-and-merge puzzle cart with friends who live on the board) for Ember Pocket

Status: implementation spec, 2026-12-11. This document is **the contract** for the third Ember Pocket game cart.
It builds on `docs/planning/plan_RETRO_CONSOLE.md` (**RC** below) and follows the shape of
`docs/planning/plan_CART2_LIFESIM.md` (**CART2** below; "CART2 2.12" means section 2.12 of that plan). Plain
numbers such as "2.9" mean sections of this plan. Every RC and CART2 rule about carts stays in force unless a
section here changes it.

**The request.** The user asked for a third cart: "a Bejewled / candy crush merging game but on retro console with
a cute unique ember theme. Put a focus on prize awards, maybe cute characters or something. Really gamify it."
It must be original: genre mechanics only (swap to match, cascades, merging), never the names, characters, art,
sounds, level layouts, special-piece names or UI of Bejeweled, Candy Crush or any other game (1.3).

Paths written `$SCRATCH/...` are the author's local scratch folder, which is not in the repository. Repo root
(`REPO/` below): the root of this repository. **HARD RULE: never run `arch -x86_64` or any x86_64 binary.**

**Rules for every wave (binding).** Work only in the cart's own worktree on branch `p4/cart3`. Commit small, as
each piece finishes; stage by path; never stage `.claude/`; never `git stash`. Never rebuild or commit
`web/console/ember_console.js` or `web/console/ember_console_js.js` (they are rebuilt once, at landing). Test the
cart source by feeding it to copies of the committed modules from node (6.1). No page checks (`sprite_check`,
`music_check`, `phone_check`, `files_check`, `page_check`) and no Browser pane: they run at landing. The cart joins
the embedded list only at landing, in a commit of its own (7).

**Evidence (read-only; it may vanish on a reboot, so every number that matters is copied into this plan).**
`P = $SCRATCH/p4_cart3/proto`:

- `P/proto.tmpl.ember` and `P/gen.py` (`python3 -I gen.py proto.tmpl.ember out.ember NAME=VALUE ...` expands the
  zero arrays and replaces pinned `const` lines); `P/proto.ember` (the playable prototype), `P/proto_bot.ember`
  (`BOT_TRACE = 1`), `P/proto_dead.ember` (`BOT_TRACE = 1`, `DEAD_EVERY = 5`), `P/proto_n7.ember` (7x7 of 14 px),
  `P/proto_fall.ember` (`RISE = 0`).
- `P/ep.cjs` (loads a module the RC 2.15 way, PNG writer), `P/run.cjs` (scripted input and frames), `P/bot.cjs`
  (the external bot, 6.2), `P/bench.cjs` (compile and swap times), `P/sheet.py` (contact sheets),
  `P/probe/*.ember` (unit-cost probes), `P/saves/saveprobe.ember` and `P/saves/saveprobe.cjs` (2.6), `P/soak.txt`.
- Frames in `$SCRATCH/p4_cart3/renders/`: `p0/f00120.png` (the opening board), `bot_sheet.png` (eight frames of bot
  play: callouts, specials, friends growing and glowing, pops), `compare_sizes.png` (8x8 of 12 px, 7x7 of 14 px and
  classic falling, the same seed and tick).

**Measured on the prototype** (copies of the committed modules from `b988627`; node 26.5.0 and 20.18.1 on arm64;
the machine was shared, so each timing row gives the 1-minute load average; unit counts are exact):

| What | Result |
|---|---|
| Compile records | none on either module (the diag text is empty; no warnings) |
| Compiled size | prototype 4,648 code ops, 901 literal bytes (LAST EMBER 3,692 / 3,250, HOMEFIRE 32,626 / 19,488 for scale) |
| Compile, warm minimum of 5, FORCE_COLD load / identical hot swap (load 5.8 to 6.5) | node 26 wasm EH 14.0 / 10.1 ms; node 26 wasm2js 46.5 / 37.7; node 20 wasm EH 24.1 / 24.2; node 20 wasm2js 72.4 / 51.6. Same runs: LAST EMBER 16.5 / 8.5, 42.1 / 34.1, 31.6 / 20.0, 72.0 / 48.6; HOMEFIRE 61.8 / 61.1, 207.8 / 192.1, 165.5 / 156.5, 324.1 / 284.1 |
| `@entry` | 19,276 units (sprites, the board fill and the first move scan) |
| Units per tick, bot play, 36,000 ticks (10 min), 603 moves, 51 of them swaps with no match (load 9.4) | mean 22,603; peak 104,013 on a settle tick (a long cascade plus the move scan); every other tick at most 71,053 |
| Same with a dead board forced every 5th move (109 stirs) | mean 22,421; peak 139,422 (the full move scan of a dead board); other ticks at most 71,959 |
| Units per tick, no input (a settled board) | 15,553 after the draw-loop rule of 5.4 (21,176 before it) |
| ms per tick under the bot, mean / worst | node 26 wasm EH 0.33-0.36 / 4-8 (load 6.4-9.4); node 26 wasm2js 1.48-1.51 / 15-37 (load 6.3); node 20 wasm EH 0.55 / 7 (load 6.5); node 20 wasm2js 6.17 / 38 (load 6.5) |
| Reference, same machine, wasm2js (load 7.9 to 20) | HOMEFIRE `home`: node 20 4.86 ms per tick, node 26 1.68; LAST EMBER `std`: node 20 2.70, node 26 0.86. Node 20 wasm2js runs about 3-4x node 26 on every cart; CART2 2.12's ms rows were measured on node 26 |
| Unit costs (probes) | a loop iteration about 12 units; a `u8[64]` read about 11; an `spr` call about 25 plus pixels / 16; a `rect` about 33; `cls` 1,447; a call about 7 plus the callee's whole static body (a never-taken 6-statement branch in the callee added 47 units per call) |
| Determinism | two runs with the same seed and input give the same frame hashes every 6,000 ticks and the same score sequence; wasm EH and wasm2js give identical hashes (the dead-board run: `55560720` at 6,000, `43211f01` at 12,000 on both) |
| Bot invariants | 0 failures in 72,000 ticks: no standing run after a settle, the cart's hint is always a legal swap, every settled board has a move, a stir happens only on a board with no move (all 109), a swap with no match leaves the board and the score unchanged (all 101) |
| Saves (2.6) | the planned layout uses slots 0..53 and 63; every word is in 0..2^31-1; a full write of the main block costs 2,251 units, of the suspended board 7,495; `save(s, 2^31)` stores 2147483647, `save(s, -5)` stores -5, `save(64, v)` is ignored and `load(64)` is 0; a one-bit change in either block fails that block's checksum only; identical on both modules |

---

## 0. Contents

1. Overview: what ships, choosing the concept, originality, decisions
2. Pinned interfaces: the cart id, cell encoding, board rules, the bot channel and test hooks, the board PRNG, the
   save layout, tunable constants, cart limits
3. The game: fiction, the board, specials, friends, blockers, the prize loop with numbers, levels and goals
4. Screens and controls (d-pad and touch)
5. Art, sound, code structure and performance rules
6. Tests
7. Waves and the landing commit
8. Risks and mitigations
9. Decisions for the user
10. Deferred
11. Results (filled in at each wave)

---

## 1. Overview

### 1.1 What ships

**WARMLINGS** (`console/carts/warmlings.ember`; cart id and page key `warmlings`; title `WARMLINGS`): an original
swap-and-merge puzzle game. On the coldest night of the year the warmlings, tiny ember critters, have gone to sleep in
the sooty hearths of Cinder Close. Swap treats to make lines of three, watch them pop and the rest drift **up** in the
heat while new treats bubble up from the hearth, and feed the friends who live on the board: a friend who is caught
in a match eats it and grows, Tiny to Plump to Glowing, and a Glowing friend fires its own trick. Light every house
on the lane, wake new friends at the Sleepovers, open play-warmed Parcels, fill an album of keepsakes (three
duplicates merge into a shiny one), and grow each friend's hearts until the Lantern Night Parade.

No new natives, no core change, no page change. One cart file, one test file, one guide section, and the landing
commit of 7.

### 1.2 Choosing the concept

Three concepts were judged for fun on a handheld, originality, cuteness, the strength of the prize loop, and fit to
160x144 and a d-pad:

| | WARMLINGS (characters first) | CINDERPOP (reward loop first) | CRACKLE HOLLOW (mechanic twist) |
|---|---|---|---|
| Core twist | friends live on the board and grow by eating matches; tricks fire where they stand | gravity reversed: heat rises, soot sinks; an upward Bellows, a climbing Sky Lantern, a melting Potbelly | a heat layer under the pieces, spread by wind; wildfire waves |
| Fun on a handheld | high: every match can feed a friend, so where they stand is the strategy | high: the updraft makes "match high or low" a new choice | medium: deep, but a second hidden layer per cell is hard to read in 12 px cells |
| Cute | highest: six named friends, three sizes each, a Sleepover per street | medium: a cast beside the board | low: the cast is mostly UI |
| Prize loop | hearts, Cuddle Time, Star of the Night, Parcels, a wish list | strongest: play-warmed boxes, an album with duplicate-to-shiny merges, pity, nights not days, banked streaks | boxes, keepsakes, letters |
| Risk | dressing up friends before a level sits near a known friends-with-outfits game | two currencies plus a tier track is heavy for one cart | readability |

**Base: WARMLINGS.** It answers "cute characters" and "merging" most directly. **Grafted from CINDERPOP:** the
updraft (pieces rise; decision 9.2), its three specials (BELLOWS, POTBELLY, SKY LANTERN), play-warmed Parcels, the
keepsake album with duplicate merges, pity, nights instead of days, and the banked streak. **Grafted from CRACKLE
HOLLOW:** leftover moves paid off the board, and the SELECT hint. **Dropped:** the outfit wardrobe and picking
favourites before a level (too near a known game, 1.3), the heat layer (readability), and the second currency and
the 40-tier track (one currency is enough for one cart).

### 1.3 Originality constraint (binding; checked at every wave's done-when and again at landing)

WARMLINGS uses genre mechanics only: swapping neighbours to make lines of three or more, cascades, special pieces
made by longer matches, blockers, move limits, goals and a star-style rating. Not allowed anywhere in the cart, its
comments, the guide section, test names or commit text:

- the names or marks Candy, Crush, Bejeweled (and "Bejewled"), King, PopCap, Saga, Sugar, Tiffi, Odus, Yeti;
  special-piece names of those games (striped, wrapped, color bomb, colour bomb, hypercube, flame gem, star gem,
  supernova, jelly, licorice, frosting) and their callouts (sweet, tasty, delicious, divine, excellent, awesome,
  spectacular, extraordinary, unbelievable);
- a winding level path, lives or energy, a timer that gates play, a "buy more moves" offer when a level is lost,
  board specials fired by leftover moves at the end of a level, friends picked before a level, outfits that change a
  friend's power;
- copied art, sounds or level layouts from any game.

**Known neighbours, and the rules that keep WARMLINGS apart from them (binding):**

- *Friends that grow by being fed and then fire* resemble the frog of Candy Crush Saga. Pinned: no friend's trick is
  a 3x3 clear around itself; friends are never picked up and placed; a friend never changes kind. What is ours:
  three visible sizes, firing in place on their own, and a named cast with voices. Also pinned: no friend's trick
  creates a special piece (a trick of the Saga games' friends does); specials come only from the player's merges.
- *Pieces that rise, with new ones entering from below* is the soda level of Candy Crush Soda Saga. Ours: the whole
  board, themed as heat, with the hearth strip, a BELLOWS that blows upward and soot that sinks against the draft.
  Never tint the rising area purple and never draw a liquid surface line.
- *A piece that climbs one row each move* is Bejeweled 3's Butterflies mode. Pinned: a SKY LANTERN only ever exists
  because the player made it; reaching the top is always a reward; nothing waits at the top and no loss is tied to a
  climbing piece; the lantern is never drawn with wings; Lulu, the moth friend, never gets a climbing rule.
- *Boosters bought with a soft currency* are everywhere. Ours (3.6) are built on this cart's own systems: POKER (a
  one-cell tool, in nearly every match-3), WARM MILK, KETTLE and MATCHSTICK.
- *Lantern-lit maps with colour-charged heroines* exist ("Lantern Alley: Match 3"), hence the lane is called Cinder
  Close. Nothing is drawn as a dark fuzzy ball with large white eyes (the soot sprites of Studio Ghibli films): Puff
  is a smoke puff, kindlings are grey bundles, soot clumps are ash.

Required: our own fiction and names (WARMLINGS, Cinder Close and its four streets, the six friends of 3.4, treats,
BELLOWS, POTBELLY, SKY LANTERN, Glints, Buttons, Parcels, Cuddle Time, Star of the Night, the Sleepover, the Wish
List, Hearth Night, the Lantern Night Parade, the callouts COSY, SNUG, CRACKLING, ROARING and HEARTWARMING), the
friends who live on the board, a side-on lane of houses instead of a path, and no lives.

The gate (wave done-when): `grep -niwE 'candy|crush|bejewell?ed|bejewled|popcap|saga|sugar|tiffi|odus|striped|wrapped|hypercube|supernova|jelly|licorice|frosting|delicious|divine|tasty|excellent|awesome|spectacular|extraordinary|unbelievable'`
over the cart, the guide section and the test file prints nothing; `grep -niE 'colou?r bomb|flame gem|star gem'`
prints nothing. `KING`, `SWEET` and `YETI` are checked by eye (English words a comment might use innocently).

### 1.4 Decisions (one line of why each)

| Topic | Decision | Why |
|---|---|---|
| Name and id | WARMLINGS, stem `warmlings` (pinned, 2.1) | names the cast; no game of that name was found (the nearest, "Warlings", is a different kind of game); the stem becomes the page's key, so it never changes |
| Board | 8x8 cells of 12 px, 96x96 at (4, 24) | the genre's usual size; 12 px holds a 10x10 treat with a 1 px gap; proven in the prototype frames |
| Gravity | the updraft: pieces rise and new ones bubble up from the hearth at the bottom (decision 9.2) | heat rises: on theme, and it gives the specials their meaning (a Bellows blows up, a Sky Lantern climbs) |
| Friends | live on the board as pieces of their favourite treat; eat matches to grow; never popped | the request's "cute characters" and "merging" in one rule |
| Moves | a move limit per house, no lives, no energy, no timers | a loss costs only a streak tier; the console has no clock |
| Prize spine | Glints per house, hearts per friend, play-warmed Parcels, a keepsake album with shiny merges, one currency (Buttons) | many small prizes every minute, a collection over weeks, and no clock needed |
| Randomness | the board uses its own PRNG seeded at a house start; cosmetics use `rnd()` | a suspended board resumes exactly; reloading cannot reroll a prize |
| Saves | main block 0..25 with its checksum in 63; a suspended board in 26..53 with its own magic and checksum; 54..62 free for remixes | a damaged suspend never costs the main save (measured, 2.6) |
| Natives | none added | the prototype needs nothing new |
| Size | far below HOMEFIRE: at most 20,000 ops and 20,000 literal bytes at the end of wave 3 (2.8) | the user's limit; the prototype's core loop is 4,648 ops |

---

## 2. Pinned interfaces

### 2.1 The cart

- File `console/carts/warmlings.ember`; the stem `warmlings` is the cart id, the saves key
  (`ember-pocket:v1:saves:warmlings`) and the prefs value. **Never rename it** after its first commit: a rename
  orphans every player's saves.
- At landing it is appended to the embedded list as index 3 (after `homefire`), so the indices of the shipped
  carts do not change.
- ASCII, LF line endings, canonical sprite blocks (CART2 4.G.6; `ide_sprite_test` gates every `.ember` in
  `console/carts/` as soon as the file lands), `// @tune` blocks written as the Music panel writes them.

### 2.2 Cell encoding (pinned between the cart and its tests)

Two `u8[64]` arrays, index `c = y * 8 + x`, row 0 at the top (the ceiling the pieces rise to):

- `bd[c]`, the piece: bits 0-2 kind (0 empty, 1 SPARK, 2 COALNUT, 3 TWIG, 4 PUFFBALL, 5 GLASSBEAD, 6 TOASTIE,
  7 a non-treat), bits 3-4 for kinds 1..6 the special (0 none, 1 BELLOWS, 2 POTBELLY, 3 SKY LANTERN) and for kind 7
  what it is (0 a kindling, 1 the Sleepover friend, 2 a sinking soot clump), bits 5-6 for kinds 1..6 the friend size
  (0 a plain treat, 1 Tiny, 2 Plump, 3 Glowing; a friend is never a special). A friend is a piece whose kind is its
  favourite treat, so there is at most one friend of each kind and the kind names the friend (3.4). The Sleepover
  friend's name comes from the house data.
- `ly[c]`, the cell: bits 0-1 soot layers (0..2), bits 2-3 frost (0 none, 1 frost, 2 thick frost), bit 4 hole (not
  part of the board), bit 5 a kindling's or the Sleepover friend's warmth (0 grey, 1 rosy; one more step wakes it),
  bits 6-7 reserved (always 0, so a trace row stays below 2^63).

A piece is **matchable** when its kind is 1..6 (friends and specials match as their kind; frost does not stop a
match). It is **movable** (it can be swapped and it rises) when it is matchable and its cell has no frost. Kindlings,
the Sleepover friend, frozen pieces and holes are **fixed**: the updraft passes them (2.3). A soot clump is not
matchable and not movable; it sinks one row at the end of every move (3.5).

**Save code of a cell** (2.6; 10 bits): a 6-bit piece code + soot layers x64 + frost x256. Piece code: 0 empty;
1..24 a treat, `(kind - 1) * 4 + special + 1`; 25..42 a friend, `24 + (kind - 1) * 3 + size`; 43 and 44 a kindling
grey and rosy; 45 and 46 the Sleepover friend grey and rosy; 47 a soot clump; 48..63 unused. Holes are rebuilt from
the house data.

### 2.3 Board rules (pinned; the prototype implements every rule except frost, holes and sleepers)

1. **Swap.** The cursor's piece and a 4-neighbour swap when both are movable. If neither ends in a run of 3+ of
   one matchable kind, they swap back and no move is spent.
2. **Runs.** Every horizontal and vertical run of 3+ is found at once; a cell in a row run and a column run is
   *crossed*.
3. **Specials form** on one cell of the run, chosen in this order: a crossed plain cell, the swapped cell, the run's
   middle, the first plain cell. A run of 5+ makes a SKY LANTERN; else a crossed run makes a POTBELLY; else a run of
   4 makes a BELLOWS. The new special keeps the run's kind. A friend never becomes a special.
4. **Friends eat.** A friend in a run, or next to a run (4-neighbour), grows one size (one per resolve step,
   however many runs reach it). A friend
   that would grow past Glowing fires its trick (3.4) where it stands, gains 10 heart points, and returns to Tiny.
   Nothing ever pops a friend.
5. **Specials fire** when a run or a blast reaches them, until none is left (at most 8 passes): BELLOWS blasts its
   column from itself up to the ceiling; POTBELLY melts its 3x3 into its own kind (plain, movable, unmarked pieces
   only; nothing pops) and scrubs one soot layer there; SKY LANTERN blasts every matchable piece of its kind at or
   below its row.
6. **Pop.** Every marked cell that is not a friend is emptied; each popped or blasted cell scrubs one soot layer;
   a kindling or the Sleepover friend next to a run (4-neighbour) or to a blast warms one step per resolve step; a
   frozen piece in a run or a blast thaws one step (thick frost becomes frost, frost becomes none; the piece stays);
   a soot clump in or next to a run or a blast is scrubbed away (it scores as soot).
7. **Rise.** In each column, the non-fixed pieces move to the highest free non-fixed cells in order; new pieces
   fill the cells left at the bottom and enter from below the board. A woken kindling floats off the top with a
   heart; the woken Sleepover friend becomes a Tiny friend in its cell (3.5).
8. **Cascade.** Steps 2-7 repeat while runs exist; each repeat is one link of the chain.
9. **End of the move.** Once, after the cascade: every SKY LANTERN on the top row lifts off (it fires, and the chain
   continues), else every SKY LANTERN climbs one row (it swaps with the piece above when that piece is movable and
   not a lantern); then every soot clump sinks one row (it swaps with the piece below when that piece is movable; on
   the bottom row it stays). Then the move scan runs.
10. **No move.** If no swap makes a run, the board **stirs**: one shuffle of the movable pieces per tick until there
    is no standing run and at least one move; the stir re-places the movable pieces cell by cell, skipping any piece that would complete a run, so the first try nearly always works; if a refill is still needed it replaces plain treats only (friends, specials and fixed cells stay, and a bot check proves it).

### 2.4 Bot channel and test hooks (pinned lines; the tests patch them the way `patchPinned` in `console/tests/console_abi_test.cjs` does)

Each pinned line occurs once, alone on its line, near the top of the cart:

| Line (shipped value) | Test value | Effect |
|---|---|---|
| `const BOT_TRACE: i64 = 0;` | `1` | the trace protocol below |
| `const DEAD_EVERY: i64 = 0;` | `5` | every 5th move the settled board is replaced by the dead pattern `kind = (x + 2y) % 5 + 1` (no standing run, no move), so the stir runs |
| `const START_HOUSE: i64 = 0;` | `0..39` | a new game starts at that house with every earlier house cleared (1 Glint each) |
| `const ANIM: i64 = 1;` | `1` | durations are multiplied by `ANIM` (kept at 1 by the tests; a remixer can slow the board) |

**Trace protocol** (`trace` and `tracen` lines in the console log, read through `_ec_log_ptr` and `_ec_log_len`,
which both committed modules export; the test calls `_ec_log_clear` after every tick, because the log holds
8,192 bytes):

- After every settle: `S`, score, moves left, goal 1 left, goal 2 left, 8 piece rows, 8 cell rows, cursor
  (`x + 8 * y`), hint (`a * 64 + b`, or -1): 23 lines. A piece row is `sum(bd[c] * 128^x)`; a cell row is
  `sum(ly[c] * 256^x)`. Rows pass 2^53, so the JS side parses them with `BigInt` (the prototype's bot does).
- Before a stir: `R` and the same 22 lines for the dead board.
- At the end of a house: `E`, won (1 or 0), Glints, score, Buttons earned, moves left, house (0 to 9).
- When a Parcel opens: `P`, wrap (1..4), Buttons, keepsake (0..35, or -1), shiny made (0 or 1).

### 2.5 Board PRNG

`g_rng` (31 bits) drives every board decision (fills, refills, stirs, Curl's random picks). At a house start it is
seeded from `rnd(2147483647)`; it is saved in the suspended board. Cosmetics (sparks, shake, chatter) use `rnd()`.
Parcel contents use a separate roll seeded from the night counter and the Parcel's serial (2.6), so a reload cannot
change what is inside.

### 2.6 Save layout, version 1 (pinned)

Every slot holds a non-negative value below 2^31. One field group per slot; no field crosses a slot.

| Slot | Content |
|---|---|
| 0 | `WL_MAGIC + WL_VERSION` (`WL_MAGIC` = 1464598528) |
| 1 | houses cleared (6 bits) + befriended friends (6 bits) x64 + tutorial step (4) x4096 + music volume (4) x65536 + flags (8) x1048576 |
| 2..4 | Glints: 15 houses per slot, 2 bits each (0 = not cleared) |
| 5 | Buttons (0..999,999) |
| 6 | Hearth Night best score |
| 7..12 | friends 1..6: heart points (12 bits) + Stars of the Night (8) x4096 + lifetime tricks (10) x1048576 |
| 13..18 | album pages 1..6: owned (6 bits) + shiny (6) x64 + duplicates (6 x 2 bits) x4096 |
| 19 | the mantel: 3 Parcels x (wrap 3 bits: 0 empty, 1 paper, 2 string, 3 ribbon, 4 star; + warmth 7 bits), 10 bits each, the front one at bit 0 |
| 20 | Wish List: 3 x (wish id 5 bits + progress 4 bits) |
| 21 | night counter (12 bits) + houses since the night began (3) x4096 + candles (3) x32768 + pity (3) x262144 + streak (4) x2097152 |
| 22 | boosters: 4 kinds x 5 bits |
| 23 | lane decorations owned (8 bits) + shown (8) x256 |
| 24 | lifetime matches |
| 25 | best chain (5 bits) + Parcel serial (20) x32 |
| 26 | `SB_MAGIC` (1397882881) while a board is suspended, else 0 |
| 27 | house (6 bits) + moves left (6) x64 + score (19) x4096 |
| 28 | goal progress: 2 x 12 bits |
| 29 | `g_rng` |
| 30 | this house's tricks per friend: 6 x 4 bits |
| 31..52 | the 64 cells, 3 per slot, 10 bits each: the save code of 2.2 (piece code 6 bits + soot 2 + frost 2) |
| 53 | checksum of slots 26..52 |
| 54..62 | free for remixes (never written by WARMLINGS) |
| 63 | checksum of slots 0..25 |

Checksum: `c = (c * 31 + w[i]) & 2147483647` over the block (CART2 2.9). On load: a bad slot 0 or 63 starts a new game
(trace `save: not readable, starting new`); a bad suspend block is ignored (trace `save: suspended board not
readable`) and the house starts fresh. Writes go only on events (a house ends, a Parcel opens, a purchase, a wish
done, leaving a screen), and only words that changed; the suspended board is written after every settle (7,495
units) and cleared when the house ends.

### 2.7 Tunable constants (top of the cart, `const`, so a hot swap applies them)

| Name | Default | Meaning |
|---|---|---|
| `KINDS_EARLY`, `KINDS_LATE` | 5, 6 | treat kinds in streets 1-2 and 3-4 |
| `SWAP_T`, `POP_T`, `RISE_MAX` | 6, 12, 6 | swap ticks, pop ticks, top rise speed (px per tick; it starts at 1 and gains 1 per tick) |
| `STIR_TRIES` | 6 | shuffles before a refill |
| `HINT_IDLE` | 600 | ticks without input before the hint wiggles (0 turns it off) |
| `PTS_POP`, `PTS_SPECIAL`, `PTS_GROW`, `PTS_TRICK`, `PTS_WAKE`, `PTS_SOOT`, `PTS_HUG` | 10, 60, 30, 150, 200, 20, 100 | score; a pop scores `PTS_POP * min(link, 6)` (one lucky cascade cannot decide a house; each SCORE target sits near the random bot's 25th percentile for the house's moves) |
| `LV_GLINT2`, `LV_GLINT3` | per house (3,200 to 4,700 and 4,300 to 6,500 in street 1) | the score, hugs included, for 2 and 3 Glints; set from the bot's greedy score percentiles (about p40 and p75) |
| `HEART_AT` | `[10, 60, 160, 320, 600]` | heart points for 1..5 hearts (a 12-house campaign reaches 5 hearts around its end) |
| `HP_TRICK`, `HP_GROW`, `HP_HUG`, `HP_STAR`, `HP_WISH` | 10, 1, 1, 20, 15 | heart points |
| `WARM_AT` | `[12, 24, 40, 60]` | warmth steps (one per run and per chain link) to warm a paper, string, ribbon and star Parcel |
| `WARM_PER_HOUSE`, `WARM_MANTEL_FULL` | 8, 8 | warmth a won house adds to the front Parcel; warmth a Parcel adds when the mantel is full |
| `END_HOLD` | 45 | ticks the board stays up after the last goal is met |
| `PITY` | 3 | Parcels without a new keepsake before one is guaranteed |
| `NIGHT_HOUSES` | 3 | houses cleared before a cold start begins a new night |

### 2.8 Cart limits (pinned; each wave measures, landing re-measures)

| Limit | Value | How measured |
|---|---|---|
| Compiled size | wave 1 at most 16,000 ops and 16,000 literal bytes (measured 14,150 and 6,135; raised from 12,000 because the board, lane, results, saves and music landed together); wave 2 at most 17,000 and 17,000; wave 3 (the shipped cart) at most **20,000 ops and 20,000 literal bytes** (HOMEFIRE: 32,626 and 19,488) | `ec_stat(14)` and `ec_stat(15)` after a FORCE_COLD load on both modules |
| Literals per function | at most 28,000 bytes (the hard cap is 32,768) | zero records; sprites split over `load_sprites_board()`, `load_sprites_friends()`, `load_sprites_lane()` |
| Compile time, warm minimum of 5 | FORCE_COLD load and identical hot swap at most 100 ms on wasm EH (target 40) and 350 ms on wasm2js (target 150), node 26; node 20 recorded for information | `P/bench.cjs` on copies of both committed modules; re-run once on a quiet machine before failing |
| Units per `@on_tick` under the bot (6.2) | gate 500,000 (the console traps at 1,000,000); target peak 250,000, mean 40,000 | the bot's `units` line (prototype: 104,013 / 22,603; 139,422 with dead boards) |
| ms per tick under the bot, node 26 | wasm EH mean at most 1.0; wasm2js mean at most 4.0 and worst at most 100 | the bot's `ms/tick` line; node 20 recorded for information (6.2 ms on wasm2js for the prototype, 4.9 for HOMEFIRE) |
| `@entry` | at most 2,000,000 units | `ec_stat(13)` |
| Sprite slots | at most 56 used (5.1); 60..63 free for creators | count of `sprite(` ids |
| Save slots | 0..53 and 63; 54..62 never written | 6.4 |

---

## 3. The game

### 3.1 Fiction and tone

- **Title:** WARMLINGS. Subtitle `A HEARTH FULL OF FRIENDS`.
- **Fiction:** it is the coldest night of the year on Cinder Close. The warmlings, ember critters no bigger than a
  thimble, have curled up asleep in the sooty hearths, and every window on the lane is dark. You stoke each hearth
  with treats: the friends wake, eat, grow warm and bright, and the house lights up. Wick, the little candle from
  HOMEFIRE, walks the lane with his lamp pole and lights each house you clear (decision 9.5).
- **Tone:** warm against cold. Treats, friends and lit windows are the fire ramp; the night, soot and frost are
  blue-greys; TIDE is the one cool accent (glass beads, frost, Lulu).
- **Gentle by design:** no lives, energy or timers. Running out of moves dims the fire (`THE FIRE DIMS`); you keep
  every heart point and Button you earned and try again at once. The only cost is one streak tier (3.6).

### 3.2 The board

- 8x8 cells of 12 px at (4, 24); a 2 px DUSK frame; NIGHT and DUSK checker backing. Treats are 10x10 sprites drawn
  at the cell's corner + 1.
- **The updraft:** pieces rise to the top; new treats bubble up from the hearth strip under the board, starting
  slow and gaining speed (1 px per tick, +1 per tick, at most `RISE_MAX`).
- **Treats** (shape first, because the palette has few hues; the prototype frames show they read at 12 px):
  SPARK (a GLOW and SPARK four-point twinkle), COALNUT (a STEEL and SLATE lump with a FLAME and BLAZE crack),
  TWIG (a diagonal BLAZE and EMBER stick), PUFFBALL (a MIST and FOG smoke ring with a hole), GLASSBEAD (a TIDE
  teardrop with a FROST glint), TOASTIE (a FROST marshmallow with an AMBER toasted top; streets 3-4).
- **Callouts** by chain link, each a pentatonic step higher: 2 COSY, 3 SNUG, 4 CRACKLING, 5 ROARING, 6+
  HEARTWARMING, drawn over a VOID plate in the middle of the board for 50 ticks; from link 7 on the plate shows the link count (`HEARTWARMING x9`) and the pitch keeps rising. Each link from the third on drops a
  Button that flies to the counter.

### 3.3 Specials (made by merging: the run slides into the special's cell)

| Special | Made by | Fires when matched or blasted | Look |
|---|---|---|---|
| BELLOWS | a run of 4 | blasts its column from itself up to the ceiling: made low it clears most of a column, made high almost nothing | the treat with a little bellows badge (two SPARK up-arrows) |
| POTBELLY | crossed runs (L or T) | melts its 3x3 into its own kind (nothing pops; the next cascade is almost sure) and scrubs one soot layer there | the treat inside a STEEL stove ring with a FLAME belly |
| SKY LANTERN | a run of 5+ | blasts every piece of its kind at or below its row | an AMBER paper lantern tinted with the kind's colour |

The SKY LANTERN **climbs one row at the end of every move**; on the top row it lifts off by itself at the end of the
next move, clearing its kind from the whole board. Fire it early for less, or let it climb (2.3 item 9).

**Combos** (wave 2): swapping two specials fires both as one:

| Pair | Name | Effect |
|---|---|---|
| BELLOWS + BELLOWS | CHIMNEY DRAFT | three full columns (the swap's column and both neighbours), hearth to ceiling |
| BELLOWS + POTBELLY | STOKED STOVE | melts a 3-wide strip from the pot's row up to the ceiling into the pot's kind |
| POTBELLY + POTBELLY | BIG BAKE | melts the 5x5 into the kind; friends inside grow one size |
| SKY LANTERN + BELLOWS | FLARE | blasts the lantern's column, then lifts its kind from the whole board |
| SKY LANTERN + POTBELLY | WARM ROW | melts the lantern's row into the pot's kind, then lifts that kind |
| SKY LANTERN + SKY LANTERN | LANTERN NIGHT | every treat on the board lifts; every friend grows one size; every sleeper warms one step |

### 3.4 The friends (the warmlings)

Each friend is a piece of its favourite treat. A run through it or next to it feeds it (it grows: Tiny 8x8, Plump 10x10,
Glowing 10x10 with a happy face, a pulsing glow ring and `light(100)`). Feeding a Glowing friend fires its trick and
shrinks it back to Tiny. Friends rise like treats, so they gather near the mantel; tricks reach down into the board.
Their portraits are the Plump sprite at double size. Each has a four-note motif played on its trick.

| # | Friend | Treat | Look | Voice | Trick (hearts 3 upgrade) |
|---|---|---|---|---|---|
| 1 | **Pip** | SPARK | a hiccuping spark with dot eyes and a four-point spark tuft; GLOW and AMBER | "AGAIN!" | ZIGZAG: a bolt zigzags down from Pip to the hearth, popping 6 treats (8) |
| 2 | **Coalby** | COALNUT | a grumpy-sweet coal lump whose glowing crack widens when he is happy, with a 1 px MIST rim so he shows on the dark board; STEEL, SLATE, FLAME | "HMPH. NICE." | BIG YAWN: stretches across his row, pops it and scrubs its soot (then the rows above and below too) |
| 3 | **Curl** | TWIG | a wood-shaving curl with 2 px spectacles, a nervous list-maker; BLAZE and EMBER (one palette step darker than Pip, and a curl silhouette, so the two never read alike) | "NOTED!" | TICK IT OFF: pops the treat nearest him of every kind on the board (two of each) |
| 4 | **Puff** | PUFFBALL | a shy smoke puff with a curl of smoke on top and small dot eyes; MIST and FOG | "...ACHOO" | SNEEZE: scrubs every soot layer and thaws every frost in the 5x5 (7x7) |
| 5 | **Lulu** | GLASSBEAD | a dreamy lantern moth; TIDE and FROST | "SO GLOWY" | MOONBEAM: warms the farthest sleeper two steps; with none, lifts her column (both neighbours too) |
| 6 | **Granny Grate** | TOASTIE | a tiny iron stove in a shawl who runs the Basket; STEEL with a FLAME belly | "EAT UP, DEARS" | STOKE: every friend grows one size (and fires if Glowing) |

Pip is there from the first house. Coalby, Curl, Puff and Lulu join at the Sleepovers of streets 1 to 4. Granny Grate
joins when every house on the lane is lit (any Glints) and hosts Hearth Night.

**Who is on the board:** each house's data names its hosts (1 to 3 befriended friends); they start Tiny on random
cells of their kind. There is no picking before a level.

### 3.5 Blockers and sleepers

- **Soot** (wave 1): one or two layers on a cell (smudged bricks under the piece). A pop or blast on the cell scrubs a
  layer. It blocks nothing. Goal SWEEP.
- **Kindlings** (wave 1): sleeping baby embers, grey 8x8 bundles fixed in their cells (the updraft passes them). A
  run next to one or a blast next to it warms it a step (grey, rosy, awake); awake, it floats up and off the top with
  a heart. Goal WAKE.
- **The Sleepover friend** (wave 1): the street's new friend asleep and sooty, a 10x10 grey bundle with `Zz`. Two
  warm steps wake it; it becomes a Tiny friend; grow it to Glowing and fire its trick once to befriend it.
- **Frost** (wave 2): a frozen piece hangs in place and cannot be swapped; it still matches. A run through it or a
  blast on it thaws it (it stays). Thick frost (streets 3-4) takes two. Goal MELT.
- **Holes** (wave 2): cells outside the board, for shaped houses. The updraft passes them.
- **Sinking soot** (wave 3, street 4 only): a soot clump piece that sinks one row per move against the updraft and
  scrubs to ash when a run touches it. Cold things sink, warm things rise.

### 3.6 The prize loop (numbers are defaults; the bot tunes them, 6.3)

**Every few seconds (the board):**

- Pops, rising treats, callouts and their rising pitch; a Button drops for each chain link from the third on.
- A friend grows with a squash and a white flash; a Glowing friend glows; a trick plays the friend's motif, shakes
  the camera (`camera()`), and for a ROARING or longer chain the backlight dips to 85 and surges back.
- Specials form with a merge slide; a SKY LANTERN visibly climbs every move.

**Every house (2 to 3 minutes, 18 to 30 moves):** the results screen, one beat per A press (B skips the animation):

1. **Glints:** 1 for meeting the goals, 2 at the house's `LV_GLINT2` points, 3 at its `LV_GLINT3`.
   The house's windows light on the lane, brighter for each Glint (best result kept).
2. **Cuddle Time:** each leftover move becomes a friend hopping out of the board to hug Wick: `PTS_HUG` points
   (counted before the Glints are decided), 1 heart point to that friend (round-robin over the hosts), and a Button.
   Nothing fires on the board.
3. **Star of the Night:** the host with the most tricks this house (ties: most growth) gets a rosette and 20 heart
   points.
4. **A Parcel** drops onto the mantel: paper (1 Glint), string (2), ribbon (3). The mantel holds 3; a fourth adds
   `WARM_MANTEL_FULL` warmth to the front Parcel instead.
5. **Wish ticks** (wave 2) and the hearts each host gained, with a heart pop for each new heart.

**Parcels open by play, not by time:** the front Parcel on the mantel warms one step per run, plus one per chain link you make in any house (cascades
included; a move of a 3-link chain warms 3 steps);
and each house won adds `WARM_PER_HOUSE`; at `WARM_AT` (paper 12, string 24, ribbon 40, star 60) it is warm and opens on the next results screen or from the
mantel with three A taps, each shaking harder. Contents (the roll of 2.5):

| Wrap | Buttons | Keepsake | Booster (wave 2) |
|---|---|---|---|
| paper | 10-20 | 30% | 10% |
| string | 20-40 | 60% | 20% |
| ribbon | 40-60 | 100% | 40% |
| star (7 candles, wave 2) | 100 | a new one, always | 100% |

**Keepsakes and the album:** 36 keepsakes, six per friend (each friend's page has two shapes in three tints). Only
befriended friends' keepsakes drop. A duplicate goes into the page's merge slot; **three duplicates merge** into
the shiny version (GLOW and SPARK, a sparkle) with its own little ceremony. **Pity:** after `PITY` Parcels in a row
with no new keepsake, the next keepsake is new. A finished page puts that friend's lantern on the lane (a
decoration) and pays 50 Buttons.

**Hearts:** heart points per friend: growth +1, trick +10, hug +1, Star of the Night +20, a wish of theirs +15.
Hearts at 10, 60, 160, 320, 600 points. Hearts 1: befriended (the Sleepover sets 10). Hearts 2: more chatter.
Hearts 3: their trick's upgrade (3.4). Hearts 4: their tune plays on their own houses. Hearts 5: the Glow-up, a golden
`pal()` look on the board, the lane and the album. All six at 5 hearts: the Lantern Night Parade (wave 3).

**Buttons** (the one currency): chain links, hugs, Parcels, wishes, finished pages. Spent in Granny Grate's
**Basket** (wave 2): POKER (pop one treat, 30), WARM MILK (one host starts the house Plump, 40), KETTLE (every sleeper
on the board warms one step, 40), MATCHSTICK (light one chosen treat into a BELLOWS, 50), and eight lane
decorations (80 to 300). Bought moves do not exist; the kindle streak already gives +2 moves at tier 5.

**Nights, not days** (wave 2; the console has no clock): a cold start begins a new night when `NIGHT_HOUSES` houses
were cleared since the last one began. Each night draws a **Wish List** of 3 wishes from a table of 24, voiced by
befriended friends (`COALBY: FIRE TWO BELLOWS`, `PIP: A ROARING CHAIN`, `CURL: THREE GLINTS ON A HOUSE`), seeded by
the night counter so a reload cannot reroll it. A wish done pays 10 Buttons and 15 heart points to its speaker; all
three pay a ribbon Parcel and a **candle**; 7 candles make a star Parcel.

**Kindle streak** (wave 3): houses won in a row. 3: start with a BELLOWS on the board; 5: +2 moves; 8: start with a
SKY LANTERN. A loss drops one tier (8+ to 5, 5-7 to 3, 3-4 to 0), never to zero from the top.

### 3.7 Levels and goals

**Cinder Close:** four streets of ten houses, side-on (4.3). House 10 of each street is its Sleepover.

| Street | Kinds | Hosts | Sleepover wakes | New in the street |
|---|---|---|---|---|
| 1 Coal Cellar Row | 5 | Pip | Coalby | soot, kindlings, BELLOWS, POTBELLY, SKY LANTERN |
| 2 Kindling Wood | 5 | Pip, Coalby | Curl | frost, holes, combos |
| 3 Chimney Tops | 6 (TOASTIE) | + Curl | Puff | thick frost, GATHER |
| 4 Lantern Bridge | 6 | + Puff | Lulu | sinking soot |

Then: **Hearth Night** (Granny Grate joins; endless; 20 moves, +5 moves per 2,000 points; best score in slot 6;
a Parcel every 3,000 points) and the **Lantern Night Parade** (all six at 5 hearts; the friends parade the lane with
their lanterns to the `parade` tune; replayable from the title).

**Goals** (one or two per house): SCORE (reach N points), SWEEP (scrub N soot layers), WAKE (wake N kindlings),
GROW (fire N tricks), MELT (thaw N frost, wave 2), GATHER (pop N of one kind, wave 2).

**House data** (const tables of 40 entries; read only when a house starts): `LV_MOVES`; `LV_GOALS` (goal kind 4 bits
and target 8 bits, twice, plus kinds 3 bits); `LV_HOSTS` (6 friend bits); `LV_SOOT1`, `LV_SOOT2`, `LV_FROST`,
`LV_HOLES` (32-bit masks of the left four columns, mirrored to the right, so every layout is symmetric and costs 4
bytes per mask); `LV_SLEEP` (up to 4 sleeper cells, 6 bits each).

**Street 1 (wave 1; the bot tunes the numbers, 6.3):**

| House | Moves | Goals | Teaches |
|---|---|---|---|
| 1 | 18 | SCORE 2,200 | swapping (the tutorial points at a move) |
| 2 | 19 | SCORE 2,800 | Pip eats a match and grows |
| 3 | 21 | SWEEP 6 (every layer) | soot |
| 4 | 19 | GROW 1 and SCORE 2,000 | Pip's ZIGZAG |
| 5 | 18 | WAKE 4 and SCORE 2,500 | kindlings; the BELLOWS |
| 6 | 17 | SWEEP 8 of the 10 layers | the POTBELLY |
| 7 | 20 | SCORE 3,500 and WAKE 3 | the SKY LANTERN |
| 8 | 20 | SWEEP 8 of the 12 layers and GROW 1 | |
| 9 | 17 | WAKE 5 and SCORE 3,500 | |
| 10 | 21 | Sleepover: wake Coalby, grow him, fire BIG YAWN, and SCORE 3,800 | befriending |

---

## 4. Screens and controls

### 4.1 Buttons

A cart sees only the eight buttons (LEFT 0, RIGHT 1, UP 2, DOWN 3, A 4, B 5, START 6, SELECT 7). On phones the page's
touch d-pad and buttons press the same bits, so touch needs no cart code; the cart is designed so one thumb at a time
is enough (no chord is required).

- **Cursor:** a press moves one cell; holding repeats after 14 ticks, then every 4 ticks (prototype). The hold counters count every tick, in every phase, so a direction held through a cascade counts once on the first idle tick, and the cursor may be moved during cascades but never swaps then. The cursor
  wraps at the edges, so any cell is at most 4 presses away in each direction.
- **Swap:** A lifts the piece under the cursor (a GLOW frame; the piece bobs up 1 px); a direction then swaps it. A
  again or B drops it. Holding A and pressing a direction does the same in one motion.
- **Hint:** SELECT jumps the cursor to the hinted piece and lifts it, so one press of the shown direction plays the
  hint; after `HINT_IDLE` ticks without input the hinted pair wiggles.
- **Pause:** START: RESUME, HINT, MUSIC (on, off), LEAVE HOUSE (the suspended board keeps the house as it is).

### 4.2 The board screen

| Area | Pixels | Content |
|---|---|---|
| Top bar | y 0..21 | the score (FROST) at (4, 3); goal chips at y 12 (an icon and the count left, up to two) |
| Board | (4, 24) to (99, 119) | 2.2 and 3.2 |
| Side panel | x 104..159 | MOVES label at y 3, the moves left at text scale 2 at y 10 (AMBER; FLAME for the last 5); up to three host portraits (20x20, three size pips, a heart bar) at y 26, 56 and 86; the front Parcel's warmth bar at y 112 |
| Hearth | y 122..143 | CINDER with an EMBER rim and flickering embers (new treats rise out of it); the chatter line at y 133 (`PIP: AGAIN!`, the friend's name in its colour) |

The prototype's frames (`renders/bot_sheet.png`) show the board, the callouts, the specials and the friends at this
size; the side panel there is a placeholder.

### 4.3 The other screens

| Screen | Controls | Content |
|---|---|---|
| TITLE | A or START: play | `WARMLINGS` at scale 2 (AMBER, EMBER shadow), the subtitle, your befriended friends bobbing on a mantel, `A: CONTINUE` or `A: NEW HEARTH`; B on a save: START OVER (confirm) |
| LANE | LEFT and RIGHT walk Wick to the next house; A: the goal card; UP: the mantel; DOWN: the album; SELECT: the Basket (wave 2); START: menu | the side-on street: houses 24x28 on a ground line at y 112, 32 px apart, the camera following Wick; windows lit by Glints (`pal`); stars; a top bar with Buttons, candles and the mantel's three Parcels |
| GOAL CARD | A: light it; B: back | the house name (`NO. 4 COAL CELLAR ROW`), its goals with icons, moves, hosts' portraits, best Glints |
| RESULTS | A: next beat; B: skip animations | 3.6 |
| MANTEL | LEFT and RIGHT pick a Parcel; A taps to open a warm one; B back | the three Parcels with warmth bars; the opening ceremony |
| ALBUM | LEFT and RIGHT turn pages; B back | one page per befriended friend: portrait, hearts, six keepsake frames, the merge slot (0-2 duplicates) |
| BASKET (wave 2) | UP and DOWN pick; A buy; B back | Granny Grate behind the counter; prices in Buttons |
| SLEEPOVER card | A | the sleeping friend and `WAKE <NAME>!`; after it, the befriend card with their portrait, trick and voice line |

---

## 5. Art, sound and code

### 5.1 Sprites (ids pinned at wave 1; at most 56 used)

| Ids | Group | Size |
|---|---|---|
| 0..5 | treats SPARK, COALNUT, TWIG, PUFFBALL, GLASSBEAD, TOASTIE | 10x10 |
| 6..8 | special frames BELLOWS, POTBELLY, SKY LANTERN (drawn over the treat; the lantern tinted by `pal`) | 12x12 |
| 9..26 | friends 1..6 x Tiny, Plump, Glowing | 8x8, 10x10, 10x10 |
| 27 | the Sleepover bundle (grey or rosy by `pal`) | 10x10 |
| 28 | kindling (asleep; awake by `pal`) | 8x8 |
| 29, 30 | soot one layer, two layers | 12x12 |
| 31 | frost cap | 12x12 |
| 32 | Parcel (paper, string, ribbon, star by `pal`) | 12x12 |
| 33..44 | keepsake shapes (three tints each and the shiny by `pal`) | 8x8 |
| 45..49 | icons: Button, heart, Glint, candle, moves | 5x5 to 5x7 |
| 50..53 | lane: house, lamp post, Wick front A and B | 24x28, 6x20, 7x8 |
| 54, 55 | sinking soot clump, the Basket counter | 10x10, 32x16 |
| 56..59 | spare for WARMLINGS | |
| 60..63 | free for creators | |

Colours: treats and friends in the fire ramp plus TIDE and MIST; soot SLATE and DUSK; frost MIST, FROST and TIDE;
the lane NIGHT and DUSK with GLOW and AMBER windows. Every sprite block uses the canonical layout (2.1). Literal
budget: about 4,500 bytes of sprite rows. The prototype's five treat sprites and its friend body are the starting
art (`P/proto.tmpl.ember`).

### 5.2 Music and sound (tune blocks written as the Music panel writes them; RC music natives only)

| Tune | Where | Key, mode, lead, tps | Wave |
|---|---|---|---|
| `lamplit` | title, lane | F major, triangle 6, tps 8 | 1 |
| `warmhands` | the board | C pentatonic, pulse 6, tps 10 | 1 |
| `lastcoals` | the last 5 moves (switched at once on the five-moves-left event; the cart never reads `music_pos()`, which `music_kit_test` forbids in a shipped cart) | A minor_pentatonic, square 5, tps 7 | 1 |
| `snooze` | Sleepovers | D dorian, triangle 5, tps 12 | 2 |
| `knitpurl` | the Basket and the album | G mixolydian, pulse 5, tps 9 | 2 |
| `parade` | results, the Parade | A major, square 6, tps 8 | 3 |

Jingles (a step sequencer like LAST EMBER's `tick_seq`, under `music_duck`): a Glint, a heart, a Parcel opening,
a shiny merge, befriending, each friend's four-note motif. Cues: cursor move square 880 Hz 12 ms vol 2; lift pulse
880 Hz 20 ms; swap pulse 660 to 880 Hz 40 ms; no match square 220 to 160 Hz 80 ms; pop triangle at the chain's
pentatonic step; stir noise 300 to 120 Hz 400 ms.

### 5.3 Code layout (one file, in this order, each section under a `// ----` banner)

1. Header comment: the game, the controls, and three remix invitations (recolour a friend in `tint_friend()`,
   redraw a treat, tune a house in the `LV_` tables).
2. Palette, button and sprite-id consts; the pinned test lines (2.4); the tuning block (2.7).
3. House tables (3.7) and wish tables.
4. State globals: board arrays (`bd`, `ly`, `mark`, `rise` as `u8[64]`; runs `u8[32]`), the phase machine, UI,
   progress, prizes; no struct arrays.
5. Sprite functions (5.1), split.
6. Text tables (`friend_name(f)`, `goal_text(g)`, `wish_text(w)`, `house_name(h)`) as `switch` statements of
   `text("...")` calls.
7. Board rules (2.3): runs, specials, friends, blockers, rise, cascade, lanterns, the move scan, the stir.
8. Phases: IDLE, SWAP, BACK, POP, RISE, STIR, TRICK, END (one step per tick).
9. Prizes: results, Cuddle Time, Parcels, album, hearts, wishes, streak.
10. Screens: title, lane, goal card, mantel, album, Basket, pause.
11. Drawing: board, panel, hearth, sparks (a 24-slot ring of `u8` arrays), callouts.
12. Saves (2.6).
13. Sound.
14. Lifecycle: `@entry`, `@on_reload` (sprites, the music scene), `@on_tick` (latch input, one update, one draw).

### 5.4 Performance rules (binding; from the measurements in the header and CART2 4.G.7)

1. **The board loop draws plain treats inline** and calls a helper only for friends, specials, pops and fixed cells
   (measured: 15,553 units per idle tick against 21,176 with one call per cell; a call charges the callee's whole
   body every time).
2. **One step per tick:** a swap, a pop, a rise, a stir try, a trick. The move scan runs once per settle (worst
   case a dead board, measured at 139,422 units with everything else of that tick).
3. Small typed arrays only (`u8[64]` costs about 11 units per read); `i64` only for scalars, the house tables (read
   at a house start) and save buffers (read on events). No struct arrays.
4. Rare branches in helpers; dispatch by phase and by screen to small functions.
5. The bot trace helper is called once per settle and returns at once while `BOT_TRACE` is 0.
6. If the ms rows of 2.8 fail, redraw only changed cells on idle ticks (the board needs no `cls` while nothing
   moves) before cutting any feature.

---

## 6. Tests

### 6.1 How the cart is tested before landing

The cart is not in the embedded list until landing (7), so every test feeds the source from
`console/carts/warmlings.ember` to a module through `_ec_src_buffer` and `_ec_load` (as `console_abi_test.cjs`
does), on copies of both committed modules, with node 26 and node 20.

### 6.2 `console/tests/warmlings_test.cjs <module.js> <REPO>` (new in wave 1; wired into ctest and `check_console_web.sh` only by the landing commit)

1. **Compile:** rc 0 and an empty diag text (no warnings); `ec_stat(14)` and `ec_stat(15)` within the wave's 2.8
   budget; a 100,000-byte comment changes neither figure.
2. **The bot** (patched `BOT_TRACE`): plays through the real inputs from the trace (the prototype's `bot.cjs` moved
   into the test). Its own JS copy of the 2.3 rules checks after every settle: no standing run; the hint is a legal
   swap; at least one move exists; a stir only on a board with no move; a swap with no match changes nothing;
   friends never vanish (the count of friend pieces only grows, by wakings); the moves left fall by exactly one per
   matching swap; the goal counts never rise. At an `E` it checks the Glints against the score thresholds and that
   a Parcel was added when the mantel had room.
3. **Stir:** the patched `DEAD_EVERY` run; every `R` board has no move.
4. **Budgets:** peak units at most 500,000 (gate), with the 250,000 / 40,000 targets reported; ms per tick reported.
5. **Determinism:** two runs with one seed give the same frame hashes every 6,000 ticks and the same `S` lines, and
   play at least 100 settles; the hashes are printed so that `check_console_web.sh` can compare wasm EH with wasm2js.
6. **Saves (6.4).**
7. **Hot swap:** reloading the identical source returns 1 and keeps the frame counter; a changed
   tuning const hot swaps in place (rc 1) and keeps it too.
8. **Originality** (1.3 greps) and ASCII.
9. **Music rules:** the static rules of `music_kit_test.cjs` shipped_carts (no `music_pos` token; `music(` only as a statement inside a tune block; every `music_pause(` has a literal 0 or 1, the form that test's traced copy recognises). Its lifecycle comparison runs once the cart is embedded, in `music_kit_test` itself.
10. **Friends and stirs:** friend sizes, specials and fixed cells are unchanged across every stir; a held direction pressed during a cascade moves the cursor once the board is idle.

### 6.3 Tuning with the bot

`warmlings_test.cjs --tune N` plays every house N times with different seeds and a greedy policy (the largest
immediate match, ties at random, 15% random legal moves), a feeder policy and a random-legal-move policy, and prints,
per policy and house: wins, moves left (p20/p50/p80 among wins), Glints 1/2/3 and the score p20/p50/p80.
`--campaign N` plays houses 1 to 12 in a row on one save and prints, per run, the Glints, Parcels opened, keepsakes,
Pip's heart points and Buttons. Gate every GROW and SCORE house on this table before tuning anything else. Targets: street 1 greedy wins 85-100% and random wins at least 70%, street 2 75-95%, streets 3-4 55-85%, Sleepovers at least 60%;
among wins about 60% reach 2 Glints and about 25% reach 3. Parcels opened per house should be near 1. The table goes into section 11 at each wave.

### 6.4 Saves

- After a pinned start script (clear all 64 slots, cold load, START at tick 30) the 64 words equal the pinned
  new-game words (written at wave 1, like CART2's tick-31 check).
- A JS decoder of 2.6 reads the words after the bot finishes a house: Glints, Buttons, heart points and the mantel
  agree with the trace; slots 63 and 53 hold their checksums; slots 54..62 are 0.
- Restore: `_ec_reset()` keeps the words; the next `@entry` shows the same lane, hearts and mantel.
- A suspended board: leave the house partway, reset, continue: the next `S` lines equal the ones before the reset
  (the board PRNG is saved).
- A one-bit change in slot 40 drops only the suspended board (trace line); a one-bit change in slot 5 starts a new
  game (trace line).

### 6.5 At landing (the commit of 7)

Golden lines for `warmlings` at ticks 600, 1800 and 3600 under a pinned script `warm` (START at 30, A at 60 and 90 to
open house 1, then a fixed list of cursor taps and swaps every 30 ticks), written by `console_headless_test
--write-golden`, with per-cart gating as in CART2 2.7.

---

## 7. Waves and the landing commit

**Wave 0 (done; scratch only):** the prototype and its measurements (header); this plan.

**Wave 1: a complete playable loop.** The cart with: title, the lane (street 1, ten houses including the
Sleepover), the goal card, the board (2.3 rules except frost and holes; five kinds; all three specials; Pip and
Coalby; soot; kindlings; the Sleepover), pause, results (Glints, Cuddle Time, Star of the Night, the Parcel drop),
the mantel and opening Parcels (Buttons and keepsakes for Pip's and Coalby's pages), the album (two pages), hearts and
their thresholds, the main save block, the tunes `lamplit`, `warmhands` and `lastcoals`, and `warmlings_test.cjs`.
Done when: 6.2 green on both modules and both node versions; the 6.3 table for street 1; the wave 1 budgets of 2.8;
1.3 greps clean; frames of every screen looked at; a gallery frame of every friend at every size beside its treat,
looked at at 1x and 3x (Pip and Curl read apart, Coalby shows on the dark board).

**Wave 2: the lane fills.** Streets 2 and 3, Curl and Puff, TOASTIE, frost, holes, MELT and GATHER, combos, the
Wish List with nights and candles, the Basket (boosters and decorations), pity and shiny merges, the suspended
board, `snooze` and `knitpurl`.

**Wave 3: the finale.** Street 4 with sinking soot, Lulu and Granny Grate, Hearth Night, the Lantern Night Parade,
the kindle streak, the Glow-ups and heart unlocks, `parade`, light and backlight polish, and the guide section
"Remix WARMLINGS" in `docs/guide/40-console/00-ember-pocket.md` (where things live, the save layout, adding a house).

**The landing commit (one commit of its own, last; made by the integrator, who also rebuilds the modules):**

- `CMakeLists.txt`: append `console/carts/warmlings.ember` to the cart list (index 3).
- `console/tests/console_abi_test.cjs`: `ec_cart_count() == 4`; the names check includes `warmlings` at 3; the
  out-of-range check moves to index 4; the embedded-vs-file loop includes `[3, 'warmlings']`; a `warmlings` run with
  its golden lines; wire `warmlings_test.cjs`.
- `console/tests/console_headless_test.cpp`: `ec_cart_count() == 4` (line 448), the `i < 3` loop (449), the names vector
  (3753, append `warmlings`), the out-of-range check at 1630 moves from index 3 to index 4 (message too), per-cart
  gating for `warmlings`.
- `console/tests/golden.txt`: the three `warmlings` lines (6.5).
- `console/tests/cart_files_test.cjs` (the id list near line 150) and `tools/page_check/files_check.mjs` (near
  line 469): add `warmlings`.
- `tools/page_check/music_check.mjs`: the cart lists near lines 95 and 744 (`GAME_LIST`) gain `warmlings`.
- `docs/guide/40-console/00-ember-pocket.md`: "Three carts ship" becomes four (and the list of names); the recovery
  snippet's id list gains `warmlings`.
- `console/tests/cart_bundle_test.cjs:50`: `names.length === 3` becomes 4. It counts the `.ember` files in
  `console/carts/`, so it is the one known red gate from the first commit that adds `warmlings.ember` until landing
  (recorded in section 11; the per-file identity check on `warmlings.ember` is run by hand in every wave).
- `console/tests/music_kit_test.cjs:1467`: `GAME_SCRIPT` gains `warmlings`, the pinned `warm` script of 6.5.
- `tools/check_console_web.sh` and ctest: run `warmlings_test.cjs`.
- Already automatic: `ide_sprite_test.cjs` reads every `.ember` in `console/carts/` (the canonical layout gate
  applies from wave 1); the page lists carts from the module (title `WARMLINGS` from the stem).

---

## 8. Risks and mitigations

| # | Risk | Mitigation |
|---|---|---|
| 1 | Friends gather on the top row and stop mattering (the prototype frames show them drifting up) | tricks reach down the board (3.4); hosts start on random cells; matches through the top row still feed them; the 6.3 table reports tricks per host per house |
| 2 | Specials come too often and make it trivial (the prototype's frames show several per move) | the 6.3 tuning raises goals and trims moves first, and changes a 2.3 rule only with the bot table that shows the change; the 6.3 table reports specials made per move |
| 3 | The updraft confuses players used to falling pieces | new treats visibly bubble up from the hearth; the first house's tutorial shows one rise; decision 9.2 keeps falling as a one-const option |
| 4 | wasm2js on node 20 is 3-4x slower (6.2 ms per tick for the prototype) | the ms gates are pinned on node 26, as CART2's were; node 20 recorded; 5.4 rule 6 if a gate fails |
| 5 | A dead-board scan spikes a tick | one stir try per tick (measured peak 139,422) |
| 6 | Originality drift (callouts, special names, end-of-level fireworks) | the 1.3 list and greps at every wave and at landing |
| 7 | A reload rerolls prizes | Parcel rolls from the saved night counter and serial; the wish list from the night counter (2.5) |
| 8 | A broken suspended board costs the main save | separate magic and checksum (measured, 2.6) |
| 9 | Renaming the cart orphans saves | the stem is pinned (2.1) |
| 10 | Sprite slots run out | three sizes per friend are the big cost; tints and states by `pal`; 4 spare plus 4 for creators (5.1) |
| 11 | Timings on a loaded machine | unit counts gate; ms rows re-run once on a quiet machine before failing |

---

## 9. Decisions for the user (each has a recommended default; work proceeds on the default unless told otherwise)

1. **Name.** Default: **WARMLINGS** (stem `warmlings`, pinned now). Its nearest neighbour, "Warlings", is a different
   kind of game. Alternative: CINDERPOP. The choice must be made before wave 1's first cart commit; after that the
   stem never changes.
2. **Gravity.** Default: **the updraft** (pieces rise; the specials are built for it). Alternative: classic falling
   (`RISE = 0` in the prototype; the BELLOWS would then blow down and the SKY LANTERN sink). Known neighbour of the updraft: the soda levels of Candy Crush Soda Saga (1.3). Compare
   `renders/compare_sizes.png` (left: updraft, right: falling).
3. **Board size.** Default: **8x8 of 12 px**. Alternative: 7x7 of 14 px (bigger art, fewer cells; the middle frame of
   `renders/compare_sizes.png` uses the same 10x10 art with more air).
4. **Suspended board.** Default: **yes**, saved at every settle (28 slots, 7,495 units a write). Alternative: a house
   restarts after a reload (frees 28 slots for remixes).
5. **Wick on the lane.** Default: **yes**, HOMEFIRE's Wick lights the houses (a cross-cart cameo, two sprites).
   Alternative: a plain lantern cursor.
6. **Keepsake album instead of outfits.** Default: **the album** (outfits for friends sit near a known
   friends-with-outfits game, 1.3). Alternative: cosmetic hats with no effect on tricks (12 sprites).
7. **Six kinds from street 3.** Default: **yes** (TOASTIE joins). Alternative: five kinds throughout (easier).
8. **The idle hint.** Default: **on after 10 s** (`HINT_IDLE = 600`). Alternative: only on SELECT.

---

## 10. Deferred

- A "dirty cell" renderer (5.4 rule 6), unless a ms gate needs it.
- More streets, a level editor in the cart, anything daily (there is no clock).
- Sharing a Hearth Night score (no network).
- Buttons have nothing to buy until the wave-2 Basket; the counter stays on the mantel and the results.

## 11. Results

### Wave 1 (as built, after the review fixes)

- Compiled size 14,733 ops and 6,171 literal bytes (gates 16,000 and 16,000; HOMEFIRE is 32,626 and 19,488). Units per
  tick under the bot: peak 91,361, mean 32,542 (the same on every module and node), against the gates of 2.8.
- Compile time (minimum of 5, FORCE_COLD / identical hot swap) and ms per tick under the bot (`warmlings_test.cjs`
  section 5, 12,000 ticks of house 7), each row with the 1-minute / 5-minute / 15-minute load average before and
  after its two measurements. Other jobs shared the machine, so every figure is an upper bound; the wasm2js worst
  tick is a one-off stall under load and is re-run on a quiet machine before the landing gate is judged.

| Node | Module | Compile ms (cold / hot) | ms per tick, mean | worst | Load before -> after |
|---|---|---|---|---|---|
| v26.5.0 | wasm EH | 39.2 / 28.9 | 0.48 | 16.9 | 7.92/9.16/12.28 -> 11.13/9.89/12.31 |
| v26.5.0 | wasm2js | 146.0 / 121.6 | 3.25 | 196.2 | 11.13/9.89/12.31 -> 14.04/12.87/12.92 |
| v20.18.1 | wasm EH | 76.2 / 71.8 | 0.65 | 9.4 | 13.64/12.81/12.90 -> 10.05/11.92/12.55 |
| v20.18.1 | wasm2js | 159.0 / 143.5 | 8.65 | 143.0 | 10.05/11.92/12.55 -> 12.45/13.02/12.50 |

- The frame hashes at ticks 6,000 and 12,000 are identical on wasm EH and wasm2js (`e9f0242a`, `b9b16d8b`);
  `check_console_web.sh` compares the two modules' lines.
- Not built in wave 1: a suspended board (leaving a house restarts it), friends other than Pip and Coalby, streets
  other than street 1.
- 6.3 table, street 1, 30 seeds per cell (`warmlings_test.cjs --tune 30`). Greedy: wins, moves left among wins
  (p20/p50/p80), Glints 1/2/3 among wins, score p20/p50/p80. Random-legal-move: wins, moves left, Glints.
  The bots do not read the goal chips, so a player who does should win more often.

| House | Greedy wins | Left | Glints 1/2/3 | Score | Random wins | Left | Glints 1/2/3 |
|---|---|---|---|---|---|---|---|
| 1 | 29/30 | 5/8/11 | 10/14/5 | 2860/3410/4230 | 26/30 | 3/6/9 | 13/10/3 |
| 2 | 29/30 | 4/9/13 | 10/13/6 | 3700/4210/5690 | 20/30 | 3/5/9 | 15/4/1 |
| 3 | 27/30 | 4/9/15 | 12/12/3 | 3330/4760/6140 | 20/30 | 4/8/11 | 15/2/3 |
| 4 | 28/30 | 5/8/12 | 11/10/7 | 3000/3520/4550 | 20/30 | 5/7/11 | 14/3/3 |
| 5 | 27/30 | 5/8/10 | 8/14/5 | 3530/3970/5600 | 25/30 | 2/6/7 | 13/9/3 |
| 6 | 25/30 | 3/6/11 | 11/8/6 | 2830/4330/6460 | 23/30 | 2/4/6 | 12/5/6 |
| 7 | 25/30 | 4/7/11 | 9/11/5 | 3610/4380/5300 | 15/30 | 3/8/13 | 3/7/5 |
| 8 | 24/30 | 4/12/14 | 8/9/7 | 2960/4130/6760 | 23/30 | 4/7/10 | 13/9/1 |
| 9 | 24/30 | 1/5/9 | 7/12/5 | 3750/4360/5490 | 15/30 | 2/5/8 | 4/9/2 |
| 10 | 25/30 | 4/6/12 | 11/8/6 | 4330/4770/6250 | 18/30 | 4/7/14 | 7/7/4 |

  Greedy wins 80 to 97 percent and random 50 to 87 percent (houses 7 and 9 are the hardest for random, at 50
  percent), with a median of 5 to 12 moves left among greedy wins (9 to 22 before the review). 55 to 70 percent of greedy
  wins reach 2 Glints or more and 10 to 30 percent reach 3.
- Campaigns (`--campaign 4`, houses 1 to 12 in a row on one save, greedy): 9 to 10 Parcels opened per 12 houses,
  3 to 5 keepsakes, Pip at 430 to 545 heart points (5 hearts at 600), 411 to 540 Buttons.
- `cart_bundle_test` counts the shipped carts and is red from the first cart commit until the landing commit.
