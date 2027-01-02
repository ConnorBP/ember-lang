# The agent kit: anyone's own coding agent makes and tests games for the Ember Pocket, with nothing but the website

Wish of the owner (31 December 2026): somebody with a Claude Code or Google Antigravity subscription should quickly make games here and have them tested automatically, with the power the tests of this repository have, but with only the running web app; the skills and the knowledge of language and engine should come along by themselves.

## Decision: ONE harness, TWO doors
The core is a HARNESS: one file, `ember-kit.mjs` (Node 18 or newer, no packages, no build step), served by the website. It fetches the engine (`ember_console.js`) from the site, keeps it in a cache and runs games without a window.
Door 1: a command line (`node ember-kit.mjs play ...`). Every coding agent has a shell; it can loop, write tests and look at the PNG files. Door 2: `node ember-kit.mjs mcp`, the same functions as a small MCP server over stdio: pictures come straight into the conversation, and clients without a shell can use it.
Not chosen: an MCP server on our own server (we would run strangers' games and pay for it; it cannot read the user's files) and an MCP server alone (an agent could not write a test that loops, and each step would cost a round through the model).
Proof (31 December, live site, Node 22): engine ready in 21 ms, a 3D game compiled in 116 ms, 1,800 ticks (30 s of play) of Ridge Run in 1.3 s with a right picture.

## Phase 1 (this job)
### Commands (each: exit 0 good, 1 the game failed, 2 wrong use; `--json` for a machine)
- `init [DIR]`: writes the project: `game/main.ember` (a tiny playable game), `tests/first.test.mjs`, the skills for both agents, the MCP entry for both, `AGENTS.md` and a `CLAUDE.md` that points to it. NEVER overwrites a file; an existing JSON config is merged (other entries stay, broken JSON is left alone and reported). Says what it wrote.
- `check FILE|DIR`: compile; each finding as `file:line:col message` (several files through the page's own `cart_bundle.js`, so line numbers are those of the user's file).
- `play FILE|DIR --keys "right 30, right+a 4, wait 20, (left 5, a 2) x3" [--ticks N] [--seed N] [--shots 0,60,120|every:30] [--sheet out.png] [--watch "gx,gy,score"] [--saves DIR]`: runs, reports ticks, end (ok, stopped with a fault: message, file, line), peak and mean cost against the budget in per cent, trace lines, watched values at each shot, sounds started; writes pictures (3x, with the light plane as the page shows it) and one contact sheet with the tick under each picture.
- `test [FILES]`: runs `tests/*.test.mjs`; each exports tests that get a game object: `hold(keys, n)`, `press(key)`, `wait(n)`, `get('name')`, `get('arr[3]')`, `shot(name)`, `pixel(x,y)`, `log()`, `cost()`, `saves`, `restart({keepSaves:true})`, `until(fn, maxTicks)`. A small `expect`. Same seed, same keys, same result.
- `soak FILE [--runs 50] [--ticks 3600]`: random but repeatable players; finds faults, ticks over budget, a picture that never changes; prints the seed and the key script that repeats a finding.
- `docs [WORDS]`: searches the guide and the natives' signatures (from the page's own data), prints a few hits; `docs --list`.
- `link FILE|DIR`: the page's own share address (`#share=...`, same code as cart_share.js) that opens the game in the web app; says so when the game is too long for it.
- `mcp`: tools `ember_check`, `ember_play` (pictures as image content), `ember_test`, `ember_soak`, `ember_docs`, `ember_link`; server `instructions`; JSON-RPC over stdio, newline separated; nothing but protocol on stdout.
- `update`: fetches kit, engine and skills of the site's present stamp. `version`.
### The engine
From the site, by the stamp in `<meta name="ember-build">`. The site answers 200 with the start page for a path that does not exist: check the content, never trust the status alone. A manifest `agent/manifest.json` (made at staging) lists every file the kit needs with length and SHA-256; a file that does not match is not used. Offline: the cache. `--site URL` / `EMBER_SITE` for a local copy.
### Reading a game's state
The web module cannot read globals. New export `ec_watch(name)` on `ec::watch_value` / `read_global_i64` (ember_console.hpp:108 to 122), so that `get('score')` works in the kit. Read only. An older module without it: a clear message.
### Skills
Source: `ai-skills/ember-language`, `ai-skills/ember-console` (kept as they are, one source) and a new third, `ai-skills/ember-game-maker`: the way of working (idea, smallest playable version, play it, look at the pictures, test, soak, link), how to use the kit, what makes a game good here (clear at once what to do next, decisions instead of busywork, readable picture at 160 x 144, sound), the ten most frequent mistakes with the compiler's message for each. Written from REAL errors: let a fresh agent make a game with it and note what it got wrong.
### The website
`web/console/agent/` : `ember-kit.mjs`, the skills (copied at staging), `manifest.json`, `index.html` (a page in the site's look: one command to copy for Claude Code, one for Antigravity, what one can say to the agent, one picture). Real `/llms.txt`. A link "Make games with your own AI agent" where the page offers help. Works on a phone.
### Plugin
`plugins/ember-pocket/` as a Claude Code plugin (skills and MCP) with a marketplace file in this repository; Antigravity's CLI can import a Claude Code plugin (`agy plugin install`). Exact formats: see the section "Facts about both agents" below.
### Safety
Games run in the WebAssembly sandbox. The kit (MCP server and command line) reads and writes only below the project folder (every file of a game is checked by itself; links resolved; `..`, absolute paths outside and the Windows forms refused). No login, no key, no telemetry; publishing stays with the person in the browser. The kit prints what it fetches from where.

After the review (31 December 2026):
- **Tests run in a locked process.** They are JavaScript an agent wrote; whoever allows `mcp__ember__*` would otherwise allow any program. `--permission` (Node 22.13 and later; `--experimental-permission` in 20): reads the tests' folder, the kit and its cache, writes `.ember-kit/out/tests`, no programs, no workers, empty environment, a time limit. The process measures its lock before anything of the agent's runs, and nothing runs when it has a hole. Found by trying (22.16, 22.24): the permission model leaves open the network (Node 25 locks it), signals, `node:sqlite` on any file (switched off), and links inside an allowed folder (searched for first). Node 18: no lock, and the report says `limits: NONE`.
- **The site is the person's choice.** The engine is program code. A site named in a project's files is never used; `--site`/`EMBER_SITE` for another site on the internet is asked about once, at a terminal, and kept in the cache folder; an agent's shell has no terminal and is refused. Addresses of this machine are taken as they are.
- **What the fingerprints are worth**: list and files come from the same site: they catch damage and mixed versions, not a changed site. The page and the kit say so.
- **Not recommended any more**: allowing `Bash(node ember-kit.mjs *)`. The file lies in the project, where an agent can change it.
- Files are fetched as `name?v=<sha>`: the host keeps `.js` files for four hours under their plain address, so after a deploy the new list would have met the old engine.

## Phase 2 (after it)
`node ember-kit.mjs live`: serves the page from the cache on 127.0.0.1 with the project's game, which swaps itself, state kept, at every save: the person plays while the agent builds. (Not a socket from the public page to the person's computer: Chrome asks for permission for that since 2026.) A panel "Your agent" in the web app. Sound as WAV. Touch, a second pad.

## Done when
A fresh agent of each kind (Claude Code, Antigravity) in an empty folder, given only the one command from the page and "make me a small game about a lighthouse", delivers a game that compiles, is tested, and opens in the web app by its link.

## Facts about both agents
Read on 31 December 2026 from code.claude.com/docs and from the documentation shipped with Antigravity's CLI.

### Claude Code
- Project `.mcp.json`: {"mcpServers":{"ember":{"type":"stdio","command":"node","args":["${CLAUDE_PROJECT_DIR:-.}/ember-kit.mjs","mcp"],"env":{}}}}. ${VAR} and ${VAR:-default} work in command, args, env. The user is asked once to approve a project's server.
- Plugin: `.claude-plugin/plugin.json` (only `name` required; kebab-case), `skills/<name>/SKILL.md` and `.mcp.json` at the plugin's root; `${CLAUDE_PLUGIN_ROOT}` there. Marketplace: `.claude-plugin/marketplace.json` at the root of the repository: name, owner{name}, plugins[{name, source}]; source "./plugins/ember-pocket" works for a cloned repository; {source:"git-subdir", url, path, ref} fetches only that folder.
- Commands: `/plugin marketplace add ConnorBP/ember-lang`, `/plugin install ember-pocket@<marketplace>`; shell: `claude plugin marketplace add ...`, `claude plugin install ...`. A marketplace added as a plain URL cannot use relative sources (use git-subdir).
- Skills: `.claude/skills/<name>/SKILL.md`; description (first 1,536 characters count, key use first); under 500 lines, more in files beside it.
- MCP results: PNG images are shown to the model; text over 25,000 tokens or 50,000 characters goes to a file: keep results short. Server `instructions` are cut at 4,096 characters and are loaded at the start (tools may load later by search): say in the first words what the server is for. Tool descriptions: search words first.
- A stdio server must start within 30 s; idle limit 30 minutes.
- Permissions: {"permissions":{"allow":["mcp__ember__*"]}} (offer it, never write it; not the Bash form, see Safety).
### Antigravity (CLI and IDE)
- Workspace folder `.agents/`: skills in `.agents/skills/<name>/SKILL.md` (same format), rules in `AGENTS.md` / `GEMINI.md`. 
- MCP: global `~/.gemini/config/mcp_config.json`; workspace `.agents/mcp_config.json` (the website's docs name it; the docs shipped with the CLI name only the global file and `plugins/<name>/mcp_config.json`: TEST which one the installed version reads; a workspace plugin `.agents/plugins/ember-pocket/{plugin.json,mcp_config.json,skills/}` is the documented fallback). Format {"mcpServers":{"ember":{"command":"node","args":[...],"env":{}}}}. No variables documented: use an absolute path written by `init`.
- `agy plugin install` imports a Claude Code plugin (`.claude-plugin/plugin.json`). `/mcp` shows the servers.
- In Restricted Mode a workspace's servers stay off until the folder is trusted.

## Antigravity trial (written down, not run)

The Antigravity command line (`agy`) was not run for phase 1. Steps for whoever runs it:

1. Make an empty folder, run the page's one command (`curl -fsSL https://ember.segfault.site/agent/ember-kit.mjs -o ember-kit.mjs && node ember-kit.mjs init`).
2. Open the folder in Antigravity and trust it. Check that `.agents/skills/ember-game-maker/SKILL.md` is listed as a skill.
3. In Antigravity's MCP view, look for the server "ember". `init` wrote it in two places because its docs name only the plugin form: `.agents/mcp_config.json` and `.agents/plugins/ember-pocket/mcp_config.json`. Note which one it shows, then remove the other from `init` (and from this plan) and from the staged tests.
4. If neither shows, check that the absolute path to `ember-kit.mjs` in that file is right and that `node` is on the PATH Antigravity starts with.
5. Ask: "make me a small game about a lighthouse, test it, and give me the link". Note every mistake against the language or the kit, as the Claude Code trial did, and repair `ai-skills/ember-game-maker/SKILL.md` and the kit's messages from it.
6. If it has no MCP, it can use the shell form (`node ember-kit.mjs check game`, and so on), which the skill also lists.

Checked without running it: the files `init` writes follow the shipped docs (`.agents/skills/NAME/SKILL.md` with `name` and `description`; plugin folder `.agents/plugins/NAME/` with `plugin.json` and `mcp_config.json`; `mcpServers` with `command`, `args`, `env`).

## What the two Claude Code trials found (haiku, local staged site)

- Trial 1 (MCP door): the shell form of `check` and `play` failed because only `init` was told the local site; later commands went to the public site. Fixed: `init` remembers a site that is not the public one, in `.ember-kit/installed.json`. The agent also stopped at a link that opens on 127.0.0.1: the link command now says which site it opens on. It could not delete the starter test; the skill now says to rewrite it.
- Trial 2 (shell door only): the agent wrote button numbers into its game from the kit's table (0 up, 1 down, 2 left, 3 right), but the page numbers them 0 left, 1 right, 2 up, 3 down, 6 start, 7 select. The kit, the starter game and two skills had it wrong, and games tested with the kit would have played with swapped keys on the page. Fixed in all of them; the test now reads the page's own key map (`web/console/app.js`) and compares.

## What the review's trials found (haiku, local staged site, no shell, "make a small game about a night train, test it, give me the link")

- Trial 3: a jump-and-run on the roof of a train; compiled at the second try. `ember_test` refused to run: the check of the lock asked Node "may I read files?" without naming one, and Node 22.16 answers yes for some names of folders although nothing is open. The agent said honestly that its tests had not run. Mended (the question names a file), with a test. Its six tests then passed unchanged.
- Trial 4, after that: three tracks, tickets and rocks; compiled at once, six tests, soak, link; the link opened and played in the page. Its two slips became `toBeFalsy`/`toBeNull` in `expect`, a clearer message for `hold(script, n)`, and `docs` that gives the nearest places when none has every word.
- Both games are plain but whole: goal, controls and lives are clear in the first picture, sound at every event, restart with one button. Neither asks for a real decision, though the skill asks for one.

## Phase 2: the live page and reports that `play` repeats (kit 1.2.0)

What it is. `node ember-kit.mjs live [GAME]` (MCP: `ember_live`) serves the real web app on `127.0.0.1` with the project's game open and running. The agent's saves reach the page by themselves; what goes wrong while the person plays comes back to the agent as a report with a key script that `play` repeats.

Pieces.
- A second list of files, `agent/live_manifest.json`, written as the very last step of `tools/stage_console_site.sh` (after the stamp and the service worker, so it carries the build stamp itself). It names the 64 files of the page (about 16 MB) with length and SHA-256 and leaves out the worker, the install parts, the shipped games, the admin page and the kit's own files. The kit fetches it and the files only when `live` is used, compares them, keeps them in its cache by content (so `--offline` works afterwards), and refuses a page of another build than its list.
- Serving. `LiveServer` listens on 127.0.0.1 on a free port. A file is found by its name in the list and nowhere else; no path is built from the address. The page is made fit (`prepareLivePage`): no service worker, no web manifest, no install script; a random token and `agent/live_page.js`/`.css` come in. `live_page.js` is the only code that knows the live mode; `app.js` has a few `LIVE` branches (no market, no score server, no launcher, no shared links, no auth).
- Swapping. The kit polls a signature of `loadProject` (fs.watch only hints), waits 150 ms of quiet (a burst of saves is one version), bundles and checks with the same code as `check`. A good version goes to the page by a long poll (`/__live/state?since=N`; three pages are kept waiting, more ask again after two seconds, because a browser opens only six connections to one address). By default the page uses the engine's own hot swap (`ec_load` with flags 0: globals are carried over by name and type, as when you edit in the page with "Keep state"); a version with another title or another `@entry` starts anew, because a hot swap does not run `@entry` again; `--restart` starts the game again at every save instead. A version that does not compile leaves the old game running and shows `file:line:col message`. The saves of the game live in memory of the page, so they stay across swaps and are lost on a page reload.
- Recording. The page wraps the engine's `set_seed`, `set_pad_caps`, `load`, `reset`, `tick_ex`, `resume` and keeps seed, caps, the saves at the start, and the buttons of every tick as runs `[mask, n]` or `[mask, n, lx, ly, rx, ry]` (at most 100,000 runs and 1,000,000 ticks, then `cut: true` and the report says so). A fault or the button "Send to my agent" POSTs it with the screen (framebuffer, palette, light plane; the engine's own whole picture where a graphics chip draws the shaders) and the line of the fault as a number.
- Reports. The kit checks the report field by field (no free text, unknown fields refused), plays it with the engine from the very key script it hands out (`Game.boot` with the seed, saves and caps), compares the fault tick and the picture (screen, palette, light plane), and writes `.ember-kit/out/live/report-N/` (`summary.txt`, `report.json`, `picture.png`, `keys.txt`, `game/` with the version that ran, `saves/` when the game had saves). The last 5 are kept; the folder name is a counter. `ember_live` with `report: true` / `live --report [N]` reads one back, with control characters taken out of every line. `play` got `--keys-file`, `--saves-in` (read only) and `--pad-caps` for it, and key scripts the word `exact` at their start: buttons (also those without a name, `bits=N`) and sticks go in as they were recorded, nothing is worked out from them again.
- Differences the report names openly: a game changed while it ran (the report holds the last version that ran from the start; `--restart` makes reports exact), big saves/blobs, a gamepad plugged in or out, `gpu()` (the kit answers 0), resume after a fault, a cut recording, a replay that does not show the page's picture (stored as NOT CONFIRMED; the file and line of the fault are there all the same).

Guards and their controls (`agent_kit_safety_test.cjs`; each test also runs on a copy of the kit with that guard cut out, and must then see the damage): the Host check (DNS rebinding), Origin, Sec-Fetch-Site (for pages and for the state), the method check, the token, the headers (nosniff, same-origin resource policy, frame ban, CSP), the size limit (both places), the unknown-field check of reports, the ring of 5 reports, links in place of report folders, two Host lines, what a link in another web site may open, listening on 127.0.0.1 only (127.0.0.2 is not answered; the control listens on every address and is), the service worker stripping, a part of the game that is a link out of its folder (never reaches the page), the end of the MCP process stopping the server, and the cleaning of text of a report read back. Not controlled: the rate limit of 20 reports in ten seconds (tested, no control) and the lookup of names in the list (the map is the only way to a file, so there is nothing to cut out).

Who can open it. Not other computers. Not other web sites: they are refused, with one exception since the review: a plain link to the bare start page (`Sec-Fetch-Mode: navigate`, `Sec-Fetch-Dest: document`, GET, exact Host, no query), because the person's agent may itself live in a web page. Such a site gets nothing of it: `Cross-Origin-Opener-Policy: same-origin` cuts the tie to the tab, the frame ban and the resource policy stay (tried in a browser from three kinds of other origins). NOT kept out: other programs and other users of the same computer; whoever can connect to 127.0.0.1 can fetch the page, and the token in it. The page, the skill and the code say so.

Tests. `agent_kit_test.cjs` (list of files, the four kinds of game: one file, Cinder Run in several files, a syntax error, a fault on a button; the long poll, one version for a burst, offline start, a damaged page file, MCP `ember_live`, reports with `play` repeating the fault tick, with a control of other seeds). `tools/page_check/live_check.mjs` drives a real browser: it reaches a fault, takes the report, and gets the same fault at the same tick with `play`; hot swap keeps state (the game's own counter goes on, a new global is there), `--restart` starts it again, an error line, only requests to its own address and only listed files, no console complaints, no refusals logged by the kit; it takes the pictures (`live_*.png`).

### What the review of phase 2 found (31 December 2026)

- After any hot swap a fault was reported at tick 0 (the engine answers 1 for a hot swap, and the page took that for a fault at the start), for the version the play had begun with: every report after the first save was useless. Mended, with a control page that has the repair cut out.
- When old reports were taken away, a link in place of a report folder (a project somebody else made can hold one) was followed. Mended: only real folders, only files of the names the kit writes; the same for reading.
- Shader games on a graphics chip never repeated: the engine leaves holes in its picture there. Reports were checked with other keys than the script had (buttons without a name, the memory of the stick); "Send to my agent" after a fault said that there was none.
- The page: its line stayed on "does not answer" after an outage; it never heard that the kit had ended; opened while the last save did not compile it had no game; in a narrow window beside a terminal the line was below the fold, on a phone held sideways nowhere.
- A new game written over the starter game ran without its `@entry`.
- Trials (haiku, "Make me a small game about a lighthouse keeper. Let me watch while you build it."): the first opened the live page at once but wrote its address only at the end; the tool's answer and the skill now say that the person does not see results of tools, and the second trial wrote it in its next sentence. The first session then got a report from a real browser (a fault put into its game: index 3 of 3 at the third wreck) and "it crashed while I was playing, fix it": it fetched the report, repeated it, found a second cause beside the first (two wrecks in one tick), repaired both, played the same buttons on its game without the fault, and added a test.

## Round 3 (kit 1.3.0, 1 January 2027), as built
- **Sticks and Plus buttons.** `parseKeys` takes `random:SEED[:TICKS][:plus]`; the classic player is unchanged draw for draw. `--pad auto|pocket|plus` (auto reads the game: `stick(`, `pad_caps(`, `btn(8..13,18,19)`); the repeat command carries `--pad plus`. Tests: `stick(x,y,n)`, `aim(x,y,n)`, `pad(kind)`.
- **Fields.** `ec_watch` walks `.field` and `[i]` through struct layouts, fixed arrays and lists of structs (`watch_walk`). An old engine says "run update".
- **Endless worlds.** `RegionHost` is a synchronous twin of the page's region driver (2 MiB a region, 64 MiB all). `--saves FILE` reads and writes the page's worlds file (`world_file.js`), or a saves-panel file; a folder still works.
- **Live.** `.ember-kit/live.json` (mode 0600) keeps port and session secret; a restart in the same folder reuses them, the open page refetches from version 0 and says so. Address `http://127.0.0.1:PORT/k/KEY`: key good for 15 minutes, spent at first use, then a cookie `ember_live_PORT` (HttpOnly, SameSite=Lax, 12 h). Every other path needs the cookie. The live page's small saves go to localStorage.
- **Reports.** `start` (the version the recording began with) is sent; `makeReport` writes `versions/vN/` and the repeat is `play versions/vS --swap T=versions/vN ...`.
- **Audit repairs.** Saves files and blobs go through `guardPath`, a blob is at most 131,072 bytes; the repeat line of `soak` uses `shellWord`.
- **Node.** Only 22.16 and 22.24 could be run here; 18, 20 and 24 were checked by reading for newer APIs only.
