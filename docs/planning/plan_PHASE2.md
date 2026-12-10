# Phase 2 implementation plan: finish the editor tools, add the music natives, then music in both games

Status: phase 2 spec, 2026-12-09, revised the same day after an adversarial review (its items are answered here
and in `plan_MUSIC_KIT.v2.md` 12.4). Read-only planning; nothing in the repo was edited. This is the
commit-by-commit plan for the whole phase; it lands as `docs/planning/plan_PHASE2.md` in commit S0, so the other
plans can cite it. Its two companions are `plan_MUSIC_KIT.v2.md` (the music contract; it replaces
`docs/planning/plan_MUSIC_KIT.md` in commit M0) and `sprite_editor_delta.md` (the edits that make
`docs/planning/plan_SPRITE_EDITOR.md` land on today's code; commit S0; the file itself stays on the wip branch, P2,
and SE section 14 lists its edits). "MK 2.3" means section 2.3 of the music plan, "SE" the sprite plan, "E7" an
edit of the sprite delta.

**The request** (the user, 2026-12-09, verbatim): "we need to finish up the editor work and a music synth system
(to avoid using audio files) for our console api. After that we can start adding music to both games."

**Basis.** Branch `claude/wasm-retro-console` after the display build landed on `69974e9` (natives 40
`backlight` and 41 `light`, P1); wave 0 of both tools on the local branch `wip/editor-tools-wave0`; the phase 2
designs and prototypes under `$SCRATCH/phase2/` (copied to the wip branch, P2).

---

## 0. Rules for every worker

- **Commit as you go.** One small local commit per row of section 3, each after its gates pass; the message says
  what and why, and ends with the attribution lines the session gives. Pushing and publishing (Pages, the
  artifact) ask the user first.
- **Never** run `arch -x86_64` or any x86_64 binary; never `git stash`, `git reset --hard` or `git clean`; never
  switch the shared worktree to another branch.
- **Never** use the user's browser, the Browser pane or ports 8765-8768: the user plays the carts in the pane and
  saves are per origin. Real-page checks run in a headless shell over CDP on the ports of section 4.
- **One writer per shared file at a time** (section 2). Workers develop in their own worktrees on local branches
  (`p2/sprite`, `p2/core`, `p2/twin`, `p2/page`, `p2/games`); the orchestrator lands a commit by rebasing it on the
  branch tip, re-running its gates on the rebased tree and fast-forwarding `claude/wasm-retro-console` in the
  shared worktree.
- **Originality.** No commercial console or game names or marks in anything that ships; music tables are our own.
  The private-name check is run by hand with the name from the task prompt only; the name is never written into a
  file.
- **Plans and docs** use `$SCRATCH/...` placeholders and "the root of this repository"; never a literal private
  path, a user name or an artifact slug.
- **No audio files** in the repo or the page. WAV renders for listening (G0) live in scratch only.
- **Time is never a CI failure.** `check_console_web.sh` (CI and Pages) fails only on exact things; time limits
  are local gates (T, section 4) run by hand with the quiet-machine rule (MK 2.5).

---

## 1. Preconditions (before any phase 2 commit)

| # | What | Who | Done when |
|---|---|---|---|
| P0 | **The uncommitted plan diffs (done, 2026-12-09).** The shared worktree had uncommitted changes in four plan files (`plan_CART2_LIFESIM.md`, `plan_MUSIC_KIT.md`, `plan_RETRO_CONSOLE.md`, `plan_SPRITE_EDITOR.md`; 31 insertions, 47 deletions): working copies that put literal scratch and worktree paths and an artifact slug back in place of the committed placeholders. The diff was saved as `$SCRATCH/phase2/p0_plan_diffs.patch` (also on the wip branch, P2) and the four files were restored to their committed text (decision U0, its default). The phase 2 commits never include those edits | orchestrator | done: `git status` shows the four files clean; the patch file exists |
| P1 | **The display build lands (done, 2026-12-09).** Its commits were cherry-picked onto `69974e9` (after V1), both modules rebuilt at each core commit, every gate of section 4 run on the tip (native 1249 checks, both module builds 1248, `check_console_web.sh` on both nodes, `page_check.mjs` 169 ok). Its quality-ladder redesign lands as one more commit before S1.2 | display build owner | the branch has natives 40-41; every gate of section 4 passes on the tip |
| P2 | **Evidence made durable.** In a separate worktree of `wip/editor-tools-wave0`, copy into `wip/phase2/`: the native-sequencer prototype (`proto/music_core.diff`, `proto/console_run_audio.diff`, `carts/`, `rand/`, `life/`, `games/`, `lang/`), the 38 ragged texts and their output, the synth design's `fake_audio.cjs`, `probe_f*.cjs`, `probe_g_wasm2js.cjs`, the reviewer's `crit/probe_node20.cjs`, the revision's `spec_work/rev2/` probes (`floor.cjs`, the muted-copy carts, the node 20 gate log), the three phase 2 spec files, and P0's patch. Commit locally on that branch (never pushed unless the user asks) | orchestrator | the files are in a commit on the wip branch |

---

## 2. Workers and shared-file ownership

| Worker | Owns |
|---|---|
| **PW** (page worker) | the sprite track S1-S2 and the music page work M4-M7 |
| **CW** (core worker) | the music core commit M1 (core, `console_run`, headless and ABI tests, fixtures, the bench, modules) |
| **MW** (twin worker) | M2 (`music_kit.js` v2 and its tests) and M3 (`audio_test.cjs`) |
| **GW** (game worker) | G0-G2 (scene scripts, renders, then the two carts) |
| **Orchestrator** | P0-P2, landing commits, the lock below, the landing runs of the page checks, S2/M5/G3 results, sending renders to the user |

**The lock.** A shared file has one holder at a time; a worker without the lock prepares its change in its own
worktree and lands it only when the lock passes to it. Holders, in landing order:

| Shared file | Holders in order |
|---|---|
| `web/console/app.js` | P1, S1.2, M4, M6, M7, M5 (the Esc listener on the panel's summary line) |
| `web/console/index.html` | P1, S1.2, S1.4 (Docs > Keys), M4, M7 (the hidden `#btnMusic`) |
| `web/console/console.css` | P1, S1.2, S1.3, M4 |
| `web/console/editor.js` | P1, S1.1 (`ext.peek`), M1 (NATIVES rows) |
| `web/console/ide_history.js` | S1.1 (`h.peek`; the display build does not touch it) |
| `web/console/ide_lex.js` | P1, M1 (NATIVES set) |
| `web/console/audio.js` | M6, M7 |
| `web/console/dev/mock_console.js` | P1, M1 (`_ec_audio_music`) |
| `web/console/README.md` | P1, S1.4, M4, M6, M7 |
| `tools/check_console_web.sh` | P1, S1.2, S1.3, M2, M3, M4 (one gate line each) |
| `tools/page_check/music_check.mjs` | M4 (creates it), M6 and M7 (their option runs), G1 (the `--games` mode, MK 5.5), M5 (the summary-line Esc check, the `.mk-chk` sweep, the Ctrl+Z check) |
| `console/tests/ide_logic_test.cjs` | P1, M1 (special call), G1 (fuzz 103's setup: with tune blocks after the sprites, its fixed line lies inside a raw string, so it moved below the tune blocks); the sprite track does not touch it (its tests are standalone) |
| `console/tests/console_abi_test.cjs` | P1, M1 (`_ec_audio_music`, the retargeted per-tick asserts); G1 and G2 only if an assert changes (none is planned) |
| `console/tests/audio_test.cjs` | M3, M6, M7, G1, G2 (section 5 hashes) |
| `console/tests/music_bench.cjs` | M1, G1, G2 |
| `console/tools/console_run.cpp` | P1 (`--dump-lit`), M1 (`--audio`, re-cut on P1's file; the prototype's diff is cut against the file before P1) |
| `console/tools/lit.hpp` | P1 only (listed so nobody else edits it) |
| `docs/guide/40-console/00-ember-pocket.md` and the regenerated `web/console/ide_docs_data.js` | P1, M1 (natives rows), S1.4 (sprite part), M5 ("### Music") |
| `console/tests/console_headless_test.cpp`, `console/core/*`, `CMakeLists.txt`, both modules and the stamp | P1, M1, G1, G2 |
| `console/carts/last_ember.ember`, `console/carts/homefire.ember` | G1, G2 (`console/tests/golden.txt` must not change: it pins frames, which the music never touches) |
| `docs/planning/plan_MUSIC_KIT.md` | M0, M1 (the limits it measures, MK 2.5), M2 (the frozen `printFnv`, MK 5.1), M5, G3 |
| `docs/planning/plan_SPRITE_EDITOR.md` | S0, S2 |
| `docs/planning/plan_RETRO_CONSOLE.md`, `docs/planning/plan_CART2_LIFESIM.md` | M1, S2, M4, M5, M6, M7, G3 (each writes only its own deltas) |

The module stamp (`console_inputs_hash.sh`) hashes `src`, `extensions`, `console/core`, `console/carts`,
`CMakeLists.txt` and the build scripts, not `web/console`, `console/tools` or `console/tests`. So the sprite
commits never invalidate CW's module build: after CW rebases M1 on the sprite tip, an unchanged stamp means the
modules it built are still current (the stamp gate checks it).

---

## 3. Commits, in landing order

Gate letters refer to section 4. Every commit also runs **C** (the common gates).

| # | Commit (subject line) | Worker | Content | Gates |
|---|---|---|---|---|
| S0 | `docs/planning: the phase 2 plan, the sprite editor against today's page` | orchestrator | this file as `docs/planning/plan_PHASE2.md`; the edits E1-E27 of `sprite_editor_delta.md` into `plan_SPRITE_EDITOR.md` | C |
| M0 | `docs/planning: plan_MUSIC_KIT v2, music in the console` | orchestrator | `plan_MUSIC_KIT.v2.md` replaces `plan_MUSIC_KIT.md` | C |
| S1.1 | `console web: history and editor peek for the sprite editor` | PW | `h.peek` (wave 0 patch, applies clean) and `ext.peek` (patch re-cut on the landed `editor.js`, E9) | C, N |
| S1.2 | `console web: the sprite editor engine and its code chip` | PW | `ide_sprite.js`; its script tag before `saves.js` (E11); `#btnSprite` after `#btnGoto`; app.js `palette()`, `status()`, `compileNow()`, memoised `loadSpriteUI()` (E10); the chip CSS in `console.css`; `ide_sprite_test.cjs` (with the peek checks and the new `zsprite` fixture, E21) and its gate line (elapsed seconds in the message) | C, N, Pd |
| S1.3 | `console web: the sprite editor panel` | PW | `ide_sprite_ui.js`; the panel CSS (wave 0's `ide_sprite_ui.css` inlined, z-index 8, E12, E16); `ide_sprite_ui_test.cjs` re-pointed at `console.css` (E18) with `sprite_fake_dom.cjs`, and its gate line; `tools/page_check/sprite_check.mjs` (E19), including the toolbar screenshots for decision U4 | C, N, Pd, Ps |
| - | **hand-over**: PW releases `editor.js`, `ide_lex.js`, `ide_logic_test.cjs`, `check_console_web.sh`, the guide and the embed to CW (M1) and MW (M2, M3 gate lines) | | | |
| M1 | `console: music natives 42-47, the core sequencer` | CW | MK 4.1 M1: the core (re-cut on the tip; numbered 42-47; `music_pause`; the ring; the ghost rule; the duck rule; `byte 0xHH` echoes; no measurement code), `ec_audio_music` and its export, `kMusicEvents`, `console_run --audio`, `sec_music` and `console/tests/music/` fixtures, the ABI test (export, retargeted per-tick asserts), the headless native count 47, the NATIVES rows of `editor.js` and `ide_lex.js`, the `ide_logic_test` special call `music("tune a\nchords 0");`, the mock's `_ec_audio_music`, the guide's natives rows and "Notes per tick" row, the embed, `music_bench.cjs` with its first measurement and the limits it pins into MK 2.5, the RC deltas of MK 2.12 marked M1, both modules and the stamp | C, N, B, T, Pd, Ps |
| M2 | `console web: music kit v2, the twin of the core` | MW | MK 4.1 M2: `music_kit.js` v2 (presets with `seed: 1`), `music_kit_test.cjs` v2, `music_model.cjs`, the gate line; the 16 `printFnv` confirmed and frozen in MK 5.1 | C, N |
| M3 | `console tests: pin the synth's node calls` | MW | `audio_test.cjs`, `fake_audio.cjs` (pinned clock, bounded memory), the gate line; passes on the unchanged `audio.js` | C |
| - | **hand-back**: CW and MW release the shared files to PW | | | |
| S1.4 | `docs/guide: drawing sprites with the pixel editor` | PW | the guide part (with the swatch line, E16), Docs > Keys rows, the one README pass (E13), the embed | C, Pd, Ps |
| S1.5 | `console web: sprite bench S6 and its numbers` | PW | bench S6 in `dev/ide_bench.html`, run headless by `sprite_check.mjs`; the SE 4 numbers on a quiet machine | C, Ps |
| S2 | `docs/planning: sprite editor results and spec deltas` | orchestrator | SE results; the RC 2.6 / C2 4.G.6 canonical-layout rule; C2 2.13 rows (script order, `opts`, `ext.peek`, kinds `sprite`, `sprite-new`) | C |
| M4 | `console web: the Music panel` | PW | MK 4.1 M4: `ide_music.js` (no Upgrade button, the "Start it when the game starts" box, the preset handler resets Seed), the `.mk-*` CSS in `console.css`, the markup after `#apiPanel`, the app.js hook block between its markers with its wiring, the Run/Pause line and the `coldLoadCart` call (MK 2.7), `music_ui_test.cjs` (running the hook block cut from `app.js`) and `music_fake_dom.cjs` and the gate line, the README lines, `tools/page_check/music_check.mjs`, the RC/C2 deltas marked M4 | C, Pd, Ps, Pm |
| M5 | `docs/guide: music in your cart` | PW | the guide's "### Music" (MK 4.5), the embed, MK section 11 | C, Pm |
| M6 | `console web: even tick timing, off by default` | PW | MK 2.7 option A behind `?even=1` (`QS` in `app.js`); `audio_test` sections; README switch line | C, Pd, Pm |
| M7 | `console web: music gives up voices first, off by default` | PW | MK 2.7 option B behind `?mfirst=1`; the Music switch (pref `music`, added to `savePrefs`); `audio_test` sections; README switch and pref lines | C, Pd, Pm |
| G0 | (no commit; scratch) | GW | the scene scripts and the renders of section 5 for the user to pick from | - |
| G1 | `last_ember: background music` | GW | the picked tunes in LAST EMBER (section 5); `audio_test` section 5 hashes; the scene scripts as fixtures; the `--games` mode of `music_check.mjs` (MK 5.5); both modules | C, N, B, T, V, Pd, Pm, Pg |
| G2 | `homefire: background music` | GW | the picked tunes in HOMEFIRE (section 5); `audio_test` section 5 hashes; the scene scripts as fixtures; the compiled-size check (CART2 2.12); both modules | C, N, B, T, V, Pd, Pm, Pg |
| G3 | `docs/planning: game music results` | orchestrator | MK 11, CART2 2.12 (HOMEFIRE size and timing), RC rows | C |

If the sprite track is already past S1.4 when M1 is ready, M1 lands after S1.5 instead; nothing else changes.
M6 and M7 may land before, between or after G1 and G2: the games do not depend on them (unless a game's voice
gate needs option B, decision U2).

---

## 4. Gates

Node versions are selected by PATH prefix: `N26="$HOME/.nvm/versions/node/v26.5.0/bin"`,
`N20="$HOME/.nvm/versions/node/v20.18.1/bin"`. CI runs node 20 only (job `console-web-modules`, 15 minutes; Pages
runs the same script before every deploy); the two-node run is local.

| Gate | Command (from the root of this repository) | Passes when |
|---|---|---|
| **C** (every commit) | `PATH="$N26:$PATH" bash tools/check_console_web.sh .` and `PATH="$N20:$PATH" bash tools/check_console_web.sh .` | both exit 0. The script runs the static gates (`node --check`, ASCII, forbidden APIs, the `innerHTML` marker, `loadScript` targets), `embed_console_docs.cjs --check`, `ide_logic_test`, `saves_logic_test`, the module stamp, `console_abi_test` on both modules, `display_lut_test` (after P1) and the new lines (`ide_sprite_test`, `ide_sprite_ui_test`, `music_kit_test`, `audio_test`, `music_ui_test`) as they land. Time rows print numbers and `WARNING:` lines only. Run time under node 20 on this Mac: 1 min 55 s today; at most 6 minutes after phase 2 (MK 2.5); each new line prints its elapsed seconds and the commit that adds it quotes them |
| C, by hand | the ASCII `tr` check on every new file; the originality grep and the private-name check (pattern from the task prompt only); a grep of changed docs for absolute home or temp paths and local tool paths (pattern kept out of this file); `git status` lists only the commit's files | nothing unexpected |
| **N** (native) | `cmake --build build --target console_headless_test console_run && ./build/console_headless_test --repo .` | PASS (from M1, with `sec_music`) |
| **B** (both modules) | `tools/build_console_web.sh` and `tools/build_console_web.sh --fallback` (each runs the headless test on its module); commit both modules and the stamp | both succeed; the stamp matches; required when the stamp inputs change (P1, M1, G1, G2), otherwise C's stamp gate proves the committed modules current |
| **T** (time, local, by hand) | `PATH="$N26:$PATH" node console/tests/music_bench.cjs . web/console/ember_console.js web/console/ember_console_js.js`, then the same with `$N20` | M1: the cases a-e of MK 2.5 ran and M1 wrote the limits; G1, G2: every case within MK 2.5's limits (CART2 2.12's rows on both node versions, the case d delta, compile <= 100 ms wasm EH and <= 350 ms wasm2js). A miss is re-run once after `uptime` shows a 1-minute load below 4; a second miss fails. The numbers go in the commit message |
| **V** (voices, local, by hand) | for each scene script of section 5: `./build/console_run <cart> --input <script> --ticks <N> --quiet --audio $SCRATCH/phase2/v/<cart>_<script>.txt --watch <vars> --watch-every 10`, then `node console/tests/audio_test.cjs --voices <the dumps>` (MK 5.4) | every scene of section 5 is reached (the `--watch` lines show each scene's value), and no cart voice is killed by a music start at 1, 2 or 4 ticks per drain; otherwise `--accept <file>` with the user's by-ear decision, quoted in the commit message |
| **Pd** (display page check) | `HS=<headless shell> OUT=$SCRATCH/phase2/pc_display node tools/display/gl/page_check.mjs .` | every line ok; run for commits that touch `app.js`, `index.html`, `console.css` or the modules. HTTP 9541, CDP 9543 (its defaults); it loads the main module only |
| **Ps** (sprite page check) | `HS=<headless shell> OUT=$SCRATCH/phase2/pc_sprite node tools/page_check/sprite_check.mjs .` | every check ok on both modules (the page, then `index.html#js`); screenshots written to `OUT`. HTTP 9551, CDP 9553 |
| **Pm** (music page check) | `HS=<headless shell> OUT=$SCRATCH/phase2/pc_music node tools/page_check/music_check.mjs .` | every MK 5.5 check ok on both modules; from M6/M7 also with `?even=1`, `?mfirst=1` and `?even=1&mfirst=1`. HTTP 9561, CDP 9563 |
| **Pg** (game page check) | `HS=<headless shell> OUT=$SCRATCH/phase2/pc_games PORT=9571 DBG=9573 node tools/page_check/music_check.mjs --games .` | the games checks of MK 5.5 (`--games`, written in G1): each game loads in the real page on both modules, music records reach the stubbed `audio.play`, no console errors, the Run/Pause and cart-switch paths stop and restart the music as MK 2.4 says, and LAST EMBER's in-game pause does what the user picked (with the default, no music records between two START presses) |

**Ports and profiles.** Each page check starts its own node `http` server on its HTTP port and a headless shell
with its CDP port, and keeps the shell's profile in `OUT/.profile`. The landing runs above use the default ports
and are run by the orchestrator **one at a time**. A worker that pre-runs a check in its own worktree sets `PORT`,
`DBG` and `OUT` to its own pair and folder: PW 9601/9603, CW 9611/9613, MW 9621/9623, GW 9631/9633, `OUT` under
`$SCRATCH/phase2/<worker>/`. No two shells ever share a port or a profile; nobody uses 8765-8768.

Extra gates per commit (beyond the table):

- **M1**: MK 4.6 M1 (no measurement code, 40 calls queue 32, `console_run` output byte-identical without
  `--audio`, `ec_stat(14) == 0` asserts, the retargeted per-tick asserts and 47 natives); `sec_music` on the native
  build and under both module builds; T measures the MK 2.5 matrix and pins its limits in the same commit.
- **M2**: MK 4.6 M2; `budget` fails only on its exact rows and prints its time rows; the new gate line's elapsed
  seconds under node 20 in the commit message.
- **M3, M6, M7**: `audio_test` logs on the unchanged `audio.js` pinned at M3 and reproduced with each option off;
  M3 reproduces probe F's music-alone steal counts (18, 18, 0 at K = 1, 2, 4) in node's default heap.
- **G1, G2** (restated after the review; MK 5.2):
  - **Exact, in CI** (`music_kit_test` `shipped_carts` on both modules): the shipped cart against its **muted
    copy** (every `music(r"""tune ` made `music(r"""tunx `: same length, same charges, never plays): on every
    tick `ec_stat(1)`, the framebuffer FNV and the cart records `[0, ec_audio_music())` are identical, and
    `ec_stat(13)` (the `@entry` units) too; against the **bare copy** (tune blocks and music calls removed): the
    framebuffer FNV and the cart records identical on every tick; the music records equal the lifecycle model's;
    the cart never branches on `music()` or `music_pos()`. `audio_test` section 5 hashes pinned.
    `console/tests/golden.txt` unchanged. CI runs only the short scripts (`shipped_carts` 1,300 ticks per copy;
    `audio_test` section 5 the `std` and `home` runs on the wasm EH module); estimated under node 20 on this Mac:
    about 26 s for `shipped_carts` on both modules (it runs from M2) and a few seconds for section 5 (MK 2.5, 5.4). The long scene scripts of section 5 (up to 13,000 ticks) run only in the local V gate.
  - **Local**: V (voices over every scene), T (time, both nodes), N and B.
  - **G2**: HOMEFIRE within 45,000 code ops and 40,000 literal bytes (CART2 2.12).

---

## 5. After the tools: music in LAST EMBER and HOMEFIRE

**The scene scripts** (measured on the prototype runner with `--watch`; GW re-checks them with the repo-built
`console_run` at G0 and commits them as fixtures in `console/tests/music/scenes.txt`; the music never changes a
game's behaviour, so they stay valid after G1 and G2):

| Game | Script (`--input`), ticks | Scenes reached (watch variables) |
|---|---|---|
| LAST EMBER | `std`, 3,600 | title t1-29, play from t30, game over at about t650 and t1550, play again at t700 and t2400 (`g_mode` 0, 1, 2) |
| LAST EMBER | `30:64,31:0,200:64,201:0,320:64,321:0`, 600 | paused t200-319 (`g_paused` 1), game over at about t475 |
| HOMEFIRE | `home`, 1,300 | title t1-29, day t30-699, design mode t700-839 (`g_mode` 0, 1, 2) |
| HOMEFIRE | `30:64,31:0,10500:1,10501:0`, 13,000 | dusk t7950, night t8670 (`g_night` 1, 2), the dream panel t10650-11329 (`g_panel` 10), dawn t12810 |

If a later cart edit moves a scene, the dream tap is found again by the same scan (one tap of mask 1 at
t10450-10580 in steps of 10, keeping the first that shows `g_panel=10`); the V gate fails until the fixture is
updated (MK 8.11).

**G0, the renders (scratch only; the user picks by ear).**

1. For each scene below, GW builds the candidate copies of the game in `$SCRATCH/phase2/g0/`, each with its tune
   blocks inserted by `planInsert` and the scene calls of G1/G2 added (the same edit G1/G2 will commit).
2. It runs each copy with the repo-built `console_run <copy> --input <script> --ticks <N> --quiet --audio
   <file>` (`--audio` comes with M1), so the dump holds the game's own effects and the music as the page would
   play them, and cuts each scene's span out of the dump. Scenes that the gate scripts hold only briefly get a
   longer render script (measured on the prototype runner; GW re-checks with `--watch`): LAST EMBER and HOMEFIRE
   title `none` (the title holds); LAST EMBER pause with the unpause tap moved from t320 to t2000; LAST EMBER
   game over `30:64,31:0` (game over from t360 on, nothing restarts it); HOMEFIRE design mode the `home` taps up
   to the t700 press that enters it, then nothing (design mode from t700 on).
3. **The adapter** `$SCRATCH/phase2/g0/g0_render.cjs` (scratch, never committed) is a copy of `render_mk.cjs`
   (the offline model of `audio.js` behind the renders the user approved) with its job list replaced by a dump
   reader:
   - it parses the dump's `t,wave,f0,f1,ms,vol,M|C` lines (lines with `t <= 0`, the load windows, are played at
     tick 1; `--swap` windows are not used);
   - it calls `render(events, seconds)` with each event's `t` mapped to the tick at which the page would start
     it: `floor((max(t, 1) - 1) / K) * K` for **K = 1** (one tick per frame, the model) and **K = 2** (two ticks
     per frame, which a 30 Hz display or a busy tab gives), so `render` starts it at that tick / 60 + 12 ms and
     every record of a frame starts together, as in the page;
   - `render`'s voices carry their class, so the adapter counts steals as `C<-M`, `M<-C`, `C<-C` and `M<-M`;
   - per WAV it reports the peak, the number of clipped samples (above 1.0), the maximum sounding voices and the
     steals.
   It writes one 30-40 s WAV per option and K, `<game>_<scene>_<option>_k<K>.wav`, plus a text list with each
   option's bytes, voices, steals, peak and clip count, and preset or seed.
4. The orchestrator sends the files to the user (`SendUserFile`) and asks for one pick per scene (or "none"),
   with this note: "The renders do not model the page's compressor (`DynamicsCompressor`), so a loud mix with a
   peak above 1.0 here sounds compressed, not clipped, in the page. The `_k2` files are what a busy tab or a 30 Hz
   screen plays." The user can also audition any tune in the Music panel in their own Browser pane; workers never
   drive it.

| Game | Scene (where the call goes) | Option 1 (default) | Option 2 | Option 3 |
|---|---|---|---|---|
| LAST EMBER | title (`M_TITLE`, set only in `@entry`) | Title Screen | Trailhead | an upbeat variation (new seed) |
| LAST EMBER | play (`M_PLAY`, set at `last_ember.ember:744` from the title and `:798` from game over) | Danger | Trailhead | a tense variation |
| LAST EMBER | in-game pause (`g_paused`, toggled at `:752`) | `music_pause(1)` / `music_pause(0)` with the game | keep playing at `music_volume(6)` | keep playing |
| LAST EMBER | game over (`M_OVER`, `:557`) | silence (`music_stop()`) | Deep Cave | Night Walk |
| HOMEFIRE | title (`g_mode` 0, from `@entry`) | the day tune | silence until play starts | Title Screen |
| HOMEFIRE | day, and dusk/dawn (`g_night` 0 and 1) | Hearth | Trailhead | a calm variation |
| HOMEFIRE | night (`g_night` 2; set in `minute_step` and the load paths) | Night Walk | Deep Cave | a wistful variation |
| HOMEFIRE | dream (`g_panel` 10) | keep the night tune | `music_pause(1)` (silence) | Deep Cave |
| HOMEFIRE | design mode (`g_mode` 2) | keep the current tune | the current tune at `music_volume(8)` | a calm variation (one more block) |

**G1, LAST EMBER** (26,450 bytes; no size cap issue). Insert the picked blocks; call each scene's tune where the
mode changes (`play_seq(0)` jingles call `music_duck(ms)` for their length); the pause follows the user's pick;
`@on_reload` calls the tune of the current mode (nothing in game over); the thunder in `update_sky`
(`last_ember.ember:373`, a 900 ms noise) calls `music_duck(900)` (a no-op while the music is stopped, MK 2.3).
Measured on the prototype with Title Screen in the 2.5 model: at most 8 voices (5 music, 3 effects); the V gate
decides with the real `audio.js`.

**G2, HOMEFIRE** (32,523 of 45,000 ops and 18,116 of 40,000 literal bytes). Insert the picked blocks (about 620 bytes per 4-bar tune with its
calls; about 900 for 8 bars); call the day and night tunes where the phase changes (`minute_step`,
`homefire.ember:2044`, and the load paths that set `g_night`); `@on_reload` calls the current one; jingles
(`jingle()` / `seq_tick`) call `music_duck(ms)` for their length, or `music_pause(1)` and `(0)` around them if the
user prefers silence under jingles (heard in the G0 renders); the dream panel and design mode follow the user's
picks. At most 6 voices were measured with any preset in HOMEFIRE's `home` run (2.5 model); the V gate decides.

**G3** writes the results: sizes, timing against CART2 2.12 (both nodes, from T), voices and steals per scene
(from V), and which options the user picked.

---

## 6. What runs in parallel

| While this lands | These can be prepared (own worktree or scratch; nothing lands) |
|---|---|
| P1 (display build) | CW: re-cut the core diff on the display tip (natives 42-47, the ring, pause, the ghost rule, the duck rule, the byte echoes, no measurement code), `console_run --audio`, `sec_music` and fixtures; native build and headless test only. MW: `music_kit.js` v2 pure parts and `parse_text`, `insert`, `lifecycle_model` against the prototype runner; `audio_test.cjs` on today's `audio.js` (it needs no new module) |
| S0, M0, S1.1-S1.3 | CW: both module builds in its worktree (they stay valid while only page files change, section 2), and `music_bench.cjs` on them; MW: the module sections against CW's modules; PW (between its own commits): the M4 panel changes in scratch against `music_kit.js` v2 |
| M1-M3 | PW: S1.4 and S1.5 drafts (they land after the hand-back) |
| S1.4-M7 | GW: the scene scripts with the repo-built `console_run`, then the G0 renders (they need only M1's `console_run --audio` and the wave 0 renderer); the user listens whenever they like |
| G0 (waiting on the user) | PW: M6, M7 (they do not depend on the games) |

Nothing that touches a shared file lands out of the section 2 order; preparation never commits to
`claude/wasm-retro-console`.

---

## 7. Decisions for the user (only these are open; each has a default)

| # | Decision | Default | Recommendation | Needed by |
|---|---|---|---|---|
| U0 | **The uncommitted edits in four plan files** (P0): literal scratch and worktree paths, an artifact slug and a version in `plan_CART2_LIFESIM.md`, `plan_MUSIC_KIT.md`, `plan_RETRO_CONSOLE.md` and `plan_SPRITE_EDITOR.md` (31 lines in, 47 out) | taken: saved as a patch in scratch and on the wip branch, the four files restored to the committed text | - | done |
| U1 | **Even tick timing** (MK 2.7 option A): ticks the page runs in one frame start on the 60 Hz grid instead of together | built in M6, off (on with `?even=1`) | turn it on if, in the A/B (Trailhead and Title Screen in a throttled tab), it sounds closer to the renders the user approved | after M6; nothing waits on it |
| U2 | **Music gives up voices first, plus a Music on/off switch** (MK 2.7 option B) | built in M7, off (on with `?mfirst=1`); when on, the switch defaults to music on and the panel's audition always plays | turn it on after the A/B: with only music or only effects sounding it is identical to today | after M7; before G1 or G2 if its V gate shows cart voices cut by music |
| U3 | **Which tunes play where in the games, and how many HOMEFIRE bytes to spend** (the section 5 scene table, including LAST EMBER's pause and HOMEFIRE's title and design mode) | LAST EMBER: title Title Screen, play Danger, pause pauses the music, game over silent. HOMEFIRE: title and day Hearth, dusk keeps it, night Night Walk, dream keeps the night tune, design mode keeps the current tune (about 1.2 KB of its 7,972 spare bytes) | pick one rendered option per scene (G0) | before G1 and G2 |
| U4 | **The toolbar with the new Sprite button** (sprite delta U1): it wraps more between 980 and 1,272 px and on phones | ship as pinned, after Go to | look at the S1.3 screenshots; if the wrap is unwelcome, two or three fixes are rendered on the real layout to pick from | after S1.3; nothing waits on it |

Not open (decided by the plans or by the user's earlier rulings): the sprite editor goes first; generation stays
in the tool; the moods and presets ship as they are (with their seed pinned, so they sound as approved); no audio
files anywhere.
