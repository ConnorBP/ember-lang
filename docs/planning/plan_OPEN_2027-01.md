# What is still open, 2027-01 (audit of TODO.md)

Made on 2027-01-01 from `TODO.md` (line numbers below are its lines; new entries are only ever appended at the end, so they stay true) and `docs/ROADMAP.md`. It follows the audit of 2026-12-26 ("Everything that is open: checked and planned").

## How it was made

- `TODO.md` had 550 open boxes. 29 were ticked on the branch `docs/todo-audit` with their evidence (a commit, a file, a CI run): 23 done, 3 doubles, 2 done in the guide, 1 done on the handheld; 521 stay open. Ten headings that said "not pushed" now name the pull request that merged them.
- Evidence was a commit, a named file or function, or a green CI job on master (run 53173037415 and the night runs). A box that says "no person has played it", "not measured on the handheld" or "decide" is open until a person or the device has done it; a bot test is not evidence for it.
- Boxes with several parts stay open when one part is still open (line 1477 and 1478 only point at boxes that stay; 1711 is a double of 1684).
- Not every one of the 521 was re-proved open in code. The ones that need a person, a device or a decision cannot be proved by reading; the others were read against the history and the code for the points named in the ticks. The 2026-12-26 audit and the "next-batch" pull requests (#211 to #225) had already ticked most of what the code could settle.
- New open item found on the way (added at the end of `TODO.md`): the nightly differential fuzz job `fuzz-arm64` has been red for three nights.
- Hardening follow-ups (several entries: lines 267, 302, 562, 1557, 1596, 1601, 1617 to 1624, 1628, 1987, 2039, 2096) are counted in the groups below but not described here; they are written down elsewhere.

Open boxes per group (the line ranges are at the end): Cairnlight 159, handheld 67, other games 54, language 50, console core 44, website and editor 33, compiler and JIT 31, agent kit 22, Ember Window 18, music and plugins 16, tests and CI 16, Market and scoreboards 11.

Sizes: **hour** = one sitting, **day** = one focused day, **days** = several days. Needs: **nothing** = an agent can do it alone; **device** = the owner's handheld or a real phone or Mac; **ears/eyes** = the owner must listen or look; **decision** = the owner chooses.

## The twenty most worth doing

1. **Reduce and fix the red nightly `fuzz-arm64` finding** (new entry at the end of `TODO.md`): two interpreters give different results for one generated program; it can be a wrong-code bug that reaches the handhelds. Hour to day, nothing.
2. **Tag a release so the site carries the handheld program** (line 1004): without a tag the page says "the handheld program is not on this site yet", so "Export for handheld" helps nobody. Minutes, decision (the owner tags), then nothing.
3. **Try the handheld export on a real ArkOS card and a real EmuELEC card** (line 1005): the whole export path is proved only under emulation. An hour, device.
4. **JIT level 2 as the default** (lines 829, 928, 1167): every game then starts and runs faster on the handhelds; what is left is a week of play and a Mac run. Days of waiting, device.
5. **A person plays the first two hours of the Long Land, one night, a cave, a village building, a ride** (lines 1752, 1905, 1956, 1970, 1832, 1779): the biggest game has been tested only by bots. Ears/eyes, an evening.
6. **Cairnlight's start time on the handheld** (lines 1753, 1833, 1142, 1225): each wave made the start slower (1.30 s to 1.72 s) and the player waits for it. Day, device for measuring.
7. **ARM speed 2: the halo in plain C++** (line 822): about 4 ms a frame back in every moving game. Days, device to measure.
8. **The sound thread of Ridge Run and Cinder Run costs 4 ms a frame since the new music** (line 833): the two games that are most played on the handheld. Day, device.
9. **Native audio: sample-exact note starts and the web's sound** (lines 553, 554, 556): the thunder and the "chunky" audio the owner complained about. Days, ears.
10. **Steamworks overhaul** (lines 88 to 98): the owner found it not fun and not a challenge; the parked chambers and the handheld run are open. Days, ears/eyes.
11. **Wildfire Karts: human lap, second cup, pars so that the board lights** (lines 158, 1432 to 1436): the kart racer is complete but has never been driven by a person and its board is dark. Day plus play.
12. **Scoreboards for Tidewatch and Mosskeep** (lines 1044 to 1046): two games stay without a board until a bot or a real play sets an honest par. Day, nothing (bot) or device.
13. **The four Romi games: polish lists and a playtest** (lines 46 to 52, 64 to 71, 174 to 186, 665, 764, 810): a series the owner asked for in parallel; every one is complete and waits for detail. Days each, ears/eyes.
14. **Faster web runtime: W-RUN-3 (Web Worker), W-RUN-4 (load), W-RUN-5 (SIMD)** (lines 346 to 348, 1484): a Ridge Run tick is 7 ms on the web and stalls the page. Days, nothing. **Done 2027-01-02 (`docs/planning/plan_WEB_RUNTIME.md`): loading built, worker tried and not built, SIMD not needed.**
15. **Cinderbox and Hearthbox release readiness** (lines 168, 809): the plugins are built and tested but not signed nor tried in a real host. Days, owner's hosts and certificates.
16. **Lists and maps: the C++ store has never run as 32-bit WebAssembly** (line 419): a release check for the web console that nothing runs today. An hour to a day, nothing.
17. **Agent kit: publish check, the plugin install, the Antigravity trial** (lines 1983 to 1985): the kit is live but three first-time steps were never done. An hour, device/owner.
18. **Firefox check into CI for Ember Window** (line 2024): the `window` job ran green on a runner (ticked), so the last gap of that job can close. An hour, nothing.
19. **Build the console in the `linux-arm64-qemu` job** (line 1684): a wrong jump was seen only on arm64 once; console tests reach arm64 only on macOS. A day, nothing.
20. **Typed containers in GC objects** (lines 404, 521): lift the view rejection so that growable lists and maps can live in GC-owned data. Days, nothing (language).

Also large and waiting for a decision rather than work: Steam release (lines 476 to 513), the iOS app (355, 359, 865), unified function-value types (856), nested namespaces (514).

## Groups

In each table: the line is the first line of the entry or a range; "Files" is where the work happens, so that two people can tell whether they collide.

### 1. Language (50 open)

| What the user gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| Growable lists and maps everywhere: in GC objects, 32-bit web run, leftovers of phase 1 and of `map[K]string` | 404 to 430, 521, 1293 to 1345 | days | nothing | `src/sema*.cpp`, `src/thin_lower.cpp`, `tests/lang/` |
| Small command-line repairs: `--budget` suffixes and empty value, doubled "budget exceeded", absolute paths in `ember pipe --debug`, a test that `ember live` prints | 1399 to 1408 | hour each | nothing | `examples/ember_cli.cpp`, `tests/run_lang_tests.sh` |
| Clearer messages: enum-cast trap number, the removal warning fires on the correct idiom, `K as E` with a const, constexpr casts, missing-return text, reserved-name double message | 944, 1467 to 1475 | a day | nothing | `src/sema.cpp`, `src/thin_emit_*.cpp`, fixtures |
| Pair walks and resize: messages and warnings for the two-name walk | 1606 to 1619 | a day | nothing | `src/sema.cpp`, `tests/lang/` |
| Namespaces: nested `A::B::P` (decision), plain-line diagnostics, import edge cases | 514, 517 | hour to day | decision for 514 | `src/sema.cpp`, `src/hot_reload.hpp` |
| Permissions and quotas: split `PERM_FFI` follow-ups, store quota decisions | 366, 429 | day | decision for 366 | `src/engine.cpp`, `examples/` |
| Unified function-value types | 856 | days | decision (breaks two self-hosted tests) | `src/sema.cpp`, `self_hosted/` |
| Inlined frames named in traces | 399 | day | nothing | `src/thin_opt*.cpp` |
| `bool` casts, shift literal types, negative match patterns | 265 | hour each | decision | `src/sema.cpp` |

Parallel: rows 2, 3 and 4 touch the same files (`src/sema.cpp`): one person. Rows 1, 5 and 6 are apart from them.

### 2. Compiler and JIT (31 open)

| What the user gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| Carts run on the native JIT with a reserved script stack, the layout check wired into the other hosts, a differential fuzz | 35 to 45, 1596 to 1604 | days | nothing, a decision at 562 | `src/jit*`, `console/core/console_jit.hpp`, `src/thin_emit_arm64.cpp` |
| The filters and music as wasm: the rest of the WebAssembly backend | 197 to 213 | days | nothing | `src/thin_emit_wasm.cpp` |
| Differential fuzzer: budget runs, natives, state over ticks; the two open disagreements | 264 to 267 | days | nothing | `tools/fuzz/`, `tests/backend_conf/` |
| Interpreter hardening follow-ups (several entries) and the pre-decoded interpreter | 1621 to 1630 | days | nothing | `src/thin_interp.cpp` |
| Arm64 stack arguments: widen the emitter tests, windows and apple calls | 568, 1625, 1626 | day | nothing (Windows run on CI) | `tests/emit_arm64_test.cpp` |
| Recalibrate the ns-per-unit rates after GA-PERF-07; two failing GCC 15 checks | 910 to 931 | hour to day | device for 910 | `console/core/ember_console.hpp`, `console/tests/shader_core_vox_test.cpp` |

Parallel: `src/jit*`/`src/thin_emit_arm64.cpp` rows collide with each other; the wasm backend and the fuzzer are apart.

### 3. Console core (44 open)

| What the user gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| Shaders: the rest of the system (`vec2`/`vec3`, const tables, work limit per frame, saved-program cache, Calm without read-back, u8 to u32 divide by zero equal on the chip) | 577 to 664, 781 | days | nothing, a look on the handheld for 659 | `console/core/shader_*.cpp`, `console/native/shader_gl.cpp`, `web/console/shader.js` |
| One-pass drawing: dearer than before for some carts, 8 passes for carts that do not clear | 1365 to 1394, 1443, 1444 | days | device | `console/core/console_display*.cpp` |
| Endless shaders and shader-filled grids: far map, vector cells, own order of `@land` pieces | 990 to 997, 1014 to 1027 | days | nothing | `console/core/console_vox_*.cpp` |
| Cart palettes: the ANS13 run, IDE panel, several palettes, glow on shared screens, Calm cycles | 276 to 292 | day | device, a decision at 289 | `web/console/ide_palette.js`, `console/core/console_palette*.cpp` |
| Stick input: the SDL virtual-joystick test and the deadzone on the device | 239 to 244 | hour | device | `console/native/pocket_sdl.cpp` |
| Drawing natives that charge too little for their cost | 15 | day | nothing | `console/core/console_natives*.cpp` |

Parallel: anything under `console/core` means both web modules must be rebuilt (one "generated files" commit at the end); two people in `console/core` at once will conflict on `console_vox_*.cpp` or `shader_*.cpp`, but the shader rows and the palette rows are far apart.

### 4. Handheld (67 open)

| What the user gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| Faster: halo on the processor, profile of the sound thread, +4 ms in two games, level 2 default, battery and heat runs | 822 to 833, 928, 1167 | days | device | `console/native/`, `console/core/console_display.cpp` |
| Quicker start of every game | 1142 to 1194, 1225, 1591, 1753 | days | device | `src/engine.cpp`, `console/native/pocket_backend.cpp` |
| Sound that is clear: sample-exact note starts, web-like noise, envelopes, a render thread | 553, 554, 1463 | days | ears | `console/native/pocket_audio.hpp` |
| The overlap and launcher: settings, swap, hang counts, ArkOS measures | 1455 to 1466, 1563 to 1574 | days | device | `console/native/pocket_sdl.cpp`, `tools/ans13/` |
| Message screens and pause: click at pause, lid, Start/Select chord, "YOUR BEST STAYS" | 977 to 985 | day | device | `console/native/pocket_sdl.cpp` |
| Export from the site: several games, x86-64 handhelds and desktops, ArkOS tool, Market records | 792 to 800, 1004 to 1013, 1409 to 1415 | days | device (cards), owner tags a release | `tools/package_*.sh`, `web/console/` |
| Desktop Pocket: Linux, Windows, macOS, iOS app, xcframework | 351 to 359, 865 | days each | Mac or Windows machine | `console/native/`, `CMakeLists.txt` |
| Menu art, video and music for the ANS13; status stripe (Wi-Fi, volume) | 306 to 312 | day | ears/eyes | `tools/ans13/` |

Parallel: export/packaging, audio and desktop packaging share no files. Speed and start time both touch `console/core/console_display*.cpp`.

### 5. Website and editor (33 open)

| What the user gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| The page does not stall: Web Worker, cached compiled carts, SIMD drawing | 346 to 348, 1484 to 1493 | days | nothing | `web/console/*.js`, `console/core/` |
| Phone shell details (320 px wings, tap zones, small screens) | 9 | hour | device (phone) | `web/console/plus_shell.js` |
| IDE: shader words in hover, palette panel edges, comment palettes, button place on a phone | 1517 to 1525 | hour each | nothing | `web/console/ide_*.js` |
| Saves of the last moment: stale entries, damaged slots, shared preview id, big region | 2043 to 2059, 1884 | day | nothing | `web/console/saves.js` |
| Mute and page-older-than-game notes | 1512, 1809 | hour | device (phone) | `web/console/audio.js` |

### 6. Market and scoreboards (11 open)

| What the user gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| Steam build: flavour, market backend swap, workshop, leaderboards, Deck, release package | 476 to 513 | days each | decision, a Windows/Mac/Deck machine | `CMakeLists.txt`, `console/native/` |
| Boards for Tidewatch and Mosskeep, Ember Pong pars against real players | 1044 to 1046 | day | nothing (bot) or device | `console/tests/scoreboards/`, `tools/market/leaderboards.cjs` |
| Market moderation follow-up | 302 | hour | decision | `tools/market/server.cjs` |
| Sign the words of the three Market carts | 1224 | hour | owner (holds the key) | `market/carts/*/meta.json` |

### 7. Music and plugins (16 open)

| What the user gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| Cinderbox and Hearthbox in a real host, signed | 168, 169, 809, 167 | days | owner's hosts and certificates | `examples/filter_plugin/`, `.github/workflows/filter-plugin.yml` |
| Music generator plugin | 311 | days | ears | `examples/music_plugin/` |
| Filters: faster Squelch, tol zero, second device run, Prism points | 245 to 261, 321 | days | device, ears | `filters/`, `tests/backend_conf/` |
| A fuller mix and research-based `vary` | 154, 309 | days | ears | `console/core/console_music.inc` |

### 8. Other games (54 open)

| What the player gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| Romi's Castle, GLASSKEY HALL, LANTERN WALL, SPIRE FLIGHT: polish lists and playtests | 46 to 52, 64 to 71, 174 to 186, 665, 764, 810, 1416 to 1421, 1494 to 1502 | days each | ears/eyes | `console/carts/<game>/`, `console/tests/<game>_test.cjs` |
| Steamworks overhaul: two parked chambers, pairs of rooms, handheld run | 88 to 98 | days | ears/eyes | `console/carts/steamworks/` |
| Wildfire Karts: balance of items, first lap, second cup | 158, 1432 to 1439 | day | eyes, play | `console/carts/wildfire_karts/` |
| Ridge Run balance, Pinball, showcase games, a fighter, Glacier Slide pacing | 575, 293 to 303, 56, 159, 475 | days each | play | `console/carts/<game>/` |

Parallel: every game has its own folder, its own test and its own section: all of them can run at once. They meet only at the bundled carts and the generated files (one last commit per branch).

### 9. Cairnlight (159 open)

| What the player gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| A person plays it: first two hours, the night, the cave, the village, the ride, slag and currents | 1752, 1905, 1956, 1970, 1832, 1779, 1872 | an evening | ears/eyes | none |
| Quicker start and smoother pictures on the handheld: shimmer, far block pictures, glass cost, greenhouse frame rate | 1579 to 1590, 1729 to 1732, 1796 to 1802, 1933 | days | device | `console/carts/cairnlight/gpu.ember`, `console/core/shader_*.cpp` |
| The land: harbours, a Mossback, the villages' orders, slag content, belts, weather, long nights | 1648 to 1650, 1780, 1840, 1966 to 1977, 2098 to 2123 | days each | decision for design | `console/carts/cairnlight/long_*.ember` |
| Things of the land: stored world clock, thing calls cost in units, stale pieces | 1423 to 1430, 1550 to 1560 | day | nothing | `console/core/console_vox_*.cpp` |
| Shapes: thin panels, door sound, save version, `vox_relight` note | 1657 to 1670 | day | nothing | `console/carts/cairnlight/`, `docs/guide/40-console/` |
| The first game of Cairnlight (stages A to I) polish and four questions | 214 to 238 | days | decision (238 has defaults) | `console/carts/cairnlight/` |
| Water: rings, flow along the bed, bank mirror | 1924 to 1936 | days | eyes | `console/carts/cairnlight/gpu.ember` |

Parallel: Cairnlight's files are shared by every row of this group; two branches in `long_*.ember` or `gpu.ember` at once will conflict. One package at a time per file family (see plan_LONG_LAND.md 4.5 and 4.9 for numbers).

### 10. Agent kit (22 open)

| What the user gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| The three first-time steps: live site check (done: the site serves `/agent/`; a fresh `?v=` file is not checked), plugin install, Antigravity trial | 1983 to 1985 | hour | owner | none |
| The kit reports repeat: struct fields for `get`, saves, history across hot swaps | 1989, 2033 to 2041 | day | nothing | `tools/agent_kit/` |
| Phase 2: publish a cart to the Market from the kit | 1994 | days | decision | `tools/agent_kit/` |
| Trials with a weaker prompt, more node versions | 1986, 1993 | hour each | nothing | `tools/agent_kit/` |

### 11. Ember Window (18 open)

| What the user gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| Steps down to 0.1 ms (compiled games; elements of global arrays) | 2003, 2004, 2019 | days | nothing | `window/`, `src/thin_emit_wasm.cpp` |
| Firefox into CI; first runs on the host's machines | 2018, 2024, 2076, 2093 | hour each | owner for the host | `window/tests/browser/`, `.github/workflows/ci.yml` |
| `try`, `throw` and lambdas in the wasm emitter; refuse text comparison in the language | 2072, 2073, 2075 | days | decision for 2075 | `src/thin_emit_wasm.cpp`, `src/sema.cpp` |
| A first user's game as params | 2094, 2096 | days | nothing | `window/` |

### 12. Tests and CI (16 open)

| What the user gets | Lines | Size | Needs | Files |
|---|---|---|---|---|
| Console in the arm64 job, thread sanitizer for `load_threads`, ASan for hostile programs | 1628, 1682, 1684, 1685 | a day each | nothing | `.github/workflows/ci.yml` |
| Gates: `web_fast_load_check`, `web_load_bench`, `test_launcher`, header size guard | 1465, 1487, 1492 | hour each | nothing | `tools/check_console_web.sh`, `tools/build_web_carts.cjs` |
| Clean up: browser profile leftovers, CMake hint on MinGW, the coverage check is too loose | 1677, 1637 to 1640 | hour each | nothing | `tools/ci/`, `console/tests/` |
| Intel macOS job, Windows/macOS first runs | 167, 1178 | days | a Mac | `.github/workflows/` |

## What can run at the same time

| Lane | Touches | Collides with |
|---|---|---|
| Language (1) | `src/sema.cpp`, `tests/lang/` | Compiler (2) in `src/thin_lower.cpp`; both need the web modules rebuilt |
| Compiler and JIT (2) | `src/jit*`, `src/thin_emit_*` | Language; Ember Window rows that touch `src/thin_emit_wasm.cpp` |
| Console core (3) | `console/core/` | Handheld speed, Cairnlight `console_vox_*`, Ember Window `ew_*` |
| Handheld (4) audio and export | `console/native/pocket_audio.hpp`, `tools/package_*.sh` | none of the others |
| Website (5) | `web/console/` | Console core when it changes the modules |
| Market (6), Music (7), Agent kit (10) | own folders | none |
| Games (8), one per game | own folder | none until the generated-files commit |
| Cairnlight (9) | `console/carts/cairnlight/` | only another Cairnlight package |
| Ember Window (11) | `window/` | Compiler (`thin_emit_wasm.cpp`) |
| Tests and CI (12) | `.github/`, `tools/ci/` | none |

Rule that joins all lanes: anything that changes `console/core`, `src/` or the console part of `CMakeLists.txt` needs the web modules rebuilt; the "generated files" commit is made last and anew after each join.

## What needs the owner (in plain words, shortest first)

**A few minutes: choose**
1. Tag a release so the site gets the handheld program (line 1004).
2. Decide whether nested namespaces (`A::B::P`) should exist (514).
3. Decide on unified function-value types (856); it breaks two self-hosted tests.
4. Decide whether a plain `demo/game` should free its handles (366, item 5).
5. Decide when community Market carts may run on the JIT (562, item 2).
6. Decide if the Market needs a ban list (302).
7. Decide if the wasm emitter should take `try`, `throw` and lambdas (2075).
8. Decide the rival fireball balance in Wildfire Karts (1433), and whether the first lap is timed from the line (1434).
9. Decide whether "NEW GAME" in Spire Flight may keep the bests (1494).
10. Decide the two changes to the block API before it is final: a 5 x 16 shade table and the night value of the sky (1551).
11. Decide the water look just under the surface (1538) and the evening gold on stone (1121, 1133).
12. Answer the four questions of Cairnlight (238; each has a default the work uses).
13. Decide whether tools should appear in the bar or in a wheel (658).
14. Decide whether four hangs should push a game to the interpreter (1461).
15. Pick whether a shift of a bare literal keeps `i64` (265).

**Ten minutes: do a small thing**
16. Sign the words of the three Market carts, with the key you keep (1224).
17. After merge: install the agent plugin from the marketplace (1985); run the Antigravity trial (1983).
18. Look on the host's own machines at the warm-up cost and at the custom section of the game file (2076, 2093).
19. Look at a phone once for the mute, the shell, and the stuck-draft offer (1512, 9).
20. Tell whether a lone Start before Select should reach the game (983).

**An hour on the handheld**
21. Run the device checks listed: 12-hour clock key, temperature after 30 minutes, mixer controls (306); the cart-palette run (281); the stick deadzone (239); the second ANS13 filter run (250).
22. Look at the saved shader programs on an ArkOS card (1714); check the second start (1458).
23. Try the handheld export on a real ArkOS card and a real EmuELEC card (1005).
24. Click at pause, lid close, volume (982).

**An evening: play, listen, judge**
25. Play Cairnlight's first two hours, a night, a cave, a village building, a ride on the track, slag and currents (1752, 1905, 1956, 1970, 1832, 1779, 1872).
26. Play each Romi game on the handheld (46, 64, 174, 665, 764, 1500, 1502); judge Glasskey's timing and OFFSET.
27. Play Steamworks (88), Ridge Run (575), Pinball (303), the showcase games (56), Wildfire Karts (1436).
28. Listen to native audio on the handheld (553, 554), the fuller mix (309), the filters (250), the Bellmaw and the unlock jingle (1528).
29. Try the numbers of the stick as a D-pad with a real thumb (1722).

**Days of the owner's kit**
30. Play Cairnlight for a week on the handheld with level 2 (829, 928, 1167); a week on a Mac.
31. Battery and heat, two hours each before and after (826).
32. Try Cinderbox and Hearthbox in Cakewalk, Cubase and FL Studio and on a Mac; sign them (168, 809).
33. Steam: the App ID work, the Deck, a Windows and a Mac build (476 to 513).

## Where each of the 521 open boxes stands

Line ranges of `TODO.md` per group (a box belongs to the group of its line; the first match in the table wins):

**Cairnlight** (159): 214, 220, 225, 228, 231, 235, 236, 238, 975, 1035, 1121, 1123, 1132, 1133, 1416, 1417, 1418, 1419, 1420, 1421, 1423, 1424, 1426, 1427, 1429, 1430, 1538, 1539, 1540, 1541, 1542, 1543, 1544, 1545, 1546, 1547, 1548, 1550, 1551, 1552, 1553, 1554, 1555, 1556, 1557, 1558, 1559, 1560, 1579, 1580, 1582, 1583, 1584, 1585, 1586, 1647, 1649, 1650, 1657, 1658, 1659, 1660, 1661, 1663, 1664, 1665, 1666, 1668, 1670, 1694, 1695, 1697, 1698, 1699, 1701, 1702, 1719, 1722, 1723, 1729, 1730, 1731, 1732, 1741, 1752, 1753, 1754, 1755, 1756, 1757, 1758, 1759, 1760, 1762, 1779, 1780, 1781, 1782, 1783, 1784, 1785, 1786, 1796, 1797, 1798, 1799, 1800, 1801, 1802, 1818, 1819, 1820, 1832, 1833, 1834, 1835, 1836, 1837, 1838, 1839, 1840, 1841, 1843, 1844, 1865, 1872, 1902, 1904, 1905, 1906, 1907, 1917, 1918, 1920, 1933, 1934, 1935, 1936, 1951, 1952, 1953, 1954, 1955, 1956, 1966, 1967, 1968, 1969, 1970, 1971, 1973, 1975, 1976, 1977, 2102, 2103, 2120, 2122, 2123

**Handheld** (67): 156, 306, 307, 308, 332, 343, 351, 353, 355, 356, 357, 358, 359, 553, 554, 556, 560, 562, 792, 793, 795, 796, 822, 826, 829, 830, 831, 832, 833, 865, 979, 982, 983, 984, 1004, 1005, 1142, 1167, 1178, 1410, 1411, 1412, 1413, 1455, 1456, 1457, 1458, 1459, 1460, 1461, 1462, 1463, 1464, 1465, 1563, 1564, 1565, 1566, 1567, 1568, 1569, 1570, 1571, 1572, 1573, 1574, 1591

**Other games** (54): 46, 50, 51, 52, 56, 64, 65, 71, 88, 91, 92, 95, 96, 98, 158, 159, 174, 186, 293, 303, 475, 575, 665, 764, 797, 800, 805, 810, 962, 1432, 1433, 1434, 1435, 1436, 1439, 1494, 1495, 1496, 1497, 1498, 1499, 1500, 1501, 1502, 1527, 1528, 1529, 1530, 1531, 1532, 1533, 1534, 1535, 1536

**Language** (50): 366, 399, 404, 407, 419, 429, 514, 517, 521, 527, 856, 944, 1293, 1304, 1307, 1308, 1317, 1332, 1399, 1401, 1402, 1403, 1404, 1405, 1406, 1407, 1408, 1467, 1468, 1469, 1470, 1471, 1472, 1473, 1474, 1475, 1606, 1607, 1608, 1609, 1610, 1611, 1612, 1613, 1614, 1615, 1616, 1617, 1618, 1619

**Console core** (44): 15, 239, 276, 281, 284, 287, 289, 577, 590, 594, 595, 596, 602, 603, 618, 620, 622, 623, 624, 627, 632, 634, 638, 658, 659, 661, 662, 781, 990, 993, 995, 1014, 1025, 1288, 1365, 1366, 1392, 1393, 1443, 1444, 1479, 1480, 1481, 1482

**Website and editor** (33): 9, 326, 346, 347, 348, 1484, 1485, 1486, 1487, 1488, 1489, 1490, 1491, 1492, 1512, 1517, 1518, 1519, 1520, 1521, 1522, 1523, 1524, 1525, 1809, 1884, 2053, 2054, 2055, 2056, 2057, 2058, 2059

**Compiler and JIT** (31): 35, 41, 43, 197, 262, 264, 265, 266, 267, 568, 910, 925, 928, 1596, 1597, 1598, 1599, 1600, 1601, 1602, 1604, 1621, 1622, 1623, 1624, 1625, 1626, 1627, 1628, 1629, 1630

**Agent kit** (22): 1983, 1984, 1985, 1986, 1987, 1988, 1989, 1990, 1991, 1992, 1993, 1994, 2032, 2033, 2034, 2035, 2036, 2037, 2038, 2039, 2040, 2041

**Ember Window** (18): 2003, 2004, 2005, 2018, 2019, 2020, 2023, 2024, 2025, 2026, 2072, 2073, 2075, 2076, 2084, 2093, 2094, 2096

**Music and plugins** (16): 154, 161, 162, 167, 168, 169, 245, 246, 248, 250, 309, 311, 312, 319, 321, 809

**Tests and CI** (16): 876, 877, 998, 1355, 1633, 1636, 1637, 1638, 1639, 1640, 1677, 1682, 1683, 1684, 1685, 1714

**Market and scoreboards** (11): 302, 476, 482, 486, 493, 497, 503, 1044, 1046, 1224, 1226

