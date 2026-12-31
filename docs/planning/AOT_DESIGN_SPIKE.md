# GA-IOS-08 Design Spike: AOT / Relocatable Object Emission from `emit_arm64`

Status: completed design spike (2026-12-30). `GA-IOS-05` stays P3 / deferred and benchmark-gated.

## 1. Inventory of Absolute-Address & Runtime Fixups in `emit_arm64`

`Arm64Emitter` (`src/arm64_emitter.hpp`) resolves `ldr_literal_ptr` / `mov_reg_native` by emitting a PC-relative `LDR Xd, [pc + imm19]` (+/-1 MiB) targeting an 8-byte zero placeholder cell appended to the end of `code` (inside the executable buffer) at `resolve_fixups()` (`src/arm64_emitter.hpp:787-830`). Everything else is baked inline as `movz`/`movk` (`mov_reg_imm64`) or resolved in place as PC-relative code offsets.

| Category | Emission Site (`src/thin_emit_arm64.cpp`) | Mechanism | Recorded in `CompiledFn`? | Notes |
|---|---|---|---|---|
| **Dispatch table base** | `:5519` (`emit_script_call`), `:5610` (`emit_indirect_call`) | `ldr_literal_ptr(AbsFixup::DispatchTableBase)` | Yes (`abs_fixups`, kind `0`) | Filled with `ctx.dispatch_base` at `:3208`. |
| **Globals base** | `:3479`, `:3533`, `:4004`, `:4017`, `:4029`, `:4058`, `:4067`, `:4090`, `:4139`, `:4143`, `:4275`, `:4331` | `ldr_literal_ptr(AbsFixup::GlobalsBase)` | Yes (`abs_fixups`, kind `1`) | Filled with `ctx.globals_base` at `:3209`. |
| **Module registry base** | `:5712` (`emit_cross_module_call`) | `ldr_literal_ptr(AbsFixup::ModuleRegistryBase)` | Yes (`abs_fixups`, kind `2`) | Filled with `ctx.registry_base` at `:3210`. Keyed cross-module calls trap/reject (`:5694-5708`). |
| **Rodata / string literals** | `:3686` (`ConstStringRef`), `:3712` (`StringDecrypt`) | `ldr_literal_ptr(AbsFixup::FunctionRodataBase, addend)` | Yes (`abs_fixups`, kind `3`, `addend`) | Points to `thf.rodata.data() + addend`; `rodata` stored in `CompiledFn::rodata` (`:3237`). |
| **Float literals** | `:964`, `:968` (`load_float_imm_into`), `:3671` (`ConstFloat`) | Inline `mov_reg_imm64` bit-cast + `fmov_int_to_fp` | No fixup needed | Pure immediate constants; no rodata or pointer ref. |
| **Native fn pointers (symbolic)** | `:5503` (`emit_native_call`) | `mov_reg_native(x11, name)` | Yes (`native_fixups`: `{code_offset, name, ret, params}`) | Literal-pool cell offset paired in emission order at `:3220-3228`. |
| **Native fn pointers (incomplete sig)** | `:5495` (`emit_native_call`) | Inline `mov_reg_imm64(x11, target)` | No (baked inline; sets `non_serializable_reason`) | Triggered when `name.empty() || !ret_type || missing_arg_types`. |
| **Host `fmod` / `fmodf`** | `:5030`, `:5033` (`FMod`) | Inline `mov_reg_imm64(x9, host_address(..., &std::fmod))` | No (baked inline; `non_serializable_reason` added 2026-12-30) | Uses `host_address` (`codegen.hpp:452`). |
| **Trap stub fn ptr** | `:1231` (`emit_trap`) | Inline `mov_reg_imm64(x11, ctx.trap_stub)` | No (baked inline; sets `non_serializable_reason` at `:1217`) | Emitted when `ctx.trap_stub != nullptr`; otherwise `udf #reason_ord` (`:1235`). |
| **Trap detail C-string ptrs** | `:1229` (`emit_trap`) | Inline `mov_reg_imm64(x2, host_address(ctx, detail, detail))` | No (baked inline; sets `non_serializable_reason`) | Literal strings scattered at call sites (incl. `intern_native_budget_detail` at `:1273`, `:1288`). |
| **Debug trap capture fn ptr** | `:1209` (`emit_debug_capture`) | Inline `mov_reg_imm64(x11, host_address(ctx, cap, "debug_trap_capture"))` | No (baked inline; gated on `dbg != nullptr`) | Calls `debug_trap_capture[_ex]_fn(Native)`. |
| **`trap_ctx` ptr** | `:1207`, `:1223` | Inline `mov_reg_imm64(x0, ctx.trap_ctx)` | No (only when `!ctx.use_context_reg`) | Uses `x19` when `ctx.use_context_reg == true`. |
| **`budget_ptr` / `depth_ptr` globals** | `:1320`, `:1346`, `:1401`, `:1421`, `:1446` | Inline `mov_reg_imm64(x11, ...)` | No (only when `!ctx.use_context_reg`) | Uses `[x19 + offset]` when `ctx.use_context_reg == true`. |
| **Stack-limit check** | `:1356-1361` (`emit_stack_limit_check`) | `ldr64 x10, [x19, context_offsets::stack_limit()/8]` | No fixup needed | `stack_limit` is a `context_t` field at offset 56 (`context.hpp:389-395`). |
| **GC frame head & frame map** | `:1625`, `:1636` (`gc_frame_head_ptr`); `:1652` (`gc_map.get()`) | Inline `mov_reg_imm64` | No (baked inline) | `gc_frame_head_ptr` avoided with `use_context_reg=true`; `gc_map.get()` is always baked inline when `gc_active() && gc_rec_off != 0`. |
| **Call-target allowlist / layout / handle records** | `:1497`, `:5598`, `:5640` | Inline `mov_reg_imm64` | No (baked inline; `module_handle_records_base` `non_serializable_reason` added 2026-12-30) | Required only for indirect/cross-module guards. |
| **Catch-entry PC (`ADRP+ADD`)** | `:4458` (`TryCatch`) | `adrp_add_label(x9, label)` (`arm64_emitter.hpp:528, 901-923`) | Partially (`CompiledFn::page_start = true`, `engine.hpp:79`) | Patched assuming `code_base % 4096 == 0`; `finalize_image` honors `page_start` (`engine.cpp:232`). |
| **`debug_locs` registry** | `:1255`, `:3150`, `:3243`, `:3579` | `CompiledFn::debug_locs` | Metadata only (`debug_locs_register` at `engine.cpp:211,216,262`, `em_loader.cpp:2659`) | For AOT, emit static tables and register `[&ember_fn_N, size]` at init. |

## 2. Key Blockers & Layout Mismatches

1. **Executable literal pool:** `Arm64Emitter::resolve_fixups()` places 8-byte literal-pool cells inside `__TEXT,__text`. On iOS (`arm64-apple-ios`), `__TEXT,__text` is strictly non-writable and `dyld` cannot rebase runtime pointer cells inside `__TEXT`. AOT must emit `ADRP+ADD` / `ADRP+LDR` targeting `__TEXT,__const`, `__DATA` / `__DATA_CONST`, or GOT.
2. **Cross-compilation ABI bug:** `src/thin_emit_arm64.cpp:2465` checks `#if defined(__APPLE__)` instead of a target flag to set `kAapcs64Apple`. Cross-compiling `--target arm64-apple-ios` from Linux x64 requires moving this to `CodeGenCtx`.
3. **Thunk build gate:** `src/darwin_arm64_thunks.S` is gated out by `if(NOT EMBER_NO_JIT)` (`CMakeLists.txt:313-316`), even though the thunks have no JIT/mmap dependency and already support Mach-O and ELF (`darwin_arm64_thunks.S:54-62`).

## 3. Mach-O & ELF Relocation Types

| Purpose | AArch64 Sequence | Mach-O (`arm64-apple-ios`) | ELF (`aarch64-linux-gnu`) |
|---|---|---|---|
| Data/table/rodata/string/`gc_map` addr | `ADRP Xd, sym@PAGE; ADD Xd, Xd, sym@PAGEOFF` | `ARM64_RELOC_PAGE21` + `ARM64_RELOC_PAGEOFF12` | `R_AARCH64_ADR_PREL_PG_HI21` + `R_AARCH64_ADD_ABS_LO12_NC` |
| External fn / GOT / `__DATA` slot ptr | `ADRP Xd, sym@GOTPAGE; LDR Xd, [Xd, sym@GOTPAGEOFF]` (or `BL sym`) | `ARM64_RELOC_GOT_LOAD_PAGE21` + `ARM64_RELOC_GOT_LOAD_PAGEOFF12` (or `ARM64_RELOC_BRANCH26`) | `R_AARCH64_ADR_GOT_PAGE` + `R_AARCH64_LD64_GOT_LO12_NC` (or `R_AARCH64_CALL26`) |
| 8-byte ptr in `__DATA` / `.data` table | `.quad sym [+ addend]` | `ARM64_RELOC_UNSIGNED` (64-bit) | `R_AARCH64_ABS64` |
| Catch-entry PC (`adrp_add_label`) | `.p2align 12` (or `14` for 16 KiB pages) on fn | None if aligned; else `PAGE21` + `PAGEOFF12` | None if aligned; else `ADR_PREL_PG_HI21` + `ADD_ABS_LO12_NC` |

## 4. Recommended Implementation Plan & Effort Estimate

Prefer emitting `.S` assembly (assembled via `clang -target arm64-apple-ios -c`) rather than hand-rolling a Mach-O binary writer (no Mach-O or ELF writer currently exists in `src/` or `tools/`).

1. **Prerequisite emitter refactor (~180-250 LOC across 3 files):**
   - `src/codegen.hpp` (~15 LOC): add target-Apple and `aot_mode` flags.
   - `src/arm64_emitter.hpp` (~60-90 LOC): add `AotSymbolRef` / extended `AbsFixup::Kind` entries and emit `ADRP+ADD` / `ADRP+LDR` instead of code-embedded literal pools in AOT mode.
   - `src/thin_emit_arm64.cpp` (~80-130 LOC): replace `#if defined(__APPLE__)` (`:2465`), route the remaining inline runtime pointers through recorded symbol refs in AOT mode, and require `use_context_reg = true` and complete native signatures.
2. **AOT `.S` writer & CLI (~350-500 LOC, 2-3 new files):**
   - `src/aot_arm64_writer.{hpp,cpp}` (~250-350 LOC): emit `__TEXT,__text` (with `.p2align 14` on `page_start` functions), `__TEXT,__const` (interned trap detail strings + `rodata`), `__DATA,__const` / `__DATA,__data` (dispatch table, globals buffer, `GcFrameMap`, `EmberAotModuleDesc`).
   - CLI wiring for `ember aot --target arm64-apple-ios` (~100-150 LOC) + compile `src/darwin_arm64_thunks.S` independently of `EMBER_NO_JIT` (~5 LOC in `CMakeLists.txt`).

## 5. Risks & Constraints

- Never place relocatable pointer cells inside `__TEXT,__text` on iOS.
- Match iOS 16 KiB page alignment (`.p2align 14` on `page_start` functions).
- Intern `intern_native_budget_detail` strings (`:1273`, `:1288`) by content rather than runtime pointer address.
- Keep cross-module / hot-reload execution interpreter-only (per `GA-IOS-05`).
- `emit_arm64` already preserves `x29`/`x30` (standard AAPCS64 frame chain) and uses `x19 = context_t*`, making it compatible with iOS crash reporting and `debug_trap_capture`.

## 6. Verdict

Not ready for AOT as-is, but close: the core emitter is pure C++ with no host inline asm. After the ~180-250 LOC prerequisite refactor above, a `.S`-emitting App Store-legal `ember aot --target arm64-apple-ios` (no `MAP_JIT`, no `PROT_EXEC`, all fixups in `__DATA`/`__DATA_CONST`) is ~350-500 LOC with low risk.
