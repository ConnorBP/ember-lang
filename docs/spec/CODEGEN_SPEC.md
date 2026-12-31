# ember - x86-64 codegen spec

Detail doc for ../planning/DESIGN.md Section 3/Section 6. This is the "prove we can actually
compile to native machine code" layer. Targets: **Windows x64** (MinGW,
tree-walker + ThinIR) and **Linux x86-64 SysV** (GCC/Clang, ThinIR-only via
`src/sysv_x64_classify.cpp`, including host→JIT thunks in
`src/linux_x64_thunks.S`, keyed execution, and `@obf_keyed` per GA-PLAT-03).

## 1. Calling convention (host boundary): Win64 fastcall

- Integer/pointer args 1-4: `rcx, rdx, r8, r9`. Args 5+: stack, right
  to left, each slot 8 bytes.
- Float/double args: `xmm0-xmm3`, positionally parallel with the
  integer slots (i.e. arg 2 being a float still consumes the "slot 2"
  position - it just uses xmm1 instead of rdx, but if arg1 is int and
  arg2 is float, arg2 uses xmm1 not xmm0). This is the real Win64 rule
  and it's a common bug source - codegen must track slot index
  separately from "which register class."
- Return: integer/pointer in `rax`, float/double in `xmm0`. Struct
  return >8 bytes: caller passes hidden pointer as first arg (in
  `rcx`), callee writes through it, `rax` also returns that pointer.
  Struct return <=8 bytes and POD: returned directly in `rax` (packed).
- Caller must reserve 32 bytes of "shadow space" below its call's
  stack args, always, even if callee takes <4 args - required by the
  ABI so callee can spill register args there if needed.
- Stack must be 16-byte aligned at the point of `call`. Since `call`
  pushes an 8-byte return address, the callee sees `rsp % 16 == 8`
  immediately after entry.
- Caller-saved (scratch, callee may clobber): `rax, rcx, rdx, r8, r9,
  r10, r11`, `xmm0-xmm5`.
- Callee-saved (must preserve if used): `rbx, rbp, rsi, rdi, r12-r15`,
  `xmm6-xmm15`. Our codegen prefers caller-saved regs for temporaries
  precisely to avoid save/restore overhead; callee-saved regs are only
  allocated under register pressure (see Section 5).

Script-to-script calls do **not** need to follow this convention
exactly since both sides are our own codegen - but v1 makes
script-to-script calls use the *same* convention as script-to-native
so there is exactly one calling convention in the whole system. No
"internal fastpath ABI" - simpler, and one indirect call is already
cheap. Revisit only if benchmarks show the extra shadow-space
reservation matters (YAGNI).

## 2. Stack frame layout

GC-root slots (`__newobj$`, `__gcroot$` statement temporaries) live in this frame and are listed in the `GcFrameMap`; see `docs/spec/MEMORY_AND_GC.md`. A GC-active function zeroes every mapped slot at entry through an out-of-line stub (`jmp stub; ... jmp back`, using r11 only so argument registers survive).

```
higher addresses
+--------------------------+
| shadow space (32B, for   |   <- rsp+0..31 at time of any CALL this fn makes
| calls *this* fn makes)   |
+--------------------------+
| outgoing stack args      |   (if this fn calls something with >4 args)
+--------------------------+
| local variable slots     |   (spills, fixed arrays, struct locals)
+--------------------------+
| saved callee-saved regs  |   (only ones actually used)
+--------------------------+
| [rbp]  <- rbp points here|
+--------------------------+
| return address           |   (pushed by CALL instruction)
+--------------------------+
lower addresses (this is where rsp sits after prologue)
```

- Prologue: `push rbp; mov rbp, rsp; sub rsp, FRAME_SIZE`.
- `FRAME_SIZE` = round_up_16(callee_saved_bytes + locals_bytes +
  outgoing_args_bytes + 32). The +32 is this function's own shadow
  space for calls *it* makes (only reserved if the function actually
  calls anything; leaf functions that make zero calls skip it).
- Epilogue: `mov rsp, rbp; pop rbp; ret`. (Callee-saved reg restores
  happen before this, popped in reverse push order.)
- Incoming register args are moved into the frame's arg-vreg storage
  at function entry if they need to survive a call (register
  allocator decides - see Section 5); otherwise they stay live in their
  incoming register until first clobbered.
- Frame pointer (`rbp`) is always used in v1, even though it costs a
  register - makes stack unwinding for debug/exception reporting
  trivial and stack-depth-guard bookkeeping simple. Omit-frame-pointer
  optimization is a post-v1 concern (YAGNI, no evidence it matters
  yet).

## 3. Instruction encoding reference

REX prefix: `0100WRXB` - `W`=1 selects 64-bit operand size, `R`
extends ModRM.reg, `X` extends SIB.index, `B` extends
ModRM.rm/SIB.base. Omit REX entirely when W=0 and no extended (r8-r15)
registers are used and operand is 32-bit (default size).

ModRM: `mod(2) reg(3) rm(3)`. `mod=11` = register-direct. `mod=00/01/10`
= memory with 0/1-byte-disp/4-byte-disp, `rm=100` means SIB follows,
`rm=101` with `mod=00` means RIP-relative disp32 (no SIB).

SIB: `scale(2) index(3) base(3)`.

Concrete byte sequences (all Win64, `rax`=0 `rcx`=1 `rdx`=2 `rbx`=3
`rsp`=4 `rbp`=5 `rsi`=6 `rdi`=7 `r8`=8..`r15`=15):

| Instruction | Encoding |
|---|---|
| `mov r64, imm64` | `REX.W+B8+rd io`  -  `48 B8+r <imm64 8 bytes>` |
| `mov r64, imm32` (sign-extend, when it fits) | `REX.W C7 /0 id`  -  `48 C7 C0+r <imm32>` |
| `mov r32, imm32` | `B8+rd id` (no REX needed if r<8) |
| `mov r64, r64` | `REX.W 89 /r`  -  `48 89 <ModRM: mod=11 reg=src rm=dst>` |
| `mov r64, [mem]` | `REX.W 8B /r` |
| `mov [mem], r64` | `REX.W 89 /r` |
| `lea r64, [mem]` | `REX.W 8D /r` |
| `add r64, r64` | `REX.W 01 /r` (`01` = add r/m,reg  -  dest is r/m) |
| `add r64, imm32` | `REX.W 81 /0 id` |
| `sub r64, r64` | `REX.W 29 /r` |
| `sub r64, imm32` | `REX.W 81 /5 id` |
| `imul r64, r64` | `REX.W 0F AF /r` (dest = reg, reads reg*r/m) |
| `idiv r64` (rax:rdx / r64) | `REX.W F7 /7`  -  must `cqo` first to sign-extend rax into rdx |
| `and/or/xor r64,r64` | `REX.W 21/09/31 /r` |
| `not r64` | `REX.W F7 /2` |
| `neg r64` | `REX.W F7 /3` |
| `shl/shr/sar r64, imm8` | `REX.W C1 /4,/5,/7 ib` |
| `cmp r64, r64` | `REX.W 39 /r` |
| `cmp r64, imm32` | `REX.W 81 /7 id` |
| `test r64, r64` | `REX.W 85 /r` |
| `cqo` | `REX.W 99` |
| `push r64` | `50+rd` (REX.B if r>=8) |
| `pop r64` | `58+rd` |
| `jmp rel32` | `E9 <rel32>` |
| `jmp rel8` | `EB <rel8>` |
| `jcc rel32` (e.g. `je`) | `0F 8x <rel32>`  -  `84`=je/jz, `85`=jne/jnz, `8C`=jl, `8D`=jge, `8E`=jle, `8F`=jg, `82`=jb/jae-complement, `83`=jae, `86`=jbe, `87`=ja |
| `jcc rel8` | `7x <rel8>`  -  same condition codes, one-byte form (`74`=je etc.) |
| `call rel32` | `E8 <rel32>`  -  only used for calls to code inside our own JIT arena (script-to-script direct, rare  -  see Section 7, we prefer indirect) |
| `call r/m64` | `FF /2`  -  indirect call, register or `[mem]` operand  -  this is the *primary* call form (dispatch table, native fn via register) |
| `ret` | `C3` |
| `nop` | `90` |
| `int3` | `CC` (used for trap stubs / debug breaks) |
| `setcc r8` | `0F 9x /r` zero-extend result with subsequent `movzx` if needed |
| `movzx r64, r8/r16/r32` | `REX.W 0F B6/B7 /r` (r32 src doesn't need movzx, mov does it: writing r32 zero-extends to r64 automatically per x86-64 rule) |
| `movsx r64, r8/r16/r32` | `REX.W 0F BE/BF /r` (r8/r16), `REX.W 63 /r` (r32->r64) |

SSE scalar float subset:

| Instruction | Encoding |
|---|---|
| `movss xmm, xmm/mem` | `F3 0F 10 /r` |
| `movss mem, xmm` | `F3 0F 11 /r` |
| `movsd xmm, xmm/mem` | `F2 0F 10 /r` |
| `movsd mem, xmm` | `F2 0F 11 /r` |
| `addss/subss/mulss/divss` | `F3 0F 58/5C/59/5E /r` |
| `addsd/subsd/mulsd/divsd` | `F2 0F 58/5C/59/5E /r` |
| `ucomiss xmm,xmm` | `0F 2E /r` (sets ZF/PF/CF like integer cmp, for float compares) |
| `ucomisd xmm,xmm` | `66 0F 2E /r` |
| `cvtsi2sd xmm, r64` | `F2 REX.W 0F 2A /r` |
| `cvtsi2ss xmm, r64` | `F3 REX.W 0F 2A /r` |
| `cvttsd2si r64, xmm` | `F2 REX.W 0F 2C /r` (truncating float->int, needed for explicit casts) |
| `cvtss2sd` / `cvtsd2ss` | `F3 0F 5A /r` / `F2 0F 5A /r` (f32<->f64 conversion) |
| `pxor xmm,xmm` (zero a float reg) | `66 0F EF /r` |
| `xorps xmm,xmm` (also zeroing, no prefix needed) | `0F 57 /r` |

XMM registers with index >=8 (xmm8-xmm15) need `REX.R`/`REX.B` same as
GP regs - encoder must handle this uniformly (register number is
always 0-15 regardless of class, REX bit logic is identical).

Immediate sign/zero rules the encoder must get right (common bug
source):
- `mov r64, imm32` via `C7` sign-extends the imm32 to 64 bits. If the
  constant is a large unsigned 32-bit value intended to stay positive
  in 64-bit (e.g. `0xFFFFFFFF` meant as `4294967295` not `-1`), must
  use the 10-byte `mov r64,imm64` (`B8`) form instead, or `mov r32,imm32`
  (implicit zero-extend to r64) if the destination's upper 32 bits
  being zero is acceptable. Encoder picks the shortest *correct*
  encoding: if imm fits signed-32 and sign-extension gives the right
  64-bit value, use `81/C7`; if it fits unsigned-32, use the 32-bit
  `mov` form (zero-extends); otherwise full 64-bit immediate.

## 4. Label / patch system

Two-pass-per-function emission (not two passes over the whole module  - 
each function's code is self-contained and emitted independently, so
functions compile in isolation except for the dispatch-table slot
indirection):

```cpp
struct Label { uint32_t id; };

struct PendingFixup {
    uint32_t code_offset;   // offset of the byte AFTER which the rel32/rel8 lives
    uint32_t label_id;
    enum { REL8, REL32 } kind;
};

struct RipFixup {
    uint32_t code_offset;   // offset of the disp32 field
    uint32_t data_offset;   // offset into this function's rodata blob (constants)
};
```

- `Label alloc_label()` - reserves an id, no address yet.
- `void bind(Label)` - records `label_id -> current code_offset` in a
  resolved map. A label may be bound exactly once; binding twice or
  never (dangling forward ref) is a **codegen-internal error** (assert
  / throw `InternalCompilerError`, never silently emit garbage - this
  indicates a lowering bug, not a script bug).
- Branch-emitting methods (`jmp(Label)`, `jcc(Label)`) always emit the
  **rel32 form** during the first pass (never try to guess rel8 up
  front - see below), record a `PendingFixup{REL32}`, and emit 4 zero
  placeholder bytes.
- After the whole function body is emitted, a `resolve_fixups()` pass
  walks all `PendingFixup`s: looks up `label_id` in the resolved map
  (if missing -> InternalCompilerError, a label was referenced but
  never bound), computes `rel32 = target_offset - (fixup_offset + 4)`,
  writes it in place (little-endian).
- **rel8 shrink pass (optional, v1 skips it):** since every branch
  starts as rel32 (5 or 6 bytes with the 0F prefix), code is
  correct but not size-minimal. A shrink-to-rel8 peephole pass is
  explicitly deferred - see ../planning/DESIGN.md Section 10 YAGNI list extension below;
  correctness first, this only affects icache footprint at the margin
  and is trivial to bolt on later once benchmarks (v0.5) show it
  matters.
- RIP-relative data references (float/double constants that don't fit
  in an immediate, and large 64-bit integer constants that also can't
  be broken into a `movabs`-equivalent-in-hot-path cheaply): each
  function carries a small trailing rodata blob appended after its
  code bytes in the same exec-memory allocation, at a *known offset*
  computed once total code size is known. `RipFixup` entries get their
  disp32 patched the same pass as branches: `disp32 = (code_base +
  data_offset) - (code_base + code_offset + 4)`. Because code and data
  live in the same allocation, this is a fixed small computation, no
  absolute relocation needed even though it crosses "sections."
- **Cross-function references** (calling another script function
  directly by rel32 `call`, or referencing another function's rodata)
  are explicitly **not supported** - this is why script-to-script
  calls always go through the dispatch table (Section 7) via an *absolute*
  address loaded into a register, never a same-image rel32 `call`.
  This sidesteps the entire "what if the target moves during hot
  reload / what if functions are compiled in different exec-memory
  chunks" problem class. One rule, no exceptions, easy to reason about.

## 5. ThinIR & linear-scan register allocation

> **Status update:** The ThinIR backend (`src/thin_ir.{hpp,cpp}`, `src/thin_emit.cpp`,
> `src/regalloc.cpp`) is **shipped** — opt-in on Win64 via `--passes`, and
> **forced on** for Linux x86-64 SysV, macOS ARM64, and Linux ARM64. Linear-scan
> register allocation runs on both x86-64 and ARM64 (`ARM64_REG_POOL`:
> `x20..x24` catch-safe, `x25..x28` leaf-only), and `extensions/opt/opt_ssa.cpp`
> ships Cytron-style SSA/phi promotion (`ssa`/`mem2reg`). The historical design
> text below is preserved for context.
>
> **Implementation note (Stage A, 2026-07-10):** a thin three-address IR — a
> deliberate subset of this SSA-lite design (three-address `dst = op src1 src2`
> form, basic blocks, but NO SSA renaming, NO phi, and reassigned locals stay
> slot-backed via `LoadFrame`/`StoreFrame` exactly as the "would-be-phi" note
> below describes) — is now implemented behind `CodeGenCtx::enable_ir_backend`
> as the Stage-2 stepping stone. `src/thin_ir.{hpp,cpp}` ship the
> `ThinFunction`/`ThinBlock`/`ThinInstr` + the stable `ThinOp` enum (the
> serialization-ready contract); `src/thin_lower.{hpp,cpp}` ship the
> AST→`ThinFunction` lowering (`lower_function`); `src/thin_emit.{hpp,cpp}`
> ship the `ThinFunction`→x64 emit (`emit_x64`). Default off → the tree-walker
> above runs unchanged (byte-identical); on → value-equivalent (not
> byte-identical). The `ThinOp` instruction set is a subset of the
> `IrInstr::Op` vocabulary, so the Stage-3 upgrade (SSA rename + slot-back +
> liveness + linear-scan) is additive, not a rewrite. See `COMPILER_PIPELINE.md`
> §5 (the Stage-A note there) and `CODEGEN_OPTIMIZATION_DESIGN.md` §4.3/§4.6
> (the hybrid thin-IR option + the `ThinFunction` representation) and §8
> (Stage A status). The Stage-B v5 IR `.em` serialization (the on-disk IR
> format + the re-emit-at-load security model) is documented in
> `BUNDLING_AND_EM_MODULES.md` §2.5.2; the `ir_blob` codec is
> `src/thin_ir_ser.{hpp,cpp}`. The full SSA-lite + linear-scan (this section)
> remains the still-future Stage-3 upgrade, gated on Stage A's insufficiency or
> cross-block evidence.
>
> **Implementation note (Stage 3 regalloc, 2026-07-11):** a **linear-scan
> register allocator over the thin IR** has shipped as the Stage-3 subset
> (`src/regalloc.{hpp,cpp}`, `run_regalloc(ThinFunction&)`, wired into
> `compile_func` behind `CodeGenCtx::enable_regalloc` — default off, only
> effective with `enable_ir_backend`). It assigns scalar int/bool VRegs to
> Win64 callee-saved registers (rbx/rsi/rdi/r12/r13/r15) with linear-scan
> spilling to frame slots under pressure; the emit consumes the regalloc map.
> Pinned by `examples/regalloc_test.cpp` (ctest `regalloc`). **Update (PR #221,
> GA-PERF-03 / GA-PERF-04):** on x86-64, linear-scan regalloc also expands the
> Linux SysV caller-saved GP pool, weights spills by loop depth, skips unused
> `rbx` saves, and allocates caller-saved XMM registers for float VRegs with
> register-operand float ops (`src/regalloc.cpp`, `src/thin_emit.cpp`). **What
> remains future** is the full SSA-lite design below (SSA renaming + phi nodes over
> the richer `IrFunction`) — the shipped regalloc is the linear-scan-over-
> thin-IR subset, NOT the full `run_linear_scan(const IrFunction&)` interface
> this section specifies. See `codegen.hpp` (`enable_regalloc`).

"SSA-lite" (see COMPILER_PIPELINE.md Section 5 for the deferred IR definition): each
IR value is assigned exactly once, values are typed, control flow is
basic blocks with explicit terminators, but there are **no phi
nodes** - instead, values that are live across a block boundary from
multiple predecessors are pre-assigned a stable **frame slot** (not a
register) by the lowering pass whenever a variable is reassigned inside
a loop body or an if/else arm (i.e. anything that in real SSA would
need a phi becomes a stack slot with explicit stores/loads at each
assignment site). This trades a small amount of load/store traffic for
completely eliminating phi-resolution/parallel-copy complexity in
codegen - acceptable per the "correctness and simplicity over
micro-optimization in v1" stance; revisit only if profiling shows
loop-carried variables are a hot spot (unlikely - they'll live in a
register across the loop body itself via normal linear-scan liveness,
this only affects the merge point bookkeeping).

Algorithm (classic Poletto & Sarkar linear scan, scoped per function):
1. Number all IR instructions linearly in emission order (one number
   per instruction across all basic blocks, in the block layout order
   chosen by lowering - blocks are laid out in source order with
   `if`/`while` bodies inline and `else`/loop-exit as forward jumps;
   no block reordering in v1).
2. Compute live intervals per virtual register: `[first_def,
   last_use]`, from a single backward liveness pass over the
   instruction-numbered IR (using per-block live-in/live-out sets,
   standard dataflow fixed point - loops need this to run to a fixed
   point since back-edges make it non-trivially single-pass, but
   function bodies are small so this is cheap).
3. Two disjoint physical register pools:
   - **GP pool** (int/pointer/bool values): caller-saved order
     preferred first - `rax(skip, return value), r10, r11, rdx, r8,
     r9, rcx` (careful: `rcx/rdx/r8/r9` also hold incoming args - the
     allocator's initial state pre-binds arg vregs to their incoming
     register per the calling convention, then those registers become
     free for reuse once the arg's live interval ends), then
     callee-saved `rbx, rsi, rdi, r12-r15` if caller-saved pool is
     exhausted (spilling a callee-saved reg costs one extra
     push/pop pair in prologue/epilogue, tracked once per function not
     per use).
   - **XMM pool**: `xmm0-xmm5` (caller-saved) first, `xmm6-xmm15`
     (callee-saved) under pressure.
   - `rsp`/`rbp` never enter the allocatable pool.
4. Active-interval-list sweep: process intervals sorted by start
   point; when starting a new interval, if a free physical register
   exists in the right pool, assign it; otherwise **spill** - choose
   the active interval with the *furthest remaining last-use* (classic
   linear-scan spill heuristic - minimizes reload count) and move it
   to a frame slot, freeing its register for the new interval.
5. Spilled values: every use becomes an explicit load from its frame
   slot into a scratch register immediately before use, and every def
   becomes an explicit store immediately after def. No "spill live
   range splitting" (an interval, once spilled, stays spilled for its
   whole remaining lifetime in v1) - simpler, and register pressure in
   small game-script functions is expected to be low enough that
   spilling is rare in practice; if benchmarks show otherwise, revisit.
6. **Calls clobber all caller-saved registers.** Any interval that is
   live across a call instruction and currently assigned a
   caller-saved register must be spilled around that call (store
   before, reload after) *or* pre-assigned a callee-saved register if
   available - allocator prefers callee-saved assignment for intervals
   whose liveness span contains >=1 call, decided during the initial
   pool-choice step (a cheap pre-pass over intervals: mark
   "crosses-a-call" before the main sweep, bias pool order for those).
7. **Struct-by-value temporaries** (struct literal being constructed,
   or a struct arg being prepared for a call) don't live in a single
   register - they get a dedicated frame slot for their whole
   lifetime unconditionally (never register-candidates). Field
   writes/reads during construction are direct stores/loads to that
   slot at known offsets (struct layout from TYPE_SYSTEM.md Section 2).

Edge cases:
- **Zero live registers available in a pool and no spill candidate
  exists (impossible in practice given 14 GP + rsp/rbp excluded, but
  guarded anyway):** InternalCompilerError, not UB.
- **Function has more simultaneously-live values than
  registers+reasonable stack** - not a hard limit in v1 (frame size
  just grows), but flag as future work if a script triggers pathological
  frame sizes; add a compile-time frame-size sanity cap (e.g. 64KB) that
  turns into a compile *error* (not a crash) if exceeded, since that's
  almost certainly a compiler bug or a genuinely absurd function rather
  than legitimate script code.
- **Loop-carried spilled variable inside a hot inner loop**: accepted
  cost in v1 (see SSA-lite tradeoff above).

## 6. Prologue/epilogue generation detail

1. Compute `used_callee_saved` (from regalloc output) and
   `locals_bytes` (from frame slot count * 8, or larger for
   struct/array slots per their actual size, aligned to their natural
   alignment) and `outgoing_args_bytes` (max over all call sites in
   this function of `max(0, arg_count-4)*8`) and `makes_any_call`
   (bool).
2. `FRAME_SIZE = round_up_16(locals_bytes + outgoing_args_bytes +
   (makes_any_call ? 32 : 0))`.
3. Emit: `push rbp` / `mov rbp, rsp` / for each reg in
   `used_callee_saved`: `push reg` / `sub rsp, FRAME_SIZE`.
   (Pushes happen *before* the `sub` so their bytes are accounted
   for in 16-byte alignment math: total post-prologue adjustment =
   `8 (rbp push) + 8*len(used_callee_saved) + FRAME_SIZE`, and since
   `call` left rsp at `%16==8`, then `push rbp` makes it `%16==0`;
   each further `push` flips parity again - so `used_callee_saved`
   count parity must be folded into `FRAME_SIZE`'s rounding, i.e.
   compute `FRAME_SIZE` to make the *total* frame including the
   callee-saved pushes land back on 16-byte alignment, not just
   `locals+args`.)
4. Move incoming register args that the allocator decided must live in
   a frame slot (spilled from the start, e.g. because the function has
   more live args than free registers, or an arg is address-taken)  - 
   store them right after the prologue, before any other body code.
5. Epilogue (one per `return` statement - v1 does not do a single
   shared epilogue with jumps-to-exit; each `return` emits its own
   full epilogue inline, which is simpler and fine since script
   functions are small; revisit only if code-size benchmarks demand a
   shared epilogue tail): move return value into `rax`/`xmm0` per
   convention, `pop` callee-saved regs in reverse push order, `mov
   rsp, rbp` (this also drops FRAME_SIZE, no separate `add rsp` needed),
   `pop rbp`, `ret`.
6. **Function with no explicit trailing `return` and non-void return
   type**: sema-level error (COMPILER_PIPELINE.md Section 4), never a codegen
   concern - codegen can assume every path either returns or the
   function is void (falls off the end -> implicit `ret` with
   whatever garbage is in rax, which is fine because sema guarantees
   this only happens for void functions).

## 7. Script-to-script calls (dispatch table)

- Every script function has a stable slot index assigned at compile
  time (first-compile order; stable across recompiles of *other*
  functions in the same module - only the reloaded function's own
  slot content changes, indices never get reassigned, see
  ../HOT_RELOAD.md).
- Dispatch table is a flat `void*[]` (or `std::atomic<void*>[]` for the
  reload-safety story - see ../HOT_RELOAD.md Section 5) owned by the `module_t`.
- Call sequence emitted at every script-to-script call site:
  ```
  mov  r11, [dispatch_table_base + slot*8]   ; absolute addr of table, baked in
                                              ; as a 64-bit immediate at compile time
  mov  <arg regs per convention...>
  call r11
  ```
  `dispatch_table_base` is an absolute pointer, embedded as an
  immediate (`mov r11, imm64` = the `48 BB` form using r11's encoding,
  or loaded via a RIP-relative rodata slot if we want relocatable
  code later - v1 uses the plain 10-byte immediate form since exec
  memory is never persisted/relocated, see MEMORY_AND_GC.md, so a
  baked absolute address is safe for the module's lifetime). Using
  `[dispatch_table_base + slot*8]` as a *memory operand directly* in
  the `call` (`call [imm64 + slot*8]`, i.e. skip the intermediate mov
  into r11 and just do `call [rXX]` with rXX holding the table base
  plus offset folded via addressing mode, or even a single `FF 14 25
  <disp32>` absolute-disp32 form if the dispatch table's address is
  low enough - not guaranteed on 64-bit, so the two-instruction form
  above is the portable baseline) is a valid micro-optimization for
  later; v1 keeps the two-instruction form for clarity and
  correctness first.
- This means a script-to-script call is **one absolute-address load +
  one indirect call** - no rel32 patching, no cross-function code
  dependency, and hot-reloading any function (including the callee)
  never requires touching the caller's code bytes at all. This is the
  entire point of the indirection (../planning/DESIGN.md Section 6).
- **Recursive calls** (function calling itself) go through the same
  dispatch-table indirection, not a direct rel32 self-call - keeps the
  rule uniform (a function can be hot-reloaded while it's on the call
  stack recursing; see ../HOT_RELOAD.md Section 4 for what that means for
  in-flight frames).
- **Forward-referenced functions** (calling a function declared later
  in the source, or not yet compiled) are resolved by slot index at
  sema time (all function signatures are registered in a first pass
  before any function body is lowered - see COMPILER_PIPELINE.md Section 3),
  so codegen never needs a "function not compiled yet" placeholder
  state; the slot exists (possibly still pointing at a "trap: call to
  uncompiled function" stub - see edge case below) before any caller
  is codegen'd.
- **Edge case - call to a function whose compilation failed / is
  mid-recompile:** slot points at a shared trap stub
  (`ember_trap_uncompiled`) that raises a host-visible runtime error
  (SAFETY_AND_SANDBOX.md Section 7) rather than jumping through a null/garbage
  pointer. Slots are never literally null during normal operation.

## 8. Script-to-native calls

- Native function pointer is known at registration time and does not
  move (it's a real C++ function in the host binary) - so unlike
  script-to-script calls, codegen embeds the pointer as a plain
  64-bit immediate, no table indirection needed (there's nothing to
  hot-reload on the native side within a script-engine session).
  ```
  mov  rax, imm64        ; native fn pointer, 48 B8 <8 bytes>
  mov  <arg regs...>     ; per Win64 fastcall, exactly as if C++ called it
  call rax
  ```
- Argument marshalling: primitives map directly to their CC slot (int
  -> GP reg or stack, float -> xmm reg or stack) with **zero
  conversion** - this is the whole performance point vs AngelScript's
  generic marshalling layer. Slices (ptr+len) are passed as **two
  consecutive argument slots** (pointer in one GP reg/stack slot,
  length as i64 in the next slot) - i.e. from the native function's
  perspective a `Slice<T>` script param is exactly `(T* ptr, int64_t
  len)`, two normal C ABI args; the native-side binding signature
  documents this explicitly (BINDING_API.md Section 6).
- Native struct-by-value arguments are supported when the tightly packed
  Ember aggregate is at most **128 bytes** (sema rejects a native by-value
  arg whose registered struct size exceeds 128 bytes — `reject_large_native_
  aggregate` in `src/sema.cpp`; enough for Mat4 = 64 bytes with room for
  larger). ≤8-byte aggregates go in one GP register; >8-byte aggregates use
  the Win64 hidden-pointer by-value path (caller allocates, passes the ptr in
  the first arg slot, callee fills). The earlier "at most 8 bytes ... a
  correct Win64 indirect-by-value implementation for those shapes is
  deferred" claim is **superseded** — the hidden-pointer path is implemented
  and tested (`binding_abi_test`).
- Return value: `rax`/`xmm0` per convention; struct return >8 bytes
  uses the hidden-pointer-return convention (Section 1) - caller allocates
  the destination slot (a local, or the caller's own struct-return
  slot if tail-returning it), passes its address as the hidden first
  arg.
- **Permission check (`PERM_FFI`)**: emitted as compile-time
  gating, not a runtime check - if the native function being called
  doesn't have `PERM_FFI` granted for the calling module (or is
  unregistered entirely), sema rejects the call at compile time
  (SAFETY_AND_SANDBOX.md Section 6), so by the time codegen sees the call it
  is already known-permitted; no runtime permission branch is ever
  emitted (zero-cost - this is *why* it's a compile-time gate and not
  a runtime flag check).
- **Varargs / variable-arity native functions**: not supported in v1
  - every `NativeFn` has a fixed `param_count` (BINDING_API.md Section 1),
  script call sites must match arity exactly (checked at sema, same as
  any other function call type-check). If a host wants a variadic-like
  API, it registers multiple fixed-arity overloads or takes an
  explicit slice arg.

## 9. Bounds check emission

For `slice[i]` or fixed-array `arr[i]` where `i` is a runtime value
(constant indices into fixed arrays get bounds-checked at *compile*
time instead - see edge case below):

```
cmp  i_reg, len_reg      ; unsigned compare (a negative signed index or an
                         ; unsigned underflow both appear as a huge unsigned
                         ; value >= len, so one unsigned jae catches both —
                         ; see TYPE_SYSTEM.md Section 7. No separate <0 check
                         ; is needed, which is why this is one cmp, not two)
jae  .oob_trap           ; jump if i >= len (unsigned "above or equal")
<computed address load: base + i*elem_size (+ elem_size via lea with
 scale if elem_size is 1/2/4/8, else imul then add)>
mov/movss/movsd  dst, [addr]     ; or store form for assignment targets
...
jmp  .after
.oob_trap:
  call [ember_trap_bounds_slot]   ; shared per-module trap stub, see below
  ; unreachable after this (trap stub does not return - see below)
.after:
```

- The `.oob_trap` stub is **one shared stub per module** (not
  duplicated per call site) - call sites jump/call into it with the
  failing index and a small "site id" or (file,line) constant already
  loaded into fixed scratch registers (e.g. `r10`=index, `r11`=site
  info pointer) before the jump, so the stub can report a useful
  error without each call site needing its own error-reporting code
  (keeps code size down, matches "hundreds of bounds checks in a hot
  loop shouldn't bloat icache" goal).
- The trap stub calls into the host runtime error path
  (SAFETY_AND_SANDBOX.md Section 7) which by policy **does not return**  - 
  it unwinds the current `context_t`'s execution back to the
  host-managed checkpoint via `__builtin_longjmp` (the raw B1 thunks do
  not create that checkpoint; see SAFETY_AND_SANDBOX.md Section 2) - so the
  `jae .oob_trap` path never needs a "return and propagate an error
  code up through every caller" plumbing story. This is deliberate:
  checked-error propagation through every stack frame would cost a
  branch on every call return; a non-local jump on the *rare* failure
  path is free on the fast path.
- **Constant index into a fixed-size array** (`arr[3]` where array
  size is known at compile time and index is a literal): sema/lowering
  checks `3 < array_len` at compile time; if false, **compile error**,
  not a runtime trap - no code is emitted for this check at all in the
  passing case (zero runtime cost, matches goal of bounds checks being
  "cheap" - the cheapest possible bounds check is the one done at
  compile time).
- **Constant index into a slice**: slices never have a compile-time-known
  length (length is a runtime field, even if the pointer/data is
  compile-time known) - always emits the runtime check. This is a
  necessary consequence of what a slice *is* (TYPE_SYSTEM.md Section 4); no
  way around it, and it's still just one cheap predictable-branch
  compare.
- **Negative index**: index expressions accept any integer type (signed or
  unsigned — `TYPE_SYSTEM.md` Section 7; sema checks `is_int()`, not
  `is_unsigned()`), so a **negative signed index CAN reach codegen** (e.g.
  `-1` as `i64`). It is caught by the same unsigned `jae` bounds trap as an
  over-large index: a negative signed value is a huge unsigned value under
  two's complement, so `cmp i, len; jae .oob_trap` fires exactly once — no
  separate `< 0` check is emitted. (An unsigned underflow, e.g. `i - 1`
  where `i == 0`, wraps to a huge positive number at runtime and hits the
  same `jae` trap — correct behavior, not a special case.) The earlier spec
  claim that "the language has no signed array-index type reaching this
  code path" / "negative index is a type error at sema" is **superseded**;
  signed indices are accepted and a negative index is a runtime bounds trap.
- **Zero-length slice**: `cmp i, 0; jae .oob_trap` - any index at all
  traps, which is correct (there is nothing to index).

## 10. Integer division / overflow traps

- `idiv`/`div` by a runtime value: emit `test divisor, divisor; je
  .divzero_trap` immediately before the `cqo`+`idiv` sequence, in both
  debug and release builds - **divide-by-zero is always checked**,
  never gated behind the debug/release overflow flag (SAFETY_AND_SANDBOX.md
  Section 5), because an unchecked `idiv` by zero raises a hardware `#DE`
  exception that would otherwise have to be caught via an OS-level
  SEH/signal handler - far more expensive and fragile than one `test`+
  `je` per division. Divisor-is-constant-nonzero at compile time
  (literal divisor) skips the check entirely (same "cheapest check is
  compile-time" principle as bounds).
- Signed `MIN / -1` and `MIN % -1` (the one case that overflows a *signed*
  division and also raises `#DE` on real hardware, distinct from
  div-by-zero) at the operand's declared width (i8, i16, i32 and i64 alike):
  trap `TrapReason::DivOverflow` ("signed division overflow") in debug and
  release, on every backend. Both operands are sign-extended from the
  declared width first, then (divisor is a runtime value, or the literal
  -1): `cmp divisor, -1; jne .safe; cmp dividend, MIN_w; jne .safe; jmp
  .overflow_trap; .safe: <idiv>`. Same shared-trap-stub pattern as bounds
  checks. A constant `MIN_w / -1` is a compile error ("divides MIN by -1
  (division overflow)"). Truncation toward zero and the sign of the
  remainder (that of the dividend) are C99's; unsigned division only traps
  on a zero divisor.
- Signed integer overflow (`+ - *`, unary `-`, `++`, `--`, `+= -= *=`):
  **checked only under `--debug`** (`CodeGenCtx::checked_arith`; release
  builds emit nothing and wrap). The shipped design is an explicit guard op,
  not a bare `jo`, because the check must work at every declared width
  (a `jo` after a 64-bit `add` cannot see an `i32` overflow) and on every
  backend (the interpreter and ARM64 have no flags-after-op idiom shared
  with x86). See Section 10.3.
- Unsigned overflow: never trapped (wraparound is defined behavior for
  unsigned types in this language, matching C semantics for `u*`
  types) - no check emitted in either build mode.

### 10.1 Constant folding and target-width normalization

When both operands of a `BinExpr` are integer literals (the `IntLit`/`IntLit`
case, reachable via ordinary literals and via enum members, which sema lowers
to typed `i32` `IntLit` at `sema.cpp:503-506`), `Add`/`Sub`/`Mul`/`And`/`Or`/``Xor`/`Shl`/`Shr` are folded at compile time to a single immediate:
- The folded immediate is emitted with `mov rax, imm64`, then **`normalize_rax(lt)`
  runs before the early return**, exactly as the runtime integer path does at the
  end of the `BinExpr` lowering. A folded `i32` therefore reaches the host/ABI
  boundary sign-normalized to the full register (`movsxd rax, eax`), not
  zero-extended. Without this a folded `i32` whose sign bit is set (e.g.
  `1073741824_i32 << 1`) would expose `0x0000000080000000` (2147483648) to a
  host caller instead of the sign-normalized `0xffffffff80000000` (-2147483648).
  Comparisons (`Eq`..`Ge`) are excluded from the fold and skip normalization
  (their result is a canonical 0/1), matching the runtime path's `is_cmp` guard.
- The fold's host-side arithmetic is defined behavior on every target, not
  implementation-defined: `Add`/`Sub`/`Mul`/`Shl` compute in `uint64_t` (well-defined
  wrap mod 2^64) and bit-preserving `memcpy` (not an out-of-range
  `int64_t(uint64_t(...))` conversion) reinterprets the result to `int64_t`. The
  `Shr` fold is an unsigned right shift plus an explicit sign fill (OR-ing the
  sign bits when the operand was negative and the count is nonzero), not a
  signed `int64_t >> count` (which is implementation-defined per [expr.shift]).
  On x64/MinGW these produce the identical bit patterns to the previous
  `int64_t(uint64_t(...))`/arithmetic-shift forms; the rewrite is purely a
  portability hardening (closes L-§10-3). `sema`'s `try_eval_const_i64` uses the
  same bit-preserving conversions; it never feeds codegen emission (only
  compile-time bounds/assert decisions), so it needs no `normalize_rax`.

### 10.3 Integer overflow guard (`IntOverflowCheck`, `--debug`)

**Op.** `ThinOp::IntOverflowCheck` (appended after `GcDerefCheck`; serialized
ids stay stable, `THIN_OP_LAST` moves to it, so a pre-batch loader rejects a
blob that contains one). Shape: `dst = 0`; `src1` = lhs (or the operand of a
negation); `src2` = rhs vreg, or 0 with `imm.i` = the rhs constant (the Add/
Sub/Mul imm convention); `meta.cmp` = `checked::Op` (0 Add, 1 Sub, 2 Mul, 3
Neg); `meta.type` = the signed operand type; `meta.width` = 1/2/4/8;
`meta.trap_reason` = `IntegerOverflow`. Semantics: trap `IntegerOverflow`
("signed integer overflow") iff the exact result of `src1 OP src2` is outside
[MIN_w, MAX_w]. Both operands are first sign-extended from `meta.width`, so a
non-canonical narrow value is judged by its low bits. The one definition of
"overflows" is `ember::checked::signed_overflows` (`src/checked_arith.hpp`,
header-only, no `__int128`), used by the interpreter, the folders and the unit
test; the emitters generate the equivalent code.

**Lowering.** `thin_lower` emits the guard immediately BEFORE the Add/Sub/Mul/
Neg it guards, only when `checked_arith` is on, the type is a plain signed
`i8..i64` (`Type::is_checked_signed()`: not unsigned, bool, enum, fn handle,
slice, lambda or aggregate), and the site is a user operator (BinExpr, unary
minus, `++`/`--` pre and post, compound `+= -= *=`). Never on lowering-
internal adds (addresses, for-each counters, slice math). A literal-op-literal
fold whose exact result overflows is NOT folded in debug: it is lowered as
guard + op so the run-time check traps.

**Per-backend sequence** (all use only scratch registers; the operands of a
guard are never register-only, so the op that follows reloads its own):
- x64: sign-extend src1 into `rax` and src2 (or the immediate) into `rcx` at
  the width. Width 8: `add/sub/imul rax, rcx; jno ok`. Width < 8: the 64-bit
  op is exact, then `r11 = sign-extend(rax, w)` (`shl`/`sar`), `cmp r11, rax;
  je ok`. Neg: `cmp rax, MIN_w; jne ok`. Otherwise fall into
  `emit_trap(IntegerOverflow, "signed integer overflow")`.
- ARM64: operands `sxtb/sxth/sxtw`'d into x9/x10. Width 64: `adds`/`subs` +
  `b.vc`; Mul is `mul` + `smulh` + `cmp xhi, xlo, asr #63` + `b.eq`. Narrower:
  the 64-bit result, `sxt*`, compare, `b.eq`. Neg compares with MIN_w.
- Interpreter: `checked::signed_overflows`, then
  `EMBER_INTERP_TRAP_THROW(TrapReason::IntegerOverflow, ...)`.
- Legacy tree-walker (`codegen.cpp`, no IR; the Win64 path for any function
  with for-each, match or defer, and all `obf` functions): the same check
  right after the arithmetic instruction and before `normalize_rax`
  (`emit_checked_binop`; `jo` at 64 bits, sign-extend compare when narrower).
  In debug the MBA obfuscation rewrite is skipped for signed `+ - *`, so the
  guarded instruction is the plain one; unsigned and release keep MBA.

**Passes.** The guard is `MayTrap` in `thin_effects` (next to `BoundsCheck` and
`DivOverflowCheck`): no pass deletes it, hoists it out of the condition that
guards it, or splits it from the op that follows (the pass validator counts it as a
guard, `split_block` refuses to separate it from its op, DCE keeps it).
ConstProp/SCCP/InstCombine may fold the guarded Add/Sub/Mul to a wrapped
constant: harmless, because the guard still executes first and traps. The IR
serializer validates `cmp <= 3`, `src1 != 0`, Neg has `src2 == 0`, and a valid
width.

A pass must not extend the live range of a value homed in a GC root slot past a write to that slot (the lowering zeroes the home after the value's last use, and the emitters give such a value no private copy). `ssa` enforces this in `find_promotable_slots` (`gc_root_homed`): a slot stored from such a value is not promoted. The reload of an `__argsnap$` rooted snapshot temp (thin_lower copies an already-evaluated `*T`/lambda operand there when a later operand assigns its variable) must not be forwarded to the stored value across the write: `forward`/`copyprop` kill it through `writes_value_home`, and `ssa` excludes root slots. `forward` also never forwards one word of a lambda pair (the gate is lambda-only, so slice pairs keep their previous forwarding; a plain env-word `LoadFrame` whose destination is the second word of a typed pair load stays a load), so a pair is never split.

**Folders in debug** (`SemaLimits::checked_arith`). `try_eval_const_i64` in
checked mode returns false for a signed Add/Sub/Mul/Neg whose exact result does
not fit the node's type, so `assert_eq` elision and `static_assert` never fold
an overflowing operation. A `const` / global initializer that overflows its
declared width is the error "constant expression overflows <type> (debug
build)". `constexpr` evaluation bails on an overflow (falling back to the run-
time call, which traps). In release every folder wraps as before.

**Division.** `DivOverflowCheck` (width-aware, `meta.trap_reason =
DivOverflow`) is the early duplicate; the Div/Mod instruction itself is the
authoritative trap on every backend (x64 `emit_integer_divmod`, ARM64
`emit_int_divmod_instr`, the interpreter, the tree-walker): for a signed width
w, divisor 0 traps `DivByZero`, `dividend == MIN_w && divisor == -1` traps
`DivOverflow`, for `/` and `%` alike. A literal divisor other than 0 and -1 emits
no check (the stale read of `rcx` for a literal divisor is fixed). The
sequence is in Section 10 above.

### 10.4 Float <-> integer `as` conversions

Specified in `TYPE_SYSTEM.md` Section 6; one reference implementation,
`src/num_convert.hpp` (`ember::numconv`, header-only, no undefined casts),
shared by the interpreter and every compile-time folder (ConstFolder
`fold_cast`, `global_fold_i64/f64/f32`); a C++ unit test (`num_convert_test`)
pins it, and the `math_semantics_matrix` ctest checks every backend against it.
- float -> int is saturating at the TARGET width, NaN -> 0, in debug and release.
  x64 (`src/x64_numconv_emit.hpp`, shared by the ThinIR emitter and the
  tree-walker): `cvttsd2si`/`cvttss2si` into `rax`; the value
  `0x8000000000000000` ("integer indefinite") is disambiguated (NaN via
  `ucomis` + `jp` gives 0, a positive source gives INT64_MAX, a negative one
  keeps MIN); narrow targets then clamp to [MIN_w, MAX_w] (signed) or [0,
  MAX_w] (u8..u32) with compare + move. u64 targets: NaN or v < 1.0 give 0,
  v >= 2^64 gives 0xFFFF...FFFF, v >= 2^63 uses `cvtt(v - 2^63) ^ 2^63`, else
  `cvtt(v)`. ARM64: `fcvtzs x9` / `fcvtzu x9` already saturate at 64 bits with
  NaN -> 0 (and `fcvtzu` maps negatives to 0); narrow targets add a
  `mov`/`cmp`/`csel` clamp.
- int -> float rounds to nearest even with ONE rounding. Unsigned sources are
  accepted. x64 (`emit_i2f`): `cvtsi2sd/ss` on the 64-bit register for every
  source except u64 with the top bit set, which halves keeping the sticky bit
  (`(x >> 1) | (x & 1)`), converts, then adds the result to itself. ARM64:
  `scvtf` / `ucvtf` x9. Interpreter and folders: C++ `double(uint64_t)` /
  `float(int64_t)` (`u64_to_f32`, ...), never a double rounding through `f64`.
- f64 <-> f32: `cvtsd2ss`/`cvtss2sd`, `fcvt`; round to nearest even, overflow
  to Inf, NaN stays NaN; identical on every backend.

- **Debug and division rules for the folds.** With `checked_arith` a signed
  `Add`/`Sub`/`Mul` of two literals whose exact result overflows the type is
  left unfolded (it traps at run time); in release it folds to the wrapped
  value as above. Division is never folded away from its traps: `x / 0`,
  `x % 0` and `MIN_w / -1` stay run-time traps in expressions (and are compile
  errors in const contexts, Section 10). Float -> int casts fold through
  `numconv::f64_to_int_sat`, so a folded cast equals the run-time cast.

### 10.5 Debug trap-site capture (`--debug`)

(Numbered after 10.4; the section order in this file is historical.)
With `CodeGenCtx::debug_trap_locs`, every emitter records a per-function table
of `(code offset, line, col)` and `emit_trap` emits a capture call before the
unchanged stub sequence. The capture is emitted only when
`debug_trap_locs && trap_stub` and the capture entry point exists (never under
`EMBER_WASM_INTERP`). Bounds checks pass `(index, length)`, except sub-slice range checks (BoundsCheck
traps flagged `ThinMeta::range_check`, tree-walker `report_ops = false`), which pass
none; every other trap passes none.

Pending traps (`raise_pending_trap`, e.g. store quota, `array_new` OutOfMemory) only
saturate the budget, so the JIT traps at its NEXT budget check. Hosts take the
location from `effective_trap_loc()`, which sets `TrapLocation::via_pending`, and
the report reads `noticed at <site> (raised earlier by a native call): <detail> (<reason>)`.

Table rule: `FnDebugLocs::note(code.size(), loc)` runs at the start of every
emitted instruction (ThinIR x64 and ARM64: before `emit_instr`; x64 also
before the tail-call unit; tree-walker: an RAII scope at the top of `eval`,
`exec_stmt` and `emit_place` that re-notes the parent's loc on exit). Loc line
0 is ignored (carries the previous loc forward); a repeated loc is dropped; a
note at the same offset replaces the last entry. `lookup(off)` returns the last
entry at or before `off` (the first entry for the prologue). Return addresses
of the capture call and of script calls fall inside the instruction that
emitted them, so the lookup key is `pc - 1 - code_start`. Tables are registered
per function in a process registry (`debug_locs_register`, called from
`finalize()`; `free_executable()` unregisters).

Sequences (after the existing `sub rsp, frame`; `[ops]` only for bounds
checks):

- x64 SysV: `[mov r10,IDX; mov r11,LEN|imm64]`, `mov rdi,r14|imm64`,
  `mov rsi,rbp`, `[mov rdx,r10; mov rcx,r11]`, `mov r11,cap; call r11`.
- Win64 (ThinIR with `!is_sysv`, and the tree-walker): `[mov r10,IDX;
  mov r11,LEN|imm]`, `mov rcx,r14|imm64`, `mov rdx,rbp`, `[mov r8,r10;
  mov r9,r11]`, `mov rax,cap; call rax`. On non-Windows hosts the capture
  function has an `ms_abi` twin.
- ARM64: `[mov x2,IDX; mov x3,LEN|imm64]`, `x0 = x19|imm64`, `mov x1,x29`,
  `mov x11,cap; blr x11`.

An emitter throws `std::logic_error` if IDX or LEN lives in a staging or
argument register (r10/r11; x0-x3/x11).

Release guarantee: with the flag off no table is built, `CompiledFn::debug_locs`
is null, nothing is registered and the emitted code and `--emit-em` output are
byte-identical to a build without this feature. This is checked by
`tools/release_identity_dump.sh` + `tools/release_identity_compare.py` (x64,
tree-walker, ARM64 under QEMU, with noise and `--debug` sensitivity controls)
and by the `trap_loc_matrix` ctest.

### 10.2 Narrow atomic CAS width contract

The sync extension (`extensions/sync`) canonicalizes every narrow atomic
(8/16/32-bit) operand to the declared width via `atom_mask`: `atomic_new`/`store`/`fetch_add`/`fetch_sub`/`swap` and the `desired` operand of `atomic_cas` are all masked. `atomic_cas` **also masks the `expected`
operand** to the declared width, in both the script-facing native
(`n_atomic_cas`) and the host API (`atomic_cas_host`). A CAS therefore matches
iff the low `width` bits of `expected` equal the low `width` bits of the stored
value; an `expected` that is sign-extended beyond the width (e.g. `-1` for an
`aint8` holding `0xFF`) matches, and an `expected` with stray high bits whose
low bits differ does not. Without this masking a should-match CAS false-
negatively failed and a stray-high-bit `expected` could spuriously match
(closes M-§10-2).

## 11. Function-call site argument spilling for >4 args

When a script or native call has more than 4 total argument slots
(counting both int and float args against the same positional slot
count, per Section 1's slot-parallel rule):
- Args 5+ are written directly to their stack slot in the *caller's*
  outgoing-args area (Section 2), each a plain `mov [rsp+offset], reg`, no
  extra shadow-space-relative addressing subtlety since the outgoing
  args area is laid out contiguously below this call's required 32-byte
  shadow space, at a fixed known offset computed at frame-layout time
  (Section 6 step 1).
- No dynamic stack pointer adjustment at the call site itself (no
  `push`-per-arg) - the space was already reserved in `FRAME_SIZE` up
  front, keeping `rsp` stable for the whole function body, which is
  what makes frame-slot addressing (`[rbp - k]`) valid everywhere
  without tracking a moving `rsp` offset per instruction.

## 12. `switch` lowering

Two strategies, chosen per-switch at lowering time based on case-label
density (`COMPILER_PIPELINE.md` Section 6 / `TYPE_SYSTEM.md` Section 11.6):

**A) Jump table** (dense case set: `max_label - min_label < ~2 × count`):
- Emit a rodata blob (this function's trailing rodata, Section 4's `RipFixup`
  target) holding an array of rel32 offsets, one per value in
  `[min_label, max_label]`, each pointing at the corresponding
  case-body label (or at `switch_exit_bb` for the gaps).
- Scrutinee normalization: `sub scrutinee, min_label` (unsigned),
  `cmp` against `count`, `jae switch_exit_bb` (out of range falls
  through to default/exit - same as no-case-matched).
- Indirect jump: `lea rXX, [rip + table_base]`, `mov rYY, [rXX +
  normalized*4]`, `add rYY, rXX` (rel32 is relative to the *load*
  instruction's end, so add the table base back), `jmp rYY`.
  - Encoding: the `lea`/`mov`/`add`/`jmp` sequence is 4 instructions;
  an alternative is `jmp [rip + table_base + normalized*4]` directly
  (absolute-disp32 indirect jump, `FF 25 <disp32>`) when the table
  fits in 32-bit disp range from the jmp site - always true for
  in-arena rodata since the whole arena is within one allocation
  region. **v1 uses the `FF 25` form** (single indirect jmp) when
  the table is RIP-reachable in 32 bits (always, in-arena), else the
  lea/mov/add/jmp form. One-instruction fast path on the hot case.

**B) Cmp/je cascade** (sparse case set):
- One `cmp scrutinee, label_imm` / `je case_body_label` per case, in
  source order. Default (or fall-through-to-exit) is the implicit
  "no match" path at the end. Cheap to emit, slower at runtime for
  many cases - chosen only when the jump table would be mostly gaps.

**Case body `break`**: lowers to `jmp switch_exit_bb` (not a loop
`break` - `break` inside a `switch` breaks the switch, not any
enclosing loop; an enclosing loop's `break` must be reached via control
flow outside the switch, which is unambiguous from the AST nesting).

**No-fallthrough guarantee** (TYPE_SYSTEM.md Section 11.6): sema rejects a
case body that falls off its end without `break`/`return`/
`continue`/trap - so lowering never emits a fall-through-to-next-case
path; each case body ends with an explicit terminator jumping to
`switch_exit_bb` (or returning/trapping). This is what lets us skip
the entire Duff-device-style fallthrough machinery C requires.

## 13. `defer` emission

Defers are lexical-block-exit LIFO cleanups (M5); GA-LANG-01 adds `throw` as a block exit:

- Every lexical `Block` pushes a codegen cleanup scope. Its direct defer sites
  each have an activation flag reset whenever runtime control enters that
  block. Reaching `defer EXPR;` sets the site flag; leaving the block checks
  direct sites in reverse declaration/reach order, clears each active flag,
  then evaluates its expression once. Reset-on-entry makes a loop-body defer
  run on every reached iteration, while clear-before-evaluate prevents a
  generated cleanup edge followed by normal fallthrough from running it twice.
- Normal block fallthrough emits that block's cleanup. `break` emits cleanup
  only for scopes crossed on the way to the selected nearest loop or switch
  break target. `continue` skips intervening switch frames, cleans through
  the nearest loop-body scope, then jumps to that loop's charged back-edge
  latch: the `while` **latch** (which runs the budget charge then jumps to the
  condition), the `do` bottom condition (which runs the charge then re-tests),
  or the `for` step label (which runs the step, then the charge, then re-tests
  the condition). `continue` therefore never bypasses a loop's back-edge
  budget charge. `return` cleans all active scopes from innermost through the
  function body.
- Return values are evaluated before cleanup and preserved across cleanup
  expressions in a 16-byte-aligned stack temporary: scalars and f32/f64 occupy
  its first word, while slices preserve both pointer and length. Keeping the
  temporary 16 bytes wide preserves Win64 call-site alignment when a cleanup
  expression calls script or native code. Hidden-pointer aggregate returns
  retain/reload the incoming destination pointer after cleanup.
- A defer expression is resolved in the binding environment visible at its
  declaration and executes before those lexical locals cease being live.
  Normal declaration-before-use and scope checks therefore apply; locals are
  permitted.
- **Expression-only syntax and container rewrites.** `defer` parses a single
  expression (`parse_expr()`) and is type-checked via `check_expr()`, so
  blocks `{ ... }` are parse errors and statement-only growable-container
  rewrites (`m[k] = v`, `ys = xs`, `push`/`insert`/`remove`/`remove_swap`/
  `clear`/`reserve`) are refused inside `defer`; ordinary calls, assignments,
  and element writes (`xs[i] = v` for an existing index) are accepted
  (`TYPE_SYSTEM.md` §11.6).
- **`throw` runs pending defers (GA-LANG-01).** A `throw` exits every lexical
  block between the throw point and the catching `try` body, so each reached,
  not-yet-run defer of those blocks runs before control reaches the `catch`
  body: innermost block first, LIFO within a block (the order a `return` from
  that point would use). This holds across script frames: each frame the throw
  unwinds runs its pending defers (innermost frame first), and in the catching
  frame the try body's pending defers run before the catch body. Defers of the
  catching frame outside the try body are untouched and run when their own
  block exits. An uncaught throw runs every unwound frame's pending defers and
  then raises the `UnhandledThrow` trap (inside a coroutine it instead ends the
  coroutine and the resumer gets 0; see the coroutine note below).
- Lowering. A `throw` whose innermost handler is in the same function first
  runs the intervening scopes' cleanups statically, then executes `Throw`. A
  block in which a script call (direct, method, indirect, lambda or
  cross-module; natives never raise script exceptions) can run after its first
  direct `defer` installs an **unwind pad** at that `defer`: an ordinary
  `TryCatch` whose landing block (`CatchEntry` into a hidden frame slot) runs
  the block's flag-guarded defer sites LIFO and rethrows the saved value with
  `Throw`. The pad is popped by `CatchCleanup` on every normal, `return`,
  `break` and `continue` exit, like any try handler. There is no new ThinOp,
  IR field or `.em` format change; x64, AArch64 and `thin_interp` run pads
  with their existing try/catch support. Code that has not reached a `defer`
  pays nothing; a function without `defer` lowers exactly as before.
- A defer that throws: its flag is cleared before it runs, so it never runs
  twice. The new value replaces the value in flight, the remaining pending
  defers of the exited blocks still run (a pad whose later defers can throw
  re-installs itself first), and propagation continues with the newest value.
  The same applies when a defer throws during a normal exit, `return`, `break`
  or `continue`: the remaining pending defers run, the exception propagates,
  and the interrupted exit is abandoned.
- Runtime **traps still bypass defers**: division by zero, bounds, null or
  use-after-free, budget exhaustion, call-depth or catch-depth overflow,
  failed assertions, bad call targets and `UnhandledThrow` itself longjmp
  straight to the host checkpoint without running any pending defer and
  cannot be caught (this includes a trap raised by a defer that is running
  during unwinding).
- Limits and cost: each live unwind pad holds one `context_t::catch_bufs`
  entry, so at most `MAX_CATCH_DEPTH` (256) pads and `try` handlers can be
  active at once; deeper recursion through such blocks traps with
  `StackOverflow` ("try/catch nesting exceeded MAX_CATCH_DEPTH"). Unwinding
  charges no budget beyond the work of the defers it runs, and `call_depth` is
  restored as for any catch. A function containing a pad is, like any
  try/catch function, not register-allocated, and the loop passes skip it.
- Coroutines and threads have their own catch stacks: a throw never crosses a
  coroutine or thread boundary (an uncaught throw inside a coroutine runs that
  coroutine's pending defers and ends the coroutine; it does not raise
  `UnhandledThrow` in the resumer, which receives 0 - pre-existing behaviour). A suspended coroutine that is
  destroyed does not run its pending defers.
- The self-hosted preview compiler runs only the throwing function's own
  pending defers (down to its innermost enclosing `try`); it does not run
  defers of intermediate or catching frames, nor the remaining defers when a
  defer throws.

## 14. What "prove it compiles" means for v0.1 (acceptance criteria)

Concrete, testable claims the v0.1 milestone (../planning/DESIGN.md Section 9) must
satisfy before moving on, restated here in codegen terms:
1. A hand-built IR for `fn add(a: i64, b: i64) -> i64 { return a + b;
   }` produces a byte sequence that, when copied into an
   executable page and cast to `int64_t(*)(int64_t,int64_t)` and
   called with `(3, 4)` via the *real* Win64 CC (i.e. called directly
   from C++, no wrapper), returns `7`.
2. The same for an `f64` version using `xmm0`/`xmm1` and `addsd`,
   proving the float register/convention path independently from the
   int path.
3. A function with a forward `jmp`/`jcc` over an `if` with no `else`
   (label bound *after* the branch is emitted) round-trips correctly
   - proves the two-pass fixup system (Section 4) actually works, not just
   the straight-line case.
4. A function that needs to spill (contrived: many simultaneously
   live locals in one expression) still produces correct results  - 
   proves Section 5's spill path, not just the happy "everything fits in
   registers" case.
5. A recursive function (e.g. naive fibonacci) compiled through the
   dispatch-table call path (Section 7) and invoked from the host produces
   the correct result - proves indirection works for the harder
   "callee is also the caller" case before relying on it for hot
   reload later.

These five are the actual measurable definition of "fully compile our
scripts into actual x86-64" for the purposes of this pass; anything
not listed here (structs, slices, natives) is proven in later
milestones per ../planning/DESIGN.md Section 9, using the same encoder and fixup
machinery specified above (no new mechanism needed for those, only
new IR shapes lowering into the instructions already defined in Section 3).

The shipped runner also executes the expanded criteria in Section 15
(full-ISA byte-exact coverage + `.em` round-trip), added with the
`.em` bundling format between v0.1 and v0.2.

## 15. v0.1 acceptance suite (expanded)

The original v0.1 gate is Section 14 (five criteria). Two further tests
shipped with the `.em` bundling format and the full-encoder coverage
proof, between v0.1 and v0.2. They are recorded here rather than
folded into Section 14 so Section 14 stays an accurate historical claim about the
original gate.

### 15.6 Full Section 3 ISA byte-exact encoder coverage

Emits every instruction in the Section 3 subset once and asserts the
produced bytes match the spec's reference encodings exactly. Covers
the GP-integer table (mov r64/imm64, imm32 sign-extended, imm32
zero-extended, the smart shortest-form encoder, mov r,r, mov r↔mem,
add/sub/imul, cqo/idiv, and/or/xor, not/neg, shl/shr/sar, cmp/test,
push/pop, setcc, movzx/movsx/movsxd), the control-flow table
(jmp/jcc/call via label rel32 fixups, call r11, ret, nop), and the
SSE-scalar-double table (movsd x/x and x↔mem, addsd/subsd/mulsd/divsd,
comisd, cvtsi2sd r64→x, cvttsd2si x→r64, pxor). The expected byte
vector is built independently of the encoder and compared for
equality; on mismatch the runner dumps both sequences and the first
differing byte. This proves the whole encoder is correct, not just
the subset the five Section 14 tests touch.

### 15.7 `.em` serialize → load → run round-trip

Proves the bundling path (`../BUNDLING_AND_EM_MODULES.md` Section 2): a
JIT-built function is serialized to a `.em` file, reloaded, and the
loaded code runs identically to the JIT'd version - one execution
path, no interpreter fallback.

Concretely: build fib with the external-reloc encoder form
(`mov_r_imm64_external`, Section 2.4 - emits the same `REX.W + 0xB8+r +
imm64` bytes but with zero placeholder imm64 bytes and an
`AbsFixup{kind=DispatchTableBase}` recorded on the label/patch
system). Capture the post-`resolve_fixups` bytes *before* publishing
the exec page (the serializer needs a clean copy). Build an
`EmModule` (one function record: fib, slot 0, the captured code,
empty rodata, relocs from `lp.abs_fixups()`), `write_em_file` it to
`fib_roundtrip.em`, `load_em_file` it back into a `LoadedModule`.
The loader allocates the loaded module's own dispatch table and
globals block, copies the code into a fresh exec page, and repoints
each `EmReloc`'s 8-byte imm64 placeholder at the loaded module's own
dispatch-table base (kind 0) or globals base (kind 1). Call the
loaded entry as `int64_t(*)(int64_t)` and assert fib(0,1,2,3,10) ==
(0,1,1,2,55), matching the JIT'd fib.

The format contract is `src/em_file.hpp` (magic `0x454D424C` "EMBL",
version 1, 40-byte header, per-function records with code/rodata/relocs,
globals block, name directory). `EmReloc{offset, kind}` mirrors
`AbsFixup::Kind` (Section 4) so a `static_cast<uint8_t>` round-trips
losslessly through the file. v0.1 coverage is single-function (fib),
no globals, no rodata; the GlobalsBase reloc path, multi-function
dispatch tables, and rodata RIP-relative on a loaded page are
code-complete in `em_loader.cpp` but untested pending the v0.2 parser
(correct by inspection; see `../BUNDLING_AND_EM_MODULES.md` Section 2.5).

## 16. First-class struct / aggregate lowering (2026-07-10)

The 2026-07-10 first-class struct / aggregate pass (`../ROADMAP.md` SHIPPED)
added four codegen features that remove the Win64 hidden-pointer struct ABI
restrictions and add the array-literal and aggregate-global surfaces. Each is a
lowering into the instructions and frame/global machinery already specified
above (no new instruction class); each is pinned by a non-circular regression
(see the test pointers in `../ROADMAP.md`'s SHIPPED entry). This section specifies
the lowering contract; the type-system contract is in `TYPE_SYSTEM.md` §12.

### 16.1 Struct-literal return hidden-temp lowering

A fn `return V3{...};` (a `ReturnStmt` whose value is a `StructLit` of the
return type) lowers differently from the two pre-existing struct-return shapes:

- **Named-local return** (pre-existing): the return value is a `let`'d struct
  local already living in the frame. The epilogue copies the local's bytes from
  its frame address `[rbp - local_off]` to the incoming hidden return pointer
  (passed in `rcx` per §1, stored in the frame at entry): `copy_struct_to_ptr(
  hidden_ret_ptr, [rbp - local_off], struct_size)`.
- **Forwarding-call return** (pre-existing): the fn tail-returns another
  struct-returning call's result by forwarding the hidden return pointer — the
  callee writes through the caller's hidden pointer directly, no copy. (§8's
  hidden-pointer convention; the forwarding call passes `rcx` = the caller's
  hidden ptr.)
- **Struct-literal return** (new): the return value is a `StructLit` with no
  existing frame slot. Codegen synthesizes a **compiler-hidden temp frame
  slot** (`alloc_struct_temp`, named `__tmp$N` with a per-fn counter so temps
  never collide with user identifiers or each other), materializes the literal
  into it via `store_value_to_memory` per field, then `copy_struct_to_ptr`s
  from the temp `[rbp - temp_off]` to the incoming hidden return pointer. The
  temp is a plain caller-frame stack slot (no exec memory, no register-
  convention change), so ABI correctness is unchanged. A `count_struct_temps_block`
  prescan walks the fn body, sums all struct-temp bytes, and pre-reserves them in
  `FRAME_SIZE` (§2/§6) so a temp never overflows the pre-sized frame — temps are
  reserved as the **sum** of all temp bytes across the fn (over-reserved but
  correct; a future optimization could compute max-simultaneously-live instead).

Contrast: the named-local return copies from a *user-declared* frame slot; the
struct-literal return copies from a *compiler-synthesized* temp; the
forwarding-call return copies nothing (it forwards the hidden ptr). All three
end with `rax = hidden_ret_ptr` (§1's struct-return convention).

### 16.2 Struct-by-value-arg temp lowering

A struct-by-value argument that is a **general expression** (a `StructLit` or a
struct-returning `CallExpr`, not a bare `Ident` local) lowers to an
alloc-temp + materialize + copy-bytes sequence, distinct from the named-local
arg path:

- **Named-local arg** (pre-existing): the arg is a `let`'d struct local. The
  arg-stash helper copies the struct's bytes from the local's frame address
  `[rbp - local_off]` into the call's arg-stash slot (the slot the callee will
  read, per §8's hidden-pointer or by-value struct-arg convention).
  In ThinIR the named local is first copied to a value temp when a later
  argument can write the local (or a call runs, or a later argument assigns through a slice view, while a view of it exists), so
  the argument keeps its value from when it was evaluated. That value temp is
  pooled: its GC words are zeroed right after the call instruction (never left
  pending in `stmt_gc_temps` past the temp's release), so a re-acquired slot is
  never cleared under its new occupant.
- **General-expr arg** (new): the arg is a `StructLit` or a struct-returning
  `CallExpr`. Codegen synthesizes a **distinct compiler-hidden temp**
  (`__tmp$N`, one per arg — never reused within a single call), materializes the
  struct into it (a `StructLit` via per-field `store_value_to_memory`; a
  struct-returning `CallExpr` via `lea rax, [rbp - temp];` + a recursive
  `eval_struct_returning_call` that writes the call's struct result *into the
  temp* through the temp's address as the hidden pointer — this nests safely
  because the inner call's frame is below the outer frame and `rbp` is stable
  across the inner call), then copies bytes from the temp `[rbp - temp_off]`
  into the arg-stash slot. The same `stash_struct_arg` helper handles all three
  arg shapes (Ident / StructLit / struct-returning CallExpr) at both the `eval()`
  and `eval_struct_returning_call()` arg-stash sites.
- **Per-arg distinct-temp requirement.** Each general-expr struct arg in a
  single call gets its own temp (`__tmp$0`, `__tmp$1`, …) — a temp is **never
  reused** within a call, because two args materializing into the same slot
  would clobber each other before the copy-to-stash completes. The per-fn
  counter guarantees distinctness; the `count_struct_temps_block` prescan sums
  them into `FRAME_SIZE`.

Contrast: the named-local arg copies from a user-declared frame address; the
general-expr arg copies from a compiler-synthesized temp that was materialized
first. Both end with the struct bytes in the arg-stash slot the callee reads.

### 16.3 Array-literal lowering

An `ArrayLit` lowers differently for the fixed-array and slice cases
(`TYPE_SYSTEM.md` §12.1):

- **Fixed-array literal** (`let arr: i64[3] = [10, 20, 30];`): codegen
  allocates the local's full array extent (`N * sizeof(T)` bytes at the
  local's frame offset, per §3), then emits one `store_value_to_memory` per
  element at `[rbp - base_off + i*elem_size]` for `i = 0..N-1`. This is the
  element-by-element store the v1 workaround (`arr[0] = 10; arr[1] = 20; …`)
  emitted by hand, now synthesized by the compiler for the literal. As of
  PR #221 (GA-LANG-10 Slices B & C), fixed arrays `T[N]` are passed and
  returned by value across script calls (hidden-pointer aggregate ABI in
  ThinIR x86-64/ARM64/interp, the Win64 tree-walker, and WASM), and inline
  fixed-array literals `[a, b, c]` are lowered directly in script call-argument
  and `return` positions (`TYPE_SYSTEM.md` §12.1). Direct repeat literals
  `[v; N]` in arg/return position and discarded fixed-array calls remain
  rejected by sema; native calls still reject fixed-array by-value arguments.
- **Slice literal** (`let s: i64[] = [1, 2, 3];`): codegen allocates the 16-byte
  slice slot `{ptr, len}` at the local's frame offset, **plus a separate backing
  temp** (`__arrtmp$N`, distinct from the `__tmp$N` struct-temp family by name
  prefix and counter so the two temp families never collide). It materializes
  the elements into the backing temp via per-element `store_value_to_memory`,
  then stores `ptr = lea [rbp - back_off]` (the address of the backing temp) and
  `len = count` into the slice slot. The backing temp lives in the frame for the
  whole fn (the slice's `ptr` points at it; it survives across calls), so a slice
  literal passed as an arg or returned is valid for the callee's lifetime within
  this fn — the same over-reserved-but-correct discipline as the struct temps.
- **Slice ArrayLit as a general expression** (arg or return): the `eval()` path
  materializes the backing into a temp and yields the slice ABI `{rax = ptr,
  rdx = len}`, so the existing 2-word slice-arg path (§8: a slice is two
  consecutive arg slots, ptr then len) and the slice-return path both work for a
  slice literal passed as an arg or returned — no new ABI slot, just the
  materialization. A `count_arr_temps_block` prescan (mirroring the struct-temp
  prescan) pre-reserves the backing-temp bytes in `FRAME_SIZE`.

### 16.4 Aggregate global codegen

The globals block is no longer a flat `i64[]` of 8-byte scalar slots; it is a
**typed block** with per-global offset and size (`TYPE_SYSTEM.md` §12.2):

- **Typed global table.** Each global has an `offset` and `size` in the block,
  with **8-byte alignment** for every slot. A scalar = 8 bytes; a **slice = 16
  bytes** (the `{ptr, len}` pair, §4); a **struct** = its tightly-packed Ember
  size (§2); a **fixed array** = `N * sizeof(T)` (§3). The block's total size is
  the sum of all per-global sizes rounded to 8-byte alignment.
- **Global load/store addressing.** A global identifier load/store addresses
  the slot at `[globals_base + offset]` — the **typed per-global offset**, not
  the old `[globals_base + i*8]` flat-index form. A scalar global is an 8-byte
  load/store (unchanged). A **slice global** is a 16-byte load/store (ptr at
  `[base+offset]`, len at `[base+offset+8]`). A **struct global** by-value copy
  reads `struct_size` bytes from `[globals_base + offset]` — the same
  `copy_struct_to_ptr` / by-value-copy machinery §16.1/§16.2 use for locals, now
  reading from the typed global slot. This is the c1↔c3 interaction: c1 made a
  general-expr struct arg work (materializing a temp); c3 made a struct global
  readable as that arg's source (`useit(cfg)` reads `cfg`'s struct bytes from
  `[globals_base + cfg_offset]`).
- **Load-time initializer folding.** The host's `eval_global_initializers`
  writes the const-folded struct/array/slice initializer into the typed block at
  load (§12.2's const-initializer-folding rule: a non-const field/element
  initializer folds to zero for that field/element). A struct global's fields
  are written at `[globals_base + offset + field_off]`; a fixed-array global's
  elements at `[globals_base + offset + i*elem_size]`; a slice global's `ptr`
  (a relative pointer into the module's own backing) and `len` at the 16-byte
  slot. This runs once at module load, before any fn call; the typed block is
  then read by the per-global-offset load/store addressing above at runtime.
- **`.em` round-trip.** The typed globals block is serialized with its per-global
  offsets/sizes and the const-folded initializers baked in. On `.em` load, the
  loader lays out the loaded module's globals block at the same offsets, so a
  `[globals_base + offset]` load/store in the loaded code reads the same field.
  A **slice global's** 16-byte `{ptr, len}` carries a **relative pointer** into
  the module's own rodata/globals backing; the loader **relocates** that
  relative pointer to the loaded module's own backing store (the `EmReloc` kind
  for a slice-global's ptr field), so the slice's `ptr` is valid in the loaded
  process. This is the slice-`.em`-relocation path; `aggregate_global_test`
  probe [8] pins it (slice global `.em` round-trip with relative-ptr
  relocation), green.

## 17. `for-each` lowering (2026-07-11)

`for (x in iter)` (Tier 1, `ForEachStmt`) desugars to a while loop. The
iterable() hook recognizes two iterable kinds (sema selects the branch and
records it on `ForEachStmt::array_elem_ty`; codegen reads that field):

- **slice T[]** — `array_elem_ty` is null; the slice path runs (the original
  shipped lowering, 17a below). The iterable must be a slice `T[]`; `x` gets
  the element type.
- **array<T> handle** — `array_elem_ty` is set (u8/f32/i64, inferred by sema
  from the `array_new` elem_size); the array path runs (the iterable() hook's
  array case, 17b below). The iterable is an opaque i64 handle that sema has
  PROVEN comes from the array extension (an inline `array_new` call or a `let`
  tagged at its declaration — a bare i64 that isn't a provable array handle is
  rejected, so `for (x in 42)` stays an error). `x` gets the inferred element
  type.

Both lowerings run in the tree-walker only — the IR backend marks a function
using for-each as `non_serializable` (falls back to the tree-walker), so this
section describes the only shipped lowering(s).

### 17a. slice for-each (the shipped path)

Frame layout (one set of compiler-hidden locals per for-each, uniquely named
with a per-function counter so nested for-each never collide):
- `__fe_ptr$N` — an i64 slot holding the slice's `ptr`.
- `__fe_len$N` — an i64 slot holding the slice's `len`.
- `__fe_idx$N` — an i64 slot holding the current index (starts at 0).
- `x` — the loop variable slot, sized to the element type's `value_bytes`
  (≤8 bytes; a struct element is loaded as its first word — a scalar slot,
  full-struct for-each is a future enhancement).

Emission:
1. Evaluate the iterable expression → `rax = ptr`, `rdx = len` (the slice ABI,
   §8). Store `ptr` to `__fe_ptr$N`, store `len` to `__fe_len$N`, store
   immediate `0` to `__fe_idx$N`.
2. **Loop top** (`top` label): load `idx` and `len` into `rax`/`rdx`, `cmp rax,
   rdx`, `jcc ge, end` (signed compare — index < len continues). This is the
   bounds check: an index ≥ len exits the loop.
3. **Element load.** Load `ptr` into `rax`, `idx` into `rcx`. Compute the element
   address `rax = ptr + idx * elem_size`. For power-of-2 element sizes (1, 2, 4,
   8) use a SIB-scaled `lea` (`lea rax, [rax + rcx*scale]`); for non-power-of-2
   sizes (e.g. 12 for a 3-float struct) use `imul rcx, elem_size; add rax, rcx`
   (the C2 fix — the old `shl`-based scale miscompiled non-power-of-2 element
   sizes). Load the element (≤8 bytes via `load_elem_to_rax` at the element
   width) and store it to `x`'s frame slot.
4. **Body.** Execute the loop body. `break` lowers to `jmp end`; `continue`
   lowers to `jmp latch` (the back-edge).
5. **Latch** (`latch` label): load `idx`, `add rax, 1`, store back to `idx`.
   Emit the per-frame budget check (`emit_budget_check(block_cost(body),
   "budget exceeded at for-each back-edge")`) at the back-edge, then `jmp top`.
6. **End** (`end` label): fall through to whatever follows the for-each.

### 17b. array-handle for-each (the iterable() hook, array case)

The loop shape mirrors 17a but uses the array extension's length + typed-get
natives instead of ptr+len indexing. `array_get_*` is selected by the inferred
`array_elem_ty`: u8 → `array_get_u8`, f32 → `array_get_f32`, i64 →
`array_get_i64`.

Frame layout:
- `__fe_h$N`   — an i64 slot holding the array handle.
- `__fe_len$N` — an i64 slot holding `array_length(h)`.
- `__fe_idx$N` — an i64 slot holding the current index (starts at 0).
- `x` — the loop variable slot (an 8-byte scalar slot per `local_width_bytes`,
  the same as any scalar local; `store_slot` writes the native's result at the
  element width).

Emission:
1. Evaluate the iterable expression → `rax = handle` (the i64 from an Ident
   or an inline `array_new` call). Store it to `__fe_h$N`.
2. `len = array_length(h)`: `sub rsp, 32` (Win64 shadow space; rsp is 16-aligned
   in the body), load the handle into `rcx`, `emit_counted_named_native`
   (`array_length`), `add rsp, 32`; store `rax` to `__fe_len$N`.
3. Store immediate `0` to `__fe_idx$N`.
4. **Loop top** (`top`): load `idx` and `len`, `cmp`, `jcc ge, end` (same
   bounds check as 17a step 2).
5. **Element load.** `sub rsp, 32`, load `h` into `rcx` and `idx` into `rdx`,
   `emit_counted_named_native` (`array_get_*`), `add rsp, 32`. The result is in
   `rax` (u8/i64) or `xmm0` (f32); `store_slot(var_off, elem_ty)` writes it to
   `x`'s slot (normalize_rax + 8-byte mov for ints, movss_mem_xmm for f32).
6. **Body / latch / end** — identical to 17a steps 4–6 (same `break`/
   `continue` targets, same back-edge budget check).

The native calls use the same counted-call wrapper (`emit_counted_named_native`)
as ordinary script-issued native calls, so the call-depth guard and the
native-binding fixup apply. The 32-byte shadow `sub`/`add` is balanced per call
and 16-aligned, matching the existing direct-native-call idiom (operator
overloads, string-conversion natives).

## 18. `match` lowering (2026-07-11)

`match (expr) { pattern => body, ... _ => default }` (Tier 1, `MatchStmt`)
lowers to a per-arm compare-and-branch cascade — like `switch` (§12) but with
no fallthrough and no `break` (each arm is a separate branch that jumps to the
exit). The subject must be an integer or bool (sema rejects other types,
`TYPE_SYSTEM.md` §13); patterns are integer/bool literals or the `_` wildcard.
The lowering runs in the tree-walker only — the IR backend marks a function
using match as `non_serializable` (falls back to the tree-walker), same as
for-each.

Emission:
1. Evaluate the subject expression → `rax`, then `mov r10, rax` to hold the
   subject in a volatile register across the compare cascade (the cascade
   re-evaluates each pattern into `rax` and compares against `r10`).
2. **Allocate one label per arm** (`arm_labels[i]`) plus an `end_label`. Record
   the wildcard arm's index (there is at most one `_` — sema rejects a second).
3. **Compare cascade.** For each non-wildcard arm `i`, in source order:
   evaluate the pattern expression → `rax`, `cmp r10, rax`, `jcc e, arm_labels[i]`
   (jump to that arm's body on match). This is a linear cascade (the sparse form
   of §12's switch lowering); match does not use a jump table even for dense
   integer pattern sets (v1 keeps it simple — a future refinement could pick
   the jump-table form for dense integer patterns).
4. After the last non-wildcard compare, `jmp` to the wildcard arm's label if one
   exists, otherwise `jmp end_label` (no match + no wildcard = no-op, falls
   through to whatever follows the match).
5. **Arm bodies.** For each arm `i` (including the wildcard): bind `arm_labels[i]`,
   push a loop context with `end_label` as the break target (so `break` inside
   an arm body breaks out of the enclosing loop or switch, NOT the match — match
   is break-only in the sense that an arm body's `break` targets the nearest
   enclosing loop/switch, never the match itself), execute the arm body, then
   `jmp end_label` (no fallthrough — each arm jumps to the exit). Pop the loop
   context.
6. **End** (`end_label`): fall through to whatever follows the match.

Pattern-type checking (sema, `TYPE_SYSTEM.md` §13): each non-wildcard pattern
must be a literal constant (`IntLit` or `BoolLit`) whose type matches the
subject (same type, or both integer — an `i32` pattern against an `i64`
subject is accepted since both are integer). The compare cascade therefore
compares bit patterns of the same width. `match` does not guarantee
exhaustiveness in v1 — a match with no wildcard and no matching arm falls
through to the exit (no-op), which is correct for a non-exhaustive match (the
ROADMAP notes struct destructure + guards as a later refinement).
