# ember — gap analysis, 2026-12 refresh

Date: 2026-12-17. Location: `docs/planning/GAP_ANALYSIS_2026-12.md`. Revised after a senior
review that re-ran the headline probes: three of the original P0s are specified behaviour (written
below as spec changes), two were demoted to P1, and the iOS, border and TODO plans gained the
items the first draft lacked.

This is the 2026-12 refresh of the gap analysis. It does **not** supersede or edit
`docs/planning/GAP_ANALYSIS.md`, the original v1 completeness audit. That document stays
as the record of the v1 decisions. Two of its claims are now dated, and §5 below lists
them: "baseline JIT, no interpreter" (line 17) and "richer collection APIs deferred".

The roadmap entries for everything here are in the new `docs/ROADMAP.md` section
"2026-12 review — new directions & gap backlog". Each entry points back to a `GA-*` ID
in this document. The active queue entries are in `TODO.md`.

---

## 1. Method

Six review dimensions ran in parallel:

| Dimension | Focus |
|---|---|
| spec-vs-impl | normative specs and guides against the shipped compilers |
| caveats | `TODO`/`KNOWN GAP`/"deferred"/"not yet" markers in code and docs, and the audit backlog |
| safety | sandbox, memory, permissions, diagnostics |
| perf | runtime codegen, interpreter, compile throughput |
| platforms-console | iOS, native Ember Pocket on every platform, the virtual border |
| dx-docs | toolchain, embedding API, editor support, docs |

Each dimension wrote probe programs and ran them: about 110 spec probes, a 347-file and a
307-file `tests/lang` sweep, and targeted probes in the other dimensions.
Results are labelled by the binary that produced them:

- **[x64]** `build-release/ember_cli` from the in-flight `feat/thinir-loop-opts-linux-bench`
  checkout. Its frontend, sema, globals, lexer, interpreter and extensions are unchanged from
  master; the branch only touches `extensions/opt`, the bench, and 3 lines of `thin_emit.cpp`.
- **[x64-master]** `ember-lang-arm64/build-x64/ember_cli`: master plus the ARM64 port, with
  opt/emit/interp unchanged from master.
- **[arm64]** the `feat/linux-arm64-jit` build, run under `qemu-aarch64 -cpu cortex-a35`.
- **[interp]** `console_run`, which runs the ThinIR interpreter that the web console and
  `ember_pocket_native` use. Probes were wrapped as carts.
- **[selfhost]** `ember_selfhost_preview`.

All file:line citations are anchored to master (`f4417db`).

The planner re-ran the following headline probes before ranking. They reproduce as stated:
`q07` (defer/throw), `p51` (const array), `p44` (float→int), `bf9d` and `ginit` (silent-zero
globals), `p01` (fallthrough rejected), `p75` (namespaced struct), the `ssa` failure on
`self_hosted/codegen_test.ember`, and the `forward,copyprop,sccp` guard failure. The last two
reproduce on both [x64] and [x64-master]. Every other probe result is reported as the
analyst observed it.

The probe corpus was kept in the review's scratch space and is not committed. Where a
probe matters, the finding's proposal names the `tests/lang` file it should become.

### Limits

- **Analyst-measured, not re-run by the planner or the reviewer:** the 5.2 GB RSS and 13 ms budget-trap
  figures, the 533 MB / 3000-tick leak, the 80x loop-kernel ratio, the self-hosted divergences
  (GA-LANG-09), the 15-32% cart pass speedup, and all compile-throughput percentages. Treat them as
  indicative. GA-PERF-12 records the commands and outputs that re-establish each one.

- No Apple toolchain was available, so every Xcode, signing and simulator step below is an
  unverified plan step.
- QEMU timing cannot be used for ARM64 performance, and Cortex-A35 per-tick cost is
  unmeasured.
- The MinGW/Windows build was not run.
- OPT audit items C1/C2/C4-C10 were not re-verified.

## 2. The user's goals, and how this plan serves them

| Goal (2026-12-17 request) | Where it lands |
|---|---|
| Native iOS ("not much of a jump from Apple Silicon") | §4.1. The ISA/ABI is the same, but **iOS forbids third-party JIT**, so the path is interpreter-first, with AOT and dev-only JIT later (GA-IOS-01…06). |
| An Ember Pocket console runtime for every native platform (Linux ARM already started) | §4.2 (GA-POCKET-01…12): one shared native frontend, then Windows, macOS, Linux desktop, iOS, and Android as an open question. |
| Virtual console border with two modes: handheld (no bottom panel, used by Linux ARM) and full (button section, for touch and desktop) | §4.3 (GA-BORDER-01…05): one shared spec for web and native, screen-first layout, parity tests. |
| Check spec vs implementations for anything missing | §4.4 language (GA-LANG), §4.12 docs (GA-DOCS), §5 stale roadmap lines. |
| Turn implementation caveats into roadmap items | All of §4. The audit backlog (`docs/audit/BACKLOG_2026-12-01.md`) had no roadmap home; GA-SAFE-09 gives it one. |
| Easy to use | GA-LANG-03…08, GA-DIAG-*, GA-TOOL-*, GA-DOCS-* |
| As safe as a low-level C-style language can be | GA-LANG-01/02, GA-SAFE-*, GA-COMP-01/02/05/06 |
| Efficient runtime and compiler | GA-PERF-*, GA-COMP-03/04/08 |
| Keep current features, customizable passes and toolchain | Every behaviour change carries a **Compat** note (§7). Pass customization is kept and extended (GA-COMP-03/04/07): `-O` levels sit beside `--passes`/`--profile`, never replacing them. |

**The keystone.** The ThinIR interpreter (`src/thin_interp.cpp`) is the execution engine for
the web console, for `ember_pocket_native`, and for any iOS build. Three findings converge on it:

- [interp] of 307 eligible `tests/lang` programs, 234 ran as carts with **0 value mismatches**
  against the JIT, and 70 could not load (missing console natives or the setup budget). CI checks
  only 35–36 curated scripts (GA-IOS-02).
- It is about 80x slower than unoptimised JIT on a tight loop kernel (10–50x per
  `WASM_PROGRESS.md:449`; GA-PERF-05).
- Float→int casts diverge between it and x64 (GA-LANG-02).

---

## 3. Priority legend

- **U**: the user asked for it explicitly. These items are ordered by dependency in §6.2.
- **P0**: a silent wrong result, a miscompile, or a sandbox hole.
- **P1**: high value for the goals in §2.
- **P2**: worthwhile.
- **P3**: later or optional.

Effort scale: S ≈ days, M ≈ 1–2 weeks, L ≈ several weeks, XL ≈ months.

"Tracked" says whether ROADMAP.md or TODO.md already had the item before this review.

---

## 4. Findings by area

### 4.1 iOS (GA-IOS)

**Ground truth.** The step from Apple Silicon is small for *code generation*: `emit_arm64`
output is valid AArch64 for iOS. It is large for *execution*:

- iOS apps cannot map writable memory as executable.
- `MAP_JIT` and the dynamic-codesigning entitlement are, for third-party App Store apps, reserved
  for Apple's own processes. Approved third-party browser engines in the EU are the only third-party
  JIT entitlement, and it does not apply to ember.
- `pthread_jit_write_protect_np`, used by `src/platform.cpp:61-143`, is part of the macOS W^X
  scheme.
- A development-signed build with a debugger attached has historically been able to JIT, but
  the rule has tightened on recent iOS releases and varies by version. It is not a supported
  product tier.

Check all of this against the current SDK and App Review Guidelines when work starts. The
Ember Pocket console core already never uses JIT (`console/core/console_runtime.cpp:20,549`, where carts execute only through
`interpret_thin_i64_safe`),
so the iOS Pocket app is an interpreter app from day one.

#### GA-IOS-01 — iOS cannot be told apart from macOS in the build; add a no-JIT target mode
- **Priority / effort / deps:** U (first) · M · none
- **Evidence:**
  - `CMakeLists.txt:60-74` sets `EMBER_APPLE_ARM64` for any `APPLE` + `__aarch64__` target
    (an iOS configure matches), and `:261-263` links `darwin_arm64_thunks.S`.
  - `src/platform.cpp:61` takes the macOS `MAP_JIT` branch for every `__APPLE__` target.
  - The only switch that removes executable memory is `EMBER_WASM_INTERP`
    (`src/jit_memory.cpp:10-24`, `src/engine.cpp:1243-1271`), and it is tied to Emscripten.
  - `src/em_file.hpp:249-256` would tag iOS modules `os=darwin`.
  - No iOS plan exists anywhere in ROADMAP, TODO or docs/planning.
- **Gap:** There is no supported way to build for a target that forbids JIT. An iOS build
  would compile the macOS JIT path.
- **Proposal:**
  - Detect iOS with `EMBER_TARGET_IOS` (`CMAKE_SYSTEM_NAME=iOS` / `TARGET_OS_IPHONE`), and test
    it before the macOS branch.
  - Split `EMBER_WASM_INTERP` into `EMBER_NO_JIT`, which stubs `alloc_executable` and the thunks
    and executes through the interpreter, and `EMBER_WASM`, which keeps only the
    Emscripten-specific parts.
  - Under no-JIT, turn off `call_raw` and keyed JIT but keep threads.
  - Add an `os=ios` tag.
  - Add a macOS CI build of `ember` + `ember_console_core` for the iOS simulator. The simulator
    does not enforce device code-signing or W^X, so a simulator pass does not show the build is
    JIT-free.
  - Add a build-level no-JIT proof: (1) a CTest that runs `nm` on the `EMBER_NO_JIT` libember and
    fails on any reference to the mprotect-with-exec helpers, `MAP_JIT`,
    `pthread_jit_write_protect_np`, `sys_icache_invalidate` or the JIT thunk symbols; (2) on Linux,
    run the `EMBER_NO_JIT` lang subset under `prctl(PR_SET_MDWE)` so any attempt to create an
    executable mapping fails.
  - GA-IOS-01/02 have no dependencies and run in parallel with GA-POCKET-01 and GA-BORDER-01; they
    are prerequisites for every iOS deliverable.
- **Tracked:** no.

#### GA-IOS-02 — Make the interpreter a first-class host backend with a full-suite parity gate
- **Priority / effort / deps:** U (keystone) · L · none (GA-IOS-01 for the iOS config)
- **Evidence:**
  - `src/engine.hpp:41-47` defines `CompiledFn{exec, entry}`, so the host API is built around
    executable pointers.
  - `interpret_thin` is only called from `console_runtime.cpp`, `examples/ember_wasm.cpp` and
    tests, and `ember_cli` has no backend option.
  - The native-call bridge allows at most 4 int words and a slice only as the first parameter,
    and has no struct or array params (`src/thin_interp.cpp:539-693`,
    `console/core/console_device.cpp:1116-1157`).
  - Coroutines are stubbed (`src/thin_interp.hpp:63-67`).
  - [interp] sweep: 307 eligible lang programs as carts gave 234 passes and 0 value mismatches.
    The 70 load failures were all missing console natives (string_*, coroutine_*, map_*, gc_*)
    or the setup budget.
  - The "W2 gaps" in `docs/planning/WASM_PROGRESS.md:399-420` no longer reproduce:
    `runtime_integer_boundaries`=79, `valid_ir_struct`=123, `valid_nested_try_catch`=44.
  - `tests/run_wasm_tests.sh` has 36 cases.
- **Gap:** Native hosts cannot choose the interpreter. Extensions are not wired for it outside
  WASM. Nothing shows the interpreter matches the JIT across the suite, although the web
  console, the handheld and iOS all depend on it.
- **Proposal:**
  - Add a `jit|interp` backend choice in the module build and HotReloadDomain.
  - Add `ember run|test --backend interp` and `EMBER_BACKEND`.
  - Register the full extension set, including the GC env.
  - Replace the native shape table with a generic word-array trampoline.
  - Implement interpreter-native coroutines, using the paused-frame design.
  - Add CI: `ember test --backend interp tests/lang` diffed against the JIT, with a skip list.
  - Fix `WASM_PROGRESS.md` and the `run_wasm_tests.sh` header.
- **Tracked:** partial. `WASM_PROGRESS.md:437-447` "Next (W2+)" lists this as WASM work; there is
  no roadmap item.

#### GA-IOS-03 — Ember Pocket for iOS, staged
- **Priority / effort / deps:** U · L.
  - Stage 0 has no deps.
  - Stage 1 needs GA-IOS-01, GA-POCKET-01/02/06 and GA-BORDER-01–04.
- **Evidence:**
  - The PWA tags are already staged (`tools/pwa/stage_pwa.py:20-29`), and `phone_shell.js`
    handles safe areas.
  - However, `docs/planning/plan_RETRO_CONSOLE.md:1388-1390` says nothing has been observed on
    WebKit.
  - The native frontend has no touch input (`console/linux/main.cpp:813-905`) and no lifecycle
    handling beyond SIGINT/SIGTERM (`:61-80`).
  - HTTPS uses fork/exec `curl` (`console/linux/market_client.hpp:259-290`), which is impossible
    in the iOS sandbox.
- **Gap:** There is no iOS deliverable of any kind.
- **Proposal:**
  - **Stage 0 (S, user-gated device):** validate the installed PWA on an iPhone and iPad:
    standalone launch, audio unlock, safe areas, localStorage persistence and eviction, the
    Market. Fix what breaks.
  - **Stage 1 (L):** a native app built from GA-POCKET-01 plus GA-IOS-01:
    - the `full` border with multi-touch, portrait-locked in v1;
    - safe-area insets read through UIKit (via `SDL_SysWMinfo` on SDL2, which has no
      `SDL_GetWindowSafeArea`; that call is SDL3-only). Decision: stay on SDL2 for iOS, built from a
      pinned source release (`thirdparty/` has no SDL; GA-POCKET-13), unless an SDL3 move is
      scoped as its own item;
    - an `ambient` AVAudioSession with a `playback` option;
    - pause and `.epsav` flush when backgrounded;
    - Application Support saves, and a `Documents/scripts` folder exposed in the Files app;
    - the Market over NSURLSession;
    - MFi, Xbox and PS controllers through the SDL GameController API, which offers the
      `handheld` border.
  - **Stage 1 verification:** a `macos` CI job builds the simulator app and runs the goldens
    (`xcrun simctl spawn` of a test binary, or an XCTest bundle). The simulator does not enforce
    code-signing or W^X, so it proves nothing about JIT; the no-JIT proof is the build-level check
    in GA-IOS-01. Stage 1 cannot be closed from the Linux host.
  - **Stage 2 (M):** TestFlight. The signing secrets are user-gated. App Store plumbing: a
    `PrivacyInfo.xcprivacy` privacy manifest (required-reason APIs for file timestamps and
    UserDefaults), the export-compliance declaration (`ITSAppUsesNonExemptEncryption`; the app
    uses HTTPS and Ed25519), and age-rating and UGC answers for Market carts.
  - **App Review risks to verify at submission, not assumed:**
    - 2.5.2 (downloaded executable code) vs 4.7 (mini games / downloadable games);
    - 1.2 (UGC moderation): the Market admin panel exists;
    - 4.8 (login): keep the app play-only.
  - **Fallback if Market downloads are rejected:** built-in plus signed official carts only.
- **Tracked:** no.

#### GA-IOS-04 — Portable IR-only `.em` modules for interpreter hosts
- **Priority / effort / deps:** P2 · M · GA-IOS-02; GA-SAFE-07 for signed loading
- **Evidence:**
  - `docs/BUNDLING_AND_EM_MODULES.md:486-529`: v5 carries ThinIR.
  - `:590-616`: the loader always re-emits native code with `alloc_executable_rw`.
  - `:627-636`: v5 is unsigned, and "v5-signed" is future work.
  - `src/em_file.hpp:249-270` ties all-IR modules to os/cc tags.
- **Gap:** Precompiled modules cannot ship to a host without JIT.
- **Proposal:** Add an interpreter load path (deserialize → validate → interpret) and an
  `abi=ir-portable` tag, and use the signing from GA-SAFE-07.
- **Tracked:** partial. `WASM_PROGRESS.md` calls it "Shape A", and the BUNDLING doc lists
  "v5-signed" as future work.

#### GA-IOS-05 — Native-speed tiers on iOS: AOT, and JIT for development builds only (deferred)
- **Priority / effort / deps:** P3 · XL · GA-IOS-01/02 plus benchmark evidence after GA-PERF-05
- **Evidence:**
  - There is no object-file or assembly writer anywhere in the tree.
  - `WASM_PROGRESS.md:449-451` puts the interpreter at about 10–50x slower than JIT, and lists
    `@realtime` audio as the known casualty.
- **Gap:** iOS embedders who need JIT-class speed have no path at all.
- **Proposal:**
  - (a) `ember aot --target arm64-apple-ios` emits a `.S` or Mach-O `.o` from `emit_arm64`,
    turning imm64 fixups into loads from a `__DATA` table. The output links into the app. Hot
    reload stays in the interpreter.
  - (b) A dual-mapped W^X JIT for development-signed builds with a debugger attached only.
    Behaviour varies by iOS version and it is not a supported product tier; sideloaded builds do
    not get JIT without a debugger. It is never compiled into App Store builds.
  - The AOT tier stays P3/XL; its first step is the P2 design spike GA-IOS-08.
- **Tracked:** no.

#### GA-IOS-06 — the C ABI for Swift hosts
This is the same item as **GA-EMBED-02** (§4.10). It is listed here because an iOS app that
embeds the ember language, rather than the Pocket console, needs `ember.h`.

#### GA-IOS-07 — Ship libember as an `ember.xcframework` plus a Swift package
- **Priority / effort / deps:** P2 · M · GA-IOS-01, GA-EMBED-02
- **Evidence:** The only iOS artifact planned above is the Pocket app. The request was to support
  iOS natively for the language, not only for the console. There is no `install()` step
  (GA-EMBED-04) and no C ABI yet (GA-EMBED-02).
- **Gap:** An iOS developer cannot embed ember in their own app.
- **Proposal:**
  - Build libember (`EMBER_NO_JIT`) as an `ember.xcframework` with device and simulator slices.
  - Add a Swift Package manifest over the GA-EMBED-02 C ABI.
  - Add a minimal Swift sample that compiles and runs a script through the interpreter.
- **Tracked:** no.

#### GA-IOS-08 — AOT design spike (the only App Store-legal native-speed path)
- **Priority / effort / deps:** P2 · S · GA-IOS-01
- **Evidence:** GA-IOS-05(a) is P3/XL with no first step.
- **Gap:** Nobody has sized the AOT tier, so the benchmark gate in GA-IOS-05 cannot be evaluated.
- **Proposal:** Have `emit_arm64` write one relocatable Mach-O or ELF object for a fixed benchmark
  script. Enumerate its absolute-address fixups (dispatch table, globals base, native pointers,
  trap stubs), and report object size and the effort to generalise. No product commitment.
- **Tracked:** no.

### 4.2 Native Ember Pocket on every platform (GA-POCKET)

| Platform | Today | Plan |
|---|---|---|
| Web / PWA | shipped | GA-BORDER, GA-POCKET-09 |
| Linux ARM64 handheld (R36S/RG36, PortMaster) | shipped (`console/linux`, SDL2) | `handheld` border by default |
| Linux x64 desktop | raw binary in the release tarball (`release.yml:55-64`); no `.desktop`, icon or border | GA-POCKET-05 |
| Windows x64 | none (core excluded at `CMakeLists.txt:2555-2563`) | GA-POCKET-03 |
| macOS ARM64 | `console_run` only (`release.yml:219-223`) | GA-POCKET-04 |
| iOS | none | GA-IOS-03 |
| Android | none | GA-POCKET-12 (open question) |

#### GA-POCKET-01 — Extract one shared native frontend
- **Priority / effort / deps:** U (first) · L · none
- **Evidence:** `console/linux/main.cpp` (1462 lines) mixes two kinds of code:
  - Host logic: options at 83-123, XDG saves at 223-233, discovery at 237-255, and resolution,
    watchdog, quarantine and handoff at 421-577 and 1092-1185.
  - SDL code: viewport at 623-647, synth at 662-811, input at 813-905, render at 907-925, and
    the loop at 927-1224.

  The menu chord and watchdog are duplicated in `web/console/app.js:1912-1944`.
- **Gap:** Every new platform would have to fork `main.cpp`, and the host logic (chord,
  watchdog, saves, market) already exists in two diverging implementations, web and Linux.
- **Proposal:** Create `console/native/` with three parts:
  - `pocket_host`: no SDL. Behind `Paths`, `HttpTransport`, `Clock` and `Log` interfaces.
  - `pocket_sdl`: video plus the border compositor, audio, input and lifecycle.
  - Thin mains for linux-handheld, linux-desktop, windows, macos and ios.

  Rename the CMake option `EMBER_BUILD_LINUX_CONSOLE` to `EMBER_BUILD_POCKET_NATIVE`, keeping
  the old name as an alias. Keep `--headless` free of SDL. Stay on SDL2, which PortMaster
  firmware ships, but shape the loop so the SDL3 callback main can be adopted later.
- **Tracked:** no.
- **Status:** shipped (native Linux, 2026-12): `console/native/` holds the SDL-free `pocket_host` and the SDL `pocket_sdl`; `console/linux/main.cpp` is a thin main. The `Paths`/`HttpTransport` parts belong to GA-POCKET-02 (remaining).

#### GA-POCKET-02 — Portable HTTPS transport and platform data directories
- **Priority / effort / deps:** U · M · GA-POCKET-01
- **Evidence:**
  - `market_client.hpp:1-18` uses POSIX-only headers.
  - GET at `:259-290` and POST at `:441-481` work by `fork()+execvp("curl")`.
  - `save_format.hpp:13-16` writes `.epsav` next to the cart script, a location that is
    read-only inside `.app` bundles, iOS bundles and Program Files.
- **Gap:** The market, leaderboards and saves cannot work on Windows or iOS, and do not work
  reliably inside macOS app bundles.
- **Proposal:**
  - Make `HttpTransport` an interface with backends for curl, WinHTTP, NSURLSession (`.mm`)
    and loopback. Every backend keeps today's size and time bounds and the "TLS or loopback
    only" rule.
  - Make `Paths` an interface that defaults to `SDL_GetPrefPath("Ember","EmberPocket")`,
    with explicit dirs for PortMaster.
  - Write the sibling `.epsav` only when its directory is writable.
- **Tracked:** no.

#### GA-POCKET-03 — Windows x64 Pocket
- **Priority / effort / deps:** U · M · GA-POCKET-01/02, GA-BORDER-01–04
- **Evidence:**
  - `CMakeLists.txt:2555-2563` excludes Windows on purpose.
  - `release.yml:174-184` builds only the compiler tools.
  - The TODO item "Automated Multi-OS Releases" is checked off, yet no Windows runtime ships.
  - `thin_interp.cpp` already builds on every platform (`CMakeLists.txt:279-297`).
- **Gap:** There is no Ember Pocket for Windows desktop users.
- **Proposal:**
  - Build: MinGW with MSYS2 SDL2, bundling `SDL2.dll`.
  - Defaults: WinHTTP for networking, saves in `%APPDATA%`, and the `full` border.
  - CI: `console_headless` golden FNVs (this also proves MinGW determinism), `console_bootloader`,
    and an SDL dummy-driver smoke run.
  - Release: a zip.
- **Tracked:** no.

#### GA-POCKET-04 — macOS ARM64 Pocket app and distribution
- **Priority / effort / deps:** U · M · GA-POCKET-01/02, GA-BORDER-01–04
- **Evidence:**
  - `release.yml:219-223` builds no `ember_pocket_native`.
  - `main.cpp:947` does not set `SDL_WINDOW_ALLOW_HIGHDPI`, so the integer scale is computed in
    points and the window is blurry on Retina.
  - There is no codesign or notarize step.
  - `LINUX_HANDHELD.md:27` says the runtime runs "identically on … macOS", which is untested.
- **Gap:** There is no Mac console app. Unsigned downloads are quarantined by Gatekeeper, and
  the window is blurry on Retina.
- **Proposal:**
  - Package `Ember Pocket.app` with an Info.plist, an `.icns`, carts in `Resources`, and saves
    in Application Support.
  - Turn on HiDPI and compute the scale in drawable pixels.
  - Sign with a Developer ID under the hardened runtime and notarize. The console needs no
    `allow-jit`; `ember_cli` does. The secrets are user-gated.
  - This signing pipeline is the base for GA-IOS-03.
- **Tracked:** no.

#### GA-POCKET-05 — Linux x64 desktop packaging
- **Priority / effort / deps:** U · S · GA-POCKET-01
- **Evidence:** `.github/workflows/release.yml:55-64` builds `ember_pocket_native` on Linux x64
  and smoke-tests it (`test_headless.sh`, `test_market_live.sh`), and
  `scripts/package_release.sh:73` copies the binary into the tarball. There is no `.desktop`
  entry, no icon install (`tools/pwa/icons/` exists), and no border.
- **Gap:** Linux desktop users get a bare binary with no launcher integration.
- **Proposal:** Ship a `.desktop` file, icon and release artifact, with an optional AppImage,
  and default to the `full` border.
- **Tracked:** no.

#### GA-POCKET-06 — Native UX parity: trap overlay, pause, lifecycle, settings
- **Priority / effort / deps:** P1 · M · GA-POCKET-01
- **Evidence:**
  - Trap probe: stderr repeated "trap in cart 'trapper' … bounds check" 15 times in 2 seconds
    and nothing appeared on screen (`main.cpp:1141-1148`). `runtime_tick` returns 1 forever
    after a trap (`console_runtime.cpp:694-709`).
  - The web console shows a TRAP overlay with Resume and Reset (`index.html:39-49`).
  - The native runtime has no PAUSED overlay and no `SDL_APP_*` handling.
- **Gap:** On a handheld or phone a trap looks like a freeze, backgrounding is unhandled, and
  settings can only be changed with CLI flags.
- **Proposal:**
  - Host-drawn TRAP and CRASH overlays offering Resume (`ec_resume`), Reset and Menu, logging
    the trap once.
  - A PAUSED overlay on focus loss or backgrounding.
  - Lifecycle events flush `.epsav` and pause audio.
  - A settings overlay on MENU long-press (border, scale, look, volume, market, quit),
    persisted per GA-BORDER-04.
- **Tracked:** no.

#### GA-POCKET-07 — One shared deterministic native synth
- **Priority / effort / deps:** P2 · M · GA-POCKET-01
- **Evidence:** `main.cpp:662-811` claims to match `web/console/audio.js` but differs from it:
  - release: linear at `:795`, versus exponential in `audio.js:111-114`;
  - no master gain or compressor (`audio.js:24`);
  - no band-limited oscillators;
  - LFSR noise, versus buffer + filter in `audio.js`.
- **Gap:** Each native platform would copy or drift from the synth, and there is no audio
  regression test.
- **Proposal:** Move the synth to `console/native/synth.*` and align it with `audio.js`. Add
  `--dump-audio` with per-platform FNV goldens. Document web-vs-native audio parity as
  perceptual, not bit-exact.
- **Tracked:** no.

#### GA-POCKET-08 — Float-math determinism in the console sandbox
- **Priority / effort / deps:** P2 · M · GA-POCKET-03/04 CI
- **Evidence:**
  - `ext_math.cpp:17,22` call the host `std::sin`.
  - Shipped carts avoid this with integer tables, but Market carts and global leaderboards
    depend on bit-identical results.
  - Parity has only been shown between glibc x64 and aarch64, and between native and WASM.
- **Gap:** A community cart that uses `sin_f64`/`exp_f64` can render or score differently on
  iOS, Windows, macOS and the web.
- **Proposal:** In the console sandbox only, use a bundled portable libm subset compiled with
  `-ffp-contract=off`, and add a golden cart that exercises it on every CI OS.
- **Tracked:** no.

#### GA-POCKET-09 — Web console Gamepad API
- **Priority / effort / deps:** P1 · S · none (GA-BORDER-04 builds the `handheld` auto-offer on it)
- **Evidence:**
  - `getGamepads` appears nowhere in `web/console/*.js`.
  - The native runtime's controller mapping and deadzone are at `main.cpp:861-905`.
- **Gap:** Browsers on Steam Deck or Android handhelds, and the PWA with a controller, cannot
  use physical buttons, so a web `handheld` mode would be pointless.
- **Proposal:** Poll the gamepad in the 60 Hz loop using the same mapping table, with Guide as
  the menu chord. Offer the `handheld` border while a gamepad is active and there is no touch
  input.
- **Tracked:** no.

#### GA-POCKET-10 — Native screen "looks"
- **Priority / effort / deps:** P1 (raised from P3 on 2026-12-17 at the user's request) · M · GA-POCKET-01
- **Evidence:**
  - The web renders through a 6-pass WebGL pipeline with presets, defaulting to Soft LCD
    (`tools/display/`).
  - The native runtime draws only the lit colour row (`main.cpp:907-925`; after the GA-POCKET-01 split,
    `console/native/pocket_host.cpp:546-575`): no cell-gap pixel grid, bloom or vignette.
- **Gap:** The native console looks different from the web console by default: it is missing the
  pixel-emulating screen shaders.
- **Proposal:** Port `presets.json`, using GLES2 or a CPU path. Default to Crisp on handhelds
  and Soft LCD on desktop and iOS, checking output against the `tools/display/ref.py` vectors.
- **Tracked:** TODO.md ("Native Ember Pocket Screen Shaders"). **Status:** the shaders landed on `feat/pocket-native-display` (GLES2 through SDL2, the web's GLSL generated from `display.js`, Soft LCD default with the pixel grid, quality ladder, CPU fallback; see `plan_DISPLAY.md` section 16). The on-device R36S cost and the KMSDRM/Mali GLES2 context are unverified, so the item is not closed.

#### GA-POCKET-11 — Native `--watch` cart dev loop
- **Priority / effort / deps:** P2 · M · GA-POCKET-01; GA-TOOL-03 for completion
- **Evidence:**
  - `ember_pocket_native` has no watch or reload (`main.cpp:101-125`).
  - `console_run --swap FILE@TICK` exists.
  - `docs/guide/40-console` never mentions the native tools.
- **Gap:** Authors who want their own editor or on-device testing have to use the browser IDE.
- **Proposal:** Add `--watch` with state-keeping hot swap, and a "Develop carts locally" guide
  page.
- **Tracked:** partial. An MCP server is queued only in `plan_CART2_LIFESIM.md` §9.

#### GA-POCKET-12 — Android (open question for the user)
- **Priority / effort / deps:** P3 / decision · L · GA-POCKET-01, GA-IOS-02
- **Evidence:** The console core needs no JIT and SDL supports Android. Android handhelds with
  physical buttons match the `handheld` case.
- **Gap:** Android is not in the requested platform list, but it is the natural next platform
  for both touch and handheld devices.
- **Proposal:** If Android is in scope:
  - build a Gradle app on the shared frontend, interpreter-only first;
  - pick the border from the primary input device;
  - add the JIT later via the Linux AArch64 port adapted to bionic, after checking the Android
    W^X and SELinux execmem policy.
- **Tracked:** no.

#### GA-POCKET-13 — Source and bundle SDL2 on the non-Linux platforms
- **Priority / effort / deps:** U · S · GA-POCKET-01
- **Evidence:** `thirdparty/` has no SDL. Linux handhelds use the firmware's SDL2; no other platform
  has a defined source.
- **Gap:** The Windows, macOS and iOS builds cannot be reproduced without a stated SDL2 source.
- **Proposal:** Pin one SDL2 version and obtain it per platform: the MSYS2 package on Windows; a
  bundled dylib or static link inside the macOS `.app` (with `install_name` fixed and the nested
  library codesigned); a source build or xcframework on iOS. Ship the SDL licence text in every
  bundle.
- **Tracked:** no.

### 4.3 Virtual console border (GA-BORDER)

**Modes.** There are exactly two user-selectable modes, both drawn from one spec:

| Mode | What it draws | Default for |
|---|---|---|
| `handheld` | The `full` shell spec **cropped at the bottom edge of the screen bezel** (same shapes, palette and wordmark), so there is **no bottom button panel**, because the device has physical buttons. The screen is laid out first at the existing maximum integer scale; whatever shell art fits in the margins left over is drawn. | Linux ARM handhelds (PortMaster), and offered when a gamepad is the only input |
| `full` | The complete button section below the screen: D-pad, A, B, START, SELECT, a dedicated MENU button, `?` hints | touchscreens and desktops: Windows, macOS, Linux desktop, iOS, web `shell=1` |

A bare screen is an automatic fallback only, used when neither mode fits.

#### GA-BORDER-01 — One data spec and a deterministic CPU rasterizer
- **Priority / effort / deps:** U (first) · M · none
- **Evidence:**
  - The web shell is DOM + CSS in u-units (`web/console/index.html:23-81`,
    `console.css:207-318`):
    - body radii 5.5/5.5/25/6u and body padding 6u;
    - bezel padding 2.4/4.4u and stripe 5u;
    - controls 48u, with the d-pad at (1u,9u) size 31u;
    - B at (56u,24u) and A at (74u,15u), both 16.5u;
    - pills 15x5.2u rotated −24°.
  - Derived constants are copied in by hand: `embed.js:14 SHELL_SCREEN_SHARE=0.792` and
    `phone_shell.js:9 SHELL_RATIO=1.5846` ("measured").
  - The native runtime draws only the screen on a `#0b0e14` clear (`main.cpp:1191-1198`).
  - CSS gradients, box shadows and web fonts cannot be reproduced bit-exactly natively.
- **Gap:** No border exists natively, and nothing machine-readable describes the web border so
  it can be ported. A CSS source of truth cannot support framebuffer-hash parity.
- **Proposal:**
  - Add a versioned `console/shell/shell_spec.json` containing:
    - shapes in u-units;
    - light and dark palette tokens;
    - text in the console 3x5 font, or a bitmap wordmark;
    - hit regions with semantic ids and tap padding;
    - the `handheld` mode, defined as this same spec cropped at the bezel's bottom edge.
  - Add a `--check` generator that keeps the `console.css` custom properties in sync (in the
    style of `tools/display/embed_web.cjs --check`), and derive the two JS constants from the
    spec.
  - Add a header-only C++ SDF rasterizer that renders into RGBA, rebuilt only on resize, so the
    output is deterministic and hashable.
- **Tracked:** no. TODO's shipped "Non-Border Embed Keymap Bar" covers only the non-border
  strip.
- **Status:** shipped (native Linux): `console/shell/` spec, generator `--check`, integer rasterizer and compositor with FNV goldens.

#### GA-BORDER-02 — Two modes with screen-first integer layout
- **Priority / effort / deps:** U · M · GA-BORDER-01, GA-POCKET-01
- **Evidence (probe `shellfit2.py`, geometry taken from `console.css`):**
  - Reusing the web proportions for a bezel-only mode drops the R36S (640x480) from 3x to 2x
    and the ANS13 (720x720) from 4x to 3x.
  - At the bare maximum scale the R36S leaves 80 px left and right and 24 px top and bottom.
  - `full` reaches 3x on a 1080p desktop and 5x on an iPhone 15 in portrait.
  - `embed.js` `fitShell` (`:86-98`) already lays out integer cells first.
  - There is no MENU button today; the menu is a 0.4 s SELECT+START hold (`app.js:1913-1914`,
    `main.cpp:58`).
- **Trade-off recorded:** on a 640x480 R36S at 3x (480x432) only about 24 px remain above and
  below the screen. Either the top shell art is clipped to that, or the scale drops to 2x to show
  it. This plan defaults to keeping 3x and clipping. It is a user decision (§9, question 6).
- **Gap:** Neither mode exists natively, and cropping the web shell for handhelds would waste a
  whole scale step on the target device.
- **Proposal:**
  - `handheld`: keep `compute_viewport` (`main.cpp:623-647`). Draw the bezel lip (at least
    2 px) into whatever margins are left, place the stripe, LED and wordmark in the largest
    margin, and drop them when they don't fit. Never lower the scale for decoration.
  - `full`: port `fitShell`. The MENU button sends the SELECT+START hold through the host's
    24-tick rule.
  - Fallback: `full` falls back to `handheld` below 2x, and `handheld` falls back to a bare
    screen.
- **Open question:** on a landscape phone, does `full` lock to portrait in v1, or arrange the
  panel beside the screen? (In landscape, `full` gets 3x where a bare screen gets 7x.)
- **Tracked:** no.
- **Status:** shipped (native Linux): two-mode layout (`handheld`, `full`) with vectors. Landscape side panel, safe areas and dpr != 1 remain.

#### GA-BORDER-03 — Full-mode input: multi-touch, mouse, keyboard hints
- **Priority / effort / deps:** U · M · GA-BORDER-01/02
- **Evidence:**
  - The web keeps a per-pointer map and uses the `padBits` rule: 0.25 deadzone, diagonals
    allowed (`app.js:1739-1757`).
  - Tap reach: `.pill::after` and `SELECT_TAP_REACH=16`.
  - The native runtime handles no `SDL_FINGER*` or `SDL_MOUSEBUTTON*` events.
- **Gap:** Nothing native can press virtual buttons, so touch and mouse users cannot play
  natively.
- **Proposal:**
  - Add a pure hit-test function (layout, pointers) → button bits in `pocket_host`, sharing
    test vectors with the JS.
  - Feed it SDL fingers and the mouse as pointer 0.
  - Acceptance tests: the mouse presses two buttons at once (keyboard plus click); controller
    hot-plug switches the offered mode on iOS and desktop in `full` mode and back.
  - Draw pressed states, and show keyboard-hint labels on desktop.
- **Tracked:** no.
- **Status:** shipped (native Linux): mouse and multi-touch through the shared hit test, MENU hold, `?` key hints, pointer end-to-end tests. Remaining: the controller hot-plug acceptance test, and the finger path is untested on a real touch device.

#### GA-BORDER-04 — Configuration: flag, persisted setting, platform defaults, auto-offer
- **Priority / effort / deps:** U · S · GA-BORDER-02; GA-POCKET-09 (web auto rule); GA-POCKET-06
  (soft: only the settings-overlay entry)
- **Evidence:**
  - `ember_pocket_native --border full` just prints usage.
  - The PortMaster launcher passes only `--fullscreen`, `--scripts-dir`, `--saves-dir` and
    `--market-url` (`tools/package_portmaster.sh:139-143`).
  - The web exposes the shell only through `shell=1` (`embed.js:30-31`).
- **Gap:** There is no way to choose or remember a border mode, and no per-device default.
- **Proposal:**
  - Add `--border handheld|full` and `EMBER_POCKET_BORDER`, with the choice persisted in the
    pref-dir `settings.json`.
  - Defaults: PortMaster → `handheld`, everything else → `full`.
  - When a gamepad connects and there are no touch devices, offer to switch to `handheld`.
    Never override an explicit choice.
  - Add an F2 toggle and a settings-overlay entry.
  - On the web, accept `?border=`, keeping `shell=1` as an alias for `full`.
- **Tracked:** no.
- **Status:** shipped (native Linux): `--border`, `EMBER_POCKET_BORDER`, platform default (`handheld` on Linux aarch64, `full` elsewhere), PortMaster passes `handheld`. Remaining: the persisted setting, the gamepad auto-offer and hot-plug test, the F2 toggle, web `?border=handheld`.

#### GA-BORDER-05 — Border parity tests
- **Priority / effort / deps:** U · M · GA-BORDER-01–03
- **Evidence:**
  - `--dump-ppm` writes only the 3x framebuffer (`main.cpp:599,1205`).
  - The layout tests cover only the JS (`console/tests/embed_test.cjs`, `phone_shell_test.cjs`).
  - The goldens cover only the screen.
- **Gap:** Nothing would catch border drift between web and native, or between platforms.
- **Proposal:**
  - Add `console/tests/shell_layout_vectors.json`: (mode, W, H, dpr, insets) → scale, screen
    rect, and every hit rect. Check it with exact equality in node and in a C++ ctest.
  - Add hit vectors.
  - Add `--dump-window-ppm` FNV goldens for `handheld`@640x480 and @720x720 and for
    `full`@1080x1920 and @1179x2556. Run them on Linux x64, ARM64 under QEMU, Windows and
    macOS.
  - Add an advisory headless-Chrome similarity check against the web shell.
- **Tracked:** no.
- **Status:** shipped (native Linux): shared JS/C++ vectors, `pocket_shell` ctest and window goldens on x64 and ARM64 QEMU. Windows/macOS goldens remain.

### 4.4 Language (GA-LANG)

Every item below is a procedural, C-style feature: no OOP, no user templates, no goto, no
preprocessor, no method syntax.

#### GA-LANG-01 — `throw` skips pending `defer` cleanups on every native backend
- **Priority / effort / deps:** P0 · M · none
- **Evidence:** Probe `q07` is a `defer` inside `try`, then `throw 5`, then `return r + G`.

  | Backend | Result |
  |---|---|
  | [x64] (re-verified by the planner) | 5 |
  | [arm64] | 5 |
  | [selfhost] | 15 |
  | [interp], cart `c02` | `G=0` |

  - Probe `p37b`, a cross-frame throw, behaves the same way.
  - `docs/spec/CODEGEN_SPEC.md:736-737` says "Runtime traps … still bypass defers", which was
    written before try/catch existed.
  - `self_hosted/README.md` says defers run on throw.
  - The gotchas guide warns only about traps.
- **Gap:** The `defer release(h)` cleanup idiom leaks locks and resources whenever an exception
  is thrown, the backends disagree with the self-hosted compiler, and nothing tells the user.
- **Proposal:**
  - Inside the function, emit `emit_cleanups_to(catch depth)` before the catch jump.
  - Across frames, give the function a cleanup-only handler on `context_t::catch_bufs` that
    runs the cleanups and rethrows `thrown_value`.
  - Add matching interpreter ops.
  - Add tests for the same-function, cross-frame, nested and loop cases on x64, ARM64 and the
    interpreter, plus a self-hosted differential test.
  - Update CODEGEN_SPEC §13 and the gotchas page.
  - This is a semantic change, not only a bug fix: `CODEGEN_SPEC.md:737` says "M5 does not add
    exception/trap unwinding". Edit that text and state that runtime **traps still bypass
    defers**. Add a test that a division by zero inside `try` still skips the defers, and check
    that budget and depth accounting are unchanged.
- **Tracked:** no.

#### GA-LANG-02 — Float→int `as` differs across x64, ARM64 and the interpreter
- **Status (2026-12-17):** C++ backends and folders DONE on `fix/p0-correctness-batch-2` (saturating at the target width everywhere, `src/num_convert.hpp`, `TYPE_SYSTEM.md` §6, `valid_math_f2i_*`); the `self_hosted/codegen.ember` mirror remains. Correction to the evidence below: the interpreter did NOT fully saturate (it returned `-1` for `1e30 as i64`).
- **Priority / effort / deps:** P1 · S · none (spec-permitted divergence; needed before the GA-IOS-02 parity gate)
- **Evidence:** Probe `p44` converts `1e30 as i64` and `NaN as i64` and bit-encodes the result.

  | Backend | Result |
  |---|---|
  | [x64] (re-verified) | 10: INT64_MIN for both |
  | [arm64] | 5: INT64_MAX, and NaN→0 |
  | [interp] | 5 |
  | [selfhost] | 8 |

  - The causes:
    - x64 uses `cvttsd2si` (`src/thin_emit.cpp:4082`).
    - ARM64 uses `fcvtzs` (`src/thin_emit_arm64.cpp:3714-3720`), whose comment wrongly claims
      it matches x64.
    - The interpreter saturates explicitly (`src/thin_interp.cpp:1581-1588`).
    - Narrow targets truncate the 64-bit result.
  - `TYPE_SYSTEM.md:209-213` calls out-of-range casts implementation-defined in release and
    promises "checked in debug", but no debug mode exists. Replace that text, or point the debug
    promise at GA-SAFE-05.
  - Narrow case: `1e30 as i32` yields 0 on x64 (not INT_MIN or INT_MAX).
  - This was the only x64/ARM64 difference across about 100 differential probes.
- **Gap:** x64 JIT results differ from ARM64 JIT and the interpreter. Pocket carts are already
  deterministic, because every Pocket target (web, native, iOS) runs the same explicitly
  saturating interpreter (`thin_interp.cpp:1578-1590`). The divergence matters for the GA-IOS-02
  interpreter-versus-JIT parity gate, which is why this is P1 and must land before it.
- **Proposal:**
  - Specify the semantics: saturating, NaN→0, clamped to the target width.
  - Add an x64 fixup on the rare path, and mirror the behaviour in the Win64 tree-walker, the
    constant folder and self-hosted codegen.
  - Add `runtime_cast_saturation.ember` with fixed expected values on every backend, and fix
    the ARM64 comment.
- **Tracked:** no.

#### GA-LANG-03 — Structs and enums declared in a `namespace` cannot be used

> **Status (2026-12-17):** implemented on branch `feat/lang-ergonomics-batch-3` (awaiting merge): `M::P`, `M::E::B` and bare names inside a namespace work; probes p73/p74/p75/p78 now compile.
- **Priority / effort / deps:** P1 · S · none
- **Evidence:**
  - `p73`: `let p: M::P` fails with "expected ';'".
  - `p75` (planner re-run): a struct used inside its own namespace fails with "field access
    requires a struct type (got P)".
  - `p74`: `M::E::B` fails with "'::' must follow a module alias name".
  - `p78`: `E::B` inside `M` fails with "unknown enum".
  - Namespaced functions work (`q02`).
  - The parser renames members to `M::P` (`src/parser.cpp:406,426`), but `parse_type` cannot
    parse a qualified name.
  - `ROADMAP.md:734` marks the feature ✓ SHIPPED, listing "struct… enum…".
  - No test covers it.
- **Gap:** Namespaces cannot organise data types, which defeats their purpose for libraries,
  carts and the self-hosted compiler, and the error messages are confusing.
- **Proposal:**
  - Accept `IDENT ('::' IDENT)+` in types and struct-literal heads.
  - Resolve bare type names inside `namespace M` as `M::name` first, then at top level,
    mirroring the global-resolution rule at `ROADMAP.md:749-751`.
  - Accept `M::E::B`.
  - Add valid and invalid tests.
- **Tracked:** no. ROADMAP claims the feature is shipped.

#### GA-LANG-04 — No slice length and no sub-slicing in the native compiler

> **Status (2026-12-17):** implemented on branch `feat/lang-ergonomics-batch-3` (awaiting merge): `len(x)`, `x.len()`, `.len` and `s[a..b]`/`s[a..]`/`s[..b]`; bounds-elim recognition of `i < s.len` is queued as a follow-up.
- **Priority / effort / deps:** P1 · M · none
- **Evidence:**
  - `p19` and `p20`: `s.len` gives "field access requires a struct type (got i64[])", and
    `len(s)` gives "unknown function".
  - `p21` and `p22`: `a[1..3]` is a parse error.
  - The self-hosted compiler accepts both forms (`self_hosted/sema.ember:1648,1963,2072`), and
    `ROADMAP.md:119` advertises them for it.
  - The guide's `u32[]` example hardcodes `while (i < 4u)`.
  - `TYPE_SYSTEM.md:116-120` defers sub-slicing as "YAGNI".
- **Gap:** The only variable-length type cannot report its own length, so APIs pass counts
  around separately and length-mismatch bugs come back.
- **Proposal:**
  - Add `len(x)` for slices, fixed arrays (constant-folded) and string literals, and accept the
    `.len` pseudo-field. This is not method syntax.
  - Add `s[a..b]`, `s[a..]` and `s[..b]`, guarded by one unsigned check that traps with
    `BoundsCheck`.
  - A sub-slice inherits the base's escape provenance (`compute_borrow_retain`,
    `is_local_array_view`).
  - Let bounds-elim recognise `i < s.len`.
- **Tracked:** no.

#### GA-LANG-05 — Numeric literals: `1.5e3` is rejected, and common C forms are missing
- **Status (2026-12-17):** PARTIAL on `fix/p0-correctness-batch-2`: `1.5e3`, `2.5E-3`, `6.02e+23` lex as floats (C++ lexer). The `self_hosted/lex.ember` mirror and the new literal forms remain.
- **Priority / effort / deps:** P1 for the bug, P2 for the new forms · S · none
- **Evidence:**
  - `p13`: `1.5e3` is rejected with the parse error "expected ';'" (planner re-run). The lexer
    stops at `e` because of the `!isfloat &&` guard at `src/lexer.cpp:298`, which accepts an
    exponent only when there was no fraction; `1.0e30` fails the same way. `1e3` and `1E3` work.
  - `0b1010`, `1_000`, `'a'` and `"\x41"` are all rejected.
- **Gap:** A standard float form is rejected with a misleading diagnostic, and the C literal
  forms used for bit-twiddling, palettes and byte tables are missing.
- **Proposal:**
  - Fix line 298.
  - Add `0b` literals, `_` digit separators, a `'c'` literal typed u8 (with the escapes
    `\n \t \\ \' \0 \xNN`), and `\xNN` in strings.
  - Mirror the changes in `self_hosted/lex.ember` and COMPILER_PIPELINE §1.
- **Tracked:** no.

#### GA-LANG-06 — Constant expressions don't adapt to narrow types (B-F10)
- **Priority / effort / deps:** P1 · S–M · none
- **Evidence:**
  - These all fail with "let type mismatch (i32 = i64)" or "global initializer type
    mismatch": `let c: i32 = -1;`, `= 0 - 1;`, `= 2 * 3;` and `global b: i32 = -1;`.
  - `BACKLOG_2026-12-01` §3.3 B-F10 records the unary case only.
  - `p66`: `let x: i64 = 18446744073709551615;` is accepted and wraps to -1.
- **Gap:** Ordinary narrow-typed code needs an `as` cast on every negative or computed
  constant; only bare literals adapt.
- **Proposal:**
  - Fold integer constant expressions first, then fit-check them against the target type, as
    Go does, so that -128 fits i8 and u8 still rejects -1.
  - Error with "constant 300 does not fit u8".
  - Reject decimal literals above `i64::MAX` for signed targets.
- **Tracked:** no. It appears only in the audit backlog.

#### GA-LANG-07 — `match`/`switch` exhaustiveness and richer patterns
- **Priority / effort / deps:** P1 · M · none
- **Evidence:**
  - `p30`/`swexh2`: a typed-enum match missing a variant compiles, and the missing variant
    silently falls through.
  - `p31`/`swexh`: an exhaustive match where every arm returns is rejected with "not all paths
    return a value".
  - `p95`: `1 | 2 =>` gives "pattern must be a literal constant" (`sema.cpp:5780`).
  - `p96`: `1..5 =>` is a parse error.
  - `TYPE_SYSTEM.md:735-747` calls this "a future refinement".
- **Gap:** Adding a variant to a typed enum silently misbehaves at every `match`, and correctly
  exhaustive code needs dead trailing returns.
- **Proposal:**
  - Report missing typed-enum or bool variants when there is no `_` arm. This is the first
    stage (warning first), lands on its own, and is the top of the P1 list: a missing variant
    silently returns the wrong result today (probe returns 9).
  - Treat an exhaustive match whose arms all terminate as terminating.
  - Add `A | B` and `lo..=hi` patterns, lowered to compare cascades or jump tables.
  - Make a match expression an optional follow-up.
- **Tracked:** no. **Status:** stage 1 (the missing-variant warning for `match`/`switch` on a typed enum or bool) DONE; exhaustive return analysis and patterns TODO.

#### GA-LANG-08 — There is no language-level `assert`, and WASM asserts pass silently
- **Priority / effort / deps:** P1 · S · none (GA-DIAG-04 for richer locations)
- **Evidence:**
  - The WASM host's `assert_eq_i64/f32/f64` and `assert_true` are no-ops that return 0
    (`examples/ember_wasm.cpp:124-133`).
  - The CLI has no assert at all ("unknown function 'assert_eq_i64'").
  - Only constant operands fold in sema (`src/sema.cpp:4535-4570`).
- **Gap:** Assertion behaviour depends on the host, and on WASM failing asserts pass silently.
- **Proposal:** Add `assert(cond[, "msg"])`. It traps with `TrapReason::AssertFailed`, carries
  the file and line, constant-folds when it can, and behaves the same on the CLI, the console,
  WASM and bundles. Remove the no-op stubs.
- **Tracked:** partial (staleness notice in `docs/guide/20-api/20-assertions.md:3-13`).

#### GA-LANG-09 — The self-hosted compiler accepts a different language and miscompiles struct `==`
- **Priority / effort / deps:** P1 · M · GA-LANG-01, GA-LANG-04
- **Evidence:** [selfhost] compared with native:
  - `q04`: reassigning a `let` is accepted (53).
  - `q05`: implicit fallthrough runs (33).
  - `q06`: `P{1,2} == P{1,3}` is true, because only the first field is compared. Native rejects
    aggregate `==` (`p26`).
  - The correctness corpus is 60 positive + 14 reject cases (`self_hosted/README.md:52-54`),
    against 653 `tests/lang` files.
- **Gap:** The self-hosted compiler enforces neither immutability nor no-fallthrough and
  silently miscompiles struct `==`, so code it accepts can behave differently natively.
- **Proposal:**
  - Add reject fixtures for these cases.
  - Make struct `==` either a rejection or a full memberwise compare.
  - Run `tests/lang` through the self-hosted preview in CI against an in-subset allowlist.
  - Record the canonical semantics in the spec.
- **Tracked:** partial. `ROADMAP.md:1646` and `docs/audit/SELF_HOSTED_CORRECTNESS_AUDIT_2026-07-12.md`
  cover it, but not this divergence.

#### GA-LANG-10 — Fixed arrays cannot be passed or returned by value; array literals are allowed only as `let` initializers
- **Priority / effort / deps:** P2 · M · none
- **Evidence:**
  - `p46` and `bf8b`: "fixed-array call args / returns are not supported" (`src/sema.cpp:1673-1677,5341`,
    `src/thin_lower.cpp:4414,4587,5084`).
  - `p47`: an array literal in a struct field gives "may only appear as a let/const initializer".
  - Wrapping the array in a struct works (`p48`).
  - `TYPE_SYSTEM.md:80-91` promises by-value passing.
  - `ROADMAP.md:553` records only the rejection.
- **Gap:** Value-type fixed arrays cannot cross a call boundary or appear inline in struct
  literals, contradicting the spec.
- **Proposal:**
  - Reuse the struct hidden-pointer ABI for `T[N]` on Win64, SysV, AAPCS64 and the interpreter.
  - Materialize array literals in fields and arguments.
  - Fix TYPE_SYSTEM §3.
- **Tracked:** partial (`ROADMAP.md:553`).

#### GA-LANG-11 — Numeric conversion gaps
- **Status (2026-12-17):** PARTIAL on `fix/p0-correctness-batch-2`: unsigned↔float casts DONE on every backend and folder (single rounding; u64 ≥ 2^63). Enum casts, `f64_bits` and the literal-range check remain.
- **Priority / effort / deps:** P2 · M · GA-LANG-02
- **Evidence:**
  - `p45`: `u32 as f64` gives "invalid cast" (`sema.cpp:4958-4961`).
  - The workaround `(u64max as i64) as f64` silently gives -1.0.
  - There is no way to convert an int to an enum.
  - There is no float bit-cast (`self_hosted/lex.ember:16`).
- **Gap:** Everyday conversions (colour bytes to float, u64 hashes, saved enums, float hashing)
  are impossible or silently wrong.
- **Proposal:**
  - Add unsigned↔float on all backends.
  - Add a checked `x as E`, or `E::from_int(x, fallback)`.
  - Add `f64_bits`/`f64_from_bits` and the f32 pair.
- **Tracked:** no.

#### GA-LANG-12 — Function values: three types that don't interchange, and a pre-pass that acts at a distance
- **Priority / effort / deps:** P2 · M · none
- **Evidence:**
  - `p83`: adding a lambda caller to `apply` breaks an unrelated, valid `apply(&dbl)` call
    elsewhere, with the error "expected lambda fn(i64) -> i64, got fn(i64) -> i64". The cause
    is the pre-pass at `sema.cpp:3551,6819`, which upgrades `fn(..)` parameters to lambdas.
  - `p79`: `&dbl` is never accepted where a lambda is expected.
  - `p80` and `p82` contradict TYPE_SYSTEM §8 the other way: a lambda is accepted as `fn`.
- **Gap:** Callback APIs are fragile: adding a lambda caller anywhere can break unrelated valid
  call sites, and the spec describes rules the compiler does not follow.
- **Proposal:**
  - Make fn handles widen implicitly to `{slot, env=null}` lambdas.
  - Remove the silent pre-pass.
  - Document one recommended callable type for APIs.
- **Tracked:** no.

#### GA-LANG-13 — Tagged unions / payload enums
- **Priority / effort / deps:** P2 · L · GA-LANG-07
- **Evidence:**
  - `ROADMAP.md:1061` says "a tagged-union + match pattern (which ember has)". It does not:
    `p29`, `union U {}`, is a parse error.
  - `docs/planning/plan_SELF_HOSTING.md:102` says self-hosting needs this, and the self-hosted
    AST falls back to flat structs.
- **Gap:** Variants (AST nodes, events, messages, entities) can only be modelled as a manual
  tag plus a struct with every field, and the non-goals text points users at a feature that
  does not exist.
- **Proposal:**
  - `enum Shape { Circle { r: f32 }, Rect { w: f32, h: f32 }, Empty }`: a tag plus the largest
    payload, value type, no heap.
  - Payload fields can be reached only through exhaustive `match` destructuring, so there is
    no punning.
  - These pass through the struct hidden-pointer ABI.
  - There are no vtables and no inheritance. This is the C-style answer the non-goal text
    itself names.
  - The `:1061` non-goal wording was corrected in the commit that added this document.
- **Tracked:** no. ROADMAP wrongly claims the feature exists.

#### GA-LANG-14 — Typed built-in containers (**decided 2026-12-17: spelling A1**, `T[..N]`, `T[..]`, `map[K]V`)
- **Priority / effort / deps:** P2 · L · a user decision; GA-RT-01 for string keys
- **Status (2026-12-18):** phase 1, bounded lists `T[..N]`, done in PR #41 (after batch 2, PR #39); phases 2–3 next.
- **Evidence:**
  - Map keys and values are i64 only (TYPE_SYSTEM §14, "v2 concern").
  - Array handles hold only u8, f32 or i64 (`extensions/array/ext_array.cpp:293-309`).
  - `self_hosted/lex.ember:11-17` encodes tokens as fixed-stride i64s as a workaround.
- **Gap:** There is no growable collection of structs, floats or strings without manual i64
  encoding, which is the biggest everyday pain for game and tool scripts.
- **Proposal:** Growable lists of any POD element, and typed maps, as compiler-known types in
  the same category as the built-in slice `T[]`. Users cannot define generic types or
  functions.
- **Caveat:** a spelling like `list<T>` reads as templates, which ROADMAP:1052-1058 makes a
  hard non-goal. Design should start only after the user confirms this is acceptable.
- **Tracked:** partial (`GAP_ANALYSIS.md` §3, TYPE_SYSTEM §14).

#### GA-LANG-15 — Typed errors
- **Priority / effort / deps:** P3 · M · GA-LANG-01; GA-LANG-13 for payload errors
- **Evidence:** `p38`: "throw value must be an i64 integer (got Err)" (`src/sema.cpp:5847`).
- **Gap:** Errors cannot carry their kind in the type system, so callers use magic numbers and
  catch-all handlers that can swallow unrelated errors.
- **Proposal:**
  - Allow throwing a typed-enum value; it is still 8 bytes, so the ABI does not change.
  - Add `catch (e: ErrKind)` that filters and rethrows non-matching kinds.
  - Keep untyped `catch (e)` as the catch-all.
- **Tracked:** no. ROADMAP Tier 4 notes the i64 limit as v1.

#### GA-LANG-16 — Small C-style conveniences
- **Priority / effort / deps:** P3 · M · none
- **Status (2026-12-18):** item 0 (`[v; N]` repeat literals and zero-default globals) done in typed containers phase 1, PR #41.
- **Evidence:**
  - `p33`: `for (i in 0..5)` is a parse error.
  - `p28`: struct field defaults are a parse error.
  - `p86`: `f"{a:4}"` is rejected.
  - `p89`: enums interpolate as integers.
  - `q01`: parameters are mutable while `let` is immutable.
  - Found while fixing Mosskeep (2026-12-17): a global array needs a fully written-out literal.
    `global buf: u8[432];` gives "expected '='", and there is no repeat form (`[0; 432]` gives "expected ']'"). A cart
    that wants a 432-byte scratch buffer has to spell out 432 zeros. Mosskeep's lighting.ember carries four
    2592-entry literals for this reason.
- **Gap:** These are frequent paper cuts compared with the C-family languages users come from.
- **Proposal, in this order:**
  0. Array repeat literals `[v; N]` (any constant `v` of the element type, `N` a constant), accepted wherever an
     array literal is, and zero-default globals (`global buf: u8[432];` starts zeroed, as locals already do).
     Probably front-end only, if the global store is zero-filled before initializers run (not yet checked).
  1. Range for-each, lowered to a counted loop so LSR and bounds-elim can see it.
  2. Field defaults.
  3. f-string specifiers and enum names.
  4. A decision on parameter mutability, behind a migration warning.

  Multiple returns stay struct-based, and named arguments are not proposed.
- **Tracked:** no.

#### GA-LANG-17 — Opt-in C-compatible struct layout
- **Priority / effort / deps:** P3 · M · struct annotations (GA-DIAG-06)
- **Evidence:**
  - `p69`: `struct { a: u8; b: i64; }` gives sizeof 9 and offsetof(b) 1.
  - Struct annotations are rejected (`p68`).
  - TYPE_SYSTEM §2 defers the host-layout builder.
- **Gap:** Misaligned 8-byte fields can split cache lines, and script structs cannot match C
  structs for host interop or binary file formats.
- **Proposal:** Add `@layout(c)` (natural alignment) for sizeof/offsetof, `.em` encoding and all
  backends. Packed stays the default.
- **Tracked:** no.

### 4.5 Safety and runtime (GA-SAFE, GA-RT)

#### GA-SAFE-01 — `const` aggregates are writable (documented shallow constness)
- **Priority / effort / deps:** P0 (the `const` half) · M · none · **Compat**
- **Evidence:**
  - `p51` (planner re-run): `const T: i64[3]=[1,2,3]; T[0]=50;` gives 50.
  - `p57`: a const global struct, `G.x=7`, gives 7.
  - `p56` and `p58`: the same with const locals.
  - `p52`: `poke(T[..])` writes a const global through a mutable slice.
  - Scalars are protected (`p55`, `p59`).
  - `src/sema.cpp:4991-5002` checks only an `Ident` root and carries the comment "Constness is
    shallow binding constness for both locals and globals". This is a deliberate design choice, and
    `TYPE_SYSTEM.md` §11.5 defines `const` as "assignment after declaration is a compile error".
    `TYPE_SYSTEM.md:463` reads as promising more.
- **Gap:** A `const` lookup table is writable, including through any `T[]` parameter.
- **Proposal (this item covers `const` only; non-`mut` `let` is GA-SAFE-10):**
  - Make `const` aggregates (global and local) deep-immutable: walk Field and Index chains back to
    the root `const` binding, stopping at a slice element or a `*T` dereference.
  - Add a sema-only `const T[]` read-only view, produced by `const_arr[..]`. Passing it to a
    mutable `T[]` gives an error with a fix-it.
  - Edit `TYPE_SYSTEM.md` §11.5 and the sema comment so the spec states deep constness.
  - **Compat:** the blast radius is small, but do an in-tree sweep first. Error by default
    after the sweep; a warning with `--strict-const` available during it.
- **Status: DONE (2026-12, fix/p0-batch-2-safety).** (a) Direct writes through a `const`
  Field/Index chain are errors (GA-SAFE-01a). (b) The indirect hole is closed by an
  interprocedural check, not a read-only `const T[]` type: sema computes per-fn
  `written_params` / `may_write_params` (fixpoint over the call graph, alongside the slice
  borrow/retain facts), taints locals that hold a `C[..]` view, and reports an error for a
  write through a tainted local or a const view passed to a provably-writing param, and a
  warning where a write cannot be ruled out (native, fn handle, lambda, escape). Read-only
  helpers keep working. In-tree sweep: 0 `[..]` views of a const aggregate in console/carts,
  market, examples, self_hosted, demo, docs or the pre-existing tests, so no `--strict-const`
  transition was needed; the only hits are the new test pins (`tests/lang/sema_*_const_view_*`).
  See `TYPE_SYSTEM.md` §11.5. GA-SAFE-10 (non-`mut` `let` aggregates) is unchanged.
- **Tracked:** yes (above).

#### GA-SAFE-10 — Writes through non-`mut` `let` aggregates (user decision)
- **Priority / effort / deps:** decision · M · a user answer (§9, question 7)
- **Evidence:** `q03`: an immutable `let p: P` with `p.x=57` gives 57. The tree has 186
  `let x: T[N]` declarations without `mut` against 134 with `mut` (console carts, `tests/lang`,
  examples, `self_hosted`, market). That is an upper bound on affected sites, not a count of
  writes.
- **Gap:** `let` is shallow for aggregates, so immutability of a `let` aggregate is not enforced.
  Making it deep is a language-design change with a large blast radius, and a default warning would
  likely flood existing carts.
- **Proposal:** Do not queue this until the user answers. Before any default warning, measure the
  in-tree hit count and provide an automated `let` -> `let mut` fix.
- **Tracked:** no.

#### GA-SAFE-02 — Global initializers start at zero or null, without a diagnostic (B-F9, broader than recorded)
- **Priority / effort / deps:** P0 for the const-aggregate fold, P1 for the non-foldable diagnostic · S→M · none · **Compat**
- **Evidence:**
  - Globals from a `const` aggregate:

    | Probe | Initializer | Result | Expected |
    |---|---|---|---|
    | `bf9d` (planner re-run) | `global g: i64[2] = Z;` | 0 | 120 |
    | `bf9e` | `global s: In = CI;` | 0 | 42 |
    | `bf9c` | struct field = const struct | 1 | 43 |
    | `bf9b` | struct field = const array | 5 | 305 |

    These reproduce on [arm64] and [interp]. `src/globals.hpp:294-324` `write_aggregate_init`
    handles only StructLit/ArrayLit; an `Ident` goes to `fold_scalar_init` and nothing is
    written.
  - Non-constant initializers, `ginit` (planner re-run): `global N: i64 = seven();` reads 0,
    `global A: atomic = atomic_new(64,5)` is a null handle, and the result is 0 where 57 is
    expected.
  - This is specified behaviour: `docs/spec/TYPE_SYSTEM.md` §11.5 (line ~478) states "A plain
    `global` that cannot fold still starts at zero." There is no diagnostic.
  - The guide (`docs/guide/10-language/20-declarations.md:112-113`) contradicts itself on this.
  - The self-hosted compiler synthesizes `__init_globals` instead (`ROADMAP.md:111`).
- **Gap:** Code that looks correct runs on zero or null data by spec and with no warning, and the
  most common way to set up a handle global is affected.
- **Proposal:**
  - Fold const aggregates recursively (the first stage; a specified-behaviour change with
    negligible risk, not a "pure fix").
  - Edit `TYPE_SYSTEM.md` §11.5 (line ~478) and §12 (lines 662-664) to match.
  - Make any initializer that cannot be folded a sema error with a fix-it, instead of writing
    zeros.
  - Later, synthesize a per-module `__init_globals` that runs non-constant initializers in
    order, under the same budget and trap guards.
  - **Compat:** folding const aggregates is a pure fix. A non-foldable initializer gets a
    warning by default (an error under `--strict-globals`). Flip the default only after
    in-tree carts and tests are audited and the user approves.
- **Tracked:** only `BACKLOG_2026-12-01` §3.3, in the narrow form.

#### GA-SAFE-03 — Extension stores: no quota, failures return a silent null, handles have no generation tag, accessors race
- **Status: DONE** (fix/p0-batch-2-safety): one `HandleTable<T>` with generation-tagged handles for every store, race-free accessors, per-context quotas (256 MiB / 2^22 handles, measured, `docs/spec/SAFETY_AND_SANDBOX.md` 5b), `TrapReason::OutOfMemory`, `--mem-limit`, `check_memory_limit` wired. GA-RT-01 (reclaiming handles) stays TODO.
- **Priority / effort / deps:** P0 · M · none
- **Evidence:**
  - `dbl2`, run with no permissions, reached a 5.2 GB VmHWM. Neither the RSS failsafe nor the
    budget caught it.
  - `dbl`: concatenation silently returns a null handle after 1.94 GB.
  - `safety::check_memory_limit` is never called from the extensions.
  - `ext_string.cpp:88-99` caps only a single string, at 1 GiB.
  - `aba`: after `atomic_free(a)`, a new atomic `b` aliases `a`, so writes through the stale `a`
    change `b` (`ext_sync.cpp:105-117`, ATTACK_SURFACE F-4).
  - `ext_string::slot()` returns a pointer that the I/O natives dereference after unlocking;
    `get_bytes` is the same (F-5, GC_RAW_THREADS H4, reproduced in July).
- **Gap:** A script with no privileges can OOM-kill any host that registers these extensions, a
  failed allocation continues as wrong data, and stale handles silently act on unrelated live
  objects.
- **Proposal:**
  - One shared `HandleTable<T>` for every store.
  - `(generation<<32 | index)` handles.
  - Per-context byte and handle quotas, plus `--mem-limit`.
  - A recoverable `TrapReason::OutOfMemory`.
  - Copy-out or under-lock accessors.
  - The console keeps excluding `ext_string`.
- **Tracked:** partial (ATTACK_SURFACE F-4/F-5/F-6, MAINTENANCE_LOG #7 "OPEN pending
  verification"). Not on the ROADMAP.

#### GA-SAFE-04 — One permission bit covers printing, file system, processes and native code
- **Priority / effort / deps:** P1 (least privilege plus first-run UX; paired with GA-DOCS-01) · M · none · **Compat**
- **Evidence:**
  - `hello.ember`: `println` needs PERM_FFI.
  - `rawcode.ember` run with only `--allow-io`: array bytes `b8 2a 00 00 00 c3` then
    `make_executable` then `call_raw` returns 42, so the injected machine code runs.
  - `--allow-io` is an alias of `--ffi` (`examples/ember_cli.cpp:1808,3026`), and its help text
    says "I/O natives" (`:369`).
  - Only `PERM_FFI` exists (`src/binding_builder.hpp:40`).
  - `ext_call_raw.cpp:423-425` gates on the same bit.
- **Gap:** One `PERM_FFI` bit: printing needs the same grant as `make_executable`/`call_raw`, and
  hello-world needs a full grant. `--allow-io` is a documented exact alias of `--ffi`
  (`README.md:202-204`), and `--help` lists only `--ffi` with the text "print, file, path". No
  privilege is gained without an operator grant, so this is hardening, not a sandbox escape.
- **Proposal:**
  - Add `PERM_CONSOLE`, `PERM_FS_READ`/`WRITE` (with an optional `--fs-root`), `PERM_PROCESS`,
    `PERM_NATIVE_CODE` and `PERM_THREAD`. `PERM_FFI` becomes the all-bits alias.
  - Grant `PERM_CONSOLE` by default in the CLI.
  - Make `--allow-io` mean console plus file system, and add `--allow-native-code`.
  - Extend the `.em` load check and the `ember test` trust rule.
  - Fix the `--ffi` help text now.
  - **Compat:** `--ffi` is unchanged, and embedders stay secure by default. Narrowing
    `--allow-io` is a behaviour change for anyone using it for `call_raw`: print a one-release
    deprecation warning when a script reaches a native-code native under `--allow-io`, then do
    the hard cut.
- **Tracked:** no. SAFETY §6 calls the single bit YAGNI.

#### GA-SAFE-05 — Checked arithmetic mode and integer semantics
- **Status (2026-12-17):** DONE on `fix/p0-correctness-batch-2` except `@checked` and debug-by-default for `ember test`/IDE (decided: OFF by default). `--debug` traps signed overflow (`IntegerOverflow`), `MIN/-1` and `MIN%-1` trap `DivOverflow` at every width, shifts documented (unchanged).
- **Priority / effort / deps:** P1 · M · none
- **Evidence:**
  - `p06`, `p07`, `p36` and `ov_add`: signed overflow wraps on every backend.
  - TYPE_SYSTEM.md:11, CODEGEN_SPEC.md:593-600 and guide `40-expressions-operators.md:22,127`
    promise debug traps, but there is no flag and no TrapReason (`src/context.hpp:99-131`).
  - `div32`: `i32::MIN/-1` and `i8 -128/-1` wrap, while i64 traps.
  - Shift counts are masked at 63 for every width.
  - INT64_MIN/-1 reports DivByZero, and `context.hpp:105` is stale.
  - Refuted: DivOverflowCheck being a no-op on ARM64 and the interpreter is not a gap, because
    both have inline guards (`thin_emit_arm64.cpp:3440-3455`, `thin_interp.cpp:1411-1420`).
- **Gap:** The spec and the implementation disagree, the trap rules differ by integer width,
  and there is no opt-in way to catch overflow.
- **Proposal:**
  - Document wrapping semantics now.
  - Add `--checked`, `CodeGenCtx::checked_arith` and `@checked`, with
    `TrapReason::IntegerOverflow`, on by default in `ember test` and IDE dev runs.
  - Make narrow MIN/-1 trap, define shift-count masking, and add a separate `DivOverflow`
    reason.
  - Optionally add `wrapping_*`, `checked_*` and `saturating_*` intrinsics.
- **Tracked:** no.

#### GA-SAFE-06 — There is no byte-based stack limit (TC43)
- **Priority / effort / deps:** P1 · M · none
- **Evidence:**
  - `SAFETY_AND_SANDBOX.md:300-311`: on 512 KiB–1 MiB DAW threads the depth clamp leaves only
    "a handful of calls".
  - `BACKLOG_2026-12-01` §2.4 lists FX8, FX11 and FX16.
  - `stack_limit` has 0 hits in `src/`.
  - iOS secondary threads default to 512 KiB.
- **Gap:** On small stacks the host either overflows (process death) or legitimate recursion is
  clamped to a handful of calls.
- **Proposal:**
  - Add `context_t::stack_limit`, appended so no JIT offset moves.
  - Check it in every prologue, in all three emitters and in the interpreter.
  - Set it per coroutine and per worker.
  - Relax the clamp, and test on 256 KiB threads.
- **Tracked:** only `SAFETY` "planned" and the backlog.

#### GA-SAFE-07 — Loaded IR modules have no signature and no provenance verifier (D1)
- **Priority / effort / deps:** P1 · L · none
- **Evidence:**
  - `src/em_loader.cpp:206-228`: every v1/v2/v3/v5/v6 module is unsigned. The v4 signed format
    is raw x86, and it is rejected by default (`:1469-1477`).
  - KNOWN GAP RV10 (`src/thin_ir_ser.hpp:272-276`, `thin_emit_arm64.cpp:279-284`): frame-based
    FieldAddr plus StoreAddr can reach the saved fp/lr. The backlog reproduced a
    return-address overwrite on ARM64.
  - The validator does not require a BoundsCheck to dominate each IndexAddr.
- **Gap:** Precompiled or shared IR cannot be authenticated and is unsafe if hostile, which
  blocks precompiled-module distribution (Market, iOS).
- **Proposal:**
  - (e) Add an Ed25519 block to v5/v6, reusing the console's RFC 8032 code and keyring.
  - (a) Add a typed verifier covering provenance for the frame, globals and slice bases,
    displacement bounds, and BoundsCheck dominance. Run it in `load_em_file` and in
    `verify_thin_function_for_codegen`.
  - Keep `--allow-unsigned-em`.
- **Tracked:** only `BACKLOG_2026-12-01` D1, rated critical.

#### GA-SAFE-08 — Hardening leftovers: RV18, M1, B-R7, threads guide
- **Priority / effort / deps:** P2 · S · none
- **Evidence:**
  - RV18: the x86 raw, keyed and re-entry thunks don't clear `xmm0..3` (`src/engine.cpp:328-335`).
  - M1: `__ember_gc_live()` and `__ember_gc_alloc_env()` can be called from source with no
    permissions, and leak a heap address (`ext_gc.cpp:784-794`). Forged pointers are rejected
    safely.
  - H5/B-R7: `thread_reset` detaches threads (`ext_thread.cpp:718-724`).
  - A probe showed that polling a worker flag livelocks, because legacy workers serialize on
    `call_mutex` (`ext_thread.cpp:330`). It is documented only in `ROADMAP.md:666-680`.
- **Gap:** Small but real holes: FP state leaks through x86 thunks, internal natives leak heap
  addresses, `thread_reset` can leave workers running, and the livelock is undocumented.
- **Proposal:**
  - `xorps` the FP registers in all six thunks.
  - Reject calls to, and `&` of, `__ember_*` natives unless the compiler synthesized them.
  - Add `thread_quiesce()` and make reset join.
  - Add a guide page on threads.
- **Tracked:** only the audit docs.

#### GA-SAFE-09 — The audit backlog has no roadmap home
- **Priority / effort / deps:** P1 · S · none
- **Evidence:**
  - Grepping ROADMAP and TODO finds no `BACKLOG_2026-12-01` ID.
  - `MAINTENANCE_LOG.md:538-562` lists GC M1/M2/M4/M5/L1, ATTACK_SURFACE F-2..F-6 and OPT
    C1/C2/C4-C10 as "OPEN pending verification", with no closure record.
  - Re-verified this pass:
    - still open: F-4 (probe), F-5 (code read), M1 (probe), B-F9 (probe), B-F10 (probe), B-P9
      (probe);
    - **B-F8 no longer reproduces** (`bf8`=7, `bf8c`=14).
- **Gap:** Known safety debt is invisible to roadmap planning and to the Stop-hook queue.
- **Proposal:**
  - Add a closure ledger in `docs/audit/`: ID → fixing commit → regression test.
  - The new ROADMAP section §B references the open IDs.
  - Re-verify OPT C1–C10 against the current `ext_opt.cpp`. The in-flight LICM fix shows this
    class of bug is still live.
- **Tracked:** no.

#### GA-RT-01 — String, array and map handles are never reclaimed
- **Priority / effort / deps:** P1 · L · GA-SAFE-03
- **Evidence:**
  - The store is a global append-only `std::vector<std::string> g_strings`
    (`ext_string.cpp:28,88-99`), cleared only by `reset()`. ember_cli calls `reset()` once, at
    exit (`examples/ember_cli.cpp:770`); `--tick` and `live` never reset.
  - `tickleak`: 533 MB after 3000 ticks, at one f-string per iteration.
  - `strleak_3000000`: 532 MB, about 180 B per temporary.
  - A string literal passed to a `string` param allocates on every evaluation: 140 MB at 3M
    iterations, and 27.4 ns versus 7.3 ns when hoisted.
  - Every handle op takes a process-wide mutex (`ext_string.cpp:198`, `ext_array.cpp:178`),
    making a handle read 7.4 ns versus 2.2 ns.
  - `MEMORY_AND_GC.md` §6 documents reset-between-runs as the design.
- **Gap:** Handle lifetime is per run, which does not fit games, live coding or plugins: long
  sessions grow memory without bound, and literal-heavy string code is about 4x slower than it
  needs to be.
- **Proposal:**
  - Make the handles GC-traced (`ext_array` already registers trace callbacks), or
    scope-release non-escaping temporaries using `compute_borrow_retain`.
  - Pass literals to read-only natives as views or cached handles.
  - Use per-thread or lock-free stores.
  - Gate: a flat-RSS soak test over 1M ticks.
  - Console carts and VST3 do not register `ext_string` and are unaffected.
- **Tracked:** partial (ATTACK_SURFACE :61 "no per-handle free").

#### GA-RT-02 — Module-level hot reload in the core
- **Priority / effort / deps:** P3 · M · none
- **Evidence:**
  - `src/hot_reload.hpp:1-14` reloads one function at a time.
  - `ember live` recompiles fully and drops state (`ember_cli.cpp:2708-2716`).
  - The console already has keep/add/reset migration (`console_runtime.cpp:428-490`).
  - POSIX `_kbhit` stubs return 0 (`ember_cli.cpp:117-122`).
- **Gap:** Embedders and `ember live` cannot change signatures or globals while keeping state,
  the console has solved this privately, and `live` on POSIX can only be stopped with Ctrl-C.
- **Proposal:** Move the migration into `HotReloadDomain`, and use it in `ember live` and VST3.
  Add termios keypress handling.
- **Tracked:** no. `MEMORY_AND_GC.md:139-141` says "deferred".

### 4.6 Diagnostics (GA-DIAG)

#### GA-DIAG-01 — Diagnostics after `import` have wrong line numbers and no file name

> **Status (2026-12-17):** implemented on branch `feat/lang-ergonomics-batch-3` (awaiting merge): `src/source_map.hpp` and `path:line:col` in every native tool.
- **Priority / effort / deps:** P1 · M · none
- **Evidence:**
  - `src/import.cpp:154-189` inlines imported text with marker lines but no line map, and
    `ember_cli.cpp:919` prints `line %u` only.
  - `main_imp2`: an error on line 4 is reported as line 9.
  - An error in `lib.ember:3` is reported as "line 4" with no file name.
  - The web IDE already maps lines correctly (`web/console/cart_bundle.js:114,134-139`).
- **Gap:** Every multi-file script gets misleading error positions, which can name the wrong
  file and a line that does not exist, in every native tool.
- **Proposal:** Return a segment map from `resolve_imports` and print `path:line:col` in every
  native tool. Add negative fixtures whose error is inside an imported file.
- **Tracked:** no.

#### GA-DIAG-02 — One diagnostic format, with codes, JSON output and a caret line
- **Priority / effort / deps:** P1 · M · GA-DIAG-01
- **Evidence:** There are four or more native formats:
  - `ember_cli.cpp:816` prints parse errors as "@ line N";
  - `ember_cli.cpp:919` drops the column, though `SemaError` has one (`sema.hpp:15`);
  - `sema_check`, `ember_check` and the console TSV each use their own layout.

  `COMPILER_PIPELINE.md:728-735` specifies E-codes, but none exist.
- **Gap:** No tool emits the `path:line:col:` format that editors and CI logs parse, and tests
  have to match message strings.
- **Proposal:** A shared renderer in `ember_frontend` that prints
  `path:line:col: error[E0301]: msg` followed by the source line and a caret, with `NO_COLOR`
  support and `--diagnostics=human|json|tsv`. Fixtures check `// expect-error: Exxxx`.
- **Tracked:** no. It is specified, but no roadmap item exists.

#### GA-DIAG-03 — Error cascades, missing did-you-mean, misleading wording
- **Priority / effort / deps:** P1 · M · none
- **Evidence:**
  - Unknown names are typed `void` (`sema.cpp:4429-4430,3801`), so one typo produces several
    errors.
  - `helpr(3)` gets no suggestion.
  - `let x=5; x=6;` reports "cannot assign to const variable" (`sema.cpp:4995`).
  - An out-of-range literal reports "let type mismatch (u8 = i64)".
  - The top-level list "expected fn/struct/global/static_assert" (`parser.cpp:1443`) omits
    enum, namespace, const, link and import.
  - The trap text is duplicated: "bounds check: … (bounds check)" (`ember_cli.cpp:1531`).
- **Gap:** Errors cascade from a `void` placeholder and rarely say how to fix the problem. The
  web IDE has did-you-mean; the compiler does not.
- **Proposal:**
  - A poison type that suppresses follow-on errors.
  - Levenshtein suggestions.
  - Targeted fix-its: `let mut`; `--allow-io` vs PERM; C-style declarations; `if (x = 5)`.
  - Corrected wording.
  - A golden corpus with `// expect-error-count:`, including fixtures asserting that one
    unknown identifier produces exactly one diagnostic (no "got void" or escape cascades).
- **Tracked:** no.

#### GA-DIAG-04 — Runtime traps from the JIT have no source location
- **Priority / effort / deps:** P1 · L · none
- **Evidence:**
  - `rtoob` prints "RUNTIME TRAP: bounds check: index out of range (bounds check)" with no
    function, line, index or length.
  - The trap stub signature is `(ctx, reason, detail)` (`ember_cli.cpp:250`).
  - The interpreter already records `interp_last_trap_loc` (`thin_interp.cpp:2328`), and the
    web console shows the trap line.
- **Gap:** WASM and console users see where a trap happened, but native JIT users (CLI, game
  hosts, VST3) must bisect by hand.
- **Proposal:**
  - Each emitter produces a per-function table mapping pc to (line, col).
  - The trap stub looks up its return address in that table and prints `file:line:col in fn`
    with operands (index and length, the thrown value).
  - Add `--backtrace`, which walks the rbp/x29 chain.
  - Expose the location as `context_t::last_trap_loc`.
  - Optionally add an `.em` debug section.
- **Tracked:** no.

#### GA-DIAG-05 — The warning tier is nearly empty
- **Priority / effort / deps:** P2 · M · GA-DIAG-02
- **Evidence:**
  - `sema.cpp` has a single `warn()` (`:840`) with one call site (`:1913`), against about 220
    error sites.
  - Unused locals and shadowing are silent.
  - Unreachable code is a hard error, even after `throw` (`sema.cpp:5901`).
  - Locals are deterministically zero-initialized (`thin_lower.cpp:1118` "R2"), but this is
    undocumented.
- **Gap:** No configurable warnings catch common C-style mistakes, and the zero-init guarantee
  is undocumented.
- **Proposal:**
  - `-W<name>`, `-Wno-<name>`, `-Werror` and `@allow(W…)`.
  - Warnings for:
    - unused locals, params and imports;
    - discarded non-void results;
    - shadowing;
    - reads before assignment;
    - lossy constant casts;
    - unreachable code, which becomes a warning, or an error only under `--strict`.
  - Document zero-init.
- **Not included:** a fallthrough lint. See §8.
- **Tracked:** no.

#### GA-DIAG-06 — Misspelled annotations are silently accepted
- **Priority / effort / deps:** P2 · S · none · **Compat**
- **Evidence:**
  - `p67`: `@realtme fn main()` compiles, silently dropping the `@realtime` contract.
  - Sema matches annotation names by exact string (`sema.cpp:5943,6003`).
  - Struct annotations are a parse error (`p68`).
- **Gap:** A one-letter typo silently removes a safety contract or an optimisation hint.
- **Proposal:** Keep a registry of known annotations. Hosts register their own tags, or use a
  namespaced `@host.x` form. Report did-you-mean suggestions. Start with a warning and make it
  an error after a grace period. Later, allow struct annotations, which GA-LANG-17 needs.
- **Tracked:** no.

### 4.7 Compiler and passes (GA-COMP)

#### GA-COMP-01 — The `ssa` pass produces out-of-range VRegs on real code
- **Priority / effort / deps:** P1 · S · none (fails closed with a compile error, so not P0 by the legend;
  it gates `-O2` and any default pipeline that includes `ssa` or `sccp`)
- **Evidence:** Re-run by the planner on [x64] and [x64-master]:
  `ember run self_hosted/codegen_test.ember --ffi --passes ssa` fails with "compile failed for
  cg_eval_callexpr_core: … VReg out of range in instr src1".
  - The same failure hits `thin_ir_test` and `full_pipeline_test` under the 17-pass pipeline.
  - `opt_ssa.cpp:640` seeds `next_temp_vreg` from `compute_central_max_vreg`, but validation
    prefers `declared_max_vreg`. This is the same class of bug as cc1fb5a, the LSR fix.
  - The bug is pre-existing on master. `feat/thinir-loop-opts-linux-bench` does not fix it.
- **Gap:** The documented SSA promotion cannot compile the repo's own largest program, which
  rules `ssa` out of any default level.
- **Proposal:** Minimize the failing function into a `tests/lang` repro, share LSR's helper,
  and add a CTest that compiles every `self_hosted/*_test.ember` under `ssa` plus the full
  pipeline.
- **Tracked:** no.

#### GA-COMP-02 — `forward,copyprop,sccp` breaks CallTargetGuard validation (R3-1 regression)
- **Priority / effort / deps:** P1 · S · none (fails closed with a compile error, so not P0 by the legend;
  it gates `-O2` and any default pipeline that includes `ssa` or `sccp`)
- **Evidence:** Re-run by the planner on [x64] and [x64-master]:
  `tests/lang/valid_fix3_passes_guard_copied_handle.ember` (expect 84) fails under
  `--passes forward,copyprop,sccp` with "a CallTargetGuard no longer validates the handle its
  CallIndirect calls (0 -> 1)".
  - `sccp` alone, and the pairs that leave out one pass, all pass.
  - This was the only exit-code mismatch in a sweep of 347 lang tests across three pipelines.
- **Gap:** The full pipeline cannot compile a valid program that calls through a guarded copied
  handle; the R3-1 fix was validated only for specific pass pairs.
- **Proposal:** Make `sccp`, and every pass that rewrites operands, keep the guard and call
  operands consistent. Pin the case under the full pipeline and every profile.
- **Tracked:** no.

#### GA-COMP-03 — No suite-wide optimizer differential, and a validation failure fails the whole module
- **Priority / effort / deps:** P1 · M · none
- **Evidence:**
  - `ember test` has no `--passes`, `--profile` or `-j`.
  - Checked mode (`src/ember_pass.hpp:175`) aborts the module on a failure instead of
    restoring that one function.
  - `ember test tests/lang` takes 10.4 s sequentially on a 16-core host.
- **Gap:** Nothing in CI catches optimizer regressions across the corpus, and one bad pass
  application fails the whole build, which rules out default-on optimization.
- **Proposal:**
  - Add `ember test --passes|--profile|-O<n> -j N`.
  - Add CTests comparing O0, O1 and the full pipeline over `tests/lang` and `self_hosted`.
  - Add `CheckedRunOptions::on_invalid = rollback_function`, which restores the snapshot and
    warns with the pass and function name. Make it the default for `-O` levels; profiles that
    require fail-hard keep it.
- **Tracked:** no.

#### GA-COMP-04 — No speed-only optimization levels; every entry point compiles at -O0
- **Priority / effort / deps:** P1 · M · GA-COMP-01/02/03 · **Compat**
- **Evidence:**
  - `examples/ember_cli.cpp:1116-1144` sets the pass manager and regalloc only when
    `--passes` or `--profile` is given.
  - The same holds in `ember_bundle.cpp:96,400`, `vst3_wrapper/audio_pipeline.cpp:42,363` and
    `console_runtime.cpp:266`.
  - Every named profile adds obfuscation (`src/pipeline_profile.hpp:150-165`).
  - The plan to flip the default lives only in `MAINTENANCE_LOG.md:5019-5056`
    (F-treewalker-ggo2).
  - Measurements:
    - `loop2`: 4.35 ms by default vs 3.02 ms with passes (1.44x).
    - `-O1` candidate on loop: 3.98 → 3.13 ms (about 21%).
    - `-O1` candidate on struct: 18.1 → 16.3 ms.
    - call with inline added: −41%.
    - The candidate had 0 mismatches over 347 lang tests.
    - Compile cost on a 12.2k-line program: 113 ms (O0), 183 ms (O1), 358 ms (O1 + inline).
- **Gap:** Users get the slowest codegen unless they discover `--passes` and write a pass list,
  and the only named recipes add obfuscation.
- **Proposal:**
  - `-O0`: today's behaviour.
  - `-O1`: regalloc + constprop, copyprop, instcombine, dce, simplifycfg. It becomes the
    default for run, test, bundle and VST3 once rollback lands.
  - `-O2`: `-O1` + inline, forward, licm, gvn, sccp, lsr, bounds-elim and tco, plus ssa once
    GA-COMP-01 is fixed.
  - `-O` composes before `--profile`, and `--passes` still overrides it.
  - Retire the tree-walker as the Win64 default only after parity is shown.
  - **Compat:** `-O0` and every obfuscation profile are unchanged.
- **Tracked:** only in MAINTENANCE_LOG.

#### GA-COMP-05 — The obfuscation growth ceiling fails small valid programs (B-P9)
- **Priority / effort / deps:** P1 · S · none
- **Evidence:**
  - `valid_namespaces_two_ns.ember --profile balanced --pass-seed 0` fails with "growth
    ceiling exceeded (21 > 20)".
  - `src/ember_pass.cpp:415-445` sets the cap to `initial*10` with no floor, and the error is
    raised at `:502`.
- **Gap:** Depending on the seed, MBA, block_split or opaque_pred can kill the whole build, so
  `--profile balanced`/`heavy` are unusable on real projects.
- **Proposal:**
  - Floor the cap at `max(initial*10, 256)`, still within the hard cap.
  - In profile builds, keep a function's pre-obfuscation IR when it hits the cap, and emit a
    diagnostic.
  - Add a CI sweep of 3 seeds × 3 profiles.
- **Tracked:** only `BACKLOG_2026-12-01` §3.2.

#### GA-COMP-06 — No execution-differential fuzzing, and guard removal is trusted by pass name
- **Priority / effort / deps:** P1 · L · GA-IOS-02
- **Evidence:**
  - `tests/fuzz/fuzz_compile.cpp:1-12` never executes the code it compiles.
  - `src/ember_pass.cpp:360-367` lets `bounds-elim`, `simplifycfg`, `tco` and `inline` remove
    guards on the strength of the pass's name. The checker only counts guards (`:390-393`).
  - The float→int divergence and the in-flight LICM miscompile were both found by hand.
- **Gap:** Miscompiles, backend divergences and unsafe bounds-check elimination are found only
  by chance.
- **Proposal:**
  - A type-directed program generator with the interpreter as the oracle, run against x64 and
    ARM64 (QEMU) across the pipelines, profiles and seeds, with automatic reduction.
  - An independent re-derivation of the bounds proof for every BoundsCheck that is removed.
- **Tracked:** no.

#### GA-COMP-07 — Pass-author tooling
- **Priority / effort / deps:** P2 · M · in-flight `--dump-ir`
- **Evidence:**
  - `--passes list` gives "unknown pass", and the error does not list valid names.
  - Spelling is mixed: `bounds-elim` but `spill_elim`.
  - `tailcall`/`tco` and `ssa`/`mem2reg` overlap (`ext_opt.cpp:4506-4527`).
  - `--dump-ir` exists only in the bench, on the branch.
- **Gap:** The customizable pass pipeline, a key differentiator, is hard to explore and extend
  from the shipped toolchain.
- **Proposal:**
  - `ember passes`: name, kind, description and profile membership.
  - Accept both `-` and `_` spellings.
  - Move `--dump-ir` into `ember run`.
  - Add `--print-after`, `--print-changed`, `--time-passes` and `--verify-each`.
  - Pass plugins: see §8.
- **Tracked:** no.

#### GA-COMP-08 — Compile throughput
- **Priority / effort / deps:** P2 · L · none
- **Evidence:** On a 12.2k-line, 528-function program:
  - The frontend takes 17 ms; a full compile with no passes takes 113 ms; the full 16 passes
    take 411 ms (3.6x).
  - A no-pass compile spends 47% of its time in libc, mostly the allocator, and 21% in
    `__dynamic_cast`.
  - `dynamic_cast` counts: `thin_lower.cpp` 265, `sema.cpp` 441, `codegen.cpp` 315.
  - `inline_callee_cache` is declared per caller (`src/codegen.cpp:6649`), so every caller
    re-lowers its callees.
- **Gap:** JIT startup and hot-reload latency grow 3.6x once optimization is on, and even the
  no-pass path is far slower than the 17 ms frontend suggests.
- **Proposal:**
  - Expr/Stmt kind tags.
  - Arena allocation.
  - Dense VReg vectors and bitsets.
  - A module-level inline cache.
  - Cached dominators and loop info.
  - `--time-passes`.
  - Gate: the no-pass compile at least 30% faster, and the full pipeline at most 2x no-pass.
- **Tracked:** no.

### 4.8 Runtime and codegen efficiency (GA-PERF)

#### GA-PERF-01 — Loop header double compare and latch Moves (follow-up to the in-flight branch)
- **Priority / effort / deps:** P1 · M · `feat/thinir-loop-opts-linux-bench` merged
- **Evidence:** The branch's own known remaining gap: the not-not-lt idiom in the loop header,
  plus latch Move coalescing. `loop_overhead` is still about 6x g++ -O2. Memory-aware LICM is
  deferred for lack of bench evidence.
- **Gap:** Tight loops still pay a redundant compare and latch copies on every iteration.
- **Proposal:** Fuse the header into one compare-and-branch and coalesce the latch copies. Gate
  with deterministic instruction counts.
- **Tracked:** partial. TODO's ThinIR loop item covers LICM, LSR and bounds-elim.

#### GA-PERF-02 — The emitter still works like an accumulator machine after register allocation
- **Priority / effort / deps:** P1 · L · none
- **Evidence:**
  - `src/thin_emit.cpp:3769-3776`: binops compile to `push rax; load; mov rcx,rax; pop rax; op`
    even when both operands are in registers.
  - `:2781-2787`: a branch is `cmp rax,0; jne; jmp`, even when the target falls through.
  - Trap stubs sit inline on the hot path.
  - The loop body is about 45 instructions per iteration, with three `jmp`s to the next
    instruction.
  - Bench ratios against g++ -O2: loop_overhead 6.27x, cse 8.11x, array_index 8.67x.
  - `ROADMAP.md:1014` (R1) and `:1021` (I1) say SHIPPED, which overstates what the emitter
    does.
- **Gap:** The largest remaining runtime cost for all JIT code sits in the emitter, and no item
  tracks it; ROADMAP's R1 and I1 entries overstate what shipped.
- **Proposal:**
  - Operand-aware instruction selection.
  - Cmp+Branch fusion, including `&&`/`||` in branch context.
  - Fallthrough-aware block layout.
  - Cold trap-stub tails.
  - The same changes mirrored in `emit_arm64`.
  - Gate: at most 12 instructions per `loop_overhead` iteration, and at most 3x g++.
- **Tracked:** no.

#### GA-PERF-03 — Small register pools
- **Priority / effort / deps:** P1 · M · GA-PERF-02
- **Evidence:**
  - `src/regalloc.cpp:47-54,284`: on SysV only rbx, r12, r13 and r15 are allocatable (3 in
    keyed mode), so the loop accumulator spills.
  - Leaf functions save and restore callee-saved registers they don't need.
- **Gap:** Loop-carried scalars spill under trivial register pressure on Linux x64, and leaf
  functions pay for callee-saved registers they don't need.
- **Proposal:** Allocate caller-saved registers to intervals that cross no call, trap or
  safepoint: SysV rsi, rdi, r8, r9; Win64 r8, r9; ARM64 x12–x15. Weight spill choices by loop
  depth.
- **Tracked:** no.

#### GA-PERF-04 — Floats are never register-allocated
- **Priority / effort / deps:** P1 · L · GA-PERF-02
- **Evidence:**
  - `src/regalloc.cpp:134` returns false for float types.
  - `fdsp`, a one-pole filter: 8.21 ms by default, 8.12 ms with the full pipeline, against
    1.17 ms for g++ (7.0x).
  - VST3 compiles with no passes (`audio_pipeline.cpp:42,363`).
- **Gap:** The flagship real-time use case, audio plugins, runs about 7x slower than C++, and
  no flag or profile helps.
- **Proposal:** Add xmm and v-register pools with register-operand float ops, and an `fdsp`
  bench path. Gate: at most 2.5x g++.
- **Tracked:** no.

#### GA-PERF-05 — The ThinIR interpreter is about 80x slower than unoptimised JIT on a loop kernel (keystone)
- **Priority / effort / deps:** P1 · L · none
- **Evidence:**
  - Each call holds `std::unordered_map<VReg, …>` state (`src/thin_interp.cpp:269-270`).
  - `sizeof(ThinInstr)` is 232 B.
  - Loop kernel: 313 ms against 3.98 ms for the JIT. Calls cost about 200 ns each.
  - A SIGPROF profile of cart ticks: `unordered_map` 20–23%, libc allocator 27–40%, dispatch
    14–16%. Drawing natives are under 3%.
  - mosskeep takes 1.48 ms per tick on a desktop. Cortex-A35 timing is unmeasured.
- **Gap:** The only engine for the web console, the native handhelds and iOS is about 5-10x
  slower than a conventional switch interpreter would be.
- **Proposal:**
  - Pre-decode each verified function into compact 16–24 B instructions with dense slot
    indices, a constant pool, and one reused VM stack.
  - Use computed-goto dispatch natively and a switch on wasm.
  - Add cmp+branch superinstructions.
  - ThinIR and `.em` stay unchanged.
  - Gate: at least 5x on the microkernels; frame hashes and unit counts byte-identical; R36S
    ms/tick measured.
- **Tracked:** no. `GAP_ANALYSIS.md:17` still says "no interpreter".

#### GA-PERF-06 — Console carts are interpreted from unoptimised IR
- **Priority / effort / deps:** P1 · S · GA-COMP-03
- **Evidence:**
  - `console_runtime.cpp:257-274` has no pass manager.
  - Running the passes before interpreting cuts time 15–32%, with identical units. Charges are
    baked in at lowering (`thin_lower.cpp` `loop_latch_cost`).
- **Gap:** Free, determinism-preserving speedups are not applied on the slowest engine.
- **Proposal:** One fixed, versioned perf pipeline in `compile_inner`, with rollback. Verify
  that golden hashes and units are unchanged on WASM and native. Record the pipeline version in
  cart metadata. Keep the IDE's live-recompile latency low.
- **Tracked:** no.

#### GA-PERF-07 — Budget metering charges the whole array on every index
- **Priority / effort / deps:** P1 · M · none · **Compat**
- **Evidence:**
  - `src/thin_lower.cpp:1002-1005,1035` and `codegen.cpp:5835` charge `a[i]` as `sizeof(a)/8`.
  - In the console, 1000 reads of a `u8[4096]` cost 535,547 units, which is 54% of the 1M tick (2M since 2026-12-22)
    budget.
  - A sieve costs about 2,540 units per iteration.
  - Carts lean on large global arrays: iron_crater has 61.
- **Gap:** The meter overcharges array access by up to `sizeof/8`, so carts and CLI scripts
  trap or approach their limits while doing trivial work.
- **Proposal:**
  - Charge aggregate copy cost only on real copies, in `thin_lower`, `codegen.cpp` and the
    interpreter, all in one commit.
  - Re-baseline the unit goldens; FNV frame hashes are unaffected.
  - Document the change in console guide §9.
  - **Compat:** trap points move.
- **Tracked:** no.

#### GA-PERF-08 — Guard overhead
- **Priority / effort / deps:** P2 · M · GA-PERF-02/03
- **Evidence:**
  - Every loop iteration does a read-modify-write of `[r14]` (or `[x19]`) for the budget, and
    every call adjusts the depth counter.
  - Arguments make a round trip through the stack.
  - With safety on: loop_overhead +19%, call_overhead 2.17x vs 1.94x.
- **Gap:** The safe defaults (CLI and console) pay memory traffic on every iteration and every
  call.
- **Proposal:**
  - Keep the budget counter in a register inside a function.
  - Marshal arguments directly into ABI registers.
  - Let callers pre-charge constant-cost leaf callees.
  - Gate: safety overhead at most 5%, with identical unit totals.
- **Tracked:** no.

#### GA-PERF-09 — Code density
- **Priority / effort / deps:** P2 · M · overlaps GA-PERF-02
- **Evidence:**
  - About 190 B of x64 per source line.
  - `mov_imm64` always emits `movabs` (`thin_emit.cpp:224`). SmartImm runs only behind
    `enable_peephole`, which no host sets.
  - Zero-initializing an `i64[1024]` takes 15,285 B of code.
- **Gap:** Bloated code hurts i-cache, JIT memory, `.em` size and emit time.
- **Proposal:**
  - Emit short encodings at emit time.
  - Add a `ZeroFill` op (`rep stosq`, or an `stp xzr` loop on ARM64).
  - Drop dead epilogue bytes.
  - Gate: at least 30% fewer bytes.
- **Tracked:** no. `ROADMAP.md:1021` overstates I1.

#### GA-PERF-10 — One `mmap` per JIT function
- **Priority / effort / deps:** P2 · M · none
- **Evidence:**
  - `src/engine.cpp:191` and `jit_memory.cpp:90` allocate a page per function, under a global
    mutex.
  - 2.34 MB of code occupies 3.74 MB with 4K pages, 9.45 MB with 16K pages and 34.7 MB with
    64K pages.
- **Gap:** JIT memory overhead grows with page size, which matters on Apple Silicon and future
  iOS dev builds, and code is scattered across mappings.
- **Proposal:** Per-module (or per-generation) arenas sealed with one mprotect, or the MAP_JIT
  toggle on Apple. Gate: at most 1.15x code bytes with 16K pages.
- **Tracked:** no.

#### GA-PERF-11 — ARM64 emitter waste, and no ARM64 performance gate
- **Priority / effort / deps:** P2 · M · GA-PERF-02, ARM64 branch merge
- **Evidence:**
  - `mov x10,#imm; cmp x9,x10` is emitted where an immediate form exists.
  - `lsl/lsr #56` normalization pairs follow `cset`; there are 6 in the loop header.
  - The full pipeline makes the loop larger on ARM64 (412 → 432 B).
  - `bench_codegen_paths` runs on x86 only.
- **Gap:** ARM64 (Apple Silicon, R36S, future iOS AOT) inherits the x64 emitter design plus its
  own waste, and nothing measures ARM64 code quality.
- **Proposal:**
  - Use imm12 forms, and skip normalization after `cset` and `ldrb`.
  - Add an aarch64 bench with a deterministic instruction-count mode under QEMU.
  - Time on an R36S and an M-series machine.
- **Tracked:** no.

#### GA-PERF-12 — Benchmark gates and published evidence are stale
- **Priority / effort / deps:** P2 · M · none
- **Evidence:**
  - `results_codegen_paths.md` dates from July, on Windows, and has a 0.0 ns artifact.
  - The `ROADMAP.md:866-873` table predates the IR backend.
  - The bench CTest has no threshold (`CMakeLists.txt:1569`).
  - The `constprop_fold` baseline is closed-form in g++ (`bench/baseline_paths.cpp:144`).
  - The bench never sets `inline_funcs`.
- **Gap:** The "benchmark-gated" roadmap has no automated gate, and its published evidence no
  longer reflects the shipped architecture.
- **Proposal:**
  - Deterministic CI gates on x64 and on ARM64 under QEMU.
  - A nightly per-platform timing job.
  - Fix the `constprop_fold` baseline.
  - Record the commands and outputs for the analyst-measured figures quoted in this document
    (5.2 GB RSS, 13 ms budget trap, 533 MB leak, 80x loop kernel), or mark each as not re-run.
  - Add fdsp, string, handle, console-tick and compile-time paths.
  - Refresh the ROADMAP table.
- **Tracked:** no.

### 4.9 Toolchain (GA-TOOL)

#### GA-TOOL-01 — The CLI budget is a fixed 100M with no override
- **Priority / effort / deps:** P1 · S · none
- **Evidence:**
  - `examples/ember_cli.cpp:399` sets `kCliCallBudget = 100000000`, used at
    `:404,1021,1567,1604,2680,2782,3219`.
  - A 30M-iteration loop traps after 13 ms, and `bench` traps too.
  - A bundle of the same script runs to completion (`ember_stub_main.cpp:309`, INT64_MAX).
  - `ember_wasm` already has `--budget`.
- **Gap:** Real compute scripts trap on an opaque sandbox limit that cannot be raised from the
  CLI, and `run` and `bundle` disagree on the same script.
- **Proposal:**
  - Add `--budget N|unlimited` and `--max-depth N` to run, bench, test, live and pipe, plus a
    `// flags:` header.
  - The trap message says "raise with --budget".
  - Bundles record the budget.
  - `bench` reports the units used.
- **Tracked:** no.

#### GA-TOOL-02 — `@test` discovery and function-granular `ember test`
- **Priority / effort / deps:** P1 · M · GA-LANG-08 (the false-green fix is split out as GA-TOOL-12)
- **Evidence:**
  - `tdir2/my_test.ember`, with an undefined name and an out-of-bounds index, reports "ok
    1/1". Unannotated files are parse-only (`ROADMAP.md:1257`).
  - The default directory is the repo-internal `tests/lang` (`ember_cli.cpp:3101`).
- **Gap:** Users get false-green test runs, have no assertion vocabulary, and cannot test at
  function granularity.
- **Proposal:**
  - Compile unannotated files fully, by default (the minimal fix is GA-TOOL-12).
  - Discover `@test fn`s and report them individually in TAP.
  - Move the filename conventions behind `--lang-suite`, and default to `./tests`.
- **Tracked:** no.

#### GA-TOOL-12 — `ember test` reports false greens for files that do not compile
- **Priority / effort / deps:** P0 · S · none
- **Evidence:** A file with an undefined name reports "ok 1/1" (reproduced by the reviewer).
  Unannotated files are parse-only (`ROADMAP.md:1257`), so the test runner hides compile errors.
- **Gap:** A broken test file passes.
- **Proposal:** Fully compile unannotated files. This is independent of GA-LANG-08 and of `@test`
  discovery (GA-TOOL-02). Add a `tests/lang` negative fixture with an undefined name.
- **Tracked:** no.

#### GA-TOOL-03 — Language server
- **Priority / effort / deps:** P1 · L · GA-DIAG-01/02
- **Evidence:**
  - `editors/vscode` ships grammar only.
  - The web IDE already has completion, hover, definition and squiggles (`ide_assist.js`,
    `ide_sym.js`, `ide_nav.js`).
  - `ember_frontend` is already a library (`CMakeLists.txt:363`).
- **Gap:** Desktop authors (scripts, DSP, carts in a local editor) get syntax highlighting
  only.
- **Proposal:** `ember lsp` over stdio. It provides diagnostics, hover, definition and
  references, completion, symbols, semantic tokens and, later, formatting.
  `--profile cli|console|vst3` selects the native set.
- **Tracked:** no.

#### GA-TOOL-04 — The VS Code grammar has drifted from the lexer
- **Priority / effort / deps:** P1 · S · none
- **Evidence:**
  - 9 keywords from `src/lexer.cpp:44-63` (namespace, static_assert, try, catch, throw, yield,
    new, delete, null) are missing from `editors/vscode/syntaxes/ember.tmLanguage.json:172-196`.
  - `auto` is still listed.
  - Syncing is manual.
- **Gap:** Current language features render as plain identifiers in VS Code.
- **Proposal:** Generate the keyword list from the lexer, add a CI check, and attach the
  `.vsix` to releases.
- **Tracked:** no.

#### GA-TOOL-05 — A generated reference for the standard natives
- **Priority / effort / deps:** P1 · M · none
- **Evidence:**
  - About 110 of 239 public natives are mentioned nowhere in the guide.
  - 39 are mentioned nowhere in `docs/`, including the Tier 0 string natives that TODO marks as
    shipped.
  - `docs/guide/20-api/30-strings.md:110-114` documents `str_compare`, which does not exist.
- **Gap:** Users cannot discover which natives exist, and the hand-written docs drift every
  release.
- **Proposal:**
  - Add `ember natives --md|--json [--profile]`, with one-line docs carried in
    `BindingBuilder::add`.
  - Generate the guide's API pages, the LSP data and the IDE data from it.
  - Add a drift check.
- **Tracked:** partial (DOCS_AUDIT_REVALIDATION_2026-07-13 F9).

#### GA-TOOL-06 — CLI ergonomics
- **Priority / effort / deps:** P2 · M · GA-DIAG-02
- **Evidence:**
  - There is no `--version`.
  - Any unknown command dumps the 75-line usage text.
  - `--gc-env` and `--allow-io` do not appear in usage.
  - `atoi` silently falls back: `--tick-interval 0` becomes 16.
  - The binary is named `ember_cli`, while the docs say `ember`.
- **Gap:** The CLI is hard to discover, and mistakes produce walls of text instead of guidance.
- **Proposal:** Add a subcommand dispatcher with help, did-you-mean, `--version`,
  `ember check`, `--print-result` and strict number parsing, and install the binary as `ember`.
- **Tracked:** partial (DOCS_AUDIT F5/F7).

#### GA-TOOL-07 — `ember fmt`
- **Priority / effort / deps:** P2 · M · none
- **Evidence:** No formatter exists, and tokens carry no trivia (`src/lexer.hpp:44-56`).
- **Gap:** There is no consistent style across carts, tests and user code, and no format-on-
  save.
- **Proposal:** A formatter that preserves trivia, with one fixed style. Test it for idempotence
  and parse-equivalence over `tests/lang` and the carts.
- **Tracked:** no.

#### GA-TOOL-08 — Project layout
- **Priority / effort / deps:** P2 · L · GA-TOOL-06
- **Evidence:**
  - `import` resolves only relative to the importing file (`src/import.cpp:158-161`).
  - There is no `std/`, no manifest, and no `ember new`.
- **Gap:** Reusing code across projects means copying files, and per-project flags must be
  retyped on every command.
- **Proposal:** Add `--import-path`/`EMBER_PATH`, an ember-source `std/`, `ember.toml` and
  `ember new --template`.
- **Tracked:** no.

#### GA-TOOL-09 — Native debugging and profiling
- **Priority / effort / deps:** P2 · L · GA-DIAG-04
- **Evidence:** There is no perf map and no GDB JIT interface.
- **Gap:** There is no way to step through, break in, or profile ember code natively.
- **Proposal:** Add `EMBER_PERF_MAP=1`, registration with the GDB/LLDB JIT interface, and
  `--trace-calls`.
- **Tracked:** partial. A web frame-step debugger is mentioned only in `plan_CART2_LIFESIM.md`
  §9.

#### GA-TOOL-10 — Zero-install exploration
- **Priority / effort / deps:** P2 · M · GA-DOCS-05
- **Evidence:** The web console runs only carts, and the README does not link the deployed site.
- **Gap:** Trying the language means building C++ from source or learning the cart API first.
- **Proposal:** A script mode on the existing WASM interpreter with print output and share
  links, hosting the doc-tested tour. Later, `ember repl`.
- **Tracked:** no.

#### GA-TOOL-11 — The self-hosted compiler emits no guards and has no narrow integer types
- **Priority / effort / deps:** P2 · L · GA-LANG-09
- **Evidence:**
  - `self_hosted/README.md:12-24`: no budget, depth or division checks. On arm64, division by
    zero silently gives a wrong value.
  - `sema.ember:672` rejects non-i64 integer types.
  - `ROADMAP.md:1646` says "Full-Language".
- **Gap:** Self-hosted output is unsafe on untrusted input and cannot compile most real ember,
  including itself.
- **Proposal:**
  - Emit Budget, Depth and DivOverflow checks on all three ABIs.
  - Add narrow integer types.
  - Add a tracked stage-2 bootstrap milestone: emberc compiles its own sources, and the output
    matches the C++ build on the differential corpus.
- **Tracked:** partial (`ROADMAP.md:172` "bootstrap").

### 4.10 Embedding (GA-EMBED)

#### GA-EMBED-01 — A secure-by-default `ember::Engine` facade
- **Priority / effort / deps:** P1 · L · none · **Compat**
- **Evidence:**
  - `examples/game_host.cpp:87-255` wires a pipeline of about 150 lines by hand, and at least
    9 hosts repeat it. `register_standard_bindings` is copy-pasted in three places.
  - SAFETY §2: a default `CodeGenCtx` emits no guards, and traps become `ud2`.
  - D8: indirect calls are unguarded when no allowlist is set (`thin_emit.cpp:454-467`,
    `thin_emit_arm64.cpp:1063`).
  - The keyed safe-call API works only on Win64 (`engine.cpp:1353-1435`).
  - TODO cites `Engine::add_module_path`, but no Engine class exists.
- **Gap:** Embedding takes about 150 lines of security-critical boilerplate that each host must
  get right, and the safe structured-result API works only on Win64.
- **Proposal:**
  - `Engine` with `EngineOptions{perms, budget, max_depth, passes|profile, gc_env}`, plus
    `compile_file` and `m.call<T>()`, which returns
    `CallResult{ok, trapped, value, trap_loc}` on every JIT target.
  - A missing allowlist becomes an error unless the host opts in
    (`allow_unguarded_indirect_calls`).
  - Migrate the in-tree hosts; deleting the duplicated recipes is the acceptance test.
  - **Compat:** the low-level API stays.
- **Tracked:** no. `engine_t` is "trigger-gated" in `DESIGN.md:123-224`.

#### GA-EMBED-02 — A stable C ABI, `include/ember/ember.h`
- **Priority / effort / deps:** P1 · L · GA-EMBED-01
- **Evidence:** The only `extern "C"` API is the console's `ec_*` (`console/core/ember_console.hpp:69-80`).
- **Gap:** ember cannot be embedded from Swift (iOS), C#/Unity, Rust, Godot, Python or Zig
  without a hand-written C++ shim.
- **Proposal:**
  - Opaque handles.
  - `ember_abi_version`.
  - Native registration from a signature string.
  - Compile with diagnostics, call with a trap report, and reload.
  - Shared and static libraries.
  - This is what Swift (iOS), C#/Unity, Rust, Godot and Python hosts need.
- **Tracked:** no.

#### GA-EMBED-03 — Type-deduced native binding
- **Priority / effort / deps:** P1 · M · none
- **Evidence:**
  - `BindingBuilder::add(name, ret, {params}, void*, perm)` never checks the declared signature
    against the function.
  - `BINDING_API.md:358-375` designed `register_native_fn<&fn>` but deferred it.
- **Gap:** A wrong f32/i64 or arity declaration silently corrupts the ABI at runtime.
- **Proposal:** A header-only `ember::bind<&fn>()` with a `static_assert` on unsupported types,
  then migrate the 15 extensions. It is a host-side C++ helper, so the language gains no
  templates.
- **Tracked:** no.

#### GA-EMBED-04 — Packaging for embedders
- **Priority / effort / deps:** P2 · M · GA-EMBED-01/02
- **Evidence:**
  - `CMakeLists.txt` has no `install()` step.
  - `target_include_directories(ember PUBLIC src)` (`:252`) exposes generic header names.
  - Pulling the library in with `add_subdirectory` builds 119 executables, and
    `EMBER_BUILD_VST3` defaults to ON (`:496`).
- **Gap:** Consuming ember as a library from another CMake project is heavy and fragile.
- **Proposal:** Move public headers to `include/ember/`, gate tests and examples on
  `PROJECT_IS_TOP_LEVEL`, add `install(EXPORT)`, pkg-config and SDK archives.
- **Tracked:** no.

#### GA-EMBED-05 — MSVC / clang-cl
- **Priority / effort / deps:** P3 · M · none
- **Evidence:** `CMakeLists.txt:24-25` and `src/engine.cpp:9-10` both stop the build with "MSVC
  not yet supported".
- **Gap:** Most Windows game engines and VST hosts build with MSVC or clang-cl and cannot link
  the library.
- **Proposal:** Move the Win64 thunks into an assembler file, as Linux and Darwin already do,
  and add a `windows-msvc` CI build.
- **Tracked:** no.

### 4.11 Platform and CI (GA-PLAT, GA-CI)

#### GA-PLAT-01 — ARM64 cannot pass stack arguments
- **Priority / effort / deps:** P1 · M · none
- **Evidence:**
  - `args9` (9 i64 params) and `slices5` (5 slice params) return 45 and 15 on x64. On ARM64
    they fail to compile with "parameters need AAPCS64 stack slots … not support[ed]".
  - The checks are at `src/thin_emit_arm64.cpp:1861,1874,2152,2159` and
    `src/aapcs64_classify.cpp:118,129,161,170`.
  - `CODEGEN_SPEC_ARM64.md:475-477` says "expand later".
  - `ROADMAP.md:1095` says "full language parity".
- **Gap:** Scripts that work on Windows or Linux x64 fail to compile on Mac, on R36S handhelds
  and on any future iOS target.
- **Proposal:** Add outgoing and incoming stack-argument areas for both script and native calls.
  Until then, warn on x64 when a signature would exceed the AAPCS64 registers.
- **Tracked:** no.

#### GA-PLAT-02 — Linux AArch64 follow-ups
- **Priority / effort / deps:** P1 · S · merge of `feat/linux-arm64-jit`
- **Evidence:** The branch ROADMAP prose says "QEMU-VALIDATED ONLY", and its two CI jobs are
  `continue-on-error`. None of this is in a checklist.
- **Gap:** The follow-ups are known but are not queued anywhere the hooks or planners can see
  them.
- **Proposal:** These are ROADMAP §A4 bullets, not checkboxes. The real-hardware items are
  user-gated:
  - an RK3326 device and 16K/64K-page kernels;
  - a BTI-marked sysroot;
  - macOS CI on the dual-format `.S`;
  - dropping `continue-on-error` after N green runs.
- **Tracked:** partial (branch prose only).

#### GA-PLAT-03 — A feature × platform matrix, and keyed execution beyond Win64
- **Priority / effort / deps:** P1 for the matrix (S), P2 for the ports (L) · none
- **Evidence:**
  - `src/engine.cpp:1353-1417`: keyed execution is Win64-only.
  - `thin_emit_arm64.cpp:4077`: keyed cross-module calls are not supported.
  - Seven keyed and polymorphic CTests are registered WIN32-only (`CMakeLists.txt:2037-2351`).
  - ROADMAP "Platform support" does not mention any of this.
- **Gap:** A whole shipped feature family runs on one of five targets, and nothing tells users
  which features exist where.
- **Proposal:**
  - Add the matrix to ROADMAP.
  - Then add AArch64 and SysV keyed thunks, route `@obf_keyed` through `key_provider` on ARM64,
    and port the harnesses to `posix_spawn`.
- **Tracked:** no.

#### GA-PLAT-04 — VST3 ships in no release
- **Priority / effort / deps:** P2 · M · none
- **Evidence:**
  - `.github/workflows/release.yml:54,181,221` set `-DEMBER_BUILD_VST3=OFF`.
  - The `vst3-windows` CI job is advisory (`ci.yml:140-176`).
- **Gap:** A shipped feature (Family D, 13 example plugins) is not distributed and has no
  blocking CI gate.
- **Proposal:** Make the job required, ship the Windows bundles, and then add macOS (with
  `allow-jit`) and Linux.
- **Tracked:** no.

#### GA-CI-01 — No CI job executes JIT-compiled code on Linux x86-64
- **Priority / effort / deps:** P1 · S · none
- **Evidence:**
  - `sanitizer-linux` is frontend-only (`EMBER_LANG_FRONTEND_ONLY=1`, `ci.yml:~385`).
  - `linux-console` runs only two tests (`:609`).
  - The `ci.yml:28-31` header still says the Linux host "cannot run JIT code at all".
  - `ROADMAP.md:1103` claims 154/154 CTest, but those are local runs.
  - The branch's LICM miscompile and DivOverflowCheck false trap were both Linux x64 bugs.
  - `thin_interp_test` is registered on Apple only (`CMakeLists.txt:550-598`; the `:2556` comment).
  - The `release.yml` linux-x64 job and the fuzzer job do run the x64 emitter, but only compile:
    `ember_cli emit-em` (`release.yml:61`) and `fuzz_compile` (documented as "NO execution").
- **Gap:** Linux x64 JIT regressions merge with no signal, even though released Linux binaries
  run that path.
- **Proposal:**
  - Add a required `linux-x64` job: full ctest, `ember test tests/lang`, `run_lang_tests.sh`
    and `optimization_validation`.
  - Make `sanitizer-linux` execute scripts under ASan, UBSan and LSan.
  - Register `thin_interp_test` everywhere.
  - Fix the header comment.
- **Tracked:** no.

#### GA-CI-02 — No ThreadSanitizer
- **Priority / effort / deps:** P1 · M · GA-CI-01
- **Evidence:** `-fsanitize=thread` appears nowhere. Past races were found only through crashes
  (H4: "TSan unavailable on MinGW").
- **Gap:** Concurrency bugs have no automated detector.
- **Proposal:** Add a `tsan-linux` job over the thread, sync, coroutine, hot-reload, keyed and
  `ext_string` tests.
- **Tracked:** no.

#### GA-CI-03 — Windows-only harnesses cover features that work everywhere
- **Priority / effort / deps:** P2 · M · GA-CI-01
- **Evidence:** These tests are registered WIN32-only:
  - `v0_4_hardening` (`CMakeLists.txt:901`), the only W^X check;
  - `bundler_test` (`:1204`);
  - `ember_cli_pipe_live` (`:1451`);
  - `binding_abi` (`:1476`).

  On Linux, probes confirm bundle → 42, pipe → 810 and live ticks work.
- **Gap:** Shipped CLI features and the W^X and ABI invariants have no regression test on
  Linux, macOS or future iOS.
- **Proposal:** Use a portable spawn helper. Add SysV and AAPCS64 `binding_abi` variants, and a
  POSIX W^X check via `/proc/self/maps` or `mach_vm_region`.
- **Tracked:** no.

### 4.12 Docs (GA-DOCS)

#### GA-DOCS-01 — The first-run path is broken
- **Priority / effort / deps:** P1 · S · GA-SAFE-04
- **Evidence:**
  - The getting-started Hello World fails: `print_i64` needs PERM_FFI, and `print_str` does not
    exist (`docs/guide/01-getting-started.md:18-22`).
  - 13 of the 15 complete guide programs fail to compile.
  - Two README quickstarts exit with status 2: `game_logic.ember` needs game_host natives, and
    `control.ember` has no `@on_tick`.
- **Gap:** A newcomer's first program fails, and the only fix is a flag described as granting
  FFI permission.
- **Proposal:**
  - Rewrite getting-started around `ember run hello.ember`, and make `hello.ember` print.
  - Fix the README quickstarts.
  - Add a CI doc-test over the guide's and README's `ember` blocks, allowlisting pages until
    GA-DOCS-05.
- **Tracked:** partial (STALENESS notices only).

#### GA-DOCS-02 — The guide and spec contradict the compiler
- **Priority / effort / deps:** P1 · S · none
- **Evidence:**

  | Doc says | Compiler does |
  |---|---|
  | `gotchas.md:72` and `30-statements.md:101`: switch falls through like C | `p01` (planner re-run): implicit fallthrough is a sema error |
  | `gotchas.md:158`: `as bool` | rejected |
  | `10-types.md:141-171` and `40-expressions-operators.md:82-90,130,186,322`: literal suffixes such as `3u` | lex error |
  | `TYPE_SYSTEM.md:345`: `auto` is "soft deprecated" | removed |
  | `TYPE_SYSTEM.md:337`: unreachable code is not an error | it is |
  | overflow traps in debug | no debug mode (GA-SAFE-05) |

  Deterministic zero-init of locals is undocumented.
- **Gap:** The guide teaches semantics the compiler rejects, including a C-style fallthrough
  that does not exist.
- **Proposal:** Fix each page, and add a lint for suffixes. The GA-DOCS-01 doc-test then keeps
  them honest.
- **Tracked:** no.

#### GA-DOCS-03 — A sweep of stale caveats
- **Priority / effort / deps:** P1 · S · none (`feat/linux-arm64-jit` already fixes 3)
- **Evidence:**
  - Code comments: `src/platform.hpp:5-10` ("UNTESTED", "ucontext … TODO"),
    `src/engine.cpp:317-323` (F190), `src/engine.hpp:137-139` and `src/safety.hpp:36`.
  - README: `:6` and `:133-134` (no Linux; "no interpreter"), and `:146` (ARM64 has no
    regalloc; `--passes` is a no-op).
  - Specs:
    - `CODEGEN_SPEC_ARM64.md:567-571`;
    - `MEMORY_AND_GC.md:41` (`new` is not script-visible), `:97-101` and `:366-368`;
    - `COMPILER_PIPELINE.md:16-34,50-51` (the keyword list omits namespace and others), `:296`,
      `:476-480` and `:778`;
    - `TYPE_SYSTEM.md:186` (no pointer type) and `:320` (closures are a non-goal).
  - Planning docs: `WASM_PROGRESS.md:399-420`, and `LINUX_HANDHELD.md` (".sav" against
    `.epsav`, "7 carts" against 14).
  - `tools/package_portmaster.sh:206` (".sav").
  - The ROADMAP lines in §5.
- **Gap:** Users, embedders and planners read wrong platform and feature status, which affects
  port planning such as iOS.
- **Proposal:** Do one doc-sweep PR, then add two CI lints:
  - every `### name` under `docs/guide/20-api` resolves to a registered native;
  - "UNTESTED", "not yet on ARM64" and "cannot run JIT" are rejected for shipped targets.
- **Tracked:** no.

#### GA-DOCS-04 — A normative language reference
- **Priority / effort / deps:** P2 · M · none
- **Evidence:** The §2 grammar lacks `let mut`, `*T`, `new`, lambda types, try/catch/throw,
  yield, namespace, f-strings, patterns and guards.
- **Gap:** There is no single authoritative description of the language for users or for tool
  authors (LSP, the self-hosted compiler).
- **Proposal:** Write `docs/spec/LANGUAGE_REFERENCE.md`, with a CTest that fails when a lexer
  keyword is undocumented. Mark the older spec sections as history.
- **Tracked:** partial (SPEC_AUDIT_2026-07-10 fixed earlier drift).

#### GA-DOCS-05 — Rewrite the guide
- **Priority / effort / deps:** P1 · L · GA-TOOL-05, GA-DOCS-01
- **Evidence:**
  - `docs/guide/00-index.md:3-33` has carried a staleness notice since 2026-07-11.
  - The guide has no pages for enums, lambdas, try/catch, namespaces, coroutines, import/link,
    new/delete or threads.
  - The IDE ships these pages to users (`ide_docs_data.js`, 7 notices).
- **Gap:** There is no accurate tour or reference, so users are sent to spec documents written
  for implementers.
- **Proposal:** Write a doc-tested tour, a per-feature reference, an "Embedding ember" guide
  built on GA-EMBED-01, and a cart-author path. Regenerate the IDE docs.
- **Tracked:** partial (`plan_CART2_LIFESIM.md:3034`).

#### GA-DOCS-06 — Refresh the README
- **Priority / effort / deps:** P1 · S · GA-TOOL-06
- **Evidence:**
  - Linux is never mentioned.
  - "23 IR passes": `ext_opt.cpp:4506-4527` registers 21 distinct names, and with the 7 obf
    passes the total is 28.
  - The version is "v1.2" while CMake says 1.0.0.
  - There is no link to Ember Pocket, the web IDE or the Market.
- **Gap:** The front page under-sells the project and misleads about platforms, passes and
  version.
- **Proposal:** Per-OS quickstarts, a platform matrix, a "try it in your browser" link, and
  entry points for script authors, cart authors and embedders. Generate the pass list, and use
  a single version source.
- **Tracked:** partial (DOCS_AUDIT F5/F7).

---

## 5. Stale or wrong entries in ROADMAP.md, TODO.md and GAP_ANALYSIS.md

The planner checked every line number below against master `f4417db` with grep/sed. The line
numbers are master's, before the new ROADMAP section is inserted (that insertion shifts everything
below `ROADMAP.md:1044` down).

**Applied in the commit that added this document:** `:148`, `:158`, `:367`, `:374`, `:376`, `:648`,
`:734`, `:1014`, `:1021`, `:1061`, `:1095`, `:1240`, `:1310`, as minimal in-place edits.
**Not applied:** `:1103` (inside a hunk that `feat/linux-arm64-jit` changes; annotate it after that
branch merges, with the wording "no CI job executes JIT-compiled code on Linux x64; `emit-em` and
`fuzz_compile` only compile"), and `:553`, `:866-873`, `:1075-1120`, `:1646` (not confirmed wrong
by the review; pointers, not corrections).

| Location | What it says | Fix |
|---|---|---|
| `ROADMAP.md:148` | "by-ref capture remains gated on GC integration" | By-ref capture shipped (Tier 3 and `:1646`). Mark it ✓. |
| `ROADMAP.md:158` | step 7 "remaining surface is by-ref captures, coroutines/`yield`, annotations, cross-module linking, and the IR backend" | All of these shipped (`:1646`). Replace with what actually remains: runtime guards, narrow ints, stage-2 bootstrap (GA-TOOL-11). |
| `ROADMAP.md:367` | for-each functions are "non_serializable (falls back to the tree-walker)" | for-each lowers to ThinIR (COMPILER_PIPELINE §2a), and there is no tree-walker off Win64. Update. |
| `ROADMAP.md:374` | match "falls back to the tree-walker" | Same fix. |
| `ROADMAP.md:376` | "Struct destructure + guards are a later refinement" | Contradicts `:442`, which is ✓ SHIPPED. Point to `:442`. |
| `ROADMAP.md:648` | "The IR backend falls back to the tree-walker for coroutines" | Coroutines run on the Linux SysV and ARM64 ThinIR-only targets (native context switches). Update. |
| `ROADMAP.md:734` | Namespaces ✓ SHIPPED, including "struct… enum…" | Add a caveat until GA-LANG-03 lands: structs and enums inside a namespace are unusable and untested. |
| `ROADMAP.md:553` | the fixed-array by-value rejection | Add a pointer to GA-LANG-10. |
| `ROADMAP.md:1014` | R1 register allocation "Fixes the BinExpr per-expression spill" | Qualify: true at the IR level, but the ThinIR emitter still routes binops through push/pop (`thin_emit.cpp:3769-3776`). Link GA-PERF-02. |
| `ROADMAP.md:1021` | I1 smart immediates SHIPPED | Qualify: only post-emit behind `enable_peephole`, which no host sets. The default emits `movabs` (`thin_emit.cpp:224`). Link GA-PERF-09. |
| `ROADMAP.md:1061` | "a tagged-union + match pattern (which ember has)" | Reword: "a manual tag enum + struct + `match` today; payload enums are tracked as GA-LANG-13". |
| `ROADMAP.md:1095` | macOS ARM64 "full language parity" | Reword: no AAPCS64 stack arguments (GA-PLAT-01), and keyed/`@obf_keyed`/polymorphic are Win64-only (GA-PLAT-03). |
| `ROADMAP.md:1103` | Linux x64 "154/154 CTest, 612/612 lang_suite, ASan+UBSan clean" | Annotate "(local runs; no CI job executes JIT-compiled code on Linux x64 yet, GA-CI-01)". |
| `ROADMAP.md:1075-1120` (Platform support "TODO (platform ports)") | no iOS; no feature matrix | Add a pointer to §A1 of the new section and the matrix from GA-PLAT-03. Linux AArch64 is being added by `feat/linux-arm64-jit`. |
| `ROADMAP.md:1240` | "## CLI tooling (Family A shipped; B shipped; C TODO)" | Family C is ✓ SHIPPED (`:1312`). Rename to "(Families A–C shipped; D shipped)". |
| `ROADMAP.md:1310` | directory listing + subprocess execution "still future" | Shipped (`:1647`, OS I/O sub-registrations). Update. |
| `ROADMAP.md:1646` | "Self-Hosted Compiler Full-Language Expansion" [x] | Keep it checked. Add a note that guards, narrow ints and the bootstrap remain (GA-TOOL-11) and that a language divergence exists (GA-LANG-09). |
| `ROADMAP.md:866-873` | codegen evidence table | It predates the IR backend and passes. Refresh it per GA-PERF-12. |
| `TODO.md` "Automated Multi-OS Releases" [x] | ships `ember_pocket_native` and VST3 "where supported" | Accurate only for Linux; no Windows or macOS Pocket and no VST3 ship. Leave it checked; GA-POCKET-03/04 and GA-PLAT-04 track the rest. |
| `TODO.md` "Community Market Features" [ ] | — | In PR #34. Optionally annotate "— in PR #34, awaiting review/merge". |
| `docs/planning/GAP_ANALYSIS.md:17` | "baseline JIT, no interpreter" | Historical. Leave as is, and let this refresh's §4.1/§4.8 be the current statement. |
| `docs/audit/BACKLOG_2026-12-01.md` §3.3 B-F8 | open | No longer reproduces. Close it (GA-SAFE-09). |

---

## 6. Priority table and sequencing

### 6.1 Every item

| ID | Title | Pri | Effort | Depends on |
|---|---|---|---|---|
| GA-BORDER-01 | Shell spec + deterministic rasterizer | U | M | — |
| GA-BORDER-02 | Two modes (`handheld` = `full` cropped at the bezel), screen-first layout | U | M | BORDER-01, POCKET-01 |
| GA-BORDER-03 | Full-mode touch, mouse and keyboard input | U | M | BORDER-01/02 |
| GA-BORDER-04 | `--border` config, platform defaults, web `?border=` | U | S | BORDER-02; POCKET-09 (web); POCKET-06 (soft) |
| GA-BORDER-05 | Border parity tests | U | M | BORDER-01–03 |
| GA-POCKET-01 | Shared native Pocket frontend | U | L | — |
| GA-POCKET-02 | Portable HTTPS + data dirs | U | M | POCKET-01 |
| GA-POCKET-03 | Windows x64 Pocket | U | M | POCKET-01/02, BORDER-01–04 |
| GA-POCKET-04 | macOS ARM64 Pocket app + signing | U | M | POCKET-01/02, BORDER-01–04 |
| GA-POCKET-05 | Linux x64 desktop packaging | U | S | POCKET-01 |
| GA-POCKET-13 | SDL2 sourcing and bundling per platform | U | S | POCKET-01 |
| GA-IOS-01 | No-JIT target mode + build-level no-JIT proof | U | M | — |
| GA-IOS-02 | Interpreter host backend + parity gate | U | L | — |
| GA-IOS-03 | Ember Pocket for iOS (staged) | U | L | IOS-01, POCKET-01/02/06, BORDER-01–04 |
| GA-LANG-01 | `throw` runs defers | P0 | M | — |
| GA-SAFE-01 | Deep constness for `const` aggregates (DONE: direct writes + const-view check) | P0 | M | — |
| GA-SAFE-02 | Globals: fold const aggregates (P0); diagnose non-foldable (P1) | P0/P1 | S–M | — |
| GA-SAFE-03 | HandleTable: quota, OOM trap, generations (DONE) | P0 | M | — |
| GA-TOOL-12 | `ember test` compiles unannotated files (false greens) | P0 | S | — |
| GA-LANG-02 | Deterministic float→int (before the IOS-02 parity gate) — C++ DONE, self-hosted mirror remains | P1 | S | — |
| GA-SAFE-04 | Permission split (with GA-DOCS-01) | P1 | M | — |
| GA-CI-01 | Linux x64 CI job + sanitizers | P1 | S | — |
| GA-PERF-05 | Interpreter rewrite | P1 | L | — |
| GA-PERF-06 | Perf passes for carts | P1 | S | COMP-03 |
| GA-PERF-07 | Budget metering fix | P1 | M | — |
| GA-PERF-01 | Loop header fusion / latch coalescing | P1 | M | loop-opt branch |
| GA-PERF-02 | Emitter instruction selection | P1 | L | — |
| GA-PERF-03 | Register pools | P1 | M | PERF-02 |
| GA-PERF-04 | Float regalloc | P1 | L | PERF-02 |
| GA-COMP-01 | `ssa` VReg range | P1 | S | — |
| GA-COMP-02 | `sccp` guard regression | P1 | S | — |
| GA-COMP-03 | Optimizer differential + rollback | P1 | M | — |
| GA-COMP-04 | `-O` levels | P1 | M | COMP-01/02/03 |
| GA-COMP-05 | Growth-ceiling floor (B-P9) | P1 | S | — |
| GA-COMP-06 | Execution-differential fuzzing | P1 | L | IOS-02 |
| GA-LANG-03 | Namespaced types | P1 | S | — |
| GA-LANG-04 | Slice `len` + sub-slicing | P1 | M | — |
| GA-LANG-05 | Literal fixes — PARTIAL (`1.5e3` done) | P1 | S | — |
| GA-LANG-06 | Narrow constant adaptation (B-F10) | P1 | S–M | — |
| GA-LANG-07 | Exhaustive match (missing-variant diagnostic first) + patterns (stage 1 warning DONE; return analysis and patterns TODO) | P1 | M | — |
| GA-LANG-08 | `assert` builtin | P1 | S | — |
| GA-LANG-09 | Self-hosted language parity | P1 | M | LANG-01/04 |
| GA-SAFE-05 | Checked arithmetic + int semantics — DONE except `@checked` / debug-by-default | P1 | M | — |
| GA-SAFE-06 | Stack limit (TC43) | P1 | M | — |
| GA-SAFE-07 | IR signing + verifier (D1) | P1 | L | — |
| GA-SAFE-09 | Audit-backlog ledger | P1 | S | — |
| GA-RT-01 | Handle reclamation | P1 | L | SAFE-03 |
| GA-DIAG-01 | Import-aware positions | P1 | M | — |
| GA-DIAG-02 | Unified diagnostics | P1 | M | DIAG-01 |
| GA-DIAG-03 | Cascades + hints | P1 | M | — |
| GA-DIAG-04 | Trap locations | P1 | L | — |
| GA-TOOL-01 | `--budget` flags | P1 | S | — |
| GA-TOOL-02 | Trustworthy `ember test` | P1 | M | LANG-08 |
| GA-TOOL-03 | `ember lsp` | P1 | L | DIAG-01/02 |
| GA-TOOL-04 | Generated editor grammar | P1 | S | — |
| GA-TOOL-05 | `ember natives` reference | P1 | M | — |
| GA-EMBED-01 | Secure-default Engine facade | P1 | L | — |
| GA-EMBED-02 | C ABI `ember.h` | P1 | L | EMBED-01 |
| GA-EMBED-03 | `ember::bind<&fn>` | P1 | M | — |
| GA-PLAT-01 | AAPCS64 stack args | P1 | M | — |
| GA-PLAT-02 | Linux AArch64 follow-ups | P1 | S | ARM64 branch |
| GA-PLAT-03 | Feature × platform matrix (ports: P2) | P1/P2 | S/L | — |
| GA-CI-02 | TSan job | P1 | M | CI-01 |
| GA-POCKET-06 | Native UX parity | P1 | M | POCKET-01 |
| GA-POCKET-09 | Web Gamepad API | P1 | S | — |
| GA-DOCS-01 | First-run path | P1 | S | SAFE-04 |
| GA-DOCS-02 | Guide/spec contradictions | P1 | S | — |
| GA-DOCS-03 | Stale-caveat sweep + lint | P1 | S | — |
| GA-DOCS-05 | Guide rewrite | P1 | L | TOOL-05, DOCS-01 |
| GA-DOCS-06 | README refresh | P1 | S | TOOL-06 |
| GA-IOS-04 | Portable IR `.em` for interpreters | P2 | M | IOS-02, SAFE-07 |
| GA-IOS-07 | `ember.xcframework` + Swift package | P2 | M | IOS-01, EMBED-02 |
| GA-IOS-08 | AOT design spike | P2 | S | IOS-01 |
| GA-LANG-10 | Fixed arrays by value | P2 | M | — |
| GA-LANG-11 | Numeric conversions — PARTIAL (unsigned↔float done) | P2 | M | LANG-02 |
| GA-LANG-12 | Callable types | P2 | M | — |
| GA-LANG-13 | Tagged unions | P2 | L | LANG-07 |
| GA-LANG-14 | Typed built-in containers (decision) | P2 | L | user decision, RT-01 |
| GA-SAFE-08 | RV18 / M1 / B-R7 / threads guide | P2 | S | — |
| GA-DIAG-05 | Warning tier | P2 | M | DIAG-02 |
| GA-DIAG-06 | Unknown annotations | P2 | S | — |
| GA-COMP-07 | Pass-author tooling | P2 | M | in-flight `--dump-ir` |
| GA-COMP-08 | Compile throughput | P2 | L | — |
| GA-PERF-08 | Guard cost | P2 | M | PERF-02/03 |
| GA-PERF-09 | Code density | P2 | M | — |
| GA-PERF-10 | JIT code arena | P2 | M | — |
| GA-PERF-11 | ARM64 emitter + perf gate | P2 | M | PERF-02, ARM64 branch |
| GA-PERF-12 | Bench gates + evidence | P2 | M | — |
| GA-TOOL-06 | CLI ergonomics | P2 | M | DIAG-02 |
| GA-TOOL-07 | `ember fmt` | P2 | M | — |
| GA-TOOL-08 | Project layout | P2 | L | TOOL-06 |
| GA-TOOL-09 | Debug/profiling | P2 | L | DIAG-04 |
| GA-TOOL-10 | Playground/tour/REPL | P2 | M | DOCS-05 |
| GA-TOOL-11 | Self-hosted guards + bootstrap | P2 | L | LANG-09 |
| GA-EMBED-04 | Embedder packaging | P2 | M | EMBED-01/02 |
| GA-PLAT-04 | VST3 distribution | P2 | M | — |
| GA-CI-03 | Port Windows-only harnesses | P2 | M | CI-01 |
| GA-POCKET-07 | Shared synth | P2 | M | POCKET-01 |
| GA-POCKET-08 | Console float determinism | P2 | M | POCKET-03/04 |
| GA-POCKET-11 | Native `--watch` | P2 | M | POCKET-01 |
| GA-DOCS-04 | Normative language reference | P2 | M | — |
| GA-IOS-05 | AOT + dev-only JIT | P3 | XL | IOS-01/02 + evidence |
| GA-SAFE-10 | Writes through non-`mut` `let` aggregates | decision | M | user answer |
| GA-LANG-15 | Typed errors | P3 | M | LANG-01 |
| GA-LANG-16 | Small conveniences | P3 | M | — |
| GA-LANG-17 | `@layout(c)` | P3 | M | DIAG-06 |
| GA-RT-02 | Module-level hot reload | P3 | M | — |
| GA-EMBED-05 | MSVC | P3 | M | — |
| GA-POCKET-10 | Native screen looks | P1 | M | POCKET-01 |
| GA-POCKET-12 | Android | P3 / decision | L | user decision |

### 6.2 Sequencing

**User track, in dependency order:**
1. Start GA-POCKET-01 (frontend extraction), GA-BORDER-01 (spec + rasterizer) and
   GA-IOS-01/02 (no-JIT mode and the interpreter backend) in parallel: none of them depends on
   another. GA-IOS-03 Stage 0 (PWA on a real iPhone) can run at any time; it is user-gated.
2. The `handheld` mode may land on the current `console/linux` runtime before or alongside the
   GA-POCKET-01 split, so the most concrete request (Linux ARM) is not gated on a 1462-line
   refactor. Then GA-BORDER-02's `full` layout and GA-BORDER-04: `--border handheld` for
   PortMaster. GA-BORDER-04's settings-overlay entry waits for GA-POCKET-06.
3. GA-BORDER-03 and GA-BORDER-05: full-mode input and the parity tests.
4. GA-POCKET-02 (transport and paths), GA-POCKET-13 (SDL2 sourcing), then GA-POCKET-06
   (overlays and lifecycle, which iOS needs).
5. GA-POCKET-05 (Linux x64 desktop, verifiable locally), then GA-POCKET-03 (Windows) and
   GA-POCKET-04 (macOS, verifiable only in CI).
6. GA-IOS-03 Stage 1, the native app (CI simulator build), then Stage 2, TestFlight (user-gated
   signing).
7. Keystone performance, in parallel: GA-PERF-05 (interpreter rewrite) and GA-PERF-06 (cart
   passes).

**Correctness track (P0), independent and mostly S/M:** GA-LANG-01 first (small, self-contained,
verifiable locally on x64 and ARM64 QEMU), then GA-TOOL-12, GA-SAFE-02 (const fold), GA-SAFE-01
(`const` aggregates) and GA-SAFE-03. Then the P1 pair GA-LANG-02 (before the GA-IOS-02 parity gate
and before any cross-backend goldens are frozen) and GA-SAFE-04 with GA-DOCS-01.

**Next P1 wave:**
- merge the two in-flight branches;
- GA-CI-01;
- the ease-of-use quick wins: GA-LANG-07 (missing-variant diagnostic), GA-LANG-03/04/05/06 and
  GA-TOOL-01;
- GA-DIAG-01/02/03;
- GA-COMP-01/02 (pass bugs, P1), then GA-COMP-03 → GA-COMP-04;
- GA-PERF-01/02.

### 6.3 Top 15

The order matches TODO.md: the user-requested items first, in dependency order (the iOS
foundation runs in parallel with items 1-3), then P0, then P1.

1. **GA-POCKET-01/02** the shared native Pocket frontend, with portable transport and paths
   (U; every native platform and the native border build on it).
2. **GA-BORDER-01–05** the virtual console border: one shared spec, the `handheld` mode (the
   `full` shell cropped above the button panel; default on Linux ARM handhelds) and the `full`
   mode (button section; touch and desktop), on web and native (U).
3. **GA-IOS-01/02** the iOS no-JIT build mode and the interpreter host backend, with a
   lang-suite parity gate and a build-level no-JIT proof (U; the keystone; parallel with 1-2).
4. **GA-POCKET-05/06/13, GA-POCKET-03, GA-POCKET-04** Linux desktop, Windows and macOS Pocket,
   with native UX parity (U).
5. **GA-IOS-03** Ember Pocket for iOS, staged. Stage 0 (the PWA on a real device) can start now
   (U).
6. **GA-LANG-01** `throw` skips `defer` on every native backend (P0; spec change).
7. **GA-TOOL-12** `ember test` reports false greens (P0).
8. **GA-SAFE-02** global const-aggregate initializers start at zero (P0; spec change).
9. **GA-SAFE-01** `const` aggregates can be mutated (P0; spec change).
10. **GA-SAFE-03** extension-store quotas, an OOM trap and generation-tagged handles (P0).
11. **GA-LANG-02** float→int `as` diverges between x64 and ARM64/the interpreter (P1; before the
    GA-IOS-02 parity gate).
12. **GA-SAFE-04** permission split, plus the GA-DOCS-01 first-run fix (P1).
13. **GA-COMP-01/02** the `ssa` VReg and `forward,copyprop,sccp` guard pass failures (P1; they
    gate `-O2`).
14. **GA-CI-01** a CI job that executes JIT-compiled code on Linux x64, with executing
    sanitizers (P1).
15. **Ease-of-use quick wins and runtime efficiency** (P1): GA-LANG-07 missing-variant
    diagnostic, GA-LANG-03/04/05/06, GA-TOOL-01; GA-PERF-05/06 and GA-PERF-01/02.

---

## 7. Compatibility notes ("keep current features")

| Item | Behaviour change | Migration / opt-in |
|---|---|---|
| GA-SAFE-01 deep const | Writes through `const` aggregates are diagnosed (spec change to §11.5) | In-tree sweep first; warning with `--strict-const` during it, then error by default |
| GA-SAFE-10 non-`mut` `let` aggregates | Would diagnose writes through immutable `let` aggregates | Not queued: needs a user decision; measure in-tree hits and ship an automated `let` -> `let mut` fix before any warning |
| GA-SAFE-02 globals | Const aggregates fold correctly (a specified-behaviour change; TYPE_SYSTEM §11.5 and §12 edited); non-foldable initializers are diagnosed | Warning by default (error under `--strict-globals`) until `tests/`, `console/carts/` and `examples/` are audited and the user approves; later, real `__init_globals` |
| GA-SAFE-04 permissions | `--allow-io` no longer grants native code | `--ffi` keeps its full meaning; add `--allow-native-code`; one-release deprecation warning when a script reaches a native-code native under `--allow-io`, then the hard cut; embedders unchanged |
| GA-LANG-02 float→int | x64 out-of-range results change from INT_MIN (or 0 for narrow targets) to saturating | TYPE_SYSTEM:209-213 already calls out-of-range casts implementation-defined; replace that text; ARM64 saturated, the interpreter only partly (`1e30 as i64` gave -1): all now saturate at the target width (DONE on fix/p0-correctness-batch-2) |
| GA-COMP-04 `-O1` default | Default runs get passes | Only after rollback (GA-COMP-03) lands; `-O0` restores today's behaviour; obfuscation profiles and `--passes` unchanged |
| GA-PERF-07 metering | Unit counts and trap points move | Re-baseline the unit goldens in one commit (frame hashes unchanged); note it in the console guide |
| GA-PERF-06 cart passes | None for budgets (units identical) | Versioned pipeline recorded in cart metadata |
| GA-DIAG-06 annotations | Unknown annotations flagged | Warning first, error later; hosts register custom tags |
| GA-EMBED-01 secure default | `CodeGenCtx{}` gains guards | Low-level API stays; explicit `trusted_unchecked()` opt-out; deprecation window |
| GA-DIAG-05 unreachable code | Becomes a warning, not an error | Strictly more permissive; `--strict` keeps the error |
| GA-LANG-01 defer on throw | Defers now run on throw | Changes CODEGEN_SPEC §13 (:737 says no exception unwinding); matches the self-hosted compiler; runtime traps still bypass defers; no opt-out is planned |

No item removes a feature, a pass, a profile, a CLI family or a platform.

---

## 8. Not proposing

- **Classes, inheritance, vtables, interfaces, mixins, templates/monomorphization, user generics:**
  hard non-goals (`ROADMAP.md` "What will never be added"). GA-LANG-13 (payload enums) is the
  C-style answer the non-goal text itself names. GA-LANG-14 (typed built-in containers) goes
  ahead only if the user confirms its spelling does not cross the templates line.
- **`goto` and a preprocessor:** non-goals.
- **Method-call syntax** (`s.len()`, `s.push(x)`): not proposed. `.len` is a pseudo-field like
  the one the self-hosted compiler already accepts. Container operations stay free builtins.
- **A switch-fallthrough lint and a `fallthrough;` statement** (proposed by two analysts):
  **refuted**. Implicit fallthrough is already a compile error natively (`p01`). Only the docs
  are wrong (GA-DOCS-02), and the self-hosted divergence is GA-LANG-09.
- **"DivOverflowCheck is a no-op on ARM64 and the interpreter":** **refuted**. Both have inline
  guards. Only the narrow-width and trap-reason semantics remain (GA-SAFE-05).
- **B-F8 (typed-enum arrays):** no longer reproduces. Close it instead of fixing it.
- **Loadable pass plugins (`--pass-plugin x.so`):** contradicts the recorded decision in
  `PASS_SYSTEM_DESIGN.md:336` ("No pass plugins"). Not proposed. Pass customization stays
  host-linked, with better tooling (GA-COMP-07). Revisit only on an explicit user request.
- **Tuples, multiple return values, named arguments:** low value; structs cover them.
- **In-context multithreaded execution** (two threads on one `context_t`): an existing non-goal
  (Tier 4).
- **Memory-aware LICM:** deferred by the in-flight branch for lack of benchmark evidence.
- **JIT in App Store iOS builds:** not possible under Apple policy. Dev-only (GA-IOS-05b).
- **Making the interpreter the default on desktop:** no. The JIT stays the default wherever it
  is allowed, and the interpreter is opt-in or forced only by the platform.
- **A third, user-selectable "bare" border mode:** the user asked for two modes. A bare screen
  is only an automatic fallback.
- **Switching the native console to SDL3 now:** PortMaster firmware ships SDL2. Shape the loop
  for SDL3 and move only when iOS or Android needs it.
- **Bit-exact web-vs-native audio:** perceptual parity only. Native-vs-native is hashed
  (GA-POCKET-07).
- **Turning the obfuscation profiles into speed profiles:** profiles keep their meaning; `-O`
  levels are separate (GA-COMP-04).
- **Removing the Win64 tree-walker now:** only once `-O1` parity is shown (GA-COMP-04).
- **A lint for polling atomics without join:** marginal. A docs page covers it (GA-SAFE-08).

---

## 9. In-flight work (not gaps) and open questions

**In flight:**
- `feat/linux-arm64-jit` (worktree `ember-lang-arm64`, committed, not merged): the Linux
  AArch64 JIT host, QEMU-validated with CTest 204/204 and lang 649/649. Follow-ups are in
  GA-PLAT-02 and ROADMAP §A4. Known environment caveat: `qemu-aarch64 -L /usr/aarch64-linux-gnu`
  alone hangs; the branch's scripts fix it.
- `feat/thinir-loop-opts-linux-bench` (main checkout, in progress):
  - the Linux port of `bench_codegen_paths` and `--dump-ir`;
  - the LICM `&&`/`||`/ternary miscompile fix;
  - the LSR compile fix;
  - the x64 DivOverflowCheck stale-`rcx` fix;
  - iv%2^k → and;
  - LICM chaining;
  - VReg-IV slice bounds-elim.

  Follow-ups are GA-PERF-01/02. GA-COMP-01/02 are pre-existing and unfixed on this branch.
- PR #34 (market deep links, stars, remix), and the kart-racer and fighter carts in
  `console/carts`.

**Questions for the user:**
1. Is Android in scope (GA-POCKET-12)?
2. On a landscape phone, should the `full` border lock to portrait in v1, or arrange the panel
   beside the screen (GA-BORDER-02)?
3. Typed built-in containers: is a built-in spelling acceptable under the templates non-goal
   (GA-LANG-14)? **Answered 2026-12-17: yes, "improve maps and arrays".** A design note with
   spelling options comes first. **Spelling answered 2026-12-17: A1** (`T[..N]`, `T[..]`, `map[K]V`). ROADMAP "2026-12 review" §G records this and the user's other
   2026-12-17 decisions: division, debug mode, float→int, and debug-only trap locations.
4. Are the compatibility changes in §7 acceptable, especially deep const, globals that cannot
   be folded becoming errors, and `-O1` as the default?
5. For the iOS Market: if App Review rejects downloadable carts, is "built-in plus signed
   official carts only" an acceptable fallback (GA-IOS-03)?
6. `handheld` border trade-off (GA-BORDER-02): on a 640x480 R36S at 3x only about 24 px remain
   above and below the screen. Keep 3x and clip the real shell's top art (the default here), or
   drop to 2x so the full top shell shows, or use a separately designed thin bezel at 3x?
7. Should non-`mut` `let` aggregates become deep-immutable at all (GA-SAFE-10)? Up to 186
   in-tree declarations could be affected.
