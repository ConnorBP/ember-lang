# Ember Lang — Code Audit (2026-12-27)

**Date:** 2026-12-27
**Repository HEAD:** `4a4d1627` (`Merge pull request #148 from ConnorBP/perf/faster-start`)
**Default branch:** `master` (no `main` branch exists on `origin`)
**Scope:** Read-only audit across all five major subsystems:
1. Compiler, ThinIR, JIT (x86-64 & ARM64), interpreter, and WASM backend (`src/`)
2. Console core, runtime, ABI, music mix S3–S5, voxel/shader engines, market & leaderboards (`console/core/`)
3. Native host, audio scheduler, DSP, AOT filters, and audio extension (`console/native/`, `examples/filter_plugin/aot/`, `extensions/audio/`)
4. Web console, AudioWorklet, IDE, and Pages API endpoints (`web/console/`, `functions/`)
5. CI workflows, `CMakeLists.txt`, tooling, and repository hygiene (`.github/workflows/`, `CMakeLists.txt`, `tools/`, `scripts/`)

No source files were modified during this audit. All findings are verified directly against HEAD `4a4d1627` with exact repo-relative paths and line numbers.

---

## Executive Summary

| Severity | Count | Key Themes |
|---|---:|---|
| **CRITICAL** | 0 | No critical RCE, auth bypass, or sandbox escape found |
| **HIGH** | **13** | Heap under-read in `vox_draw`, `ec_reset()` stale `ListStore`, safety-cut audio drops, `bus_glue` first-kick swallow, `clear_voices()` stale DSP state, `EmberLane` swallowing params during idle, `kickTrig` reset bug, IDB deadlock/misclassification, CI workflow script injection, handheld `eval` of `ember.conf`, unpinned `pluginval` downloads |
| **MEDIUM** | **20** | `g_fillers` dangling pointer on throw, `interp_side_of` race/key collision, `InterpCtx` arena leak on OOM, K1 check skipped on keyed/cross-module handles, `.market_meta.json` naive match, `playLead()` dropping reverb send, `EmberReverb`/`EmberGlue` missing `onprocessorerror` and mid-quantum `a-rate` handling, `reboot()` missing `blobBind`, `RegionStore` A/B race, `Object.prototype` keys in `[[route]].js`, `ec_sun_ms` missing from `EC_EXPORTS`, sanitizer/fuzzer `-O3 -DNDEBUG`, path traversal in release packagers, `SDL_WINDOWEVENT_FOCUS_LOST` stuck axes, `NaN`/unvalidated `load_state()` in DSP scripts, `Compressor` idle skip defeat |
| **LOW / NOTE** | 40+ | Hardening, cleanup traps, stale comments, minor edge cases, committed `.epsav` / local path cleanup |

### Priority Fix Order (Suggested)
1. **Correctness / Memory safety:** `H1` (`vox_draw` under-read), `H2` (`ec_reset()` `ListStore`), `M1` (`g_fillers` RAII), `M3` (`InterpCtx` arena RAII).
2. **CI / Security:** `H11` (`release.yml` script injection), `H12` (`ember.conf` `eval`), `H13` (unpinned `pluginval`), `M15` (`Object.prototype` keys & unbounded install slug growth), `M17` (release packager path validation), `M18` (sanitizer/fuzzer `-O3 -DNDEBUG`).
3. **Audio & Music Mix S3–S5 regressions:** `H3`–`H9` (safety-cut crossfade drop, reverb/glue pop, first kick swallowed, `clear_voices()` reset, `bus_glue` idle freeze, `EmberLane` idle param swallow, `kickTrig` reset), `M11`–`M13` (`EmberGlue` `onprocessorerror`, `playLead()` reverb send, mid-quantum `a-rate`).
4. **Web persistence / Save safety:** `H10` (IDB close/versionchange & damaged misclassification), `M14` (`reboot()` `blobBind`), `M16` (`RegionStore` A/B race).

---

## HIGH Findings

### H1. Heap buffer under-read in `vox_draw` on shaped block boundary (repaired 2026-12-27: the place in front of the face is checked against the world before its light is read; test vox_draw_edge, with a control. The GPU twin and the body code already check their bounds)
- **Where:** `console/core/console_vox.cpp:1025-1033` (also `console/core/console_vox_internal.hpp:18-21`)
- **Mechanism:** When the camera sits inside a box-shaped block (`eye_boxes == true`, `here == true` at line 886) exactly on its lower face (`ex == 0`, `ey == 0`, or `ez == 0`, permitted by `clampi(S.cx, 0, ...)` at line 804) looking inward along `+x`/`+y`/`+z`, `ray_boxes` hits the outer face at `in == 0` with `inner = false` and `face` in `{0, 2, 4}` (`sgn* == +1`). Line 1025 computes `pi` outside the world, and line 1031 dereferences `cell_lb(pi)` *before* line 1033's bounds check:
  ```cpp
  else if (B.open || Wr) pi = Wr ? widx(face < 2 ? xx - sgnx : xx, (face == 2 || face == 3) ? yy - sgny : yy, face >= 4 ? zz - sgnz : zz)
                                 : idx - (face < 2 ? idxx : face < 4 ? idy : idxz);
  ...
  if (textured && near && is_air(cell_lb(pi))) {
      const int64_t fx_ = face < 2 && !inner ? xx - sgnx : xx, ...;
      if ((Wr || (fx_ >= 1 && fx_ <= sxm - 2 && fz_ >= 1 && fz_ <= szm - 2)) && fy_ >= 1 && fy_ <= sym - 2) {
  ```
  - Bounded world (`Wr == false`): reads `S.cells[-strideX]`, `S.cells[-strideZ]`, or `S.cells[-1]` (and `S.xl[...]`).
  - Endless world (`Wr == true`): `widx` wraps `x`/`z` with `& 255` but does not clamp `y`, so `ey == 0, y == 0, sgny == +1` reads `y = -1` (`S.cells[-1]` at column `(0, 0)`).
- **Fix:** Compute `fx_`, `fy_`, `fz_` first and check `0 <= fx_ < sxm && 0 <= fy_ < sym && 0 <= fz_ < szm` (and `0 <= fy_ < sym` for `Wr`) before computing `pi` or calling `cell_lb(pi)`.

### H2. `ec_reset()` overwrites list/map globals without resetting `Module::lists` (`ListStore`) (not confirmed: the store reads an all-zero pair in the globals as a host reset, makes the list empty again and zeroes what it grows into; the old block is reused, not charged twice. console_headless section 8 now grows a list after ec_reset and reads zeroes)
- **Where:** `console/core/console_runtime.cpp:1183-1200` (vs creation at `514-521`)
- **Mechanism:** `runtime_reset()` copies `m.initial_image` back into `m.gb_store` (zeroing growable list/map `{ptr, len}` headers), then calls `start_module(true)` without rebuilding `m.lists`:
  ```cpp
  if (m.initial_image.size() == m.gb_store.size() && !m.gb_store.empty())
      std::memcpy(m.gb_store.data(), m.initial_image.data(), m.gb_store.size());
  R.diag = m.warn_text;
  const int rc = start_module(true);
  ```
  `ListStore` retains pre-reset `pl.blk`/`pl.kblk`/`pl.table`/`pl.bblk`/`pl.len`/`pl.cap` and quota. After `ec_reset()`, reading a list length sees `0` from `gb_store`, while `push`/`insert`/`map_put` reads stale `pl->len` and `publish(*pl)` resurrects pre-reset pointers and contents (also holding quota until reload).
- **Fix:** When `m.lists` is non-null in `runtime_reset()`, rebuild `m.lists` and `m.list_quota` from `list_places(m.prog, m.gb.offsets, m.layouts)` against `m.gb_store` (matching lines 514-521).

### H3. Safety-cut crossfade silences filtered lanes mid-block (`fl == 0` drop) (repaired 2026-12-28: the lane's voices play dry after the fade of their chunk; console/tests/mix_fix_test.hpp)
- **Where:** `console/native/pocket_audio.hpp:784-796`
- **Mechanism:** When `cut_` trips (`fade_left_ = kFadeFrames = 256`) on a 512-sample chunk, `to_bus` stays `true` (line 713), so filtered lane voices sit in `bus_[l]` and not `music_bus_`. For `i = 0..255`, `wet_` crossfades to `bus_`. For `i = 256..511`, `fl == 0`, so `else if (fl > 0)` is false and **neither `wet_[l][i]` nor `bus_[l][i]` is added** — hard-dropping filtered lane audio to `0.0` for the rest of the chunk.
- **Fix:** Add `else mb += bus_[l][i];` at line 792.

### H4. Hard pop/drop on reverb and `bus_glue` during safety cut; stale `glue_ringing_` (repaired 2026-12-28: reverb tail and glued sum give way over the same 256-frame fade, `glue_ringing_` cleared; mix_fix_test.hpp)
- **Where:** `console/native/pocket_audio.hpp:799-825`
- **Mechanism:**
  1. During the fade chunk (`cut_ == true`, `fade_left_ = 256 > 0`), line 801 still calls `hook_->reverb_process(...)` (spending the CPU that tripped the cut), then line 813 (`if (!cut_)`) discards `rev_out_` with zero crossfade.
  2. `want_glue` (line 820) does not check `!cut_`, so `glue_process` runs during the fade chunk and cuts off abruptly on the next chunk (`to_bus == false`) with no crossfade.
  3. When `!to_bus`, `ringing_[l]` and `rev_ringing_` are cleared, but **`glue_ringing_` is never cleared**.
- **Fix:** Crossfade `rev_out_` and dry vs glued `music_bus_` across `fl` (or skip reverb immediately once cut), and clear `glue_ringing_ = false; glue_idle_ = 0;` when `!to_bus`.

### H5. `bus_glue.ember` swallows the very first kick hit (`bg_init` sets `bg_st[4] = bg_tgt[9]`) (repaired 2026-12-28: bg_st[4] starts at 0 and a reset after the cut re-arm primes the counter without a duck; pocket_filters_test.cpp, filter_mix_worklet_test.cjs; web/console/filter_modules.js regenerated)
- **Where:** `examples/filters/bus_glue.ember:119-134` (called via `console/native/pocket_audio.hpp:413-418, 820-824` and `console/native/pocket_filters.cpp:257`)
- **Mechanism:** On the first kick hit (`0 -> 1`), `glue_process(..., kick_trig = 1)` runs for the first time. Inside `bus_glue.ember`:
  ```ember
  if (bg_init == 0.0) {
      ...
      bg_reset_state();
      bg_st[4] = bg_tgt[9];   // sets prev = 1.0!
      bg_init = 1.0;
  }
  let trig_now: f64 = bg_tgt[9];
  if (trig_now != bg_st[4]) { // 1.0 != 1.0 -> false!
  ```
  The very first kick trigger is silently dropped.
- **Fix:** Initialize `bg_st[4] = 0.0` (matching `@param(9, "KickTrig", 0.0, 8388608.0, 0.0, "")`), or prime `bus_glue` at `kick_trig = 0`.

### H6. `clear_voices()` never resets `LaneHook` DSP instances or `comp_` (repaired 2026-12-28: LaneHook::reset(), EmberLaneFilters::reset(), comp_.init and load_ewma_ in clear_voices (and on mute); mix_fix_test.hpp, pocket_filters_test.cpp)
- **Where:** `console/native/pocket_audio.hpp:204-220` (`LaneHook` at lines 60-81; `console/native/pocket_filters.hpp`)
- **Mechanism:** On cart switch/restart, `clear_voices()` resets voices, `mix_`, `ringing_`, `rev_ringing_`, `glue_ringing_`, and `last_kick_trig_ = 0`, **but**:
  1. `LaneHook` has no `reset()` method, so `EmberLaneFilters` keeps the previous cart's reverb delay rings (~88 KiB), lane filter states, and `bus_glue` envelopes. The next cart blasts stale reverb tail on its first send.
  2. `bus_glue`'s `bg_st[4]` keeps the prior cart's `KickTrig` (e.g. `1.0`), swallowing the next cart's first kick.
  3. `comp_` (6 ms predelay) and `load_ewma_` are not reset, so prior load/audio bleeds across carts.
- **Fix:** Add `virtual void reset() {}` to `LaneHook`, implement it in `EmberLaneFilters` (`Instance::reset()` + clear `lane[l].init`/`trig`), call `hook_->reset()` from `clear_voices()`, and reset `comp_.init(float(sr_))` and `load_ewma_ = 0.0`.

### H7. `bus_glue` idles out on zero input, freezing mid-release duck/compressor state (repaired 2026-12-28: native glue runs until 5 time constants of the slower envelope, the page's glue and its bypass likewise; mix_fix_test.hpp, filter_mix_worklet_test.cjs)
- **Where:** `console/native/pocket_audio.hpp:828-837`
- **Mechanism:** When `!any_music`, `mix_lanes` checks output peak `pk < 1e-5f` for 100 ms. Because `bus_glue` is purely multiplicative, silence in gives `0.0` out immediately even while `duck_env` (up to 500 ms release) or compressor `Release` (up to 600 ms) is active. After 100 ms of silence, `glue_ringing_` turns `false` and **freezes `bg_st[0..3]` and `bg_st[7]`** until the next note arrives seconds later.
- **Fix:** Keep `glue_ringing_` active for at least `max(duck_rel_ms, glue_release_ms)` of silence (or reset `bus_glue` state when idling out).

### H8. `EmberLane.process()` swallows parameter changes & retriggers during silent idle (repaired 2026-12-28: the idle path no longer records the values as seen; filter_mix_worklet_test.cjs)
- **Where:** `web/console/filter_worklet.js:105-110`
- **Mechanism:**
  ```js
  if (zero && this.silent >= this.rate / 10) {
    out.fill(0);
    for (var k = 0; k < arrs.length; k++) this.last[k] = arrs[k][arrs[k].length - 1];
    this.have = true;
    return true;
  }
  ```
  New `AudioParam` values (`type`, `cut`, `res`, `env`, `dec`, `drive`, `key`, `note`, `trig`) arriving while silent ≥ 100 ms are recorded into `this.last` with `this.have = true` *without* calling `this.apply(vals)`. When audio resumes on the next quantum with those same values, `changed` is `false` — leaving the lane on stale filter settings and dropping the envelope retrigger.
- **Fix:** Stop overwriting `this.last`/`this.have` in the idle fast path, or call `this.apply(vals)` and reset `this.silent = 0` when `trig`/`type` changes.

### H9. `kickTrig` is not reset when mix/ducking turns off (drops first kick on next tune) (repaired 2026-12-28: the counter follows the console's, 0 included, on the page and in the native scheduler, and the bypassed glue is taught the counter; a counter that goes back to 0 is learned by `bus_glue` without a duck, and the native glue is reset when its tune's glue and ducking go off and taught every counter that is no kick before its next block; natively and on the page a step up from 0 is a kick only in a tick that queued a kick record (the console sends 0 while a section has no ducking), a step from one counter above 0 to the next always is, and a kick record with the counter unmoved (the next tune started in the tick of its first kick) is one too; audio_mix_fix_test.cjs, filter_mix_worklet_test.cjs, mix_fix_test.hpp, pocket_filters_test.cpp)
- **Where:** `web/console/audio.js:187-208, 463-466` and `web/console/filter_worklet.js:288-291`
- **Mechanism:** `console/core/console_music.inc:598` resets `m.kick_trig = 0` on tune stop, incrementing to `1` on the next kick. When `scheduleMix([-1, ..., 0, ...], t)` turns mix off (`audio.js:464`), `lastKickTrig` is not reset to `0`, and `EmberGlue.process()` bypasses before clearing `bg_st[4]` when `duckAmt <= 0`. If the prior tune stopped at a matching counter (e.g. `1`), the next tune's first kick is ignored.
- **Fix:** When `mix[11] <= 0`, reset `lastKickTrig = 0` and schedule `kickTrig` to `0` in `audio.js`; reset `this.lastKick = 0` / pass `p[9] = 0` (or clear `bg_st[4]`) in `EmberGlue.process()`.

### H10. IndexedDB connection loss permanently deadlocks blob saves & misclassifies read errors as `damaged` (repaired 2026-12-27: connection dropped on close/versionchange and reopened once on InvalidStateError, a failed read is retried and never reported as damaged, a slot with a copy that could not be read is read again at the first save and written only when the store holds what the game was given (nothing, or the world it loaded), else the save is refused and the game shows NOT SAVED; the region store's key list and erase retry once on a new connection; console/tests/blob_idb_test.cjs; a slot with one copy that never reads again is written over that copy)
- **Where:** `web/console/app.js:450-461, 478-485`
- **Mechanism:** `blobOpen()` sets `blobDb = r.result` with no `onversionchange` or `onclose` listener. After browser connection close or tab `versionchange`, every `db.transaction()` throws `InvalidStateError` until page reload. Meanwhile, `blobReadSlot()` sets `any = ... || !ra.ok || !rb.ok` and returns `damaged: !best && any`, causing `blobBind()` (line 507) to mark healthy slots as core state `4` (`damaged`).
- **Fix:** Attach `db.onversionchange = () => { db.close(); blobDb = null; }` and `db.onclose = () => { blobDb = null; }`; distinguish `failed = !ra.ok || !rb.ok` from `damaged` (matching `web/console/region_store.js:90-101`).

### H11. Direct shell interpolation of `workflow_dispatch` inputs in `release.yml` (repaired 2026-12-27: inputs go through env; the version label is resolved and checked by tools/ci/resolve_version.sh, the market URL checked in the step, the handheld job uses the resolved label; tools/ci/test_resolve_version.sh, run in the ci-coverage job. No other workflow has the pattern.)
- **Where:** `.github/workflows/release.yml:47, 123, 167, 198, 243` (also note `:290` uses `${GITHUB_REF_NAME}` instead of `inputs.version`)
- **Mechanism:** `echo "version=${{ inputs.version || 'dev' }}" >> "$GITHUB_OUTPUT"` and `--market-url "${{ inputs.market_url || 'https://ember.segfault.site/api/v1' }}"` interpolate inputs directly into shell scripts (`fuzz-nightly.yml:45-48, 84-87` already uses safe `env:` indirection).
- **Fix:** Pass `inputs.version` and `inputs.market_url` via `env:`, double-quote them, validate `version` against `^[A-Za-z0-9._-]+$`, and use the resolved version at line 290.

### H12. Arbitrary `eval` of `ember.conf` in handheld launchers (repaired 2026-12-27: both launchers read the file line by line, only NAME=value with a known name counts, the value is text; tests: tools/ans13/test_launcher.sh section 9c and tools/arkos/test_arkos.sh, each fails with the old launcher)
- **Where:** `tools/ans13/Ember Pocket.sh:65` and `tools/arkos/Ember Pocket.sh:49`
- **Mechanism:** Both scripts only strip `\r` and a UTF-8 BOM before executing `eval "$CONF_CLEAN"` / `. "$GAMEDIR/ember.conf"` / `eval "$CONF"`, allowing arbitrary shell execution from a user-editable config file on devices where launchers may run privileged.
- **Fix:** Parse `KEY=VALUE` line-by-line against an explicit allowlist of supported `EMBER_*` variables instead of `eval` or `.`.

### H13. Unpinned, unverified `pluginval` binary downloads executed in CI (repaired 2026-12-27: pluginval pinned to v1.0.4 (what "latest" was) with the SHA-256 checked before it is unpacked; tools/ci/check_action_pins.py now also refuses "releases/latest" downloads and event inputs inside run: text, with a self-test. The other downloads (emsdk, Debian packages, handheld runtime) were already pinned or checked.)
- **Where:** `.github/workflows/filter-plugin.yml:110` (Windows) and `:225` (macOS)
- **Mechanism:** Downloads `https://github.com/Tracktion/pluginval/releases/latest/download/pluginval_{Windows,macOS}.zip` and executes immediately with no version pin and no SHA-256 check (`continue-on-error: true` does not prevent compromised assets from executing on runners).
- **Fix:** Pin an exact release tag URL and verify its SHA-256 checksum before unzipping/executing.

---

## MEDIUM Findings

### M1. Dangling global pointer `g_fillers` on exception in `shader_prepare` (repaired 2026-12-27: a scope object clears it on every way out, and it is now per thread; test shader_depth, with a grid filler cart that makes the shader pass throw)
- **Where:** `console/core/console_shader.cpp:264-267` (global at `console/core/shader_prep.cpp:174`, read at `389-392`)
- **Mechanism:** If `shader_language_prepass` throws (`std::bad_alloc` or `DepthLimitExceeded`), `shader_set_fillers(nullptr)` is skipped, leaving `g_fillers` pointing at the destroyed stack variable `fillers` (use-after-free on next load). Also unsynchronized if called concurrently.
- **Fix:** Use an RAII scope guard (or pass `&fillers` directly as a parameter).

### M2. Unsynchronized `mutable` cache & collision-prone fingerprint in `interp_side_of` (repaired 2026-12-27: building the tables is under a lock and readers take an atomic pointer, replaced tables are kept until the function goes; the fingerprint also holds each block's last instruction and terminator, and `invalidate_interp_side()` is for an edit in place: the pass manager calls it after every pass that changed the function; test interp_side_table)
- **Where:** `src/thin_interp.cpp:359-394`
- **Mechanism:** `f.interp_side.p` is a non-atomic `std::shared_ptr` mutated through `const ThinFunction&` (data race if ever shared concurrently), and the cache key checks only `blocks.size() + gc_ptr_frame_offs.size() + sum(instrs.size())` and `frame_size`. Any in-place edit preserving counts silently reuses stale `entry_has_budget_check`, `gc_map`, `nv`, or `entry_cost`.
- **Fix:** Use atomic `shared_ptr` load/store (or `std::once_flag`/mutex) and either enforce immutability or bump a mutation generation counter.

### M3. `InterpCtx` constructor leaks `t_interp_arena` on `std::bad_alloc` (repaired 2026-12-27: the constructor gives the arena back when an allocation throws; test interp_side_table, with an allocation that fails)
- **Where:** `src/thin_interp.cpp:455-469` (reclaim at `174`, top-level catch at `2624`)
- **Mechanism:** Lines 458-461 allocate from `t_interp_arena` inside the constructor body *after* recording `arena_mark`. If `alloc_zero` throws `std::bad_alloc`, `~InterpCtx()` never runs, permanently leaking that frame/chunk and disabling extra-chunk reclamation on that thread.
- **Fix:** Use an RAII `ArenaScope` member declared before the allocations, or wrap lines 456-464 in `try { ... } catch (...) { t_interp_arena.rewind(arena_mark); throw; }`.

### M4. K1 indirect-call layout check skipped on keyed and cross-module handle paths (repaired 2026-12-27: the x86-64 and ARM64 emitters refuse the compile when the layout table was asked for and the call mode cannot check it; test x86ir_emit_repair [M4], which also emits for ARM64: one refusal and two controls)
- **Where:** `src/thin_emit.cpp:2697-2702`, `src/thin_emit_arm64.cpp:5499-5525`
- **Mechanism:** On x86-64, keyed same-module and unkeyed cross-module indirect calls return before the K1 layout check (`2721-2737`). On ARM64, cross-module handles (bit 63 set) branch directly to `cross:` (`5539`), bypassing the layout check (`5506-5525`). (Console builds do not use these modes; other hosts do not get K1 enforcement on those paths.)
- **Fix:** Propagate layout-ID tables into cross-module handle records and keyed dispatch resolvers, or fail closed when `fn_layouts` is requested with those modes.

### M5. Naive substring matching in `.market_meta.json` parser (repaired 2026-12-27: a small walker reads the record of a slug only as a key of the top-level object and its members only as keys of that record; test console_bootloader, a record made of another game's text)
- **Where:** `console/core/console_catalog.cpp:202-241`
- **Mechanism:** `json.find("\"" + slug + "\"")` matches unanchored substrings inside JSON values or nested keys, potentially reading the wrong entry's `version_code`, `market_record`, or `market_official` flag.
- **Fix:** Use a minimal JSON depth-1 object walker matching `"<slug>"` strictly as a key followed by `:`.

### M6. `start_lead()` ignores `dry_wave`/`dry_peak` fallback when `join_lane()` fails (repaired 2026-12-28: same fallback as start_voice; mix_fix_test.hpp)
- **Where:** `console/native/pocket_audio.hpp:564-576` (compare `start_voice()` lines `508-519`)
- **Mechanism:** `HOLD`/`SLIDE` notes that cannot join their lane (e.g., handheld `max_lanes_ == 1`, dead filter, or safety cut) ignore `p.dry_wave`/`p.dry_peak` and play the unfiltered wave at `p.peak`.
- **Fix:** Apply the same fallback logic as `start_voice()`.

### M7. Safety cut re-arm ignores active music/pad voices using reverb or glue (repaired 2026-12-28: music and pad voices hold the cut while the mix is on, the hook is reset before it lifts; mix_fix_test.hpp)
- **Where:** `console/native/pocket_audio.hpp:381-385`
- **Mechanism:** After 6 s (`kRearmSeconds`), `cut_` lifts as soon as no voice has `voices_[v].lane > 0`, even while unfiltered music or `pad_voices_` are actively sounding with `rev_on_`/`glue_on_`/`duck_on_`, snapping DSP back on mid-note with stale state.
- **Fix:** Check active music/pad voices when `rev_on_ || glue_on_ || duck_on_`, and reset `hook_` before clearing `cut_`.

### M8. `mix()` defeats `Compressor` idle skip whenever reverb is enabled (repaired 2026-12-28: rev_on_ gated by any voice; mix_fix_test.hpp)
- **Where:** `console/native/pocket_audio.hpp:852`
- **Mechanism:** `rev_on_` is not gated by `any`, so once a tune enables reverb and goes silent, every callback enters `mix_lanes()` and runs `comp_.process(0.0f)` sample-by-sample forever.
- **Fix:** Gate `rev_on_` on `any`: `(rev_ringing_ || (rev_on_ && any) || ...)`.

### M9. `AudioScheduler` takes `std::mutex mtx_` on the real-time audio thread (repaired 2026-12-28: the callback tries the lock for at most 200 us and then plays a silent block with the state kept (the clock catches up, lock_misses() counts); the trip figures are one snapshot; a thread holding the lock is in mix_fix_test.hpp, thread sanitizer run clean. Not done: a lock-free hand-over of queue() (larger change))
- **Where:** `console/native/pocket_audio.hpp:338` (and `console/native/pocket_sdl.cpp:311-318`)
- **Mechanism:** `render()` holds `mtx_` across all DSP processing and clock calls; `queue_events()` acquires `mtx_` in `queue()` plus up to 4 more times for trip diagnostics. Main-thread preemption can stall audio callbacks.
- **Fix:** Return/read trip diagnostics via atomics or one snapshot struct, and consider moving `queue()`/`render()` handoff to a lock-free SPSC ring buffer.

### M10. `reverb_room.ember` and `bus_glue.ember`: `NaN` parameters poison state; `load_state()` unvalidated (repaired 2026-12-28: clamp helpers and parameter reads are NaN-safe, load_state checks and clamps; filter_mix_worklet_test.cjs)
- **Where:** `examples/filters/reverb_room.ember:48-52, 158-171, 331-346, 397-407`; `examples/filters/bus_glue.ember:47-51, 129, 170-179, 281-289, 353-361`
- **Mechanism:** `rv_clamp`/`bg_clamp` pass `NaN` through (`v < lo` and `v > hi` are both false), permanently poisoning `rv_sm[]`/`bg_sm[]`; `reverb_room` does not sanitize final `gout`/`mix`/`dry_g` outputs; `NaN != NaN` re-triggers `KickTrig` every block in `bus_glue`; neither `load_state()` validates finite/range-clamped values (`Ratio <= 0` or `DuckRel == 0` divides by zero). *(Console `EmberLaneFilters` clamps all inputs; affects standalone/VST3 or direct callers.)*
- **Fix:** Check `!(v >= lo)` (return `lo`) in clamp helpers, sanitize final outputs, and validate/clamp in both `load_state()` functions.

### M11. `EmberReverb` and `EmberGlue` have no `onprocessorerror` handler (repaired 2026-12-28: a dead reverb or glue is taken out of the path; audio_mix_fix_test.cjs)
- **Where:** `web/console/audio.js:121-131, 153-158`
- **Mechanism:** Because `glueNode` runs in series (`musicBus -> glueNode -> master`), a processor error permanently silences all music until context drop.
- **Fix:** Attach `onprocessorerror` on both `revNode` and `glueNode` to bypass mix routing back to `master` and log once.

### M12. `playLead()` drops `sendAmt` (slide/slur lead notes never reach reverb) (repaired 2026-12-28: playLead makes the send; audio_mix_fix_test.cjs)
- **Where:** `web/console/audio.js:309-310, 381-439, 484-490`
- **Mechanism:** `playOne()` drops `sendAmt` when forwarding to `playLead()`, and `playLead()` creates no reverb send node.
- **Fix:** Pass `sendAmt` into `playLead()`, connect a `send` GainNode to `revSend` when `sendAmt > 0 && revSend`, and store it on `v.send`.

### M13. `EmberReverb` and `EmberGlue` mishandle mid-quantum `a-rate` automation; node leak on mix-setup throw (repaired 2026-12-28: the processors split at changes, partial nodes are disconnected; filter_mix_worklet_test.cjs, audio_mix_fix_test.cjs)
- **Where:** `web/console/filter_worklet.js:215-216, 285-287, 299, 302`; `web/console/audio.js:116-143`
- **Mechanism:**
  - `size`, `damp`, `preset`, `duckAmt`, `duckRel`, and `mix` read index `[0]`, while `kickTrig` reads `[length - 1]`. Mid-quantum `setValueAtTime` triggers `kickTrig` early and delays param updates (and can hit the `duckAmt <= 0` bypass).
  - If `ensureFilters()` throws mid-setup in `audio.js:116-143`, already-created mix nodes are nulled without `disconnect()`.
- **Fix:** Split blocks at param transitions like `EmberLane.process()` (or mark static params `k-rate` and split on `kickTrig`); disconnect partial nodes in the `catch` block.

### M14. Crash `reboot()` does not re-bind blob saves or bump `blobGen` (repaired 2026-12-27: the reboot makes the old instance's pending writes stale; console/tests/blob_idb_test.cjs. Note: the reboot already re-bound through the cold load when the game compiled)
- **Where:** `web/console/app.js:2124-2156, 536-543`
- **Mechanism:** `reboot()` creates a fresh WASM instance without calling `blobBind(cartId)`. Pre-crash in-flight writes still match `gen === blobGen` and invoke `M._ec_blob_done(...)` on the new instance, and blob-backed carts lose their loaded worlds.
- **Fix:** Call `blobBind(cartId)` (or increment `blobGen` and re-bind) during `reboot()`.

### M15. `Object.prototype` keys pass `isValidSlug`, plus unbounded slug growth in `/api/v1/telemetry/install` (repaired 2026-12-27: isValidSlug refuses names that every object already has, the install counter counts only carts that exist, on both servers; market_robust_test section "slug names and the install counter")
- **Where:** `functions/api/v1/[[route]].js:759-761, 1063, 1194, 1335, 2016, 2642-2646`
- **Mechanism:** `isValidSlug('constructor')` and `isValidSlug('prototype')` return `true`. On plain objects (`stats.cart_installs`, `mod.deleted`, `mod.overrides`, `stats.cart_stars`), `constructor` resolves to `Object` (making `mod.deleted['constructor']` truthy and string-concatenating `"function Object() { [native code] }1"`). `/api/v1/telemetry/install` also accepts arbitrary valid-format slugs not in the catalog, growing the single `stats:v1` KV JSON indefinitely.
- **Fix:** Use `Object.prototype.hasOwnProperty.call(...)` (or `Object.create(null)`), block prototype property names in `isValidSlug`, and validate `body.slug` against the catalog in `/api/v1/telemetry/install`.

### M16. `RegionStore.write()` can overwrite the same A/B slot under concurrency (repaired 2026-12-27: copy and counter are reserved before the put is awaited and given back if it fails; console/tests/region_store_test.cjs)
- **Where:** `web/console/region_store.js:107-129, 99`
- **Mechanism:** `k[target] = counter` runs only *after* `await this.b.put(...)`. Concurrent writes (including the fire-and-forget `rescued` write at line 99) pick the same `target` and `counter`, defeating A/B double-buffering.
- **Fix:** Reserve `target` and `counter` synchronously before `await this.b.put(...)` and serialize per-key writes.

### M17. `EC_EXPORTS` omits `ec_sun_ms` (and mangled doc comment) (repaired 2026-12-27: _ec_sun_ms exported, the two comments apart again; tools/ci/check_ec_exports.py compares EC_API with EC_EXPORTS in the ci-coverage job, with a self-test. It also found ec_aim_glsl and ec_see_glsl_aimed, native-host trials, now on tools/ci/ec_exports_exceptions.txt with a reason. Line numbers differ from the audit: it was written before the sun map moved.)
- **Where:** `CMakeLists.txt:4072-4073`, `console/core/ember_console.hpp:349-350`, `console/core/console_shader.cpp:1667`
- **Mechanism:** Of all `EC_API` symbols, `ec_sun_ms` is missing from `EC_EXPORTS` (currently exported on web only incidentally via `EMSCRIPTEN_KEEPALIVE`). Commit `4b69320b` also spliced `ec_sun_resend`'s doc comment onto line 350.
- **Fix:** Add `,_ec_sun_ms` to `EC_EXPORTS`, add a CI check comparing `EC_API` vs `EC_EXPORTS`, and restore line 349's comment.

### M18. Path traversal risk before `rm -rf` / `mkdir -p` in release packagers (repaired 2026-12-27: version, os and arch are checked against plain-name rules at the top of all three scripts, before anything is made or removed; tools/ci/test_package_paths.sh, run in the ci-coverage job. Shown before: the old packager with a version of x/../.. parts made its folders outside its stage folder.)
- **Where:** `tools/package_release.sh:44-48`, `scripts/package_release.sh:12,41`, `scripts/prepare_release.sh:136-137`
- **Mechanism:** `VERSION` (and `TARGET_OS`/`TARGET_ARCH` in `tools/package_release.sh`) are concatenated into paths passed to `rm -rf` / `mkdir -p` without rejecting `/` or `..`.
- **Fix:** Validate against strict character allowlists before constructing paths.

### M19. Sanitizer & fuzzer builds inherit `-O3 -DNDEBUG` from `CMAKE_BUILD_TYPE=Release` (repaired 2026-12-27: the sanitizer builds of ci.yml and filter-plugin.yml empty CMAKE_CXX_FLAGS_RELEASE, the fuzzer builds add -UNDEBUG; RelWithDebInfo as the audit suggests would still define NDEBUG. tools/ci/check_action_pins.py refuses a build with its own CMAKE_CXX_FLAGS that keeps the Release flags, with a self-test. What it finds new: nothing found by a run, only one assert() is in the product code (codegen.cpp invalid-cast) and the arm64 emitter dump block (#ifndef NDEBUG); the repaired builds were not run here, the CI run is the proof.)
- **Where:** `.github/workflows/filter-plugin.yml:363-366` and `CMakeLists.txt:37-38, 184-186`
- **Mechanism:** `filter-plugin.yml:364` passes `-DCMAKE_BUILD_TYPE=Release` with `-DCMAKE_CXX_FLAGS="... -g -O1"`; CMake appends `CMAKE_CXX_FLAGS_RELEASE` (`-O3 -DNDEBUG`) *afterward*, disabling `assert()` under ASan/UBSan/TSan. Similarly `CMakeLists.txt:37-38` defaults to `Release` for `-DENABLE_FUZZERS=ON` (`ci.yml:737-740`).
- **Fix:** Use `RelWithDebInfo` or explicit `-UNDEBUG` (avoid `Release` for sanitizer/fuzzer builds).

### M20. Native lifecycle & AOT boundary bugs (`pocket_sdl.cpp`, `ember_aot.cpp`)
- **`console/native/pocket_sdl.cpp:901-907`:** `parse_pointer_script()` error path skips `input.close_pad()` and `synth.shutdown()` even though the audio callback thread (`synth.init()` line 821) is already running. Move parsing before `SDL_Init()` or call both shutdown helpers.
- **`console/native/pocket_sdl.cpp:1693-1695`:** `SDL_WINDOWEVENT_FOCUS_LOST` clears `input.key_bits` but does not clear the 8 keyboard analog-axis flags (`k_lx_neg`..`k_ry_pos`), leaving sticks stuck at `±127` across focus loss.
- **`examples/filter_plugin/aot/ember_aot.cpp:241` & `aot_instance.cpp:76-77`:** `ember_aot` compiles with `inline_samples = true`, which bypasses `ScopedContextGuard` for inlined `audio_load_sample`/`audio_store_sample` (safe today because only the 6 built-in scripts are AOT-compiled; document clearly and add an opt-out if ever used on untrusted scripts).

### M21. Additional CI / Repo Hygiene Items (repaired 2026-12-27 in part: pages.yml has a 90 minute limit and skips the docs insert fuzz that ci.yml runs on its own; linux-console ctest has --timeout 600; the two committed save files are untracked and *.epsav is ignored; the local user paths in MAINTENANCE_LOG.md are now %TEMP%. Not confirmed: the four tests missing from the linux-console list (load_threads, load_workers, load_speed_parts, oldglibc_pins_host) run in the x86-64 job, which runs the whole ctest set of a console build, so they are in CI (tools/ci/check_ci_coverage.py finds them covered; its three remaining reports, for vst3 and live-site tests, come from the folder used here having VST3 switched on). Left: linux-arm64-qemu without the console options (tracked in TODO, costs build time on seven machines); docs/abi_evidence/sizes.exe is cited by docs/HOST_STRUCT_ABI_RESEARCH.md as the evidence of its measurements, so it stays.)
- **`.github/workflows/pages.yml:32`:** Runs `tools/check_console_web.sh .` with no `timeout-minutes` (defaults to 360 min) and without `CONSOLE_WEB_SKIP_DOCS_INSERT_FUZZ=1` / `CONSOLE_WEB_PART`.
- **`.github/workflows/ci.yml:880-885, 1055-1061`:** `linux-arm64-qemu` omits `-DEMBER_BUILD_LINUX_CONSOLE=ON` / `-DEMBER_BUILD_POCKET_NATIVE=ON` (already tracked in `TODO.md:1688`, commit `8d323993`). `linux-console` (`ci.yml:1061`) uses an explicit `-R` regex that omits `load_threads`, `load_workers`, `load_speed_parts`, and `oldglibc_pins_host`.
- **Committed artifacts:** `console/carts/ember_pinball.epsav` (276 B runtime save file; add `*.epsav` to `.gitignore`) and `docs/abi_evidence/sizes.exe` (verify whether intentional evidence; `.gitignore:9` only ignores `demo/**/*.exe`).
- **Local developer Windows paths:** `docs/MAINTENANCE_LOG.md:500, 520` contain a non-generic local username path (redacted here — replace with relative paths or `<USER>`).

---

## LOW Findings (Summary)

### Compiler, ThinIR, Interpreter & JIT (`src/`, `console/core/`)
- `src/thin_interp.cpp:1974-1978`: `call_depth` is decremented *before* `call_native` instead of after (via RAII guard), allowing re-entrant native callbacks an extra depth level relative to both JIT emitters. (repaired 2026-12-27: the depth is left after the native, as in the JIT emitters; no separate test)
- `src/thin_interp.cpp:176-200, 456-458`: `InterpArena::alloc_zero` wraps near `SIZE_MAX - 15`, discards its computed alignment `pad`, and does not cap `frame_size` against `THIN_MAX_FRAME_BYTES`. (repaired 2026-12-27: a huge request throws bad_alloc, the chunk start is aligned by its pad, a frame over the limit traps; no separate test for the wrap)
- `src/thin_vec.hpp:79, 106-119`: `PtrVec::assign` zeroes `head()->n` before `grow(n)` (breaks strong exception guarantee on OOM); `grow` skips placement-new for `Head`; `insert` does not guard `n + k` overflow. (repaired 2026-12-27: assign builds the new block before it lets go of the old one, insert checks n + k; no separate test)
- `src/thin_lower.cpp:6902-6919`: `longest_call_chain` uses unguarded C++ recursion via `std::function` (convert to iterative DFS or add `DepthGuard`). (repaired 2026-12-27: iterative; test shader_depth, 200,000 functions in a line on a 256 KB stack)
- `src/thin_interp.cpp:973-992`: `call_native` fallback to `native_call_generic` classifies unsupported aggregate/slice/lambda returns as `GenRetK::Int` instead of refusing. (repaired 2026-12-27: an aggregate return is refused instead of read as a whole number; no separate test)
- `src/thin_interp.cpp:2309-2310`, `src/thin_emit.cpp:502`, `src/thin_emit_arm64.cpp:1378`: `max_call_depth - 1` overflows/wraps when `max_call_depth == INT32_MIN`. (repaired 2026-12-27: the interpreter compares in 64 bits (test interp_side_table); the two emitters compute in 64 bits already)
- `src/jit_memory.cpp:68-77`: `check_memory_for_code` wrap on `code_size > SIZE_MAX - 4095` and racy `unchecked.store(0)`. (repaired 2026-12-27: an absurd size is checked at once instead of wrapping the counter; the store(0) race is left)
- `src/lexer.cpp:148`: `r.toks.reserve(src.size() / 3 + 16)` eagerly reserves ~18.7× input bytes (56 B tokens) even for comment/whitespace-heavy inputs. (repaired 2026-12-27: the up-front reserve is capped at 1 Mi tokens)
- `src/engine.cpp:205-208, 248-251`: `AbsFixup::addend` is not bounds-checked against `fn.rodata.size()`. (repaired 2026-12-27: a fixup whose addend is past the rodata is skipped)

### Console Core (`console/core/`)
- `console/core/console_device.cpp:89-127, 189-192` & `console_runtime.cpp:1293-1296`: `device_reset()` does not zero `fltab`/`mixtab` (stale values persist after reset/cold-load trap or `music_stop()`+trap).
- `console/core/console_music.inc:1260, 1422-1426`: A `section`'s `reverb` line overwrites inherited `send` levels from the main tune because `alt_seen_send[cur_sec_idx]` starts all `false`.
- `console/core/console_market.cpp:271-272`: `meta_signature_good()` silently treats any non-`"plus"` `shell` string as `"pocket"` instead of rejecting unknown values. (repaired 2026-12-27: an unknown shell is refused; covered by the market tests, no separate test)
- `console/core/console_music.inc:1101, 1476` & `ember_console.hpp:209`: Stale error strings omit newer keywords (`pad`, `reverb`, `send`, `glue`, `duck`, etc.); `ec_audio_mix()` comment says `(all 0 when none)` while `mixtab[0] == -1` when glue/duck runs without reverb.
- `console/core/console_runtime.cpp:255-261`: `std::atoi` on `EMBER_LOAD_THREADS` (prefer `std::strtol` with range check). (repaired 2026-12-27: strtol with a whole-string check)
- `console/core/console_blob.cpp:40`: Signed `int` increment `last_counter + 1`. (repaired 2026-12-27: the counter stops at its largest number)
- `console/core/console_shader.cpp:517`: Endless-world shader twin build does not set `g_retry_turns = true` on `t.g.needs_turns && !prep.turns` (unlike line 460). (repaired 2026-12-27: the endless twin asks for the turn counter pass as the main build does)

### Native Host, Audio & AOT (`console/native/`, `examples/filter_plugin/aot/`)
- `console/native/pocket_audio.hpp:807-812`: `rev_idle_` only resets when `any_rev_send` is true (not when tail peak rises above `1e-5f`), risking premature tail cutoff.
- `console/native/pocket_audio.hpp:406-419`: `apply_mix_locked()` can trigger a phantom duck if `kick_trig` advanced while `duck_on_` was false; bitwise OR of sends turns negative if any send were negative.
- `console/native/pocket_audio.hpp:234-241, 339-343`: `muted` skips `apply_mix_locked` only when `count > 0`, and leaves active voices/ringing state frozen until unmute.
- `console/native/pocket_audio.hpp:154, 158, 162, 191-193`: `even`, `block_voices_`, and `initial_burst_` are unlocked/non-atomic (safe before audio starts; race if mutated live).
- `console/native/pocket_filters.cpp:138, 159, 166-169, 210, 245, 287`: Silent truncation for `n > 8192` (leaves `reverb_process` `out[8192..]` unwritten); missing null/`isfinite`/`L.init`/lane-bounds guards for direct callers.
- `examples/filters/bus_glue.ember:205-214`: RMS power divides by `channels` instead of `min(channels, 8)` (not hit in Pocket mono).
- `console/native/pocket_host.cpp:1079-1087`: `mallopt(M_TRIM_THRESHOLD, 64 << 20)` disables glibc dynamic `M_MMAP_THRESHOLD`, freezing mmap threshold at 128 KB; return values unchecked.
- `console/native/pocket_host.cpp:618-632`: `hot_swap_cart()` (`--watch`) does not re-arm `jit_guard` with the new SHA-256 key, lacks null check on `ec_diag_ptr()`, and skips `choose_backend()`.
- `console/native/pocket_sdl.cpp:1169-1172`: `pk_cached` pointer+length shortcut can false-hit on same-length `--watch` swap if the allocator reuses the buffer.
- `console/native/pocket_sdl.cpp`: Minor edge cases at `:1790-1793` (`saw_touch` set before direct-touch check), `:1092-1093` (`recover_gl` ignores `finish()` return & `lay_w > 0`), `:1484` (`hide_message` unpauses audio while backgrounded), `:257` (`EMBER_POCKET_FILTER_QUALITY=""` -> 0), `:272-275` (`AudioWarm` `strtol` unvalidated), `:209-214` (ALSA retry uses `requested` vs `first.freq`), `:1124` (`nops >= 0`), `:1341-1343` (`stamp_flat` `kMsgW - 1`), `:2334-2336` (`ec_palette_rgba()` null check).
- `console/native/market_client.hpp:373-381, 583-591`: Curl overflow path breaks and calls blocking `waitpid()` without `kill(pid, SIGKILL)`. (repaired 2026-12-27: the child is killed when the output overflows; no separate test)
- `console/native/pocket_jit_guard.cpp:344-346`: Silent path truncation at `>= 1024` bytes; missing `atomic_signal_fence` before `g_armed = 1`. (repaired 2026-12-27: a path or key that does not fit disarms the guard instead of being cut, and the key of a game is bounded so that it always fits (test pocket_jit_guard); the signal fence is left)
- `examples/filter_plugin/aot/ember_aot.cpp:395, 409` & `aot_instance.cpp:51`: Missing `o.good()` check, unescaped `p.name`/`p.units` strings, unguarded `memcpy` if `globals_size == 0`.
- `console/native/pocket_settings.hpp:198-212`, `pocket_host.cpp:790-791, 1196, 1241`, `region_store.hpp:305`: Missing parent-dir `fsync`/unlink on write error; `std::atoi` on CLI flags; missing null/empty guards.

### Web Console, Plus Shell & API (`web/console/`, `functions/`) (repaired 2026-12-27: the strobe heuristic is bounded in length and time; the OAuth 502 no longer repeats provider text; plus_shell clear() tells the page that the sticks are back (plus_shell_test, market_robust_test). Not repaired: audio.js and filter_worklet.js items (another team); the touchIds item (pointer ids and touch identifiers cannot be matched); the iOS tap, the session revoke limit and the KV read-modify-write races (larger changes).)
- `web/console/audio.js:106-107`: `URL.revokeObjectURL(url)` skipped if `addModule()` rejects (move to `.finally()`).
- `web/console/filter_worklet.js:132, 222, 308`: Missing `ember_max_frames` (512) chunking guard (safe under fixed 128-sample WebAudio 1.0 quanta).
- `web/console/filter_worklet.js:211-213`: Redundant `if (!act && zero && ...)` line shadowed by line 213.
- `web/console/plus_shell.js:244, 363, 397, 527-531`: `touchIds` never deletes released `pointerId` until `ev.touches.length === 0`; a lost `pointerup` during multi-touch stays held until all fingers lift.
- `web/console/plus_shell.js:413-423`: `clear()` skips `onStickChange(-1, null)` when a stick was active.
- `web/console/app.js:3250-3251`: iOS WebKit return-from-background tap renews context even when muted, requiring a second tap to unmute.
- `functions/api/v1/[[route]].js:319-324`: Strobe regex runs on unbounded (>64 KB) source.
- `functions/api/v1/[[route]].js:1796-1804, 2415-2419`: Banning revokes only the 20 newest sessions in KV (access is still blocked via `auth.user.banned`).
- `functions/api/v1/[[route]].js:1748`: OAuth callback echoes raw `e.message` on 502.
- `functions/api/v1/[[route]].js:2087-2091, 2722-2736`: KV read-modify-write races on `index:slugs` and `stats:v1`.

### CI, Scripts & Tooling (`.github/`, `tools/`, `scripts/`) (repaired 2026-12-27 in part: apt retries and timeouts in release.yml and filter-plugin.yml, sha256sum -- *, a strict comparator in bundle_carts.cjs, the unquoted list in build_console_web.sh. Left open: tools/build_filter_modules.sh (it belongs to the audio work), cleanup traps and the other helper scripts (they delete folders with rm -rf, which cannot be tried here), the INT/TERM traps in check_console_web.sh, the macOS step label, paths: entries, lighter Windows/macOS smoke tests, the duplicate packagers.)
- Temp dirs without cleanup `trap` (and `exec` bypassing trap + unquoted `$CHECK` in `tools/build_filter_modules.sh:14, 21`); also `tools/make_oldglibc_sysroot.sh`, `package_ans13.sh`, `package_arkos.sh`, `stage_handheld.sh`, `check_no_fma.sh`, `test_console_inputs_hash.sh`, and several helper test scripts.
- `tools/check_console_web.sh:12, 36, 52, 649-658`: Trap only `EXIT` (not `INT`/`TERM`), `web/console/fonts.css` omitted from ASCII check, double-quoted `loadScript`/`loadStyle` missed, `deploy_quick_tests` checks exit code only.
- `tools/build_console_web.sh:55`: Unquoted `$UNTRACKED` in `printf`.
- `tools/ans13/Ember Pocket.sh:49, 415` & `tools/arkos/Ember Pocket.sh:30`: Fixed `/tmp/emberpocket-log.txt` fallback; opt-in `chmod 666 /dev/uinput`.
- `.github/workflows/ci.yml:700`: Escaped `\x40` in `codeql-action/init` `uses:` line (deliberate scanner workaround; may break Dependabot/Renovate). `check_action_pins.py:50` scans `*.yml` only.
- `.github/workflows/filter-plugin.yml:13-20, 221, 286, 360` & `release.yml:38-40, 114-116, 278-279`: Missing `paths:` entries (`CMakeLists.txt`, `examples/package/**`, `web/console/music_kit.js`), macOS step label says validator+pluginval while running only pluginval, missing `Acquire::Retries=5`.
- `.github/workflows/release.yml:211-218, 250-256, 315`: Lighter Windows/macOS smoke tests vs Linux; `sha256sum *` without `--`.
- `.github/workflows/ci.yml:1061`: `linux-console` `ctest` omits `--timeout`.
- `tools/bundle_carts.cjs:24, 30`: Non-strict sort comparator (never returns `0`).
- Duplicate release packagers: `scripts/package_release.sh` vs `tools/package_release.sh`.

---

## NOTES (Stale Comments & Hygiene)
- **Stale comments in `.github/workflows/ci.yml`:** lines 4 (`macos-14` vs `macos-15`), 135 (`ADVISORY`), 301 (`four groups` vs 7), 418-420 (`three jobs` vs 7), 476-480 (JIT platforms), 541-544 (`detect_leaks=0`), 957 (`three configured` vs 2), 1108 (`all 7 carts` vs 29).
- **Stale filter count comments:** `CMakeLists.txt:3737` and `tools/build_filter_modules.cjs:3-4` still say "four filter modules/scripts" (now 6).
- **CSP / headers note:** No CSP `<meta>` tag in `web/console/index.html` or `web/console/admin/index.html` and no `_headers` file under `web/`; verify deployment edge config.
- **OIDC nonce note:** `functions/api/v1/[[route]].js:1552,1564` sends `nonce` without verifying `id_token` (profile fetched server-side from `/userinfo` after PKCE S256 exchange).
- **`TODO`/`FIXME`/`HACK`/`XXX` count** (excluding `TODO.md`, `docs/`, giant generated JS bundles): `37` in repo source files (`console/`: 18, `tests/`: 4, `tools/`: 3, `.github/`: 3, `src/`: 2, `web/`: 2, `bench/`: 2, `.agents/`: 2, `CMakeLists.txt`: 1). Only `src/platform.hpp:10` and `src/safety.hpp:36` in `src/`.
- **Cross-references to `TODO.md`:** `TODO.md:1686-1689` already tracks TSan for `load_threads`, helper altstack, the `linux-arm64-qemu` console-less gap (`8d323993`), and the shared-number-type switch test.

---

## Verified Clean Baseline
- **Web modules & stamps:** `console/web_module_inputs.txt` matches both `ember_console.js` (`114ce5b4...`, blob `e4bb08dc...`) and `ember_console_js.js` (`67f448c4...`, blob `77d6119b...`). `web/console/filter_modules.js` embedded worklet matches `web/console/filter_worklet.js` byte-for-byte (14,747 B; 6 WASM modules). *(Dynamic regeneration via `build_filter_modules.sh --check` was skipped in this read-only audit.)*
- **Workflow pins & permissions:** All 6 workflows default to `permissions: contents: read`, zero `pull_request_target`/`workflow_run` triggers, and `tools/ci/check_action_pins.py` passes (`6 workflow files checked, 0 problems`).
- **Secrets & AI attribution:** `0` secret/token pattern hits across tracked text files; `0` AI attribution lines in the last 100 commits.
- **Web security posture:** Only 2 `innerHTML` sinks (`ide_md.js:382`, `editor.js:432`), both fed by escaped `ide_lex.js` output; `admin.js`, `auth_publish_ui.js`, `app.js`, and `cart_market.js` use `textContent`/`createTextNode`; `safeHref` restricts to fragment IDs; no `window` `postMessage` handlers; server-side `verifyCsrf` compares against KV session tokens; loopback-only dev auth; strict 24×24 BMP validation; `text/plain` + `nosniff` on served carts.
- **Compiler & `perf/faster-start` invariants:** `CompiledFn::page_start` / ARM64 `ADRP + ADD` 4 KiB placement, `PtrVec` `std::distance`/aliasing, lazy `PtrVec`/`RareString` fields, bare number type interning (`share_number_types` console-only), reduced `Token`/`BinExpr::overload` layout, multi-threaded cart loading (`load_workers.hpp`, deterministic `FnLayoutTable`, serial fallback), `sema.cpp` fast-path scans, `t_stack_fine` inline stack guard, `native_call_generic.cpp` trampolines, and `thin_interp.cpp` arithmetic/bounds checks all verified clean.
- **Core & Native invariants:** `console_abi.cpp`, `console_music.inc` bit layout & `kMusicEvents = 12`, `console_device.cpp` clipped sprite/draw paths, `console_vox_{light,sun,gpu,pack,region}.cpp`, `console_market.cpp` crypto/anti-rollback, `console_catalog.cpp` symlink escape & BMP checks, `console_leaderboard.cpp`, `pocket_audio_dsp.hpp` (`wrap_phase`, `Envelope::init_pad`, `Compressor::skip`), `extensions/audio/ext_audio.cpp`, `pocket_sdl_gl.cpp`, `pocket_overlap.hpp`, `pocket_backend.cpp`, `save_format.hpp`, and `blob_store.hpp` verified clean.
- **Audio `padVoices` detune slot indexing (`web/console/audio.js:274`):** Uses monotonic `padSeq++ % 3`, so dying/stolen voices do not corrupt detune slots.
