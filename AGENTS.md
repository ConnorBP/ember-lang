# AGENTS.md — Working in `ember-lang`

Repo-level guide for AI coding agents working on Ember (language, JIT/interpreter/WASM backends, Ember Pocket retro console, web IDE, and VST3 audio plugins).

## 1. Repository Layout

| Path | Purpose |
|---|---|
| `src/` | Compiler core: lexer, parser, sema, ThinIR, linear-scan regalloc, x86-64 tree-walker, ThinIR x86-64 (`emit_x64`), ThinIR ARM64 (`emit_arm64`), ThinIR interpreter (`thin_interp`), AOT WebAssembly (`thin_emit_wasm`), safety/sandbox |
| `extensions/` | 15 addon extensions (`array`, `audio`, `call_raw`, `coroutine`, `gc`, `io`, `lifecycle`, `map`, `mat`, `math`, `quat`, `string`, `sync`, `thread`, `vec`) + 2 pass extensions (`opt`: 23 names / 22 classes; `obf`: 7 names) |
| `console/core/` | Ember Pocket (`EP-16` / `EP-16+`) console core, C ABI (`ec_*`), 160 natives, music sequencer/mix, voxel/block engine, `@shader` GLSL ES 3.00 transpiler, catalog, market, leaderboards, blobs |
| `console/native/` | Native SDL2/headless host, tick-timed `AudioScheduler`, AOT DSP filters (`pocket_filters`), GL shader/voxel renderer, JIT crash guard |
| `console/carts/` | 29 bundled carts (`hello.ember` single-file; others `<id>/main.ember` + flat parts + `icon.bmp` bundled to `<id>.ember`) |
| `console/tests/` | Headless core tests, ABI tests, audio/filter parity tests, IDE logic/docs tests, game playthrough tests |
| `web/console/` | Browser console, IDE, Music panel, Plus shell, AudioWorklet (`filter_worklet.js`), generated `ember_console.js`, `ember_console_js.js`, `filter_modules.js`, `ide_docs_data.js` |
| `functions/` | Cloudflare Pages API (`/api/v1/*`: auth, publish, market, leaderboards, telemetry) |
| `examples/` | `ember_cli.cpp`, VST3 wrapper & 13 plugins, `filters/` (`howl`, `cascade`, `prism`, `squelch`, `reverb_room`, `bus_glue`), `filter_plugin/aot/`, `music_plugin/` |
| `docs/guide/` | User-facing guide embedded into `web/console/ide_docs_data.js` by `tools/embed_console_docs.cjs` |
| `docs/spec/` | Technical specs (`TYPE_SYSTEM`, `COMPILER_PIPELINE`, `CODEGEN_SPEC`, `CODEGEN_SPEC_ARM64`, `SAFETY_AND_SANDBOX`, `BINDING_API`, `MEMORY_AND_GC`, `PASS_SYSTEM_DESIGN`) |
| `ai-skills/` | Prompt-time skills for agents (`ember-language`, `ember-console`, `ember-game-maker`, `ember-music`, `ember-look`) |
| `web/console/agent/`, `plugins/ember-pocket/` | The agent kit: `ember-kit.mjs` (check, play, test, soak, docs, link, live, init, mcp; `live` serves the web app on 127.0.0.1 with the project's game and takes back reports that `play` repeats) served by the site at `/agent/`, its page, and the Claude Code plugin (copies kept by `tools/agent_kit/sync_plugin.py`) |
| `tools/` | Build, hash/stamp, bundling, docs embedding, web gate, music balance, and handheld packaging scripts |
| `tests/lang/` | 1,490 `.ember` language tests |

## 2. Skills to Load

- Writing/debugging general `.ember` scripts, IR passes, CLI, VST3: [`ai-skills/ember-language/SKILL.md`](ai-skills/ember-language/SKILL.md)
- Making a whole game with the agent kit (the working loop, tests, link): [`ai-skills/ember-game-maker/SKILL.md`](ai-skills/ember-game-maker/SKILL.md)
- Building/debugging Ember Pocket / Plus games, `@shader`, `vox_*`, dynamic music/mix, cart bundling: [`ai-skills/ember-console/SKILL.md`](ai-skills/ember-console/SKILL.md)

## 3. Build & Test Commands

Build out-of-tree (C++17, Ninja, GCC/Clang; MSVC x64 is unsupported):

```bash
# Native build + console runtime (headless — no SDL2 required)
cmake -S . -B /tmp/ember-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DEMBER_BUILD_POCKET_NATIVE=ON -DEMBER_POCKET_HEADLESS_ONLY=ON
cmake --build /tmp/ember-build -j$(nproc)

# Core unit tests (exclude live/QEMU tests on a normal dev box)
ctest --test-dir /tmp/ember-build -E 'linux_console_headless|linux_market_live|qemu|live|bench' -LE soak --output-on-failure

# Fast focused console checks
/tmp/ember-build/console_headless_test --repo "$PWD" --music-only
/tmp/ember-build/console_headless_test --repo "$PWD"
/tmp/ember-build/pocket_audio_test
/tmp/ember-build/pocket_filters_test
```

Key CMake options:
- `EMBER_BUILD_POCKET_NATIVE=ON` (`EMBER_BUILD_LINUX_CONSOLE` is a deprecated alias)
- `EMBER_POCKET_HEADLESS_ONLY=ON` (skip SDL2; `EMBER_LINUX_HEADLESS_ONLY` is a deprecated alias)
- `EMBER_JIT_LEVEL_DEFAULT=0|1|2` (0; the programs handed out for handhelds are built with 2: `tools/build_handheld_runtime.sh`, the PortMaster zip in `release.yml`)
- `ENABLE_FUZZERS=ON` (requires Clang for C and CXX; enables ASan/UBSan + `-UNDEBUG`)
- `EMBER_BUILD_VST3=ON|OFF`, `EMBER_FILTER_LAB=ON|OFF`, `EMBER_WASM_INTERP=ON`

## 4. Web Modules, Generated Files & Verification Gate

Keep generated files in sync whenever you touch their inputs:

| Changed inputs | Required rebuild command | Verification command |
|---|---|---|
| `docs/guide/**/*.md`, `tools/embed_console_docs.cjs` | `node tools/embed_console_docs.cjs` | `node tools/embed_console_docs.cjs --check` (512 KB cap on `web/console/ide_docs_data.js`) |
| `console/carts/<id>/*` | `node tools/bundle_carts.cjs` | `node tools/bundle_carts.cjs --check` |
| `CMakeLists.txt` (`EMBER_CONSOLE_CARTS`) or carts | `node tools/build_web_carts.cjs` | `node tools/build_web_carts.cjs --check` |
| `examples/filters/*.ember`, `web/console/filter_worklet.js` | `bash tools/build_filter_modules.sh [EMBER_CLI]` | `bash tools/build_filter_modules.sh --check [EMBER_CLI]` |
| Any `src/`, `console/core/`, `console/kern/`, `extensions/math/`, cart headers, `CMakeLists.txt` | `bash tools/build_console_web.sh --no-test && bash tools/build_console_web.sh --fallback --no-test` | `bash tools/test_console_inputs_hash.sh` and compare against `console/web_module_inputs.txt` |

Notes for web builds:
- Emscripten (`emsdk_env.sh`) and Node 22 must be on `PATH`.
- `tools/build_console_web.sh` rebuilds and stamps `web/console/ember_console.js` (WASM EH) and `web/console/ember_console_js.js` (wasm2js pure-JS fallback) and updates `console/web_module_inputs.txt`.
- **`web/console/` static gate rules:** every non-generated JS/HTML/CSS checked by `tools/check_console_web.sh` must be pure ASCII, avoid forbidden APIs (`alert(`, `confirm(`, `prompt(`, `window.open(`, `insertAdjacentHTML`, `outerHTML =`, `document.write`, `eval(`, `new Function`), and mark every `innerHTML` line with `// innerHTML: escaped lexer output`.
- **Safe web gate:** run `tools/check_console_web.sh` with a scratch copy so an unexpected exit cannot touch your shell, and pass `CONSOLE_WEB_PART=K/5` (`1/5`..`5/5`, matching CI) or `CONSOLE_WEB_DEPLOY_CHECK=1`:
  ```bash
  G=$(mktemp -d)
  sed '12s/.*/trap : EXIT/' tools/check_console_web.sh > "$G/gate.sh"
  CONSOLE_WEB_PART=1/5 bash "$G/gate.sh" "$PWD"
  ```
- **Music balance check:** `node tools/music_balance.cjs --cart <id>` (Node-only, uses real `filter_modules.js` WASM filters).
- **Doc example checks:**
  ```bash
  node console/tests/docs_examples_test.cjs "$PWD"
  node console/tests/ide_logic_test.cjs "$PWD"
  ```
  If you edit insertable code blocks in `docs/guide/` or flip `APPLIES` rows in `tools/embed_console_docs.cjs`, update `NOT_IN_A_CART` in `web/console/ide_docs_ui.js` only if the intentionally non-cart-compatible set changes.

## 5. Adding or Editing Console Carts

- Multi-file cart dir: `console/carts/<id>/main.ember` + flat part files (`^[a-z0-9_-]+\.ember$`, max 64 chars) imported via exact `import "name.ember";` lines, LF endings, trailing newline.
- Icon: `console/carts/<id>/icon.bmp` (24×24, 24-bit uncompressed Windows 3.x BMP; core accepts up to 48×48, 8/24/32 bpp `BI_RGB`).
- Metadata headers (first 32 lines / 4,096 bytes): `// @cart.title:`, `// @cart.author:`, `// @cart.tag:`, `// @cart.version:`, `// @cart.version_code:`, `// @cart.min_runtime_version:`, `// @cart.shell: pocket|plus`.
- Register `console/carts/<id>.ember` in `EMBER_CONSOLE_CARTS` in `CMakeLists.txt` (both `console/embed_carts.cmake` and `tools/build_web_carts.cjs` read it).
- Rebuild bundles (`tools/bundle_carts.cjs`), web cart copies (`tools/build_web_carts.cjs`), and both web modules (`tools/build_console_web.sh`).

## 6. Repo Rules & Safety Constraints

- **No AI attribution** in commit messages or PR descriptions (`Co-Authored-By`, `Generated with`).
- **Privacy:** never commit local filesystem paths, emails, real names, credentials, or private LAN IPs.
- **Stop hook (`.agents/hooks.json`):** checks unchecked `- [ ]` items in `TODO.md` and `docs/ROADMAP.md` on `Stop`. Create `.agents/PAUSE_TODOS` to temporarily pause automatic continuation in a checkout.
- **Do not edit** `thirdparty/`, `.em` wire format (`src/em_file.hpp`), `ThinOp` enum (`src/thin_ir.hpp`), or pass interface (`src/ember_pass.hpp`, `src/ember_pass_registry.hpp`) without an explicit design task.
- **Use `mktemp -d`** for temporary outputs; avoid destructive recursive deletes on shared paths or worktrees.
- **Verify CI before merging:** wait for all required checks (including `linux-arm64-qemu` when relevant); Cloudflare preview status alone does not count.
- **Do not sit idle waiting on CI:** while a PR runs CI under `tools/ci/wait_pr_ci.py`, continue implementing the next unblocked `TODO.md` items in parallel isolated worktrees, verify locally, and stage them for the next consolidated batch PR. Never spam single-change PRs or push unrelated edits to a PR currently running CI; cancel superseded runs immediately when pushing fixes.
- **Local fixture verification:** whenever adding, flipping, or renaming `tests/lang/` fixtures, run `tests/run_lang_tests.sh` AND `backend_conf_corpus` locally before pushing so `sema_invalid_*`/`valid_*` prefixes and `tests/backend_conf/allowlist_*.txt` stay in sync.
- **Automated maintenance cron rules:** see [`docs/MAINTENANCE_CONSTRAINTS.md`](docs/MAINTENANCE_CONSTRAINTS.md).
