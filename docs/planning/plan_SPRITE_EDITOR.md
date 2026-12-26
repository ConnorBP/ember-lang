# plan_SPRITE_EDITOR: a palette pixel editor for Ember Pocket sprites (it writes the sprite text for you)

Status: implementation spec, 2026-12-08, revised after independent review 1 (section 14 lists what changed and
why). Revised 2026-12-09 for phase 2: the edits of `sprite_editor_delta.md`
(section 14 lists them). Plan only: no code has been written into the repo. This document is
**the contract** for one implementation group **S** (sprite editor) and the integrator **I**. It builds on
`docs/planning/plan_RETRO_CONSOLE.md`, called **RC** below, and on `docs/planning/plan_CART2_LIFESIM.md`, called
**C2** below ("C2 2.13.3" means section 2.13.3 of that plan; plain numbers such as "2.4" mean sections of this
plan). Every RC and C2 rule stays in force unless a section here changes it; integration then edits RC and C2 to
match (7, step S2).

**The request** (the user, verbatim, sprite part): "Additionally, we should make a sprite editor for our consoles
pallete system so we no longer need to draw in text characters (it should be able to insert those for us)". The
same message asked for a procedural music kit; that is a separate plan (`plan_MUSIC_KIT.md`) and is out of scope
here.

Paths written `$SCRATCH/...` or `$SESSION_FIXKIT/...` are the author's local scratch folders, which are
not in the repository: set SCRATCH and SESSION_FIXKIT, or write the literal paths, before running a
block that uses them.

Repo root (`REPO/` below): the root of this repository
(branch `claude/wasm-retro-console`). **Commits:** S makes a small local commit as each S1 step passes its
gates (the user's standing rule); pushing asks the user first. Nobody runs `git stash`, `git reset --hard` or
`git clean`, or switches the shared worktree to another branch. **HARD RULE: never run `arch -x86_64` or any
x86_64 binary.** node 26.5.0 and 20.18.1 are under `$HOME/.nvm/versions/node/`; python runs with `-I`; macOS has
no `timeout` command. S never runs
`cmake`, `ninja` or a build script and never writes in a `build*` directory: this plan needs no module rebuild.

**Start condition (binding).** C2's group E and C2 integration have landed (true at `81ef31a`). The display build
has landed on the branch (natives 40, backlight, and 41, light, cherry-picked onto `81ef31a` and gated), so S1
starts on that text. Both edit `app.js`, `index.html`, `console.css` and `check_console_web.sh`. The music core
commit (plan_MUSIC_KIT M1) lands between S1.3 and S1.4 at a hand-over of the shared files
(`docs/planning/plan_PHASE2.md`).

**Scratch layout.** `SW = $SCRATCH/sprite_ed` (create it if missing).
S writes only there until wave S1. Shell variables do not survive between Bash calls: write literal paths.

**Evidence (read-only; it may vanish on a reboot, so nothing load-bearing lives only there).**
`$SCRATCH/musickit/sprite_probe/`: `scan.cjs` (layout survey of every
sprite block in a cart) and `proto.cjs <REPO> <module.js> <cart>...` (a prototype of the parser and serializer
of 2.3 and 2.1, the token block finder of 2.2, and a device-parity probe against a committed module). The
review's own scripts are in `.../musickit/review_sprite/`. The placement prototype of the revised 2.5 is in
`.../musickit/sprite_plan_r2/`: `okafter.cjs` (the line test), `fixtures.cjs <REPO> <module.js>` (one small cart
per statement shape, each insertion compiled) and `carts.cjs <REPO> <module.js> <step> <cart>...` (every accepted
line and every anchor of a cart, compiled).

**Measured while planning** (node 26 on a copy of the committed `web/console/ember_console.js`; loaded machine,
so treat ms as +-2x):

| What | Result |
|---|---|
| Sprite blocks in the carts | LAST EMBER 13 (8 sizes, 5 to 32 wide and 6 to 12 tall, from 5x6 to 32x10; ids are `S_*` consts 0-12; rows indented 8 spaces, closer line 4 spaces); HELLO 1 (6x6, id literal `0`, same layout); the repo `homefire.ember` placeholder 1 (5x5); the shipped `console/carts/homefire.ember` (58 blocks; statement indent 2, rows at column 0, closer line 4 spaces; its size and counts are in the paragraph below this table) |
| Layout | all 70 blocks: opener line ends at `r"""`, one row per line, one indent per block, lowercase, no spaces inside rows, closer line is whitespace + `"""` (the canonical layout of 2.1) |
| Round trip | prototype `serialize(parse(body))` is byte-identical on all 70 blocks; the reviewer's independent re-implementation agrees, and a one-pixel patch plus its inverse round-trips on all 70 |
| Device parity | prototype parser vs the module's `sprite()`: **370 of 370 bodies agree on both committed modules** (re-run on 2026-12-09 on the shipped carts: 377 of 377; all 70 cart blocks plus 300 seeded fuzz bodies with uppercase, tabs, spaces inside rows, CR LF, blank rows, ragged rows, a bad character, 33-wide and 33-tall art; 44 of them rejects, each with the identical log text). Pixels were compared one by one by drawing the sprite over `cls(0)` on one tick and `cls(15)` on the next. The reviewer's own parser, written from 2.3: **475 of 475 on both committed modules** (`ember_console.js` and `ember_console_js.js`; 70 cart bodies plus 405 fuzz and edge bodies, 60 rejects, all 7 device messages) |
| Token scan | `EP.Sym.scan` over the earlier 156 KB HOMEFIRE work cart (not re-run on the shipped cart): 3.5-5.5 ms; matching every `sprite(` call on top: 2.2-3.6 ms. Too slow for every caret move (C2 2.14 allows 0.2 ms), fine once per open |
| Symbol index | `EP.Sym.indexFor` plus `fnAt` after a one-character change: HOMEFIRE median 4.4-4.7 ms, p95 10-17 ms (loaded machine); LAST EMBER median 0.6 ms, p95 2.3 ms. So the index never runs on the caret path or the commit path (2.7, 3.6) |
| Placement (revised 2.5, prototype `okafter.cjs`) | every accepted line compiled with an 8x8 block inserted after it, plus every block anchor: LAST EMBER 409 lines + 13 anchors, HELLO 22 + 1, the repo HOMEFIRE placeholder 15 + 1, HOMEFIRE 2,526 + 58 (shipped cart, 2026-12-09): **0 failures** (wasm EH module; LAST EMBER and HELLO also 0 on the JS module). 42 shape fixtures (each base cart compiles): all 19 insertions that fail to compile are refused, 14 are accepted and compile, and 9 refused insertions would have compiled (deliberately conservative). The line test runs over all 5,343 HOMEFIRE lines in 24 ms |
| Wave 0 tests (2026-12-09) | 479 pure and module checks, 319 UI checks; PASS at HEAD and on the display build |
| New-form open on HOMEFIRE (loaded machine) | p95 27, 44 and 61 ms in three runs (medians 7-13 ms); `describe` p95 4.6-19.5 ms; re-measured on a quiet machine in S1.5 |
| Literal cap | `src/thin_lower.cpp` (F78): a function fails when its summed literal buffers exceed `MAX_STR_DECRYPT_BYTES` = 32,768 (the test is `>`, so exactly 32,768 compiles). Reviewer: 32,767 bytes of raw sprite bodies compiled, 32,777 failed, and the reported total equals the summed body lengths |

**HOMEFIRE.** The cart is `console/carts/homefire.ember` at `81ef31a`: **182,028 bytes (under the 190,000-byte limit
CART2 2.12 had then; it now budgets compiled size), 5,343 lines (`awk 'END{print NR}'`; the file ends in LF), 58 sprite blocks**, all canonical and
round-tripping. Re-measured on 2026-12-09: device parity 377 of 377 bodies on both modules (every shipped cart
block plus the 300 fuzz bodies); placement 2,526 lines accepted, 2,818 refused, 58 of 58 anchors, 0 compile
failures. The token-scan and symbol-index timings were not re-run.

---

## 0. Contents

1. Overview: what ships, architecture, originality and private-source rules, decisions
2. Pinned interfaces: the sprite text and the canonical layout, block recognition, the parser, write-back, new
   sprites, the `EP.Sprite` engine, the hook part and `EP.SpriteUI`, deltas to C2's interfaces, keys, DOM and CSS
3. Behaviour: opening and closing, layout, tools, canvas, palette, undo and live reload, touch, accessibility, XSS,
   errors and edge cases
4. Performance budgets
5. Files and ownership
6. Test plan
7. Sequencing and waves
8. Risks and mitigations
9. Pre-decided contingencies and cut order
10. Done when
11. Later: the sprite sheet view and other follow-ups
12. Research notes (sources and licences)
13. Decisions for the user
14. Review notes (review 1: what changed, what was rejected and why)

---

## 1. Overview

### 1.1 What ships

- **A pixel editor panel** in the Ember Pocket page (`web/console/`). Put the caret anywhere in a
  `sprite(r"""...""", id);` call, then click the **Edit pixels** chip that appears beside the art, press
  **Alt+P**, or press the toolbar's **Sprite** button. The panel shows the sprite on a zoomable canvas with the
  console's 16 colours plus *clear*. Drawing tools: pencil, eraser, fill, line, rectangle and colour picker; flip,
  rotate and shift; mirror drawing, a grid, zoom, and 1x and 4x previews.
- **The text stays the only truth.** Each finished operation (a stroke, a fill, a flip) rewrites that sprite's
  rows in the cart source as **one** editor undo step. The rows are lowercase hex digits and `.`, laid out in
  the block's own layout. The normal 450 ms compile then hot-swaps the cart, `@on_reload` redefines the sprite,
  and the console screen shows the new art. No pixel data is kept anywhere but in the source.
- **New sprite.** The same button, or **New** in the panel, inserts a fresh block for you. You choose its size,
  id, fill and where it goes (by default with the cart's other sprites, so it is redefined on every hot swap).
  The editor offers only spots where a token-level test says the inserted call compiles (2.5). It writes the
  code and then opens the new sprite.
- **Phones.** A full-screen sheet with 44 px targets. One finger draws, two fingers pan and zoom, and a long
  press picks a colour.
- **Keyboard and screen readers.** A keyboard cursor, single-key tools active only while the canvas has focus,
  and a live readout. The hex text in the editor remains the accessible form of the art.
- **Docs.** A "Drawing sprites with the pixel editor" part in the creator guide, and the new keys in Docs >
  Keys.

There are no new natives, no core or interpreter change, no module rebuild, no cart change and no workflow
change. The music natives of plan_MUSIC_KIT land between S1.3 and S1.4 in their own commit; they do not touch
any sprite file.

### 1.2 Architecture

```
 web/console/
 +---------------------------------------------------------------------------------------------+
 | index.html   + <script src="ide_sprite.js"> (last ide_*.js tag), toolbar #btnSprite, Keys rows  |
 | console.css  + .editor-wrap position, .ide-spr-chip, .ide-spr* panel, phone sheet rules        |
 | app.js       + EP.IDE.attach opts: palette(), status(), compileNow(), loadSpriteUI()           |
 |              + loadScript('ide_sprite_ui.js') (lazy, memoised)                                  |
 | ide_history.js + h.peek(redo)    editor.js + ext.peek(redo); kinds 'sprite', 'sprite-new'       |
 |                                                                                               |
 | ide_sprite.js     (eager, small)  EP.Sprite: pure engine (find, parse, serialize, write-back,  |
 |                                   new-block placement, grid ops)                              |
 |                                   + part 'sprite': caret check, Edit pixels chip, Alt+P,      |
 |                                   #btnSprite, lazy load, open()                               |
 | ide_sprite_ui.js  (lazy)          EP.SpriteUI: the panel (canvas, tools, palette, previews,   |
 |                                   New form), touch and keyboard, write-back through ext.apply |
 +---------------------------------------------------------------------------------------------+
   ext.apply(bodyStart, bodyEnd, rows, open, open, 'sprite')   -> one history step
   -> cb.onChange -> 450 ms -> ec_load hot swap -> @on_reload -> sprite() -> the screen shows it
   (New: ext.apply(at, at, blockText, end, end, 'sprite-new'), caret after the inserted ';')
 console/tests/ide_sprite_test.cjs (pure) + module parity and placement-compile checks (standalone files)
 docs/guide/40-console/00-ember-pocket.md + the pixel editor part; web/console/ide_docs_data.js regenerated
```

### 1.3 Originality and the private-source rule

- The editor is generic and ours: called "sprite editor" or "pixel editor", with the chip text "Edit pixels"
  and our own layout, labels and keys. No name, logo, palette, UI or wording of a commercial console, fantasy
  console or game appears in any file this plan creates or changes. Other tools are named only in this plan's
  research notes (12), each with a URL and licence. Ideas only: no code, art or palettes are copied from any
  source.
- C2 1.4 stays binding. The user's private editor product is not needed here, is not consulted, and its name is
  never written into any file, commit or PR text. S and I run C2 1.4's two grep checks by hand (the name comes
  from the task prompt) over the files of section 5 before calling their work done.
- RC 1.3 stays binding for the shell (it names the console marks that must not appear).

### 1.4 Decisions (one line of why each)

| Topic | Decision | Why |
|---|---|---|
| Source of truth | the cart text; the panel's grid is always re-derived from it (on open, after every edit event) | one truth means undo, drafts, Revert, Copy code and hot swap all keep working unchanged |
| When to write | after each finished operation (pointer up, key apply), never during a drag | live reload of the console screen, and one undo step per stroke |
| Undo | the editor's history (C2 F2), not a second pixel stack; the panel's Undo/Redo act only on this sprite's own `sprite` steps (2.8, `ext.peek`) | two stacks would diverge from the text; a panel undo must never silently undo hidden code edits |
| Text written | the canonical layout of 2.1, keeping the block's own row indent and closer indent | byte-identical round trip on every shipped block; HOMEFIRE's column-0 rows (kept small for its 40,000-literal-byte budget (CART2 2.12)) are not re-indented |
| Non-canonical blocks | opened normally; rewritten to the canonical layout only on the first real change, with a status note | never changes text the user did not change |
| Block recognition | a token-level match of `sprite ( r"""..." , id )` through `EP.Sym.scan`, located by the lexer's line states over a window of about one block (2.2), memoised per text version | the lexer marks sprite bodies by content only and never checks for `sprite(`; a whole-file scan per caret move costs 3-5 ms on HOMEFIRE |
| Symbol index | never on the caret path or the commit path. It is built once per open, after the first paint, and again at idle only after edits that are not the panel's own (2.7, 3.6) | `indexFor` costs 4-5 ms median and up to 17 ms p95 on HOMEFIRE |
| Opening | the caret in a block shows a chip; the chip, Alt+P or the toolbar button opens it; no auto-open | an auto-opening panel would cover the code while people type rows by hand |
| Files | eager `ide_sprite.js` (engine + hook part, about 41 KB) and lazy `ide_sprite_ui.js` (the panel, about 60 KB) | `EP.IDE.attach` runs once at boot, so the part must be eager; the heavy UI loads on first use (C2 2.14 boot rule); parse and register measured 0.05 ms median in node (V8 compiles function bodies lazily), inside the 2 ms boot budget |
| Palette | colours from `ec_palette_rgba()` through an `opts.palette()` getter, falling back to the `.pal-N` CSS classes; names from app.js's `PALETTE_NAMES` | no ninth copy of the hex table; the getter works although the module loads after `EP.IDE.attach` |
| Transparency | `.` is clear (stored 255); `0` is opaque VOID; the picker has 16 colours plus clear | RC 2.6 (one research note suggested index 0 as transparent; that is wrong for this console) |
| Compile | unchanged 450 ms debounce; no `holdCompile` during strokes | a no-op stroke under a hold would cancel the previous stroke's scheduled compile and never reschedule it (C2 2.13.3 hold semantics) |
| Desktop layout | the panel covers the editor box only; the console stays visible beside it | you see the hot-swapped art on the real screen while you draw |
| Phone layout (< 600 px) | a full-screen sheet above the phone strip | a 375 px stacked page leaves about 200 px for a canvas otherwise |
| New sprite ids | numeric literal, the lowest id 0..63 not used by a resolvable `sprite()` call | simple and always valid; naming a const is a text edit the creator can make |
| New sprite placement | a choice in the form: "after this sprite", "with the other sprites" (the default when the cart has sprites) or "at the caret". Each spot must pass the compile-safe line test of 2.5, and the form warns when the target function does not run from `@on_reload` | the user asked for simple integration, so the default spot is the one that hot-swaps. The token-level test refuses every statement shape that was measured to break the compile |
| Keys | single-key tools only while the canvas has focus; Alt+P opens from the code; panel combos reuse the editor's meanings (Ctrl/Cmd+Z, Ctrl/Cmd+S, Esc) | no clash with C2 2.13.4, RC 4.B.6 game keys or browser keys; WCAG 2.1.4 |

---

## 2. Pinned interfaces

### 2.1 The sprite text (RC 2.6) and the canonical layout

A **sprite block** is a call `sprite(r"""BODY""", ID)` (2.2). **BODY** is the text between `r"""` and the closing
`"""`; the device parses it as RC 2.6 says, and the parser of 2.3 mirrors it exactly.

BODY is **canonical** when it is exactly

```
"\n" + I + P1 + "\n" + I + P2 + "\n" + ... + I + Ph + "\n" + C
```

where `I` (the row indent) is zero or more spaces and tabs and is identical for every row; each `Pk` is 1..32
characters from `0123456789abcdef.` (lowercase, no spaces), all of the same length `w`; `1 <= h <= 32`; and `C`
(the closer indent) is zero or more spaces and tabs. As a check:
`/^\n((?:[ \t]*[0-9a-f.]+\n)+)([ \t]*)$/` plus the "same `I`" and "same width" tests.

`serialize(g, I, C)` writes exactly that text from a grid `g = {w, h, px}`: pixel value 255 -> `.`, 0..15 ->
`v.toString(16)` (lowercase). **Round-trip invariant:** for every canonical BODY,
`serialize(parse(BODY), parse(BODY).indent, parse(BODY).closer) === BODY`.

A **non-canonical** BODY is any body the device accepts that is not canonical: for example rows on the opener line,
a one-line sprite, uppercase digits, spaces inside rows, CR characters, blank rows, mixed indents. It opens
normally. The first write that changes a pixel replaces it with the canonical layout using
`I = <leading whitespace of the line holding the word sprite> + "    "` and `C = <that leading whitespace>`, and
the panel status says `reformatted sprite <id> to one row per line`. Opening and closing it without a change
writes nothing.

New blocks (2.5) use the canonical layout. They copy `I` and `C` from the neighbouring block when it is
canonical. Otherwise they use `I = <statement indent> + "    "` and `C = <statement indent>` (LAST EMBER's and
HELLO's style), or `I = ""` when every canonical block in the cart has column-0 rows (HOMEFIRE's style).

**Rule for shipped carts.** Every sprite block in `console/carts/*.ember` must be canonical; the 6.1 item 1
gate fails otherwise. In plain words for cart authors: `r"""` ends the opener line; one row per line, with no
blank lines between rows; every row has the same indent and the same width; rows hold only `0-9`, lowercase
`a-f` and `.`, with no spaces inside; the file has LF line endings; and the closing `"""` sits on its own line
after only spaces or tabs. The editor still opens any body the device accepts; only the shipped carts are
gated. I writes this rule into RC 2.6 and C2 4.G.6 at S2 (2.8), and the guide part states it (5).

### 2.2 Recognising a sprite block

**Grammar** (over `EP.Sym.scan` tokens, so comments are skipped and strings are single tokens):

```
block := ID("sprite") "(" RAW "," EXPR ")"
```

- `ID("sprite")` is an `id` token with text `sprite` that is not preceded by a `.` token. Method sugar is not a
  block.
- `RAW` is a `str` token whose text starts with `r"""`, ends with `"""` and is at least 7 characters long, so it
  is terminated. A plain `"..."` first argument is not a block: carts use raw strings (RC 2.6), and the RC 4.B.8
  hint tells people to.
- `EXPR` is one or more tokens up to the `)` that closes the call at depth 0.

**Block record:**
`{ call: [s, e], open, body: [bs, be], idText, idRange: [s, e], line }`, where:

- `call` runs from the `s` of `sprite` to just after the closing `)`;
- `open` is the offset of `r"""`;
- `bs = open + 4`, and `be` is the offset of the closing `"""`;
- `idText` is the source text of `EXPR`;
- `line` is the 1-based line of `sprite`.

**`findAt(text, off, hl)`** returns the block whose `call` range contains `off` (`s <= off <= e`), or null.
`hl` is the editor's highlighter, current for `text` (`ext.lex` after `ext.flush()`); node tests pass a fresh
`EP.Lex.Highlighter` updated with `text`.

**Coverage (pinned):** `findAt` finds a block for every offset of its `call` range that lies on a line from the
line holding `sprite` through the line holding the closing `"""`. An offset on a later line of the same call
returns null; for example, an id written on its own line after `""",`. On those lines the chip does not show;
the toolbar button and Alt+P then open the New form, and moving the caret up one line finds the block. No
shipped cart uses that layout. Steps:

1. **Fast reject.** Let `L` be the line of `off`. When `hl.stIn[L]` is 0, return null unless line `L` matches
   `/\bsprite\s*\(/` or contains `"""`. (`load_sprites();`, `fn load_sprites() {` and `card_sprite(` do not
   match.)
2. **Opener line `O`.** If `hl.stIn[L]` is 2 or 3, walk up while `stIn` is 2 or 3; `O` is the first line above
   with `stIn` 0. Otherwise `O = L`. If `stIn[O] !== 0`, return null.
3. **Window.**
   - Let `R = text.indexOf('r"""', <start of line O>)`. Return null when `R < 0` or `R` lies more than 2 lines
     below `O`. A `sprite(` mentioned in a comment, far from any raw string, never builds a large window.
   - Let `Z = text.indexOf('"""', R + 4)`; return null when `Z < 0`.
   - When the line holding `Z` also holds another `r"""` after `Z + 3` (a closer that shares its line with the
     next block's opener), extend the window to that block's closer the same way. Repeat while this holds.
   - The window starts at the first line from `max(0, O - 2)` whose `stIn` is 0, so it starts in code. It ends
     2 lines after the line of the last closer found, and is capped at 12,288 characters.
4. Tokenize the window with `EP.Sym.scan`, match the grammar, and return the block that contains `off`, with
   offsets shifted to the whole text.

The cost is bounded by the size of one or two blocks, not of the cart. **The hook memoises** the last result as
`{ version: ext.version, block }`. A caret move at the same `ext.version` whose offset is inside that block's
covered lines reuses it without calling `findAt`.

**`scanAll(text, toks)`** returns every block in file order. It matches the grammar over `toks` when given, which
is normally `idx.toks` from an index the caller already built, so the text is not scanned twice. Otherwise it
runs `EP.Sym.scan(text)` once. It runs only on demand: describing the open block (2.7, after the first paint),
opening the New form, the used-ids check and the later sheet view. It never runs per keystroke, per caret move
or per commit.

**`resolveId(block, idx)`** works with `idx = EP.Sym.indexFor(text)`. `idx.byName` is a `Map`: use
`idx.byName.get(name)`. A const's `value` is its initializer text cut to 60 characters by `short()`; a numeric
literal is far shorter, so the cut never matters here.

| `idText` (trimmed) | Result |
|---|---|
| a decimal or `0x` hex literal | that number |
| an identifier that `idx.byName` maps to a `const` whose value text is such a literal | that number, with `name` = the identifier |
| anything else | `id = -1` (unknown); shown as the source text |

An id outside 0..63 is flagged with the device's own message: `sprite: id 64 out of range 0..63`.

### 2.3 Parse (mirrors `n_sprite` in `console/core/console_device.cpp`)

`parse(body) -> { ok: true, w, h, px, canon, indent, closer } | { ok: false, msg }`

- `px` is a `Uint8Array(w * h)` of values 0..15, or 255 for clear.
- `canon`, `indent` and `closer` follow 2.1. When `canon` is false, `indent` and `closer` are `''` and unused.

The parser follows the device's order, byte by byte over the UTF-8 encoding:

1. Length check: a UTF-8 length of 0 gives `empty`; over 8,192 gives
   `source too large (max 8192 bytes)`. Count the UTF-8 bytes by hand: the node test's `vm` context has no
   `TextEncoder`.
2. LF or CR ends a row. A row with 0 pixels is skipped; otherwise the first row sets the width, and a later row of
   another width gives `row <n> has <x> px, expected <w>`.
3. Space and tab are skipped.
4. `0-9 a-f A-F` give a value; `.` gives 255. Any other byte gives `bad char '<c>' (use 0-9 a-f or .)` for
   printable bytes 32..126, or `bad byte 0x<hh> (use 0-9 a-f or .)` for other bytes, where `<hh>` is two lowercase
   hex digits of the first UTF-8 byte.
5. Before storing a pixel, the 33rd pixel of a row gives `row <n> is wider than 32 px`, and a 33rd row gives
   `taller than 32 rows`.
6. At the end the last row is closed; no rows at all gives `empty`.

`<n>` is the 1-based count of non-empty rows, exactly as the device prints it. The device logs these messages
as `sprite <id>: <msg>`.

### 2.4 Write-back (the only way the panel changes text)

After each **finished operation** (2.6 and 3.3: a stroke at pointer up, a fill, a line, a rectangle, a flip,
rotate, shift, resize or clear, or a keyboard apply), the panel compares its grid with `parse(current body)`:

1. Equal: write nothing. A current body that does not parse is never equal (the Pad rows repair, 2.6).
2. Different: `newBody = serialize(g, I, C)`, with `I`, `C` from the block when canonical, or from the re-layout
   rule of 2.1 when not.
3. Pre-checks, which refuse the write and restore the grid from the text:
   - the UTF-8 length of `newBody` must be at most 8,192 (`the sprite text would pass 8,192 bytes`);
   - the cart, after the change, must be at most 1,048,576 UTF-8 bytes (RC 2.1, `the cart would pass 1,048,576 bytes`).
4. Warnings, which do not refuse (the compiler is the authority and the last good build keeps running).
   - **The rule** (`src/thin_lower.cpp`, F78). Each string literal that a function uses as a slice gets a stack
     buffer of its content bytes: quotes excluded, the leading newline and row indents of a sprite body
     included. A function fails when the sum is **greater than** `MAX_STR_DECRYPT_BYTES` = 32,768, so exactly
     32,768 compiles. The device logs a `lower` record whose text contains
     `cannot lower <fn>: IR lowering: string literals in this function need <n> bytes of stack decrypt buffers (limit 32768)`.
     Sprite bodies are always counted, because `sprite()` takes `u8[]`.
   - **The count.** It comes from the panel's cached description of the block (`info.lit`, 2.7), never from a new
     index: `litBytes` (2.6) at open, then adjusted by the exact body-length delta on each of the panel's own
     writes (3.6). While `info` is stale (a foreign edit since the last describe), this step is skipped; the idle
     describe that follows runs the same check and shows the same status.
   - At 28,000 bytes or more (the C2 2.12 rule for HOMEFIRE) the status says
     `<fn> holds <n> bytes of string literals (keep under 28,000)`.
   - Above 32,768 the status says
     `<fn> will not compile: its string literals need <n> bytes (limit 32,768); move some sprites into another function`.
   - `n` is exact for a function whose literals are all slice literals without escape sequences, which covers
     every sprite-loading function in the carts. Otherwise it is an upper bound: an escape decodes shorter, and a
     literal converted straight to a `string` handle gets no buffer. The second message can therefore be early
     for a function that mixes sprites with `string` literals; the compile result is authoritative.
5. The write is **one** call: `ext.apply(bs, be, newBody, open, open, 'sprite')`, with `[bs, be)` = the block's
   `body` (2.2). It replaces exactly the body, and the caret is put on the `r"""` so it stays inside the call.
   The history diff trims the unchanged prefix and suffix, so a one-pixel stroke stores one character each way.
   The inserted text holds no `(` or `,`, so the assist part does not arm its signature card (C2 4.E.6).
6. The panel sets a `writing` flag around the call. Its own `edit` handler (3.6) then treats the edit as its own:
   it shifts the block's extents and `info` by the body-length delta and does no other work.

The panel never writes during a drag, never while the editor is read-only (`ext.ta.readOnly`; `apply()` would
ignore it anyway), and never through `setRangeText`, `execCommand` or `insertAtCaret`.

### 2.5 New sprite

**Form** (inside the panel; see 3.2). Each time the form opens, it is built from one `idx = EP.Sym.indexFor(text)`,
one `scanAll(text, idx.toks)` and one reachability walk (below). Nothing re-indexes while the form is open.

- W and H: number inputs 1..32, with preset buttons 8x8, 16x16, 32x32 and "same as this sprite". While either is
  not a whole number in 1..32, Create is disabled with the note `W and H must be whole numbers from 1 to 32`.
- Id: a number input 0..63. It defaults to the lowest id with no resolvable `sprite()` call in `scanAll`.
  - When the typed id is in use, a note says
    `id <n> is already defined at line <l> (<name>); the later sprite() call wins`. Paging is allowed, so this
    does not block Create.
  - When all 64 ids are in use, the field starts empty, with the note `all 64 sprite ids are used`.
  - While the field is empty or not a whole number in 0..63, Create is disabled with the note
    `pick a sprite id from 0 to 63` (after the `all 64 sprite ids are used` note when that one shows).
- Fill: clear (the default) or one of the 16 colours.
- **Where**: a radio group (`role="radiogroup"`, `aria-label="Where to insert"`) with the available placement
  options below. Each option reads `<label> - after line <l> in fn <name>`. Unavailable options are not shown.
- Notes for the selected option. They never disable Create.
  - When the target fn carries `@on_tick`:
    `<fn> runs every frame (@on_tick), so the sprite would be parsed 60 times a second; choose "with the other sprites" or move the call into your sprite loader`.
  - When the target fn is not reached from an `@on_reload` function (reachability, below):
    `<fn> does not run from @on_reload, so changes to this sprite show only after Reset`. When the cart has no
    `@on_reload` function at all: `this cart has no @on_reload function, so sprite changes show only after Reset`.
  - The literal warnings of 2.4 step 4 for the target fn, counted with the new body included.
- Create and Cancel. Cancel closes the form; when no sprite was open behind it (the panel opened straight on
  the form), the panel closes too. Create is the form's only submit button; every other button in the form
  (Cancel, the presets) is `type="button"`. Enter in a number input submits the form the browser's way, and Esc
  acts as Cancel (2.9).

**Placement options.** `insertPlan` (2.6) computes every option. The default is the first available option in
the order of the table, unless the caller forces one with `opts.where` (tests and the gate of 6.2 item 2 do).

| Option (`where`) | Label | Available when | Anchor line `A` |
|---|---|---|---|
| `after` | after this sprite | New was pressed in the panel while a block is open, and that block is an anchor block (below) | the line holding the `;` that ends that call |
| `with` | with the other sprites | the cart has at least one anchor block | the anchor line of the last anchor block in the function holding the most blocks (on a tie, the later function) |
| `caret` | at the caret | the code caret's line `L` passes `okAfter(L)` | `L` |

When no option is available, Create is disabled with
`Put the caret on a line inside a function (one that @entry and @on_reload both call), then try again.`

An **anchor block** is a block whose call is a whole statement:

- the token after the call's `)` is `;`;
- `clauseHead` of that `;` (below) is the `sprite` token itself;
- the line holding the `;` passes `okAfter`, and that `;` is the last token on its line.

`return sprite(...);`, `let ok = sprite(...);` and a call followed by more code on its line are not anchor
blocks.

**`okAfter(L)`** tests that inserting whole lines after line `L` keeps the cart compiling. It works over the token
list `toks` (`idx.toks`, from `EP.Sym.scan`) and the highlighter. All of these must hold:

1. Let `E` be the offset of the end of line `L` (its `\n`, or the end of the text). `f = EP.Sym.fnAt(idx, E)`
   is a function, and its body's closing `}` (at `f.body[1] - 1`) lies after `E`. So the `fn ... {` line
   itself qualifies, and the line of the closing `}` does not.
2. The lexer state after line `L` is code: `hl.stIn[L + 1] === 0`, or `hl.stEnd === 0` for the last line.
3. `T`, the last token with `T.e <= E`, is the punctuation `;`, `{` or `}`. Comments are not tokens, so a line
   with a trailing comment, a comment-only line or a blank line is judged by the code before it.
4. The token after `T`, if any, is not `else` or `catch`.
5. The test by the kind of `T` passes, where `B` is the innermost unmatched `{` before the statement. `B` is
   found by walking back over balanced `()`, `[]` and `{}`. Meeting an unmatched `(` or `[` first means `T` is
   inside an argument list or a `for` header: refuse.
   - **`;`**:
     - Refuse when `clauseHead(T)` is `return`, `break`, `continue` or `throw`. Sema rejects code after a jump
       in the same block, and a switch case must end with its jump.
     - `clauseHead(B)` must be a statement-block head: `fn`, `if`, `else`, `while`, `for`, `do`, `try`, `catch`,
       `switch`, or a bare `{`. So a `match` arm, a struct literal and a lambda body are refused.
   - **`{`**: `clauseHead(T)` must be `fn`, `if`, `else`, `while`, `for`, `do`, `try`, `catch`, or a bare `{`
     (a `case` block included).
     - `switch` and `match` are refused, because their bodies start with `case` or a pattern.
     - Any other head is refused, for example `let p = P {` or a lambda.
   - **`}`**: let `M` be the `{` matching `T`. `clauseHead(M)` must be `if`, `while`, `for`, `switch` or
     `match`, and the `B` rule of `;` applies too.
     - `else`, `catch`, bare blocks and `case` blocks are refused. Sema treats an if/else whose branches all
       jump, a try/catch whose two parts both jump, and a block that jumps as a jump themselves.
     - `try` and `do` are refused, because a `catch` or `while` tail follows.

The test is deliberately conservative. It refuses some lines that would compile, such as an `else` close whose
branches do not jump or a `break` at the end of a loop body. It never accepted a line whose insertion failed in
the prototype (see the measured table).

**`clauseHead(j)`** takes the index `j` of a `;` or `{` token and returns `{ H, S }` (the head text and the index
of the statement's first token), or *bad*:

1. Walk back from `j - 1`, counting `)` and `]` up and `(` and `[` down. An unmatched `(` or `[` returns *bad*.
2. At depth 0, stop at `;` or `{`.
3. At a `}` at depth 0, compute `clauseHead` of its matching `{`.
   - If that head is a block head (`fn if else while for do try catch switch match struct enum namespace` or a
     bare `{`), stop: a block statement or a declaration ends there.
   - Otherwise the braces belong to this statement's expression (`P { x: 1 }`, a lambda). Jump to before that
     `{` and keep walking.
4. The statement starts at the token after the stop, or at token 0. Skip `ann` tokens (`@on_tick`). Skip a
   `case <expr> :` or `default :` label, up to its first `:` at depth 0 (`::` is its own token).
5. If that reaches `j`, `H` is `j`'s own text: `{` is a bare or `case` block, `;` an empty statement. Otherwise
   `H` is the text of the first token, and `S` is its index.

**Indent `ind`**: the leading whitespace of the line holding `S`. When `T` is `{`, take the leading whitespace of
the next non-blank line if it is longer; otherwise add 4 spaces to `ind`. For `after` and `with`, `S` is the
`sprite` token, so `ind` is the call's own indent.

**Layout of the new block** (`I` and `C` as in 2.1):

- For `after` and `with`, copy `I` and `C` from the anchor block when it is canonical.
- Otherwise use `I = ind + "    "` and `C = ind`, or `I = ""` when every canonical block in the cart has
  `I = ""`.

In HOMEFIRE that gives `  sprite(r"""` / rows at column 0 / `    """, <id>);`, the same as its neighbours.

**The insertion** goes at the start of the line after `A` (or after a `"\n"` when `A` is the last line and has
no newline):

```
<ind>sprite(r"""
<I><row 1>
...
<I><row h>
<C>""", <id>);
```

- **First** the pre-checks of 2.4 apply (body at most 8,192 bytes, cart at most 1,048,576 bytes). A failed
  pre-check refuses Create with its message, and nothing is written.
- **The write** is one `ext.apply(at, at, text, end, end, 'sprite-new')`, where `end` is the offset just after
  the inserted `;`. The textarea caret goes after the `;`, outside the call. The assist part arms its signature
  card on any edit whose inserted text holds `(` or `,`. Its next caret update finds no call at the caret and
  disarms it, so no `sprite()` card shows behind the panel. `ide_assist.js` is not changed.
- **Then** `ext.flush()` and `findAt(text, at + ind.length, ext.lex)`, and the panel opens on the new block.
  `info` comes from the form (id, fn, line, and `lit` plus the new body length), so no second index is built.
- **Undo.** `sprite-new` is a single-step kind distinct from `sprite`, so it never enables the panel's Undo
  (3.6). The toolbar Undo, or Ctrl/Cmd+Z in the code, removes the new sprite; the panel then closes with
  `'gone'`. After Create, the panel status says `sprite <id> added at line <l>; Undo in the code removes it`.
- **Docs.** The guide and the form's notes say that new art shows after a hot swap only if its function runs
  from `@on_reload` (RC 2.6, RC 2.13). The carts follow that rule, and HOMEFIRE calls every `load_sprites_*()`
  from `load_sprites()` (C2 4.G.6).

**Reachability** (`reachable(idx)`, 2.6) runs once per form open:

- Start from every fn whose `anns` include `@on_reload`.
- Visit each fn's body tokens (`idx.toks` within its `body`). Follow every `id` token that is followed by `(`
  and names a fn in `idx.byName`; method sugar `x.f(...)` calls `f` too.
- The result is the set of fn names reached. The walk is one pass over the tokens of the reached bodies.

### 2.6 `EP.Sprite` (in `ide_sprite.js`; pure, no DOM, node-loadable)

```
EP.Sprite = {
  CLEAR: 255, MAX_DIM: 32, MAX_IDS: 64, MAX_BODY: 8192, MAX_SRC: 1048576, LIT_WARN: 28000, LIT_CAP: 32768,
  parse(body) -> { ok, w, h, px, canon, indent, closer } | { ok: false, msg }        // 2.3
  rowsLoose(body) -> { ok: true, rows: string[], w } | { ok: false, msg }            // Pad rows (below, 3.1)
  padRows(body) -> g | null                         // Pad rows (below): null unless the repair is offered
  serialize(g, indent, closer) -> body                                               // 2.1
  relayout(text, block) -> { indent, closer }                                        // 2.1 non-canonical rule
  findAt(text, off, hl) -> block | null                                              // 2.2
  scanAll(text, toks?) -> block[]                    // 2.2; toks = idx.toks when an index exists
  resolveId(block, idx) -> { id, name }                                              // 2.2
  usedIds(blocks, idx) -> Int32Array(64)            // count of blocks per resolved id
  describe(text, block, idx, blocks) -> info        // 2.7: once per open, after the first paint
  writeBack(text, block, g) -> { start, end, text, reformatted } | { error } | null // 2.4 (null = no change)
  newBlock(w, h, id, ind, I, C, fill) -> string                                     // 2.5 layout
  okAfter(text, hl, idx, L) -> { ok: true, ind, head } | { ok: false, why }         // 2.5 line test
  clauseHead(toks, j) -> { H, S } | null                                            // 2.5 (null = bad)
  reachable(idx) -> Set<fn name>                    // 2.5: fns reached from every @on_reload fn
  insertPlan(text, off, hl, idx, blocks, openBlock, w, h, id, fill, opts)
      -> { options: [{ where, at, text, end, line, fn, notes }], pick } | { error }  // 2.5; opts.where forces
                                                    // 'after' | 'with' | 'caret'; pick = index of the default
  litBytes(text, range) -> n          // sum over the str tokens in [s, e): token length - 7 for raw r"""...""",
                                      // - 2 for plain "..." (exact for slice literals without escapes, 2.4)
  utf8Len(s) -> n
  // grids: g = { w, h, px: Uint8Array }; ops return new grids or point lists and never mutate their input
  make(w, h, v), clone(g), equal(a, b), get(g, x, y), paint(g, pts, v),
  line(x0, y0, x1, y1) -> pts        // mirrors n_line in console_device.cpp exactly: err = dx + dy (dy negative),
                                     // e2 = 2 * err; step x when e2 >= dy, step y when e2 <= dx; both ends inclusive
  rect(x0, y0, x1, y1, filled) -> pts
  flood(g, x, y, v, global) -> g     // 4-connected; global = every pixel of that value
  flipH(g), flipV(g), rot90(g)       // rot90: clockwise, square grids only (null otherwise)
  shift(g, dx, dy)                   // wraps around
  resize(g, w, h)                    // anchored top-left; new pixels clear
  mirror(pts, w, h, mx, my) -> pts   // adds the mirrored points (x -> w-1-x, y -> h-1-y, both)
};
```

**`rowsLoose(body)`** is the lenient reader behind the **Pad rows** repair (3.1). It walks the body byte by byte
as 2.3 does, with these rules:

1. The 2.3 length check comes first (`empty`, `source too large (max 8192 bytes)`).
2. LF or CR ends a row, space and tab are skipped, and a row with 0 pixels is skipped, as in 2.3.
3. `0-9 a-f A-F` and `.` are pixels. `rows` holds each row as text, with hex digits in lowercase.
4. A row may have any width. Pixels after the 32nd of a row are dropped (cropped) without an error.
5. Any other byte stops the read and gives `{ ok: false, msg }` with the 2.3 message for that byte
   (`bad char ...` or `bad byte ...`). No partial result is returned.
6. A 33rd non-empty row gives `taller than 32 rows`; no rows at all gives `empty`.
7. `w` is the length of the longest row after the crop (1..32).

**`padRows(body)`** holds the whole **Pad rows** rule, so it is pure and node-tested (6.1 item 12). It returns
`null` unless `parse(body)` fails with `row <n> has <x> px, expected <w>` or `row <n> is wider than 32 px`
**and** `rowsLoose(body).ok` is true. Then it returns the grid `g = {w, h, px}`: `w` from `rowsLoose`, one grid
row per row read, and every short row padded with clear (255) to `w`. The panel offers Pad rows only when
`padRows` returns a grid, and the action writes that grid once through `writeBack` (2.4). A body that does not
parse always counts as changed (2.4 step 1), so the write uses the 2.1 re-layout rule. In every other case the
status shows the device message and no repair is offered. Pad rows never drops a row. For a `row <n> is wider
than 32 px` body it does crop the pixels past the 32nd column (3.1, 6.1 item 12), so in that case its action label
reads `Pad rows to <w> px (crop to 32)`.

`ide_sprite.js` also registers the hook part (2.7). At load time the file only attaches `EP.Sprite` and calls
`EP.IDE.register(...)`, which C2 2.13.1 requires.
`EP.Sprite._x` (`lowestFreeId`, `litNote`, `NO_SPOT`, `WHERE_LABEL`, `cartBytes`) and `EP.SpriteUI._state` are
test hooks, not API; callers outside the tests must not use them.

### 2.7 The hook part `sprite` and `EP.SpriteUI`

**Hook part** (`ide_sprite.js`, `EP.IDE.register({ name: 'sprite', attach(ext, opts) })`). At attach it:

- wires `#btnSprite` if present; the button is optional, so a page without it still works. It builds no DOM:
  the chip `button.ide-spr-chip` is created in `ext.layer` the first time it is shown, so boot stays within
  the "no DOM built" budget of 4;
- `ext.on('caret', f, 20)`: if the panel is open, hides the chip (when it exists) and does nothing else; the chip
  never shows while the panel is open. Otherwise it gets the block for the caret (the 2.2 memo, else `findAt`)
  and shows the chip for it, or hides the chip. The chip text is `Edit pixels`. Its
  `aria-label` is `Edit sprite <idText> in the pixel editor (Alt+P)`, where `<idText>` is the block's id source
  text: trimmed, runs of whitespace collapsed, cut to 40 characters. **No symbol index runs on the caret path**;
  the label changes only when the block changes;
- `ext.on('scroll', f, 20)` re-places a visible chip; `ext.on('buffer', f, 20)` and `ext.on('blur', f, 20)` hide
  it;
- `ext.on('keydown', f, 45)`: Alt+P (`ev.altKey && !ev.ctrlKey && !ev.metaKey && ev.code === 'KeyP'`) calls
  `open('key')` and returns true (consumed, so on macOS no character is typed);
- the chip calls `preventDefault()` on `pointerdown` (the textarea keeps focus, so the blur handler does not
  hide the chip before its `click`). The chip's `click` and the button's `click` call `open('chip')` and
  `open('button')`.

`open(how)`:

1. Hide the chip (it stays hidden while the panel is open, and shows again on the first caret event after
   close). `ext.flush()`.
2. `b = findAt(text, ta.selectionStart, ext.lex)` (2.2: the highlighter is current after the flush).
3. `opts.loadSpriteUI()` resolves, then `EP.SpriteUI.open({ ext, opts, block: b, how, opener })`. A null block
   opens the New form (2.5). A load failure logs `sprite editor could not load: <message>` through `opts.log` and
   the button's `title` says so.

**Chip placement.** `ext.layer` uses content coordinates and scrolls with the text.

- Let `m = ext.metrics()`, which gives `{ sx, sy, cw, ch }`. During a caret frame these are the values the
  editor read once for that frame, so the hook does not read `ta.scrollLeft` or `clientWidth` itself.
- Let `top = ext.caretRect(ls).y + m.sy`, and with `r = ext.caretRect(lz)`, `bot = r.y + m.sy + r.h`. Here
  `ls` is the start offset of the line holding `sprite`, and `lz` the start offset of the closer line. With a
  line-start offset the measured prefix is empty, so `caretRect` takes its ASCII path and never touches the
  mirror element.
- The chip is right-aligned at `x = m.sx + m.cw - chipW - 8` and `y = max(top, m.sy + 4)`.
- It is hidden when `bot <= m.sy` or `top >= m.sy + m.ch`, that is, when no line of the block is visible.
- `chipW` is measured once, the first time the chip shows, and again after a window `resize` (the chip text
  never changes).
- The chip is 28 px tall on fine pointers and 44 px on coarse pointers. It is `pointer-events: auto` and sits
  at z-index 3, the layer's.

**The open block's description `info`** (`describe`, run after the first paint; 3.1). It holds:

- `{ id, name, idText, dupLine, fn, fnRange: [s, e], fnAnns, line, lit, stale }`;
- `id` and `name` from `resolveId`, and `dupLine` from `usedIds` over `scanAll(text, idx.toks)`;
- `fn`, `fnRange` and `fnAnns` from `EP.Sym.fnAt(idx, open)`;
- `lit = litBytes(text, fnRange)`.

It is kept up to date without a new index, as 3.6 describes:

- The panel's own writes shift `fnRange[1]` and add to `lit` by the exact body-length delta. A re-layout also
  shifts `dupLine` by its newline delta when the duplicate lies below.
- The title's line number comes from `EP.Sym.lineOf(ext.lineStarts(), call[0]) + 1`, a binary search over the
  editor's cached line starts.
- A foreign edit sets `stale`. A new `describe` runs 300 ms after the last foreign edit (one `setTimeout`,
  reset by each foreign edit), or at once when New opens the form.

**`EP.SpriteUI`** (`ide_sprite_ui.js`, lazy; at load time it only attaches to `window.EP`):

```
EP.SpriteUI = {
  open(ctx)          // ctx = { ext, opts, block | null, how, opener }; builds the DOM on the first open, reuses it later
  close(reason)      // reason: 'user' | 'buffer' | 'gone' | 'readonly'; returns focus (3.1)
  isOpen() -> bool
  stats() -> { openMs, describeMs, formMs, drawMs, writeMs, syncMs }   // the last values, for the bench (4)
};
```

On its first open it registers `ext.on('edit', f, 10)` (re-sync, 3.6) and `ext.on('buffer', f, 10)` (close with
`'buffer'`). Both do nothing while the panel is closed.
`EP.Sprite._x` (`lowestFreeId`, `litNote`, `NO_SPOT`, `WHERE_LABEL`, `cartBytes`) and `EP.SpriteUI._state` are
test hooks, not API; callers outside the tests must not use them.

### 2.8 Deltas to C2's interfaces (made in wave S1, after C2 has landed)

| File | Delta |
|---|---|
| `ide_history.js` | `h.peek(redo) -> { kind, at, delLen, insLen } \| null`: a copy of the top step of the undo stack (or the redo stack when `redo`), with no text |
| `editor.js` | `ext.peek(redo)`: returns `h.peek(redo)`, or null while the textarea text is ahead of the history (`ta.value !== h.text`, for example during an IME composition). It never records, so it has no side effects. `patches/editor.diff` from wave 0 applies with fuzz 2 at offset +29 (+31 on the display build); S1.1 re-cuts it on the landed `editor.js` (the `ext` object now has `topInset` between `indent` and `bottomInset`) |
| `app.js` | the `EP.IDE.attach(editor, opts)` call gains four members (below); one memoised `loadScript('ide_sprite_ui.js')` literal (covered by the C2 4.E.12 item 4 gate once that lands). The attach call (`EP.IDE.attach(editor, { onNavigate, openDocs, log })` today) gains the four members. `loadScript` is not memoised, so `loadSpriteUI` memoises its own promise and clears the memo when the load fails. `palette()` is a new app.js function (the palette is read inline today); the sprite track writes it first and the music panel reuses it. Wave 0's `dev/sprite_dev_shim.js` (fake `palette`, `status`, `compileNow`, `loadSpriteUI`, `ext.peek`) is **not** shipped; the real `palette().rgba` path first runs in the page check (6.3) |
| `index.html` | `<script src="ide_sprite.js"></script>` after `ide_find.js`, the last `ide_*.js` tag, and before `saves.js` and `app.js`; the toolbar button `<button type="button" class="tb-btn" id="btnSprite" aria-keyshortcuts="Alt+P" aria-haspopup="dialog">Sprite</button>` after `#btnGoto`, or after `#btnRedo` if there is no `#btnGoto`; rows in `#docsKeys` (2.9) |
| `console.css` | `.editor-wrap { position: relative }`, plus the rules of 2.10. Wave 0's separate `ide_sprite_ui.css` (136 lines, including `.editor-wrap { position: relative }`) is inlined into `console.css`; no CSS file is added (the chip must be styled before the lazy UI loads, and the gate's ASCII list names only `console.css`). Wave 0's `ide_sprite_ui_test.cjs` reads the deleted file (`CSS_SRC = read('ide_sprite_ui.css')`, line 27), so S1.3 points it at `console.css`, and every static CSS check that used `CSS_SRC.indexOf(...)` on the whole file (the `[hidden]` rules, the phone sheet, `.editor-wrap`, the chip's `pointer-events`, the z-index values) runs on the sprite rules only. The inlined block is fenced by two comments, `/* ---- sprite editor (plan_SPRITE_EDITOR 2.10): begin ---- */` and `/* ---- sprite editor: end ---- */` (wave 0's file has its own `/* ---- ` section comments inside, such as the phone one, so the next section comment cannot be the end), and the test slices `console.css` between them; it fails if either fence is missing |
| `README.md` | one README pass in S1.4: both script lists (`README.md:69-70` and `:114-115`) gain `ide_sprite.js` and the lazy list gains `ide_sprite_ui.js`; if the landed display build left them, the same pass adds `display.js` and `display_presets.js` and rewrites the stale "WebGL1 gives the FX look ... CSS scanline overlay" lines (`:109-110`) to describe the Screen looks |

**Rule written into RC and C2 by I at S2** (S edits neither plan): RC 2.6 and C2 4.G.6 gain the 2.1 rule for
shipped carts (every sprite block in `console/carts/*.ember` uses the canonical layout; `ide_sprite_test.cjs`
gates it, 6.1 item 1), so cart authors meet it before the gate does. C2 2.13.3's list of single-step edit kinds
gains `sprite` and `sprite-new` (a plan text change only: `editor.js` has no kind list).

**Surfaces this plan relies on** (pinned here with their signatures as they are in `web/console/` today, so an
implementer who reads only the plans finds them, and C2 integration cannot rename them silently). S1 step 0 (7)
checks each one exists before writing anything; a missing or renamed one stops S1 and is reported.

| Surface | Signature and meaning | Used in |
|---|---|---|
| `ext.ta`, `ext.version`, `ext.lex` | the textarea; a counter bumped on every text change; the `EP.Lex.Highlighter` (`lines`, `stIn[]`, `stEnd`, `starts()`) | 2.2, 2.5, 2.7 |
| `ext.apply(start, end, text, selStart, selEnd, kind)` | the single edit path; one history step; emits `edit` | 2.4, 2.5 |
| `ext.flush()`, `ext.lineStarts()` | run a pending highlight now; the cached line starts | 2.7, 3.6 |
| `ext.reveal(off)`, `ext.caretRect(off) -> { x, y, h }` | scroll an offset into view; view coordinates (scrolled), using the per-frame metrics during a caret frame | 2.7, 3.1 |
| `ext.metrics() -> { sx, sy, cw, ch }` | scroll offsets and client size, read once per caret frame (live values outside one) | 2.7 chip placement |
| `ext.layer` | a part layer in content coordinates that scrolls with the text (z-index 3 above `.ed-in`) | 2.7 chip |
| `ext.view` | the editor's view element; the panel's fallback parent when `.editor-wrap` is missing | 2.7 (wave 0 `ide_sprite_ui.js` uses it) |
| `ext.undo()`, `ext.redo()`, `ext.canUndo()`, `ext.canRedo()` | step the whole history; `undo`/`redo` emit `edit` with kind `undo` or `redo` | 3.6 |
| `ext.on(type, fn, prio)` | types `edit` `{ at, del, ins, kind }`, `caret` `{ start, end }`, `scroll`, `blur`, `keydown`, `beforeinput`, `buffer`; `buffer` (no payload) is emitted by `setBuffer` and `replaceAll`: cart switch, Revert, restore | 2.7, 3.6 |
| `EP.Sym.scan(text) -> [{ k, s, e, t }]` | kinds `id num str p ann`; comments skipped; a raw string is one `str` token (an unterminated `r"""` ends at its line end); `t` is `''` for `str`; `->` and `::` are single `p` tokens | 2.2, 2.5 |
| `EP.Sym.index(text)`, `EP.Sym.indexFor(text)` | `{ syms, byName: Map, bodies, toks, starts, text }`; `indexFor` memoises the last text. A fn sym has `{ kind: 'fn', name, line, anns, body: [s, e] }` (`anns` like `'@on_reload'`); a const sym has `value`, its initializer text cut to 60 characters | 2.2, 2.5, 2.7 |
| `EP.Sym.fnAt(idx, off) -> fn sym \| null` | the top-level fn whose body has `body[0] < off <= body[1]` | 2.5, 2.7 |
| `EP.Sym.lineOf(starts, off) -> line` | 0-based line by binary search | 2.7 |

The ext object has also gained `marks`, `offAt`, `topInset`, `bottomInset`, `cardShown`, `cardRect`, `rebubble`,
`navigated`, `indent`, `holdCompile`, `traceBegin` and `traceEnd`; `metrics()` returns `oh` as well, and
`reveal(off, end)` takes an end. This plan relies on none of them except `holdCompile` (contingency 9.3).

New `opts` members (C2 2.13.2 `EP.IDE` row):

```
palette()     -> { rgba: Uint8Array(64) | null, names: string[16] }   // rgba = a copy of the ec_palette_rgba() bytes
                                                                      // once the module is loaded, else null;
                                                                      // names = PALETTE_NAMES; one app.js
                                                                      // function, shared with the music kit
                                                                      // (plan_MUSIC_KIT 2.7)
status()      -> { chip: string, text: string }   // the status chip label and status line text app.js last set
compileNow()  -> void                              // the same as cb.onCompileNow (Ctrl/Cmd+S in the panel)
loadSpriteUI() -> Promise<void>                    // memoised loadScript('ide_sprite_ui.js')
```

The landed script order is: `display.js`, `display_presets.js`, `render.js`, `audio.js`, `ide_lex.js`,
`ide_history.js`, `editor.js`, `ide_sym.js`, `ide_assist.js`, `ide_nav.js`, `ide_find.js`, **`ide_sprite.js`**,
`saves.js`, `app.js`. The rule stays "after the last `ide_*.js` tag", which now means before `saves.js`. The lazy
files are `ide_md.js`, `ide_docs_data.js`, `ide_sprite_ui.js` (and, later, the two files of plan_MUSIC_KIT).

### 2.9 Keys

**Opening (focus in the code editor):** Alt+P. It was checked against everything that is pinned or common:

- C2 2.13.4 (Ctrl/Cmd+Z, Shift+Z, Y, Space, I, Shift+Space, Shift+O, G, F12, Shift+\, F, H, Cmd+Alt+F, F3,
  Cmd+G, Alt+Up/Down, Shift+Alt+Up/Down, Esc);
- the RC 4.B.8 and 4.B.9 keys (Tab, Ctrl/Cmd+/, Ctrl/Cmd+S, Ctrl/Cmd+Enter, Ctrl/Cmd+Shift+Enter);
- the RC 4.B.6 game keys, which only work while the shell has focus;
- browser menu accelerators (Firefox uses Alt+F E V S B T H; Chrome uses Alt+F, Alt+E, Alt+D). Ctrl+Shift+P is
  avoided because Firefox uses it for a private window.

On macOS, Option+P would type a character; the handler consumes the key. Alt+P is ignored while
`ev.isComposing` (an IME composition is in progress). The toolbar button carries `aria-keyshortcuts="Alt+P"`.

**Panel keys.** These are handled only by the panel's own `keydown` listeners: never document-level, never on
the textarea. A handled key gets `preventDefault()` and `stopPropagation()`. The game keys stay off, because
`keyActive()` is false while focus is in the panel (RC 4.B.6).

| Keys | Where | Action |
|---|---|---|
| Esc | anywhere in the panel | cancel the line or rectangle anchor or the drag in progress; otherwise, when the New form is open, act as its Cancel (2.5); otherwise close the panel. With focus inside the New form, the form's own handler takes Esc and acts as Cancel (below) |
| Ctrl/Cmd+Z; Ctrl/Cmd+Shift+Z, Ctrl+Y | anywhere in the panel except an input or select (those keep their native undo) | this sprite's undo / redo (3.6) |
| Ctrl/Cmd+S | anywhere in the panel except an input or select | `opts.compileNow()` |
| Tab / Shift+Tab | anywhere in the panel | normal focus order (never trapped) |
| `0`-`9`, `a`-`f` (and `A`-`F`) | canvas focused | pick that colour |
| `.` | canvas focused | pick clear |
| `[` / `]` | canvas focused | previous / next colour (wraps through clear) |
| P, X, G, L, R, I | canvas focused | pencil, eraser, fill, line, rectangle, picker |
| H / V | canvas focused | flip the sprite horizontally / vertically |
| T | canvas focused | rotate 90 degrees clockwise (square sprites only) |
| M / Shift+M | canvas focused | mirror drawing in x / in y on or off |
| Shift+Arrow | canvas focused | shift the sprite one pixel, wrapping |
| Arrow | canvas focused | move the keyboard cursor (the view pans to keep it visible) |
| Space or Enter | canvas focused | apply the tool at the cursor: pencil and eraser paint the cursor pixel; line and rectangle set the anchor, then commit; fill fills; the picker picks |
| Shift+Space, Shift+Enter, Shift+click | canvas focused / pointer | the alternative form: filled rectangle; fill replaces every pixel of that colour |
| `#` | canvas focused | grid on or off |
| `+` or `=`, `-` | canvas focused | zoom in / out |

Tool letters avoid `a`-`f`, so every hex digit picks its colour, as in the text. Keys are matched on `ev.key`,
except Alt+P (`ev.code`) and the Shift+M test (`ev.code === 'KeyM' && ev.shiftKey`). Keys typed in the panel's
inputs and selects (the New form's fields, the footer's W and H) are never treated as shortcuts: when
`ev.target` is an `input` or `select`, the panel handler ignores every key except Esc.

The New form leaves Enter to the browser and handles only Esc:

- Create is `<button type="submit">`, the form's only submit button. Every other button in the form (Cancel,
  the presets, any colour buttons for Fill) is `<button type="button">`, because a button with no type submits
  its form.
- The form has `novalidate`, and the W, H and Id inputs carry no `min`, `max` or `required`, so the browser never
  blocks or re-words a submit. The field checks of 2.5 are the only validation: an invalid W, H or Id keeps Create
  disabled with its 2.5 message. A taken id only adds its note and does not block Create.
- The form's `submit` event has one listener. It calls `preventDefault()` and runs Create once (2.5). The
  Create button has no click handler of its own, so one Enter or one click creates one sprite. While Create is
  disabled (2.5), Enter in a field creates nothing.
- So Enter in a number input (W, H, Id) submits, by the browser's implicit submission. Enter on Cancel cancels
  and Enter on a preset applies the preset; neither creates a sprite. Enter on a radio keeps the browser's own
  behaviour, which differs between browsers.
- A `keydown` listener on the form element handles only Esc: it acts as Cancel (2.5) and calls
  `preventDefault()` and `stopPropagation()`. It runs before the panel's handler, because the form is inside
  the panel. Esc in the footer's W or H input follows the Esc row above.

Docs > Keys (C2 2.13.5 `#docsKeys`) gains a "Sprite editor" table with these rows plus Alt+P. The rows go in
`#docsKeysTable` inside `#docsKeys`. The keymap card stays as C2 2.13.5 pins it.

### 2.10 DOM, CSS and theme

```
div.ide-spr [role=dialog] [aria-label="Sprite editor"]      always a child of .editor-wrap (phone sheet included)
  div.ide-spr-head
    span.ide-spr-title        "sprite 4 S_F1A 8x9 - line 181 in load_sprites" (textContent; until the
                              first describe: "sprite S_F1A 8x9 - line 181")
    button New   button Close
  div.ide-spr-tools [role=toolbar] [aria-label="Sprite tools"]
    Pen Erase Fill Line Rect Pick | Mirror X Mirror Y | Flip H Flip V Rotate | < > ^ v | Grid | - Zoom +
  div.ide-spr-main
    div.ide-spr-stage > canvas.ide-spr-cv [tabindex=0] [role=application]
                                          [aria-roledescription="pixel canvas"] [aria-label=...]
    div.ide-spr-side  > canvas 1x, canvas 4x, select "preview background"
  div.ide-spr-pal [role=toolbar] [aria-label="Colours"]   17 buttons: .sw-btn .pal-0 .. .pal-15 and .ide-spr-clear
  div.ide-spr-foot
    W [input] x H [input] Resize | Clear | Undo Redo | p.ide-spr-status [aria-live=polite]
  form.ide-spr-new [hidden]   (2.5): W, H, presets [type=button], Id, Fill, fieldset [role=radiogroup]
                              [aria-label="Where to insert"] with one radio per available option,
                              p.ide-spr-notes [aria-live=polite], Create [type=submit], Cancel [type=button]
```

- **One parent.** The panel is always a child of `.editor-wrap` and never moves. Only the media query of
  `console.css` switches the layout, so crossing the 600 px breakpoint while the panel is open (a rotation, a
  window resize) just restyles it: no DOM move and no reopen, and focus stays in the panel.
- Desktop and tablet (>= 600 px): `.ide-spr { position: absolute; inset: 0; z-index: 8 }`. It sits over the
  editor only, so the console and the status bar stay visible. The panel is above the go-to picker (`.ide-pick`)
  and the find bar (`.ide-find`), which are both at 7 inside `.ed`.
- Phone (< 600 px): `@media (max-width: 599px) { .ide-spr { position: fixed; inset: 0; z-index: 45 } }`, above
  the C2 phone strip and the keymap card (40), with `overscroll-behavior: contain`. Tool and palette rows wrap
  or scroll horizontally, and every target is at least 44x44 px. The display build's Screen popover (`.pop`, 20)
  opens above the desktop panel, which is fine.
- Wave 0's UI test check `CSS_SRC.indexOf('z-index: 45') >= 0 && CSS_SRC.indexOf('z-index: 7') >= 0` (line 42)
  would, once it reads `console.css`, also match `.ide-pick` and `.ide-find` (`console.css:576`, `:591`) and prove
  nothing. S1.3 turns it into two checks on rule blocks: the `.ide-spr {` rule of the sprite block holds
  `z-index: 8`, and the `.ide-spr {` rule inside its `@media (max-width: 599px)` block holds `position: fixed`
  and `z-index: 45` (wave 0's line 129). The `.editor-wrap { position: relative }` check (line 43) also runs on
  the slice, since `console.css` has other `.editor-wrap` rules (lines 173, 176, 366).
- Swatches and the 1x/4x previews show the raw palette (the screen's "Off" look at backlight 100), not the
  Screen look; the guide says so in one line.
- This works only while no ancestor of `.editor-wrap` (`.work-col`, `main.grid`, `.page`, `body`) and not
  `.editor-wrap` itself sets any property that creates a containing block for fixed elements or a stacking
  context. Examples: `transform`, `filter`, `backdrop-filter`, `perspective`, `contain`, `container-type`,
  `content-visibility`, `will-change` naming one of these, `opacity` below 1, `isolation: isolate`,
  `mix-blend-mode`, `clip-path`, `mask`, `position: fixed` or `sticky`, and a `z-index` on a positioned
  element or on a flex or grid item. None does in `console.css` today (checked on 2026-12-08; `.editor-wrap`
  gets only `position: relative`, 2.8). S1 step 0 (7) checks it again with the same rule; if one does, S stops
  and reports.
- Labels are plain ASCII text, not icons, so no SVG namespace strings or images are needed. The shift buttons
  are `<`, `>`, `^`, `v` with `aria-label`s `Shift left` and so on.
- Colours: theme tokens only (`--ed-bg`, `--ed-text`, `--text`, `--muted`, `--accent`) in all four RC 4.B.1
  blocks. **No new tokens.**
  - Swatches reuse the existing `.sw-btn .pal-N` classes (digit plus name, the readable text colour rule).
  - Clear is a checker made of black and white with alpha.
- The canvas draws with colours from `opts.palette().rgba`. When that is null, it reads the computed
  `background-color` of the panel's own `.pal-N` swatches once per open.
  - Clear pixels: a 2x2-per-pixel checker of the neutral greys `#9a9a9a` and `#c8c8c8`. These are fixed,
    theme-independent, and distinct from the blue-tinted palette greys by both tone and pattern.
  - Pixel grid: `--ed-text` at 25% alpha (when zoom >= 6); every 8 pixels at 50%.
  - Keyboard cursor: 2 px `--accent` with a 1 px black and white inner ring, so it reaches 3:1 on any pixel.
  - Mirror axes: dashed `--accent`.
  - Token values are read with `getComputedStyle` at open and again when `data-theme` or `prefers-color-scheme`
    changes.
- Inline styles go only through `el.style` with numeric px values (canvas sizes, chip position), per C2 2.13.1.

### 2.11 Storage

No new localStorage keys. Zoom, grid, tool and colour live for the page session only. `ember-pocket:v1:prefs` is
unchanged.

---

## 3. Behaviour

### 3.1 Opening and closing

- **Open:**
  - The panel parses the block. If the parse fails, it does not open the canvas: the status shows the device
    message (`row 3 has 7 px, expected 8`) and, when `padRows` (2.6) returns a grid, offers
    **Pad rows to <w> px** (**Pad rows to <w> px (crop to 32)** when a row was cropped). That grid holds the rows read by `rowsLoose`, with short rows padded with `.` to the
    widest row and rows past 32 pixels cropped; the action writes it once (2.4).
  - A read-only editor opens the panel with tools and the New form disabled and the note
    `read-only: no cart is loaded`.
  - Focus moves to the canvas (`focus({preventScroll: true})`). The blur closes C2's popup and card, ends
    snippet mode (C2 4.E.6 releases its own hold), and on phones hides the strip and the soft keyboard.
  - **Paint first, describe later.** The open path is `findAt` (or the hook's memo), `parse`, build or reuse
    the DOM, fit the zoom, and paint. It never builds a symbol index. The title first shows what needs no index
    (`sprite <idText> <w>x<h> - line <l>`). Then a `setTimeout(0)` after the first paint runs `describe`
    (2.7): one `EP.Sym.indexFor(text)`, `scanAll(text, idx.toks)` and `litBytes` over the enclosing fn. That
    fills in the resolved id, name, fn, duplicate note and literal warnings. Its time is `stats().describeMs`.
    If an edit arrives before it runs, it runs on the new text.
- **Focus guard (binding).** Focus must never rest on `body` while the panel is open. If it did, RC 4.B.6's
  `keyActive()` would turn the game keys on and the panel's keys would go dead.
  - The panel root has `tabindex="-1"`.
  - Panel buttons call `preventDefault()` on `pointerdown`, so a click leaves focus where it was (normally the
    canvas). Inputs and selects are exempt; keyboard Tab still reaches every button.
  - A `focusout` on the panel whose `relatedTarget` is null, while the panel is open and not closing, refocuses
    the canvas on the next animation frame.
  - After every commit (2.4), which calls `setSelectionRange` and `reveal` on the unfocused textarea, the panel
    checks `document.activeElement` and refocuses the canvas (`preventScroll`) if focus moved.
- **Close:** Close button, Esc, or a `buffer` event (cart switch, Revert, restore).
  - On close a stroke in progress is cancelled, not written.
  - Focus returns to the opener: the textarea for Alt+P and the chip (caret at the block's `r"""`, revealed
    with `ext.reveal`), or the toolbar button for the button. On coarse pointers focus never returns to the
    textarea, so the soft keyboard does not pop up; it goes to the button instead.
  - The status line notes a close caused by `buffer` or `gone`: `sprite editor closed: the cart text was
    replaced`.

### 3.2 Layout

- **Header:**
  - The title shows the id, the name (if resolved), the size, the line and the enclosing fn (3.1 says which
    parts appear after `describe`). The line updates on every re-sync; the rest updates after each describe.
  - New opens the form (2.5) with "same as this sprite" preselected.
- **Tools row:** see 2.10. Tool buttons have `aria-pressed`; the active tool also gets an inset border (not
  colour alone).
- **Stage:**
  - The canvas element fills the stage. Its backing store is stage size x `min(devicePixelRatio, 2)`, and it is
    never as large as the sprite at maximum zoom.
  - The sprite is drawn through a view transform (integer zoom `z`, offsets `ox`, `oy`). Outside the sprite
    bounds the canvas is clear, with the panel background behind it, and a 1 px `--accent` frame marks the
    bounds.
- **Side:**
  - A 1x preview and a 4x preview, with a background choice (checker, or one of the 16 colours; default checker).
  - On phones it moves under the canvas as one row.
- **Palette:** 16 swatches plus clear, plus a current-colour readout (`a FLAME`).
- **Footer:**
  - W and H with Resize (crop or extend from the top-left; one write).
  - Clear (all pixels clear; one write; undoable, so no confirmation).
  - Undo and Redo.
  - The status line. It shows hover and cursor readouts (`x 3 y 5 - a FLAME`), write results, warnings, and
    every 250 ms `opts.status()`, so a phone user sees `ERRORS` when the cart does not compile.

### 3.3 Tools

| Tool | Pointer | Commit |
|---|---|---|
| Pencil | paints on down, then joins successive samples with `line()` so fast drags leave no gaps | pointer up |
| Eraser | the pencil writing clear; the selected colour is kept for the other tools | pointer up |
| Fill | on up (a tap), so a second finger can still cancel it; Shift = replace every pixel of that colour | pointer up |
| Line | anchor on down, live preview on move | pointer up |
| Rectangle | anchor on down, live preview; outline, filled with Shift or the tool's "filled" toggle | pointer up |
| Picker | shows the colour under the pointer; picks on up and returns to the previous tool | (no write) |
| Flip H / Flip V / Rotate / Shift | act at once on the whole sprite (Rotate disabled with a status note unless `w == h`) | immediately |
| Mirror X / Y | toggles; every painted point also paints its mirror (2.6 `mirror`), including line, rectangle and fill seeds | with the tool |

The picker is also available without switching tools: right mouse button (the canvas's `contextmenu` is
prevented), Alt+click, or a long press on touch (3.7). Picking a clear pixel selects clear. At the start of every
operation the panel takes a snapshot of its grid (a `clone`), so a cancel restores the grid without touching the
text.

### 3.4 Canvas: zoom, pan, grid, hover, cursor

- **Zoom** is an integer `z` in 1..32.
  - On open, `z = clamp(floor(min(stageW / w, stageH / h)), 1, 32)` (fit).
  - `+` and `-` step it; so do Ctrl+wheel (also trackpad pinch) and a two-finger pinch.
  - Zoom keeps the point under the pointer, or the keyboard cursor, fixed.
- **Pan** applies when the zoomed sprite is larger than the stage. It works through the wheel or trackpad
  scroll, a middle-button drag, or a two-finger drag. The offsets are clamped so at least one sprite pixel stays
  visible.
- **Grid** follows the 2.10 rules; `#` or the button toggles it, and it is on by default.
- **Hover** outlines the pixel under a fine pointer and shows its coordinates and colour in the status.
- **Keyboard cursor** appears once the canvas has had a key press, and starts at (0, 0).
- **Redraw** runs at most once per animation frame, only when something changed. It repaints every visible cell (a full
  redraw measured 0.6 ms, so no dirty-cell bookkeeping was needed).

### 3.5 Palette

- Seventeen buttons: `0`..`f` and clear. Each shows its hex digit and its name, and has
  `aria-label="Colour <d> <NAME>"`, or `"Clear (transparent)"` for clear.
- The selected button has `aria-pressed="true"`, a 3 px outline in `--accent`, and a small bar under it, so the
  state is not shown by colour alone (WCAG 1.4.1, 1.4.11).
- Clicking a swatch selects the colour. It never inserts text: the Docs panel swatches keep their RC 4.B.3
  insert-at-caret behaviour.

### 3.6 Undo, redo and live reload

- **Own steps.**
  - The panel's Undo is enabled iff `ext.peek(false)` returns `kind === 'sprite'` with `bs <= at <= be` for this
    block's current `body` (inclusive: `at` can equal `be` when the closer indent is empty). Redo uses
    `ext.peek(true)` the same way.
  - Undo calls `ext.undo()`; the resulting `edit` event re-syncs the grid from the text.
  - So the panel can never undo a code edit or another sprite's step that is hidden behind it. The toolbar
    Undo and Redo still act on the whole stack, as before.
  - A `sprite-new` step (2.5) never enables the panel's Undo or Redo, so the panel behaves the same right after
    Create wherever the history diff of the insertion landed.
- **Own and foreign edits (pinned).** An `edit` event is the panel's **own** when it arrives while one of two
  flags is set:
  - `writing`, set around the panel's `ext.apply` (kind `sprite` or `sprite-new`);
  - `stepping`, set around the panel's own `ext.undo()` or `ext.redo()` (kind `undo` or `redo`; the editor
    emits the event synchronously inside that call).

  An own edit must also lie inside the block's old body: `bs <= at` and `at + del.length <= be`. Otherwise it is
  treated as foreign; this is a guard, since the enabling rule above already ensures it. **The exception is the
  `sprite-new` edit under `writing`:** it skips the re-sync below entirely. The panel drops the block it had
  open, if any, along with its `info`, and switches to the new block as 2.5 describes. Every other edit is
  **foreign**: typing that slipped through, the toolbar Undo or Redo, Find and Replace, a drop.
- **Re-sync on every other `edit` event** (`stats().syncMs` is timed from after the `ext.flush()` of step 2: the
  flush is the editor's own highlight cost, budgeted by C2 2.14). When `info` does not exist yet, because the
  first `describe` has not run, steps 5 and 6 only update the grid; the pending describe runs on the current
  text.
  1. Map `open` through the edit: if `at + del.length <= open`, shift it by `ins.length - del.length`.
  2. `ext.flush()`, then `findAt(text, open, ext.lex)`. If the result is null, or its `open` differs, close with
     `'gone'`.
  3. Re-parse. If the parse fails, close with `'gone'`.
  4. Update the title's line with `EP.Sym.lineOf(ext.lineStarts(), call[0]) + 1`.
  5. **Own edit:** let `delta = (be' - bs') - (be - bs)`, the change in body length.
     - Shift `info.fnRange[1]` by `delta` and add `delta` to `info.lit`. Sprite bodies are ASCII, so the
       character count equals the byte count.
     - Shift `info.dupLine` by the change in the body's newline count when the duplicate lies below.
     - No index is built.
  6. **Foreign edit:**
     - If the grid differs, replace it and cancel any anchor in progress.
     - Set `info.stale` and (re)start the 300 ms describe timer (2.7). Until it runs, the 2.4 step 4 warnings
       are skipped and the title keeps its last fn and name.
- **Live reload.**
  - The write goes through `cb.onChange`, the 450 ms debounce, `ec_load` with keep-state, and `@on_reload`,
    which redefines the sprites on the screen. This is unchanged RC 4.B.9 behaviour.
  - No compile hold is used (1.4). Drafts are saved by the existing 1 s timer.
  - While the console is paused, the new art appears on the next drawn tick (RC 4.B.7: pause keeps the last
    frame).

### 3.7 Touch and pen (Pointer Events)

- The canvas has `touch-action: none`, `user-select: none` and `-webkit-touch-callout: none`. Each `pointerdown`
  calls `setPointerCapture`; a `Map` holds `pointerId -> {x, y}`.
- **One pointer** runs the tool.
- **A second pointer:**
  1. Cancel the operation in progress: restore the snapshot; nothing is written.
  2. Enter gesture mode: pinch sets `z = clamp(round(z0 * dist / dist0), 1, 32)`, and the midpoint delta pans.
  3. Re-baseline `dist0` and the midpoint whenever the pointer count changes.
  4. Draw nothing again until every pointer is up.
- **Long press** (touch and pen, 450 ms with less than 8 px of movement): cancel the operation (snapshot) and
  pick the colour under the finger.
- `pointercancel` and `lostpointercapture` count as a cancel, not a commit. Removing an unknown `pointerId` is a
  no-op.
- Pen pressure is ignored. A mouse uses button 0 for the tool, button 1 for pan and button 2 for the picker.

### 3.8 Accessibility

- **Keyboard:** the whole panel works with the keyboard (2.9, 3.4).
- **Single-key shortcuts** are active only while the canvas has focus (WCAG 2.1.4). The canvas is
  `role="application"` with `aria-roledescription="pixel canvas"`, and its `aria-label` says
  `Sprite <id>, <w> by <h> pixels. Arrows move, Space paints, 0-9 and a-f pick colours, Esc closes.`
- **The live status** announces cursor moves (throttled to 4 per second), colour and tool changes, and write
  results.
- **Contrast:** focus rings are 2 px `--accent` plus a 1 px contrasting ring, at least 3:1 against what is next
  to them (WCAG 1.4.11).
- **Targets** are at least 24x24 px on fine pointers (WCAG 2.5.8) and 44x44 px on coarse pointers. The chip is
  28 px on fine pointers, and the toolbar button is its equivalent control.
- **The text alternative of the art is its source:** the hex rows in the editor, with their swatch colours.
  The panel never hides that text from assistive tech once it closes.
- **Reduced motion:** no animation is used.

### 3.9 XSS and page rules

- Neither file uses `innerHTML`, `insertAdjacentHTML`, `outerHTML =`, `document.write`, `eval`, `new Function`,
  `alert`, `confirm`, `prompt`, `window.open`, downloads or the clipboard.
- Every cart-derived string goes through `textContent`, `title`, `setAttribute('aria-*', ...)` or the canvas
  only. That covers const names, fn names, `idText`, device messages and line numbers.
- Class names come from a fixed list in the file. Inline styles are numeric px only.
- Both files are ASCII-only classic scripts (IIFE on `window.EP`). Neither touches the DOM at load. The C2
  4.E.12 static gates cover them through their `web/console/*.js` globs.
- RC 4.B.1 rules stay: nothing widens a 360 px viewport, and storage goes only through `store`.

### 3.10 Errors and edge cases

| Case | Behaviour |
|---|---|
| Caret not in a block | the button, Alt+P or New opens the New form; when no placement option is available (2.5), Create is disabled with its message |
| Caret on a later line of a call (an id on its own line after `""",`) | outside `findAt`'s coverage (2.2): no chip; the button and Alt+P open the New form; one line up finds the block |
| New sprite target fn is `@on_tick` or not reached from `@on_reload` | Create still works; the form's note says why the art will not hot-swap (2.5) |
| Caret in a spot where an insertion would not compile (after `return`, inside a `match` or `switch` head, in an argument list) | the "at the caret" option is not offered; "with the other sprites" still is when the cart has an anchor block |
| Body the device rejects | status with the device message and the **Pad rows** repair (3.1) where `padRows` returns a grid: the problem is the width and `rowsLoose` reads the whole body (2.6); other rejects (bad char, empty, too tall) only show the message |
| Non-canonical body | opens; reformatted on the first change (2.1) |
| Id expression not resolvable | title shows the expression text and `id ?`; editing works |
| Id outside 0..63 | title shows the device message; editing works (the compile is not affected; `sprite()` returns 0 at run time) |
| The same id defined twice | the title says `also defined at line <l>`; editing works on this block only |
| Edit elsewhere while open (toolbar Undo, Revert) | 3.6 re-sync or close |
| Cart switch, Revert, restore | `buffer` event: close |
| Hot swap fails (errors elsewhere) | the text is written anyway (it is the user's edit); the status mirrors `ERRORS` through `opts.status()`; closing shows the errors in the editor as usual |
| Trap or crash recovery (RC 4.B.10) | the text is untouched; the panel stays open on the same text |
| Module failed to load | the panel works on the text (it is read-only in that fallback, RC 4.B.2 step 4) |
| Very large carts | write-back refuses above 1,048,576 bytes; function literal warnings (2.4), with the `will not compile` text above 32,768 |

---

## 4. Performance budgets (pinned)

| Measure | Budget | How measured |
|---|---|---|
| Hook work per caret move (fast reject + memo or `findAt` + chip placement; never an index) | the hook alone <= 0.05 ms average and <= 0.1 ms p95 on HOMEFIRE; together with the other parts, the combined `stats().featMs` per caret move stays within C2 2.14's 0.2 ms row | the hook timed alone with `performance.now()` around its handler (bench), the combined value from `stats().featMs`, with the caret walking through sprite blocks and code; node timing of `findAt` in `ide_sprite_test.cjs` (information; the reviewer measured windowed calls at p95 0.13 ms on LAST EMBER on a loaded machine before the 2.2 tightening, which is why the memo exists) |
| Boot | `ide_sprite.js` parse and register <= 2 ms; no DOM built (the chip is created the first time it shows, 2.7); `ide_sprite_ui.js` not requested | the network list; `performance.now()` around the script |
| First open | <= 60 ms from the lazy script's `onload` to the first painted canvas; later opens <= 15 ms. Neither includes `describe`, which runs after the paint (3.1) | `EP.SpriteUI.stats().openMs` |
| `describe` after the first paint (index + `scanAll` over `idx.toks` + `litBytes`) | <= 25 ms p95 on HOMEFIRE, never on an input path (a timer after paint, or 300 ms after the last foreign edit) | `stats().describeMs`; node timing (information) |
| New form open (index + `scanAll` + `okAfter` per option + reachability) | <= 30 ms p95 on HOMEFIRE (the line test measured 24 ms for all 5,343 lines (58 anchors); the form runs it for the caret line and for each block's anchor line, 56 lines on HOMEFIRE) | `stats().formMs` |
| Pointer move while drawing | <= 2 ms p95 per event (paint + a full redraw of the visible cells), 32x32 at zoom 20 (bench S6 measures the largest real sprite, HOMEFIRE's 24x32); a full redraw <= 4 ms | `stats().drawMs`, bench S6 |
| Commit (serialize + `ext.apply` + `ext.flush`; the 2.4 checks use the cached `info`, never an index) | <= 4 ms p95 on LAST EMBER, editor increment as in C2 2.14. On HOMEFIRE the browser's own layout of the 182 kB textarea costs about 20 ms per write and the editor's increment measured 4-22 ms: reported (15.1), not a budget | `stats().writeMs`, bench S6 |
| Re-sync after an edit (`findAt` window + parse + `lineOf`; no index) | <= 1 ms, timed after the `ext.flush()` it calls (the flush is the editor's highlight, budgeted by C2 2.14) | `stats().syncMs` |
| `scanAll` | <= 5 ms on HOMEFIRE (measured 2.2-3.6 ms in the prototype) | node timing |
| Typing elsewhere | no change to any C2 2.14 row | the C2 bench S1-S5 re-run |
| Phone (375 px, Chromium mobile preset) | every row within 2x of desktop | bench at 375 px |

Bench S6 and the budgets are measured on a quiet machine in S1.5. If the New-form p95 is still over 30 ms there,
the numbers go in the results and the form keeps working (it is not on an input path); the user is not asked.
Bench S6 runs headless (6.3), not in the Browser pane.

Bench S6 (added to `web/console/dev/ide_bench.html`, dev only) works like this:

1. Open LAST EMBER's `S_HILLS` (32x10) and the largest HOMEFIRE sprite.
2. Dispatch 40 synthetic strokes as `PointerEvent`s on the canvas (`pointerdown`, 12 `pointermove`s,
   `pointerup`).
3. Time each stroke from `pointerup` through `ext.flush()` and a forced layout.
4. Run 40 panel undos the same way.

---

## 5. Files and ownership

All of these are touched only in wave S1 (7), after C2 has landed.

| File | New / changed | Content |
|---|---|---|
| `web/console/ide_sprite.js` | new (eager) | `EP.Sprite` (2.6) and the hook part (2.7) |
| `web/console/ide_sprite_ui.js` | new (lazy) | `EP.SpriteUI` (2.7, 3) |
| `web/console/ide_history.js` | changed | `h.peek(redo)` (2.8) |
| `web/console/editor.js` | changed | `ext.peek(redo)` (2.8) |
| `web/console/app.js` | changed | the four `opts` members; the lazy `loadScript` literal (2.8) |
| `web/console/index.html` | changed | the script tag, `#btnSprite`, the `#docsKeys` rows (2.8, 2.9) |
| `web/console/console.css` | changed | 2.10 |
| `web/console/README.md` | changed | the script lists, the lazy file |
| `web/console/dev/ide_bench.html` | changed (dev only) | bench S6 (4) |
| `console/tests/ide_sprite_test.cjs` | new | 6.1 and 6.2 (pure, and per module), with the peek tests |
| `console/tests/ide_sprite_ui_test.cjs` | new | the panel against a fake DOM; its static CSS checks read the sprite block of `console.css` (2.8, 2.10) |
| `console/tests/sprite_fake_dom.cjs` | new | wave 0's `fake_dom.cjs`, renamed so it cannot collide with the music panel's |
| `tools/page_check/sprite_check.mjs` | new | the real-page checks of 6.3 |
| `tools/check_console_web.sh` | changed | two gate lines (below) |
| `docs/guide/40-console/00-ember-pocket.md` | changed | in section 4 (Sprites), a part "Drawing sprites with the pixel editor": open it, tools, keys, the text stays the source, new-sprite placement, the `@on_reload` rule, and the canonical layout that carts in `console/carts/` must keep (2.1); one line that swatches show the raw palette |
| `web/console/ide_docs_data.js` | regenerated | `node tools/embed_console_docs.cjs` after the guide edit (C2 2.13.7) |
| `docs/planning/plan_RETRO_CONSOLE.md`, `docs/planning/plan_CART2_LIFESIM.md` | changed by I only | the deltas of 2.8 and 2.9 (script order, `opts`, `ext.peek`, kinds `sprite` and `sprite-new`, the pinned surfaces table, keys), and the 2.1 rule for shipped carts in RC 2.6 and C2 4.G.6 |

**Not touched:**

- `console/core/*`, `src/`, the generated modules `web/console/ember_console*.js` and `console/web_module_inputs.txt`;
- `render.js`, `audio.js`, `ide_lex.js`, `ide_sym.js`, `ide_assist.js`, `ide_nav.js`, `ide_find.js`, `ide_md.js`;
- `dev/mock_console.js` (it already implements `ec_palette_rgba`);
- every cart; `.github/workflows/*`; `console/tests/ide_logic_test.cjs` (its LOAD list keeps ending at
  `ide_md.js`; the sprite sections stay in standalone files, which leaves it to the music core's one special
  call); `tools/build_console_web.sh`.

`tools/check_console_web.sh` is changed (listed above): two gate lines, stacked where the display build added
`display_lut_test` (before the module checks), each grepping for its `PASS` line and printing its elapsed seconds
(the S1.2 and S1.3 commit messages quote them under node 20; the whole script stays within the 6-minute budget of
`docs/planning/plan_PHASE2.md`):

- `node console/tests/ide_sprite_test.cjs "$ROOT" <both modules>`;
- `node console/tests/ide_sprite_ui_test.cjs "$ROOT"`.

Any time row in them prints a number and a `WARNING:` line, never a failure (CI runs this script). The script
already runs the static gates, embed `--check`, `ide_logic_test`, `saves_logic_test`, the module stamp and
`console_abi_test`. Running the existing editor checks with the sprite part registered is not pinned: the 5,890
checks of `ide_logic_test.cjs` do not load `ide_sprite.js` and its `attach` passes none of the new `opts`;
`sprite_check.mjs` covers the real page with both loaded.

If S finds it needs one of these, it stops and reports.

---

## 6. Test plan

### 6.1 Node, pure (`console/tests/ide_sprite_test.cjs`)

`ide_sprite_test.cjs` loads the page files in page order (`ide_lex.js` ... `ide_find.js`, `ide_sprite.js`,
`ide_sprite_ui.js`; wave 0 omits `ide_md.js`, which registers no part). The vm context still has no DOM.
The test checks that `EP.Sprite` and `EP.SpriteUI` are defined and that `EP.IDE.parts` contains `sprite`.

1. **Round trip on every block of every shipped cart.**
   - It reads `console/carts/*.ember`; no block counts are hard-coded.
   - Every cart has at least one block. Every block parses and is canonical: a gate, because the shipped carts
     keep the layout the editor writes (the 2.1 rule for shipped carts).
   - `serialize(parse(body), indent, closer) === body` byte for byte.
   - `writeBack(text, block, parse(body))` returns null.
2. **One-pixel edits.** For each block, change one pixel and apply the patch.
   - `scanAll` finds the same number of blocks.
   - Every other block's body is byte-identical, and only this block's grid differs, at that pixel.
   - Applying the inverse patch restores the text exactly.
3. **Fuzz** (seeded):
   - 2,000 random grids (each side 1..32, 17 values), with indents `""`, 4 or 8 spaces or a tab, and random closer
     indents: `parse(serialize(g, I, C))` gives the same grid, `canon` true and the same `I` and `C`.
   - 500 random non-canonical bodies: `parse` succeeds iff the reference rules of 2.3 accept, and
     `parse(serialize(parse(b)))` gives the same grid.
4. **Non-canonical fixtures:** a one-line sprite, uppercase, CR LF, spaces inside rows, blank rows, mixed
   indents, pixels on the opener line. Each opens; `writeBack` with a changed pixel produces the 2.1 re-layout,
   whose parse equals the edited grid; `reformatted` is true.
5. **Reject fixtures:** one per device message of 2.3, with the exact text.
6. **`findAt`** (coverage as pinned in 2.2).
   - For each block of each cart, it finds that block at `call` start, `open`, the middle of the body, the
     closer and `call` end, and does not find it at `call` start - 1 or `call` end + 1.
   - **Equivalence:** at every offset of LAST EMBER and HELLO, and every 3rd offset of HOMEFIRE, `findAt`
     equals the linear search of `scanAll` restricted to the covered lines: the block whose `call` contains the
     offset when the offset lies on a line from that block's `sprite` line through its closer line, else null.
   - Fixtures that return null: `// sprite(r"""..""", 0);`, `trace(r"""ab""");`, `x.sprite(r"""..""", 0);`,
     `sprite("..", 0);`, an unterminated `sprite(r"""` followed by rows, a block inside `/* ... */`,
     `load_sprites();`, `fn load_sprites() {`, `card_sprite(r"""..""", 0);`, `zsprite(r"""..""", 0);`, and a comment `// sprite(` more than
     2 lines above the next `r"""` (null, and no window is built). Wave 0's test lacks the `zsprite(...)` fixture;
     S1.2 adds it to `ide_sprite_test.cjs` (no chip, no `scanAll` block).
   - Depth maps (`zsprite`, natives 33-39) use the same digit rows but are not edited by this panel; editing them
     is a later question for the user (11).
   - Layout fixtures, each checked with the equivalence above at every offset:
     - the id on its own line (`""",` then `S_X);`): found on the closer line, null on the id line;
     - a closer sharing its line with the next opener (`""", 1); sprite(r"""`): each block found at its own
       offsets on that line;
     - `sprite(` on its own line with `r"""` on the next;
     - a one-line block, and two one-line blocks on one line.
   - Two blocks on adjacent lines: the right one is found.
   - The hook memo: a second caret position inside the same block at the same `version` does not call
     `findAt` (counted with a wrapper); a changed `version` does.
7. **`insertPlan`, `okAfter`, `clauseHead`, `reachable`:**
   - **Options and defaults:** with an open anchor block the default is `after`; with the caret outside a block
     in a cart that has anchor blocks it is `with`; in a cart without blocks it is `caret`; with nothing
     available, Create is disabled with the 2.5 message. `opts.where` forces each option.
   - **Shape fixtures** (each a small compiling cart, the line marked; the expected verdict in brackets):
     after `return;` and `return y;` [refuse], `break;` and `continue;` at the end of a loop body [refuse],
     a `break;` that ends a switch case [refuse; it fails with `nonempty switch case must end with break`],
     `break;` followed by more code in a loop [refuse], `throw 3;` [refuse],
     `return P { x: 1, y: 2 };` [refuse; the only fixture where `clauseHead` walks past braces to a jump head],
     `case 1: return 5;` [refuse], `switch (x) {` [refuse], `match (x) {` [refuse], a `match` arm `1 => y = 2;`
     [refuse], a `match` arm block opener `1 => {` [refuse], the `}` closing an if/else whose branches both
     return (multi-line and one-line) [refuse], the `}` closing a plain else [refuse], `}` then `else` on the
     next line [refuse], `}` then `catch` on the next line [refuse], the `}` closing a try/catch whose parts
     both return [refuse], the `}` closing a catch [refuse], `do {` [accept], `}` then `while (...);` on the
     next line [refuse], `} while (i < 3);` [accept], a bare block `}` [refuse], a split `for (let i = 0;`
     header [refuse], `let p: P = P {` [refuse], `let f = fn(a: i64) -> i64 {` [refuse], a blank line after
     `return x;` [refuse], `switch` close, `match` close, `if` close without else, `while (true) { return 1; }`
     close, a case-body statement before `break;`, `for (...) {`, `fn ls() {`, `@inline fn ls() {`, a
     multi-line call ending `"a");`, `let p: P = P { x: 1, y: 2 };`,
     `let f = fn(a: i64) -> i64 { return a + 1; };`, `} else if (x < 0) {` [all accept]; the `}` closing an
     `else if` without a final else [refuse].
   - The expected verdicts are the prototype's (`sprite_plan_r2/fixtures.cjs`, which compiles each insertion).
     Every insertion that fails to compile is refused, and every accepted insertion compiles. Some refusals
     would have compiled and are expected all the same, because the test is conservative: `break` or
     `continue` in a loop body (at its end or followed by more code), a plain else close, a catch close, a
     bare block close, a `match` arm block opener, a lambda opener, and an else-if close without a final else.
   - **Anchors:** `return sprite(...);`, `let ok = sprite(...);`, `sprite(...); trace("x");` on one line, and
     the id-on-its-own-line layout are not anchor blocks; every block of the shipped carts is one.
   - **Layout:** `after` and `with` copy a canonical anchor's `I` and `C` (HOMEFIRE: rows at column 0, closer
     4 spaces); `caret` uses `ind + 4` / `ind`, or `I = ""` in a cart whose canonical blocks all have column-0
     rows; `newBlock` output parses to the chosen size and fill and is canonical.
   - **New write:** the `text` and `end` of the chosen option put the caret just after the inserted `;`.
   - **Notes:** a target in an `@on_tick` fn, in a fn no `@on_reload` fn reaches, and a cart without
     `@on_reload` each give the 2.5 note; `reachable` follows plain calls and method sugar and ignores calls
     inside comments and strings.
   - **Ids:** the chosen id is the lowest free one; all 64 ids used.
   - **Refusals:** the 1,048,576-byte refusal.
8. **Grid ops:**
   - `flood`: 4-connected, versus a naive reference on 300 random grids; `global` mode.
   - `line`: both ends are included and every step moves to an 8-neighbour (the exact pixels are gated against
     the native in 6.2 item 3; no symmetry is claimed); `rect` outline and filled.
   - Involutions: `flipH(flipH(g))` and `flipV(flipV(g))` give `g`; `rot90` four times gives `g`; `shift` by the
     width or height gives `g`.
   - `resize`: crop, then extend, keeps the top-left; `mirror` point sets.
9. **`litBytes`:** on every function of every cart it equals a reference count: the sum over string tokens of
   the token length minus 7 for raw and minus 2 for plain strings. On HOMEFIRE each `load_sprites_*` is under
   28,000. The `info` bookkeeping of 3.6 (own writes add the body-length delta) gives the same count as a fresh
   `litBytes` after 50 random own writes, re-layouts included.
10. **Static:** `ide_sprite.js` and `ide_sprite_ui.js` contain none of `innerHTML`, `eval(`, `new Function`,
    `document.write`.
11. **Timing (information):** `findAt` per caret position over HOMEFIRE, or the C2 2.14 stand-in while it has
    fewer than 3,000 lines; `scanAll` on HOMEFIRE.
12. **`rowsLoose` and `padRows`** (2.6):
    - Fixtures: ragged rows (`"\nab\nabc\n"`) give rows `ab` and `abc` and `w` 3; uppercase digits come back
      lowercase; spaces, tabs, blank rows and CR LF are skipped as in 2.3; a 40-pixel row is cut to 32; a bad
      character or a bad byte gives `ok` false with the exact 2.3 message, also when it comes after a too-wide
      row; 33 rows give `taller than 32 rows`; an empty body gives `empty`.
    - On every block of every shipped cart, `rowsLoose` gives the same `w` and the same pixels as `parse`.
    - `padRows` on a `row 3 has 7 px, expected 8` body and on a body with one 33-pixel row returns a grid of
      width `w`. `writeBack` with that grid gives a body that parses, is canonical, has width `w`, keeps every
      original pixel of the first 32 columns in place and has clear padding.
    - `padRows` returns `null` for a body that parses, for a body that `rowsLoose` refuses, and for a body that
      fails with any other message (bad char, empty, too tall), so no repair is offered and nothing is written.

### 6.2 Node, per module (the per-module part of `ide_sprite_test.cjs`, both committed modules)

1. **Device parity.** For every block of every shipped cart plus 300 seeded fuzz bodies (uppercase, tabs, spaces
   inside rows, CR, blank rows, ragged, bad characters, 33 wide, 33 tall), build a probe cart that calls
   `tracen(sprite(r"""<body>""", 0))` on frame 1 and draws `spr(0, 0, 0, 0)` over `cls(0)` on frame 1 and over
   `cls(15)` on frame 2.
   - For each pixel, equal values on both frames give that colour; 0 then 15 gives clear.
   - The result must equal `EP.Sprite.parse` exactly.
   - For rejects, the log must contain `0` and `sprite 0: <msg>` with the identical message.
   - The prototype of this check agreed on 370 of 370 bodies and the reviewer's independent parser on 475 of
     475, each on both committed modules.
2. **Insertions compile** (the placement gate). With `opts.where` forced to `caret`, call `insertPlan` with the
   caret on every line of LAST EMBER and HELLO, and on every 10th line of HOMEFIRE. Then also try `with` and
   `after` for every block. Wherever an option is offered, insert an 8x8 block. The cart must load with zero
   error records, and three ticks must run without a trap.
   - LAST EMBER and HELLO run on both modules; HOMEFIRE runs on the wasm EH module only (time).
   - The prototype run took about 5 s (wasm EH) and 16 s (JS) for LAST EMBER plus HELLO, and 23 s for every
     10th HOMEFIRE line plus its 58 anchors.
   - The test prints the number of lines accepted and refused per cart, so a future tightening that refuses
     far more lines shows up.
   - The 6.1 item 7 shape fixtures also run here, on both modules, comparing the verdict with the compile
     result.
3. **Lines match the native.** 200 random `line()` calls inside 32x32, drawn by the `line` native into the
   framebuffer, light the same pixels as `EP.Sprite.line`.

### 6.3 Real-page checks (headless Chrome over CDP, `tools/page_check/sprite_check.mjs`)

A script on the display build's `page_check.mjs` pattern drives the real page in a headless shell (the `HS`
environment variable). It starts its own node `http` static server on HTTP port 9551 and the shell with CDP port
9553 (overridable with `PORT` and `DBG`; in `page_check.mjs` 9541 is likewise the HTTP server and 9543 Chrome's
CDP port), keeps the shell's profile in its own `OUT/.profile`, and runs every check twice: on `index.html` (the
main wasm EH module) and on `index.html#js` (the wasm2js fallback, which the display build's own check never
loads). Landing runs are made by the orchestrator one at a time; a worker pre-running it uses its own port pair
and `OUT` (`docs/planning/plan_PHASE2.md` section 4). Never ports 8765-8768, never the user's browser or Browser
pane.

Each item below is a scripted check where it can be (open and close paths, drawing as synthetic Pointer Events,
undo grouping, hot swap status, focus return, 375 px layout and `scrollWidth`, themes, console errors, bench S6).
Items that need eyes or a real pointer (pen pressure, pinch feel, colour judgement) are listed as "for the user,
in their own Browser pane, when they choose".

- [ ] **Opening and closing.** The chip appears only inside a block; the chip, Alt+P and `#btnSprite` all open
      it, as does New with the caret outside a block. Esc, Close, a cart switch and Revert all close it, and
      focus returns as in 3.1.
- [ ] **Drawing in LAST EMBER.** Draw on `S_ICON`, `S_KINDLE` and `S_HILLS`.
  - [ ] Each stroke changes only that block's rows, as one undo step.
  - [ ] The console shows the new art after the hot swap (status `hot-swapped`).
  - [ ] Panel Undo reverts one stroke, and is disabled once the top undo step is no longer one of this sprite's
        own `sprite` steps (3.6).
  - [ ] After each commit, `document.activeElement` is still the canvas (Chromium; Safari and Firefox if
        available), and the next key press still reaches the panel.
  - [ ] A click on a blank panel area, then an arrow key, moves the keyboard cursor and sends no game input.
  - [ ] Toolbar Undo while the panel is open re-syncs the canvas.
- [ ] **Each tool, mirror and every key of 2.9.** Flip, rotate (disabled on non-square sprites), shift, resize,
      clear; the picker by right click, Alt+click and long press.
- [ ] **Keyboard only.** Tab to the canvas, draw a line and a rectangle with the arrows and Space, pick colours
      with hex keys, Esc. Game keys never fire while the panel has focus.
- [ ] **New sprite.** Each placement option ("after this sprite", "with the other sprites", "at the caret")
      inserts a block that compiles and shows on the console after a `spr()` call is added. The default is
      "with the other sprites" when New is pressed outside a block. The id note appears for a reused id. The
      `@on_tick` note appears for a caret inside `@on_tick`.
  - [ ] HOMEFIRE: a new sprite "with the other sprites" gets column-0 rows and a 4-space closer, like its
        neighbours.
  - [ ] After Create, no `sprite()` signature card is visible, during the session or after Close; the panel's
        Undo is disabled; the toolbar Undo removes the block and the panel closes with the `gone` note.
  - [ ] Enter in W, H or Id creates one sprite (one undo step). Enter on Cancel closes the form, and Enter on a
        preset button applies the preset; neither creates a sprite. With the panel opened straight on the New
        form, Esc and Cancel both close the panel.
- [ ] **Non-canonical block.** A hand-made one-line sprite opens; the first stroke reformats it, with the
      status note.
- [ ] **Phone, 375 px (Chromium mobile preset).**
  - [ ] Full-screen sheet; 44 px targets; no horizontal scroll (`scrollWidth <= innerWidth`).
  - [ ] Two-finger pan and zoom cancel a stroke started by the first finger.
  - [ ] Long press picks a colour.
  - [ ] Opening does not raise the soft keyboard; the strip is hidden; `ERRORS` shows in the panel status when
        the cart fails to compile.
  - [ ] Resizing across 600 px with the panel open (both ways) keeps it open on the same sprite as the same DOM
        node, switches between the overlay and the sheet, and keeps focus in the panel.
  - [ ] The **Edit pixels** chip is never visible while the panel is open.
- [ ] **Themes.** Dark, light and both `data-theme` overrides: every control uses tokens, focus rings are
      visible, and the checker is distinct from palette 5, 6 and 7.
- [ ] **The quality ladder.** During 40 strokes on the largest HOMEFIRE sprite the ladder's window statistic over the
      frames drawn at the starting look stays under max(20 ms, 1.25 x the idle frame time), the ladder's threshold once
      its floor has learned the idle cadence (a freshly reset ladder trips at 20 ms), and the idle frames afterwards,
      at the starting look, are back under it. Under heavy load from other headless page checks (1-minute load 7-32)
      it still false-fails about 3 runs in 10; the failing line prints the load.
      The ladder's level itself is not the criterion: it moves with load from other processes (the display build
      exposes the renderer).
- [ ] **The toolbar.** Screenshots of the toolbar at 980, 1100, 1272 px and 375 px with `#btnSprite` added, saved
      for the user (decision U1 in 13), never judged by the script.
- [ ] **Bench and console.** Bench S6 runs on both widths and prints its rows (time is information;
      `sprite_check.mjs` checks that it finishes and that the text round trips, 15.1). No console errors. The C2 E
      browser checks still pass for typing, undo and find.
- [ ] **Read-only.** The `#mock` page before a cart loads, or the no-console fallback, opens the panel with
      tools disabled.

---

## 7. Sequencing and waves

| Wave | When | Who | Content |
|---|---|---|---|
| S0 | start of the sprite track | S | one docs commit: this delta into the plan (`docs/planning/plan_PHASE2.md`, commit S0) |
| S1 step 0 | before S1.1 | S | check that every surface of the 2.8 "Surfaces this plan relies on" table exists, plus `#docsKeys`, `#btnUndo`/`#btnRedo` and `#btnGoto`, and that neither `.editor-wrap` nor any ancestor of it sets a property that creates a containing block for fixed elements or a stacking context (the 2.10 rule and property list). They all pass at `81ef31a` and on the display build. A missing required item stops S1 and is reported |
| S1.1 | after S0 | S | the `h.peek` and `ext.peek` patches re-cut on the landed files, and their tests |
| S1.2 | after S1.1 | S | `ide_sprite.js` + the script tag + `#btnSprite` + app.js `opts` and `palette()` + memoised `loadSpriteUI` + chip CSS + `ide_sprite_test.cjs` and its gate line |
| S1.3 | after S1.2 | S | `ide_sprite_ui.js` + panel CSS + `ide_sprite_ui_test.cjs` + `sprite_fake_dom.cjs` + its gate line + `sprite_check.mjs` |
| S1.4 | after S1.3 and the music core commit | S | the guide part + the README pass + Docs > Keys + `node tools/embed_console_docs.cjs` |
| S1.5 | after S1.4 | S | bench S6 and the budget numbers (4), on a quiet machine |
| S2 | after S1 | I | the real-page checks of 6.3; the RC and C2 deltas (2.8, 2.9) and the 2.1 rule for shipped carts written into those plans; a results section appended here; Pages and artifact publish only if the user asks. The artifact must include the lazy `ide_sprite_ui.js`, which `index.html` does not name |

Each S1 step ends in a small local commit (the commit rule at the top). After each step the common gates of
`docs/planning/plan_PHASE2.md` run: both node versions, embed `--check`, and the page checks for steps that touch
`app.js`, `index.html` or `console.css`.

No module rebuild, no `console/web_module_inputs.txt` change, no golden change: the console core and the carts
are untouched.

---

## 8. Risks and mitigations

| Risk | Mitigation |
|---|---|
| Collisions with C2's in-flight edits to the same page files | the start condition; S1 is one sequential agent |
| The display build and the music core edit the same page files | one writer per shared file at a time; S1 is written on the rebased files (`docs/planning/plan_PHASE2.md`) |
| A panel undo silently undoes hidden code edits | own-step rule through `ext.peek` (3.6); toolbar Undo unchanged |
| Writes reformat or re-indent text the user did not touch | the canonical layout keeps each block's own indents; reformatting happens only on a real change of a non-canonical block; tests 6.1 items 1, 2, 4 |
| The panel's parser disagrees with the device | 6.2 item 1 parity gate on both modules (prototype: 370 of 370; reviewer: 475 of 475) |
| Edited art does not show live | it shows only if the loader runs from `@on_reload` (RC 2.6); all shipped carts do; New defaults to "with the other sprites", and the form warns for `@on_tick` and unreached functions (2.5); the guide says so; paused carts show it on the next drawn tick |
| A new sprite is inserted where the cart no longer compiles | the token-level `okAfter` test and anchor-block rule of 2.5, measured with 0 failures on every accepted line of the carts and on 42 shape fixtures; the 6.2 item 2 gate; contingency 9.6 |
| The symbol index (4-17 ms on HOMEFIRE) lands on an input path | it runs only after the first paint, at idle after foreign edits, and when the New form opens; own writes update `info` by exact deltas (2.7, 3.6); budgets in 4 |
| A compile in the middle of a drag stalls drawing (HOMEFIRE on wasm2js about 100-350 ms) | strokes join samples with `line()`, so no pixels are lost; contingency 9.3 |
| Long painting sessions push old code steps out of the 1,000-step history (C2 F2 caps) | one step per operation, minimal diffs; documented in the guide |
| HOMEFIRE near its limits (32,523 of its 45,000 ops (CART2 2.12) at `29fe4e1`; the music step after the tools adds ops and literal bytes; per-function literals) | rows at column 0 are kept; 2.4 warnings; the device cap check |
| The scratch HOMEFIRE generator (`gen_sprites2.py`) would overwrite hand edits if re-run | after HOMEFIRE lands the repo cart is the truth; G is told in the S2 results |
| Alt+P clashes on some browser or layout | consumed only inside the textarea; contingency 9.1 |
| Phone gestures (draw vs pan vs pick) misfire | snapshot cancel on a second pointer or a long press; tested in 6.3 |
| The palette is not available when the module failed or has not loaded | the `.pal-N` computed-colour fallback |
| The lazy file fails to load (an artifact host quirk, CSP) | logged; contingency 9.2 |
| Screen readers cannot see canvas art | the source text is the accessible form; live readout; keyboard cursor |
| Private-source and originality rules | 1.3; the C2 1.4 greps run by hand by S and I |

---

## 9. Pre-decided contingencies and cut order

1. **Alt+P is taken** in a tested browser or layout: drop the shortcut. The chip and the button remain, and
   `aria-keyshortcuts` is removed.
2. **The lazy load fails on a host:** load `ide_sprite_ui.js` with a static script tag after `ide_sprite.js`.
   The DOM is still built only on the first open, so boot stays within 4.
3. **Mid-stroke compile stalls are visible** (more than 100 ms during a drag on wasm2js in 6.3):
   - hold the compile from `pointerdown` (`ext.holdCompile(true)`) to the commit;
   - if the operation turns out to be a no-op, call `ext.holdCompile(false)` and then `opts.compileNow()` iff
     the panel wrote within the previous 2 s, so the earlier stroke's compile is never lost.
4. **The phone sheet tests badly** (a visual-viewport problem): drop the phone media rule of 2.10, so phones
   get the desktop overlay too, with the side previews hidden.
5. **The caret hook misses its budget on HOMEFIRE:** update the chip from an idle callback 120 ms after the last
   caret event instead of every frame.
6. **An insertion that `okAfter` accepts fails to compile** (6.2 item 2 or a fixture fails). The shapes that
   were known to fail (jumps, `switch` and `match` heads and bodies, jump-ending if/else, try/catch and bare
   blocks, `else`, `catch` and `while` tails, argument lists) are already refused by 2.5.
   - Find the statement shape of the failing line, add it to the refusal rules of `okAfter` as a token pattern,
     and add it as a 6.1 item 7 fixture. The option is then not offered, and the other options still are.
   - If a shape cannot be told apart by tokens, remove the `caret` option for every line whose `clauseHead`
     has that head. `with` and `after` remain.
   - Never relax the gate.

**Cut order** if time runs short (first cut first):

1. the preview background chooser;
2. Rotate;
3. Mirror Y;
4. Resize (New still sets the size);
5. the Pad rows repair (the message stays); `rowsLoose`, `padRows` and 6.1 item 12 go with it.

Never cut: open, parse, write-back and undo; pencil, eraser, fill, picker, line and rectangle; flip and shift;
mirror X; zoom, grid and the 1x preview; New; keyboard drawing; touch drawing with pinch, pan and long press;
the tests of 6.1 (except item 12 when cut 5 is taken) and 6.2.

---

## 10. Done when

- [ ] `bash tools/check_console_web.sh .` exits 0 under node 26.5.0 and 20.18.1, with `ide_sprite_test: PASS`,
      `ide_sprite_ui_test: PASS` and `ide_logic_test: PASS` (the first covers all of 6.1 and 6.2).
- [ ] 6.1 item 1 holds on every block of LAST EMBER, HELLO and the real HOMEFIRE; 6.2 item 1 agrees on every
      body on both modules.
- [ ] `HS=<headless shell> OUT=<own folder> node tools/page_check/sprite_check.mjs .` passes on both modules (the
      page and `index.html#js`; HTTP 9551, CDP 9553), and the display build's `page_check.mjs` still passes.
- [ ] The budgets of 4 are met; the numbers are written into the S2 results.
- [ ] Both C2 1.4 private-name commands print nothing for the files of section 5 (run by hand).
- [ ] No commercial console, fantasy console, game or tool name appears in `web/console/ide_sprite.js`,
      `web/console/ide_sprite_ui.js`, the guide part or the lines S added to the other section 5 files. Check by
      hand with a case-insensitive grep for the marks RC 1.3 lists and the tool names of section 12; it prints
      nothing.
- [ ] Every file written is ASCII (the RC 4.B.13 `tr` check).
- [ ] `git status` shows only the section 5 files changed by S.
- [ ] The guide part exists, and Docs > Keys lists 2.9. `ide_docs_data.js` is fresh
      (`node tools/embed_console_docs.cjs --check` exits 0).

---

## 11. Later: the sprite sheet view (optional) and other follow-ups

**Sprite sheet view.** A **Sheet** button in the panel header switches the stage to a list of every sprite in
the cart. It needs only `scanAll`, `resolveId`, `parse` and `litBytes` (all in 2.6), so it is UI-only work in
`ide_sprite_ui.js`.

- **One card per block, in file order.** Each card shows:
  - a thumbnail at 2x, on the chosen preview background;
  - id and name, size and line;
  - flags: `same id as line <l>`, `id ?`, `id out of range`, or the device message for a block that does not
    parse.
- **A summary line:** `41 of 64 ids used; free: 41-63`, plus each sprite function's literal bytes against
  28,000 / 32,768.
- **Interactions.** Clicking a card opens that block in the editor and moves the code caret to it (`ext.reveal`).
  Arrow keys move between cards, and Enter opens one. The list is a `role="listbox"`.
- **Budget:** `scanAll` plus parsing 64 blocks plus thumbnails, at most 25 ms on HOMEFIRE. Thumbnails are drawn
  lazily as they scroll into view.
- **Tests:** card data equals `scanAll` on every cart, and the free-id summary matches `usedIds`.
- **Optional:** select two or more cards to preview them as an animation (frames every N ticks, N 4..30).

**Other follow-ups, not in this build:**

- a rectangular selection with move, copy, flip and paste;
- onion skin (another sprite at 30% under the canvas, for frames such as Wick's walk A and B);
- a tile preview (3x3 repeat) for floor tiles;
- a `pal()` remap preview, to see HOMEFIRE's wall and floor styles (C2 4.G.6);
- inserting a named `const S_NAME: i64 = <id>;` together with a new sprite;
- importing a PNG with nearest-palette fitting (needs a file input and a decoder, and must keep RC 4.B.1's
  no-download rule);
- a "draw on the console screen" mode.

---

## 12. Research notes (sources and licences; ideas only, nothing copied)

| Source | Licence | Ideas used or rejected here |
|---|---|---|
| TIC-80 sprite editor wiki, https://github.com/nesbox/TIC-80/wiki/sprite-editor (project https://github.com/nesbox/TIC-80) | MIT | used: number of tools kept small, `[` and `]` to step colours, mirror-drawing toggles, flip and rotate of the whole sprite, wheel zoom. Rejected: number keys for tools, because our hex digits pick colours (2.9) |
| PICO-8 manual, https://www.lexaloffle.com/dl/docs/pico-8_manual.html (sprite editor section) | proprietary; reference only, no branding or UI copied | used: right click picks a colour, shifting the sprite with wrap. Rejected: a separate hex view (the code editor already is one) |
| Pixelorama, https://github.com/orama-interactive/pixelorama | MIT | used: indexed-colour mode as the only mode, mirror drawing, per-mouse-button roles. Later: onion skin, tile mode |
| Piskel, https://github.com/piskelapp/piskel | Apache-2.0 | its README says it has no mobile support, so touch has no prior art in these tools and gets its own rules (3.7) |
| MDN, Pointer Events multi-touch interaction, https://developer.mozilla.org/en-US/docs/Web/API/Pointer_events/Multi-touch_interaction | CC-BY-SA 2.5 (MDN prose) | a pointer cache keyed by `pointerId`, `touch-action: none`, `setPointerCapture`, `pointercancel` as `pointerup`, re-baseline on count changes. The pinch math of 3.7 is our own derivation |
| WCAG 2.2: 1.4.1 Use of Color, 1.4.11 Non-text Contrast, 2.1.4 Character Key Shortcuts, 2.5.8 Target Size (Minimum), https://www.w3.org/WAI/WCAG22/Understanding/ | W3C Document License | non-colour selection marks, 3:1 focus and selection rings, single-key shortcuts only on focus, 24 px minimum (44 px on phones) |
| Ember Pocket itself: `n_sprite` in `console/core/console_device.cpp`, RC 2.6, C2 2.13 | this repo | the parser of 2.3 and every message; the edit path, history and parts registry |

Not verified by fetch, so treated as open and decided by our own tests: the touch and long-press behaviour of any
other editor, and flood-fill and onion-skin UX details.

---

## 13. Decisions for the user

**Ruling (user, 2026-12-08): use the defaults.** Every row below takes its default. This also gives the
user's OK for S1 (section 7), which still waits for C2 E (step EZ) and C2 integration to land. S0 (scratch) may
run now. The music kit follows this plan (plan_MUSIC_KIT.md 10, decision 5).

Each row has a recommended default; S1 proceeds on the defaults unless the user says otherwise.

| # | Question | Default (recommended) | Alternative |
|---|---|---|---|
| 0 | What does "caret inside a sprite block opens it" mean? | the caret shows an **Edit pixels** chip; the chip, Alt+P or the toolbar button opens the panel (1.4) | the panel opens by itself whenever the caret enters a block (it would cover the code while rows are typed by hand) |
| 1 | When does the panel write the text? | after every finished operation (live reload, one undo step each) | an **Apply** button that writes once per session (no live reload while drawing) |
| 2 | Phone layout | full-screen sheet with in-panel previews | a split that keeps the console screen visible above a smaller canvas |
| 3 | Open shortcut | Alt+P | no shortcut (chip and toolbar button only) |
| 4 | New-sprite id | numeric literal, lowest free id | also insert a named `const S_<NAME>` at the top of the cart |
| 5 | Sprite sheet view (11) | later | in this build (adds about one day of UI work and the tests of 11) |
| 6 | Start | after the display build landed (it has: natives 40 and 41 on this branch); the music core lands mid-track at a hand-over | none: starting earlier would collide with the display build's edits to the shared files |
| 7 | Where New puts a sprite by default | "with the other sprites": after the last sprite in the function that loads the most sprites, so the new art hot-swaps like the rest. When New is pressed on an open sprite, "after this sprite". "At the caret" is offered whenever the caret's line is a safe spot | "at the caret" by default (the earlier draft), with "with the other sprites" as the alternative |
| 8 | The panel's Undo right after New | disabled; the code editor's Undo (toolbar or Ctrl/Cmd+Z) removes the new sprite, and the panel closes | enabled: the panel's Undo removes the new sprite and closes the panel |

**U1 (open, phase 2): toolbar wrapping with the new Sprite button.** The display build already widens the toolbar
("Screen: Soft LCD" is 16 characters), and `#btnSprite` adds one more button, so the toolbar wraps more between
980 and 1,272 px and on phones. Default: ship the button as pinned (after `#btnGoto`) and show the user the S1.3
screenshots at four widths (6.3). If they dislike the wrap, render two or three fixes on their real layout (for
example a shorter Screen label, the Sprite button folded into the code chip only, or Find/Go to/Sprite grouped
behind one control) and let them pick by eye.

---

## 14. Review notes (independent review 1)

The review verdict was `needs_fixes`: 2 majors and 7 minors in the part that reached the planner. That text was
cut off in the middle of the fix for minor 9 (it ends at "define whet"). The rest of the review (one more minor
with seven smaller gaps, and one nit on the evidence table, numbered 9 and 10 in the text the follow-up
received) was applied in a follow-up pass on 2026-12-08. Rows f1 to f8 record it; the f labels avoid a clash
with row m9. Nothing was rejected outright; where an alternative fix was offered, the note says which one was
taken and why.

| # | Review item | Outcome | Where |
|---|---|---|---|
| M1 | Placement rule 1 inserted code that does not compile (8 of 385 LAST EMBER lines, 272 of 2,236 HOMEFIRE lines); the gate sampled every 50th line | **Fixed, and extended beyond the proposed tightening.** See the M1 note below the table | 2.5, 6.1 item 7, 6.2 item 2, 9.6, measured table |
| M2 | The symbol index (`indexFor` + `fnAt`, up to 17 ms p95 on HOMEFIRE) was needed on the caret path (chip label), the commit path (literal warning) and on re-sync (title) | **Fixed.** The chip label uses `idText` only. `describe` runs once per open, after the first paint. Own and foreign edits are pinned (`writing` and `stepping` flags). Own writes update `info` by the exact body-length delta. Foreign edits mark it stale and re-describe 300 ms later. The commit skips the literal check while `info` is stale. The title's line comes from `lineOf` over the cached line starts. `scanAll` reuses `idx.toks`. Budgets: open excludes `describe`; `describe` <= 25 ms p95 at idle; the New form <= 30 ms | 1.4, 2.2, 2.4 step 4, 2.7, 3.1, 3.6, 4 |
| m3 | `findAt` step 1 admitted any line containing `sprite`, and step 3 could build 12,288-character windows | **Fixed as proposed**: `/\bsprite\s*\(/` or `"""`, and null when the first `r"""` is more than 2 lines below `O`. Also added a per-version memo in the hook, because the reviewer measured windowed calls at p95 0.13 ms against the 0.1 ms budget | 2.2, 4 |
| m4 | `findAt` missed the id-on-its-own-line and shared closer/opener layouts; the equivalence test hid it | **Fixed with both halves.** The shared-line layout is handled: the window is extended through the next block's closer. The id-on-its-own-line layout is declared outside the pinned coverage (null on the id line, found on the closer line). Covering it would need a look across lines on every caret move in code, and no cart uses it. The equivalence test is restricted to covered lines, and both layouts are fixtures | 2.2, 3.10, 6.1 item 6 |
| m5 | Surfaces used but not pinned in C2 2.13 (`ext.layer`, `metrics`, `undo`/`redo`, `buffer`, `EP.Sym.*`); `byName` is a `Map`; `value` cut to 60; the chip read `scrollLeft`/`clientWidth` directly | **Fixed.** 2.8 now has a "Surfaces this plan relies on" table with the current signatures. The chip uses `ext.metrics()` and `ext.caretRect` at line starts, which gives the ASCII path and needs no mirror | 2.2, 2.7, 2.8 |
| m6 | C2 artifacts named as if they existed; F8 may be cut | **Fixed.** Docs regeneration and `--check` are conditional on F8. The script tag goes after the last `ide_*.js` tag. The button goes after `#btnGoto`, else after `#btnRedo`. Section 5 says the C2 gates "will run" `ide_logic_test.cjs`. New S1 step 0 checks every surface and artifact first | 1.2, 2.8, 5, 6.1, 7, 10 |
| m7 | New blocks did not match HOMEFIRE's layout; rule 1 could target `@on_tick` or a fn not reached from `@on_reload` | **Fixed as proposed.** A canonical anchor's `I` and `C` are copied. "With the other sprites" is the default when the cart has sprites ("after this sprite" first when New is pressed on an open block, which is the old rule 0). A reachability walk at form open drives the `@on_tick` and unreached-fn notes. Added as user decision 7 | 2.1, 2.5, 13 |
| m8 | The literal cap is exact, not "likely" | **Fixed, with two corrections from the source.** The test in `thin_lower.cpp` is `>` 32,768, so exactly 32,768 compiles. The device record continues past the reviewer's quoted text (`; use fewer/smaller literals or split the function`), so the plan pins "contains". `litBytes` (raw length - 7, plain - 2) is exact for slice literals without escapes, which covers every sprite-loading function. Otherwise it is an upper bound, because escapes decode shorter and literals converted straight to a `string` handle get no buffer (`thin_lower.cpp`). The status now says the function will not compile | 2.4 step 4, 2.6, 6.1 item 9, measured table |
| m9 | After New, the assist part arms its signature card (the inserted text holds `(` and `,`), and panel Undo after New depended on where the diff landed | **Fixed with the first option**: the caret goes after the inserted `;`, so the assist part's next caret update disarms the card. The other option (the assist part ignores kind `sprite`) was not taken, because `ide_assist.js` is on this plan's not-touched list. New is recorded as `sprite-new`. The truncated part of the fix asked to define whether panel Undo is enabled after New: it never is (user decision 8 has the alternative) | 2.5, 3.6, 6.3, 13 |
| f1 | Review item 9(a): the Pad rows repair needs a lenient row reader that the 2.6 API lacks | **Fixed.** `rowsLoose(body)` is in 2.6 with seven pinned rules: rows of any width, pixels past the 32nd cropped, a stop with the 2.3 message at any bad byte, and a refusal past 32 rows. Pad rows is offered only when `parse` fails on a width message and `rowsLoose` reads the whole body, so a sprite is never written cut short. 2.4 step 1 now says a body that does not parse is never "equal". New 6.1 item 12 tests it (appended, so the item numbers cited elsewhere stay) | 2.4, 2.6, 3.1, 3.10, 6.1 item 12 |
| f2 | 9(b): `open()` called `findAt` without the highlighter argument | **Fixed** in all three calls: `open()` step 2, the New write (2.5) and re-sync step 2 (3.6) pass `ext.lex`, as 2.2's signature requires | 2.5, 2.7, 3.6 |
| f3 | 9(c): section 4 says boot builds no DOM, but 2.7 created the chip at attach | **Fixed.** The chip is created in `ext.layer` the first time it shows; the boot row of 4 says so | 2.7, 4 |
| f4 | 9(d): nothing hid the chip while the panel is open | **Fixed.** `open()` hides it first, the caret handler keeps it hidden while the panel is open, and it shows again on the first caret event after close. A 6.3 check is added | 2.7, 6.3 |
| f5 | 9(e): crossing 600 px with the panel open was undefined, because its parent was `.editor-wrap` or `body` | **Fixed as proposed.** The panel is always a child of `.editor-wrap`, and a media query alone switches between the absolute overlay and the fixed sheet. That needs no containing block or stacking context on `.editor-wrap` or its ancestors. Checked in `console.css` on 2026-12-08: `.work-col`, `main.grid`, `.page` and `body` set no property that creates a containing block for fixed elements or a stacking context (the second follow-up widened the 2.10 list of examples to include `opacity`, `isolation`, `backdrop-filter`, `container-type` and others). S1 step 0 checks again, and 6.3 gains a resize check | 2.10, 6.3, 7 |
| f6 | 9(f): "the handler returns early for input/select" conflicted with "Esc cancels" in the New form | **Fixed.** In an input or select the panel handler ignores every key except Esc. The New form's own `keydown` listener handles only Esc, which acts as Cancel and stops propagation. Enter is left to the browser (changed after the second follow-up review): Create is the only submit button, one `submit` listener calls `preventDefault()` and runs Create once, and every other button in the form (Cancel, the presets) is `type="button"`, so Enter on them creates no sprite. Also pinned, because the old text left them open: Cancel closes the panel too when no sprite was open behind the form, Esc with the New form open acts as its Cancel, and Esc in the footer's W or H input follows the Esc row | 2.5, 2.9, 2.10, 6.3 |
| f7 | 9(g): 6.1 item 1 makes the canonical layout a gate on every shipped cart, but no rule told cart authors | **Fixed.** 2.1 states the rule in plain words. I writes it into RC 2.6 and C2 4.G.6 at S2 (2.8, section 5, 7), and the guide part states it (section 5) | 2.1, 2.8, 5, 6.1 item 1, 7 |
| f8 | Review item 10 (nit): the evidence table | **Parity:** the prototype run was re-done with all four carts: **370 of 370** on both committed modules (70 cart blocks plus the same 300 fuzz bodies, 44 rejects), where it had said 368 over 68 blocks (HELLO and the placeholder were left out). The reviewer's `parity.cjs` and `parity_h.cjs` re-run: 475 of 475 on `ember_console.js` and on `ember_console_js.js` (70 cart bodies, 60 rejects). Changed in the measured table, 6.2 item 1 and section 8. **HOMEFIRE size:** this plan already said 156,581 bytes (156,341 appeared nowhere). That is the size of the snapshot `.../musickit/review_sprite/homefire_work_snapshot.ember`, which the measured table now names. The live work cart is still being edited by C2 wave 1: it was 159,128 bytes at 09:04 on 2026-12-08, with the same 55 blocks and 28 sizes (the note under the measured table). **Sizes** (from `scan.cjs`): HOMEFIRE has 28 sizes, 3 to 32 wide and 2 to 32 tall; the tall ones are 8x28, 16x28, 16x32 and 24x32. LAST EMBER's range had the same gap (8x12 and 9x12 are taller than 32x10), so it now gives widths and heights too. **Research notes (12), the Apache-2.0 editor's row:** its README (fetched 2026-12-08) has one sentence on mobile and nothing on tablets; the row now says "no mobile support" | measured table, 6.2, 8, 12 |

**M1 in detail.** The reviewer proposed refusing a `;` line whose statement starts with `return`, `break` or
`continue` (after a `case` label), and a `{` line that opens a `switch`. That tightening removed every failure
in the shipped carts. Reading `src/sema.cpp` (the unreachable-code guard in `check_block`) and `src/parser.cpp`
shows more shapes that fail and that the carts happen not to contain:

- `throw`;
- the `}` that closes an if/else, a try/catch or a bare block whose branches all jump, which sema counts as a
  jump;
- a `match` head and its arms;
- a `}` followed by a `catch` or `while` tail;
- a `for` header split across lines.

Each shape was compiled as a fixture against a copy of the committed wasm EH module
(`.../musickit/sprite_plan_r2/fixtures.cjs`). The plan now pins:

- a token-level `okAfter`: function bounds tested at the end of the line; the lexer state after the line; the
  last token `;`, `{` or `}`; no `else` or `catch` next;
- per-kind rules through `clauseHead`, which also recognises struct literals and lambdas, and through the
  enclosing block;
- an allowlist for `{` heads, as the review's fix suggested for unknown shapes.

The anchors of rules 0 and 2 (now the `after` and `with` options) count only when the `sprite(...)` call is the
whole statement. Two hidden conditions of the reviewer's harness are replaced by stated rules:

- Lines that start inside a raw string, such as a closer line `""", S_X);`, are allowed, because the test looks
  at the state after the line and its last token.
- `fnAt` is evaluated at the end of the line rather than one character into it, so the `fn ... {` line
  qualifies.

The measured runs cover both choices: 0 failures on every accepted line of LAST EMBER (409), HELLO (22) and the
HOMEFIRE snapshot (2,195), plus all 70 anchors. The gate now forces the `caret` option on every line of LAST
EMBER and HELLO and on every 10th HOMEFIRE line (wasm EH), and tries `with` and `after` for every block. The test
deliberately refuses some lines that would compile; 6.1 item 7 lists them as expected refusals.

**Second follow-up review (2026-12-08).** Its findings were fixed as follows:

- **HOMEFIRE figures.** The live work cart is still being edited by C2 wave 1, so "unchanged" in row f8 was
  wrong. The measured table and row f8 now name the 156,581-byte snapshot as the measured file and give the
  live size with its time.
- **Enter in the New form.** A form-level Enter handler would also have fired on Cancel and the preset
  buttons. Enter is now left to the browser: Create is the only submit button, one `submit` listener runs
  Create once, and the form's `keydown` listener handles only Esc (2.5, 2.9, 2.10). 6.3 checks Enter on Cancel
  and on a preset.
- **Esc row.** With the New form open, Esc acts as its Cancel, so it closes the panel when no sprite was open
  behind the form (2.9).
- **`padRows`.** The Pad rows decision and padding moved into a pure `EP.Sprite.padRows`, which the UI calls
  and 6.1 item 12 tests (2.6, 3.1, 3.10, 9).
- **Containing blocks.** The 2.10 ancestor check now covers every property that creates a containing block for
  fixed elements or a stacking context, with examples; `console.css` sets none of them today.
- **Plain-words rule.** 2.1 now also says: no blank lines between rows, and LF line endings.

**Integrator follow-up (2026-12-08).** The pass-3 review left one minor and three nits, fixed by the integrator:
- Section 8's HOMEFIRE risk row gave a stale size. It now gives the live work copy (159,128 bytes at 09:04)
  against the 160,000-byte self-cap.
- The New form has `novalidate`. 2.5 now pins the W, H and Id field checks and their notes, and 2.9 points to them.
- `padRows` no longer claims a sprite is never cut short. A body with a row wider than 32 px is cropped, and the
  action label says so (2.6, 3.1).
- S1 step 0 (section 7) now uses the full 2.10 rule: `.editor-wrap` itself and its ancestors, and containing
  blocks for fixed elements.

**Phase 2 delta (2026-12-09).** The edits of `sprite_editor_delta.md`, one line each, with the row of the phase 2
tools map that raised it. The display build has landed on the branch, so S1 starts on its text.

- E1: status line names this revision (no map row).
- E2 (S-25): commit rule; node 26.5.0 and 20.18.1; python with `-I`.
- E3 (no map row): start condition; the display build landed; the music core hand-over.
- E4 (S-23): HOMEFIRE figures at `81ef31a`; two new measured rows.
- E5 (no map row): the music natives land between S1.3 and S1.4.
- E6 (S-19): the F8 condition dropped from 1.2.
- E7 (S-23, W-S6): 190,000-byte limit; file sizes 41 KB and 60 KB.
- E8 (W-S7): test hooks are not API; Alt+P is ignored while composing.
- E9 (S-10, S-11): no kind list in `editor.js`; `editor.diff` re-cut at S1.1.
- E10 (S-4 to S-7, M-7): memoised `loadSpriteUI`; new `palette()`; the dev shim is not shipped.
- E11 (S-1, D-S2): the landed script order.
- E12 (W-S1): the sprite CSS is inlined into `console.css` between two fence comments.
- E13 (S-20): one README pass in S1.4.
- E14 (S-12): `ext.view` joins the surfaces table; the other new ext members.
- E15 (S-3): the Keys rows go in `#docsKeysTable`.
- E16 (S-13): `.ide-spr` at z-index 8; two rule-block checks in the UI test; swatches show the raw palette.
- E17 (S-23): 5,343 lines and 58 anchors; budgets measured on a quiet machine in S1.5.
- E18 (S-11, S-18, S-19, W-S2, W-S3): file table; the standalone test files; the two gate lines.
- E19 (S-24, D-S1, D-S7): real-page checks, headless over CDP, both modules; ladder and toolbar checks.
- E20 (S-17): the LOAD list moves to `ide_sprite_test.cjs`.
- E21 (S-27): the `zsprite` null fixture; depth maps are not edited.
- E22 (S-23, D-S8): the per-module part lives in `ide_sprite_test.cjs`; 58 anchors.
- E23 (S-26): waves S0 to S2 as phase 2 commits; step 0 passes.
- E24 (S-23): the HOMEFIRE risk row; a new risk row for shared page files.
- E25 (no map row): done-when items for the new gates and checks.
- E26 (no map row): decision 6 updated; open item U1.

---

## 15. Results (written at S2)

### 15.1 Landed commits and the budgets of 4

| Step | Commit |
|---|---|
| S1.1 | `140b39d` console web: history and editor peek for the sprite editor |
| S1.2 | `28809c2` console web: the sprite editor engine and its code chip |
| S1.3 | `4217afa` console web: the sprite editor panel (and `b175ddd`, the page check's drag and hot-swap wait) |
| S1.4 | `a97fc0e` docs/guide: drawing sprites with the pixel editor (and `e093203`, where focus goes when the editor closes) |
| S1.5 | `c3797da` console web: sprite bench S6 and its numbers |

Gates at S1.4: C passed on node 26.5.0 (199 s) and node 20.18.1 (330 s), 112 ABI checks each, `ide_sprite_test` 58 s and 110 s;
Pd passed; Ps 390 checks, 0 failed (load 6-9). At S1.5: C 170 s and 280 s (`ide_sprite_test` 51 s and 92 s), Ps 410 checks (the 20
new ones are bench S6 at 900 and 375 px), load 5-7. The fallback module (`?js=1` in the bench) was run once by hand and prints
the 39 S6 rows; `sprite_check.mjs` runs the bench on the main module only.

Machine: headless Chrome 151 (the shell), desktop 900 px and phone 375 px (mobile emulation, device pixel ratio 2), HOMEFIRE at
5,343 lines and 182,028 characters. `performance.now()` in this shell steps 0.1 ms, so p95 values move in 0.1 ms steps. The
figures are the quietest run (1-minute load 2.7 before and 2.6 after; the machine was at 5-7 for most of the track and 20 for a
while), at 900 px unless noted:

| Budget of 4 | Limit | Measured (p95 unless noted) | Verdict |
|---|---|---|---|
| Hook alone per caret move (40 moves, 58 blocks) | avg <= 0.05, p95 <= 0.1 ms | avg 0.02-0.03 ms; p95 0.1 ms | avg ok; p95 is one clock step, so it cannot be decided against 0.1 |
| Combined `stats().featMs` per caret move | <= 0.2 ms | p95 0.2-0.3 ms (avg 0.20-0.22) | borderline: 0.2 ms is two clock steps, and about 0.1 ms of each sample is the bench's own edit term |
| Boot, `ide_sprite.js` run time | <= 2 ms | 0.5-0.8 ms | ok |
| First open (cold, HOMEFIRE 24x32) | <= 60 ms | `openMs` 3.9-16.0; onload to painted frame 14.6-26.2 | ok |
| Later opens (10) | <= 15 ms | 2.4 ms | ok |
| `describe` after the paint | <= 25 ms | 0.7 ms (first 0.9-1.3) | ok |
| New form open (40) | <= 30 ms | 1.1 ms (worst 5-9) | ok; the form never needed its contingency |
| `scanAll` over the cart's token list | <= 5 ms | 3.1 ms (1.0-3.1 across runs) | ok |
| Pointer move while drawing | <= 2 ms | 0.8 ms (24x32 fit), 0.7 (24x32 at zoom 20), 0.5 (S_HILLS) | ok |
| Full redraw | <= 4 ms | 0.6 ms | ok |
| Commit, HOMEFIRE 24x32 (increment over a bare textarea) | <= 4 ms | fit zoom 14.4 ms, zoom 20 20.0 ms (runs from 3.8 to 22 ms) | **over** |
| Commit, LAST EMBER S_HILLS 32x10 | <= 4 ms | 2.7 ms (runs 2.0-6.2) | ok at the quiet run |
| Re-sync after an edit (`syncMs`) | <= 1 ms | 0.4 ms | ok |
| Typing elsewhere (C2 S1-S5, A/B back to back) | no change | the same rows miss with and without the sprite part (S5 Tab on 500 lines 43.7-44.1 ms against 42.8-46.9, budget 40) | no change attributable to the sprite part |
| Phone, 375 px | within 2x | every row within 2x except the HOMEFIRE commit (16.3 ms fit, 17.1 at zoom 20, against 8) | commit over |

Panel undo (information): HOMEFIRE increment 7.1 ms (fit) and 11.8 (zoom 20); S_HILLS 2.1 ms.

**Where the commit cost goes.** One whole-body write on HOMEFIRE (24x32) takes `ext.apply` 23 ms and `ext.flush` 4.5 ms. Inside
`apply`, a bare `setRangeText` is 3.4 ms and the layout it forces afterwards is 19.6 ms. A profile puts the self time in
`editor.js reveal()` (about 16 ms per write) and `syncScroll` (3.5 ms); the panel's own functions are small. A bare textarea of
this size pays 20-26 ms of layout for the same edit, so most of a stroke is the browser's layout of a 182 kB textarea. The
spread between runs (3.8 to 22 ms) does not follow the 1-minute load, so the range is the figure, not one number. LAST EMBER
(26 kB) commits in about 7 ms (increment 2-6 ms). No contingency was triggered: strokes stay 40 per run and one undo step each.
Follow-ups, not done: pass `reveal` a cheaper position, or write only the changed rows.

Bench S6: 40 strokes on each of three targets (HOMEFIRE's largest sprite, 24x32, at zoom 6 (fit) and zoom 20, and S_HILLS 32x10 at
zoom 21), every stroke changed the text, 40 panel undos took them all back and the text is restored byte for byte;
`sprite_check` checks that on both widths.

### 15.2 Spec deltas found

1. **No dirty-cell redraw** (3.4 and 4 now say a full repaint of the visible cells once per frame).
2. **The HOMEFIRE commit budget is not met** (above); 4 now states it as measured. C2 2.14's `editor` row has the same shape
   (S5 Tab on 500 lines misses at 43 ms with or without the sprite part).
3. **Bench S6** does more than 4 lists: hook timing, open, `describe`, the New form, the full redraw, undo and the split rows,
   with a bare-textarea pairing for strokes and undos; `?js=1` and `?rows=sprite` (the bench loads both carts itself); at phone
   width its budgets double. Time is never a pass or fail: 6.3's "S6 is within 4" became "prints its rows".
4. **Docs > Keys**: `#docsKeysTable` has no header cells, so the group label is a `td colspan="2"` row (C2 2.13.5 says so). No
   toolbar change (U4 untouched).
5. `sprite_check.mjs` stops whatever holds its debugging port after each module; `tools/display/gl/cdp.mjs` has the same
   exposure (it never returns the child).
6. A **ResizeObserver loop notice** shows in the bench page at 375 px (the panel's own observer on the stage, in the bench's bare
   layout). The real page has none; if it ever does, `fitCanvas` should set the canvas size outside the observer callback.
7. The guide part is "### Drawing sprites with the pixel editor" under section 4 (Sprites); it states the swatch line, the
   layout rule and `@on_reload`. No `APPLIES` row was needed.
8. The README pass added `ide_sprite.js` to both script lists, `ide_sprite_ui.js` to the lazy ones, and a "Sprite editor" paragraph.
9. 4's pointer-move row names 32x32 at zoom 20; the bench measures the largest real sprite (24x32) at zoom 20, and S_HILLS 32x10 at zoom 21.

## State of the boxes (checked 2026-12-26)

36 boxes of this plan are done, although they were never ticked: ff455218, 6a0f3e8a, 3c6de5b9: ide_sprite.js, ide_sprite_ui.js, ide_sprite_test, ide_sprite_ui_test, tools/page_check/sprite_check.mjs. The page check in CI is the running fix/page-checks.
