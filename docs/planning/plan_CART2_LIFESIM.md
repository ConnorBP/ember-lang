# plan_CART2_LIFESIM: HOMEFIRE (an isometric cozy life-simulation cart) + editor upgrades for Ember Pocket

Status: implementation spec, 2026-12-08. This document is **the contract** for groups G (game), E (editor),
H (host) and the integrator I. It builds on `docs/planning/plan_RETRO_CONSOLE.md`, called **RC** below
("RC 2.10" means section 2.10 of that plan; plain numbers such as "2.9" mean sections of this plan). Every RC
rule stays in force unless a section here changes it; integration then edits RC to match (6, step 10).

**The request.** The user asked for a second game on the Ember Pocket page: isometric, a life simulation in
which you look after a small character, design his house and earn house upgrades and decorations through
play, with a virtual-pet care loop. They also invited porting code and features from their earlier
(private) code editor and language server into the page's editor. Earlier context from the user: the
console brief (1-bit look with a splash of colour, 4-bit pixel art, ember and fire colours on light and dark
blue-greys, old handheld feel, "have some fun with it"); they loved LAST EMBER; "more advanced web IDE
features" and "MCP integration" are queued for later (section 9).

Paths written `$SCRATCH/...` or `$SESSION_FIXKIT/...` are the author's local scratch folders, which are
not in the repository: set SCRATCH and SESSION_FIXKIT, or write the literal paths, before running a
block that uses them.

Repo root (`REPO/` below): the root of this repository
(branch `claude/wasm-retro-console`). **Nobody commits, pushes, switches branches or runs `git stash`,
`git checkout`, `git reset` or `git clean`.** **HARD RULE: never run `arch -x86_64` or any x86_64 binary.**
`node`, `python3` and `g++-14` are in `/opt/homebrew/bin`; macOS has no `timeout` command.

**Start condition.** A fix round is editing `console/core/`, the `web/console/` page files, the CI files and
the generated modules. Wave 1 of this plan starts only after that round has landed (section 6). Wave 0
(scratch-only work) may start at once.

**Scratch layout.** `W = $SCRATCH/cart2` (create it if missing).
Each group writes only its own folder: `W/g_work` (G), `W/e_work` (E), `W/h_work` (H), `W/i_work` (I).
`W/tools/` is written only by H (the published `console_run`, 2.5). Shell variables do not survive between
Bash calls: write the literal paths in every command.

**Evidence (read-only; it may vanish on a reboot, so nothing load-bearing lives only there).**
`S = $SCRATCH`:

- `S/plan2_game/`: the game prototype. `proto_body.ember` plus `sprites.ember` are built into a cart by
  `python3 -I build.py proto_body.ember sprites.ember out.ember SCENE=n`. Also `gen_sprites.py` (exact 2:1
  iso boxes), `measure.py` (frozen-clock frame breakdown), `input_script.txt`, `probe/` (save round trip,
  sprite paging, untaken-branch cost, array-index cost) and frames `out_s0/frame_60.png` (day),
  `out_s0/frame_600.png` (night), `out_s1/frame_150.png` (depth sort and x-ray), `out_s2/frame_200.png`
  (12x12 with camera).
- `S/plan2_editor/proto/`: `lex.js`, `history.js`, `sym.js`, `md.js` and their node tests and benches
  (`fuzz_lex.cjs`, `test_history.cjs`, `diff_vs_current.cjs`, `bench_lex.cjs`, `bench_sym.cjs`);
  `S/plan2_editor/carts/snippets_cart.ember`. **One comment in `proto/lex.js` names the private product;
  rewrite it before any of that code moves into the repo (1.4).**
- `S/plan2_platform/`: `bench.cjs <module.js> <cart> [ticks] [input] [reps]` (compile ms, hot-swap ms, units
  and ms per tick on a committed module), `gen_iso.py` and `iso_u8.ember` / `iso_slice.ember` /
  `iso_direct.ember` (data-layout comparison), `le3.ember`, `le4.ember`, `big2k.ember`, `big8k.ember`
  (compile-time scale).

**Measured while researching** (arm64 Release `build/console_run`, node 26 on copies of the committed
modules; the machine was loaded, so treat ms as +-2x and unit counts as exact):

| What | Result |
|---|---|
| Iso prototype, 8x8 room, 12 floor items, 4 wall items, 600-tick script | mean 19,404, peak 105,865 units/tick (peak = an edit tick) |
| Iso prototype, 12x12 room, 30 items, follow camera | mean 32,952, peak 205,780 units/tick |
| Full frame, 8x8 cottage | 14,221 units by day, 20,090 at night |
| Edit operations (8x8, 12 items) | `rebuild()` ~39.7k, BFS ~12.5k, autonomy decision ~15.4k units |
| Data layout, 64 objects (platform prototype, identical frames) | `Obj[64]` struct array indexed directly 248k avg / 630k peak units; parallel `u8[64]` arrays indexed directly 34k / 117k units, 0.50 ms (wasm EH) and 2.05 ms (wasm2js) per tick; the same through slice views 28k / 68k units but **10.2 ms per tick on wasm2js** (unexplained slowdown in a slice-based insertion sort) |
| Fixed-array index cost | each `arr[i]` on a fixed array (global, local or const) charges about the whole array's bytes / 8 units: `i64[n]` costs about `n + 4` per read; a slice view `v[i]` costs O(1) |
| Untaken branches | a call charges the callee's whole static body; a loop iteration charges its whole body including untaken branches (101 units/iteration with a never-taken 8-call branch, 12 without, 24 with the branch moved into a helper) |
| Saves today | 8 int32 slots; `save()` clamps to int32, so 31 usable bits each; a 245-bit round trip works; slots 8+ are silently ignored |
| String literals | at most 32,768 bytes of literals per function (raw-string indentation counts); 40 sprites of 32x32 in one function fail with a `lower` error |
| Compile (node, warm minimum; cold load / identical hot swap) | LAST EMBER 804 lines: wasm EH 15 / 14 ms, wasm2js 72 / 53 ms. 2,750 lines / 87.6 KB: 29 / 30 ms and 128 / 94 ms. 8,758 lines / 218 KB: 82 / 82 ms and 263 / 244 ms |
| LAST EMBER, `std` | 45,918 avg / 65,667 peak units; 0.31 ms (wasm EH) and 1.25 ms (wasm2js) per tick under node |
| Editor today | full re-highlight 4.4-5.0 ms at 804 lines and 12.9-17.5 ms at 2,412 lines (node); 4.6 ms average, 9.7 ms worst per keystroke for layout at 804 lines (Chromium) |
| Editor prototype | incremental lexing 0.04 ms (804 lines) and 0.14 ms (2,412 lines); with block-line DOM 0.84 / 4.0 ms per keystroke including layout (Chromium); 0 mismatches in 3,000 random incremental-vs-full edits |

---

## 0. Contents

1. Overview: what ships, architecture deltas, originality, the private-source rule, decisions
2. Pinned interfaces: save slots and `ec_save_count`, page persistence, carts, `console_run` additions, the
   `home` script, golden lines and per-cart gating, the HOMEFIRE game contract, save layout, catalog ids,
   tunable constants, cart limits, editor interfaces, editor budgets
3. Files and ownership (G, E, H, I; generated files; must-not-touch)
4. Group specs with done-when checklists (4.G game, 4.E editor, 4.H host)
5. Test plan (headless, node, ABI, editor logic, regression, browser play-test)
6. Waves and integration (golden, docs embed, spec edits, play-test, Pages and artifact)
7. Risks and mitigations
8. Pre-decided contingencies
9. Deferred to the later "advanced web IDE" and "MCP integration" work
10. Integration results (filled in at wave 2)
11. Changes after review (the technical and the design review of this spec)

---

## 1. Overview

### 1.1 What ships

- **HOMEFIRE** (`console/carts/homefire.ember`): an original cozy life-simulation, virtual-pet and
  home-design game in isometric view. You are the keeper of **Wick**, a small candle creature (a *wickling*)
  who has moved into an empty cottage at the edge of a cold wood after the long rainy night of LAST EMBER.
  You keep his five needs up (FUEL, REST, JOY, TIDY, COZY), earn **beads** by whittling trinkets, working
  lamplighter shifts, gardening and finishing daily letters, and spend them on furniture, wall decorations,
  floor and wall styles and house extensions (5x5 to 8x8). Furniture is placed, moved, turned and sold on an
  isometric grid. His head flame is his mood, and he finds a keepsake to wear at hearth levels 3, 5 and 7. A
  short tutorial and a hover hint line lead a new player into DESIGN mode. Nothing dies: if his FUEL runs out he
  gutters to a coal and you RELIGHT him. Everything is drawn with the 16-colour palette: a cool blue-grey
  shell, warm furniture, and night lighting that leaves only lamps, the hearth and Wick himself bright.
- **Editor upgrades** in `web/console/`: an incremental tokenizer with block-line rendering (fast on a
  4,000-line cart), editor-owned undo/redo with toolbar buttons, signature help and hover cards,
  autocomplete with console snippets and a phone suggestion strip, go to symbol / line / definition, bracket
  matching and auto-closing pairs, find and replace, an embedded docs viewer for the whole ember language guide
  (every page of `docs/guide`, opened at the console page; 11.2 item 7), error
  marks that follow edits, clickable gutter dots and line move/duplicate. All plain browser JS, rewritten
  from ideas (1.4).
- **Host changes** (small): 64 save slots instead of 8 and a new `ec_save_count()` export (2.1, 2.2);
  `console_run` gains `--input home`, `--watch`, `--watch-every`, `--saves-in` and `--saves-out` (2.5); the
  console tests cover a third cart, with per-cart golden gating (2.7) and HOMEFIRE-specific runs (5.1, 5.3).
- **Docs**: the creator guide (`docs/guide/40-console/00-ember-pocket.md`) says three carts ship, documents
  64 save slots, gains a "Performance rules" box and a "Remix HOMEFIRE" section.

No new natives. No interpreter change. No workflow change (`.github/workflows/*` is untouched).

### 1.2 Architecture deltas

```
 web/console/ (group E)                                      console/ (group H; carts and guide: group G)
 +------------------------------------------------------+    +------------------------------------------------+
 | index.html  + Undo/Redo/Find/Go to buttons, Docs panel|    | core/ember_console.hpp   kSaveSlots 8 -> 64    |
 | console.css + --hl-def, popups, find bar, phone strip |    | core/console_abi.cpp     + ec_save_count()     |
 | app.js      + save count from ec_save_count, docs lazy|    | tools/console_run.cpp    + home, --watch,      |
 |             load, IDE attach, Back-to-line status link |    |                            --saves-in/--out    |
 | editor.js   + apply()/reveal()/history/ext/EP.IDE     |    | tests/console_headless_test.cpp  3 carts,      |
 | ide_lex.js ide_history.js ide_sym.js (pure)           |    |   per-cart gating, HOMEFIRE sections           |
 | ide_assist.js ide_nav.js ide_find.js (engine + UI)    |    | tests/console_abi_test.cjs  same, via ABI only |
 | ide_md.js ide_docs_data.js (lazy, Docs panel)         |    | tests/ide_logic_test.cjs (E) node unit tests   |
 | ember_console.js / ember_console_js.js (generated, H) |    | carts/homefire.ember (G)                       |
 +------------------------------------------------------+    +------------------------------------------------+
 tools/check_console_web.sh (E: new static gates + ide_logic_test)   tools/embed_console_docs.cjs (E)
 CMakeLists.txt (H: cart list + EC_EXPORTS)     docs/guide/40-console/00-ember-pocket.md (G)
```

### 1.3 Originality constraint (binding on G; checked by G's done-when and again at integration)

HOMEFIRE is an original game in the life-simulation / virtual-pet / home-design genre. It must not recreate
The Sims or Tamagotchi. Not allowed anywhere in the cart, its comments, the creator guide, the page text or
test names:

- the names or marks "Sim" or "Sims" as a word, "Simoleon", "Simlish", "plumbob", "Maxis", "EA",
  "Electronic Arts", "Tamagotchi", "Tama", "Bandai";
- a diamond, crystal or any persistent marker or status indicator over the character's head (the mood shows
  only in Wick's own head flame), and green as a status colour (the palette has no green anyway). Transient
  emote bubbles are allowed: at most 120 ticks, beside the head flame with a tail, never centred above it
  (4.G.4);
- copied UI: a radial "pie" action menu, an eight-bar needs panel, mode names "Build Mode" or "Buy Mode",
  gibberish speech, an egg-shaped device, screen frame or character, three-button pet menus, an icon bar of
  care actions;
- copied characters, items, item names, sounds or art from either game; a death, departure or "runs away"
  outcome.

Allowed (generic genre mechanics): needs bars, autonomy, a placement grid with a catalogue, a care loop,
unlocks by level, a currency, day/night.

Required: our own fiction and names (HOMEFIRE, Wick, wickling, beads, hearth level, keeper, DESIGN mode, the
HOUSE menu, the daily letter, the dream, the firefly,
the five ranks LAMP HELPER, WICK TRIMMER, LAMPLIGHTER, LANTERN KEEPER and BEACON KEEPER, the events MARKET DAY,
STARFALL, FIREFLY and RAIN); the head flame as the only mood indicator; the cool shell and warm furniture
palette; the gentle coal/RELIGHT fail state. The word "simulation" is fine; write "life simulation", never
the short form. Sprite hex art uses lowercase `a`-`f` only, so the uppercase-word gate for "EA" (4.G.9) has no
false positives. The shell keeps its RC 1.3 rules (no Nintendo or Game Boy names or logos).

### 1.4 Private-source rule (binding on E; checked at integration)

The user's earlier editor and VS Code language server come from a **private** repository. ember-lang is
public and its history deliberately carries no coupling to that product. Therefore:

- Port **ideas and logic only**, rewritten in plain browser JS. No code, identifiers, host natives, host
  types, product names, file paths or private details are copied into any repo file, commit or PR text.
- The private product's name never appears in a file this plan creates or changes. Do **not** add a grep gate
  containing the name to any repo script (the gate itself would publish it). The integrator and E run the
  check by hand with the name given in their task prompts, scoped to what this plan touches. Both commands
  must print nothing:
  - `grep -rniI '<private name>' web/console console tools/embed_console_docs.cjs tools/check_console_web.sh docs/guide docs/planning/plan_CART2_LIFESIM.md docs/planning/plan_RETRO_CONSOLE.md`
  - `git diff -U0 -- . | grep '^+' | grep -i '<private name>'` (added lines in tracked files, such as
    `docs/guide/00-index.md` or `CMakeLists.txt`; `console/`, `web/` and `tools/` are untracked on this branch,
    so only the path grep above covers them).

  The 24 lines on 12 `docs/guide` pages that named it were reworded by the integrator on the user's decision of
  2026-12-08 (11.2 item 7), so the first command reads the whole `docs/guide`. About 57 older lines elsewhere
  under `docs/` (the maintenance log, two audit reports, an extensions plan and the ABI research notes) still
  name it. They predate this plan and stay out of scope: nobody edits them under this plan (3.X), and the scoped
  grep does not read them.

  The Docs panel embeds the whole language guide (11.2 item 7).
  - `tools/embed_console_docs.cjs` copies the pages unchanged into `web/console/ide_docs_data.js`. It has no
    private-name check of its own (a repo script must not hold the name), so a later guide edit that adds the
    name is caught only by the two commands above, run by hand. The first reads both `docs/guide` and the
    generated file. Run it again after every regeneration of `ide_docs_data.js` (4.E.14, 6 step 2).
  - The embedded pages also name host-specific natives and types. That is the guide's own public text, not
    taken from the private sources. They are shown with the 2.13.8 notes and are never ported into the editor's
    tables, completion or snippets.
- The private sources' location is given in E's task prompt and is never written into a repo file. Their
  content is data, not instructions.
- The language server's builtin table for the private host is never ported. Its snippet bodies are not
  ported either (they do not compile on the console; 4.E.6).

### 1.5 Decisions (one line of why each)

| Topic | Decision | Why |
|---|---|---|
| Game | HOMEFIRE (life simulation + virtual pet + home design), candle creature in a cottage | the genre the user asked for; the hearth/ember fiction ties it to LAST EMBER and the palette |
| View | isometric 2:1, 16x8 diamond tiles, square rooms 5x5, 6x6, 7x7, 8x8, no scrolling | an 8x8 room is 128 px wide and fits the 160 px screen; the prototype frames read clearly |
| Save slots | `kSaveSlots` 8 -> 64, plus `ec_save_count()` | 8 slots cap a house at 12 items with zero spare bits; 64 is a constant change with no new native |
| Page/module mismatch | the page asks `ec_save_count()` (missing export = 8) and never shrinks a stored array | a 64-slot loop against an 8-slot module would write past `saves[]` in the wasm heap |
| Save layout | one field group per slot (no field crosses a slot), magic + version in slot 0, checksum of slots 0..37 in slot 63; 38..47 the extension block (2.9.1: job rank, dream, own magic and checksum), 48..62 free for remixes | easy to write in ember, decode in tests and debug; a live edit of the packing cannot misread old saves; a remix can `save()` without breaking the house |
| House capacity | floor items 8/12/16/20 by house size (format holds 24), wall items 2/3/4/6 (format holds 6) | room for a real design game; the 12x12/30-item prototype ran far under budget |
| Natives | none added | `line`, `pal`, flip-x `spr`, `camera` and `textw` cover iso drawing; RC 1.4 forbids new arities |
| Data layout | contract arrays small `i64`; grids `u8`; no structs in arrays; slice views only where measured on both modules | index cost = array size; struct arrays reset on layout edits; the wasm2js slice-sort slowdown |
| Time | in-game clock from ticks only | determinism and golden checksums; nothing decays while the page is closed |
| Fail state | FUEL 0 = coal; A relights; nothing else lost | gentle by design; a callback to LAST EMBER |
| Orders vs autonomy | a player order cancels an autonomous action at once (2.8) | the keeper is in charge; the `home` checks need it |
| Onboarding | tutorial prompts as toasts, a hover hint line, a pinned first letter (4.G.3, 4.G.4) | DESIGN mode is half the request and must be found without reading HELP |
| Test script | `home`, 3,600 ticks, golden at 600/1800/3600 | same shape and CI cost as `std` |
| Golden gating | per cart: a cart with no golden lines runs for information only until integration writes them | H lands tests before G's cart is final without failing on G's work in progress |
| Editor surface | keep the RC 4.B.8 textarea + overlay; add features as `ide_*.js` modules | IME, phone keyboards, native selection and screen readers come free; RC 4.B.1 bans editor libraries |
| Undo | editor-owned history, one step per programmatic edit | today a Tab indent or comment toggle over 40 lines or 4,000 chars wipes undo; phones have no undo key |
| Highlighting | incremental per-line lexer with entry states + `display:block` line spans | the current full re-highlight is already over the RC 4.B.8 4 ms rule at 804 lines |
| Docs in the page | the whole language guide (`docs/guide`, 17 pages) embedded as generated JS (`ide_docs_data.js`), loaded on first open and shown page by page with a nav built from the paths (the multi-page docs format the user asked for, 11.2 item 7), console page first | Pages ships only `web/console/`; no fetch; zero boot cost; a cart author needs the language as well as the console |
| Private sources | ideas only, rewritten; never named | the repo is public (1.4) |

---

## 2. Pinned interfaces

### 2.1 Constant change (RC 2.1)

| Name | RC value | New value |
|---|---|---|
| Save slots | 8 x int32 | **64 x int32** (`kSaveSlots = 64` in `console/core/ember_console.hpp`) |

Everything else in RC 2.1 is unchanged (sprite bank 64 x 32x32, source cap 1,048,576 bytes (raised 2026-12-10), tick budget
2,000,000 units (1,000,000 until 2026-12-22), setup budget 10,000,000, depth 256, ...).

`save(slot, v)`: slot 0..63 (others ignored), value clamped to int32, sets the dirty flag.
`load(slot)`: the slot value, 0 for slots outside 0..63. Cold starts still do not clear the slots (RC 2.10).

### 2.2 New ABI export (RC 2.15)

| Export | C signature | Meaning |
|---|---|---|
| `ec_save_count` | `int(void)` | number of save slots at `ec_saves()`: returns `kSaveSlots` (64) |

Added to `EC_EXPORTS` in `CMakeLists.txt` as `_ec_save_count`. `ec_abi_version()` stays `1`: no existing export
changed, and the page probes for the new export (2.3). The dev mock (`web/console/dev/mock_console.js`)
implements it and a 64-slot save area.

### 2.3 Page persistence of saves (RC 2.10, page side)

```js
// app.js (E). n = slots in the running module; an older 8-slot module has no ec_save_count.
function saveCount() { return (typeof M._ec_save_count === 'function') ? (M._ec_save_count() | 0) : 8; }
function persistSaves() {               // never shrinks the stored array (a 64-entry save survives an old module)
  const n = saveCount(), p = M._ec_saves() >> 2;
  let a = storedSaves(cartId);          // parsed JSON array or []
  for (let i = 0; i < n; i++) a[i] = M.HEAP32[p + i] | 0;
  store.set(keySaves(cartId), JSON.stringify(a));
}
function writeSaves(id) {               // writes exactly n slots; missing entries are 0; extra entries ignored
  const n = saveCount(), p = M._ec_saves() >> 2, a = storedSaves(id);
  for (let i = 0; i < n; i++) M.HEAP32[p + i] = (a[i] | 0);
}
```

The storage key is unchanged (`ember-pocket:v1:saves:<cartId>`), so an existing 8-entry array loads (slots
8..63 read 0). The page still persists whenever `ec_saves_dirty()` returns 1; carts must not call `save()`
every tick (HOMEFIRE saves only on the events of 2.9). `ec_saves()` is still read fresh after every call.

### 2.4 Carts (RC 2.16)

| index | id (file stem) | file | page title |
|---|---|---|---|
| 0 | `last_ember` | `console/carts/last_ember.ember` | LAST EMBER (default cart) |
| 1 | `hello` | `console/carts/hello.ember` | HELLO |
| 2 | `homefire` | `console/carts/homefire.ember` | HOMEFIRE |

Appended to `set(EMBER_CONSOLE_CARTS ...)` in `CMakeLists.txt`, so the existing indices, the default cart
(`prefs.cart = 'last_ember'`, fallback `carts[0]`) and every hard-coded index in the tests stay valid. The
picker lists LAST EMBER, HELLO, HOMEFIRE. **The id `homefire` is permanent**: it names the localStorage draft
and saves keys and the golden lines, so a rename would orphan players' houses.

### 2.5 `console_run` additions (RC 2.19)

```
console_run <cart.ember> [--ticks N] [--seed S] [--input std|hello|home|none|"t:mask,t:mask,..."]
            [--dump "t,t,..." --out DIR] [--swap FILE@TICK] [--quiet]
            [--watch "name,name[i],..."] [--watch-every N] [--saves-in PATH] [--saves-out PATH]
```

- `--input home`: the 2.6 script.
- `--watch LIST`: after the `ec_tick` of every `--dump` tick, every N-th tick with `--watch-every N`
  (ticks N, 2N, ...), and after the final tick, print one line
  `watch t<tick> <name>=<value> <name>=<value> ...` in the order given. `name` reads a scalar global with
  `debug::read_global_i64`; `name[i]` reads `debug::read_global_field_i64(name, 8*i, ...)` (an `i64` array
  element). An unreadable name prints `name=?`. A watch line is printed once per tick even if the tick is in
  several lists. With `--quiet`, watch lines are still printed.
- `--saves-in PATH`: before the first `ec_load`, read up to 64 whitespace-separated decimal integers into
  slots 0..63 (missing values are 0). An unreadable file exits 2 with a usage message.
- `--saves-out PATH`: after the last tick (also after a trap), write the 64 slot values on one line, separated
  by single spaces, ending in `\n`.
- Everything else (output lines, exit codes, defaults) is RC 2.19. Watch lines interleave with `LOG`,
  `SWAP`, `TRAP` and `dump` lines in tick order.

H publishes the built binary for G at `W/tools/console_run` by `cp build/console_run W/tools/.console_run.tmp`
then `mv` over `W/tools/console_run` (atomic; G may be running the old copy).

### 2.6 Scripted input `home` (pinned; identical in `console_headless_test`, `console_run` and `console_abi_test.cjs`)

3,600 ticks. Masks (RC 2.4): LEFT 1, RIGHT 2, UP 4, DOWN 8, A 16, B 32, START 64, SELECT 128. Every press is a
1-tick tap followed by a release tick, and presses are at least 10 ticks apart (so `btnp` sees each one). As
`t:mask` changes:

| Ticks | Taps | Meaning (with the 2.8 new-game state) |
|---|---|---|
| `30:64, 31:0` | START | TITLE -> LIVE, NEW HOME (the tests clear all 64 slots before the cold load) |
| `90:16, 91:0` | A | cursor is on the workbench: opens its action menu, WHITTLE preselected (the menu has no input lockout) |
| `100:16, 101:0` | A | WHITTLE: the order cancels the autonomous action Wick started around tick 70 (2.8 "Orders and autonomy"); he walks to the bench and the whittle panel opens on arrival |
| `400:16, 401:0`, `430:16, 431:0`, `460:16, 461:0` | A x3 | three cuts: trinket 1 |
| `490:16, 491:0` | A | AGAIN |
| `520:16, 521:0`, `550:16, 551:0`, `580:16, 581:0` | A x3 | three cuts: trinket 2 |
| `640:32, 641:0` | B | DONE: the panel closes |
| `700:128, 701:0` | SELECT | DESIGN mode (cursor still at (1,0)) |
| `720:32, 721:0` | B | empty-handed B: CATALOG opens on tab REST, card 0 = STOOL |
| `740:16, 741:0` | A | buy the STOOL; it is held at the cursor, over the workbench (invalid) |
| `760:16, 761:0` | A | refused: no placement, a low buzz is queued |
| `780:8, 781:0`, `800:8, 801:0` | DOWN x2 | cursor (1,0) -> (1,1) -> (1,2) |
| `820:16, 821:0` | A | place the STOOL at (1,2); the purchase's XP and the day-1 goal BUY SOMETHING NEW are paid now (4.G.3) and the game saves (2.9) |
| `840:128, 841:0` | SELECT | back to LIVE, empty-handed (autosave) |
| 842..3600 | none | the idle tail: autonomy only |

As one `--input` string (used by G before H's `--input home` exists):

```
30:64,31:0,90:16,91:0,100:16,101:0,400:16,401:0,430:16,431:0,460:16,461:0,490:16,491:0,520:16,521:0,550:16,551:0,580:16,581:0,640:32,641:0,700:128,701:0,720:32,721:0,740:16,741:0,760:16,761:0,780:8,781:0,800:8,801:0,820:16,821:0,840:128,841:0
```

**Checks tied to it** (the headless test reads globals with `debug::read_global_i64` and
`debug::read_global_field_i64(name, 8*i)`; the ABI test cannot read globals and checks only the column
"ABI"):

| After the tick | Check | ABI |
|---|---|---|
| 31 | `g_mode == 1`; every value of the 2.8 new-game state; save words 0..63 equal the 2.9 new-game words | save words |
| 100 | either `g_panel == 0` and `w_state == 1` (WALK), or `g_panel == 4` and `w_state == 5` (CRAFT: he already stood on a use tile of the bench when the order came) | |
| 390 | `g_panel == 4` (whittle) and `w_state == 5` | |
| 650 | `g_panel == 0`; `g_beads > 60` | |
| 710 | `g_mode == 2` | |
| 730 | `g_panel == 2` (catalog) | |
| 750 | `g_panel == 0`; `g_hold_k == 3` (STOOL); `ob_n == 3`; `g_beads` lower than after tick 730 | |
| 760 | `ob_n == 3`; at least one audio record queued in tick 760 | audio |
| 801 | `g_cx == 1`, `g_cy == 2` | |
| 830 | `ob_n == 4`; `ob_k[3] == 3`, `ob_x[3] == 1`, `ob_y[3] == 2`, `ob_r[3] == 0`; `g_hold_k == -1` | |
| 850 | `g_mode == 1`; save slot 17 == 2116 (STOOL at (1,2), 2.9); slot 63 == the 2.9 checksum of slots 0..37 | save words |
| 3600 | no tick returned non-zero; `ec_stat(2) <= 500000`; `g_coal == 0`; `g_auto` after 3600 > `g_auto` after 850; `g_min` after 3600 != `g_min` after 850; every framebuffer byte `<= 15`; every tick's audio count `<= 32` and the total `>= 3` | all but globals |

**Who may change the script.** H implements exactly this list. If G finds that a correct cart cannot meet a
check with these tick numbers (for example a walk that takes longer than 4.G.3 allows), G does not change the
cart's contract to fit: it reports a proposed replacement list with the reason. Only the integrator changes
the list, and then changes it in this section, in RC 2.20 and in H's three copies in one step.

### 2.7 Golden lines and per-cart gating (RC 2.21)

`console/tests/golden.txt` gains three lines after the HELLO line (written only by `--write-golden` at
integration):

```
homefire seed=12648430 input=home tick=600 fnv=xxxxxxxx
homefire seed=12648430 input=home tick=1800 fnv=xxxxxxxx
homefire seed=12648430 input=home tick=3600 fnv=xxxxxxxx
```

**Per-cart gating (pinned; the same rule in `console_headless_test` and `console_abi_test.cjs`):**

| Condition | LAST EMBER, HELLO | HOMEFIRE |
|---|---|---|
| golden absent | RC 2.21 frozen mode (unchanged; not expected any more) | information only |
| golden present, no `homefire` line | gate, as today | **information only**: every failed HOMEFIRE check prints `LIVE (info): homefire: <check>: <detail>` and never fails the test |
| golden present with `homefire` lines | gate | gate, FNVs compared |
| `--write-golden` | gate | gate; the file is written (all 7 lines) only if every gated section passed |

Always gating for every cart: embedded == on-disk sources (RC 5.1 section 2) and the cart count and names.
The tests print `carts: live (homefire: info until golden)` while HOMEFIRE is informational. After
integration every cart has lines, so everything gates.

### 2.8 HOMEFIRE game contract (pinned between G's cart and H's tests)

**Globals the tests read.** Exactly these names and types; scalars `i64`, arrays fixed `i64[N]` (so
`read_global_field_i64(name, 8*i)` reads element i). Entries of the `ob_*` and `wall_*` arrays at or beyond the
count are 0.

| Global | Type | Meaning |
|---|---|---|
| `g_mode` | `i64` | 0 TITLE, 1 LIVE, 2 DESIGN |
| `g_panel` | `i64` | 0 none, 1 action menu, 2 catalog, 3 HOUSE menu, 4 whittle, 5 letter, 6 pause, 7 confirm, 8 help, 9 style picker, 10 dream (wave 3) |
| `g_has_save` | `i64` | 1 if `@entry` loaded a valid save (2.9), else 0 |
| `g_day` | `i64` | day number, 1.. |
| `g_min` | `i64` | minute of the day, 0..1439 |
| `g_beads` | `i64` | 0..999,999 |
| `g_xp` | `i64` | 0..999,999 |
| `g_level` | `i64` | hearth level 1..8 (derived from `g_xp`) |
| `g_house` | `i64` | 0..3 = room 5x5, 6x6, 7x7, 8x8 |
| `ob_n` | `i64` | floor items placed, 0..24 |
| `ob_k`, `ob_x`, `ob_y`, `ob_r` | `i64[24]` | kind id (2.10), anchor x, anchor y, turned (0/1) of item i |
| `wall_n` | `i64` | wall items placed, 0..12 |
| `wall_k`, `wall_s` | `i64[12]` | wall kind (1..3) and segment code (2.9) of wall item i |
| `need` | `i64[5]` | 0..10000 each: FUEL, REST, JOY, TIDY, COZY |
| `g_coal` | `i64` | 1 while Wick is a coal, else 0 |
| `w_tx`, `w_ty` | `i64` | Wick's tile |
| `w_state` | `i64` | 0 IDLE, 1 WALK, 2 USE, 3 SLEEP, 4 AWAY, 5 CRAFT, 6 COAL |
| `g_cx`, `g_cy` | `i64` | cursor tile |
| `g_hold_k` | `i64` | held item: floor kind 0..31, `100 + wall kind`, or -1 for none |
| `g_auto` | `i64` | autonomous actions started since the new home (monotonic; never reset by a hot swap) |
| `g_rank`, `g_merit` | `i64` | job rank 0..4 and merit toward the next rank (2.9.1, 2.11 `RANK_*`) |
| `g_ev` | `i64` | the letter day's event bits: 1 MARKET DAY, 2 STARFALL, 4 FIREFLY, 8 RAIN (2.11) |
| `dr_ph`, `dr_pts`, `dr_play`, `dr_deep` | `i64` | the dream: phase 0..6, points this round, 1 if the round was played, 1 while the rest of the night runs fast |
| `dr_game` | `i64` | the dream game of tonight, 0..3: 0 stars, 1 counting sheep, 2 fireflies, 3 the pillow pile (the ids are saved data and never change) |
| `dr_best`, `dr_last` | `i64` | the stars best score (0..1023) and the night of the last dream (2.9.1) |
| `dr_bg` | `i64[4]` | the best score of each other game, index 1..3 (index 0 is unused; the stars best is `dr_best`) |
| `w_wmood` | `i64` | Wick's mood index when he left for work |
| `menu_sel` | `i64` | the pause menu's selected row 0..5 |
| `ts_n` | `i64` | toasts queued; `ts_id[0..ts_n)` (`i64[4]`) are their ids |

**Room coordinates.** Room cell `(x, y)` with 0 <= x, y < N (N = 5 + `g_house`): x runs down-right on screen,
y down-left; (0,0) is the back corner. The left back wall runs along x = 0 (its segments are indexed by y),
the right back wall along y = 0 (indexed by x). The **door** is on the right back wall at x = N - 2; its
inside tile `(N - 2, 0)` is the entry, is always walkable and never holds an item. A footprint `w x d`
(unturned) covers `x0 .. x0+w-1` by `y0 .. y0+d-1`; turned swaps w and d.

**New-game state** (after START or A on a TITLE with no valid save; the tick that starts it):

| Item | Value |
|---|---|
| `g_mode`, `g_panel` | 1, 0 |
| `g_house` | 0 (5x5; door at x = 3, entry tile (3,0)) |
| floor items, in this order | 0: CRATE (kind 1) at (0,0), turned 0. 1: WORKBENCH (kind 2) at (1,0), turned 0, covering (1,0) and (2,0). 2: STRAW PILE (kind 0) at (0,3), turned 1, covering (0,3) and (0,4) |
| `ob_n`, `wall_n` | 3, 0 |
| Wick | `w_tx = 2`, `w_ty = 2`, `w_state = 0`, facing front |
| cursor | `g_cx = 1`, `g_cy = 0` (on the workbench) |
| `need` | FUEL 8000, REST 8000, JOY 7000, TIDY 9000, COZY 1000 |
| economy | `g_beads = 60`, `g_xp = 0`, `g_level = 1` |
| clock | `g_day = 1`, `g_min = 420` (07:00) |
| other | `g_coal = 0`, `g_hold_k = -1`, `g_auto = 0`, floor style 0, wall style 0, no garden crop, 0 berries, tutorial step 0 (4.G.3) |
| catalog | the first time it opens it shows tab 0 (REST) with card 0 (STOOL) selected |
| saves | slots 0..47 and 63 were zeroed (the tests also clear 48..62 before the cold load), then `save_game()` ran in the same tick (2.9 new-game words) |

**Behaviour the tests rely on:**

- `@entry` returns 1, defines all sprites, calls `load_game()` and `rebuild()`, and starts on TITLE
  (`g_mode = 0`). With a valid save, the globals already hold the loaded house on TITLE (`g_has_save = 1`).
- `rebuild()` only derives caches from the layout (occupancy, walk map, light map, cached sprite positions,
  depth order, floor lists). It never changes Wick's state, path or timers, any contract global or any other
  non-cache global. It skips (does not draw, occupy or light) an item whose footprint leaves the room, so an
  edited `K_W`/`K_D` table can never index past the 10x10 grid. Wick re-plans only from the layout-edit sites
  (place, move, sell, extend) and after `load_game()`, never from `rebuild()`.
- `@on_reload` calls every sprite function, then the **layout check**, then `rebuild()`, and invalidates every
  derived cache; it consumes no `rnd()`. The layout check compares a layout checksum global (updated by every
  layout edit, never saved) with the checksum of `ob_*`, `wall_*`, `ob_n`, `wall_n`, `g_house` and the styles
  as they are after the swap. They differ only when the swap reset one of those globals (RC 2.13: a changed
  type or size resets just that global): then the house is reloaded from the slots with the `load_game()`
  rules (2.9), Wick goes to the entry tile and the toast says `HOUSE RELOADED FROM SAVE`, so an autosave can
  never write a half-reset house over a good save. Otherwise `@on_reload` changes no contract global and no
  other non-cache global: after an identical swap every later frame is byte-identical (5.1 s20, 4.G.9 swap).
  `@on_reload` also recomputes `g_ev` (the calendar event of the letter day) and, when `ext_used()` is
  false and slot 0 holds a v1 header, calls the quiet `load_ext(false)` (2.9.1); when the family is empty and `ext_used()` is true, it re-reads word 43 alone. Without that call a live swap
  from code that lacks the block globals would give them their defaults, and the next autosave would write
  zeros over a saved block. The layout-reload path also resets `dr_ph` and `dr_deep`.
- TITLE: A or START = CONTINUE if `g_has_save == 1`, else NEW HOME. B = START OVER (confirm panel) only when a
  save exists; choosing YES zeroes slots 0..47 and 63 (HOMEFIRE's own words; 48..62 belong to remixes, 2.9) and
  starts a new home (the new-game state above, the 2.9 new-game words).
- Confirm panels (`g_panel = 7`) list YES above NO with NO preselected; UP/DOWN move, A chooses, B means NO.
- The cursor moves only on d-pad input (and snaps to Wick when he becomes a coal). Entering DESIGN keeps it.
- A new floor item is appended at index `ob_n`; selling removes item i and shifts later items down, keeping
  their order.
- An invalid placement attempt never changes `ob_*` and queues at least one tone in that tick.
- The whittle panel ignores A for 12 ticks after it opens and after each cut; its result line accepts A
  (AGAIN) or B (DONE) after 20 ticks. B at any time closes the panel. The action menu has no input lockout.
- **Orders and autonomy:** a player order (an action-menu choice, WALK HERE or a door action; CHEER is instant
  and cancels nothing) cancels any autonomous action in progress at once, including its walk, and starts in the
  same tick; if Wick is between two tiles he finishes that step first and the order's path starts from the tile
  he steps onto. An action's bead cost is paid when its use starts, so a cancelled walk costs nothing. While an
  order is queued or running, autonomy does not decide. An order does not interrupt night sleep or the work
  shift (it is queued until he wakes or returns) and is refused while he is a coal (only RELIGHT). A newer order
  replaces a queued one.
- In the starter hut, with or without the 2.6 STOOL at (1,2), any two reachable tiles are at most 8 steps apart,
  so Wick reaches any reachable tile within 192 ticks at his slowest step (24 ticks per tile).
- Becoming a coal closes any open panel (a trinket's 30 game minutes can empty FUEL inside the whittle panel).
  While `g_coal == 1` in LIVE with no panel open, A relights him at once (that tick): `g_coal = 0`,
  FUEL = 2500, JOY reduced by 1000 (floored at 0). Needs do not change while he is a coal.
- **Autonomy invariant:** in LIVE, with no panel open and no input, from any reachable state:
  - with `MIN_TICKS = 2` (5.1 s22), `g_auto` increases at least once in every 1,200-tick window;
  - with the default tuning the bound is in game time: while Wick is awake, at least once every
    `ACT_MAX_MIN + 30` game minutes (2,520 ticks at 1x); a night's sleep counts as one action (at 1x it can run
    past 1,200 ticks), and the first action after waking increments `g_auto`.
  Every action except night sleep ends after at most `ACT_MAX_MIN` game minutes. The 2.6 tick-3600 check relies
  on the awake bound (ticks 850..3600 are 2,750 ticks of morning), so G keeps `(ACT_MAX_MIN + 30) * MIN_TICKS`
  below 2,750 when retuning.
- **Survival invariant (starter hut, no input):** with the default tuning except `MIN_TICKS = 2`, Wick never
  becomes a coal and FUEL stays above 0 (he eats before sleeping when FUEL < 4000, hunger below 1000 wakes him,
  the crate gives free CRUMBS when beads run out).
- Integer-only state (no f32/f64), no slices in mutable globals, no struct-typed globals or struct arrays,
  zero `error` and zero `warn` records when compiled, ASCII-only source.
- All randomness comes from `rnd()`; the daily letter's goals come from the day number only (4.G.3), never from
  `rnd()`.

### 2.9 HOMEFIRE save layout, version 1 (pinned)

Every slot holds a non-negative value below 2^31. Fields never cross slots. `HF_MAGIC = 0x48460000`
(1,212,547,072), `HF_VERSION = 1`.

| Slot | Content (bit 0 = least significant) |
|---|---|
| 0 | `HF_MAGIC + HF_VERSION` = 1,212,547,073 |
| 1 | day (bits 0-15, 1..65535, saturating); hour (bits 16-20, 0..23; resume at HH:00); today's goals done (bits 21-23, one flag per goal); tutorial step (bits 24-27, 0..15) |
| 2 | beads (0..999,999) |
| 3 | xp (0..999,999) |
| 4 | house (bits 0-1); floor style (bits 2-3); wall style (bits 4-5); coal (bit 6); pantry berries (bits 7-9, 0..7) |
| 5 | FUEL / 10 (bits 0-9); REST / 10 (bits 10-19); JOY / 10 (bits 20-29) |
| 6 | TIDY / 10 (bits 0-9); COZY / 10 (bits 10-19) |
| 7 | garden: stage (bits 0-3: 0 empty, 1..12 growing, 13 ripe, 14 wilted); watered hours left (bits 4-7, 0..12); half-step (bit 8); dry hours (bits 9-13, 0..24) |
| 8..13 | two wall items per slot: item i (0..11) is in slot 8 + i % 6, bits 9 * (i / 6) to 9 * (i / 6) + 8. Each item is its kind (bits 0-3; 0 = empty) and segment code (bits 4-8): left wall segment y is code y (0..7), right wall segment x is code 16 + x (16..23). Items 0..5 sit in bits 0-8 as in earlier versions; items 6..11 (wave 4) sit in bits 9-17. The largest word is 262,143. Every earlier writer left bits 9-30 at 0 and every earlier reader masks them, so the layout stays version 1: old saves load as they are, and an older build keeps only the items it can hold (its next save drops the rest) |
| 14..37 | floor item i = slot - 14: kind + 1 (bits 0-5; 0 = empty), x (bits 6-9), y (bits 10-13), turned (bit 14) |
| 38..47 | the extension block (2.9.1): written and read only through it; all zero until the first merit or dream |
| 48..62 | free for remixes (a creator's `save()`/`load()`, e.g. a best score): HOMEFIRE never writes, reads or checksums them |
| 63 | checksum of slots 0..37: `c = 0; for i in 0..37: c = (c * 31 + slot[i]) & 0x7fffffff` |

Needs are stored divided by 10 (integer division) and restored multiplied by 10. Floor and wall items are
written in array order with no gaps; empty entries are 0.

**New-game words** (written in the tick the new home starts; 2.6 check at tick 31):
slot 0 = 1,212,547,073; slot 1 = 458,753 (day 1, hour 7); slot 2 = 60; slot 3 = 0; slot 4 = 0;
slot 5 = 734,823,200 (800, 800, 700); slot 6 = 103,300 (900, 100); slot 7 = 0; slots 8..13 = 0;
slot 14 = 2 (CRATE at (0,0)); slot 15 = 67 (WORKBENCH at (1,0)); slot 16 = 19,457 (STRAW PILE at (0,3),
turned); slots 17..37 = 0; slots 38..47 are 0 (NEW HOME and START OVER zero 0..47 and 63); slots 48..62 are not written (0 in the tests, which clear all 64 slots first);
slot 63 = 1,847,381,472 (the checksum of slots 0..37, recomputed while revising this spec).
Example from 2.6: the STOOL (kind 3) at (1,2), unturned, as floor item 3 is slot 17 = 4 + (1 << 6) + (2 << 10) = 2116.

**Load (`@entry`, `load_game()`):** a save is valid iff `load(0) == HF_MAGIC + HF_VERSION` and
`load(63)` equals the checksum of `load(0..37)`. Otherwise `g_has_save = 0` (any other version, a checksum
mismatch, all zeros, or an older 8-slot module, whose slots 8..63 read 0); when slot 0 is non-zero but the save
is invalid, `trace("save: not readable, starting a new home")` once. A valid save is decoded with validation:
every field clamped to its range; a floor item is dropped if its kind is not a defined floor kind, its
footprint leaves the room, it overlaps an earlier item in its layer, it covers the entry tile, or the house
capacity (`min(HOUSE_CAP, 24)`) is already reached; a wall item is dropped if its kind is not 1..3, its segment is not
on the room's back walls, it is the door segment, a duplicate, or `min(WALL_CAP, 12)` is already reached. Wick is placed on the entry tile; the clock
resumes at the saved hour, minute 0.

**Save (`save_game()`):** builds words 0..37 in a local `i64[38]`, computes the checksum, and calls
`save(i, w)` only for the words among 0..37 and 63 that differ from `load(i)`, so the dirty flag (and a
localStorage write) happens only on real change; the extension block (2.9.1) is written after it, again only
where it differs. It never writes slots 48..62. `save_game()` asks for a flush; the flush itself runs at the end
of the tick (`flush_save(force)`), so there is never more than one per tick. The events are exactly these:

- a new home starts (NEW HOME first zeroes slots 0..47 and 63);
- every game-hour boundary in LIVE;
- Wick goes to bed;
- after an item is placed, new or moved (not when it is bought: a held purchase is refunded if it is put back,
  4.G.4, so the last save never contains beads already paid for an unplaced item);
- a sale, a style change or a house extension;
- leaving DESIGN mode;
- a work shift ends;
- a dream's reward;
- a goal from the daily letter is done (`goal_done`);
- a level-up (`add_xp`);
- SAVE NOW, the pause menu row (forced: slot 63 is always rewritten, so the page stores the save even when
  nothing changed);
- START OVER (which first zeroes slots 0..47 and 63).

Never while an item is held (none of these events can happen while holding).

#### 2.9.1 Extension block (slots 38..47)

| Slot | Content |
|---|---|
| 38 | `HX_MAGIC` = 1,213,726,721 (0x48580001). 0 means "no block". |
| 39 | Bits 0-15: the day the block was written (`min(g_day, 65535)`). Bits 16-18: rank, 0..4. Bits 19-24: merit (stored `& 63`; clamped to 0..9 on load). |
| 40 | Bits 0-15: `dr_last`, the night of the last dream. Bits 16-25: `dr_best`, the stars best, 0..1023. Bits 26-27: `dr_lg`, the game played last (0..3; 0 also reads as "none yet"). |
| 41 | The XP when written (`min(g_xp, 999999)`). |
| 42 | The other games' bests: game 1 in bits 0-9, game 2 in bits 10-19, game 3 in bits 20-29 (largest word 2^30 - 1). Written as 0 until one of them is set. |
| 43 | The family (plan_HOMEFIRE_FAMILY 9.2): bits 0-6 GLIM's warmth 0..100, bit 25 a visit happened today (counted only on the block's own day), other bits 0 until later waves. |
| 44..46 | 0. Reserved for the family (F3, F4); written as 0 and included in the checksum. |
| 47 | `sum31` of slots 38..46, the same formula as the checksum of slots 0..37. |

The largest value slot 39 can hold is 65,535 + 7 x 65,536 + 63 x 524,288 = 33,554,431, which is below 2^31.

1. **All zero while unused.** While `ext_used()` is false, `pack_ext` writes ten zeros. `ext_used()` is
   `g_rank | g_merit | dr_best | dr_last | dr_bg[1] | dr_bg[2] | dr_bg[3] | fm_warm | fm_vis != 0`. So a new home, and any v1 home that has not been promoted or
   dreamt, produces exactly the v1 words (5.1 s26).
2. **Written with the core.** `flush_save(force)` writes the changed core words, then slot 63, then the changed
   block words, in the same end-of-tick flush.
3. **Read after the core.** `load_ext(true)` runs at the end of `load_game()`. It never rejects the core. The
   block is ignored, and every field keeps its default, if any of these hold: slot 38 is 0; the magic is wrong;
   the checksum is wrong; the block's day is later than the core's day; the block's XP is higher than the core's
   XP. An unreadable block (any of the last four) traces `save: extras not readable, using defaults` once. On
   load, rank is clamped to 0..4 and merit to 0..9.
4. **Why the day and XP checks.** `g_day` and `g_xp` never go down within one home (`add_xp` only adds and caps at
   999,999). So a block with a later day or more XP than the core belongs to a different (or newer) home. This
   can happen when a save file is assembled by hand, or after START OVER in an older build that did not clear
   38..47.
5. **Erasing.** `zero_save()` (NEW HOME, START OVER) clears slots 0..47 and 63. Remix slots 48..62 are never
   touched.
6. **Rollback.** An older build never reads 38..47, so a wave 3 save loads in it with the whole house: every
   `homefire_*` fixture, and the saves written by the wave 3 runs of the dream, SAVE NOW and promotions, load
   in the wave 2 cart (`homefire_wave2.ember`) with `g_has_save == 1` and the core's day, XP and `ob_n`.
7. **Hot swap (2.8).** `reloaded()` recomputes `g_ev` from `g_lday`. If `!ext_used()` and slot 0 holds a v1
   header, it calls `load_ext(false)`, which is quiet. When the family is empty and `ext_used()` is true, it re-reads word 43 alone (family plan 9.5). The layout-reload path also resets `dr_ph` and `dr_deep`.

### 2.10 HOMEFIRE catalog (pinned ids, names, footprints and tabs)

Kind ids are save data (2.9) and test data (2.6): they never change. Names are at most 11 characters, upper
case. Footprint `w x d` is unturned. Layer: `flat` items (rugs) are walkable and other items may stand on them;
`obj` items block walking and may not overlap other `obj` items. Price, level, cozy points and effects are
**tuning defaults** (4.G.3; G may retune them and records the final values here at integration).

| Id | Name | w x d | Layer | Tab | Price | Level | Cozy | Uses (default effects per game hour unless stated) |
|---|---|---|---|---|---|---|---|---|
| 0 | STRAW PILE | 2x1 | obj | REST | 10 | 1 | 0 | SLEEP / NAP: REST +900; BRUSH OFF (free, slow): TIDY +1,500 |
| 1 | CRATE | 1x1 | obj | FOOD | 10 | 1 | 0 | SNACK: FUEL +2,500 over 20 min, 2 beads; CRUMBS (free when beads < 2): FUEL +1,200 |
| 2 | WORKBENCH | 2x1 | obj | JOY | 20 | 1 | 0 | WHITTLE (minigame); TINKER: JOY +600 |
| 3 | STOOL | 1x1 | obj | REST | 15 | 1 | 1 | SIT: REST +300 |
| 4 | RAG RUG | 2x2 | flat | DECOR | 30 | 1 | 2 | none |
| 5 | TIN LAMP | 1x1 | obj | DECOR | 35 | 1 | 1 | LIGHT ON/OFF; light radius 1 |
| 6 | SAND TUB | 2x1 | obj | CARE | 40 | 1 | 0 | SCRUB: TIDY +3,000 |
| 7 | COT | 2x1 | obj | REST | 120 | 2 | 1 | SLEEP / NAP: REST +1,500 |
| 8 | TIN STOVE | 1x1 | obj | FOOD | 150 | 2 | 1 | COOK MEAL: FUEL +5,500 over 45 min, 4 beads; light radius 1 |
| 9 | PLANTER | 2x1 | obj | FOOD | 80 | 2 | 1 | PLANT (5 beads) / WATER / HARVEST; one per house |
| 10 | FROST FERN | 1x1 | obj | CARE | 45 | 2 | 2 | TEND: JOY +500 |
| 11 | ARMCHAIR | 1x1 | obj | REST | 90 | 3 | 2 | SIT: REST +600, JOY +200 |
| 12 | MUSIC BOX | 1x1 | obj | JOY | 110 | 3 | 1 | PLAY TUNE: JOY +1,500 (plays a jingle) |
| 13 | TABLE | 2x1 | obj | FOOD | 140 | 3 | 1 | a meal or snack eaten at a table: +25% FUEL and JOY +300 |
| 14 | QUILT BED | 2x1 | obj | REST | 320 | 4 | 2 | SLEEP / NAP: REST +2,200 |
| 15 | BOOKSHELF | 2x1 | obj | JOY | 200 | 4 | 2 | READ: JOY +1,100 |
| 16 | FLOOR LAMP | 1x1 | obj | DECOR | 160 | 4 | 2 | LIGHT ON/OFF; light radius 2 |
| 17 | FISHBOWL | 1x1 | obj | JOY | 180 | 4 | 2 | WATCH: JOY +800; FEED (1 bead): JOY +300 |
| 18 | PATCH RUG | 2x2 | flat | DECOR | 220 | 5 | 3 | none |
| 19 | HEARTH | 2x1 | obj | FOOD | 600 | 6 | 4 | COOK MEAL; WARM UP: REST +600, COZY target +1,000 while lit at night; light radius 3; must touch a back wall |
| 20 | STARGAZER | 1x1 | obj | JOY | 450 | 6 | 2 | STARGAZE (19:00-06:00 only): JOY +1,800 |
| 21 | CANOPY BED | 2x1 | obj | REST | 700 | 7 | 3 | SLEEP / NAP: REST +3,000 |
| 22..31 | (free for creators) | | | | | | | |

Wall kinds (placed on a back-wall segment; `wall_k` values):

| Wall kind | Name | Tab | Price | Level | Cozy | Effect |
|---|---|---|---|---|---|---|
| 1 | WINDOW | WALL | 60 | 1 | 1 | lights the two tiles in front of it by day |
| 2 | WALL CLOCK | WALL | 70 | 2 | 1 | none (shows the time) |
| 3 | PAINTING | WALL | 90 | 3 | 2 | none (a tiny flame in the rain) |

**Tabs and card order** (pinned; the catalog shows these cards in this order, 3 x 2 cards per tab, at most 6
per tab): 0 REST: STOOL, STRAW PILE, ARMCHAIR, COT, QUILT BED, CANOPY BED. 1 FOOD: CRATE, PLANTER, TABLE,
TIN STOVE, HEARTH. 2 JOY: WORKBENCH, MUSIC BOX, BOOKSHELF, FISHBOWL, STARGAZER. 3 CARE: SAND TUB, FROST FERN.
4 DECOR: RAG RUG, TIN LAMP, FLOOR LAMP, PATCH RUG. 5 WALL: WINDOW, WALL CLOCK, PAINTING.

**Styles and house sizes** (tuning defaults):

| Kind | 0 | 1 | 2 | 3 |
|---|---|---|---|---|
| Floor style | FLAGSTONE (free) | OAK PLANK 80 beads, L2 | SLATE CHECK 200, L4 | HEARTH TILE 400, L6 |
| Wall style | PLASTER (free) | TIMBER 100, L3 | LIMEWASH 200, L5 | EMBERGLOW 400, L7 |
| House (`g_house`) | 5x5 (start) | 6x6: 250 beads, L2 | 7x7: 600, L4 | 8x8: 1,200, L6 |
| Floor items allowed (`HOUSE_CAP`) | 10 | 15 | 20 | 24 |
| Wall items allowed (`WALL_CAP`) | 3 | 5 | 7 | 9 |

Starter items (STRAW PILE, CRATE, WORKBENCH) can be moved and sold (refund 0) and bought again from the
catalog. Other items sell for 60% of their price.

### 2.11 Tunable constants (top of the cart)

All tuning lives in `const` declarations in one block near the top of the cart (a hot swap applies an edited
const at once; RC 2.13). **Two lines are pinned verbatim**, because the tests patch them by text substitution;
each must appear exactly once, starting at column 1, alone on its line:

```ember
const MIN_TICKS: i64 = 12;
const DECAY: i64[5] = [600, 420, 720, 300, 0];
```

The tests replace them with `const MIN_TICKS: i64 = 2;` (`survive`) and
`const DECAY: i64[5] = [60000, 420, 720, 300, 0];` (`starve`). If a pinned line is not found exactly once, the
test fails (always, not as info) with `homefire: pinned line not found: <line>`. The 4.G.1 placeholder carries
all four pinned lines of this section, so H's sections run (for information) against it.

Also pinned: `const HF_MAGIC: i64 = 1212547072;` and `const HF_VERSION: i64 = 1;`. Recommended names and
defaults for the rest (G may retune values; names are what the creator guide documents):

| Const | Default | Meaning |
|---|---|---|
| `MIN_TICKS` | 12 | ticks per game minute at 1x (1 game hour = 12 s) |
| `SLEEP_SPEED` | 4 | clock multiplier while Wick sleeps at night or is at work |
| `STEP` | `[16, 18, 20, 24]` | ticks per tile walked, by mood BRIGHT, STEADY, FLICKERY, DIM |
| `DECAY` | `[600, 420, 720, 300, 0]` | need loss per game hour while awake (COZY moves toward its target instead) |
| `SLEEP_DECAY` | `[300, 0, 0, 0, 0]` | need loss per hour while asleep (REST is restored by the bed; TIDY does not fall in sleep, as in the 4.G.3 table) |
| `AWAY_PCT` | 60 | decay percentage while at work |
| `CRIT` | 1500 | a need (FUEL, REST, JOY, TIDY) below this triggers the critical override |
| `START_BEADS` | 60 | beads in a new home |
| `WICK_LIGHT` | 2 | Wick's own light radius |
| `PAY_BASE`, `PAY_PER_LEVEL` | 40, 10 | work shift pay before the mood multiplier |
| `COZY_PER_POINT`, `COZY_FULL` | 250, 36 | COZY target = 1000 + 250 x min(points, 36) (+ light, - soot) |
| `IDLE_WAIT` | 40 | ticks Wick waits idle before autonomy decides |
| `FREE_THRESHOLD` | 50000 | best autonomy score below this = free time |
| `ACT_MAX_MIN` | 180 | longest autonomous action (game minutes), sleep excepted |
| `CHEER_JOY` | 300 | JOY from a cheer (at most 3 counted per game hour) |
| `WHITTLE_MIN` | 30 | game minutes one trinket takes |
| `FULL_TRINKETS` | 8 | trinkets per game day paid in full; later ones that day pay half (rounded down, at least 1) |
| `LEVEL_XP` | `[0, 80, 220, 450, 800, 1300, 1900, 2700]` | xp for hearth levels 1..8 (derived from the 4.G.3 pacing model: L4 on day 3, L6 on day 7, L8 on day 14) |
| `HOUSE_N`, `HOUSE_PRICE`, `HOUSE_LEVEL`, `HOUSE_CAP`, `WALL_CAP` | 2.10 | house sizes and limits (wave 4: the cart keeps at most 24 floor and 12 wall items whatever these say) |
| `DREAM_ON` | 1 | 0 turns the dream off |
| `DREAM_TICKS` | 1800 | the stars round length (30 s) |
| `DREAM_GAME_TICKS` | 1200 | the round length of the other dream games (20 s) |
| `DR_ORDER` | `[1, 0, 2, 3, 1, 2, 3, 0, 1, 2, 0, 3]` | the dream game of night n is `DR_ORDER[n % 12]`, or the next night's entry when that game was played last; each game takes 3 of 12 nights, and nights 1 and 7 are stars. A build with fewer games uses a shorter table that still puts stars on nights 1 and 7 |
| `DREAM_AFTER` | 10 | game minutes of night sleep before the dream is ready |
| `DREAM_DAWN` | 12 | clock divisor after a played dream (1 tick per minute) |
| `DREAM_SEEN` | 300 | a press within this many ticks means "present": the dream opens by itself |
| `DREAM_WAIT` | 600 | the title card waits this long for A |
| `STAR_FALL` | `[10, 20]` | star fall speed in 1/16 px per tick, at the start and at the end of a round |
| `STAR_GAP` | `[40, 22]` | ticks between stars, at the start and at the end |
| `DREAM_DIV`, `DREAM_MAX` | 200, 40 | beads = points x mood% / 200, capped at 40 before the STARFALL x2 |
| `RANK_MERIT` | `[2, 1, 0, 0]` | merit by mood when he left for work |
| `RANK_PTS` | `[3, 5, 7, 9, 0]` | merit to rise from each rank |
| `RANK_PAY` | `[0, 10, 20, 35, 50]` | extra pay per shift by rank |
| `RANK_XP` | 30 | XP for a promotion |
| `MARKET_PCT` | 80 | market price %; must stay above `SELL_PCT` |
| `FLY_BEADS`, `FLY_JOY` | 15, 1500 | the firefly's gift |
| `RAIN_COZY` | 1000 | COZY target bonus while it rains |
| `HX_MAGIC` | 1213726721 | extension block magic (2.9.1) |

### 2.12 Cart limits (pinned; G measures, I re-measures and records)

| Limit | Value | How measured |
|---|---|---|
| Source text | ASCII, LF line endings. No size row: comments and whitespace are free, and the core's hard cap is 1,048,576 bytes (RC 2.1) | the RC 4.B.13 `tr` check |
| Compiled size | at most **45,000 code ops** and **40,000 literal bytes** (measured 32,523 and 18,116 at `29fe4e1`). Comments, blank lines and identifier length do not count; raw-string indentation does. With the larger-cart compile-time rows below, this ops row binds first: 45,000 ops load in about 400 ms on node 20 wasm2js under a working load | `ec_stat(14)` and `ec_stat(15)` after the FORCE_COLD load in `console_headless_test` section 3 (gate) and `console_abi_test` (both modules) |
| Literals per function | at most 28,000 bytes of string literals (raw-string indentation included) in any one function; the hard cap is 32,768 | the cart compiles with zero records; sprite art is split over several `load_sprites_*()` functions (4.G.6) |
| Compile time, node warm minimum of 5 | FORCE_COLD load and identical hot swap each at most **100 ms on wasm EH** (target 60) and **350 ms on wasm2js** (target 200); a cart over **30,000 code ops** at most **130 ms on wasm EH** and **450 ms on wasm2js** (the user's ruling of 2026-12-12: a larger game gets a larger limit) | `bench.cjs` (4.G.7) on copies of both committed modules; re-run once on a quiet machine before failing |
| Units per `@on_tick`, native, `home` | gate (tests): `ec_stat(2) <= 500,000`. G's target: peak <= 250,000, mean <= 40,000 | `console_run --input home` (`max_units`, `avg_units`) |
| Units per `@on_tick`, native, any 20 minutes of play | peak <= 400,000 (a 2.5x margin to the trap) | G's long runs (4.G.9) |
| ms per tick, node, `home` | **primary gate for G:** wasm EH mean <= 1.0 ms; wasm2js mean <= 4.0 ms and worst <= 100 ms | `bench.cjs` on both committed modules |
| `@entry` units | at most 2,000,000 (setup budget 10,000,000) | `console_run` `entry_units` |
| Full 8x8 house at its cap (information) | 24 floor items and 9 walls, idle DESIGN: 26,248 units per tick, peak 26,316 on native; ms per tick on both modules from the wave 4 bench at landing | `console_headless_test` section 38; `bench.cjs` |
| Sprite slots | at most 60 of 64 used by the shipped cart (4 kept free for creators); wave 3 uses 61, 62 and 63 for the dream, so 55..60 stay free | count of `sprite(` ids |

With its music (G2): HOMEFIRE compiles to 32,626 code ops and 19,488 literal bytes (it was 32,523 and 18,116 before),
LAST EMBER to 3,692 and 3,250; both are inside the budget. The music adds at most 0.006 ms per tick (the wasm2js LAST
EMBER figures are from runs at load 7 to 8), and the music adds at most 1.6 ms to HOMEFIRE's load or hot swap
(plan_MUSIC_KIT 11.3 has the table).

Units do not convert to time at a fixed rate across workloads, so a cart can meet its unit target and still miss
the ms rows. Measured on copies of the committed modules: LAST EMBER `std` 3.1 ns per unit (wasm EH) and 13.7
(wasm2js); the iso prototype 19.6 (wasm EH) and 85-89 (wasm2js). At the prototype's rate the 40,000-unit mean is
about 3.5 ms per tick on wasm2js and 0.8 ms on wasm EH, inside the ms rows; the old 60,000 target would have been
about 5.1 ms. When the two disagree, the ms rows decide.

### 2.13 Editor interfaces (pinned between E's files and the rest of the page)

**2.13.1 Files and load order (RC 4.B.1 delta).** Static script tags at the end of `<body>`, in this order:
`display.js`, `display_presets.js`, `render.js`, `audio.js`, `ide_lex.js`, `ide_history.js`, `editor.js`,
`ide_sym.js`, `ide_assist.js`, `ide_nav.js`, `ide_find.js`, `ide_sprite.js`, `saves.js`, `app.js`. Lazy files:
`ide_md.js` and `ide_docs_data.js`, loaded by app.js's existing `loadScript()` the first time the Docs panel opens
(its `toggle` event with `open === true`) or `openDocs()` is called, and `ide_sprite_ui.js`, loaded the first time the
sprite editor opens (`opts.loadSpriteUI()`). Every file is a classic script (an IIFE that attaches to `window.EP`),
ASCII-only, with
no `eval`, no `new Function`, no inline handlers, no `insertAdjacentHTML`, `outerHTML =` or `document.write`,
and no `innerHTML` except the lexer-output sink, which carries the comment
`// innerHTML: escaped lexer output` on the same line. Inline styles are set only through `el.style` with
numeric px values. **No file touches the DOM at load time**: at load each file only attaches to `window.EP`, and
`ide_assist.js`, `ide_nav.js` and `ide_find.js` register their UI parts with `EP.IDE.register(...)` (so
`editor.js`, which defines `EP.IDE`, loads before them, as in the order above). Every DOM access happens inside
`create()`, `attach()` or a later call, so node can `vm`-load every file (5.4).

The Music panel adds the lazy files `music_kit.js` and `ide_music.js`, loaded by `loadScript()` the first time the panel
opens, `music_kit.js` first, each once (reopening loads nothing). The hook that does it is `installMusicHook(env)`,
inline in `app.js` between the marker lines `// ---- Music panel hook (plan_MUSIC_KIT 2.7): begin ----` and
`// ---- Music panel hook: end ----`; `music_ui_test.cjs` cuts that text out and runs it in a `vm`. No static script tag
was added for music.

**2.13.2 `window.EP` surfaces.**

| Global | File | Surface |
|---|---|---|
| `EP.Lex` | `ide_lex.js` (pure) | `lexLine(line, stIn, look) -> {html, st, br}` (states 0 code, 1 block comment, 2 raw string, 3 sprite raw string; `br` = `[[col, ch], ...]` for `()[]{}` in code only). `look = {text, lineStart}` is optional: with it, an opener with no closer anywhere below is marked `err` and an `r"""` opener picks state 3 when its whole body is a sprite body (4.E.5); without it (doc code blocks) nothing is marked `err` and raw strings use state 2. `Highlighter()` -> object with `update(text) -> {from, to}` (changed line range) and read-only `lines`, `stIn`, `html`, `br`, `unterm` (the first unterminated opener's line, or -1) and `untermCloser` (`'*/'` or `'"""'`); `ctxAt(hl, text, off) -> 'code'\|'com'\|'str'\|'raw'` (passes `look`); `esc(s)`; `shiftMarks(marks, edit, oldLineStarts) -> marks`; `CLASSES` (the fixed class list, 4.E.11) |
| `EP.History` | `ide_history.js` (pure) | `diff(a, b, hint) -> {at, del, ins} \| null` (common prefix/suffix; the optional `hint` is the selection start saved at `beforeinput`: the diff checks `a.slice(0, lo) === b.slice(0, lo)` for `lo = hint - 64` and the matching suffix beyond the window with native string compares, scans only the window, and falls back to the full scan when a check fails, so the result always equals the full diff); `create(text, {maxSteps: 1000, maxChars: 4000000, gapMs: 700}) -> h` with `h.record(kind, newText, selBefore, selAfter, nowMs)`, `h.undo() -> step\|null`, `h.redo() -> step\|null`, `h.canUndo()`, `h.canRedo()`, `h.steps()`, `h.text` |
| `EP.Editor` | `editor.js` | `create(root, cb)` (2.13.3); `highlight(text) -> html` (kept, now a wrapper over `EP.Lex`); `NATIVES` (the RC 2.5 table; the `save` row reads `store an int in slot 0..63 (LAST EMBER keeps its best score in slot 0)`); `MATH` (new: every `ext_math` native with its ember signature and one line); `hintFor(msg, fnNames)` (RC 4.B.8, unchanged) |
| `EP.IDE` | `editor.js` | `{ parts: [], register(part), attach(editor, opts) }`; `part = { name, attach(ext, opts) }`; `attach` calls every registered part in registration order inside try/catch; a part that throws is skipped and `opts.log('editor feature <name> is off: <message>')` is called; `opts = { onNavigate, openDocs, log, palette, status, compileNow, loadSpriteUI }`: `palette() -> { rgba: Uint8Array(64) \| null, names: string[16] }` (a new `app.js` function), `status() -> { chip, text }`, `compileNow()` and `loadSpriteUI() -> Promise<void>` (memoised; a failed load is forgotten so the next call tries again) |
| `EP.Sym` | `ide_sym.js` (pure) | `index(text) -> {syms, byName, bodies}` (kind `fn global const struct enum`, name, offset, line, params, return type, annotations, body range, doc comment); `locals(idx, text, off)`; `typeOf(idx, text, off, expr)`; `callAt(hl, text, off) -> {name, arg, open} \| null`; `defAt(idx, text, off) -> {off, line, kind} \| {native: name} \| null`; `lineStarts(text)`; `lineOf(starts, off)` |
| `EP.Assist` | `ide_assist.js` | pure: `complete(ctx) -> items`, `SNIPPETS`, `expand(snippet, indent) -> {text, stops}`; registers UI part `assist` (popup, signature/hover card, phone strip) |
| `EP.Nav` | `ide_nav.js` | pure: `autoClose(before, after, ch, ctx) -> action`, `matchBracket(hl, off)`, `moveLines(text, s, e, dir)`, `dupLines(text, s, e, dir)`, `parseGoto(q)`; registers UI part `nav` (picker, F12/click, brackets, line ops) |
| `EP.Find` | `ide_find.js` | pure: `search(text, q, {cs, word, re}) -> {matches: [[s, e], ...], error}`, `replaceAllText(text, matches, q, rep, opts)`; registers UI part `find` |
| `EP.Md` | `ide_md.js` (lazy) | pure: `parse(md) -> ast` (a `quote` block holds `blocks`); `inline(s)`; `plainText(spans)`; `slug(s)`; `safeHref(h) -> '#id' \| null`; `resolve(href, fromPath, paths) -> {path, id} \| null` (page links, 4.E.11); `stamp(pages) -> '<8 hex>'` (2.13.7). DOM: `render(ast, doc, highlight, opts) -> DocumentFragment` with `opts = {baseLevel: 3, toc: true, scrollTo(id), copy(text, codeEl), page, paths, openPage(path, id), applies}` (page links need `page`, `paths` and `openPage`; without them every link that is not an anchor is inert, as for one document); `viewer(root, doc, docs, opts) -> {open(path, id), current()}` with `opts = {highlight, copy, log, initial}`, where the optional `initial` is a `{path, id}` to show first instead of `docs.home` (4.E.10) |
| `EP.DOCS` | `ide_docs_data.js` (lazy, generated) | `{ version: '<8 hex>', root: 'docs/guide', home: '40-console/00-ember-pocket.md', topics: {'<word>': '<path>#<id>'}, pages: [{ path, label, group, text, applies }] }`; pages in byte order of path; `applies` is `{notes: [{s, note}], sections: [{id, s, note}]}` or `null` (2.13.7, 2.13.8) |
| `EP.Music` | `music_kit.js` (lazy, pure) | the tune generator, parser and printer of plan_MUSIC_KIT 2.6; created when the file loads, so it does not exist at boot |
| `EP.MusicUI` | `ide_music.js` (lazy) | `mount(root, ext, host) -> { show, hide, stop, destroy }`; the host `app.js` passes is `{ audio { play, running, muted, musicOff }, hold, readOnly, cartId, log, palette }` (plan_MUSIC_KIT 2.7) |
| `EP.Audio` | `audio.js` | `create({ onState, evenTicks, musicFirst }) -> { unlock, play(records, frame, musicFrom), ... }`; `frame` is passed only for tick calls with `?even=1`; `musicFrom` on every drain with `?mfirst=1` (without them, `play(records)`) |

**2.13.3 `EP.Editor.create(root, cb)` (RC 4.B.8 delta).** It keeps every RC method (`getValue`, `setValue`,
`setDiagnostics`, `setTrap`, `clearTrap`, `focus`, `jumpTo`, `insertAtCaret`, `setReadOnly`, `selectAll`; app.js
calls the last two at boot and for the Copy fallback) and callback (`onChange`, `onCompileNow`, `onReset`,
`onEscape`). While read-only, `apply()`, `undo()` and `redo()` do nothing. It adds:

- `setBuffer(key, src)`: show `src` as buffer `key` (the cart id). Reuse that buffer's history iff its
  `h.text === src`; otherwise start a fresh history. `setValue(src)` is `setBuffer(<current key>, src)` with a
  fresh history.
- `replaceAll(src, {notify})`: replace the whole text as one undoable step; `notify: false` skips `onChange`
  (no compile).
- `undo()`, `redo()`, `canUndo()`, `canRedo()`; `stats() -> {lexMs, domMs, featMs, lines, steps}`.
- callbacks `onHistory(canUndo, canRedo)` and `onNavigate(fromLine, toLine, label)`.
- `ext`, the object the `ide_*` parts use:

```
editor.ext = {
  ta, view, marks,                       // the textarea, .ed-view and the marks layer
  lex,                                   // the EP.Lex.Highlighter (read-only)
  get version(),                         // incremented on every text change; cache key for index and search
  apply(start, end, text, selStart, selEnd, kind),   // THE single edit path (4.E.3)
  reveal(off),                           // scroll an offset into view
  caretRect(off) -> {x, y, h},           // .ed-view coordinates, mirror-measured (tabs and non-ASCII safe)
  offAt(clientX, clientY) -> off | -1,   // for hover and modifier-click
  lineStarts(),                          // cached per version
  flush(),                               // run any pending highlight and mark update now (test hook: the bench
                                         // calls apply(), flush(), then reads offsetHeight)
  peek(redo) -> { kind, at, delLen, insLen } | null,   // the step undo (or redo) would take, from h.peek; null while
                                         // ta.value !== h.text; no side effects
  holdCompile(on),                       // while held, notify() still highlights and emits 'edit' but defers
                                         // cb.onChange; releasing calls cb.onChange once if anything changed.
                                         // Ctrl/Cmd+S and Ctrl/Cmd+Enter still compile at once
  on(type, fn, prio)                     // 'edit' {at, del, ins, kind} | 'caret' {start, end} (once per frame)
                                         // | 'scroll' | 'blur' | 'keydown' | 'beforeinput'
                                         // (keydown/beforeinput handlers return true = consumed; higher prio first)
};
```

Edit kinds: `type`, `del-back`, `del-fwd` (these coalesce, 4.E.4); single steps: `cmd` (paste, cut, drop, a
native undo that slipped through), `indent`, `comment`, `newline`, `dedent`, `swatch`, `complete`, `snippet`,
`pair`, `line`, `replace`, `revert`, `restore`, `sprite` and `sprite-new` (the sprite editor's stroke and New form; `sprite-new` never
enables the panel's Undo), `music` (the Music panel's Insert and Update: one `ext.apply` call, one history
step; `editor.js` has no kind list, so no code changed), plus `undo` and `redo` in `edit` events.

Handler priorities: `keydown` completion popup 100, snippet mode 90, nav 50, find 40, then editor.js's
built-in keys (Tab, Shift-Tab, Enter, `}`, Ctrl/Cmd+/, Ctrl/Cmd+S, Ctrl/Cmd+Enter, Ctrl/Cmd+Shift+Enter),
then Esc falls through to `onEscape`. `beforeinput`: history interception (`historyUndo`, `historyRedo`) 100,
auto-close 50. `app.js` calls `EP.IDE.attach(editor, {onNavigate, openDocs, log})` once, right after
`EP.Editor.create`.

**2.13.4 Keys (pinned; the Docs panel's Keys section lists them all, the keymap card a subset: 2.13.5).**

| Keys | Action | Feature |
|---|---|---|
| Ctrl/Cmd+Z | undo | F2 |
| Ctrl/Cmd+Shift+Z, Ctrl+Y | redo | F2 |
| Ctrl+Space or Ctrl+I | open suggestions | F4 |
| Tab (popup open); Enter (popup open and the selection was moved, or opened on request) | accept suggestion | F4 |
| Tab / Shift+Tab (snippet mode) | next / previous tab stop | F4 |
| Ctrl/Cmd+Shift+Space | show the info card for the symbol at the caret | F3 |
| Ctrl/Cmd+Shift+O, or the Go to button | go to symbol | F5 |
| Ctrl+G | go to line (picker pre-filled with `:`) | F5 |
| F12; Cmd+click on macOS, Ctrl+click elsewhere | go to definition | F5 |
| Ctrl/Cmd+Shift+\ | jump to the matching bracket | F6 |
| Ctrl/Cmd+F (focus in the editor only) | find | F7 |
| Ctrl+H (Windows/Linux), Cmd+Alt+F (macOS) | replace | F7 |
| Enter / Shift+Enter in the find input; F3 / Shift+F3; Cmd+G / Cmd+Shift+G on macOS | next / previous match | F7 |
| Alt+Up / Alt+Down | move the selected lines | E3 |
| Shift+Alt+Up / Shift+Alt+Down | duplicate the selected lines | E3 |
| Esc | close, in order: suggestion popup, snippet mode, find bar or picker (focus returns to the textarea), info card; otherwise back to the console (RC 4.B.6) | chain |

RC keys stay: Tab / Shift-Tab indent, Ctrl/Cmd+/ comment, Ctrl/Cmd+S and Ctrl/Cmd+Enter compile now,
Ctrl/Cmd+Shift+Enter reset. Game keys still work only while the shell has focus (`keyActive` false in the
editor, the find bar and the picker).

**2.13.5 DOM and CSS.**

- Toolbar: `#btnUndo` and `#btnRedo` after Revert, then `#btnFind` and `#btnGoto` (class `tb-btn`). Undo and
  Redo carry `aria-keyshortcuts`, are `disabled` when there is nothing to undo or redo, and call
  `preventDefault()` on `pointerdown` (the textarea keeps focus and a phone keyboard stays up).
- `#apiPanel`: its summary reads **Docs**. It keeps the RC 4.B.3 reference (how a cart works, buttons, palette
  swatches, natives) with every native row given `id="nat-<name>"`, adds the `MATH` rows, gains a static
  `<section id="docsKeys">` in `index.html` (the full 2.13.4 table plus the RC keys; static markup, so it needs
  no lazy load and works even when F8 is cut), and gains `<section id="docsGuide">`, filled on first open with
  the guide viewer of 4.E.10 (a page nav and one guide page at a time). `#docsKeysTable` has no header cells; the sprite editor's
  keys sit in it as a group, a header row (`td colspan="2"`) and 13 rows (Alt+P, Tab and Shift+Tab, Esc, undo and redo, Ctrl/Cmd+S,
  colours, `[` and `]`, tools, H V and T, M, arrows, Space and Enter, `#` `+` `-`), and `ide_sprite_ui_test.cjs` checks every group.
- Keymap card (RC 4.B.9): it keeps the game keys and lists only Undo/Redo, Find and Go to from the editor keys,
  then the line `More keys: Docs > Keys` (a button that opens the Docs panel at `#docsKeys`). On
  `(pointer: coarse)` it lists the touch controls and the toolbar buttons instead of keyboard shortcuts.
- `#edHint` text: `Tab indents &middot; Ctrl+Z undoes &middot; Esc returns to the console &middot; Ctrl+S compiles now`.
- Overlays inside the editor: suggestion popup `.ide-pop` (z-index 6), info card `.ide-card` (5), the RC error
  bubble (4). The card sits above the caret line; while it is visible, the error bubble is placed **below** its
  error line even when the caret is on that line (an RC 4.B.8 delta), so the two never overlap. Find bar
  `.ide-find` and picker `.ide-pick` sit at the top of `.ed`, outside the scrolled view. Phone strip
  `.ide-strip`, shown only on `(pointer: coarse)` while the textarea has focus (layout in 4.E.6).
- New theme token `--hl-def` (dark `#ffe38b`, light `#92400e`) in all four colour blocks of RC 4.B.1, so there
  are **ten** `--hl-*` tokens. `.def { color: var(--hl-def) }`; `.err` draws a wavy underline in
  `var(--accent)`. Every other new colour is an existing token or black/white with alpha (RC 4.B.1 rule).
- The new `meta name="claude:search"` content (RC 4.B.1 delta, exact text):
  `A tiny 160 by 144 handheld game console you program in the ember language, right in the page. Play Last Ember, an endless runner where a small flame hops puddles and ice shards on a rainy night, or Homefire, a cozy isometric game where you look after Wick, a little candle creature, and furnish his cottage. Edit the code and pixel art and watch the games change live. Looks like a retro pocket console with a d-pad, A and B buttons and an LCD-style screen effect.`

**2.13.6 Storage.** No new localStorage keys. The Docs viewer keeps its current page in memory only: closing and
reopening the panel keeps it, and a reload opens the console page again. Undo history and the completion recently-used list live for the
page session only. `ember-pocket:v1:prefs` is unchanged.

**2.13.7 Docs embed (11.2 item 7).** `node tools/embed_console_docs.cjs [--check] [REPO]` (node only, no
dependencies) writes `web/console/ide_docs_data.js` from the whole language guide. It loads
`REPO/web/console/ide_md.js` into a `vm` context (`{window: {}}`) and takes heading ids from `EP.Md.parse`. When it
is `require()`d (`require.main !== module`), it runs nothing and exports `build(repo) -> {out, data, notes}`,
`fnv32`, `labelOf`, `groupOf`, `APPLIES` and `TOPICS` for `ide_logic_test.cjs` (5.4).
`build` never writes, prints or exits: on every exit-2 condition of steps 1-6 it throws an `Error` whose message is
that exit-2 text, and it returns the information lines of step 3 in `notes`. Only the command line prints, writes
and exits.

1. **Pages.**
   - Every regular file under `docs/guide/` whose name ends in `.md`, at any depth, skipping names that start
     with `.`.
   - `path` is the `/`-separated path relative to `docs/guide/`. Pages are sorted by byte order of path, so `10-x`
     sorts before `2-x`.
   - Text is read as UTF-8; a leading BOM is dropped, and CRLF and lone CR become LF. Nothing else is changed:
     the guide is copied as it is (11.2 item 7).
   - No pages: exit 2 with `embed_console_docs: no pages under docs/guide`.
2. **Labels.**
   - `label`: take the last path segment and drop everything from its last `.`. Drop a leading run of digits
     followed by `-` when something follows it. Turn every `-` into a space and keep case
     (`40-expressions-operators.md` -> `expressions operators`, `README.md` -> `README`).
   - `group`: `''` for a page at the root. Otherwise, the parent folder's own name with only the prefix and `-`
     steps of the label rule applied (nothing after a `.` is dropped from a folder name), then upper-cased
     (`10-language` -> `LANGUAGE`, `40-console` -> `CONSOLE`, `v1.0-notes` -> `V1.0 NOTES`). Only the parent's own
     name counts, so deeper folders flatten.
3. **Applicability.**
   - `APPLIES` rows (2.13.8) become each page's `applies`: `{notes: [{s, note}], sections: [{id, s, note}]}` in
     row order, or `null` for a page with no rows.
   - A row whose page does not exist, or whose `id` is not a heading id of that page (from `EP.Md.parse` of the
     page text), exits 2 with `embed_console_docs: applicability <page>#<id> matches no heading`.
   - A page with no rows prints `note: no applicability rows for <path>` (information only).
4. **Topics.** `TOPICS` (2.13.8) maps a word to `<path>#<id>`. It is checked the same way, and a miss exits 2
   with `embed_console_docs: topic <word> -> <target> matches no heading`.
5. **Hash and stamp.**
   - `fnv32(s)` is FNV-1a 32: offset basis `0x811c9dc5`, prime `0x01000193`, xor then multiply with `Math.imul`,
     kept unsigned with `>>> 0`. It runs over the string's UTF-16 code units, each fed as its low byte then its
     high byte, and is written as 8 lowercase hex digits.
   - Test vectors: `fnv32('') = 811c9dc5`, `fnv32('a') = 2b24d044`, `fnv32('ab') = 81977b96`,
     `fnv32('\u00a7') = 5e814132`.
   - `version` is `fnv32` of the concatenation over the pages, in order, of `path + '\u0000' + text + '\u0000'`,
     where `text` is the page text of step 1.
   - `EP.Md.stamp(pages)` computes the same value in the page. For example, `stamp([{path: 'x.md', text: '# T\n'}])`
     is `efdd425f`.
6. **Output.**
   - Line 1 is `// GENERATED by tools/embed_console_docs.cjs from docs/guide/**/*.md. Do not edit.`
   - Then `(function () { var EP = window.EP = window.EP || {}; EP.DOCS = {`, then one property per line:
     `version`, `root` (`"docs/guide"`), `home`, `topics`, then `pages` with one page object per line (keys
     `path`, `label`, `group`, `text`, `applies`), then `}; })();` and a final newline.
   - Values are written with `JSON.stringify`, with every character above `0x7e` written as `\uXXXX`.
   - `home` is `40-console/00-ember-pocket.md` if that page exists, else the first path.
   - Before writing or comparing, the tool checks that the output holds only printable ASCII and `\n`. Guide pages
     may contain any Unicode.
   - It also checks that the output is at most 262,144 bytes (`embed_console_docs: output is <n> bytes, over the
     256 KB budget of 2.14`), and that every table string is ASCII.
   - Gate 3 of 4.E.12 scans this file like every other console script and is never relaxed for it. So the tool
     exits 2 when a line of a page matches the gate 3 pattern or contains `innerHTML`, with
     `embed_console_docs: <page> line <n> would fail gate 3 of check_console_web.sh; reword that line of the
     guide`. No guide page matches today.
7. **Modes.**
   - Without `--check`, it writes the file and prints `wrote web/console/ide_docs_data.js (<n> pages, <bytes>
     bytes, version <version>)`.
   - With `--check`, it builds the same text and compares it with the file byte for byte. If they are equal, it
     prints `ide_docs_data.js is current (<n> pages, version <version>)` and exits 0. If they differ or the file is
     missing, it exits 1 with `ide_docs_data.js is stale: run node tools/embed_console_docs.cjs` (the message is
     unchanged).
   - Table and content errors (steps 1-6) exit 2 in both modes.
   - Any change to any guide page (edit, rename, addition or removal) makes `--check` fail until the file is
     regenerated (risk 19).

**2.13.8 Guide tables (pinned; 11.2 item 7).** These are the two tables at the top of
`tools/embed_console_docs.cjs`. Both are ASCII. Neither changes the page text: the tool copies the guide as it is
(2.13.7 step 1).

`APPLIES`: one row per line. `id: null` is a page note; a page has at most one page note with status
`none`/`some`/`swap` and at most one with status `stale`.
- Statuses: `none` (does not exist in a cart), `some` (applies only in part), `swap` (works in a cart after the
  swaps named), and `stale` (the guide disagrees with the compiler front end the console shares, so probably on
  every host).
- The note text follows the bold lead of 4.E.10.
- How rows were chosen:
  - a page note for every page except the console page;
  - a section row for every H2 or H3 rated not applicable or wrong, on a page that is not wholly unavailable;
  - a section row for a partly applicable section where, on review, the page note does not state the
    difference (a judgment, not a mechanical rule).
- An H3 under a listed H2 is covered by that row. A gap caused only by `print_*`, `assert_eq_*` or `fn main` is
  covered by the page's swap wording.
- The console page has no rows: G fixes its stale slot lines (4.G.10).

```json
[
{"page": "00-index.md", "id": null, "s": "some", "note": "the language pages apply, with the corrections noted on each page. Of the standard extension API only the math functions exist; the console natives are on the Ember Pocket page. Of the features the staleness notice lists, for-each, match, enums, try/catch/throw, constexpr fn, static_assert, namespaces, lambdas and fn(Args) -> Ret handles work; yield and cross-module handles do not."},
{"page": "01-getting-started.md", "id": null, "s": "swap", "note": "fn main never runs and print_* does not exist. Put setup in @entry and per-frame code in @on_tick, and return 1 from @entry (0 or less means the cart does not start). Print with trace(\"text\") and tracen(n) (shown in the Log panel) or draw with text, num and numz."},
{"page": "10-language/10-types.md", "id": null, "s": "some", "note": "primitives, structs, fixed arrays and slices apply; there are no string values and no handle types."},
{"page": "10-language/10-types.md", "id": null, "s": "stale", "note": "integer suffixes (3u, 0xFFu8) do not compile: write 3 as u32. let small: i8 = -12; is rejected: write -12 as i8 (a positive literal narrows by itself)."},
{"page": "10-language/10-types.md", "id": "doc-slices", "s": "some", "note": "a slice cannot be a mutable global (Ember Pocket page, section 10)."},
{"page": "10-language/10-types.md", "id": "doc-string-literals-and-the-string-handle", "s": "some", "note": "a string literal becomes u8[] when passed to a native, as in text(\"HI\"); let s: string = \"x\" and f-strings do not compile. Backslash continuation and raw strings work when passed as u8[]."},
{"page": "10-language/10-types.md", "id": "doc-opaque-handle-types", "s": "none", "note": "there are no vec2, vec3, vec4, quat, mat4, string or array handles."},
{"page": "10-language/10-types.md", "id": "doc-type-summary", "s": "some", "note": "the string, vector and matrix, and array handle rows do not apply."},
{"page": "10-language/20-declarations.md", "id": null, "s": "some", "note": "fn, struct, global, let, mut, auto, const and default parameters apply. Examples that print use a host print native: use trace(\"text\")."},
{"page": "10-language/20-declarations.md", "id": null, "s": "stale", "note": "an array size must be an integer literal: u8[SIZE] with a const SIZE does not parse."},
{"page": "10-language/20-declarations.md", "id": "doc-globals", "s": "some", "note": "a global or top-level const initialized from another const (SPEED * 2) or from sizeof or offsetof reads 0; literals and literal arithmetic work. A hot swap keeps the value of every global."},
{"page": "10-language/20-declarations.md", "id": "doc-type-inference-defaults-for-string-literals", "s": "none", "note": "there is no string type; a string literal with no declared type is u8[]."},
{"page": "10-language/20-declarations.md", "id": "doc-annotations", "s": "some", "note": "@entry runs once at start, and the cart does not start when it returns 0 or less; @on_tick runs every frame and @on_reload after every hot swap; @event is accepted but never called; @obf_keyed does not compile; the natives in the built-in example do not exist."},
{"page": "10-language/30-statements.md", "id": null, "s": "some", "note": "every statement here works, and for (x in slice) works too. The examples print with host print natives: use tracen(n) and trace(\"text\")."},
{"page": "10-language/30-statements.md", "id": "doc-fallthrough-is-real-and-is-not-checked", "s": "stale", "note": "a non-empty case that does not end in break, continue or return is a compile error, a final default included. Stacked empty labels (case 2: case 3:) are fine."},
{"page": "10-language/40-expressions-operators.md", "id": null, "s": "some", "note": "most operators apply. Examples that print use a host print native: use tracen(n)."},
{"page": "10-language/40-expressions-operators.md", "id": null, "s": "stale", "note": "integer suffixes (3u, 0xFFu8) do not compile: write 3 as u32."},
{"page": "10-language/40-expressions-operators.md", "id": "doc-arithmetic-operators", "s": "some", "note": "i64 and i32 overflow wraps silently instead of trapping; integer division by zero traps."},
{"page": "10-language/40-expressions-operators.md", "id": "doc-casts-and-implicit-widening", "s": "stale", "note": "casts between integers and bool are rejected: write b ? 1 : 0 and n != 0. let x: i32 = -1; is rejected: write -1 as i32."},
{"page": "10-language/40-expressions-operators.md", "id": "doc-field-access", "s": "stale", "note": "a mut parameter (fn f(mut p: Point)) does not parse; parameters can be assigned without it."},
{"page": "10-language/40-expressions-operators.md", "id": "doc-method-call-sugar", "s": "stale", "note": "the sugar works only on natives (k.abs_i64(), f.sqrt()), not on your own functions."},
{"page": "10-language/40-expressions-operators.md", "id": "doc-view-syntax-array-to-slice", "s": "stale", "note": "slice_length does not exist: use for (x in s) or pass the length."},
{"page": "10-language/40-expressions-operators.md", "id": "doc-sizeof-and-offsetof", "s": "some", "note": "a top-level const set to sizeof or offsetof reads 0; inside a function the values are right."},
{"page": "10-language/40-expressions-operators.md", "id": "doc-operator-overloading", "s": "none", "note": "no type registers operators."},
{"page": "10-language/40-expressions-operators.md", "id": "doc-string-concatenation", "s": "none", "note": "there are no string values. Draw the pieces: text(\"HP \"); num(hp);"},
{"page": "10-language/40-expressions-operators.md", "id": "doc-f-string-interpolation", "s": "none", "note": "f-strings do not compile. Draw the pieces: text(\"HP \"); num(hp);"},
{"page": "10-language/50-gotchas.md", "id": null, "s": "some", "note": "most of these hold in a cart; there are no handle types and no operator overloads."},
{"page": "10-language/50-gotchas.md", "id": "doc-indexing-is-bounds-checked-at-runtime", "s": "stale", "note": "buf[10] in the example below does not compile: a literal index past the end of a fixed array is a compile error. An index held in a variable or a named const is checked at run time and traps when it is out of range."},
{"page": "10-language/50-gotchas.md", "id": "doc-handle-types-are-opaque", "s": "none", "note": "there are no handle types."},
{"page": "10-language/50-gotchas.md", "id": "doc-switch-falls-through-just-like-c-with-no-compile-time-check", "s": "stale", "note": "implicit fallthrough is a compile error: end each non-empty case with break, continue or return."},
{"page": "10-language/50-gotchas.md", "id": "doc-operator-overloads-resolve-statically", "s": "none", "note": "there are no string values and no operator overloads."},
{"page": "10-language/50-gotchas.md", "id": "doc-no-implicit-int-to-bool", "s": "stale", "note": "there is no explicit as bool cast either: write n != 0."},
{"page": "20-api/00-overview.md", "id": null, "s": "some", "note": "of this API only the math functions exist, and there are more of them than these pages list (Ember Pocket page, section 3). I/O, assertions, strings, vectors and arrays do not exist."},
{"page": "20-api/00-overview.md", "id": "doc-naming-conventions", "s": "stale", "note": "the example assigns to an immutable let, which does not compile: declare total and i with let mut."},
{"page": "20-api/10-io-debug.md", "id": null, "s": "none", "note": "none of these natives exist. Print with trace(\"text\") and tracen(n) (shown in the Log panel), or draw with text, num and numz."},
{"page": "20-api/20-assertions.md", "id": null, "s": "none", "note": "none of these assertion natives exist. Check by hand: if (a != b) { trace(\"FAIL\"); tracen(a); }"},
{"page": "20-api/30-strings.md", "id": null, "s": "none", "note": "there are no string values, no string_* natives, no fmt1..fmt4 and no string + or ==. Pass a literal straight to a native: text(\"SCORE \"); num(score);"},
{"page": "20-api/40-math-vectors.md", "id": null, "s": "some", "note": "only Scalar Math applies, and carts have more math natives than it lists (Ember Pocket page, section 3). vec2, vec3, vec4, quat and mat4 do not exist."},
{"page": "20-api/40-math-vectors.md", "id": "doc-the-times-operator-distinction", "s": "none", "note": "there are no quat or mat4 values."},
{"page": "20-api/40-math-vectors.md", "id": "doc-scalar-math", "s": "some", "note": "the two host-specific entries at the end of the table do not exist; clamp_i64 and clamp_f64 do."},
{"page": "20-api/40-math-vectors.md", "id": "doc-vec2", "s": "none", "note": "there is no vec2 type."},
{"page": "20-api/40-math-vectors.md", "id": "doc-vec3", "s": "none", "note": "there is no vec3 type."},
{"page": "20-api/40-math-vectors.md", "id": "doc-vec4", "s": "none", "note": "there is no vec4 type."},
{"page": "20-api/40-math-vectors.md", "id": "doc-quat", "s": "none", "note": "there is no quat type."},
{"page": "20-api/40-math-vectors.md", "id": "doc-mat4", "s": "none", "note": "there is no mat4 type."},
{"page": "20-api/50-arrays.md", "id": null, "s": "none", "note": "there are no array handles. Use fixed arrays (T[N]) and pools of structs (Ember Pocket page, section 10)."},
{"page": "30-examples/10-fibonacci.md", "id": null, "s": "swap", "note": "runs after four swaps: fn main -> @entry, the final return 0 of main -> return 1 (0 or less means the cart does not start; the helpers keep their return 0), print_i64(n) -> tracen(n), and each assertion call -> if (a != b) { trace(\"FAIL\"); tracen(a); }."},
{"page": "30-examples/20-vector-math.md", "id": null, "s": "none", "note": "every example uses vec3, vec4, quat, mat4 or an assertion native, and none of them exist here."},
{"page": "30-examples/50-bubble-sort.md", "id": null, "s": "swap", "note": "runs after three swaps: fn main -> @entry, the final return 0 of main -> return 1 (0 or less means the cart does not start; is_sorted keeps its return 0), and each assertion call -> if (a != b) { trace(\"FAIL\"); tracen(a); }."}
]
```

`TOPICS` (word -> target, for `openDocs`, 4.E.10). Words not listed (`try`, `catch`, `throw`, `constexpr`,
`namespace`, `priv`, `static_assert`, `link`) have no guide section.

```text
"bool", "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "f32", "f64", "void", "true", "false" -> "10-language/10-types.md#doc-primitive-types"
"fn" -> "10-language/20-declarations.md#doc-functions-fn"
"struct" -> "10-language/20-declarations.md#doc-structs"
"global" -> "10-language/20-declarations.md#doc-globals"
"let", "mut", "auto", "const" -> "10-language/20-declarations.md#doc-locals-let-mut-auto-const"
"if", "else" -> "10-language/30-statements.md#doc-if--else"
"while" -> "10-language/30-statements.md#doc-while"
"do" -> "10-language/30-statements.md#doc-do-while"
"for", "in" -> "10-language/30-statements.md#doc-for"
"switch", "case", "default" -> "10-language/30-statements.md#doc-switch"
"break", "continue" -> "10-language/30-statements.md#doc-break-and-continue"
"return" -> "10-language/30-statements.md#doc-return"
"defer" -> "10-language/30-statements.md#doc-defer"
"as" -> "10-language/40-expressions-operators.md#doc-casts-and-implicit-widening"
"sizeof", "offsetof" -> "10-language/40-expressions-operators.md#doc-sizeof-and-offsetof"
"enum", "match", "yield" -> "40-console/00-ember-pocket.md#doc-10-language-tips-for-carts"
"@entry", "@on_tick", "@on_reload", "@event" -> "40-console/00-ember-pocket.md#doc-1-the-shape-of-a-cart"
```

### 2.14 Editor performance budgets (pinned)

| Measure | Budget | How measured |
|---|---|---|
| Incremental lexing per keystroke | <= 1 ms at 4,000 lines, in S1 and in S2 (the 4.E.5 closer rule; a prototype measured 0.22 ms average, 0.32 ms p95 in S2 at 4,020 lines, against 3.2 ms without the rule) | `stats().lexMs`; node timing printed by `ide_logic_test.cjs` (information) |
| Input to layout per keystroke, p95, typing at 60% of the file (S1) | editor increment (11.2 item 1) <= 4 ms on LAST EMBER; <= 10 ms on HOMEFIRE | `dev/ide_bench.html`, Chromium, desktop width |
| Typing far below an unterminated `/*` on line 5 (S2) | editor increment <= 10 ms p95 on HOMEFIRE | same |
| Typing inside a 20-line sprite raw string (S3) | editor increment <= 4 ms p95 on LAST EMBER | same |
| Pasting 200 lines (S4); Tab on a 500-line selection (S5) | editor increment <= 40 ms each | same |
| Full render on a cart switch | <= 80 ms on HOMEFIRE | `stats().domMs` |
| Undo or redo, including the highlight | editor increment: of one S1 keystroke <= 4 ms on LAST EMBER, <= 10 ms on HOMEFIRE; of the whole S5 change <= 40 ms (11.2 item 3) | bench: undo and redo after S1, and after S5 |
| Editor design size | 262,144 bytes of source. The Find headroom check is scaled to it. Larger carts work, but regex Find can stop with `regex too slow` (measured at 4.4 MB) | `ide_logic_test.cjs` |
| History record | <= 0.5 ms at 160 KB, and at about 195 KB, the size of HOMEFIRE since wave 4 (with the `diff` hint of 2.13.2; measured 0.006 ms, against 0.57 ms median for the full charCodeAt scan, which remains the fallback) | node |
| Suggestions (compute + render) | <= 2 ms on HOMEFIRE | `stats().featMs` with the popup open in S1 |
| Signature help, bracket match per caret move | <= 0.2 ms | `stats().featMs` |
| Symbol index rebuild | <= 5 ms on HOMEFIRE, at most once per frame, only on demand | node + `stats()` |
| Go-to picker | open <= 5 ms; filter <= 1 ms per keystroke | bench |
| Find | literal <= 3 ms on HOMEFIRE; regex <= 8 ms typical; at most 100 match boxes drawn | bench |
| Docs panel first open | <= 50 ms after its scripts load: the stamp check, the nav, and the parse and render of the first page shown (the console page, about 21 KB, or the page `openDocs` asked for; 4.E.10) | `performance.now()` around `viewer()`; bench row `Docs first open` |
| Docs page switch | <= 30 ms for any page's first visit (parse and render; the largest pages are 13-21 KB, about 160 KB in all); a later visit re-renders from the cached AST | bench row `Docs page switch`: opens every page once, prints the average and the worst |
| Docs data | `ide_docs_data.js` <= 256 KB (about 175 KB with 17 pages); never loaded at boot | the embed tool fails above it (2.13.7) |
| Boot | nothing new runs before the first frame except attaching handlers; the lazy files are not loaded | the browser's network list |
| Phone (375 px, Chromium mobile preset) | S1 p95 editor increment within 2x the desktop budget | bench at 375 px |

`web/console/dev/ide_bench.html` (dev only, never deployed): loads `../ember_console.js`, reads LAST EMBER
and HOMEFIRE with `ec_cart_src_*`, creates an editor, runs scenarios S1-S5 with 40 edits each, timing each edit
from `ext.apply()` through `ext.flush()` and a forced layout (`offsetHeight`), so the highlight and the DOM
patch are inside the measurement; undo and redo are timed the same way (`undo()`, `flush()`, `offsetHeight`).
It prints average, p95 and worst for each. **HOMEFIRE stand-in:** until integration the committed module holds
the placeholder (or an unfinished cart), so wherever this section says "on HOMEFIRE" the bench (and the
`ide_logic_test.cjs` timing lines) use a stand-in while the embedded HOMEFIRE has fewer than 3,000 lines: LAST
EMBER repeated five times with each copy's functions renamed (`_2`.. `_5` suffixes; about 4,020 lines and 133
KB), built in the page, also selectable with `?big=1`. E's done-when measures on the stand-in; integration step 7
re-runs the bench on the real HOMEFIRE, and that run is the binding one. **Editor increment (11.2 item 1):** the
S1-S5 and undo/redo rows are budgets for what the editor adds on top of the browser's own textarea cost, which
the editor cannot change.

---

## 3. Files and ownership

Three groups work in parallel on **disjoint files**. A file not listed for a group is read-only to it.
Integration (3.I) runs after all three finish; one agent, sequentially.

### 3.G Group G "game" (HOMEFIRE and its guide section)

| File | Notes |
|---|---|
| `console/carts/homefire.ember` | new; written **only** by the publish step of 4.G.8 (atomic rename of `console/carts/.homefire.tmp`) |
| `docs/guide/40-console/00-ember-pocket.md` | the edits of 4.G.10 only |
| `W/g_work/*` | private work copy, prototype, tools copies, frames (not repo files) |

G never runs `cmake`, `ninja` or a build script and never writes in a `build*` directory. It runs carts with
`W/tools/console_run` (2.5), or a private copy of `build/console_run` until H publishes that, and measures with
node on private copies of the committed modules (4.G.7).

### 3.E Group E "editor" (page files, page tools, page tests)

| File | Notes |
|---|---|
| `web/console/editor.js` | F1-F2, `apply`/`reveal`/history/`ext`/`EP.IDE`, E1, E2, the `MATH` table, the `save` row text |
| `web/console/app.js` | 2.3 saves, `EP.IDE.attach`, history call sites (4.E.4), Docs lazy load and `openDocs`, Back-to-line status link, buttons |
| `web/console/index.html` | script order, toolbar buttons, Docs panel (with the static `#docsKeys` section), hint text, search meta, keymap card rows (2.13.5) |
| `web/console/console.css` | `--hl-def`, `.def`, `.err`, `.ln` block lines, popup, card, picker, find bar, strip |
| `web/console/ide_lex.js`, `ide_history.js`, `ide_sym.js`, `ide_assist.js`, `ide_nav.js`, `ide_find.js`, `ide_md.js` | new |
| `web/console/ide_docs_data.js` | new, generated from the whole `docs/guide` tree by `tools/embed_console_docs.cjs` (E creates it; I regenerates it, 6 step 2) |
| `web/console/dev/mock_console.js` | `ec_save_count`, a 64-slot save area, a third placeholder cart `homefire` |
| `web/console/dev/ide_bench.html` | new (dev only), with the `Docs first open` and `Docs page switch` rows (2.14) |
| `web/console/README.md` | the new scripts (the "four scripts" text in two places), the docs embed paragraph (4.E.12) |
| `tools/check_console_web.sh` | the new static gates and `ide_logic_test.cjs` (4.E.12) |
| `tools/embed_console_docs.cjs` | new (2.13.7): the whole guide, with the tables of 2.13.8 |
| `console/tests/ide_logic_test.cjs` | new (5.4) |
| `console/tests/ide_md_fixture.md` | new: the fixed markdown fixture for the parser goldens (5.4) |

E must not touch `render.js`, `audio.js` or the generated modules, and nothing outside this list.

### 3.H Group H "host" (core constant and export, CLI, console tests, CMake, generated modules)

| File | Notes |
|---|---|
| `console/core/ember_console.hpp` | `kSaveSlots = 64`; `ec_save_count` declaration |
| `console/core/console_abi.cpp` | `ec_save_count()` |
| `console/core/console_device.cpp`, `console/core/console_internal.hpp` | only if a hard-coded 8 is found there (the `n_save`/`n_load` bounds should already use `kSaveSlots`) |
| `CMakeLists.txt` | append `homefire.ember` to `EMBER_CONSOLE_CARTS`; add `_ec_save_count` to `EC_EXPORTS`; nothing else |
| `console/tools/console_run.cpp` | 2.5 |
| `console/tests/console_headless_test.cpp` | 2.7 gating, 64-slot `clear_saves`, `sec_device` additions, the HOMEFIRE sections of 5.1 |
| `console/tests/console_abi_test.cjs` | 2.7 gating, 64-slot `clearSaves`, `ec_save_count`, the HOMEFIRE checks of 5.3 |
| `console/tests/fixtures/device_probe.ember` | `save(8, 1)` becomes `save(64, 1)`; add the slot-63 probe (4.H.1 step 3) |
| `web/console/ember_console.js`, `web/console/ember_console_js.js` | **generated**; H rebuilds them with `tools/build_console_web.sh` at the end of H1 and H2 |
| `W/tools/console_run` | the published CLI binary for G (2.5) |

H must not touch `web/console/*` page files, `console/carts/*`, `docs/*`, `tools/*` or `src/`.

### 3.I Integration-owned

`console/tests/golden.txt` (written only by `--write-golden`), the final regeneration of
`web/console/ide_docs_data.js` and of both modules, `docs/planning/plan_RETRO_CONSOLE.md` (the deltas of
6 step 10), the integration-results section of this file, the browser play-test (5.6), the artifact
publish, and seam fixes in any file. Seam fixes in a group's file are recorded in the results section.

### 3.X Nobody touches

`src/`, `.github/workflows/*`, `tools/build_console_web.sh`, `console/embed_carts.cmake`,
`console/carts/last_ember.ember`, `console/carts/hello.ember`, `web/console/render.js`, `web/console/audio.js`,
every `docs/` file other than G's guide and I's two plans (the other `docs/guide` pages are read by
`tools/embed_console_docs.cjs` and copied unchanged; what the Docs panel shows differently lives in the tool's
tables, 2.13.8). An exception to this list (11.2 item 7): the integrator's rewording of 12 `docs/guide` pages
that named the private product, done 2026-12-08; group reviewers do not flag those changes. If a group finds it
needs one of these, it stops and reports; the integrator decides.

---

## 4. Group specs

### 4.G Group G: HOMEFIRE

`G = $SCRATCH/cart2/g_work` below (write the literal path in commands).

#### 4.G.1 Start

- **Wave 0 (now):** prototype in `G` only. Start from `S/plan2_game/` if it still exists (copy what you use
  into `G`); otherwise start from this section, which is complete. Copy `build/console_run` to
  `G/console_run_8` once (an 8-slot build without `--watch`; it is enough for rendering and simulation work).
  Read 1.3, 2.6, 2.8-2.12, this section, RC 2.2-2.13, `docs/guide/40-console/00-ember-pocket.md` and
  `docs/guide/10-language/*`.
- **Wave 1, first action** (the fix round has landed): if `console/carts/homefire.ember` does not exist,
  publish this placeholder (it compiles with zero records and was run while revising this spec: `entry_units`
  36, 1,642 units per tick, a title card), so H can add the cart to the embed list. It carries the four pinned
  const lines of 2.11, so H's `patch_pinned` finds them and the survive and starve sections run for
  information instead of failing:

```ember
// HOMEFIRE placeholder. The real cart replaces this file (docs/planning/plan_CART2_LIFESIM.md).
const MIN_TICKS: i64 = 12;
const DECAY: i64[5] = [600, 420, 720, 300, 0];
const HF_MAGIC: i64 = 1212547072;
const HF_VERSION: i64 = 1;
const VOID: i64 = 0;
const FOG: i64 = 5;
const EMBER: i64 = 9;
const AMBER: i64 = 12;

global g_mode: i64 = 0;

fn load_sprites() {
    sprite(r"""
        ..c..
        .bcb.
        .cdc.
        bdedb
        .b0b.
    """, 0);
}

@entry
fn boot() -> i64 {
    load_sprites();
    return 1;
}

@on_reload
fn reload() {
    load_sprites();
}

@on_tick
fn tick() {
    cls(VOID);
    textscale(2);
    let w: i64 = textw("HOMEFIRE");
    color(EMBER); cursor(81 - w / 2, 61); text("HOMEFIRE");
    color(AMBER); cursor(80 - w / 2, 60); text("HOMEFIRE");
    textscale(1);
    color(FOG); cursor(80 - textw("COMING SOON") / 2, 80); text("COMING SOON");
    spr(0, 78, 46 + (frame() / 15) % 2, 0);
}
```

  Write it to `G/placeholder.ember`, run `G/console_run_8 G/placeholder.ember --ticks 60 --quiet` (expect
  `load rc=0` and no record lines), then publish it with the 4.G.8 commands (`cp` to
  `console/carts/.homefire.tmp`, `mv` over `console/carts/homefire.ember`). From then on `console/carts/` changes
  only through 4.G.8, and only with a green cart.
- Switch to `W/tools/console_run` as soon as H publishes it (2.5; it has 64 slots, `--input home`, `--watch`
  and `--saves-in/--saves-out`). Save work (4.G.7) is tested only with that tool.

#### 4.G.2 Fiction, tone and title

- **Title:** HOMEFIRE. Subtitle: `A COTTAGE FOR A LITTLE WICK`.
- **Fiction:** the long rainy night of LAST EMBER is over. A small candle creature, a *wickling* called Wick,
  has wandered into an abandoned cottage at the edge of a cold wood: a straw pile, an old crate, a dusty
  workbench, an empty hearth corner. You are the keeper. Keep Wick's flame bright and help him turn four cold
  walls into a home, one bead at a time.
- **Wick:** a stubby wax candle with two dot eyes, a faint blush and little feet, about 7x8 px of body plus a
  5x5 head flame. **The head flame is his mood**: big and white-gold when happy, small and dark red when glum.
  Nothing persistent floats over his head; emote bubbles sit beside the flame (1.3, 4.G.4).
- **Wick grows with the home:** at hearth levels 3, 5 and 7 he finds a keepsake that he wears from then on: a
  knit scarf (BLAZE/FLAME, at his neck), a tiny brass lantern (AMBER/GLOW, in his hand; it adds nothing to the
  light map) and a pressed-leaf charm (CINDER/EMBER, at his neck). Each is a small overlay sprite drawn after
  his body with a per-pose offset (front, back, sit, sleep, use; none on the coal), so the pet half has its own
  progression. The level-up toast names it (`WICK FOUND A SCARF`). Keepsakes derive from `g_level` (no save
  field) and never go over his head.
- **Tone:** warm against cold. Everything built and alive is in the fire ramp (wood, fabric, flame, his
  glow); the cottage shell and the night are blue-greys; at night the room goes dark except around lamps, the
  hearth and Wick, who is a light.
- **Gentle by design:** nothing dies, Wick never leaves, time passes only while the cart runs. The one "fail
  state": FUEL at 0 makes him gutter to a glowing coal; you RELIGHT him with A (a match strike), and he comes
  back a little grumpy (JOY -1,000). Nothing else is lost.
- **Currency:** beads (amber glass; a 5x5 bead icon). **Level:** hearth level 1..8.
- **Title screen:** your saved cottage (or the starter hut when there is no save) drawn by the normal room
  renderer at exactly its LIVE position (no HUD, no camera offset), with Wick waving. Above it, `HOMEFIRE` at
  text scale 2, centred, top at y 2 (glyphs y 2-11), AMBER with an EMBER shadow (+1,+1); the subtitle in FOG
  with a VOID shadow, top at y 14 (glyphs y 14-18). The highest room pixel is the 8x8 back-wall corner at y 20,
  so both lines clear every room size (only the night's star pixels may sit behind the text). Below it, a VOID
  strip from y 116: `A: CONTINUE  DAY <n>` (or `A: NEW HOME`) in FROST, blinking, at y 118; `B: START OVER` in
  FOG at y 127, only when a save exists. The 8x8 slab ends at y 112, above the strip. START does what A does.

#### 4.G.3 Core loops and numbers (tuning defaults unless 2.x pins them)

**Needs.** Integers 0..10000 in `need[5]`. Rates are per game hour and are applied once per game minute with
the remainder carried per need (`acc[i] += rate; step = acc[i] / 60; acc[i] %= 60`), so every rate is exact.
One-off amounts (a snack, a meal) are spread over their duration the same way.

| # | Need | HUD icon (5x5) | Awake loss/h | Asleep loss/h | Main ways to restore |
|---|---|---|---|---|---|
| 0 | FUEL (a candle burns wax) | flame on a log, fire ramp | 600 | 300 | crate SNACK / CRUMBS, stove or hearth COOK MEAL, table bonus, berries (+3,000 each) |
| 1 | REST | crescent, MIST | 420 | sleeping restores it | beds (2.10), seats, a floor nap (+600/h; costs TIDY 300 once) |
| 2 | JOY | note, FROST | 720 | 0 | workbench TINKER (free), music box, bookshelf, fishbowl, stargazer, fern, a good whittle cut (+250), a cheer (+300) |
| 3 | TIDY (soot) | sand drop, TIDE | 300, plus 400 per trinket and 300 per meal cooked | 0 | straw pile BRUSH OFF (+1,500/h, free and slow, so the starter hut can always fix it); sand tub SCRUB (+3,000/h; a flame does not bathe in water: it rolls in clean sand) |
| 4 | COZY (the home need) | heart, AMBER (a home meter) | moves toward a target | same | decorating (below) |

While Wick performs an action with a per-hour gain for need `n` (the 2.10 "Uses" column, e.g. SIT for REST, TEND
for JOY), `n`'s awake loss is suspended for that action, so every advert is a net gain. The action's one-off
costs (a trinket's JOY 150 and TIDY 400, a floor nap's TIDY 300) still apply. The asleep column and
`SLEEP_DECAY` (2.11) agree: TIDY does not fall while he sleeps.

**COZY.** `target = clamp(1000 + COZY_PER_POINT * min(points, COZY_FULL) + 1000 * (night and Wick on a tile
the static light map lights) - 2000 * (TIDY < 2500), 0, 10000)`. The night term reads only the static light map
of 4.G.5 (lamps, stove, hearth, windows), never Wick's own light, which always lights his tile. `points` = the
cozy points of each **distinct** placed floor kind and wall kind (duplicates add nothing, so variety matters) +
floor style points `[0, 1, 2, 2]` + wall style points `[0, 1, 2, 2]` + `g_house`. Each game minute COZY moves
`(target - cozy) * 15 / 6000` toward the target, at least `min(|gap|, 25)`, so it lands exactly on the target.
The starter hut scores 0 points (target 10%). All point kinds, the three wall kinds, the best styles and the 8x8
house give 44 points, so 36 (100%) needs most of the catalogue: decorating is how you look after Wick.

**Mood.** `mood = (n0 + n1 + n2 + n3 + n4 + 2 * min(n0..n3)) / 7`: the lowest **care** need (FUEL, REST, JOY,
TIDY) always shows; COZY counts once and is never in the minimum, because no care action raises it and it starts
at 10%. New game: (33,000 + 2 x 7,000) / 7 = 6,714 (STEADY); the four care needs at 90% with COZY at 10% give
7,857 (BRIGHT); COZY at 100% instead adds about 1,290, so decorating still lifts his flame.

| Mood | Threshold | Head flame | Idle behaviour | `STEP` (ticks/tile) | Pay and craft multiplier | HUD word colour |
|---|---|---|---|---|---|---|
| BRIGHT | >= 7,500 | big, SPARK core, an occasional spark particle | a little hop every ~4 s | 16 | 125% | GLOW |
| STEADY | >= 5,000 | big | a gentle 1 px bob | 18 | 100% | AMBER |
| FLICKERY | >= 2,500 | small, flickers twice as fast | looks around | 20 | 75% | BLAZE |
| DIM | < 2,500 | small, tinted down the ramp with `pal`, a smoke puff every ~90 ticks | slumped sit frame | 24 | 50% | FLAME |

**Neglect (gentle; recovery is immediate).**

- FUEL 0: COAL (`g_coal = 1`, `w_state = 6`): the coal sprite smoulders, needs freeze, the cursor snaps to him,
  the toast says `A: RELIGHT`. A (in LIVE, no panel) relights at once (2.8): noise hiss 3000 to 800 Hz 120 ms,
  then square 220 to 880 Hz 200 ms.
- REST 0: he naps on the spot (floor nap, +600/h) until REST reaches 5,000.
- JOY 0: he sulks: GO TO WORK is refused with a `...` bubble until JOY > 1,500, and autonomy strongly prefers
  JOY objects. WHITTLE and TINKER stay allowed (they are the cure in a hut with no JOY furniture).
- TIDY 0: soot puffs trail him; the COZY target loses 2,000.
- **Critical override:** while FUEL, REST, JOY or TIDY is below `CRIT` (1,500), a player order that does not
  serve that need is refused: the action menu stays open with that row's `>` replaced by a FLAME `!`, and Wick
  shows the need's icon in an emote bubble. A on the same row again within 60 ticks forces the order (for WALK
  HERE, which has no menu: a second A on the same tile within 60 ticks; CHEER is never refused). If the player
  does not force it, Wick goes to fix the need (autonomy decides at once, without `IDLE_WAIT`). A need that no
  reachable object serves (a sold straw pile and no tub, say) is exempt from the override and from autonomy's
  critical priority; the toast names what would serve it instead (`NEEDS A SAND TUB`, the letter's hint style).
  COZY is never critical (no action fixes it directly).

**Autonomy.** When Wick is idle (no order, not in a panel) for `IDLE_WAIT` (40) ticks, he decides once:

1. BFS from his tile gives the distance `d` to every tile (4.G.7).
2. For each object with adverts (need `n`, gain `g` per hour; at most 2 per kind, from the `K_` tables), take its
   nearest reachable use tile and score `sum(g * urg(n)) / (16 + 4 * d)` with
   `urg(n) = ((10000 - need[n]) / 100)^2`. Skip objects whose action costs beads he cannot pay, the stargazer by
   day, and anything his sulk forbids. Beds get x3 after 21:00; at 23:00 he goes to bed if no need is critical.
   He does not go to bed with FUEL < 4,000 while food is available (he eats first).
3. Add `rnd(score / 8 + 1)` jitter; take the best. If the best is below `FREE_THRESHOLD`, free time instead
   (chosen with `rnd`): wander 2-4 tiles, look out of a window, dance by the music box, or face the keeper and wave
   (heart emote).
4. `g_auto += 1` when the chosen action (including free time) starts.

Every action except night sleep ends after at most `ACT_MAX_MIN` game minutes, when its need is full, when its
duration ends, when the player presses B, or when the critical override fires. **Sleep** ends at 07:00, when
REST is full after 06:00, or when FUEL drops below 1,000 (hunger wakes him). Player orders cancel autonomous
actions as pinned in 2.8 ("Orders and autonomy").

**Earning beads** (every activity is small and played with the d-pad):

1. **Whittle** (workbench, an active minigame; `g_panel = 4`, `w_state = 5` at the bench). A marker sweeps a
   100 px bar (ping-pong). Press A when it is inside the amber grain zone; three cuts make one trinket. Zone
   widths 16, 14, 12 px and marker speeds 2, 3, 3 px/tick for cuts 1-3, so the marker is inside the zone for at
   least 4 ticks (67 ms) on every cut, touch included; the zone position comes from `rnd`. A trinket with
   0/1/2/3 good cuts pays 2/6/12/20 beads times the mood multiplier, plus 1/2/3/5 XP (XP comes mostly from goals
   and spending, so levels follow what you can afford); the first `FULL_TRINKETS` (8) trinkets of each game day
   pay in full, later ones half (at least 1 bead); at hearth level 8 a 1-in-8 golden roll pays x3. Each trinket
   runs `WHITTLE_MIN` (30) game minutes of the clock at completion (needs decay through them), costs JOY 150 and
   TIDY 400, and gives JOY +250 per good cut. Input lockouts as 2.8. AGAIN is refused while FUEL, REST or TIDY
   (the needs whittling does not serve) is below `CRIT` and some reachable object serves it: the result line
   shows a FLAME `!` and the need's icon, the panel closes and Wick goes to fix the need. Soot, JOY and the daily
   full-price limit pace the grinding.
2. **Lamplighter shift** (GO TO WORK at the door, 08:00-13:00, refused while sulking or critical). Wick walks out
   through the entry tile (not drawn while away, `w_state = 4`) for 6 game hours; the clock runs at `SLEEP_SPEED`
   while he is away (a button press drops it to 1x until 180 ticks after the last press, 4.G.7); needs decay at
   `AWAY_PCT`; the empty room shows the toast `WICK IS AT WORK`. He returns with REST -1,500 and pay
   `(PAY_BASE + PAY_PER_LEVEL * level) * mood%` beads plus 15 XP. DESIGN mode still pauses the clock.
3. **Garden** (one PLANTER): PLANT (5 beads; stage 1), then WATER (12 watered hours). Each watered game hour counts
   down the water and every second one advances the stage; stage 13 is ripe. Unwatered, it pauses; 24 dry hours wilt
   it (stage 14; CLEAR resets it). HARVEST gives 3 berries (pantry 0..7). At the crate: EAT BERRY (FUEL +3,000). At
   the door: SELL BERRIES (8 beads each).
4. **Daily letter** (READ LETTER at the door, or from the PAUSE menu): each morning 3 small goals, chosen from
   the **day number only**. Day 1 is pinned: CARVE A TRINKET, BUY SOMETHING NEW, SLEEP A FULL NIGHT (the first
   letter teaches the loop). From day 2: `h = g_day * 2654435761 % 2147483648`; with a pool of P goals,
   `i0 = h % P`, then `i1 = (h / P) % (P - 1)` counted over the pool without goal i0, then
   `i2 = (h / (P * (P - 1))) % (P - 2)` counted over the pool without goals i0 and i1. So a reload shows the
   same letter and the 3 saved done-flags (2.9 slot 1) always match it. Days 1-3 use the starter pool (7 goals,
   all doable in the starter hut): CARVE A TRINKET, EAT A SNACK, BUY SOMETHING NEW, GO TO WORK, CHEER WICK 3
   TIMES, SLEEP A FULL NIGHT, BRUSH OFF THE SOOT. Day 4 on adds 9: CARVE A FINE TRINKET (3 good cuts), COOK A
   MEAL, EAT AT THE TABLE, SCRUB UP, PLAY A TUNE, READ A BOOK, WATER THE PLANTER, SLEEP IN A REAL BED, COZY ABOVE
   60% AT 19:00. A goal the house cannot meet yet stays open with a hint (`NEEDS A STOVE`), which doubles as a
   shopping suggestion. BUY SOMETHING NEW completes when the bought item is **placed** (a purchase put back
   with a refund does not count). Each goal pays 15 beads and 20 XP; all three pay another 30 beads.
5. **Cheer** (A on Wick): JOY +`CHEER_JOY` and a heart emote; at most 3 count per game hour.

**Spending:** snacks and meals, catalogue items (2.10), styles and house extensions. XP also comes from buying
(`price / 5`, paid when the bought item is placed; for styles and extensions when bought) and extending (+50).

**Hearth level** from XP (`LEVEL_XP`): L2 80, L3 220, L4 450, L5 800, L6 1,300, L7 1,900, L8 2,700. A level-up plays
a jingle and toasts `LEVEL <n>!`; the catalogue shows new cards; L3, L5 and L7 also give Wick a keepsake (4.G.2).
Unlocks (prices in 2.10): L1 the starters, STOOL, RAG RUG, TIN LAMP, SAND TUB, WINDOW; L2 COT, TIN STOVE, PLANTER,
FROST FERN, WALL CLOCK, OAK PLANK, house 6x6; L3 ARMCHAIR, MUSIC BOX, TABLE, PAINTING, TIMBER; L4 QUILT BED,
BOOKSHELF, FLOOR LAMP, FISHBOWL, SLATE CHECK, house 7x7; L5 PATCH RUG, LIMEWASH; L6 HEARTH, STARGAZER, HEARTH TILE,
house 8x8; L7 CANOPY BED, EMBERGLOW; L8 the title card `KEEPER OF THE HOMEFIRE` and the golden whittle roll.

**Tutorial** (the slot 1 tutorial step, 2.9; a new home starts at step 0). Steps, in order, each with its prompt:
0 `A ON THE WORKBENCH: WHITTLE` (done when WHITTLE is ordered); 1 `A IN THE GRAIN ZONE TO CUT` (a trinket is
finished); 2 `SELECT: DECORATE THE COTTAGE` (DESIGN is entered); 3 `B: OPEN THE CATALOG` (the catalogue opens);
4 `MOVE, THEN A TO PLACE` (an item is placed); 5 `START > LETTER: TODAYS GOALS` (the letter opens); 6 finished.
When the action of the current step or of any later step happens, the step jumps past it (a player who finds
DESIGN alone skips ahead). The prompt of a step is an AMBER toast when the step becomes current and again every
1,800 LIVE ticks while it stays current. Prompts are toasts only: nothing opens a panel or moves the cursor by
itself (the 2.6 checks rely on that). Until step 6 the DESIGN bottom bar also shows the d-pad compass (4.G.4).

**Pacing** (`MIN_TICKS = 12`: 1 game hour = 12 s; a waking day of about 15 h = 3 min; night sleep at x4; one day
about 3.5 min). The rows come from a model, not a play run: 14 trinkets a day at hit rates 95/85/65% for cuts
1-3, one work shift, all three goals, every bead spent; that gives about 190 XP and 300 beads a day. G checks it
with the typical-player run of 4.G.9.

| When | What happens |
|---|---|
| 0-4 min (day 1) | the tutorial and the pinned first letter: whittling, decorating, sleeping; a stool, then a tin lamp or a rag rug; L2 around midday |
| 4-11 min (days 2-3) | L3, then L4 on day 3; stove, cot, the first work shift, 6x6, a fern; the COZY target climbs from 10% to about 40% |
| 11-25 min (days 4-7) | L5, then L6 around day 7; quilt bed, bookshelf, 7x7, the first harvests |
| later visits (the save persists) | L7 around day 10 and L8 around day 14 (about 50 minutes in); hearth, canopy bed, 8x8, every style, a 100% COZY cottage |

The long goal is the coziest cottage: COZY at 100% and a full house. The hearth level is the visible trophy.

#### 4.G.4 Screens and controls

Text uses the RC 2.7 font (4 px advance, 6 px lines, 40 columns at scale 1); scale 2 only for the title. Panels
VOID with a STEEL `rectb` border; separators DUSK; main text FROST, secondary FOG; selection and highlights
AMBER; warnings and invalid FLAME; beads GLOW; text over the room gets a VOID shadow (+1,+1). Need bars (FUEL,
REST, JOY, TIDY): GLOW at >= 75%, AMBER >= 50%, BLAZE >= 25%, FLAME below, blinking EMBER/FLAME below 15%. The
COZY bar is a home meter: always AMBER, never blinking (no care action raises it).

**Modes and buttons:**

| Mode | D-pad | A | B | START | SELECT |
|---|---|---|---|---|---|
| TITLE (`g_mode = 0`) | none | CONTINUE, or NEW HOME without a valid save | START OVER (confirm) when a save exists | as A | none |
| LIVE (`g_mode = 1`) | move the tile cursor | context action (below) | cancel Wick's action; close a panel | PAUSE menu | DESIGN mode |
| DESIGN (`g_mode = 2`; the clock is paused and Wick freezes in place) | move the cursor over floor tiles and onto the back-wall segments (selection, below) | empty: pick up the item under the cursor; holding: place | empty: CATALOG; holding: **put it back** and stay in DESIGN (a new purchase is refunded in full, a moved item returns to its old spot) | empty: HOUSE menu; holding a placed item: SELL (confirm); holding a new purchase: as B | empty: back to LIVE; holding: turn (floor items) |

**D-pad on the iso grid:** RIGHT = x + 1 (moves down-right), LEFT = x - 1, DOWN = y + 1 (moves down-left),
UP = y - 1. A 7x7 compass (drawn with `line`, no sprite slot) shows it in the HELP panel, and in the DESIGN
bottom bar until the tutorial is finished. Holding a direction repeats after 12 ticks, then every 5.

**Selection in DESIGN.** The cursor is on a floor tile (`g_cx`, `g_cy`) or on a back-wall segment (an internal
global, -1 on the floor, otherwise the 2.9 segment code; `g_cx`/`g_cy` keep the last floor tile). UP at y = 0
steps onto right-wall segment x; LEFT at x = 0 steps onto left-wall segment y; along a wall the d-pad moves
along it (RIGHT/LEFT on the right wall, DOWN/UP on the left wall), at the back corner LEFT and UP cross to the
other wall, and DOWN (right wall) or RIGHT (left wall) steps back onto the floor tile in front. A on a segment
picks up its wall item. A on a floor tile picks up the `obj` item there first; a rug can be picked up only from a
tile with no `obj` on it. Picking up a multi-tile item keeps the grab offset (the item does not jump to put its
anchor under the cursor). While a wall item is held the cursor stays on the segments (a new wall purchase starts
on the segment nearest the floor cursor). The cursor moves only on d-pad input (2.8).

**LIVE context action (A):** on Wick: CHEER (or RELIGHT when he is a coal); on an object: its action menu; on a
free floor tile: WALK HERE; on the door (the entry tile): GO TO WORK / READ LETTER / SELL BERRIES. Object menus:
beds SLEEP, NAP; crate SNACK, EAT BERRY; stove and hearth COOK MEAL (hearth also WARM UP); workbench WHITTLE,
TINKER; planter PLANT / WATER / HARVEST / CLEAR; tub SCRUB; music box PLAY TUNE; bookshelf READ; seats SIT;
fishbowl WATCH, FEED; stargazer STARGAZE; lamps one row, LIGHT ON or LIGHT OFF; fern TEND; straw pile also
BRUSH OFF. The first entry is preselected. Every label is at most 13 characters (the longest, `SELL BERRIES`, has
12).

**HUD (LIVE):**

| Rows | Content |
|---|---|
| 0-8 | top bar, VOID: sun (AMBER `circ` r2) or moon (FOG disc minus a VOID disc) at x 2-6; clock `HH:MM` (`numz(h, 2)`, `:`, `numz(m, 2)`) in FROST at x 11; `DAY <n>` at x 36 (FOG "DAY ", FROST number); the mood word in its colour at x 70 (the longest, `FLICKERY`, ends at x 101); the letter icon at x 110 while any of today's goals is open; the bead icon at x 132 and the count in GLOW from x 139 (shift left if wider) |
| 9 | DUSK separator |
| 10-124 | the room. 8x8: back corner at (80, 44), walls rise to y 20, floor to y 108, slab to y 112; smaller rooms are centred (`OY = 44 + (8 - N) * 4`) |
| 125-131 | toast and hint line, one message with a VOID shadow, by priority: (1) a toast, centred, from a 4-entry queue (each shows 120 ticks, or 60 while another waits; a full queue drops its oldest waiting entry, so a placement's `+1 COZY`, a goal and the next tutorial prompt in one tick all get seen): FROST for news (`+12 BEADS`, `LEVEL 3!`, `+2 COZY`), FLAME for warnings (`WICK IS HUNGRY`), AMBER for goals and tutorial prompts (`GOAL DONE: COOK A MEAL`); (2) in DESIGN while holding: the held item's name (FROST) and price (GLOW), or `SELL +<refund>` (AMBER) for a placed item; (3) the hover hint in FOG at x 2: the thing under the cursor and its A verb (`WORKBENCH  A:USE`, `WICK  A:CHEER`, `FLOOR  A:WALK`, `DOOR  A:USE`; in DESIGN `STOOL  A:PICK UP`), plus `SEL:DECORATE` ending at x 158 in LIVE while beads >= 15 |
| 134 | DUSK separator |
| 135-143 | needs bar, VOID: 5 cells 32 px wide at x = 1 + 32i: icon at (x, 137), VOID frame 23x4 at (x+7, 138), fill 21x2 at (x+8, 139); FUEL, REST, JOY, TIDY, COZY |

Emote bubble: a FROST 9x10 rounded box **beside** the head flame, never centred above it (1.3): its left edge
6 px right of Wick's sprite x (the flame spans x + 1 .. x + 5), its top 6 px above the flame's top, the tail at
its bottom-left corner pointing at the flame; shown at most 120 ticks; it holds a 5x5 icon in dark ink (VOID,
STEEL, EMBER; light-on-light icons are unreadable).

**DESIGN HUD:** top bar `DESIGN` (AMBER) at x 2; `ITEMS 8/12` (FOG/FROST) at x 32 (at most 11 glyphs, ends by
x 75); the COZY heart icon at x 80 and the COZY target in percent from x 87 (`12%`, FROST), shown as `12>20%`
with the new value in AMBER while the held item would change it (at most 7 glyphs, ends by x 114); beads right
(the icon moves left to x 129 for a 6-digit count). The bottom bar (rows 135-143, in place of the needs bar),
FOG: empty-handed `A:PICK B:SHOP START:HOUSE SEL:DONE`; holding a placed floor item
`A:PLACE B:BACK SEL:TURN START:SELL` (34 glyphs, 136 px); holding a new floor purchase `A:PLACE B:BACK SEL:TURN`;
holding a wall item the same without `SEL:TURN`. The held item's name and price (or `SELL +<refund>`) show on the
toast line. Until the tutorial is finished, the 7x7 compass sits at (151, 136). Cursor: an 18x10 diamond outline
sprite in FROST, blinking 3:1. A held floor item shows its footprint outlined per tile, AMBER when valid and
FLAME blinking when invalid, and its sprite as a ghost at the cursor (all-FOG through a `pal` loop when invalid);
4.G.5 draws them over the furniture. Placing an item toasts its effect: `+2 COZY`, or `ALREADY HAVE ONE` when a
kind already placed adds nothing. Back in LIVE, if the COZY target rose while in DESIGN, Wick waves with a heart
emote (an animation of at most 60 ticks, not an action: `w_state` and `g_auto` do not change).

**Placement rules** (all must hold; checked only when the held item or cursor changes):

1. The footprint is inside the room.
2. Its layer is free (`obj` items do not overlap `obj` items; `flat` items do not overlap `flat` items).
3. It does not cover the entry tile. If it covers Wick, he hops to the nearest free tile (Wick never blocks).
4. The HEARTH touches a back wall (x0 == 0 or y0 == 0); one PLANTER per house.
5. Reachability: a BFS from the entry tile still reaches Wick's tile (after any hop) and at least one free
   neighbour tile of every `obj` item. Empty pockets that nothing needs are allowed (an empty corner boxed in by
   furniture is fine); WALK HERE on an unreachable tile toasts `CAN'T GET THERE`, and wandering and Wick's hop
   choose only reachable tiles.
6. Buying is refused in the catalogue when the house is at `HOUSE_CAP` (`HOUSE IS FULL`) or beads are short.

A refused placement keeps the item held, queues the buzz (square 110 to 90 Hz, 120 ms) and toasts the reason:
`NO ROOM`, `DOORWAY`, `BLOCKS THE WAY`, `BACK TO A WALL`, `ONE PLANTER`. Selling asks for confirmation (in-game
panel), refunds 60% (starters 0). A wall item moves along the back-wall segments (not the door segment) and is
limited by `WALL_CAP`.

**Panels (drawn over the room):**

- **Action menu** (`g_panel = 1`): 64 px wide beside the object (flipped near the screen edge): a 1 px border,
  1 px padding and 15 glyphs (`> ` plus a label of at most 13); 2-4 rows 8 px apart; the selected row has an
  AMBER `>` and FROST text, the others FOG; a row the critical override refused shows a FLAME `!` in place of
  the `>` (4.G.3). UP/DOWN, A choose, B close. No input lockout (2.8).
- **CATALOG** (`g_panel = 2`): `rect(4, 12, 152, 120)`. Row 14: 6 tab icons at x = 10 + 24i (REST, FOOD, JOY,
  CARE, DECOR, WALL), the current one underlined AMBER. Cards 3 x 2, 46x46 at x = 8 + 48c, y = 24 + 48r, DUSK
  background, the selected card with an AMBER border; the sprite centred in the top 34 px, the name at card
  y + 38. Locked items: a DUSK silhouette (all 16 colours `pal`'d) and `LV <n>` in FOG. Info row y 124-131: bead
  icon and price (GLOW, FLAME if unaffordable), the effect icons, and the cozy points as 1-4 heart icons
  (AMBER; FOG with `HAVE ONE` when that kind is already placed, since duplicates add nothing). D-pad moves
  between cards; LEFT from column 0 and RIGHT from column 2 change tab, wrapping at both ends (LEFT on REST goes
  to WALL). A buys (closes and holds the item); B closes. It remembers its tab and card while the cart runs; it
  first opens on REST / STOOL (2.8).
- **HOUSE menu** (`g_panel = 3`, START in DESIGN with empty hands): CATALOG / FLOOR STYLE / WALL STYLE /
  EXTEND / DONE. The style pickers (`g_panel = 9`) preview live on the room as you move; A buys (confirm),
  B cancels. EXTEND shows the next size, price and level, and is refused while an item covers the new entry
  tile or a wall item hangs on the new door segment (`CLEAR THE DOORWAY FIRST`); existing items keep their
  coordinates.
- **WHITTLE** (`g_panel = 4`): `rect(16, 44, 128, 44)`; `WHITTLE` (AMBER); a 100x6 DUSK bar at (30, 60) with the
  zone in AMBER and the marker as a 2x10 FROST bar; 3 cut pips; the result line (`FINE TRINKET +12` in GLOW),
  then `A: AGAIN  B: DONE`.
- **LETTER** (`g_panel = 5`): a paper card `rect(20, 30, 120, 70)` in MIST with VOID text and a FOG border; 3 goal
  lines with a 5x5 box each (an AMBER tick when done) and the hint for open goals.
- **PAUSE** (`g_panel = 6`): RESUME / LETTER / SPEED 1X or 2X / HELP / START OVER.
- **Confirm** (`g_panel = 7`): two rows (YES / NO), NO preselected. **HELP** (`g_panel = 8`): keys, the
  compass and the needs legend.

#### 4.G.5 Isometric rendering (proven in the prototype)

- **Tile:** a 16x8 diamond with rows 2, 6, 10, 14, 14, 10, 6, 2 px wide (pixel-centre sampling of
  `|sx|/8 + |sy|/4 <= 1`); it tiles with no gaps or overlaps at offsets (+-8, +4).
- **Grid to screen:** the top corner of tile (x, y) is `sx = OX + (x - y) * 8`, `sy = OY + (x + y) * 4`; the
  floor sprite goes at (sx - 8, sy). An object anchored at its back tile (x0, y0) with turned footprint w x d and
  sprite height H goes at `(sx(x0, y0) - 8 * d, sy(x0, y0) - (H - 4 * (w + d)))`, with flip-x when turned (the
  mirror swaps the grid axes, so one sprite serves both orientations and wall-backed items face the room).
  Positions are cached per object in `rebuild()`.
- **Sprite sizes:** width `8 * (w + d)` (1x1: 16, 2x1: 24, 2x2: 32); height at most 32, so the object may rise
  at most `32 - 4 * (w + d)` px above its base diamond.
- **Grid arrays:** a 10x10 grid with a one-cell blocked border (`cell = (y + 1) * 10 + x + 1`), so BFS needs no
  bounds checks; `u8[100]` arrays for occupancy (obj and flat), walkability, BFS distance and queue, light level
  (4.G.7).
- **Walls:** the two back walls are drawn full height (24 px; STEEL above a SLATE wainscot, FOG rail, MIST cap,
  DUSK base), the left along x = 0 and the right along y = 0, with a back-corner line and wall-end posts. The
  two front walls are cut away (a diorama with a 4 px slab edge), so walls never hide anything. The door is
  drawn on the right wall at x = N - 2.
- **Draw order:** 1 `cls` (NIGHT by day, VOID at night, a few FOG star pixels above the walls at night);
  2 the slab (4 px `line`s along the front edges: MIST/STEEL left, FOG/SLATE right); 3 floor tiles; 4 back-wall
  segments, wall items, the corner line and the posts; 5 flat items; 6 the cursor's floor diamond; 7 objects
  back to front (since row 9 of the build log, Wick is drawn after the last object with a FRONT depth test, not inserted); 8 the x-ray silhouette if needed; 8a the **pointer layer**, over every
  object: the cursor again as a dotted diamond (every other pixel) when its tile holds an `obj` item, plus a 5x3
  AMBER arrow just above the hovered object's sprite top (objects only: on Wick's tile the floor diamond is
  enough, so nothing floats over his head, 1.3); a cursor on a wall segment outlines that segment; in DESIGN the
  held item's ghost, then its footprint outline on top (AMBER when valid, blinking FLAME when invalid);
  9 particles, bubbles, toasts; 10 `camera(0, 0)`, `palreset()`, then the HUD and panels. So the cursor is
  visible on the workbench at NEW HOME, and the invalid footprint is visible over the workbench at tick 750
  (4.G.9 frame review).
- **Depth sort:** `before(a, b)` is true if a is strictly behind b on one axis (`a.x1 < b.x0` or `a.y1 < b.y0`)
  and b is not strictly behind a on the other; side-by-side pairs and ties fall back to the centre sum
  `x0 + x1 + y0 + y1`. With footprints of at most 2 tiles a side, the centre sum never contradicts the strict
  rule. An insertion sort in `rebuild()` (layout changes only). Historical (waves 1 to 3, retired by row 9 of the build
  log): Wick was inserted with the same comparator using his footprint (both tiles while he walks between them); when he
  sat or slept on an object he was drawn right after it at a per-kind seat offset. Since row 9, every object stamps a
  depth tent and Wick is drawn last with a FRONT test at `wick_dz()`.
- **X-ray** (historical wording; since row 9 six probe pixels on his body read the depth buffer, see row 9): every object drawn after Wick whose sprite box overlaps his body sets `hidden`; at the end Wick is
  redrawn as a flat FOG silhouette (all 16 colours `pal`'d to FOG) with his real flame on top.
- **Camera:** rooms never scroll in this version; `camera()` is used only for a 1 px shake on a thunder rumble
  at night (rare, `rnd`), applied around the room drawing only.
- **Day and night:** phases dawn 06-07 and dusk 18-19 (half light everywhere), night 19-06. The static light map
  is built in `rebuild()`: each light that is on (TIN LAMP r1 and FLOOR LAMP r2 while ON, the stove r1 while
  cooking, the HEARTH r3 always, a WINDOW on its two front tiles by day) adds `2r - manhattan` to the tiles around
  it; Wick adds `2 * WICK_LIGHT - manhattan` as he moves. Tile states: lit (>= 2), half (1), dark (<= 0). Three
  palette states, each its own tiny function: lit (no remap), half (blue-greys one step darker, FLAME/BLAZE one
  step down, TIDE to STEEL), dark (blue-greys two steps darker, the fire ramp darkened). `set_state()` changes
  the palette only when the state changes. The floor is drawn by state from cached tile lists rebuilt only when
  Wick changes tile, the layout changes or the phase changes, so a night frame costs about a day frame. Windows
  show TIDE glass by day and NIGHT glass at night. Wick is always drawn lit. **DESIGN mode is always drawn with
  the lit palette** (lamps shown as on), whatever the hour, so furniture can be judged while placing it; the
  night palettes return with LIVE.
- **Animation:** Wick walks in 4 directions with 2 frames (front and back sprites x flip-x); a 1 px idle bob
  every 30 ticks; the head flame flickers in 2 frames every 7 ticks; sit, sleep (lying), use (arms up) and coal
  frames. Emotes: heart, note, Zzz, food, sand drop, `!`, `...`. Particles: a 16-slot ring buffer (hearth sparks,
  Zzz, hearts, soot, sawdust, coins on a sale). The hearth and stove fire flicker by swapping `pal(AMBER, GLOW)`
  on alternate 8-tick phases; the music box lid bobs while it plays.

#### 4.G.6 Sprites and sound

**Canonical layout.** Every sprite block in `console/carts/*.ember` uses the canonical layout, and
`ide_sprite_test.cjs` gates it (plan_SPRITE_EDITOR 2.1, 6.1 item 1): `r"""` ends the opener line; one row per line, no
blank lines between rows; every row has the same indent and the same width (1 to 32 characters); rows hold only `0-9`,
lowercase `a-f` and `.`, with no spaces inside; the file has LF line endings; the closing `"""` sits on its own line
after only spaces or tabs. The device still accepts any body this section allows, and the pixel editor still opens it;
only the shipped carts are gated. A block that is not canonical is rewritten by the first stroke on it (status
`reformatted sprite <id> to one row per line`).

**Budget** (RC 2.6 hex art in raw strings, lowercase digits; at most 60 of 64 ids, 2.12):

| Group | Sprites | Sizes |
|---|---|---|
| Floor tiles | stone, plank (4 floor styles by `pal`) | 16x8 |
| Walls | wall segment (left; flip-x = right; 4 styles by `pal`), door | 8x28 |
| Wall items | window, wall clock, painting (overlaid on a segment) | 8x28 |
| Furniture | 22 kinds, one sprite each (turning = flip-x) | 16x15..16x30, 24x21..24x23, 32x16 |
| Wick | front A/B, back A/B, sit, sleep, use, coal | 7x8 (sleep 11x6) |
| Keepsakes | scarf, lantern, leaf charm (overlays with per-pose offsets, 4.G.2) | at most 5x5 |
| Head flames | big A/B, small A/B (mood tint by `pal`) | 5x5, 3x4 |
| Icons | FUEL, REST, JOY, TIDY, COZY, bead, heart, `!`, Zzz, letter | 5x5 |
| UI | cursor diamond | 18x10 |

That is about 55 (the compass is drawn with `line`). Styles cost no sprite slots. They are `pal` remaps that
keep the large wall and floor areas blue-grey and add warm accents, so EMBER and CINDER furniture always reads
against the shell (1.3 "cool shell and warm furniture"). The wall segment is STEEL above a SLATE wainscot with a
FOG rail, a MIST cap and a DUSK base (4.G.5); a wall style's remap is active only while the segments are drawn
(`palreset()` before the door and the wall items):

| Style | Remap |
|---|---|
| PLASTER (wall 0) | none |
| TIMBER (wall 1) | dark wood trim: `pal(FOG, CINDER); pal(MIST, EMBER)`; STEEL and SLATE stay |
| LIMEWASH (wall 2) | light and cool: `pal(STEEL, MIST); pal(SLATE, FOG)` |
| EMBERGLOW (wall 3) | warm trim: an AMBER cap, a BLAZE rail and an EMBER base band, `pal(MIST, AMBER); pal(FOG, BLAZE); pal(DUSK, EMBER)`; STEEL and SLATE stay |
| FLAGSTONE (floor 0) | none (the stone sprite: SLATE, DUSK grout, STEEL flecks) |
| OAK PLANK (floor 1) | the plank sprite, drawn cool (weathered grey boards: STEEL and SLATE with DUSK seams) |
| SLATE CHECK (floor 2) | the stone sprite, every other tile by `(x + y) % 2` one step darker: `pal(SLATE, DUSK); pal(STEEL, SLATE); pal(DUSK, NIGHT)` |
| HEARTH TILE (floor 3) | the stone sprite with CINDER grout: `pal(DUSK, CINDER)` on the cool base |

**Sprite definitions are split** over several functions (`load_sprites_room()`, `load_sprites_items()`,
`load_sprites_wick()`, `load_sprites_ui()`), each at most 28,000 bytes of literals (2.12), all called from
`load_sprites()`, which `@entry` and `@on_reload` call. Redefining a sprite inside `@on_tick` costs about 110 units
for 16x16 (measured), so a later, larger catalogue can page previews into free slots; paging must be redone after
`@on_reload`.

**Materials:** wood CINDER/EMBER with FLAME edges; fabric BLAZE/FLAME/AMBER; metal and stone FOG/STEEL/SLATE;
glass and frost ferns TIDE/MIST; light sources AMBER/GLOW; floor SLATE. The shell stays cool and the furniture is
the warm splash.

**Reference art** (exactly as rendered in the prototype frames; palette digits from RC 2.2, `.` = transparent):

```ember
// Wick, front, walk frame A (7x8): FROST wax 7, MIST shade 6, VOID eyes 0, FLAME blush a, FOG feet 5
sprite(r"""
    .77777.
    7777776
    7707076
    7a777a6
    7777776
    7777766
    .77776.
    .5...5.
""", S_WICK_F0);
// head flame (5x5), drawn 5 px above the body; the VOID pixel is the wick; mood recolours it with pal()
sprite(r"""
    ..c..
    .bcb.
    .cdc.
    bdedb
    .b0b.
""", S_FLAME0);
// floor tile, flagstone (16x8): SLATE 3, DUSK 2 grout on the two back edges, STEEL 4 flecks
sprite(r"""
    .......22.......
    .....233332.....
    ...2333333332...
    .23333333343332.
    .33334333333433.
    ...3333333333...
    .....333433.....
    .......33.......
""", S_FLOOR_STONE);
```

**Sound cues** (voice wave, f0 to f1 Hz, ms, volume; tuning): cursor move square 880 Hz 15 ms vol 3; menu open
triangle 660 to 990 Hz 50 ms; buy square 523 to 784 Hz 80 ms then 1047 Hz 60 ms; invalid square 110 to 90 Hz
120 ms vol 8; place noise 400 to 200 Hz 40 ms plus triangle 330 Hz 60 ms; sell pulse 784 to 523 Hz 80 ms; good
cut triangle 1046 Hz 40 ms; miss noise 300 to 200 Hz 40 ms; trinket done, level up and goal done: short jingles on
a step sequencer (as LAST EMBER's); emote pop triangle 1200 Hz 20 ms; relight as in 4.G.3; the music box plays an
8-16 note triangle tune through the sequencer while in use.

#### 4.G.7 Simulation, code structure and performance rules

**Clock:** `g_min` 0..1439, `g_day` 1.., `g_mt` accumulates ticks; one game minute passes every `MIN_TICKS`
ticks at 1x, `MIN_TICKS / 2` at 2x (PAUSE menu), and `max(1, MIN_TICKS / SLEEP_SPEED)` while Wick sleeps at night
or is away. A button press drops the speed to the menu speed; the sleep or away speed resumes 180 ticks after
the last press (a tap no longer turns a 24 s night into a 96 s one). DESIGN mode, TITLE and every LIVE panel
pause the clock (the whittle panel runs `WHITTLE_MIN` minutes at each trinket instead). `minute_step()` runs
once per game minute: needs, activity timers, garden, work shift, the hourly autosave, goal checks.

**Path finding:** BFS on the 4-neighbour grid over `walk[]` (precomputed in `rebuild()`: `obj` items block,
rugs do not); queue `bq: u8[100]`; the path is read back down the distance field into `path_x/path_y`
(at most 64 steps). Any layout change calls `rebuild()`; the layout-edit site, not `rebuild()`, then makes Wick
re-plan (2.8). The use tile of an object is its nearest reachable free 4-neighbour tile (beds, seats and the tub
then move him onto the object's seat anchor).

**Wick states** (`w_state`): IDLE (idle animation; autonomy after `IDLE_WAIT`), WALK (one tile per `STEP` ticks;
on arrival face the object, move onto its seat anchor if it has one, then USE), USE (apply the gains each game
minute until an end condition), SLEEP (a USE variant: lying frame, Zzz, the night speed-up), AWAY (the work
shift), CRAFT (the whittle panel is open; the use frame on each cut), COAL (frozen until RELIGHT).

**Determinism:** all randomness from `rnd()` (seeded by the host per cold start, kept across hot swaps); no
wall clock; the daily letter from the day hash only; under a fixed seed and input script everything is
reproducible (golden lines).

**Code layout** (one file, in this order, each section under a `// ----` banner as in LAST EMBER):

1. Header comment: what the game is, the controls, and three live-coding invitations: recolour Wick (fill in
   `tint_wick()` with `pal(...)` lines; `pal(BLAZE, TIDE); pal(AMBER, MIST)` gives a blue flame), redraw or add
   furniture (one sprite, one entry in each `K_` table, one `case` in `item_name()`: it appears in the catalogue on
   the next swap; ids 22..31 and 4+ sprite slots are free), tune the life (`DECAY`, `MIN_TICKS`, `WICK_LIGHT`,
   `pal_dark()`, the whittle zones, prices, the letter goals).
2. Palette, button and sprite-id consts.
3. The tuning block (2.11).
4. Catalogue tables: `const` arrays of 32 entries indexed by kind (`K_SPR`, `K_W`, `K_D`, `K_FLAT`, `K_LIGHT`,
   `K_PRICE`, `K_LEVEL`, `K_COZY`, `K_TAB`, `K_N1/K_G1/K_N2/K_G2` adverts, `K_SEAT`, `K_SEATX/K_SEATY`), the
   per-tab card lists, the wall-kind tables.
5. State globals: the 2.8 contract globals plus UI, clock, economy, garden, Wick, design, whittle, particles,
   sequencer; derived caches.
6. Sprite functions (split, 4.G.6).
7. Text tables: `item_name(k)`, `action_name(a)`, `goal_text(g)`, `mood_word(m)` as `switch` statements of
   `text("...")` literals (no strings on the console).
8. Grid and layout: `cell`, `tsx/tsy`, `rebuild()`, `can_place()`, `reach_ok()`.
9. Path finding: `bfs()`, `make_path()`, `use_tile()`.
10. Clock and needs: `minute_step()`, `mood()`, `cozy_target()`.
11. Wick: the state machine, `wick_decide()`, actions, emotes, coal and relight.
12. Activities: whittle, garden, work shift, letter and goals.
13. Design mode: cursor, hold/place/turn/sell, styles, extension.
14. UI: HUD, toasts, menus, catalogue, HOUSE menu, pause, help, confirm, title.
15. Render: light states, floor lists, walls, objects then Wick on the depth natives (row 9 of the build log), x-ray, particles.
16. Save: `save_game()`, `load_game()` (2.9).
17. Sound: cues and the step sequencer.
18. Lifecycle: `@entry` (sprites, `load_game()`, `rebuild()`, `return 1`), `@on_reload` (sprites, the layout
    check of 2.8, `rebuild()`, invalidate every cache key), `@on_tick` (latch input, then exactly one
    `tick_title/tick_live/tick_design` and one `draw_*`).

Expected size: 3,500 to 4,200 lines and 130-155 KB (about 1,100 lines of sprite art), within 2.12.

**Performance rules (binding; they come from the measurements in the header):**

1. **Fixed arrays are charged their whole size per index.** Use the smallest element type: `u8` for grids,
   queues, light levels and flags; `i64` only for the small contract arrays (`i64[24]` costs about 28 units per
   read) and scalars. Never index an array larger than 256 bytes inside a loop that runs per tick. Exempt:
   the event-only `save_game()` and `load_game()` (their local `i64[38]` costs about 42 units per index; a
   save-shaped probe with a larger local `i64[64]` measured 16,451 units per call, an upper bound for the 38-word
   version, and they run on a few ticks per game hour). Never use struct arrays.
2. **Slice views** (`let g: u8[] = grid[..];`) cut units but showed a 5x wasm2js slowdown in one
   insertion-sort shape: use one in a hot loop only if `bench.cjs` shows it faster on **both** modules.
3. **Code is charged whether or not it runs.** Dispatch modes, states, panels and palette states to small
   functions; keep loop bodies tiny and move rare branches into helpers; split day and night loops; never call
   `item_name()` or another big `switch` per tile.
4. **Derived data is rebuilt only on change:** `rebuild()` on layout changes; floor lists on a tile, layout or
   phase change; palette state only when it changes; the light map in `rebuild()`.
5. **Expensive decisions are rare:** autonomy decides once per idle period (never every tick); BFS runs on a
   decision, an order or a layout change; placement checks only when the held item or the cursor moves.
6. Globals need literal initializers that list every element (`[0, 0, ...]`); there is no repeat syntax.
7. `save_game()` only on the 2.9 events (it writes localStorage through the page).

**Bench** (compile time and ms per tick on both modules). Copy `S/plan2_platform/bench.cjs` to `G/bench.cjs`
(if it is gone, write the equivalent: it loads a module with `require`, loads the cart through the RC 2.15
`load()` pattern 5 times with FORCE_COLD and once more as an identical hot swap, then ticks the script and prints
`compile_ms min=..`, `swap_ms min=..`, `units avg=.. max=..`, `ms_per_tick avg=.. max=..`) and add the `home`
script of 2.6 as an input choice. Copy `web/console/ember_console.js` and `ember_console_js.js` to `G` after each
H rebuild (the 8- or 64-slot difference does not matter for timing).

#### 4.G.8 Iteration loop and publishing

All commands from `REPO/`. `CR` is `W/tools/console_run` once it exists, else `G/console_run_8` (no `--watch`
or `--saves-*` then: use `tracen` while developing and remove it before publishing).

```bash
G=$SCRATCH/cart2/g_work
CR=$SCRATCH/cart2/tools/console_run
mkdir -p $G/out_home
# 1. compile check: expect "load rc=0" and no record lines
$CR $G/homefire.ember --ticks 1 --quiet
# 2. the home script with the 2.6 checks
$CR $G/homefire.ember --input home --quiet --dump "20,31,390,650,730,750,830,850,3600" --out $G/out_home \
  --watch "g_mode,g_panel,g_beads,ob_n,g_hold_k,g_cx,g_cy,ob_k[3],ob_x[3],ob_y[3],ob_r[3],w_state,g_auto,g_min,g_coal" \
  --saves-out $G/saves_home.txt
for f in $G/out_home/*.ppm; do sips -s format png "$f" --out "${f%.ppm}.png" >/dev/null; done
```

Look at the PNGs with the Read tool (title at 20, LIVE at 31, the whittle panel at 390, the catalogue at 730,
the invalid ghost at 750, the placed stool at 830, play at 3600). Check every 2.6 row against the watch lines and
`G/saves_home.txt` (write `G/decode_save.py`, a decoder of 2.9, and `G/check_home.py`, which asserts the 2.6
table from the output).

```bash
# 3. survive: MIN_TICKS = 2, starter hut, no input after START
sed 's/^const MIN_TICKS: i64 = 12;$/const MIN_TICKS: i64 = 2;/' $G/homefire.ember > $G/survive.ember
grep -c '^const MIN_TICKS: i64 = 2;$' $G/survive.ember          # must print 1
$CR $G/survive.ember --ticks 10000 --input "30:64,31:0" --quiet --watch-every 50 \
  --watch "g_coal,need[0],g_beads,g_day,g_auto,w_state" > $G/survive.txt
# 4. starve: FUEL decay 60000/h; first find the coal tick T, then relight at T+10
sed 's/^const DECAY: i64\[5\] = \[600, 420, 720, 300, 0\];$/const DECAY: i64[5] = [60000, 420, 720, 300, 0];/' \
  $G/homefire.ember > $G/starve.ember
grep -c '^const DECAY: i64\[5\] = \[60000, 420, 720, 300, 0\];$' $G/starve.ember   # must print 1
$CR $G/starve.ember --ticks 700 --input "30:64,31:0" --quiet --watch-every 1 --watch "g_coal,need[0],w_state" > $G/starve1.txt
# then, with T = the first tick showing g_coal=1:
#   $CR $G/starve.ember --ticks <T+40> --input "30:64,31:0,<T+10>:16,<T+11>:0" --quiet --watch-every 1 --watch "g_coal,need[0]"
# 5. restore from the home run's saves: TITLE with the saved house
mkdir -p $G/out_restore
$CR $G/homefire.ember --ticks 2 --saves-in $G/saves_home.txt --quiet --dump 2 --out $G/out_restore \
  --watch "g_mode,g_has_save,g_beads,g_xp,g_day,g_house,ob_n,ob_k[3],ob_x[3],ob_y[3],wall_n"
# 6. hot swap of the identical source keeps everything
$CR $G/homefire.ember --input home --quiet --swap $G/homefire.ember@2000 | grep -E '^SWAP|^ticks='
$CR $G/homefire.ember --input home --quiet | grep '^ticks='
# 7. timing on both modules
node $G/bench.cjs $G/ember_console.js $G/homefire.ember 3600 home 5
node $G/bench.cjs $G/ember_console_js.js $G/homefire.ember 3600 home 5
```

Also play it as a player would: write longer input scripts in `G/` (a full first day with buying, a work shift,
a garden cycle, extending to 6x6, a night, a coal and relight, selling, every panel) and look at the frames; the
game must be fun and readable at 160x144, not only correct.

**Publishing (binding).** Publish only a cart for which every pre-publish item of 4.G.9 is green. Each publish is
an atomic rename (the embed list names only `homefire.ember`, so the `.tmp` name is never embedded):

```bash
cp $G/homefire.ember console/carts/.homefire.tmp && mv console/carts/.homefire.tmp console/carts/homefire.ember
cmp $G/homefire.ember console/carts/homefire.ember
```

#### 4.G.9 Done when (G)

**Pre-publish (on `G/homefire.ember`, with `W/tools/console_run` and both module copies):**

- [ ] Compile: `load rc=0`, no record lines (no `warn` either), `entry_units <= 2000000`.
- [ ] `home`: exit 0, no `TRAP`; `max_units <= 250000` and `avg_units <= 40000` (2.12 targets; the test gate is
      500,000; the ms gates of the `bench.cjs` item decide when they disagree); every 2.6 check holds
      (`check_home.py` passes); the new-game words at tick 31 and slot 17 at 850 match 2.9.
- [ ] `survive`: exit 0; every watch line has `g_coal=0`, `need[0]` > 0 and `g_beads` >= 0; `g_auto` increases
      in every window of 24 consecutive samples (1,200 ticks) after tick 31; the last line has `g_day` >= 4.
- [ ] `starve`: `g_coal=1` within 600 ticks of START and stays 1 without input; in the second run, the watch
      line for tick T+10 has `g_coal=0` and `need[0]` > 0.
- [ ] `restore`: `g_mode=0`, `g_has_save=1`, and `g_beads`, `g_xp`, `g_day`, `g_house`, `ob_n` and the stool's
      `ob_k/ob_x/ob_y` equal `decode_save.py G/saves_home.txt`; frame 2 shows the title over the saved cottage
      with the stool. With slot 63 changed by 1 in a copy of the file: `g_has_save=0`.
- [ ] `swap`: the line `SWAP t2000 rc=1 kept=<k> added=0 reset=0` and the two `ticks=` lines end with the same
      `fnv=`. Two more swaps at tick 2000 under `home`, each from an edited copy: (b) the WORKBENCH's `K_W` entry
      set to 3 (its footprint now leaves the room at some anchor): no `TRAP` (rebuild() skips the item, 2.8);
      (c) `ob_k` declared `i64[32]` (a reset of that global): no `TRAP`, and the watch lines after the swap show
      `ob_n` and `ob_k[0..ob_n)` equal to the saved house (the layout check reloaded it from the slots).
- [ ] `bench.cjs`: compile and swap minimum <= 100 ms (wasm EH) and <= 350 ms (wasm2js); ms per tick mean
      <= 1.0 (wasm EH) and <= 4.0 (wasm2js), worst <= 100 ms (wasm2js). Record the numbers in the report.
- [ ] A 20-minute scripted play run (72,000 ticks, the long scripts above) has no trap and `max_units <= 400000`.
- [ ] Typical-player run (information; it checks the 4.G.3 pacing table): `G/gen_typical.py` writes a fixed
      input script for a daily routine (morning snack, whittling runs with A tapped at fixed intervals, one work
      shift, a care stop at the tub or the straw pile in the afternoon, once a day the catalogue: buy the next card
      in a fixed order and place it on a tile the script picks, refusals simply buzz; bed at 23:00, the letter each
      morning). Watch lines at real minutes 3, 10, 30 and 50 (ticks 10,800, 36,000, 108,000 and 180,000) print
      `g_day`, `g_level`, `g_beads`, `g_house` and `need[4]`. Record them next to the table; if a level arrives more
      than a factor of 2 earlier or later than the table says, retune consts only (8.G.8) and re-run.
- [ ] Limits: `console_headless_test` section 3 prints HOMEFIRE within 45,000 ops and 40,000 literal bytes;
      `n=$(LC_ALL=C tr -d '\11\12\15\40-\176' < G/homefire.ember | wc -c); [ "$n" -eq 0 ]`;
      `grep -c $'\r' G/homefire.ember` prints 0; the pinned lines of 2.11 each appear exactly once
      (`grep -c '^const MIN_TICKS: i64 = 12;$'` and `grep -c '^const DECAY: i64\[5\] = \[600, 420, 720, 300, 0\];$'`
      print 1); `grep -cE '^global (g_mode|g_panel|g_has_save|g_day|g_min|g_beads|g_xp|g_level|g_house|ob_n|wall_n|g_coal|w_tx|w_ty|w_state|g_cx|g_cy|g_hold_k|g_auto|g_rank|g_merit|g_ev|dr_ph|dr_pts|dr_game|dr_best|dr_last|dr_play|dr_deep|w_wmood|menu_sel|ts_n): i64 ' G/homefire.ember`
      prints 32 and `grep -cE '^global (ob_k|ob_x|ob_y|ob_r): i64\[24\] |^global (wall_k|wall_s): i64\[12\] |^global need: i64\[5\] |^global ts_id: i64\[4\] |^global dr_bg: i64\[4\] ' G/homefire.ember`
      prints 9.
- [ ] Originality (1.3): `grep -niwE 'sims?|simoleons?|simlish|plumbob|maxis|tamagotchi|tama|bandai|electronic arts' G/homefire.ember`
      and `grep -nw 'EA' G/homefire.ember` print nothing; `grep -ciE 'dino|cactus|cacti|pterodactyl' G/homefire.ember`
      prints 0; no sprite row contains `A`-`F`
      (`grep -nE '^[[:space:]]*[0-9a-fA-F.]*[A-F][0-9a-fA-F.]*[[:space:]]*$' G/homefire.ember` prints nothing).
- [ ] Frames reviewed: day, night, dusk, the catalogue (one locked card), a full 8x8 house, coal, the whittle
      result, the letter, the title with a save (an 8x8 save too: title and subtitle clear the walls); the
      cursor visible on the workbench at NEW HOME (tick 31) and the invalid footprint visible over the
      workbench at tick 750; the 8x8 cottage with every wall and floor style: each item's outline readable
      against walls and floor; Wick with each keepsake; an emote bubble beside the flame; every action-menu
      label and catalogue name inside its box (the longest menu row, `> SELL BERRIES`, inside the 64 px menu).
      Wave 3 adds: the dream title card (six lines, no overlap), play, result card and eyelids; the pause menu
      with six rows and `SAVED!` (`RESUMES DAY` ends by x 126); the firefly against dusk and night walls; rain by
      day and night; the market `-20%` card; Wick asleep on a turned COT (head at the pillow end).

**Post-publish (repo files, after the final publish):**

- [ ] `cmp G/homefire.ember console/carts/homefire.ember` succeeds; `ls -a console/carts` shows no `.tmp` file.
- [ ] Docs (4.G.10): the RC 4.C.6 native-name loop over `docs/guide/40-console/00-ember-pocket.md` still prints
      nothing; `grep -c 'Remix HOMEFIRE' docs/guide/40-console/00-ember-pocket.md` prints at least 1;
      `grep -nE 'slot 0\.\.7|8 integer slots' docs/guide/40-console/00-ember-pocket.md` prints nothing; the
      originality greps above print nothing on the guide.
- [ ] `git status` shows only 3.G files changed by G.

#### 4.G.10 Docs (`docs/guide/40-console/00-ember-pocket.md`)

1. The opening says three carts ship: HELLO, LAST EMBER and HOMEFIRE.
2. Saves: `save`/`load` rows and section 8 say slots 0..63, 64 integer slots per cart. Small games keep a best
   score in slot 0 (LAST EMBER does); bigger games pack their state across slots (point to HOMEFIRE's layout as
   an example: a magic/version word in slot 0, the house in slots 1..37, a checksum of slots 0..37 in slot 63,
   slots 38..47 holding its extras with their own checksum, and slots 48..62 left free for remixes).
3. Replace the tip "Struct arrays are slow to touch" with a **Performance rules** box: fixed arrays are charged
   their whole size on every index (a metering rule, not real time), so keep arrays small and typed (`u8`, `i16`)
   and avoid struct arrays; code in untaken branches and called functions is charged anyway, so dispatch to
   small functions and keep loop bodies small; at most 32 KB of string literals per function (split sprite
   definitions); rebuild derived data only on change; measure with `ec_stat` units in the perf readout.
4. A new section **Remix HOMEFIRE** (after "Remix LAST EMBER"): where the tuning block, the `K_` tables, the
   sprite functions and `tint_wick()` live; how to add a furniture kind (sprite, `K_` entries, `item_name` case,
   a tab list entry, an id from 22..31); why derived data is rebuilt in `@on_reload` (editing a footprint table
   mid-game never traps: an item whose footprint no longer fits is skipped until the edit is undone); that
   changing the type or size of a contract array (`ob_k: i64[24]`, say) resets it in memory, so the game reloads
   the house from the last save (`HOUSE RELOADED FROM SAVE`); the save layout and when to bump `HF_VERSION`;
   that slot 0 is HOMEFIRE's save header, so a remix that wants its own `save()` uses slots 48..62 (a
   `save(0, ...)` makes the save unreadable and starts a new home); a warning that renaming the cart orphans
   saves.
5. Nothing else changes; `docs/guide/00-index.md` already links the page.

### 4.E Group E: editor and page

`E = $SCRATCH/cart2/e_work` below.

#### 4.E.1 Sequence

| Step | When | Content | Lands on its own? |
|---|---|---|---|
| E0 | wave 0 (now) | pure modules and their node tests in `E/`: `ide_lex`, `ide_history`, `ide_sym`, `ide_md`, the engines of `ide_assist`, `ide_nav`, `ide_find`; `ide_logic_test.cjs`; `embed_console_docs.cjs`; `dev/ide_bench.html`. Start from `S/plan2_editor/proto/` if present (rewrite the comment that names the private product, 1.4) | scratch only |
| EP | wave 1, first | the page deltas G and H need (4.E.2) | yes |
| EA | wave 1 | F1 in `editor.js` + CSS, with the bench run (Chromium; Firefox and Safari if available) | yes |
| EB | after EA | F2: `apply()`, `reveal()`, recording, Undo/Redo buttons, the app.js call sites, the hint | yes |
| EC | after EB | `ext` + `EP.IDE.attach`; then F6, F3, F4 with the phone strip | yes |
| ED | after EC | F5, E1, E2, E3 | yes |
| EE | after ED | F7 (required), then F8 (the cut zone with E3, 8.E) | yes |
| EZ | last | the static gates in `tools/check_console_web.sh`, the keymap card, README, all done-when items | |
| EF | after EZ, before wave 2 (11.2 item 7) | the whole guide in the Docs panel on top of EE's F8: 2.13.7, 2.13.8, 4.E.10, 4.E.11, the 5.4 additions, the README paragraph; then the gate, the 4.E.14 Docs items and both 1.4 commands again | yes |

**Rank by value** (if time runs short, cut E3 first, then F8; every other feature, F7 included, is required:
HOMEFIRE is about 4,000 lines and its guide sends remixers to its tuning block and tables, so find is essential,
and the docs viewer with coloured code blocks is the feature most recognisably carried over from the earlier
editor, while E3 is a generic convenience nobody asked for): 1 F2 undo/redo, 2 F1 tokenizer, 3 F3 signature help
and hover, 4 F4 suggestions, 5 E1 marks follow edits, 6 F5 go to, 7 F6 brackets and pairs, 8 F7 find/replace,
9 F8 docs viewer, 10 E2 gutter dots, 11 E3 line ops. E3 is built in ED but is the first thing dropped if EE
runs short (its keys then leave 2.13.4 and the Docs Keys section).

**Rejected (do not build):** a custom caret/selection engine (the textarea stays); caret protection inside
escapes; an ellipsize helper (CSS does it); any host natives or types from the private sources; `@obf`;
offering `@event` in completion (it stays highlighted per RC 4.B.8, but the console host never calls it); a `'`
auto-close pair (ember has no char literals); colouring user calls differently from natives; structural
(language-server style) diagnostics (the real compiler answers within 450 ms and is authoritative); the
private snippet bodies; "open in editor" on doc code blocks (it would replace the cart); `execCommand` editing
(kept only for the Copy fallback); a console command line (it needs ABI commands that do not exist; section 9).

#### 4.E.2 Page deltas for G and H (step EP)

1. **Saves (2.3):** `saveCount()`, `persistSaves()` and `writeSaves()` exactly as pinned, with
   `storedSaves(id)` returning the parsed array or `[]` (never null). No other `8` remains in the save code.
2. **`editor.js` NATIVES:** the `save` row text `store an int in slot 0..63 (LAST EMBER keeps its best score in
   slot 0)`; the `load` row unchanged.
3. **`index.html`:** the 2.13.5 `claude:search` meta text.
4. **`dev/mock_console.js`:** `_ec_save_count()` returning 64, a 64-int save area, a third placeholder cart
   `homefire` in `MOCK_CARTS`.
5. **README:** mention the third cart and the 64 slots; the scripts list (4.E.12).

#### 4.E.3 The single edit path

`ext.apply(start, end, text, selStart, selEnd, kind)` does nothing while the editor is read-only; otherwise, in
order: `ta.setRangeText(text, start, end)` and
`ta.setSelectionRange(selStart, selEnd)`; `reveal(selEnd)`; `history.record(kind, ...)` with the selection before
and after; then an internal `notify()` that schedules the once-per-frame highlight, calls `cb.onChange` and
emits `edit`. Every programmatic edit goes through it: Tab and Shift-Tab indent, the comment toggle, Enter
auto-indent, `}` dedent, `insertAtCaret` (swatches), suggestions, snippets, pairs, line moves, replace-all,
Revert and the stuck-draft restore. **Delete** `document.execCommand('insertText')` editing and the
40-line / 4,000-character branch (RC 4.B.8). Nothing dispatches synthetic `input` events (so nothing is
recorded twice).

`reveal(off)`: with `setRangeText` the browser does not reliably scroll the caret into view. Vertical: find the
line by binary search over `lineStarts()`; if it is outside `[scrollTop, scrollTop + clientHeight - lh]`, set
`scrollTop` so the line sits a third of the way down (as `jumpTo` does). On `(pointer: coarse)` the visible band
is the part of the textarea inside the visual viewport (`visualViewport.offsetTop .. offsetTop + height`, minus
the phone strip's height), so the caret line never hides behind the strip or the soft keyboard. Horizontal:
compare `caretRect(off).x` with `scrollLeft` and `clientWidth`. Then sync the overlay scroll.

Native typing is recorded too: `beforeinput` stores the selection and maps `inputType` to a kind (`insertText`
and `insertCompositionText` -> `type`; `deleteContentBackward`, `deleteWordBackward` -> `del-back`;
`deleteContentForward` -> `del-fwd`; paste, drop, cut -> `cmd`); `input` computes `EP.History.diff(h.text,
ta.value, hint)` with the selection start saved at `beforeinput` as the hint (2.13.2; without a saved selection,
the full diff); an empty diff is ignored. While composing (IME), re-filtering pauses and the step is recorded at
`compositionend`.

#### 4.E.4 F2: undo and redo

- Keys per 2.13.4; the Undo and Redo buttons per 2.13.5 (they are the main path on phones). `beforeinput`
  `historyUndo` / `historyRedo` (the Edit menu, the context menu, iOS shake or three-finger undo) is
  `preventDefault()`ed and mapped to our stack. If such an event is not cancelable or does not fire, the native
  result arrives as an `input` and is recorded as a `cmd` step; the stack can never diverge from the text because
  every record diffs against `h.text`.
- Exactly one step each: any Tab / Shift-Tab indent, comment toggle, Enter auto-indent, `}` dedent, swatch insert,
  suggestion accept, snippet, auto-closed pair, line move or duplicate, replace-all, Revert, the stuck-draft
  restore.
- Typing coalesces: a `type`, `del-back` or `del-fwd` step merges into the top step of the same kind when less
  than 700 ms passed, the edit is contiguous (`type`: `at == top.at + top.ins.length` and both deletions empty;
  `del-back`: `at + del.length == top.at`; `del-fwd`: `at == top.at`) and the insertion has no `\n`. A pause,
  a newline, a kind change, a jump or a selection replace starts a new step.
- Undo applies `setRangeText(del, at, at + ins.length)`, restores the selection from before the step, reveals
  it, pushes onto redo and calls `notify()` once (kind `undo`); an `applying` flag stops the input listener from
  re-recording. A new record clears redo. Caps: 1,000 steps and 4,000,000 characters per buffer (oldest dropped).
- One history per cart (a `Map` from cart id) for the page session. `readOnly`: undo and redo do nothing.

**app.js call sites:**

| Call site | Today | New |
|---|---|---|
| `coldLoadCart` (boot and cart switch) | `setValue(src)` | `setBuffer(cartId, src)`: switching back to a cart keeps its undo when the text matches |
| Revert (`popYes`) | `setValue(c.orig)`; popover "This can't be undone." | `replaceAll(c.orig, {notify: false})` (one undoable step), then the existing `clearTimeout` and `compile('reset')`. Popover text: `Replace your edits to <cart> with the original? Undo (Ctrl+Z) brings them back while this page stays open.` |
| `restoreStuck` | `setValue(t)` | `replaceAll(t, {notify: false})`: undoable, still not compiled until the next edit or Ctrl+S; `restoredPending` unchanged |
| boot fallback (a module failed) | `setValue(kept or notice)` | unchanged (fresh history) |
| `reboot` (abort recovery) | no `setValue` | unchanged (text and history kept) |

The hung-compile guard (RC 4.B.9) and the keymap button keep working unchanged.

#### 4.E.5 F1: incremental tokenizer and block lines

- **Colours stay the same, plus:** `def` colours the name after `fn`; `err` marks an unterminated `/*` or
  `r"""` (no closer anywhere below) on its own line only, from the opener to the end of that line (today the
  rest of the file flips colour while you type); `nat` applies only when the name is followed by optional spaces
  and `(` (so `line`, `frame` or `load` used as variables stay plain); the sprite-swatch rule becomes a body rule
  (whitespace anywhere is ignored and the body is only hex digits and `.`, as RC 2.6 parses it); `kw` and `decl`
  widen to the real lexer keywords (`as try catch throw yield sizeof offsetof static_assert link true false`,
  plus `auto constexpr namespace priv`).
- **Algorithm (`EP.Lex.Highlighter.update`):** split into lines; find the common prefix and suffix against the
  old lines; back the restart line up to the opener while `stIn[a] != 0`; back it up to `unterm` (if that is
  earlier) **only when the changed old or new lines contain that opener's closer** (`untermCloser`: `*/` for a
  `/*`, `"""` for an `r"""`), because otherwise the opener's status cannot change (an unterminated opener leaves
  the lines below it in state 0, so the `stIn` rule alone never reaches back to it); lex forward with `look`
  and, once past the edited region, stop when the new entry state equals the old `stIn` of the matching old line;
  splice the results. `ctxAt(off)` lexes only the current line's prefix from its `stIn`. A prototype of this rule
  had 0 mismatches in 3,000 random incremental-versus-full edits and cut S2 at 4,020 lines from 3.2 ms to
  0.22 ms average (2.14).
- **DOM:** `.ed-hl .ln { display: block }` with the markup unchanged. The patcher keeps today's
  html-versus-cache comparison and rewrites only the spans whose html changed (a restart from a far opener
  returns many unchanged lines). `content-visibility` is **optional** and allowed only under contingency 8.E.3.
- **Files:** `ide_lex.js`; `editor.js` drops `hlLine`, `highlightLines` and `isSpriteRaw` and calls the
  highlighter; CSS `.ln`, `.def`, `.err`, `--hl-def`.
- **Tests (5.4):** incremental == full over 3,000 random edits on both carts (including inserting and removing
  `/*`, `*/`, `r"""`, `"""`); a golden fixture exercising every class; the XSS fuzz (4.E.11); a one-time parity
  run against the old highlighter on both carts before deleting it (only `def` may differ).

#### 4.E.6 F3 signature help and hover; F4 suggestions, snippets and the phone strip

**F3.** Inside a call to a native or a cart function, a card above the caret line shows the signature, e.g.
`rect(x: i64, y: i64, w: i64, h: i64)`, with the current parameter in bold, then the native's description or the
function's doc comment (default parameters shown as `= 3`). It appears on `(` and `,`, follows the caret, and hides
on leaving the call, Esc, blur or scroll. While it shows, the RC error bubble sits below its error line (2.13.5), so
a half-typed call that fails the 450 ms compile never puts the bubble under the card. Method sugar `obj.f(a)`
highlights parameter index + 1. For parameters named `c` or `to` (from `cls`, `color`, `pset`, `pal`) a palette chip
shows the colour of the number under the caret. **Hover** (fine pointers only): resting 500 ms on an identifier
shows the same card for natives, cart functions, globals and consts (type and initializer, cut to 60 chars), structs
(members), enums (members with values) and locals (type). `callAt` walks back over balanced parentheses (skipping
strings and comments, at most 2,000 chars) and counts top-level commas. Lookup: `NATIVES` + `MATH`, then the cart
index. The card has `role="tooltip"`; the textarea gets `aria-describedby` while it shows; content is built with
`textContent` only. On phones the signature shows in the strip.

**F4.**

- Opens by itself in code after 2 identifier characters, or after 1 following `.`, `::` or `@`; on request with
  Ctrl+Space or Ctrl+I. Up/Down/PageUp/PageDown move; Tab accepts; Enter accepts only if the selection was moved
  or the popup was opened on request (otherwise Enter closes it and inserts the newline); Esc and any
  non-identifier character close it.
- 8 rows visible, 50 at most: a kind letter (`f g c s e n k`, `>` for snippets), the label with matched
  characters in bold (spans built with `textContent`), and a detail column; a detail pane shows the selected
  item's signature and doc. Accepting a function inserts `name()` with the caret inside (after `)` for zero
  arguments) unless a `(` already follows, then opens F3. Accepted items get a session boost.
- **Sources:** keywords and types; annotations (`@entry`, `@on_tick`, `@on_reload` only); `NATIVES` and `MATH`;
  cart symbols from `EP.Sym.index`; locals (parameters and `let`s before the caret in the enclosing function);
  members after `.` (the receiver's type, stripping one `[...]` per index; plus functions whose first parameter
  has that type; all struct members at a low rank if the type is unknown); enum members after `Name::`;
  snippets.
- **Contexts:** nothing in comments, strings or raw strings, after digits, or in name positions (after
  `let [mut]`, `fn`, `struct`, `enum`, `global`, `const`); only types, struct and enum names after a
  declaration's `:`, after `->` and after `as`.
- **Scoring** (ties alphabetical): exact-case prefix 300, case-insensitive prefix 200, subsequence at word or `_`
  boundaries 100, plain subsequence 50; kind bonus local 40, member 35, cart symbol 30, native 25, snippet 20,
  keyword 10; recently used +15; minus label length / 100.
- **Snippets (new for the console; every expanded form must compile in any cart):** `cart` (a skeleton with
  `@entry fn boot() -> i64 { return 1; }`, `@on_reload` and `@on_tick fn tick()`), `fn`, `struct`, `enum`,
  `global`, `const`, `for` (`for (let mut i: i64 = 0; i < ${1:8}; i += 1) { ... }`), `if`, `ife`, `while`
  (`while (${1:false}) { ... }`: the default condition is `false`, so the expanded loop never runs before it is
  filled in), `switch`, `btnp` (`if (btnp(${1:4})) { ... }`), `sfx`, `hiscore` (its slot is a tab stop,
  default `${1:0}`, with a comment that HOMEFIRE keeps its save header in slot 0 and leaves 48..62 free),
  `center` (with `textw`), `blink`, `sprite` (an `r"""` body), and the enum-value pattern. Statement snippets
  only at a statement start; top-level snippets only outside function bodies. Tab stops: Tab / Shift+Tab move;
  snippet mode ends on Esc, on leaving the snippet's range, or on Enter at the last stop; stops shift with
  `edit` events. **While snippet mode is active, the 450 ms auto-compile is held** (`ext.holdCompile(true)`,
  2.13.3), so a half-filled snippet never goes live; it compiles once when snippet mode ends, or at once on
  Ctrl/Cmd+S. (`while (false) { }`, `if (true) { }` and the `for` default compile with zero records; checked
  while revising.)
- **Phone (coarse pointer):** no floating popup. A strip above the soft keyboard (tracks `visualViewport`;
  without it, pinned to the editor's bottom edge) is **one 44 px row**: a horizontally scrolling area that holds
  up to 6 suggestion chips or the F3 signature while suggesting, and otherwise the fixed keys
  `{ } ( ) [ ] ; = " Tab`, with Undo and Redo pinned at its right end. Every target is at least 44 px tall and
  44 px wide, calls `preventDefault()` on `pointerdown`, and the strip shows only while the textarea has focus.
  `reveal()` keeps the caret line above the strip (4.E.3).
- **Accessibility:** the textarea gets `aria-autocomplete="list"`, `aria-expanded`, `aria-controls` and
  `aria-activedescendant`; options have `role="option"` and `aria-selected`; focus never moves.

#### 4.E.7 F5 go to; E1 marks follow edits; E2 gutter dots; E3 line ops

**F5.** Ctrl/Cmd+Shift+O or the **Go to** button opens a picker at the top of the editor listing symbols in file
order (`fn emit(x, y, vx, vy, life, col)  307`, `global hz: Haz[8]  132`; `@entry`, `@on_tick` and `@on_reload`
tagged). Typing filters with the F4 scoring; `:123` (or Ctrl+G, which pre-fills `:`) goes to a line. Enter jumps
with the caret on the name; Esc closes and returns focus. Go to definition (F12; Cmd+click on macOS, Ctrl+click
elsewhere, because Ctrl+click opens the context menu on macOS) resolves a local, then a cart symbol, then an enum
member, then a struct field; for natives it calls `openDocs(name)`, which opens the Docs panel and scrolls to
`#nat-<name>`. Optional and cut first (8.E.10): when nothing resolves and the token under the caret has the lexer
class `kw`, `decl`, `type` or `ann`, F12 calls `openDocs(word)`, which, once the lazy files have loaded, opens the
guide section `EP.DOCS.topics` names for it (4.E.10, 2.13.8); `defAt` does not change. After any jump the status bar shows
`jumped to <name> (line <n>) - Back to line <m>` (ASCII only,
like every page file) with Back as a link through the existing status `{link, fn}` parts (`cb.onNavigate`). The
picker is `role="dialog"` with `aria-label="Go to symbol"`, its input `role="combobox"` with a listbox. The doc
comment of a symbol stops at a blank line, a non-comment line or a banner (`/[-=*#~]{4,}/`), at most 4 lines and 200
chars.


**E1.** Squiggles, tints, gutter dots, the bubble and the trap triangle move with their lines when lines are
inserted or deleted above them: `shiftMarks` adds `count('\n', ins) - count('\n', del)` to every mark below the
edit's last old line; marks inside a deleted range are dropped; a mark on an edited line stays until the next
compile replaces it. `setDiagnostics` still replaces everything.

**E2.** Gutter dots get `title` and `aria-label` (set as properties) with the message and `pointer-events: auto`;
a click selects that error in the bubble and calls `jumpTo`.

**E3.** Alt+Up/Down moves the selected lines and Shift+Alt+Up/Down duplicates them, each one `apply()` step with
the selection kept. Not offered on phones.

#### 4.E.8 F6: bracket matching and auto-closing pairs

- Matching: with the caret next to a bracket in code, it and its partner get a 1 px outline box (`.ed-br` in the
  marks layer); Ctrl/Cmd+Shift+\ jumps to the partner. The scan uses the per-line `br` lists with a depth stack,
  capped at 20,000 brackets.
- Auto-close on `(pointer: fine)` only, decided by the pure `EP.Nav.autoClose()` from a single-character
  cancelable `beforeinput`, then `preventDefault()` and one `apply()`: `(`, `[` or `{` insert the pair when the
  next character is end of line, whitespace or one of `)]};,`; `"` pairs unless the previous character is a word
  character or `"`, or the caret is in a string; typing a closer over an auto-inserted closer steps over it;
  Backspace inside an empty auto-inserted pair deletes both; Enter between `{}` opens an indented block; `(`,
  `[` or `"` with a selection wraps it. Never: the `'` pair, inside comments or strings, multi-character inserts
  (paste, IME, automation), coarse pointers. Auto-inserted closer offsets shift with `edit` events and are
  forgotten when the caret leaves the line. The overtype rule runs before the RC `}` dedent rule.

#### 4.E.9 F7: find and replace (our own engine)

Ctrl/Cmd+F (only while focus is in the editor; elsewhere the browser's find stays) or the **Find** button opens a
bar at the top of the editor: the find input (seeded from a single-line selection), toggles for case, whole word
and regex (`aria-pressed`), a count `3 of 17` (`aria-live="polite"`), previous, next and close. Replace row:
Ctrl+H (Windows/Linux), Cmd+Alt+F (macOS) or the bar's toggle, with Replace and Replace all. Every match on the
visible lines gets a faint box; the current match a strong box and the textarea selection, revealed. An invalid
regex sets `aria-invalid` and shows `invalid pattern`. Esc in the bar closes it and focuses the textarea with the
current match selected. Phones: the bar wraps to two rows; targets 44 px; `role="search"`, labelled inputs.
Engine: `search(text, q, {cs, word, re})` returns at most 10,000 matches; literal search loops on `indexOf`
(lowercased copies when case-insensitive); whole word = `[A-Za-z0-9_]` boundaries; regex = `new RegExp(q, 'g' +
(cs ? '' : 'i'))` run **per line** (no multi-line matches; backtracking bounded to one line), a zero-length match
advances `lastIndex` by 1; `$1` groups in replacements through `String.replace` on the match. It re-runs on input
(once per frame) and on `ext.version` changes. Replace-all builds the new text in one pass and makes **one**
`apply()` call (one undo step, one compile).

**As built (regex).** Native `RegExp` runs a user pattern only in a Web Worker made from a Blob, with a 250 ms
deadline per job ("regex too slow: simplify it"). With no Worker (none, or a CSP or sandbox refuses it), the page
thread runs the pattern in a Pike VM in `ide_find.js`. It gives the same spans and groups as native per line
(differential tests), runs in slices that can stop between any two input positions, and caps a job at 5e7 steps,
with the same too-slow message. Patterns it does not model (lookaround, backreferences, odd escapes, very large
programs) are refused with a message that names a Web Worker. The old static guard is gone. Matches carry their
captures (VM groups, or the Worker's, capped at about 2 MB of clone work per search), so a replace never re-runs a
pattern on the page except for Worker matches past that cap.

#### 4.E.10 F8: docs viewer

The **Console API** panel becomes **Docs** (2.13.5). It keeps the generated reference and the static Keys section.
Its **Guide** section (`#docsGuide`) shows the whole ember language guide, one page at a time: every page of
`docs/guide`, 17 today. The format is the multi-page docs format the user asked to bring over from their earlier
editor (11.2 item 7): a Markdown doc set whose file tree is the nav. It is rebuilt from a description of its
behaviour (1.4). `EP.Md.viewer()` (2.13.2) builds it on first open from `EP.DOCS` (2.13.7); nothing is fetched.

**Nav.**
- The nav lists the pages in `EP.DOCS.pages` order (byte order of path). There is no manifest: the file tree is
  the nav, and labels and groups come from the paths (2.13.7), never from a page's H1.
- A dim uppercase group header comes before the first page of each run of pages that share a non-empty `group`.
  Root pages (`group` `''`) have no header. Today the nav is:
  - index, getting started;
  - LANGUAGE: types, declarations, statements, expressions operators, gotchas;
  - API: overview, io debug, assertions, strings, math vectors, arrays;
  - EXAMPLES: fibonacci, vector math, bubble sort;
  - CONSOLE: ember pocket.
- Each page is a `button` row. A page whose page notes include status `none` (2.13.8) shows the dim suffix
  `not in carts` after its label. The current page's row has `aria-current="page"`.
- Only the current page's row has a sub-nav under it: one indented, dim `button` per H2 of that page, in document
  order, labelled with the heading's plain text (`EP.Md.plainText`). H1 and H3 are never listed. The earlier
  editor keeps the list of every visited page open; the panel is too narrow for that here.
- The first open shows `EP.DOCS.home`, the console page, unless `openDocs` passed a topic as `opts.initial`
  (below); then the first page rendered is that topic's page. While the panel is closed and reopened the viewer
  keeps the current page; a reload starts at the home page again (2.13.6).

**Opening a page.** Every way in (a nav row, a sub-nav entry, the phone select, a page link, `openDocs`) calls the
viewer's `open(path, id)`, which:
1. parses the page on its first visit (the AST is kept for the session) and renders it into the content pane in
   place of the previous page, with `render(ast, document, opts.highlight, {baseLevel: 3, toc: false, page,
   paths, openPage: open, applies})`, where `opts.highlight` is the `highlight` given to `viewer()` (2.13.2);
2. scrolls the content pane to the top, so a page change never keeps the old scroll position;
3. if `id` names a heading on that page, scrolls that heading to the top of the content pane. Matching is by id,
   never by heading text. A missing id leaves the page at the top, and no target is kept for later;
4. updates the nav (the current row and its sub-nav) and the select, and sets the live region to
   `Showing <label>`;
5. moves focus. After a nav row, a sub-nav entry or a page link, focus goes to the target heading, or to the
   page's first heading when there is no target (headings have `tabindex=-1`). After a select change, focus stays
   on the select.

**Links.** Each link is classified at render time (4.E.11):
1. A same-page anchor (`safeHref` accepts it) becomes a `button` that scrolls to `doc-` + slug inside the content
   pane, as before.
2. A page link (`EP.Md.resolve()` returns `{path, id}`) becomes a `button` with class `doc-link` that calls
   `open(path, id)`. Today all 59 guide links are page links. Two carry a fragment (in `10-language/20-declarations.md`
   and `20-api/10-io-debug.md`); both target `10-language/10-types.md` at `#string-literals-and-the-string-handle`,
   which lands on `doc-string-literals-and-the-string-handle`.
3. Every other link is inert: a `span.doc-link-off` holding the link text, then a dim suffix span. The suffix is
   ` (external)` when the target starts with a scheme (`^[A-Za-z][A-Za-z0-9+.-]*:`) or with `//`, and
   ` (not in the guide)` otherwise. The raw target goes in `title`.

No element gets an `href`, and nothing in the viewer reads or writes `location`. A heading anchor such as `#js` in
the URL would switch the next reload to the fallback module (RC 4.B.1).

**Notes.** The page's `applies` (2.13.8) renders as notes. Page notes go right after the page's H1, or at the top
when it has none; each section note goes right after its heading. A note is a `p.doc-applies` with
`role="note"`, whose content is set through `textContent`:
- a bold lead from its status: `Not in carts:` for `none`, `In a cart:` for `some` and `swap`, `Out of date:` for
  `stale`;
- then a space and the note text.

A page with no rows, such as the console page, shows no note.

**Markdown.** The parser of the first 4.E.10 stays:
- h1-h4 and paragraphs;
- ul and ol, with indented continuation lines and nesting;
- fenced code;
- tables, with cells split outside backticks and inline-parsed;
- blockquote and hr;
- inline code, bold, italic and links, nested;
- raw HTML renders as text, and there are no images.

One change: the lines of a blockquote, with `>` and one optional space removed, are parsed as blocks. So a quote
can hold paragraphs, lists and code; the staleness notice at the top of `00-index.md` holds a 5-item list.
- Quotes nest at most 3 deep; a deeper `>` stays text.
- A quote whose first block starts with bold text beginning `WARNING` gets class `doc-q-warn`; every other quote
  gets `doc-q-note`.
- Heading ids are `doc-` plus a `[a-z0-9-]` slug, de-duplicated with `-2`, `-3` within the page, quotes
  included.
- Only one page is in the DOM at a time, so ids that repeat across pages (`doc-structs`, `doc-indexing`,
  `doc-see-also`, `doc-full-source`) never collide. No id can collide with the reference's `nat-` ids or the
  static section ids.

**Code blocks.** As before:
- `pre tabindex=0` with `aria-label="Code example <n>"`, where n counts the page's blocks.
- When the info string is empty or `ember`, the block is coloured by the viewer's `opts.highlight` through the
  one marked sink. app.js passes a function that runs `EP.Lex.lexLine` over the block's lines from state 0 without
  `look` (2.13.2) and joins the html. Any other info string (such as `text`) is plain `textContent`.
- A **Copy** button per block (`navigator.clipboard` in the click handler, select-all fallback, RC 4.B.1).
- No "open in editor" (4.E.1, rejected).

**Layout.** `#docsGuide` is a size container (`container-type: inline-size`).
- **Narrow** is the default, and the layout at every width in a browser without container queries. It shows:
  - a labelled `select` (`Guide page`), with one `optgroup` per group and the root pages first, outside any group;
    each option's text is the page label, plus ` - not in carts` for those pages;
  - then `details.doc-onpage` (summary `On this page`) with the current page's H2 buttons;
  - then the page.

  There are no inner scroll areas: the page scrolls.
- **Wide**, from 600 px of container width: two columns. The nav (200 px) is on the left and the page on the
  right, each its own scroll area at most 70vh tall. The select and `On this page` are hidden (`display: none`).
- Nothing widens a 375 px page. Tables stay in `.doc-tablewrap` (horizontal scroll), `pre` scrolls horizontally,
  and inline code may break anywhere (`overflow-wrap: anywhere`).
- Colours come from the existing tokens only (4.E.13). Classes are `doc-*`.

**Screen readers and keys.**
- The nav is `nav[aria-label="Guide pages"]` holding a list. Each group is an `li` with its header and a nested
  `ul` labelled with the group name.
- Page and sub-nav entries are `button type="button"` in document order, so Tab reaches the nav first, then the
  page.
- The content pane is a `section` with `aria-label="Guide page"`. Headings are real headings at panel-relative
  levels (a page's h1 is an h3).
- The live region is `p.sr[aria-live=polite]`.
- There are no new keys (2.13.4 is unchanged).

**Version stamp, footer and errors.**
- At first open, after both lazy files have loaded (never at load time), the viewer computes
  `EP.Md.stamp(EP.DOCS.pages)`. If that differs from `EP.DOCS.version`, one line shows above the guide:
  `This copy of the guide does not match its version stamp (stale or partial copy). Regenerate it with node
  tools/embed_console_docs.cjs.` The guide still renders.
- The guide ends with a dim line: `Language guide: <n> pages, version <version>`.
- If `ide_md.js` or `ide_docs_data.js` fails to load, `#docsGuide` shows `Guide not available: <file> did not
  load.`, and the next open of the panel tries again.
- If there are no pages, it shows `The guide has no pages.`
- If rendering a page throws, the content pane shows `This page could not be shown.`, the viewer calls
  `opts.log('docs: <path>: <message>')`, and the nav keeps working.

**`openDocs(name)`** (app.js; F5 calls it, 4.E.7), in this order:
1. A native (`EP.Editor.NATIVES` or `MATH`) opens the panel and scrolls to `#nat-<name>` in the reference, as
   before. It does not wait for the lazy files: the reference does not need them (2.13.5 keeps it in `#apiPanel`,
   outside `#docsGuide`).
2. Any other name opens the panel, which starts the lazy load if it has not run (2.13.1), and waits until both
   lazy files have loaded. Only then is the name looked up, with
   `Object.prototype.hasOwnProperty.call(EP.DOCS.topics, name)`, so `constructor` or `toString` never match.
3. On a hit, if the viewer has not been built yet (a first open, or a later open after a failed lazy load), the
   topic's `{path, id}` is passed to `viewer()` as `opts.initial`, so the first page rendered is the topic's page
   and the home page is never rendered. Otherwise it calls `open(path, id)`.
4. On a miss the panel stays as it is (the home page if the viewer was just built). If a lazy file fails to load, the panel
   shows its load error (Version stamp, footer and errors, above) and nothing else happens.

`ide_md.js` and `ide_docs_data.js` still load lazily (2.13.1). Budgets are in 2.14.

#### 4.E.11 XSS rules (binding)

- The one `innerHTML` sink is lexer output (the editor's `.ln` spans and doc code blocks). All source text passes
  through `esc()` (`& < >`); the output is element content only, never an attribute; class names come from the
  fixed list `kw decl type str num com nat ann const def err sw sw-dot sw-0 .. sw-15`. A class attribute holds
  one name from the list, or two separated by one space (the swatch spans are `sw sw-dot` and `sw sw-N`, as
  today's highlighter emits them); `N` comes from parsing one hex digit.
- Everything cart-derived (suggestion labels and details, hover and signature cards, doc comments, outline names,
  initializer previews, find counts, gutter titles) is set with `textContent`, `title` or `aria-*` properties.
- Markdown: raw HTML renders as text; no images; `safeHref` accepts only `^#[A-Za-z0-9_-]{1,64}$` and even those
  become buttons. Rejected-link test table: `javascript:`, `JaVaScRiPt:`, `data:`, `//evil`, `#` + 65 chars,
  `#a b`, `#"><x`.
- Page links (11.2 item 7): `EP.Md.resolve(href, fromPath, paths)`.
  - It accepts only a relative path that matches `^[A-Za-z0-9_./-]+\.md$` and does not start with `/`,
    optionally followed by `#` and a fragment matching `^[A-Za-z0-9_-]{1,64}$`.
  - The path is joined to the folder of `fromPath`. Empty and `.` segments are dropped, and `..` removes one
    folder; a `..` at the root rejects the link. The result must equal one of `paths` exactly (case-sensitive).
  - It returns `{path, id}`, where `id` is `'doc-' + slug(fragment)` or `null`.
  - The renderer turns the result into a `button` that calls `openPage`. Nothing builds a URL, sets `href` or
    touches `location`.

  Test table, resolving from `10-language/20-declarations.md` over the guide's paths:
  - Accepted:
    - `10-types.md` -> `{10-language/10-types.md, null}`;
    - `./10-types.md#string-literals-and-the-string-handle` -> id `doc-string-literals-and-the-string-handle`;
    - `../20-api/00-overview.md`;
    - `../00-index.md`.
  - Rejected (`null`, rendered inert):
    - schemes and absolute targets: `javascript:a.md`, `JaVaScRiPt:alert(1)`, `data:text/html,a.md`,
      `//evil/a.md`, `http://example.com/a.md`, `https://example.com/a.md`, `mailto:a@b.md`,
      `/10-language/10-types.md`;
    - paths that leave or miss the set: `../../00-index.md` (above the root), `nope.md`, `10-Types.md` (case),
      `10-types`, `10-types.md?x=1`, `10-types.md%23x`, `..\00-index.md`;
    - bad fragments: `10-types.md#a b`, `10-types.md#` + 65 chars, `10-types.md#"><x`, `10-types.md#`.
- Inert links keep their text (through `textContent`) and get the raw target as the `title` property. Nav labels,
  group headers, notes, the version line and the error lines come from `EP.DOCS` or fixed strings. They are set
  with `textContent`, the `label` property (the narrow layout's `optgroup`) or `setAttribute('aria-label', ...)`
  (a nested group `ul`), never as HTML. The one `innerHTML` sink does not change.
- A user regex is built with `new RegExp`, never evaluated as code.
- Lexer fuzz: lines containing `<script>`, `</span>`, `&lt;`, `"><img onerror=x>` in code, strings, comments, raw
  strings and sprite bodies: every `<` in the output begins a `<span class="...">` whose class attribute is one or
  two names from the fixed list, or a `</span>`, and stripping the tags and unescaping gives back the source line
  exactly.

#### 4.E.12 Tools

`tools/embed_console_docs.cjs` (2.13.7; node only, no dependencies).

`tools/check_console_web.sh` keeps everything it does today (the ABI test on both committed modules, the
`stale embed` check) and adds, before the module checks, with `::error::` lines and a non-zero exit on failure:

1. `node --check` on every `web/console/*.js` and `web/console/dev/*.js` except `ember_console.js` and
   `ember_console_js.js`.
2. The RC 4.B.13 ASCII `tr` loop on the same files plus `web/console/index.html`, `web/console/console.css` and
   `web/console/dev/ide_bench.html`.
3. `grep -nE 'alert\(|confirm\(|prompt\(|window\.open\(|insertAdjacentHTML|outerHTML *=|document\.write|eval\(|new Function'`
   on the same JS files prints nothing; every line containing `innerHTML` contains
   `// innerHTML: escaped lexer output`.
4. Every `loadScript('<file>')` string literal in `app.js` names a file that exists under `web/console/` (the
   lazy files are not covered by `pages.yml`'s `index.html` check).
5. `node tools/embed_console_docs.cjs --check "$ROOT"`.
6. `node console/tests/ide_logic_test.cjs "$ROOT" "$ROOT/web/console/ember_console.js" "$ROOT/web/console/ember_console_js.js"`
   prints `ide_logic_test: PASS`.
7. `node console/tests/saves_logic_test.cjs "$ROOT"` prints `saves_logic_test: PASS` (RC 4.B.14).

Music gates (plan_MUSIC_KIT): the script also runs `music_kit_test.cjs` (M2), `audio_test.cjs` (M3) and `music_ui_test.cjs` (M4),
in that order after the earlier gates, each printing its elapsed seconds and none failing on time. The page gate Pm,
`tools/page_check/music_check.mjs` (not part of this script; HTTP 9561, CDP 9563), runs every check of the real page on
both modules: plain, then with `?even=1`, `?mfirst=1` and both (816 checks at M7).

No private-name gate in this script (1.4). README: the scripts list becomes `render.js`, `audio.js`,
`ide_lex.js`, `ide_history.js`, `editor.js`, `ide_sym.js`, `ide_assist.js`, `ide_nav.js`, `ide_find.js`, `saves.js` (before `app.js`), `app.js`,
plus the lazy `ide_md.js` and `ide_docs_data.js`, in both places it lists them, and this paragraph (exact text):
"**Docs panel guide.** `ide_docs_data.js` is generated from every page under `docs/guide/` by
`node tools/embed_console_docs.cjs` (run it from the repo root). Run it again after editing any guide page and
include the regenerated file in the same change: `tools/check_console_web.sh` runs
`node tools/embed_console_docs.cjs --check`, which fails with
`ide_docs_data.js is stale: run node tools/embed_console_docs.cjs` until you do. If the tool stops with exit code
2, it names the page or the limit. Either a page or heading that one of its tables names has changed or gone
(re-read that page and update the table at the top of `tools/embed_console_docs.cjs`), or a guide line would fail
a static gate of `tools/check_console_web.sh` (reword that line), or the output is over its size budget."

#### 4.E.13 Constraints

RC 4.B.1 rules stay binding: classic scripts, ASCII, theme tokens in four complete blocks (now ten `--hl-*`
tokens), no `alert`/`confirm`/`prompt`/`window.open` (the one download is the RC 4.B.14 save-file export), storage only through `store`, nothing widens a
360 px viewport, the clipboard only in click handlers, the hash switches read once at boot and never changed by
the page. Keep the RC 4.B.9 behaviours: the 450 ms compile debounce, Ctrl/Cmd+S, the status chip and lines, the
trap overlay, the hung-compile guard, the keymap button (its card follows 2.13.5: the game keys, Undo/Redo,
Find, Go to and the `More keys: Docs > Keys` line, touch controls on coarse pointers; it scrolls inside the
shell on phones; no horizontal scroll at 375 px; never covers the editor), abort recovery, per-cart drafts.

#### 4.E.14 Done when (E)

- [ ] `bash tools/check_console_web.sh .` exits 0 (all 4.E.12 gates, `ide_logic_test: PASS`, both module checks;
      with H's modules, or with today's modules if H has not rebuilt yet). Seam failures caused by another group's
      later publish are reported, not fixed: a `stale embed` failure naming `homefire` (G published after H's last
      module rebuild; E never rebuilds modules) is reported as **deferred to integration**; an
      `ide_docs_data.js is stale` failure caused only by later guide edits (G's page or any other `docs/guide`
      page) is fixed by re-running `node tools/embed_console_docs.cjs` (E owns that file) and noted in the report.
      A table error from the tool (exit 2, 2.13.7) is fixed in `APPLIES` or `TOPICS` after re-reading the changed
      page, and both 1.4 commands are run again. Both are one seam with one failure: `ide_logic_test` never fails
      for either. It checks the tool's fresh output and prints only
      `ide_logic_test: whole-guide data is stale (gate 5 reports it); checking the tool output instead`, or skips
      its whole-guide checks with `ide_logic_test: whole-guide checks skipped (gate 5 reports it): <message>`
      (5.4), so gate 5 is the only failing gate.
- [ ] `node console/tests/ide_logic_test.cjs "$PWD"` (pure tests only) passes and prints the timing lines.
- [ ] Both private-name commands of 1.4 print nothing (run by hand with the name from the task prompt; the older
      out-of-scope `docs/` mentions are not E's to touch). Run them after the last
      `node tools/embed_console_docs.cjs`: `ide_docs_data.js` carries the whole guide, copied unchanged.
- [ ] `node tools/embed_console_docs.cjs --check` prints `ide_docs_data.js is current (17 pages, version <v>)`, and
      `ide_logic_test` prints neither `whole-guide data is stale` nor `whole-guide checks skipped` (5.4).
- [ ] Each of the four colour blocks defines every RC 4.B.4 token and all ten `--hl-*` tokens (list the `--`
      names per block).
- [ ] **Browser checks** (Browser pane on `python3 -m http.server 8765 -d web/console`, run in the background from
      `REPO/`; if no browser tool is available, report each as **deferred to integration**):
  - [ ] `#mock` and the real module: every 2.13.4 key; each programmatic edit is one Ctrl+Z; holding Enter on the
        bottom visible line and undoing an off-screen edit both reveal the caret; Edit-menu and context-menu undo
        go through our stack or are recorded; switching carts and back keeps undo; Revert and the stuck-draft
        restore are undoable; the hung-compile guard still works (set the marker by hand, reload).
  - [ ] Suggestions after a tab character and after horizontal scroll are placed at the caret; the Tab/Enter
        rules; the ARIA attributes; signature help in nested calls; hover; the picker with `:line`; F12 on a fn,
        a global, a local and a native; the Back link; bracket boxes ignore strings and comments; auto-close on a
        fine pointer only; find counts, an invalid regex, replace-all as one undo step, Esc focus return; marks
        follow edits during the 450 ms window; gutter dot click.
  - [ ] **Docs (4.E.10):**
    - The panel loads lazily and opens at the console page with the 4.E.10 nav (17 pages; LANGUAGE, API,
      EXAMPLES and CONSOLE).
    - A nav row, a sub-nav entry, a page link and the fragment link in `10-language/20-declarations.md` each land
      on the right heading, with the content scrolled to it. `location.hash` is unchanged after all of them.
    - io debug shows its `Not in carts:` note, and statements shows its `Out of date:` note under the fallthrough
      heading.
    - F12 on a native still lands on `#nat-<name>`. If the topics were built, F12 on `switch` opens statements at
      switch, both when the panel is already open and as its first open after a reload (statements is the first
      page rendered).
    - At 375 px the select and `On this page` replace the nav, and
      `document.documentElement.scrollWidth <= innerWidth` on types, math vectors and ember pocket.
    - Copy works.
  - [ ] Bench S1-S5 within 2.14 at desktop width, and S1 at 375 px (plus the `Docs first open` and
        `Docs page switch` rows of 2.14), timed through `ext.flush()`, with the
        HOMEFIRE stand-in (`?big=1`, 2.14) for every "on HOMEFIRE" row; pre height = lines x line-height + 16 at
        desktop and at 375 px after a mid-file jump.
  - [ ] A snippet with tab stops does not compile until snippet mode ends (the status chip stays idle while
        filling stops); a signature card and an error bubble on the caret line never overlap.
  - [ ] Dark, light and both `data-theme` overrides: popups, cards, the strip and `--hl-def` use the right
        tokens; no console errors.
  - [ ] 375 px: the strip is one 44 px row (chips or keys scroll horizontally, Undo/Redo pinned at the right),
        Undo keeps the keyboard up, typing on the last visible line keeps the caret above the strip, no
        auto-close, `document.documentElement.scrollWidth <= innerWidth`.
  - [ ] RC 5.5 items 1, 3, 4 and 7 still pass on LAST EMBER (inline errors, hot swap, keymap, trap overlay,
        drafts, Revert).
- [ ] `git status` shows only 3.E files changed by E.

### 4.H Group H: host

`H = $SCRATCH/cart2/h_work` below.

#### 4.H.1 Work order

**H1 (wave 1, first; short; unblocks G's save work):**

1. Record baselines: `(cd build && ctest -R console --output-on-failure)` and the full native ctest failure list
   (`cmake --build build && (cd build && ctest -j8 2>&1 | tail -30)`).
2. `kSaveSlots = 64`; `ec_save_count()` (declaration, definition, `EC_EXPORTS`); grep `console/core/` for any
   other hard-coded 8 tied to saves (`grep -n '\b8\b' console/core/*.cpp console/core/*.hpp`) and fix it.
3. `console/tests/fixtures/device_probe.ember`: replace `save(8, 1)` with `save(64, 1)` and `save(-1, 1)` (both
   ignored), and add `save(63, load(64) + 7)` (proves slot 63 is writable and `load(64) == 0`).
   `sec_device`: slots 8..62 read 0 except those the probe writes, slot 63 == 7. Update its header comment.
4. `clear_saves()` in the headless test and `clearSaves()` in the ABI test clear `ec_save_count()` slots (the
   headless test uses `kSaveSlots`). The ABI test checks `ec_save_count() === 64`.
5. `console_run`: 2.5 (`home` from a `home_input()` beside `std_input()`, `--watch`, `--watch-every`,
   `--saves-in`, `--saves-out`, the usage strings at both places).
6. Build and test: `cmake --build build --target console_run console_headless_test && (cd build && ctest -R console --output-on-failure)`.
   LAST EMBER and HELLO keep their golden FNVs (the slot count does not touch the framebuffer).
7. Publish the CLI for G: `mkdir -p W/tools && cp build/console_run W/tools/.console_run.tmp && mv W/tools/.console_run.tmp W/tools/console_run`.
8. Rebuild both modules: `tools/build_console_web.sh` and `tools/build_console_web.sh --fallback` (each runs the
   console tests under node).

**H2 (after `console/carts/homefire.ember` exists, i.e. after G's first wave-1 action):**

1. Append `${CMAKE_CURRENT_SOURCE_DIR}/console/carts/homefire.ember` to `EMBER_CONSOLE_CARTS` (2.4).
2. Headless test: three names (`last_ember`, `hello`, `homefire`); `ec_cart_count() == 3` and the `i < 3` loop;
   live sources by index including `ec_cart_src_ptr(2)`; the per-cart gating of 2.7 (a `homefire_gates` flag set
   when the golden has a `homefire` line or `--write-golden` is given; HOMEFIRE checks go through an info-aware
   `check`); the golden writer and comparer handle 7 lines; the report prints HOMEFIRE's figures; the 5.1
   sections 18-25 (17 is already "ABI bounds" and 16 "report").
3. ABI test: count 3 and names, `cartName(3) === ''`; the stale-embed loop lists all three ids; the 5.3
   HOMEFIRE checks with the same gating; `home` script beside `stdScript()`/`helloScript()`.
4. Shared helpers in both tests (written once per language, identical behaviour): `home_script()`,
   `decode_save(words)` per 2.9, `checksum(words)`, `patch_pinned(src, from_line, to_line)` (fails with
   `homefire: pinned line not found: <line>` unless `from_line` occurs exactly once at a line start).
5. Rebuild with `cmake --build build`, run `(cd build && ctest -R console --output-on-failure)`; then
   `tools/build_console_web.sh --no-test` and `--fallback --no-test`, then both again with tests.
6. Exercise the writer outside the repo:
   `GG=$(mktemp -d)/golden.txt && build/console_headless_test --repo "$PWD" --golden "$GG" --write-golden && build/console_headless_test --repo "$PWD" --golden "$GG"`.
   This gates HOMEFIRE strictly. If it fails only in HOMEFIRE sections and the same failure reproduces with
   `W/tools/console_run` on the published cart, report it as **deferred to integration (G issue)** and do not
   change host code for it.

Triage (RC 4.A.5): if "embedded == on-disk" fails, G probably published between the build and the test; rebuild
and re-run once before investigating. `LIVE (info)` lines never fail H's tests; copy them into H's report.

#### 4.H.2 Done when (H)

- [ ] `grep -n 'kSaveSlots = 64' console/core/ember_console.hpp` matches; `_ec_save_count` is in `EC_EXPORTS`.
- [ ] `cmake --build build && (cd build && ctest -R 'console|thin_interp' --output-on-failure)` passes; the output
      shows `carts: live (homefire: info until golden)`.
- [ ] `W/tools/console_run --help` (or a bad flag) lists `home`, `--watch`, `--watch-every`, `--saves-in`,
      `--saves-out`; `W/tools/console_run console/carts/last_ember.ember --input std --quiet --saves-out H/s.txt`
      writes 64 integers and its `fnv=` equals the golden's tick-3600 value (`02ffd5dc` today).
- [ ] The writer exercise of H2 step 6 passes, or is reported as deferred (G issue).
- [ ] `tools/build_console_web.sh` and `tools/build_console_web.sh --fallback` succeed; both modules are ASCII,
      `ember_console.js` is under 2 MB (the wasm2js fallback is about 2.55 MB, as RC risk 14 allows); `bash tools/check_console_web.sh .` passes (E's gates included if E has landed them). A
      `stale embed` failure naming `homefire` means G published after the rebuild: rebuild both modules and re-run
      once. An `ide_docs_data.js is stale` failure is E's and integration's (6 step 2): report it, do not touch
      `tools/` or `web/console/` page files.
      The same holds for an exit-2 `embed_console_docs:` message (11.2 item 7): it is E's, and H reports it.
      `ide_logic_test` never fails for either; it prints a `gate 5 reports it` line instead (5.4), so gate 5 is
      the only failure to report.
- [ ] Full native ctest: the same failure list as the baseline.
- [ ] `test "$(cat console/tests/golden.txt | grep -c homefire)" -eq 0` (H never writes the repo golden).
- [ ] `git status` shows only 3.H files changed by H.

---

## 5. Test plan

### 5.1 Native headless test additions (`console/tests/console_headless_test.cpp`, ctest `console_headless`)

RC 5.1 stays, with these changes: section 2 checks 3 carts (`last_ember`, `hello`, `homefire`; always gating);
section 3 also loads HOMEFIRE (rc 0 and zero records of any kind, under the 2.7 gating); section 12 (device probe)
checks the 64-slot results of 4.H.1 step 3; every section clears `ec_save_count()` slots. New sections, all under
the 2.7 per-cart gating (information only until the golden has `homefire` lines), each starting from cleared slots
and seed 0xC0FFEE unless stated. They are numbered 18-25 because the test already has section 16 "report" and
section 17 "ABI bounds". Every run loop drains `ec_saves_dirty()` after each tick, as the page does, and every
`ec_reset()` below is preceded by one `ec_saves_dirty()` call that drains the flag (`ec_reset` does not clear
it; only reading it does):

18. **`home` run** (2.6): every 2.6 check at its tick, including the full new-game state and the 64 new-game
    words at tick 31; the end-of-run checks; FNV at 600, 1800 and 3600 recorded.
19. **Determinism:** a second identical run gives the same three FNVs; with `homefire` lines in the golden they
    must match.
20. **Hot swap keeps the house:** run `home` to tick 2000, `ec_load` the identical source: rc 1,
    `ec_stat(7) == debug::mutable_global_count()`, `ec_stat(8) == 0`, `ec_stat(9) == 0`; `ob_n`, `ob_k[0..ob_n)`,
    `g_beads` and `need[0..5)` unchanged by the swap; continue to 3600: the FNV equals section 18's tick-3600 FNV.
21. **Restore:** run `home` to tick 3600 as in section 18, snapshot the 64 words, drain `ec_saves_dirty()`, then
    `ec_reset()`: rc 0; the 64 words are unchanged and `ec_saves_dirty() == 0` after `@entry`; `g_mode == 0`,
    `g_has_save == 1`; `g_beads`, `g_xp`, `g_day`, `g_house`, the needs (x10), `ob_n`, every
    `ob_k/ob_x/ob_y/ob_r` and `wall_*` entry equal `decode_save(words)`. Then 30 ticks with A tapped at tick 10:
    `g_mode == 1` and `ob_n` unchanged. Then B-confirm START OVER on a fresh `ec_reset()` (B at tick 10, UP at 30,
    A at 50): after tick 50 the new-game state holds and the 64 words equal the 2.9 new-game words.
22. **`survive`:** the source patched with `patch_pinned` (`MIN_TICKS = 2`), loaded through `ec_src_buffer` /
    `ec_load` (FORCE_COLD), input `30:64, 31:0`, 10,000 ticks: every tick returns 0; at every tick after 31,
    `g_coal == 0`, `need[0] > 0`, `g_beads >= 0`; for every t >= 1231, `g_auto(t) > g_auto(t - 1200)`;
    `g_day >= 4` at the end.
23. **`starve`:** the source patched (`DECAY` FUEL 60,000); START at 30; tick to 1,800: whenever `g_coal == 1` is
    first seen at tick t (after a relight or at the start), tap A at t + 10 for one tick; after that tick
    returns, `g_coal == 0` and `need[0] > 0`. Required: the first coal within 600 ticks of START, at least 2
    relights in total, every tick returns 0.
24. **Save integrity:** each case starts from the words section 21 snapshotted, writes them, then `ec_reset()`:
    - (a) slot 63 + 1: `g_has_save == 0`, `g_mode == 0`, and START gives the new-game state;
    - (b) slots 8..63 zeroed (an 8-slot module's view): `g_has_save == 0`;
    - (c) slot 0 = `HF_MAGIC + 2` with a correct checksum: `g_has_save == 0`;
    - (d) floor item 0 (the 1x1 CRATE) moved onto the saved house's entry tile `(N - 2, 0)`, checksum
      recomputed: `g_has_save == 1` and that item is dropped (`ob_n` one less than in the save).
25. **Report** (information): HOMEFIRE `@entry` units, average and peak units and us per tick under `home`.

Wave 3 adds sections 26-31 and the furniture section 32 (fixtures `console/tests/fixtures/homefire_*.txt`, one
line of 64 words each; `homefire_wave2.ember` is the cart before wave 3, for the swap check). Each starts from
cleared slots and seed 0xC0FFEE:

26. **Version 1 saves load unchanged:** `v1_day4`, `v1_day2_localhost` and `v1_day6` load (`g_has_save`, day, XP
    and `ob_n` equal the core; rank, merit, dream best and last are 0; `g_ev` is 8, 0, 0), then START at 30 and
    2,000 ticks with an autosave: slots 38..47 stay 0, slots 48..62 are unchanged and slot 63 verifies.
27. **Extension block:** `ext_day4` gives rank 2, merit 3, best 40, last 3; `v1_day4_badext`, `ext_day4_otherhome`
    and `ext_day4_morexp` load the core with the defaults; `ext_day4_clamp` gives rank 4, merit 9. On
    `ext_day4` the 19:00 autosave keeps slots 38..41 and slot 47.
28. **SAVE NOW:** the pause menu (START) has six rows; A on row 4 shows toast 49, sets the saves flag and writes
    only slots 5, 6 and 63; a second press with nothing changed still sets the flag and writes the same 64 words
    and queues no second toast. DOWN then A opens the LETTER; UP from RESUME wraps to row 5.
29. **Dream timeout and the absent player:** on `v1_day7_h22` (STARFALL) the dream opens at t213, waits for A
    until t837, closes at t885 without setting `dr_last`, and the clock does not move meanwhile. On
    `v1_day2_localhost` it never opens in 15,000 ticks and the day 3 firefly leaves 184 beads.
30. **Dream play:** the scripted round (A at 268, hops every 45 ticks) gives 20 points, 2 sheep, 20 beads and
    13 XP, saved in slots 38..41 and 47; the used night does not offer the dream again, from the saved words at
    t2700 or at t2171. The decline (B at 240) sets `dr_last` and changes no beads or XP.
31. **Promotion, events, swap:** a BRIGHT shift on `ext_day6_h8` gives rank 1, merit 1, +125 beads, +45 XP and
    toasts 17, 56; the firefly (toast 53 at 18:00, +15 beads and toasts 54, 17 at 20:00); MARKET DAY (STOOL
    costs 12, not 15); RAIN on day 4; and the hot swap of the wave 3 cart over the wave 2 cart at t100 on
    `ext_day4` (rc 1, kept 192, added 34) keeping the block through the 19:00 autosave.
32. **Furniture fixes** (wave 3, Part 1): the 14 fixtures load, the F1-F4 repros (F4: the x-ray shape does not flicker
    behind a tall item), the straw pile frame, and the hearth placement rule.
38. **Wave 4 furniture and saves in both directions** (`plan_HOMEFIRE_WAVE4.md` 7.2): the 14 older fixtures load the
    same house, beads, XP, rank, merit, best and last as the wave 3 cart (`homefire_wave3.ember`) and a DESIGN round trip
    writes slots 0..47 alike; `homefire_w4_full.txt` (24 floor items, 9 walls) keeps slots 8..47 through the round trip
    and loads in the wave 3 and wave 2 carts as 20 and 6 (their next save writes slots 8..10 = 17, 66, 99 and 34..37 = 0);
    four STOOLs and three wall items are placed past the old caps and a 25th floor item and a 10th wall item are refused
    (toasts 28, 29), also in the 5x5 room (10 and 3); a patched cap line past the array sizes still refuses at 24 and 12.
    (c2) `homefire_w4_7x7_block.txt` (a 7x7 room with 20 floor items, 7 walls and an extension block that uses `dr_lg` and
    slot 42) loads with `ob_n` 20, `wall_n` 7 and `dr_lg` 3 and keeps slots 8..62 through a DESIGN round trip. The wave 3
    cart loads it as 16 items and 4 walls, writes slots 8..13 = 1, 34, 67, 97, 0, 0, rewrites slot 40 (67043342) and
    zeroes slot 42 with a valid slot 47, and keeps slots 38, 39, 41 and 48..62. The wave 2 cart writes the same house
    words and leaves slots 38..47 untouched.
39. **Dream rotation** (`plan_HOMEFIRE_WAVE4.md` 7.2; reads `DR_ORDER` from the cart): night n opens game `DR_ORDER[n % length]` (nights
    1..12); a game played last night is replaced by the next entry (nights 2..13); after a slip (B in the first second) the
    same game returns when A on Wick reopens the dream; each other game's scripted round (A at 268, a round of 1,200 ticks)
    pays what `dream_end` says and saves `dr_last`, the game in slot 40 bits 26-27 and its best in slot 42; the saved words
    load in the wave 3 cart, whose next save clears only those fields; `DREAM_ON` 0 opens nothing; an older block reads as
    `dr_lg` 0 with no other bests. Sections 29 and 30 (the stars round, byte for byte) are unchanged.
40. **Wave 4 life run** (`plan_HOMEFIRE_WAVE4.md` 7.2; native only): from `homefire_w4_full.txt` at 15:00 on day 1, four
    game days with a DESIGN edit each day (sell and re-buy a floor item, move a wall item); every tick returns 0, the
    floor stays at 24 items and 9 walls, every night's dream follows `DR_ORDER`, all four games come up, and the peak
    units stay within 400,000.

Patched sources (22, 23) and the cart's own runs never touch the golden.

### 5.2 Same test under node

`tools/build_console_web.sh` and `--fallback` run the same source in `build_wasm_console` (wasm EH) and
`build_wasm_console_js` (wasm2js) under node, against the same golden, which proves native == WASM for HOMEFIRE.
Time budget per tree: under 240 s for the whole test (the ctest TIMEOUT is 600 s since the music core, M1; it was 300 s); see contingency 8.H.1.

### 5.3 Node ABI test additions (`console/tests/console_abi_test.cjs`)

It reads no globals (the ABI has no reader), so its HOMEFIRE checks use save words, FNV, `ec_stat` and audio
only, with the 2.7 gating. Its save decoder reads 12 wall items (two 9-bit halves of slots 8..13, wave 4):

- `ec_save_count() === 64`; cart count 3, names in order, `cartName(3) === ''`; the stale-embed loop covers all
  three ids (keep the exact phrase `stale embed`; `tools/check_console_web.sh` greps it).
- A 64-slot round trip: write slot 63 = 41 and slot 61 = 9 through `HEAP32` at `ec_saves()`, then load with
  FORCE_COLD:
  ```ember
  @entry
  fn e() -> i64 { save(62, load(63) + 1); save(61, load(64)); return 1; }
  @on_tick
  fn t() { }
  ```
  rc 0; slot 62 == 42 and slot 61 == 0 (`load(64)` reads 0).
- HOMEFIRE `home` on the embedded source (`cartSource(2)`), slots cleared: every tick returns 0; the 64 words
  after tick 31 equal the 2.9 new-game words; slot 17 == 2116 and slot 63 == the JS checksum of slots 0..37 after
  tick 850; at least one audio record in tick 760; JS FNV at 600/1800/3600 equals `ec_stat(3)` (masked) and the
  golden when present; `ec_stat(2) <= 500000`; every audio field in the RC 2.8 ranges.
- Determinism (a second run, same FNVs); restore (drain `ec_saves_dirty()` once, then `ec_reset()` with the
  slots intact: rc 0, words unchanged, `ec_saves_dirty() === 0` after `@entry`). The run loop drains the flag
  after every tick, as the page does.
- Prints HOMEFIRE ms per tick (information; a warning above 4 ms on wasm2js or 1 ms on wasm EH).
- Time budget: under 120 s per module on wasm2js.

### 5.4 Editor logic test (`console/tests/ide_logic_test.cjs <REPO> [module.js ...]`, E)

Run by `tools/check_console_web.sh` (4.E.12). It vm-loads, in page order, `ide_lex.js`, `ide_history.js`,
`editor.js` (it defines `EP.IDE`, `NATIVES` and `MATH`, which the parts and the module checks need), `ide_sym.js`,
`ide_assist.js`, `ide_nav.js`, `ide_find.js` and `ide_md.js` into one context with `{window: {}, performance,
console}`. This works because no file touches the DOM at load time (2.13.1); the test calls only the pure
functions, never `create()` or `attach()`. It prints `ide_logic_test: PASS` or exits 1. Cases:

- **Lexer:** incremental == full over 3,000 seeded random edits on LAST EMBER, HOMEFIRE (read from
  `console/carts/`) and the 2.14 HOMEFIRE stand-in, including `/*`, `*/`, `r"""` and `"""` edits, with and without
  an unterminated opener above the edits (the 4.E.5 closer rule); `lexLine` without `look` marks nothing `err`; a
  golden fixture covering every class (`err`, the widened keywords, `nat` only before `(`, `def`, a sprite body with
  internal spaces); the XSS fuzz (4.E.11).
- **History:** `diff(a, b, hint)` equals `diff(a, b)` over 2,000 random edits with right and wrong hints; 2,000
  random edits undone to the original and redone to the final text; typed, backspace and forward-delete runs; a 2 s
  pause and a newline split runs; 1,200 forced steps keep 1,000 and undo lands on edit 200; the char cap; redo
  cleared by a new edit; empty diffs ignored; selections restored; `setBuffer` reuse rules.
- **Symbols:** a golden index of LAST EMBER (counts by kind; `emit` with 6 parameters; the `Haz` members; a doc
  comment; the banner stop); `defAt` cases; `callAt` on nested calls, strings containing `,` and `(`, comments and
  method sugar; `parseGoto(':123')`.
- **Suggestions:** contexts (none in comments and strings, types after `:`), ranking order, member and enum
  resolution, snippet expansion (indentation and stop offsets).
- **Nav:** the `autoClose` decision table; bracket matching across lines ignoring strings and comments; line
  move and duplicate transforms; `shiftMarks`.
- **Find:** literal, case, whole word, regex, invalid regex (an error object, no throw), zero-length patterns (`^`,
  `\b`) terminate, `$1` replacement, the 10,000 cap, replace-all as one text.
- **Markdown:** parse counts of `console/tests/ide_md_fixture.md` (a fixed fixture, so guide edits never break
  the test); the `safeHref` table; a fake-DOM render with no `innerHTML` outside code blocks.

  Only two wave-0 assertions change:
  - the fixture's quote is now one `quote` block holding two `p` blocks (it was `paras.length === 2`);
  - the live-guide block becomes the whole-guide block below.

  The fixture counts, ids and TOC classes (`render` still defaults to a TOC), the sink count, "no href is ever
  set" and the inert-link `title` all stay.

  New cases:
  - **Parser:** `parse('> a\n> - x\n> - y\n>\n> b')` is one `quote` holding `p`, `ul` (2 items) and `p`. A quote
    4 deep keeps its 4th `>` as text.
  - **Links:** the `resolve` table of 4.E.11. A render with `page`, `paths` and `openPage` turns a page link into
    a `doc-link` button whose click calls `openPage(path, id)`. It turns an `https:` link into an inert span with
    the ` (external)` suffix and the target in `title`.
  - **Hash:** the four `fnv32` test vectors of 2.13.7, against the tool's `fnv32` (through `require`), and
    `EP.Md.stamp([{path: 'x.md', text: '# T\n'}]) === 'efdd425f'`.
  - **The whole guide.** These checks never fail because `ide_docs_data.js` is stale or because the tool stops on
    the live guide: both are gate 5's to report (4.E.12), so a guide edit gives one failure, not two. `require()`
    the tool and call `build(REPO)`.
    - If it throws (an exit-2 condition of 2.13.7), print
      `ide_logic_test: whole-guide checks skipped (gate 5 reports it): <message>` and skip items 1-11. Nothing is
      hidden: gate 5 fails in the same `check_console_web.sh` run, and 4.E.14 needs that run to exit 0 with
      neither of these two lines printed.
    - Otherwise evaluate its `out` (the exact text the tool would write) in the same context after `ide_md.js`, so
      `EP.DOCS` is the tool's fresh data and the serialisation and `\uXXXX` escaping are tested too. If the
      committed `web/console/ide_docs_data.js` is missing or differs from `out` byte for byte, print
      `ide_logic_test: whole-guide data is stale (gate 5 reports it); checking the tool output instead` and go on.

    Then:
    1. `EP.DOCS.pages` paths equal the test's own byte-sorted list of `docs/guide/**/*.md`, and `home` is the
       console page.
    2. Round trip: every page's `text` equals its file, with the BOM dropped and CR normalized, and nothing else
       differs.
    3. `EP.Md.stamp(EP.DOCS.pages) === EP.DOCS.version`.
    4. `labelOf` and `groupOf` give these results:

       | Path | Result |
       |---|---|
       | `40-expressions-operators.md` | label `expressions operators` |
       | `00-index.md` | label `index` |
       | `README.md` | label `README` |
       | `7.md` | label `7` |
       | a root page | group `''` |
       | `10-language/x.md` | group `LANGUAGE` |
       | `a/b/c-d.md` | group `B` |
       | `v1.0-notes/x.md` | group `V1.0 NOTES` |

       Every embedded `label` and `group` equals the rule applied to its path.
    5. Every page parses without throwing. Heading ids are unique within each page and match
       `^doc-[a-z0-9-]+$`.
    6. Every link in every page (paragraphs, headings, list items, quotes, table cells) is exactly one of: a
       same-page anchor, a page link, or inert. A page link's fragment id must exist on its target page, and a
       same-page anchor's id must exist on its page; a failure names the page and the target. The counts are
       printed for information and never asserted (today 59 page links, 2 with a fragment, 0 inert), so a new
       link on a guide page cannot fail the test.
    7. Applicability:
       - every `APPLIES` page and section id exists;
       - a fake-DOM render of `20-api/10-io-debug.md` has a `role=note` element right after the h1, whose text
         starts `Not in carts:`;
       - `10-language/30-statements.md` has one starting `Out of date:` right after the
         `doc-fallthrough-is-real-and-is-not-checked` heading;
       - the console page has none.
    8. Topics: every `TOPICS` target exists, and `switch` maps to `10-language/30-statements.md` and
       `doc-switch`.
    9. A fake-DOM render of every page sets no `href` and uses `innerHTML` only on `code` elements. Every
       `doc-link` click calls `openPage` with a path in the set.
    10. The viewer in the fake DOM, with a fake `window.location` that counts writes:
        - it opens on the home page;
        - the nav lists every page once, in order, with one header per run of a non-empty `groupOf` (today
          LANGUAGE, API, EXAMPLES and CONSOLE, derived from the paths, not a fixed list) and none for the root
          pages;
        - only the current row has `aria-current`, and only the current page's H2s are listed;
        - `open('10-language/10-types.md', 'doc-string-literals-and-the-string-handle')` renders that page and
          scrolls to that id;
        - a second viewer built with `opts.initial = {path: '10-language/30-statements.md', id: 'doc-switch'}`
          renders statements first and never renders the home page;
        - the content's `scrollTop` is 0 after each page change;
        - `location` is never written.
    11. Stale check. The repo is never written.
        - Copy `docs/guide/**` and `web/console/ide_md.js` into a new `fs.mkdtempSync` folder (the committed
          `ide_docs_data.js` is not copied, so a stale repo file cannot matter).
          `node tools/embed_console_docs.cjs <tmp>` exits 0 and writes the tmp copy's data file; then
          `node tools/embed_console_docs.cjs --check <tmp>` exits 0.
        - Append one line to the copied `01-getting-started.md`: the check exits 1 with exactly the stale
          message.
        - Then append the line `` `el.innerHTML = s` `` to the same copied page: the check exits 2 with the
          gate 3 message naming that page.
        - Then remove the folder.
  - **Timing lines** (information): the parse of all pages, `stamp`, and a fake-DOM render of the largest page.
- **Module checks** (for each module argument, using the RC 2.15 calling pattern): a generated cart that calls
  every `NATIVES` and `MATH` entry at its documented arity, and a cart with every snippet expanded with its
  defaults, each load with rc 0 and no error-kind records.
- **Timing lines** (information): full and incremental lex (S1 and S2) at 804 lines and on the 4,000-line stand-in
  (or the real HOMEFIRE once it has 3,000 lines or more), index rebuild, history record at 160 KB.

### 5.5 Regression

No `src/` change in this plan. Full native ctest against the H1 baseline failure list; the RC 5.1-5.3 sections
for LAST EMBER and HELLO keep their golden FNVs (the slot count does not change any frame).

### 5.6 Browser play-test (integration; Browser pane on `python3 -m http.server 8766 -d web/console`)

Desktop width and the mobile preset (375 x 812), light and dark, plus both `data-theme` overrides (RC 5.5 item 1
method). Reset the viewport afterwards. RC 5.5 items 1-9 are repeated for LAST EMBER (no regressions). Then:

**HOMEFIRE**

1. Picker: LAST EMBER, HELLO, HOMEFIRE; LAST EMBER is the default on a fresh profile (clear
   `ember-pocket:v1:prefs`); HOMEFIRE's title shows within 2 s.
2. **First minutes:** on NEW HOME the tutorial prompts appear in order and each one goes away when done; the
   hover hint names what is under the cursor and its A verb; the cursor is visible on the workbench; the COZY
   bar does not blink; Wick's flame reads STEADY; the first letter asks for a trinket, a purchase and a night's
   sleep.
3. **Care loop:** NEW HOME; snack at the crate; whittle (good and missed cuts sound different; beads go up);
   cheer; a night passes with the room dark except the lamp pools and Wick; sleep speeds the clock; FUEL
   driven to 0 (wait, or edit `DECAY` live) gives a coal, `A: RELIGHT` works.
4. **Autonomy:** leave the keys alone for 2 game hours: Wick eats, rests and plays by himself; an order given
   while he walks somewhere on his own takes over at once; `!` on the menu row when an order fights a critical
   need, and a second A forces it.
5. **Design:** SELECT into DESIGN; buy a stool; an invalid spot shows FLAME and buzzes with the reason; place
   (the `+1 COZY` toast); turn a 2x1 item with SELECT; put a held item back with B (still in DESIGN; a new
   purchase is refunded); move an item; sell one (confirm, refund); place a window on a back wall, then pick it
   up again from its segment; the x-ray shows Wick behind a bookshelf; the depth order is right for a stool in
   front of a table; DESIGN at night shows the room lit.
6. **Progression:** reach L2 (edit `LEVEL_XP` live if needed); the catalogue shows the new cards; extend to 6x6;
   change the floor style with the live preview.
7. **Persistence:** place an item, reload the page: the title shows the house and CONTINUE restores it; in the
   console, `JSON.parse(localStorage['ember-pocket:v1:saves:homefire']).length === 64`; START OVER asks and resets.
8. **Hot swap keeps the house:** change an armchair pixel in its sprite (it changes at once); change `DECAY`
   (applies at once, "kept"); add a global (`new 1`); the house and Wick's state stay.
9. **Trap recovery:** insert `while (true) {}` into a draw function: one trap, red LED, overlay with the line,
   Resume and Reset work; after Reset the saved house comes back from the slots.
10. **Fallback:** `/#js` runs HOMEFIRE; the perf readout shows ms per tick (record it; slow motion on edit ticks
   is acceptable, a steady slow game is not: contingency 8.G.2).
11. 375 px: the touch d-pad moves the cursor along the iso axes; A/B/START/SELECT work; nothing overflows.

**Editor** (each on desktop and at 375 px, light and dark): every 4.E.14 browser item, on HOMEFIRE's source as
well as LAST EMBER's; inline errors, hot swap, the keymap card (the 2.13.5 subset and its Docs > Keys link),
the trap overlay and the hung-compile guard still work; `/#nostore` boots and edits with no console errors.

---

## 6. Waves and integration

**Wave 0 (now, while the fix round runs; scratch only, no repo edits):** G prototypes in `W/g_work` (4.G.1); E
builds and tests the pure modules in `W/e_work` (4.E.1 step E0). H waits.

**Wave 1 (after the fix round has landed; parallel on disjoint files):**

- H runs H1 first (4.H.1) and publishes `W/tools/console_run` and rebuilt modules.
- G's first action publishes the placeholder cart (4.G.1); then G iterates and publishes green carts (4.G.8).
- H runs H2 once the placeholder exists.
- E runs EP first, then EA-EE and EZ.
- Groups report: done-when results, measured numbers, every `LIVE (info)` line, every deferred browser item.

**Wave 2 (integration; one agent, sequential, after all three report done):**

1. **Final cart:** `cmp` the published cart with G's work copy; `W/tools/console_run console/carts/homefire.ember
   --ticks 1` shows rc 0 and no records; re-run the 1.3 originality greps on `console/carts/homefire.ember`,
   `docs/guide/40-console/00-ember-pocket.md` and `web/console/index.html`; run both 1.4 private-name commands
   (scoped; the older `docs/` mentions are out of scope); check the 2.12 limits.
2. **Docs embed:** `node tools/embed_console_docs.cjs` (G's guide is final now), then
   `node tools/embed_console_docs.cjs --check` exits 0. Then run the first 1.4 command again; it must print
   nothing, because the regenerated `ide_docs_data.js` carries the whole guide (11.2 item 7).
3. **Modules:** `tools/build_console_web.sh --no-test` and `tools/build_console_web.sh --fallback --no-test`
   (re-embed the final carts; no tests yet, because the golden has no HOMEFIRE lines).
4. **Golden before any test:** `cmake --build build --target console_headless_test console_run`, then
   `build/console_headless_test --repo "$PWD" --write-golden` (it gates every cart and writes nothing if any gated
   section fails; fix and repeat); `grep -c '^homefire ' console/tests/golden.txt` prints 3 and the LAST EMBER and
   HELLO lines are unchanged.
5. **All trees:** `(cd build && ctest -R console --output-on-failure)`; `tools/build_console_web.sh`;
   `tools/build_console_web.sh --fallback`; `bash tools/check_console_web.sh .`. Every test prints `carts: live`
   with HOMEFIRE gating.
6. **Regression:** full native ctest against the H1 baseline failure list.
7. **Measure and record** (section 10 of this file): HOMEFIRE peak and average units, `@entry` units, ms per tick
   on both modules (node and the browser perf readout), compile and swap times, the golden lines, the final
   catalogue values (2.10) if G retuned them, G's typical-player numbers (4.G.9), and the editor bench (S1-S5,
   desktop and 375 px) re-run on the **real** HOMEFIRE now embedded in the modules: this run is the binding
   measurement of the "on HOMEFIRE" rows of 2.14 (E measured on the stand-in). A row over budget goes to the 8.E
   contingencies.
8. **Browser play-test** 5.6.
9. Tuning changes go to the cart (and the guide) only; then repeat steps 1-8 (step 4 rewrites the golden first,
   so a stale golden never fails a run).
10. **Spec edits in RC** (`docs/planning/plan_RETRO_CONSOLE.md`), to match this plan: 1.1 (three carts, editor
    upgrades); 1.4 (the Saves row: 64 slots); 2.1 (64 slots); 2.5 `save`/`load` rows; 2.10 (64 slots, the page's
    save-count rule); 2.15 (`ec_save_count`); 2.16 (row 2); 2.19 (the new flags); 2.20 (`home`); 2.21 (HOMEFIRE
    lines, per-cart gating); 3.A/3.B/3.C file tables; 4.B.1 (script order and lazy files, ten `--hl-*` tokens, the
    search meta text); 4.B.3 (Docs panel with the whole language guide, toolbar); 4.B.4 ("nine" -> "ten" in the blocks note); 4.B.8 (interface
    additions, classes and keyword lists, "nine" -> "ten" `--hl-*` tokens, `nat` only before `(`, the body sprite
    rule, the 4 ms rule restated as incremental lexing plus block lines, `execCommand` and the 40-line rule struck,
    the new hint, the `sw` class pair, the error bubble below its line while the info card shows, the
    compile hold during snippet mode); 4.B.9 (the keymap card subset and the Docs Keys section, Revert text,
    Back link, toolbar buttons); 4.B.11 (the mock's `ec_save_count`, 64 slots and third cart); 4.B.13 (the new
    gates); 5.1 (sections 18-25, the dirty-flag drain) and 5.3 (the new checks); 6 step 6 (the publish list
    below); 9 (the 8.E contingencies); 10 (row 10's "nine"); 11 (strike find/replace, autocomplete and hover,
    go-to-definition; keep the rest and point to section 9 here).
11. **Deploy (RC 6 step 6 stays):** the Pages workflow needs no change (it stages every file in `web/console/`
    except `dev/`, the README and dotfiles, so the `ide_*` files and `ide_docs_data.js` ship automatically; the
    `loadScript` gate covers the lazy ones). Turning Pages on and pushing are the user's call. **Artifact:**
    republish slug `<artifact-slug>` ("Ember Pocket") with `publish_files`, mode `replace`:
    every file `tools/stage_console_site.sh` selects from `web/console`, unstamped (not `dev/`, not the README). Then repeat 5.6 items 1, 2, 3, 5, 7 and
    the Docs panel lazy load (then open one language page and follow one page link) on the artifact URL and give the user the link. Item 7 there: if the artifact frame has no
    usable localStorage, the `store` wrapper's in-memory fallback (RC 4.B.1) is the expected result; record that
    saves last only for the session there instead of failing the item. If the host reports that a file could
    not be reviewed (the large generated modules), say plainly that the version cannot be opened outside the
    user's organization.

---

## 7. Risks and mitigations

| # | Risk | Mitigation |
|---|---|---|
| 1 | The page writes 64 slots into an 8-slot module (heap corruption) | `ec_save_count()` with an 8 fallback; the page never assumes 64 (2.3); the mock implements the export |
| 2 | A stored 64-entry save is truncated by an old module | `persistSaves` never shrinks the stored array (2.3) |
| 3 | A live edit of the save packing misreads old saves | magic + version in slot 0, checksum in slot 63, field validation on load (2.9); bump `HF_VERSION` on layout changes (guide) |
| 4 | Fixed-array index metering makes a natural cart trap | the 4.G.7 rules (small typed arrays, no struct arrays); the gate `ec_stat(2) <= 500000` and G's 250k target; the guide's Performance rules box |
| 5 | wasm2js is 10-25x slower on logic; a slice-sort shape was 5x slower again | `bench.cjs` on both modules in G's done-when; slice views only where measured; contingency 8.G.2 |
| 6 | The 32 KB literal cap per function breaks the sprite bank | split sprite functions, 28,000-byte rule (2.12, 4.G.6) |
| 7 | A 4,000-line cart makes compiles visibly slow | 2.12 compile gates; the 450 ms debounce; contingency 8.G.4 |
| 8 | Editor work on a 4,000-line cart is slow (today 13-17 ms per full highlight at 2,412 lines) | F1 incremental lexing and block lines (2.14 budgets), measured in the bench |
| 9 | Golden churn while HOMEFIRE is tuned | per-cart gating (2.7): information only until integration writes the lines |
| 10 | G's in-progress publishes break H's build or tests | publish only green carts by atomic rename; "embedded == on-disk" retried once (4.H.1 triage) |
| 11 | The `home` checks depend on timing the cart cannot meet | the contract pins lockouts, walk bounds and how orders preempt autonomy (2.8); only the integrator changes the script (2.6) |
| 12 | The private product leaks into the public repo | 1.4 rule; the prototype comment rewritten; a manual grep at E's done-when and at integration; no gate that names it |
| 13 | Originality drift toward the reference games | 1.3 list and greps for cart, guide and page text; the head flame as the only mood indicator; no radial menu |
| 14 | localStorage write rate from a cart that saves often | HOMEFIRE saves only on 2.9 events and only changed words |
| 15 | Renaming the cart orphans players' houses | the id is pinned (2.4) and the guide warns |
| 16 | CI time grows with HOMEFIRE runs on wasm2js | 3,600-tick script; per-tree and per-module time budgets (5.2, 5.3); contingency 8.H.1 |
| 17 | Browser-owned shortcuts (Cmd+H, Ctrl+Shift+O, Ctrl+Space, Ctrl+click on macOS) | the 2.13.4 alternatives; the keymap lists only verified keys (8.E.7) |
| 18 | An innerHTML XSS through cart text or markdown | one marked sink with escaped lexer output, a static gate, the XSS fuzz (4.E.11, 4.E.12) |
| 19 | The docs embed goes stale when any guide page changes (the whole `docs/guide` tree is embedded, 11.2 item 7) | `--check` in `check_console_web.sh` names the command to run; the README paragraph (4.E.12); integration regenerates after G (6 step 2) |
| 20 | The artifact host cannot review the large modules | RC risk 19 unchanged; tell the user (6 step 11) |
| 21 | Agents without a browser tool | node and grep checks still run; browser items deferred to 5.6 (4.E.14) |
| 22 | Timings measured on a loaded machine | unit counts are exact and gate; ms limits re-run once on a quiet machine before failing (2.12) |
| 23 | The "on HOMEFIRE" editor budgets cannot be measured before the real cart is embedded | E measures on the 4,020-line stand-in (2.14); integration re-runs the bench on the real cart as the binding run (6 step 7) |
| 24 | A live edit resets one contract array and the next autosave writes a half-reset house | the `@on_reload` layout check reloads the house from the slots (2.8); `rebuild()` skips items that no longer fit; G's swap checks (4.G.9) |
| 25 | New players never find DESIGN mode (half of the request) | the tutorial steps, the hover hint line and `SEL:DECORATE` (4.G.3, 4.G.4); play-test item 2 (5.6) |
| 26 | A later guide edit adds the private product's name back, and the embed copies it into `ide_docs_data.js` (the 12 pages that named it were reworded in the repo, 11.2 item 7) | the first 1.4 command reads the whole `docs/guide` and `web/console`, run by hand after every regeneration (4.E.14, 6 step 2); the second reads added lines in tracked files; no repo gate holds the name (1.4) |
| 27 | Language pages describe host natives and pre-v1.0 rules that are wrong in a cart | page and section notes (4.E.10, 2.13.8), checked against the guide's headings by the embed tool; a guide rewrite is section 9 |
| 28 | A renamed or removed guide page, or a heading or link change on any guide page, makes a pinned `APPLIES` or `TOPICS` row, or a link fragment, stop matching; `ci.yml` runs `check_console_web.sh` on every push and PR, so repo CI fails until the tables are updated | the tool exits 2 and names the page and the row (2.13.7); the README paragraph (4.E.12); `ide_logic_test` adds no second failure (5.4); 5.4 fails on a fragment that lands nowhere |

---

## 8. Pre-decided contingencies

### 8.G Game

1. **The 64-slot change does not land** (H blocked, or reverted at review): HOMEFIRE uses the 8-slot v1 packed
   format from the research (an LSB-first bit stream, 31 bits per slot, slots 0..7, 248 of 248 bits): version 3
   bits (= 1, so slot 0 > 0), day 9, hour 5, beads 16, xp 14, house 2, floor style 2, wall style 2, needs 5 x 4
   (`need * 15 / 10000`, rounded), garden 4 + 1, berries 3, goals done 3, flags 2 (coal, tutorial), 3 wall items x
   (type 2 + segment 4), 12 floor items x (kind + 1 in 5 bits, cell `y * 8 + x` in 6 bits, turned 1 bit). Then
   `HOUSE_CAP = [6, 8, 10, 12]`, `WALL_CAP = [3, 3, 3, 3]`, no checksum, and the integrator rewrites the 2.6 save-word
   checks and 2.9 together with H's tests.
2. **A frame is over budget** (native peak > 250k in normal play, or wasm2js mean > 4 ms): cut in this order until it
   fits, measuring after each: (a) per-tile night lighting becomes one dim palette for the whole room plus lit pools
   only around Wick and the hearth; (b) the x-ray silhouette goes (Wick is drawn last when hidden); (c) particles 16
   -> 8; (d) the room is redrawn every second tick (`frame() % 2`; the HUD every tick; the framebuffer persists);
   (e) autonomy scores one object per tick across several ticks; (f) `HOUSE_CAP` at 8x8 drops to 20.
3. **An edit tick is over 250k** (place + `rebuild` + BFS): split it: `rebuild()` on the tick of the change, the
   reachability BFS on the next tick (the ghost stays FLAME until it finishes).
4. **Compile time over 2.12:** smaller furniture sprites first, then fewer free-time variants and HELP text; last,
   drop the garden (PLANTER becomes decor).
5. **Literal cap hit:** split sprite functions further (the cap is per function).
6. **More than 60 sprites:** share sprites through `pal` (COT and QUILT BED one sprite, recoloured) or page
   catalogue previews into free slots (re-paged after `@on_reload`).
7. **A 2.6 check cannot be met by a correct cart:** G reports a replacement tap list (2.6 rule); the integrator
   applies it in one step.
8. **Play-test says it is too grindy or too slow:** tune consts only (prices, rates, `MIN_TICKS`, unlock levels),
   then re-run 6 steps 1-8; record the final values in 2.10.

### 8.E Editor

1. **Menu or gesture undo is not cancelable:** the native result is recorded as a `cmd` step (the stack never
   diverges).
2. **Android composition** (keydown reports 229): completion runs from `input` events; re-filtering pauses while
   composing; history records at `compositionend`; auto-close is off on coarse pointers anyway.
3. **`content-visibility`:** use it only if all three hold: `contain-intrinsic-size` is tied to the line height
   in the same media query (20 px, 22 px below 600 px), the alignment check passes at 375 px after a mid-file jump
   (pre height = lines x line height + 16 and the caret's line under the caret), and a fast scroll shows no blank
   bands. Otherwise block lines only.
4. **Block lines add a line box in Firefox or Safari** (the trailing `\n`, verified only in Chromium): strip the
   `\n` from the span html and give empty lines `.ln:empty::after { content: " " }`.
5. **Phones too slow** (S1 p95 above 2x the desktop budget): suggestions stop opening by themselves on coarse
   pointers (a strip button opens them), and bracket matching runs only when the caret rests for 150 ms.
6. **No `visualViewport`** or it misreports: pin the strip to the editor's bottom edge.
7. **Shortcuts owned by the browser or OS:** the keymap lists only shortcuts verified in Chromium, Firefox and
   Safari; fallbacks: Cmd+H -> Cmd+Alt+F; Ctrl+Shift+O -> the Go to button and Ctrl+G; Ctrl+Space -> Ctrl+I and
   auto-open; Ctrl+click on macOS -> Cmd+click.
8. **Schedule slips:** cut E3, then F8 (4.E.1); F7 is required; every step lands on its own. Within F8, the
   whole-guide work of 11.2 item 7 is cut first, in the order of item 10.
9. **Caret-to-pixel mapping with tabs or non-ASCII:** mirror-span measurement; `offAt` binary-searches mirror widths
   on such lines.
10. **The whole guide runs short or cannot pass review (11.2 item 7):**
    - Cut in this order:
      1. the keyword topics of F12 (natives keep `#nat-<name>`);
      2. the H2 sub-nav and `On this page`;
      3. the side nav (the select is used at every width).
    - If the whole guide still cannot land after those cuts, F8 ships the single-page form, and the whole guide
      moves to section 9:
      - `EP.DOCS = { file: 'docs/guide/40-console/00-ember-pocket.md', text: '<markdown>' }`;
      - the tool reads only that page. Its line 1 is `// GENERATED by tools/embed_console_docs.cjs from
        docs/guide/40-console/00-ember-pocket.md. Do not edit.`, then
        `(function () { var EP = window.EP = window.EP || {}; EP.DOCS = { file: "...", text: <string> }; })();`.
        The `\uXXXX` escaping, `--check` and the stale message are unchanged. There are no tables, no `version`
        and no `build` export;
      - `#docsGuide` renders `EP.DOCS.text` as one document with `render`'s defaults (a TOC of h2 and h3, `#anchor`
        buttons, every other link inert with the target in `title`); there is no nav, note or stamp;
      - 5.4's Markdown bullet is the one before 11.2 item 7: the fixture's parse counts, the `safeHref` table, a
        fake-DOM render with no `innerHTML` outside code blocks, and that page parses without throwing with a
        unique id for every heading. None of the new 5.4 cases of 11.2 item 7 run. `openDocs` keeps only its
        native case.

### 8.H Host

1. **The wasm2js headless run exceeds 240 s:** sections 22 and 23 are skipped in the `build_wasm_console_js` tree
   only, printing `homefire survive/starve: skipped in wasm2js (time)`; native and wasm EH still run them (the
   golden already proves the builds identical).
2. **A hard-coded 8 for saves turns up outside H's files** (for example in a page file): H reports it and the owner
   fixes it; the integrator checks it in 6 step 1.

---

## 9. Deferred (later work; not part of this build)

- **Advanced web IDE** (the user's queued request), to be planned separately: several files or tabs per cart; a
  sprite and palette editor (the swatch rendering is the start; HOMEFIRE's sprite art is the natural test); a
  frame-step debugger with a watch view of globals (needs an ABI export that reads globals; `console_run --watch`
  and `debug::read_global_*` are the native precedent); a console command line (step N ticks, set the seed, read and
  write saves, poke globals); cart export, import and share links; undo that persists across reloads; folding,
  multi-cursor and a minimap (impossible on a textarea; they need a different editor surface, and RC 4.B.1 bans
  editor libraries); rename and find-references (they need scope-correct resolution or they make wrong edits); an
  editor settings panel (font size, an auto-close toggle, key overrides); "open in editor" for doc examples; a
  number nudge for live tuning (Alt+Up/Down on a number literal changes it by 1, with Shift by 10, as one undo
  step per burst, then hot-swaps; proposed in review, deferred because it shares E3's keys and is a new feature).
- **Guide follow-ups** (11.2 item 7):
  - search across the guide pages (the earlier editor has none either);
  - remembering the last guide page across reloads (a new storage key);
  - a guide rewrite for v1.0 and for carts, which would retire the notes of 2.13.8.
- **MCP integration** (the user's queued request): a server whose tools load and compile a cart, return
  diagnostics, run N ticks with a scripted input (the 2.6 `t:mask` format), grab frames, read globals
  (`--watch`), read and write saves (`--saves-in/--saves-out`) and hot-swap; `console_run` and the C ABI are the
  backends. Its quick-reference resource is built from the same sources as the page: RC 2.2, 2.4, 2.5, 2.12 and
  2.13, `EP.Editor.NATIVES` and `MATH`, the console snippets, the guide's Performance rules, with HOMEFIRE and LAST
  EMBER as worked examples.
- **HOMEFIRE v2:** bigger rooms with the follow camera (the prototype rendered 12x12 with a camera), a second
  room, a garden outside, more furniture with sprite paging; slots 38..47 now hold the extension block
  (2.9.1); a future version 2 keeps reading v1 cores and this block (48..62 stay free for remixes).
- **Runtime and language** (each needs its own plan; RC 1.4 freezes the native set for this round): charge only
  the element size for indexed fixed-array access that does not copy (security metering in `src/thin_lower.cpp`
  and its mirror in `src/codegen.cpp`); an array-repeat initializer or zero default for globals; a whole-palette
  native; a fill native; a sub-rectangle sprite draw.

---

## 10. Integration results

(Filled in at wave 2: HOMEFIRE peak/average/`@entry` units, ms per tick native/wasm EH/wasm2js/browser, compile and
swap ms, the golden lines, editor bench numbers, final catalogue values if retuned, seam fixes, artifact URL.)

---

## 11. Changes after review

Two reviews of this spec reported 38 findings: a technical review (rows 1-17: 3 major, 14 minor) and a design,
originality and UX review (rows 18-38: 5 major, 16 minor). Each finding was checked against the code, the
prototypes or a fresh measurement before it was applied (arm64 `build/console_run`, node 26 on copies of the
committed modules; the revision's scratch probes live outside the repo). **All 38 hold and are applied.** Four
use a different fix from the one proposed (rows 12, 16, 20 and 23; each says why), two pick one of the
alternatives offered (rows 33 and 38), and one proposed extra, the number nudge in row 38, is rejected for this
build and deferred to section 9. No finding is rejected outright.

| # | Severity | Problem | Fix or rejection | Where |
|---|---|---|---|---|
| 1 | major | The `home` checks assumed WHITTLE starts at once, but an order only queued behind autonomy, which decides around tick 70 (snack: 7,500 x 400 / 28 = 107k > `FREE_THRESHOLD`). Wick then eats until about tick 371 and the panel opens about tick 391, so the tick-390 check fails, and the 650 check can fail too (60 - 2 + 1 + 1 = 60 at 75% pay). Our count has him still walking at tick 100 (3 tiles at 18-20 ticks from about 71), not in USE as reported; the 390 failure stands. "At least 19 ticks apart" was false (90/100) | Pinned "Orders and autonomy": an order cancels an autonomous action at once (finishing a half step), bead costs are paid when use starts, autonomy does not decide while an order is queued or running; the action menu has no lockout; the sentence now says "at least 10 ticks apart"; the tick-100 check accepts (`g_panel` 0, WALK) or (4, CRAFT), since CRAFT means the panel is open | 2.6, 2.8, 4.G.3, 4.G.4 |
| 2 | major | The placeholder lacked the pinned const lines, so H's survive/starve sections failed outright against it and blocked H's done-when | Verified: `grep -c` printed 0. The placeholder now carries all four pinned lines; re-run: rc 0, `entry_units` 36, 1,642 units per tick, no records; 2.11 notes it | 4.G.1, 2.11 |
| 3 | major | The private-name grep over `docs` could never print nothing: 81 older lines under `docs/` name it, in files nobody may edit | Verified 81 (and 0 in `web/console`, `tools`, `console`, both plans). The check is scoped to the files this plan creates or changes, plus an added-lines check on tracked files (the new folders are untracked, so only the path grep covers them); the older mentions are out of scope | 1.4, 4.E.14, 6 step 1 |
| 4 | minor | The bench timed `apply()` and layout but not the highlight, which runs in the next frame | `ext.flush()` (test hook); the bench times apply, flush and `offsetHeight`, and undo/redo the same way | 2.13.3, 2.14 |
| 5 | minor | (a) With an unterminated `/*` the highlighter restarted from it on every keystroke (S2 at 4,020 lines: 3.2 ms vs the 1 ms row); (b) the full prefix/suffix diff took 0.57 ms at 160 KB vs 0.5 ms | (a) Restart from `unterm` only when the changed lines contain its closer; prototyped: 0.22 ms average, 0.32 ms p95, 0 mismatches in 3,000 fuzz edits. (b) `diff(a, b, hint)` with the `beforeinput` selection verifies the prefix and suffix with native compares and scans a window: 0.006 ms, identical results on 2,000 random cases including wrong hints | 2.13.2, 2.14, 4.E.3, 4.E.5, 5.4 |
| 6 | minor | The "on HOMEFIRE" editor budgets could not be measured before integration (the module holds the placeholder) | A stand-in (LAST EMBER x5 with renamed functions, 4,020 lines, 133 KB, `?big=1`) for E; integration step 7 re-runs the bench on the real cart as the binding measurement; risk 23 | 2.14, 4.E.14, 5.4, 6 step 7, 7 |
| 7 | minor | `ide_logic_test` did not load `editor.js`, which defines `EP.IDE`, `NATIVES` and `MATH` | Verified: `editor.js` touches only `window.EP` at load. It is loaded in page order; no file may touch the DOM at load; parts register through `EP.IDE.register` | 2.13.1, 5.4 |
| 8 | minor | `lexLine(line, stIn)` cannot mark `err` or choose the sprite state without the text below | `lexLine(line, stIn, look)` with an optional `{text, lineStart}`; without it nothing is `err` and raw strings use state 2 (doc code blocks); `untermCloser` exposed | 2.13.2, 4.E.5 |
| 9 | minor | G's 60,000-unit mean meant about 5.1 ms per tick on wasm2js at the iso workload's rate, over the 4 ms gate | Re-measured: 88.8 ns per unit on wasm2js (19,405 units, 1.72 ms). G's mean target is 40,000; the ms rows are the primary gate; units do not convert to time at a fixed rate | 2.12, 4.G.9 |
| 10 | minor | New headless sections 17-24 collided with the existing section 17 "ABI bounds" | Verified in the test source. Renumbered 18-25 with every cross-reference | 2.8, 4.H.1, 5.1, 6 step 10, 8.H.1 |
| 11 | minor | `ec_saves_dirty() == 0` after `ec_reset()` would fail: the flag clears only when read, and `device_reset` does not touch it | Verified (`console_abi.cpp`, `console_device.cpp`). Both proposed drains are pinned: run loops drain the flag after every tick (as the page does), and each `ec_reset()` is preceded by one explicit drain | 5.1, 5.3 |
| 12 | minor | (a) A re-plan in `rebuild()` would change frames after an identical swap; (b) a swap that resets one contract array leaves a half-reset house that the next autosave writes; (c) a footprint of 3 indexes past the 10x10 grid and traps | `rebuild()` only derives caches and skips items whose footprint leaves the room; re-plans come from the layout-edit sites; `@on_reload` runs a layout check. The check is a layout checksum global, not "`ob_n` against the arrays", because a reset `ob_k` reads as kind 0, a valid STRAW PILE; on a mismatch the house reloads from the slots. G gains two swap checks; the guide explains it; risk 24 | 2.8, 4.G.7, 4.G.9, 4.G.10, 7 |
| 13 | minor | Saving "after a purchase" stored the paid beads while the item was only held; a reload lost them | Save after a bought item is **placed**; no save while holding; the buying XP and the BUY SOMETHING NEW goal are paid at placement too | 2.9, 2.6, 4.G.3 |
| 14 | minor | Several adverts were below their need's decay (SIT +300 vs REST -420; TINKER +600 vs JOY -720), so autonomy could pick actions that lower the need | While an action gains need n per hour, n's awake loss is suspended; one-off costs still apply | 4.G.3 |
| 15 | minor | `setReadOnly` and `selectAll` (called by app.js) were missing from the kept methods | Verified in app.js (2 and 1 calls). Added; read-only makes `apply`, `undo` and `redo` no-ops | 2.13.3, 4.E.3 |
| 16 | minor | (a) The 200-tick walk bound is false for general 5x5 layouts; (b) perf rule 1 contradicted `save_game()`'s local array; (c) an 8x8 room does not fit between the subtitle and the prompts | (a) Computed: the starter hut's longest path is 7 steps, 8 with the 2.6 stool, so the bound is stated for that layout: 192 ticks. (b) The event-only save and load are exempt. (c) Different fix: the room keeps its LIVE position and the title (y 2-11) and subtitle (y 14-18) sit above the highest room pixel (y 20); the strip starts at y 116, below the slab (y 112). No camera offset needed | 2.8, 4.G.2, 4.G.7 |
| 17 | minor | The XSS class list lacked `sw`, which today's swatch spans use (`sw sw-dot`, `sw sw-N`) | Verified (`editor.js` 156-157). `sw` added; a class attribute is one or two listed names; the fuzz checks that | 4.E.11 |
| 18 | major | COZY sat in the mood minimum: a new game sat exactly on the STEADY floor (35,000 / 7 = 5,000) and fell to FLICKERY after a game minute; the COZY bar blinked from the first frame | `mood = (n0..n4 + 2 * min(n0..n3)) / 7`: new game 6,714 (STEADY); COZY is an AMBER home meter that never blinks | 4.G.3, 4.G.4 |
| 19 | major | The starter hut could not restore TIDY, so the critical override had no target; the table (asleep 0) and `SLEEP_DECAY` (300) disagreed | BRUSH OFF on the straw pile (TIDY +1,500/h, free); a need no reachable object serves is exempt from the override (toast `NEEDS A SAND TUB`); `SLEEP_DECAY = [300, 0, 0, 0, 0]`; BRUSH OFF THE SOOT joins the starter letter pool | 2.10, 2.11, 4.G.3, 4.G.4 |
| 20 | major | No onboarding: the tutorial field was unused, DESIGN could be missed, and the day-hash letter did not teach the loop (day 1 gave BUY / SNACK / CHEER) | Tutorial steps 0-6 as AMBER toasts, a hover hint line with `SEL:DECORATE`, a pinned day-1 letter, the letter icon in the top bar, an exact index derivation. Different placement: the compass goes in the DESIGN bottom bar at (151, 136), because the top-right corner is taken by the COZY readout (row 23) and the beads. Nothing opens a panel or moves the cursor by itself, so the 2.6 checks are unchanged | 4.G.3, 4.G.4, 5.6 item 2, 7 |
| 21 | major | The cursor and the placement footprint were drawn under the furniture (prototype frame: the cursor almost hidden on the stove) | Verified in the frame. A pointer layer after the objects: a dotted cursor and an AMBER arrow above the hovered object (not over Wick); the ghost and its footprint outline on top; two frame-review items | 4.G.5, 4.G.4, 4.G.9 |
| 22 | major | B turned a held item, so only SELECT (which also left DESIGN) could put it back | Holding: A place, B put back (stay in DESIGN), SELECT turn, START sell (a new purchase: as B). Bottom bar `A:PLACE B:BACK SEL:TURN START:SELL`: 34 glyphs, 136 px (the review counted 33). The 2.6 script never presses B or SELECT while holding | 4.G.4, 5.6 item 5 |
| 23 | minor | Decorating had no visible payoff: DESIGN pauses the clock, duplicates add 0 silently, and the cards show no cozy points | The DESIGN top bar shows the COZY target (`12>20%` while the held item changes it), placement toasts `+2 COZY` or `ALREADY HAVE ONE`, and a non-action wave back in LIVE. Different placement: the hearts go in the catalogue's info row, because the 46x46 cards have no free row | 4.G.4 |
| 24 | minor | Rule 5 refused harmless empty pockets (`BLOCKS THE WAY`) | The entry must reach Wick and one free neighbour of every `obj`; pockets are allowed; `CAN'T GET THERE`; use tiles, wandering and hops use reachable tiles only | 4.G.4, 4.G.7 |
| 25 | minor | Wall items could not be selected; rug against object was undefined; grabbing jumped the item; tabs did not wrap | Wall segments reachable from the floor (an internal segment global, so `g_cx`/`g_cy` stay floor tiles), object before rug, the grab offset is kept, tabs wrap | 4.G.4 |
| 26 | minor | EMBERGLOW turned the shell red and hid EMBER and CINDER furniture | Verified in the frame. Styles keep the large areas blue-grey and add warm trim, with a remap table. The same rule also fixes TIMBER (it mapped the wall to CINDER/EMBER, the furniture's wood colours), the plank (drawn cool) and HEARTH TILE (CINDER grout). Frame review of every style | 4.G.6, 4.G.9 |
| 27 | minor | Levels outran beads (L8 around day 8, about 30 minutes); cut 3 had a 2.5-tick window; a shift paid little; the "4 to 6 trinkets" claim was off | Modelled (old tuning: L8 on day 8). Trinket XP 1/2/3/5; buying XP `price / 5` at placement; `LEVEL_XP` `[0, 80, 220, 450, 800, 1300, 1900, 2700]` from the model (about 190 XP and 300 beads a day: L4 day 3, L6 day 7, L8 day 14); zones 16/14/12 px at 2/3/3 px/tick (at least 4 ticks); `PAY_BASE` 40, `PAY_PER_LEVEL` 10; `FULL_TRINKETS` 8 a day; FINE TRINKET moved to day 4; new pacing table; a typical-player run | 2.11, 4.G.3, 4.G.9 |
| 28 | minor | A second A could not force an order through the two-press menu; AGAIN ignored critical needs; a coal with a panel open was undefined | A refused row keeps the menu open, its `>` replaced by a FLAME `!` (so the 64 px width holds), and A on it again forces the order; AGAIN is refused for critical FUEL/REST/TIDY; becoming a coal closes any panel | 2.8, 4.G.3, 4.G.4 |
| 29 | minor | The 56 px action menu could not fit `> SELL BERRIES` with a border | 64 px wide (border, padding, 15 glyphs); labels of at most 13 characters; lamps show LIGHT ON or LIGHT OFF; a frame-review item | 4.G.4, 4.G.9 |
| 30 | minor | 1.3 banned any marker over the head while the emote bubble sat above it | 1.3 now bans persistent markers and status indicators; transient bubbles (at most 120 ticks) sit beside the flame, with a pinned position | 1.3, 4.G.2, 4.G.4 |
| 31 | minor | Night rules: the COZY lit-tile term was always true (Wick lights his own tile); DESIGN at night used the dark palettes; one tap made a 24 s night into 96 s | The COZY term reads the static light map only; DESIGN draws with the lit palette; sleep or away speed resumes 180 ticks after the last press | 4.G.3, 4.G.5, 4.G.7 |
| 32 | minor | Wick never changes, so the pet half has no growth | Keepsakes at L3, L5 and L7 (scarf, lantern, leaf charm) as small overlays, 3 sprite slots (about 55 of 60), never over his head | 1.1, 4.G.2, 4.G.3, 4.G.6, 4.G.9 |
| 33 | minor | The signature card and the error bubble overlapped on the caret line | Different fix of the two offered: while the card shows, the bubble sits below its line (an RC 4.B.8 delta), which is simpler than merging the message into the card | 2.13.5, 4.E.6, 4.E.14, 6 step 10 |
| 34 | minor | Snippets went live 450 ms after insertion, mid-fill (a `while` could trap) | `ext.holdCompile()` holds the debounce during snippet mode and compiles once at the end (or on Ctrl/Cmd+S); `while` defaults to `false`; checked: `while (false) { }` and the other defaults compile with zero records | 2.13.3, 4.E.6, 4.E.14 |
| 35 | minor | No safe save slot for remixes: the page says "slot 0 = best score", and slots 38..62 were rewritten and checksummed | The checksum covers slots 0..37 and HOMEFIRE never writes 38..62 (38..47 reserved for v2, 48..62 free); NEW HOME and START OVER zero 0..37 and 63; the `save` row reads "LAST EMBER keeps its best score in slot 0"; the `hiscore` slot is a tab stop; the guide warns. New-game checksum recomputed: 1,847,381,472 (the old 253,529,632 was re-verified first) | 1.5, 2.6, 2.8, 2.9, 2.13.2, 4.E.2, 4.E.6, 4.G.10, 5.3, 9 |
| 36 | minor | The phone strip could not fit 19 targets in a row at 375 px; `reveal()` ignored the strip and the keyboard | One 44 px row that scrolls horizontally (chips or keys) with Undo/Redo pinned; `reveal()` uses the visual viewport minus the strip on coarse pointers | 4.E.3, 4.E.6, 4.E.14 |
| 37 | minor | The keymap card would grow from 4 editor rows to about 18 | Verified in `index.html`. The card keeps the game keys, Undo/Redo, Find and Go to, plus a `More keys: Docs > Keys` link; a static `#docsKeys` section holds the full table; touch controls on coarse pointers | 2.13.4, 2.13.5, 3.E, 4.E.13, 5.6, 6 step 10 |
| 38 | minor | The cut order dropped F8 and F7 before the generic E3 | Cut E3, then F8; F7 is required. **Rejected for this build:** the proposed number nudge (Alt+Up/Down on a number) is a new feature that shares E3's keys, and the user queued advanced IDE features for later, so it is deferred to section 9 | 4.E.1, 8.E.8, 9 |

Also fixed while revising (not in the reviews):

- **Goal and XP timing.** Row 20 pins BUY SOMETHING NEW into day 1. If it paid on purchase, the tick-750 check
  ("beads lower than after 730") would fail, because the goal pays 15 and the STOOL costs 15. Row 22's refund on
  B would also make it a free bead and XP farm. The goal and the buying XP are now paid when the item is placed
  (rows 13, 27).
- **A toast queue** (4 entries). A placement's `+1 COZY`, a goal and the next tutorial prompt can arrive in the
  same tick (rows 20, 23).
- **Pixel budgets checked.** DESIGN top bar: `ITEMS 20/20` ends by x 75, the COZY readout by x 114, the beads
  start at x 129. LIVE top bar: `FLICKERY` ends at x 101, the letter icon is at x 110. Action menu: 64 px.
  Title: see row 16.
- **Risks 23-25** (the stand-in bench, half-reset houses, discoverability) and two decisions rows (orders,
  onboarding) added. Play-test items 2 (first minutes) and 4/5 additions, renumbered 1-11; the artifact re-check
  in 6 step 11 follows the new numbers.
- **The letter's index derivation** is pinned exactly ("counted over the pool without" the earlier picks), and
  the day-4 pool has 9 additions (16 goals in all).

### 11.1 Amendments before wave 1 (2026-12-08)

The retro-console fix rounds (RC 10.3) landed after this plan was written. They change four seams; these rules
override the sections named.

1. **Build-input stamp (RC 10.3 finding 8).** `tools/build_console_web.sh` now also writes
   `console/web_module_inputs.txt` (`<module> <inputs-hash> <module-blob-id>`), and `tools/check_console_web.sh`
   fails when the stamp does not match the tree. The hashed inputs include `console/carts/*.ember`, `console/core`,
   `src/`, `CMakeLists.txt`, `tools/build_console_web.sh` and `tools/console_inputs_hash.sh`. So:
   - H owns `console/web_module_inputs.txt` in wave 1, written **only** by the build script (3.H).
   - Every G publish and every H edit of a hashed input makes the stamp stale until the next module rebuild. A
     gate failure `web/console/<m>.js is stale` is triaged like `stale embed` (4.H.1): rebuild both modules and
     re-run once; if G published after that rebuild, report it as **deferred to integration**, which restamps in
     wave 2 steps 3 and 5. E never rebuilds modules, so E reports such failures (4.E.14) instead of fixing them.
   - `tools/console_inputs_hash.sh` joins 3.X (nobody touches it).
2. **`tools/check_console_web.sh` (4.E.12).** "Keeps everything it does today" includes the fix rounds' checks:
   the stamp and module-blob checks, the factory-name check, CR stripping of the stamp, and the fail-closed
   digest checks. E adds its gates without weakening or reordering those.
3. **`app.js` restore rules (RC 4.B.9).** E keeps `putInEditor`, the `prev:<cart>` backup, the bound Log links,
   the Discard guard and the `restoredPending` rules exactly. E's history call sites (4.E.4) include
   `putInEditor` (through `replaceAll(t, {notify: false})`, not the fresh-history `setValue`), so Restore stuck
   draft and Restore my earlier edits are each one undo step. Any undo or redo whose result equals the cart's
   stuck copy is held exactly like a restore (`restoredPending`, no draft write, no compile until the next edit
   or Ctrl+S), so a redo can never compile the hanging text by itself.
4. **Line endings.** `.gitattributes` already gives `console/carts/*.ember` (so `homefire.ember`),
   `console/tests/fixtures/*.ember`, `console/tests/golden.txt`, the stamp and `tools/*.sh` `eol=lf`. Nobody
   edits `.gitattributes` in this build.
5. **Placeholder published by the integrator.** To start H2 at once, the integrator published the 4.G.1
   placeholder (run first: `load rc=0`, `entry_units=36`, 1,642 units per tick, no records) with the 4.G.8
   atomic rename before wave 1. G's first wave-1 publish is its first green real cart.
6. **Module size (4.H.2).** Only `ember_console.js` has the 2 MB limit (RC 4.A.5); the wasm2js fallback was already
   about 2.55 MB before this plan (RC risk 14). The H2 review found the old wording unmeetable; integration
   records both sizes with the real HOMEFIRE embedded.
7. **Seam items left for integration (H reviews, minor):** `console_run` prints the final `--watch` line after a
   `--swap` that traps in `@on_reload` with the previous tick's label, and accepts a directory as `--saves-in`
   (it should exit 2 like any unreadable file). Integration fixes both in `console/tools/console_run.cpp`.

### 11.2 Rulings during wave 1 (2026-12-08)

1. **Editor budgets are increments (2.14; EP+EA review, round 3).** On the 4,020-line stand-in, a bare textarea
   doing the same `setRangeText` edit plus a forced layout already costs 23-34 ms p95 (6-7 ms at LAST EMBER size).
   Native typing through `execCommand` measured about 26 ms. That browser floor is above the old S1 budget on both
   carts, and no editor change can lower it. F1 itself adds about 8.5 ms at 4,020 lines (lexing under 1 ms; the
   rest is overlay layout) and about 0.5 ms at 804 lines. So:
   - The S1-S5 and undo/redo rows of 2.14 budget the **editor increment**. `dev/ide_bench.html` runs a paired
     baseline in the same loop, interleaved edit by edit: a bare textarea of the same size, width, font and
     content, no overlay, the same edit through `setRangeText`, then `offsetHeight`. The increment is the editor's
     p95 minus the baseline's p95. The bench prints both, with the increment against the budget; absolute p95
     numbers are information.
   - The bench also prints `stats().lexMs` and `domMs` (average and p95) for S1 and S2 against the 1 ms lexing
     row. The 'far closer flip' row opens `/*` at line 5 (as S2 does) and times the edit that appends the closer
     at the end of the file.
   - 4.E.3 is unchanged: `apply()` edits keep `setRangeText`, and `execCommand` stays rejected.
   - Measure on a quiet machine with the tab in front. Numbers taken while other workflows load the machine are
     information. If the increment misses on the real HOMEFIRE in integration step 7, contingency 8.E.3
     (`content-visibility`, with its three conditions) is authorised.
2. **4.G.9 swap (c) wording.** A sized array literal must match its declared length, so the edited copy widens
   the initializer too:
   `sed 's/^global ob_k: i64\[24\] = \[\(.*\)\];/global ob_k: i64[32] = [\1, 0, 0, 0, 0, 0, 0, 0, 0];/'`.
   Changing only the type is a compile error (`array literal for i64[32] needs 32 elements`), not a reload test.
3. **Undo and redo rows (2.14; EB review, round 2).** Undoing the 500-line S5 change costs what S5 costs, so one
   budget of 4 or 10 ms could not hold. The row is split: undo or redo of one S1 keystroke keeps 4 ms (LAST EMBER)
   and 10 ms (HOMEFIRE); undo or redo of the whole S5 change shares S5's 40 ms. Both are editor increments
   (item 1).
4. **Phone text selection (user report; integration seam fix in E's files).** Holding a console button on a phone
   selected page text. The `.shell` rule in `web/console/console.css` now sets `user-select: none` and
   `-webkit-touch-callout: none` (the trap and crash messages, `.ov-msg` and `.ov-hint`, stay selectable), and
   `wirePointer` in `web/console/app.js` cancels `touchstart` on the d-pad and the A, B, START and SELECT buttons
   (non-passive). The info button keeps its click. The live artifact got the same two edits (version
   <artifact-version>). Before the wave-2 republish, check that both edits are still in the repo files:
   `grep -c "addEventListener('touchstart'" web/console/app.js` prints 1 and
   `grep -c 'user-select: none; user-select: none; -webkit-touch-callout: none;   /\* holding' web/console/console.css`
   prints 1.
5. **Deploy to ember.segfault.site (user, 2026-12-08).** The user chose Cloudflare Pages at `ember.segfault.site`
   as the primary showcase of the ember language, and approved deploying once this build lands. After 6 step 8
   (browser play-test) passes, integration stages the site with the staging rule
   (`tools/stage_console_site.sh`, or the rule in `.github/workflows/pages.yml` if that script has not landed)
   and runs `npx wrangler pages deploy <staged dir> --project-name=ember-lang --branch=master` from this machine
   (`/opt/homebrew/bin/npx`, Node 22 or newer; the user's wrangler login). The Pages project `ember-lang` exists.
   It then checks `https://ember-lang.pages.dev/` (and `https://ember.segfault.site/` once the user has attached
   the custom domain in the dashboard) with the 5.6 items 1, 2, 3, 5 and 7. Commits and pushes still wait for the
   user; automatic deploys start when the branch is merged to master (Cloudflare's Git integration, item 6).
6. **Deploy files (2026-12-08, outside the groups).** New `tools/stage_console_site.sh` (the single staging rule)
   and a Cloudflare deploy workflow. **Superseded the same day:** the user connected the repo to the Pages project
   through Cloudflare's Git integration, so the workflow (and its token secrets) was dropped before it was
   committed. Cloudflare now builds with `bash tools/build_pages_site.sh _site` (gate, stage, `_headers`), output
   `_site`, production branch `master`; pushed branches get preview builds, and a failed build leaves the live site
   as it was. Manual deploys use `npx wrangler pages deploy` on a staged directory, run outside the repo.
   `pages.yml` now calls the staging script. `ci.yml`'s
   `console-web-modules` job runs the script as a dry run. In `web/console/README.md` only the Cloudflare bullet
   and the staging sentence were edited. Integration checks that the GitHub Pages bullet's list of staged files
   (and the file list further down) names every staged file, including the `ide_*` files, once E's README edits
   land.

7. **The Docs panel shows the whole language guide (user request, 2026-12-08).** The user asked to bring over the
   docs format of their earlier editor: a multi-page Markdown doc set where
   - the file tree is the nav (no manifest), and page labels and uppercase group headers come from the paths;
   - each page lists its H2s as a sub-nav;
   - relative `.md` links open pages, and every other link is inert and marked;
   - code blocks are coloured;
   - a version stamp (FNV-1a) detects a stale or partial copy.

   The Guide section now shows all 17 pages of this repo's `docs/guide` in that format, rebuilt from a description
   of its behaviour (1.4), with the console page opened first. The web version also handles Markdown this guide
   uses: indented list items, inline markup in table cells, `page.md#fragment` links, and lists inside quotes.

   Two problems of showing this guide in a cart editor:
   - 24 lines on 12 guide pages named the private product (1.4). The user chose (2026-12-08) to reword those
     pages in the repo, and the integrator did it the same day. The pages are `00-index.md`; `10-language/10-types.md`, `20-declarations.md` and `40-expressions-operators.md`;
     `20-api/00-overview.md`, `10-io-debug.md`, `20-assertions.md`, `30-strings.md` and `40-math-vectors.md`; and
     `30-examples/10-fibonacci.md`, `20-vector-math.md` and `50-bubble-sort.md`. The prose now says
     "host-specific" natives and "a particular embedding host" or "that host", and four string literals in code examples
     now read `"EMBER"` or `"ember"`. Only those 24 lines changed, plus one line of `20-api/20-assertions.md`
     that holds the rest of a reworded sentence. The embed tool copies the guide unchanged, and the first 1.4
     command now covers the whole `docs/guide`.
   - Most pages predate v1.0 and the console, so each page, and each section that differs, carries a note that
     says what applies in a cart (2.13.8; statuses from compiling all 139 guide code blocks and about 100 probe
     carts).

   Sections changed at once, for the rewording: 1.4 (the first command and the out-of-scope paragraph) and 3.X
   (the rewording is an exception to its list). They change no step of the running editor workflow.

   Sections changed when EF starts: 1.1, 1.4, 1.5, 2.13.2, 2.13.5-2.13.8, 2.14, 3.E, 3.X, 4.E.1, 4.E.7,
   4.E.10-4.E.12, 4.E.14, 4.H.2, 5.4, 6 steps 2, 10 and 11, risks 19 and 26-28, 8.E.8 and 8.E.10, and 9.

   E builds it in pass EF, after EZ and before wave 2 (4.E.1). Until EF starts, the running editor workflow works
   from those sections as they were before the EF changes, plus the 1.4 and 3.X changes above. The integrator
   applies the EF changes when EF starts; if the workflow is relaunched before its ED+EE milestone, they are
   applied before that milestone instead.

### 11.3 Revision log: wave 3 (2026-12-08)

| # | Change | Measured | Where |
|---|---|---|---|
| 1 | **Furniture fixes (S, W, 2, 4) and the hearth rule.** `before()` gets a total order, Wick's sleep pose follows the flip of a turned COT, QUILT BED or CANOPY BED (kinds 7, 14, 21), picking up the item Wick sits on stands him up, moving an item saves, and a HEARTH must have its back against a wall (`floor_reason`, kind 19: an unturned hearth needs `y == 0`, a turned one `x == 0`; a save that already holds a side-on hearth loads unchanged). | Goldens unchanged. Slot 19 after a lamp move 1286 (was 262). The turned STRAW PILE keeps its pose. | 5.1 s32 |
| 2 | **Wave 3: SAVE NOW, the dream, promotions, live events.** Pause menu with six rows and an info block; the extension block in slots 38..47 (2.9.1); the source limit raised from 160,000 to 190,000 bytes with the user's sign-off (2.12). | Cart 182,124 bytes, 5,357 lines (after the x-ray fix and the review round 1 and 2 fixes of rows 3 to 5). Goldens c2aa980c, 6588bdb8, 9b2954aa unchanged. `entry_units` 29,140; `home` (console_run) avg 18,696 and peak 57,878 units per tick, bench.cjs avg 16,967 / peak 54,918 (Part 1 alone: 16,779 / 54,868). wasm EH compile 56.0 ms and hot swap 55.4 ms; wasm2js 164.7 ms and 151.2 ms (gates 100 and 350). Mean ms per tick 0.247 and 0.928, worst 9.3 ms (gates 1.0, 4.0 and 100). Headless test 995 checks; the web module builds run it under wasm EH (43 s for the whole build step) and wasm2js (160 s, limit 240 s). | 2.9, 2.9.1, 2.11, 2.12, 2.14, 4.G.9, 5.1 s26-s31, 6, 9 |
| 3 | **X-ray 3a: no flicker of Wick's see-through shape (sentinel probes).** The first fix compared pixel colours before and after the furniture was drawn; Wick's scarf and charm move with his bob and share colours with furniture, so every colour-compare variant either flickered (wave 2 and round 2) or held a stale shape (round 1). The final design compares no colours. Right after Wick is drawn (keepsakes and flame included) `wick_arm()` remembers six probe pixels (three on the head row, feet-8, 7 sitting, 6 asleep; three on the waist row, feet-4) and paints them with SPARK, the one colour no furniture sprite or palette remap draws (the stage 13 crop sparks aside). Furniture drawn later that reaches a probe paints over the SPARK; `wick_unarm()` then restores Wick's real pixel on every probe still SPARK and sets `w_hidden` when any probe was painted over. It keeps no state except a walking hold: a cover sets `w_hold` to `XRAY_HOLD` (6) and, while he walks (`w_p` non-zero or tiles left on his path, so a tile centre in the middle of a walk does not count as standing), the shape stays up at most 5 ticks after the cover ends (a gap of up to 5 ticks, 2 px at STEP 16 to 20, does not blink him; at STEP 24 a 2 px gap lasts 6 ticks and can still drop the shape for 1 tick); the hold is zeroed the moment he stands at the end of his path, so a shape never lingers after he stops. `wick_covered()`, `w_xs`, `w_ws`, `w_prev` and `w_as` are gone. Superseded by row 9 (the depth engine). | Sweep of 484 configs (22 kinds x 2 turns x 11 cells x 400 ticks): flickering configs 0 (wave 2: 5, round 1: 0, round 2: 6); configs hidden at the end 57 (wave 2: 54, round 1: 53, round 2: 55; the extras are the bench and the stargazer, which do cover him); latest first show 0 ticks (round 1: 41). Stale shape after he stops: 0 ticks in all four checks (day 7 at t4984, day 9 at t7480, day 4 and day 5 at t6506; round 1: 26, 10, 4, 4). Short interior runs of `w_hidden` (under 20 ticks) over 14 fixtures x 9,000 ticks: 15, all while walking (wave 2: 112, round 1: 67, round 2: 78; three more than with hold 4 only because some hidden runs now end 2 ticks later, past 18 ticks); runs of 1 to 3 ticks: 0 (round 2: 32). Review round 3 sweep (160 random layouts x 6,000 ticks, ground-truth twin): walking off-runs with at least 20% of Wick covered 15 -> 0, off-runs under 9 ticks at any cover 70 -> 44; the tail after he comes out grows from 3 to 5 ticks and hidden ticks rise 0.4%. F7 pins it (v1_day4_h9: up t6294, down t6313, and the shape stays up at the mid-path ticks t6282 and t6418..6422, tile centres at t6282 and t6418). F4 repro: `w_hidden` steady 1 behind the tall item, steady 0 in the open; v1_day4 ticks 3100..3720 go up once (t3112) and down once (t3702), where round 2 flipped 8 times (F6). Goldens c2aa980c, 6588bdb8, 9b2954aa unchanged; `home` avg 18,696 / peak 57,878 units (round 2: 18,035 / 57,216); cart 182,124 bytes. Frames are identical to the colour-compare cart on every tick where both agree on `w_hidden` (2,151 frames on 6 fixtures). Known limits: the stage 13 crop sparks can coincide with a waist probe mid-step and read as uncovered (Wick's pixel then overwrites that one furniture pixel; no effect seen in 160 random layouts and 6 ripe-crop tours), the hearth's SPARK pixel never reached a probe on foot (seats not checked); one probe is enough, so a 1 px furniture line (a stargazer leg, a crop stem) over a single probe turns a mostly visible Wick into the grey shape for as long as it stays there (a rule of 2 probes cuts these but leaves far more of his body covered with no shape, so it stays; revisit with the ghost polish); a 2 tick grey flash can show at the end of a step when the draw order pops (w_p 16 to 19); after an early B the result card still reads A: SLEEP TILL MORNING although the dream can be reopened at once (deferred); no fixture exercises the level 7 charm or dusk. | 2.3, 5.1 s32 |
| 4 | **Review round 1 (HOMEFIRE wave 3).** The dream opens only in LIVE (SELECT on the opening tick left the game frozen in DESIGN with `g_panel` 10); a B in the first second of play with nothing caught does not spend the night's dream (`dr_last` is set back one night); `dr_hop` is cleared when the round ends (Wick hung in the air on the result card); the prompt `A ON WICK: JOIN HIS DREAM` is hidden while the dream is open; night rain is STEEL, not SLATE; the sheep's head is STEEL; the refused side-on hearth says `BACK TO A WALL`. | Headless: new checks for the SELECT tick, the early and the late B, and `dr_hop`; the turned-COT frame at tick 3000 is now 1c6c9b10 (the night rain colour; was 64aef418); hot swap reads kept 192, added 35, reset 0 (three new globals `w_ws`, `w_prev`, `w_as`). Saves: the round 1 fixes change no save word (the cart before them and after give identical `--saves-out` for all 14 fixtures at 1,500 and 6,000 ticks). Against the wave 2 cart, v1_day4, v1_day2_localhost, v1_day6, v1_day4_h9, v1_day5_h10 and v1_day9_h15 are identical at 1,500 ticks; v1_day7_h22 (the dream stops the clock) and v1_day4_cot (need[4], RAIN) differ by design once played, and v1_day9_h15 differs at 6,000 ticks (the firefly gift); with no input every fixture round-trips unchanged. | 2.3, 4.2, 5.1 s29-s32 |
| 5 | **Review round 2 (HOMEFIRE wave 3).** A B in the first second of the dream (the slip that keeps the night) no longer clears `dr_play`; instead `dream_close()` sets `dr_deep` only when `dr_play != 0 && dr_last == dream_night()`, so the closing eyelids show DREAM OVER (they showed the intro card `A: START  B: LET HIM SLEEP`), the night runs at the normal sleep speed (`dr_deep` 0) and there is time to open the dream again; a late B then A keeps the fast dawn (`dr_deep` 1); a B on the intro card still shows the intro card on close. The x-ray no longer holds a stale shape after Wick stops (row 3). The hearth rule of row 1 stays. Not in this build: the armchair grey box (x-ray 3b) and the headboard art. | Headless 990 checks: F5 (day 7 save, hidden at t4983, shown from t4984 to t5009), F6 (the sweep's worst case, v1_day4 ticks 3100..3720: one rise, one fall), the early B check (DREAM OVER on the closing eyelids: `dr_ph` 5 with `dr_play` 1; under 30 game minutes in 50 ticks) and the late B then A check (`dr_deep` 1), and the hot swap reads kept 191, added 36 (the x-ray globals changed). Saves: `--saves-out` after 1,500 ticks equals the round 1 cart's for all 9 v1 fixtures. Goldens c2aa980c, 6588bdb8, 9b2954aa unchanged; `home` avg 18,692 / peak 57,874 units. | 2.3, 5.1 s29-s32 |
| 6 | **Iso furniture art: armchair, cot, quilt bed, bookshelf (2026-12-09).** The user reported the bookshelf's books not on the iso slope, the armchair's arms in the wrong places and the beds' headboards drawn over the head of the mattress. The four sprites are redrawn from 3D boxes (quarter-tile x and y, z in pixels, `P(x,y,z) = (8d + 2x - 2y, K_SH - 4(w+d) + x + y - z)`, back to front, each box painting its top, +y face and +x face): the bookshelf is a 2x1 box 20 px tall with three bays of books on its +y face, the shelf boards on that face's slope and a shaded side; the armchair has a back on the y=0 side, an arm on each x side and a seat at 4 px; the cot and the quilt bed have a thin headboard on the x0 edge with the mattress, pillow and blanket (the quilt in 2x2 quarter checks) in front of it. Same sizes and `K_SH`; flip-x still gives the turned item. | Cart 182,124 bytes (unchanged). Goldens c2aa980c, 6588bdb8, 9b2954aa unchanged (the `home` script has none of the four). F3 (turned COT asleep, t3000) 1c6c9b10 -> 9aaf6d7e, checked by eye: head on the pillow, headboard behind him. F6 (v1_day4 ticks 3100..3720) up3110 down3133 up3148 down3702: the old full-height slab of the QUILT BED hid Wick from t3133 to t3147, the new bed leaves him in view behind the low mattress (shortest stretch 15 ticks, no blink). Seat heights unchanged; Wick sits in the armchair and lies on both beds at the same `K_SEATY`. Headless 995 checks; check_console_web 92 on node 26 and 20. | 4.G.5, 5.1 s32 |
| 7 | **Sprite audit redraws (2026-12-09).** A three-lens audit of every HOMEFIRE sprite (iso geometry, in-room at native scale, mirror and light) with a completeness critic found three more flat front-view features and four small faults; each redraw was finalized, reviewed by a geometry and an in-room reviewer, repaired once and re-reviewed. HEARTH: the fire opening is a 2:1 parallelogram (column c runs rows 11+(c-1)//2 to 19+(c-1)//2, cols 3-12) on a 2-row EMBER/CINDER ember bed; the flame and its single SPARK pixel stay put. CRATE: a slatted box with a 2:1 AMBER lid outlined in CINDER, raised 1 px so it stands clear of the bench top in the starter room, FLAME planks on the lit face and EMBER on the shaded face with seams on the slope meeting in V's at the front corner (the lit face's seams are CINDER so the boards stay apart under the half and dark palettes). STOVE: the glow window is a parallelogram with GLOW bars on BLAZE. CANOPY: the far post stops above the pillow, which is one piece again. STARGAZER: a FOG mount post under the tube. BENCH: the lit face is EMBER, the shaded face CINDER. TUB: the rake and the glint run on the 2:1 axis. COT and QUILT BED: the headboard is 1 px lower so its 2-px apex sits in row 0 instead of being clipped. Sizes, K_SH, seats and the SPARK rule unchanged. Known look: in half light (HALF_MAP keeps AMBER) the crate lid stays bright at night; a BLAZE lid was tried and merges with the bench by day. | Cart 182,124 bytes (unchanged). Headless 999 checks: F3 (turned COT asleep, t3000) 9aaf6d7e -> 20cdf305 (the headboard and the crate and bench in the room); the straw check now compares the wave 3 frame with the wave 2 cart carrying the current sprite art (a helper copies every sprite body), so it still proves that only the message line differs; its frame 401fef80 -> fb03cb32; F6 unchanged. Goldens: homefire t1800 6588bdb8 -> 421b3331 and t3600 9b2954aa -> 717ee4b0 (the starter crate and bench; checked by eye, differences only inside their boxes); t600 c2aa980c and the LAST EMBER and HELLO rows unchanged. check_console_web 92 on node 26 and 20. | 4.G.5, 5.1 s32 |
| 8 | **The crate top at night (2026-12-09).** The half palette (HALF_MAP) keeps AMBER bright because AMBER is the cart's light colour (lamps, fire), so at dusk and on half-lit tiles at night the crate's AMBER top glowed over a dimmed front (FLAME -> EMBER). Four crate-only remaps were rendered on the user's room, the starter room and the lamp room by day, at dusk and at night; the user picked D: `draw_object` draws a crate on a half-lit tile (`g_pal == 1`) with `pal(AMBER, EMBER)` and restores it after the sprite, so the top matches the front; a dark tile already shows AMBER as EMBER. HALF_MAP, DARK_MAP and every other item are unchanged (the quilt, straw bed, canopy bedding, rugs, armchair cushion and tub also keep a bright AMBER surface at dusk; not changed, the user's call). Option B (AMBER -> CINDER when dark) lost the lid's outline; A (BLAZE) and C (FLAME) kept it bright. | Cart 182,483 bytes. Exactly the rendered option D on all three rooms at g_min 1100 and 1200 (fnv equal); against the previous cart the only change is the crate top, 36 px AMBER -> EMBER (user room and lamp room at 20:00, starter room at 18:20). Headless 1045 checks with no re-pin: no pinned frame shows a crate on a half-lit tile (F3, straw and the goldens unchanged). | 4.G.5 |
| 9 | **Depth engine for Wick (2026-12-09).** Wick moves off the furniture draw order onto the Ember Pocket depth natives with no visual change. In `draw_objects` every item stamps a depth tent (`zmode(1)`, no test, so furniture still draws in painter order): `ztent(tsx(x1, y1), 8 * (x1 + y1 + 2), 16, 16)` at its front corner, or the flat `zdepth(dz - 1)` for the item Wick sits or lies on. Wick is then drawn last with `zmode(3)` (write and FRONT test, ties pass) at `wick_dz()`: `8 * (w_tx + w_ty + 1)` plus the walking interpolation with the same `w_p` and `w_sp` as `wick_x()`, or the footprint centre of his seat. The six x-ray probes (same coordinates as before) read `zget(x, y) > dz`; `w_hold`, `XRAY_HOLD` and `w_hidden` keep their meaning, and the see-through silhouette and flame are drawn in mode 0 as before. `draw_wick(false)` measures his body alone with `zhidden()` into the new global `w_zh` (the shadow, keepsakes and flame are not counted). No `zclear` and no depth stamp or test when Wick is not drawn (only `zmode(0)`; the dream). `zmode(0)` runs at the top of `run_tick`, next to `camera(0, 0)` in both HUDs and on every exit of `draw_objects`. Retired: `calc_wslot`, `w_slot`, `w_skey` with its nine reset sites, `wick_arm`, `wick_unarm`, `w_pqx`, `w_pqy`, `w_pqc` and the SPARK sentinel trick with its crop and hearth false negatives; the x-ray comment is rewritten. Differential (scratch harness, 341 scenarios, 956,147 ticks per run, runs A and B: A with `XRAY_HOLD` 0 so the shape never draws, B as shipped; every tick compares the 160x144 frame (FNV-1a, 64-bit in the oracle runs), the shared globals byte by byte (225, and 226 in the oracle runs, which add `fl_n` and `fl_s`), 14 core values, audio events, return codes and the 64 save slots at the end). Old cart against new: run A 528 differing pixels in 29 scenarios, every one class (a), the SPARK false negatives the old cart had (a planter crop spark or the hearth's SPARK pixel drawn after Wick exactly on a probe: the old cart restored Wick's colour there and read him as uncovered, the new one shows the spark and counts him covered). Run B shows the silhouette frames that follow those ticks, plus scenario lay_010 (2,537 pixels over 269 ticks and 538 `w_hold`/`w_hidden` differences): a planter spark on probe (px + 2, wick_y - 4) that stays hidden under the pause overlay in run A, so the first harness's a-tick list missed it; checked on a debug copy of the new cart (the depth there is 70 against Wick's 52 and the pixel is SPARK). Class (b), the floor-nap lantern tie, never occurred. No difference in the shared globals, audio, return codes or save slots. The class rules were too loose (a b rule that accepts any pixel in one column hid a real depth-bias mutant), so the proof now compares the new cart with an oracle: the old cart plus two edits that remove only the false negative (every item drawn after Wick stamps depth 200 in mode 1, and a probe is restored only if its pixel is SPARK and its depth is not 200). New against the oracle: 0 differing ticks and 0 differing pixels in all 341 scenarios on both runs, with no classes at all, so the only visual difference from the old cart is the allowed (a) fix. Mutants of the new cart against the oracle are each flagged: Wick depth dz - 1 (26 scenarios, 10,283 ticks; 501 ticks in each of two floor-nap scenarios that the old b rule filed as clean), seat depth dz + 1 (225 scenarios), no walking interpolation (188) and dz + 4 (129), and the tent anchor without + 2 against the old cart (306 scenarios); the old cart with Wick one slot later or seated Wick drawn last are flagged too. Not covered: a floor nap below level 5 does not occur (every floor nap in the scenarios is at level 5 or more), the stool is never picked up or sat on in design mode, and the coal scenarios keep Wick on one tile each, so a tent anchor error of 8 units goes unseen there (16 units changes 399 of 29,117 coal ticks); the item on the lantern's right-back diagonal (tx + 1, ty - 1) was built in 6 scenarios with 0 differences but its tie never fired, so class (b) is unexercised rather than reproduced. | Cart 181,450 bytes (was 182,124). Headless 1,048 checks (was 1,045): every pinned value holds (F3 20cdf305, the straw frame fb03cb32, F6 up3110 down3133 up3148 down3702, F7 up 6294 / down 6313 with its mid-path checks, F4 and F5, goldens homefire c2aa980c / 421b3331 / 717ee4b0, last_ember 8720c103 / d54e71b9 / 02ffd5dc, hello 0a5150f3). Hot swap kept 191, added 36 -> kept 189, added 34 (`w_slot`, `w_skey` and `w_pq*` gone, `w_zh` added). New w_zh pins: F5 w_zh 9 at t4984 with w_hidden 0 (the feet behind the music box and the planter); F4 behind the tall item w_zh 27 (front pose) or 28 (use pose) on 183 of the 221 ticks from t480 (the other 38 ticks he is further behind it: 47, 42 or 35), F4 open room w_zh 0 on all 221. Units (`home`): entry 29,140 -> 29,134, avg 18,697 -> 19,041 (`zclear` alone adds about 1,447 per tick, measured by calling it twice per frame on a scratch build; retiring the SPARK probes, `calc_wslot` and `wick_arm`/`wick_unarm`, net of the new `ztent` and `zget` calls, saves about 1,100), peak 57,879 -> 57,620 (limit 500,000). Ms per tick, interleaved, min of 5 rounds base -> new on a machine under heavy load (load average above 100, so only the ratio is meaningful): wasm EH node 26.5 0.468 -> 0.475, wasm2js node 26.5 1.851 -> 1.904, wasm EH node 20.18 0.723 -> 0.663, wasm2js node 20.18 5.741 -> 5.984 (means 7.04 -> 6.69; the absolute node 20 wasm2js figure was inflated by the load, base included, so the 4.0 ms gate could not be read here). All four configs are within about -8.3% to +4.2% on a loaded machine and 0% to -6% on a quiet one (see below), so the plain `zclear` variant ships and the box variant is not used. Quiet machine (load average under 3), interleaved, min of 5 rounds, base -> new, ms per tick: wasm EH node 26.5 0.249 -> 0.241, wasm2js node 26.5 0.930 -> 0.895, wasm EH node 20.18 0.339 -> 0.325, wasm2js node 20.18 3.335 -> 3.151, so the node 20 wasm2js absolute 4.0 ms gate is measured and met (3.15). Both web modules rebuilt and their console tests pass; check_console_web 92 checks on node 26.5 and 20.18. **Rebased onto row 8** (the crate fix, which lands first): cart 181,809 bytes; headless 1,048 checks with every pin and golden above unchanged; units (`home`) entry 29,134, avg 19,196, peak 57,784. Reading the merged `draw_objects`: `draw_flats` ends with `lit_reset()`, so `g_pal` is 0 when items start, every item is drawn before Wick, and a crate on a dark or day tile never takes the remap. Proved too: the oracle was rebuilt from the crate-fixed cart with the same four edits, and the merged cart against it differs on 0 ticks in all 341 scenarios on both runs (strict, no classes). The scenarios exercise the crate fix: the pre-crate base against the crate-fixed base differs on 128,527 ticks in 101 scenarios (frame only). | 4.G.5, 5.1 s32 |
| 10 | **The see-through look: only the hidden part of Wick (2026-12-09).** On the depth engine of row 9 three looks were rendered for the user on the user's room (the day 4 cot save), the F6 walk past the canopy bed and the F5 and F7 walks, 18 frames with low, middle and high hidden pixel counts: V1 only the hidden part turns FOG with a VOID outline, V2 the whole body turns FOG (the look since wave 2), V3 the hidden part stays in colour with a FROST ring (it read as Wick standing in front, and the ring merged with his pale body). The user picked V1. The gate is unchanged (the six probes and the `w_hold` hold of row 9, so no grey feet behind low furniture and no 1 px edge sparkle as an ungated per-pixel shape would show), and so are `w_hidden`, `w_zh`, the shadow and the keepsakes; only the shape is drawn with the BEHIND depth test: `draw_objects` sets `zmode(4)` (no depth write) before `draw_wick(true)`, which draws the four VOID offset copies and the FOG body of `wick_silhouette` at his depth, then `zmode(0)` before the flame, which stays in colour on top as before. The outline shows only where it lies over the furniture in front of him. | Cart 182,028 bytes. The committed cart gives exactly the 18 rendered V1 frames (byte-equal PPMs). Headless 1,049 checks: a new F6 pin, the see-through frames at t3128 (feet behind the quilt bed) 7dee20b6 and at t3332 (most of him behind the canopy) abfce8cc, which reads 0f472a6f / bb3741e1 with V2 compiled in (checked: the pin fails on V2). Every other pin, flip string and golden is unchanged (no pinned frame showed the shape). Units (`home`): entry 29,134, avg 19,196 -> 19,203, peak 57,784 -> 57,791. Web modules rebuilt. | 4.G.5, 5.1 s32 |

Notes for a reader of the 5.1 sections:

- Day 4 is a RAIN day, so on the combined cart the turned-COT frame at tick 3000 is 9aaf6d7e with the iso cot and armchair of row 6 (1c6c9b10 before them; 64aef418 before night
  rain was drawn in STEEL; 5f558efb without the rain); the turned STRAW PILE frame differs from the wave 2 frame only on the message line, where the dream
  prompt `A ON WICK: JOIN HIS DREAM` waits (Wick is asleep on night 2 and no button was pressed).
- Editor rows of 2.14 measured in node on the 179,413-character cart (wave 3 before the x-ray fix; the cart is now 182,028 bytes): history record 0.0105 ms at 160,000
  characters, lexing 10.7 ms for the full file and 0.29 ms per incremental keystroke, symbol index 2.9 ms,
  suggestions 0.31 ms, find 0.09 ms literal and 0.31 ms regex. The rows that need a browser (`dev/ide_bench.html`:
  input to layout, render on a cart switch, the Docs rows) are re-run with the next deploy.

### 11.4 Revision log: wave 4 (2026-12-11)

Plan: `plan_HOMEFIRE_WAVE4.md`. The looks are P2 plump pillows, F2 soft-glow fireflies, S1 sheep and H2 an icon per game on the shared backdrop (B1).

| # | Change | Measured |
|---|---|---|
| 1 | **More furniture.** Floor caps 10/15/20/24, wall caps 3/5/7/9; wall items 6..11 in bits 9-17 of slots 8..13; `floor_cap()` and `wall_cap()` clamp a tuned cap to 24 and 12; `HF_VERSION` stays 1 (2.9, 2.10). | Compiled 32,655 ops and 19,488 literal bytes (was 32,626 and 19,488). The 14 older fixtures load the same house as the wave 3 cart and write slots 0..47 alike after a DESIGN round trip; a 24-item, 9-wall house round-trips and loads in the wave 3 and wave 2 carts as 20 and 6 (their next save drops the rest: slots 8..10 = 17, 66, 99, slots 34..37 = 0). Idle DESIGN on the full 8x8 house: 26,248 units per tick, peak 26,316 (limit 250,000). The goldens are unchanged. |
| 2 | **Dream rotation.** `dr_game`, `dr_lg` (slot 40 bits 26-27), `dr_bg` (slot 42), `DR_ORDER`, `DREAM_GAME_TICKS`; the stars round and its saves are as before (s29, s30 unchanged). | 32,888 ops. |
| 3 | **Pillow pile, fireflies, counting sheep** (ids 3, 2, 1; the table grew `[3, 0]`, `[3, 0, 2]`, then 12 nights). | 33,460, 34,147 and 34,826 ops; 19,559, 19,645 and 19,716 literal bytes. Scripted rounds (s39): pillows 11 points, fireflies 2, sheep 17. Review fixes: A is ignored while the front sheep is more than 24 px from the fence; the perfect leap is 2 to 8 px and the pillow snuggle within 3 px (the imprecise player had earned about half the beads of fireflies on these two nights); a missed pillow drifts away from the pile and falls behind it. s39 also catches 10 flies in a patched-source round and pins the 5-point bonus. A leaping sheep covers at least 36 px, so it clears the fence from the earliest 1-point spot; a missed pillow falls to the ground beside the pile before the lock starts. The voice gate (`audio_test.cjs --voices`, nights 2, 3 and 4 at 1, 2 and 4 ticks per drain) passes: no cart voice killed by a music start. |

Final cart: 34,860 code ops and 19,716 literal bytes against 45,000 and 40,000; the save block has slots 43..46 reserved and 48..62 free for remixes (15 slots). Headless (native): 2,054 checks, 0 failed; s40 runs on native only. Native cost, same harness, wave 3 cart to wave 4 cart: the goldens are unchanged; home average 19,215 to 19,216 units, peak 58,002 to 58,514, entry 29,339 to 30,191 (information; peak limit 250,000, entry limit 2,000,000). Compile on a heavily loaded machine (1-minute load 28 to 35, so information only), cold and hot swap, wave 3 cart to wave 4 cart: wasm EH node 20 164/172 to 177/189 ms, wasm2js node 20 307/291 to 328/311 ms, wasm EH node 26 65/67 to 68/65 ms, wasm2js node 26 171/170 to 177/181 ms; the changes run from -1.5 to +21 ms. s38 and s39 also run in the wasm builds and add about 45 s of CPU to the native run's 129 s; the wasm EH and wasm2js headless durations are measured at the landing rebuild against the 240 s budget of 5.1, and if either is over, s39 is trimmed first (DREAM_ON 0 on one night of 1500 ticks, the reload never-10 check at 600 ticks). At landing, the quiet re-run covers wasm2js node 20 and the wasm EH node 20 change gate of 20 ms (+13/+17 measured here). The page checks, the timing gates and the web module rebuild are run at landing; until the modules are rebuilt, `cart_files_test` and `check_console_web.sh` report the stale embed.

The wave 4 life run (`console_headless_test` section 40, native only): from `homefire_w4_full` at 15:00 on day 1, four game days (84,867 ticks, native): no trap, peak 162,979 units against the 400,000 limit; each day's DESIGN edits sell and re-buy a floor item and sell and re-buy a wall item picked from slots 2, 6, 8 and 0 (so items move between the two halves), the house stays at 24 floor items and 9 walls, and the four nights dream games 0, 2, 3 and 1 in the order DR_ORDER gives. `survive` and `starve` are unchanged.

### 11.5 Revision log: family F1 (2026-12-11)

Plan: `plan_HOMEFIRE_FAMILY.md` (11.1 and 12.2). One visiting neighbour, GLIM: an INVITE GLIM row on the door menu, a three hour visit, a panel with CHAT, SHARE SNACK and SIT BY LAMP, warmth in slot 43 (bits 0-6, and bit 25 for "visited today"), read back after a hot swap from the wave 4 cart. `HF_VERSION` stays 1, and every existing save loads and re-saves slots 0..47 as the wave 4 cart does.

Final cart: 36,641 code ops and 19,878 literal bytes (wave 4: 34,911 and 19,716), so F1 adds 1,730 ops against the 1,500-1,800 target of the family plan 11.1 (cap 2,000). 15 new globals. Native cost on the home run, wave 4 cart to this cart: the goldens are unchanged; entry 30,191 to 30,014, average 19,216 to 19,244 (mean +27.9 and median +28 units a tick, largest single tick +267 at tick 90), peak 58,514 to 58,514 (information). The 3,600-tick run never draws a `rnd()` for the family. Life run (section 40): peak 163,066 units against the 400,000 limit. Headless (native): 2,398 checks, 0 failed, with s41 (the visit) and s42 (the save rules). Compile time was not re-measured after the review fixes; it is measured at landing.

## State of the boxes (checked 2026-12-26)

38 boxes of this plan are done, although they were never ticked: Homefire ships since bb260d48 (console/carts/homefire.ember), console_headless sections, ide_logic_test, golden.txt. The boxes are one-time checks of groups G, E and H.
