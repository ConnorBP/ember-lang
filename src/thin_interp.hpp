// thin_interp.hpp — WASM W0: the ThinIR interpreter API.
//
// WASM has no user-allocated executable memory (no PROT_EXEC pages, no JIT),
// so the WASM backend is a C++ INTERPRETER that walks a lowered ThinFunction
// instead of emitting native code. This is "emit_arm64 but in C++" — strictly
// easier (no ABI marshaling, no regalloc, no relocations, no encodings). The
// interpreter mirrors src/thin_emit_arm64.cpp's SEMANTICS exactly: every
// ThinOp produces the same value emit_arm64 would compute.
//
// W0 builds the interpreter NATIVELY (macOS ARM64, Apple Clang) ALONGSIDE the
// JIT and validates it produces the same results as emit_arm64. Emscripten/
// wasi-sdk comes in W1 (a later task) — do NOT add Emscripten now. The
// interpreter is ADDITIVE: it does not touch the JIT path (no existing src/
// files are modified to add it).
//
// DESIGN (see the W0 section of docs/planning/WASM_PROGRESS.md for the full
// write-up):
//
// • VReg model — frame-buffer, mirroring emit_arm64. The interpreter maintains
//   a `vregs[VReg] -> {frame_off, type}` map (built lazily as producing
//   instrs execute: a producing instr with dst != 0 + meta.frame_off != 0
//   records the dst's home frame slot). Reading a src vreg reads from its
//   frame slot (width-normalized per its type); writing a dst vreg writes to
//   its frame slot. VRegs with frame_off == 0 (emit_arm64's "trust x9"
//   fallback — rare in well-formed lowering) fall back to a vreg→value table.
//   This is emit_arm64's load_int_vreg / pin_int_dst model translated to C++.
//
// • Frame — a `frame_size` byte buffer. LoadFrame/StoreFrame access it at
//   meta.frame_off (a negative offset; use frame_base + frame_off).
//   CopyBytes memmoves within it. Struct/array temps live in it at their
//   frame offsets. Scalar slots are 8 bytes (mirrors emit_arm64's
//   frame_load64/frame_store64); narrow element loads/stores honor meta.width.
//
// • Calls — recursive interpret_thin. CallScript: look up dispatch[slot] ->
//   ThinFunction*, marshal args from the caller's vregs/frame into the
//   callee's arg-word array, recurse, place the result. CallNative: resolve
//   by meta.native_name from ctx.natives, marshal, call the fn_ptr via a
//   typed dispatcher (inspects the NativeSig), return. CallIndirect /
//   CallCrossModule: the handle-based dispatch (bit-63 cross-module), mirroring
//   emit_arm64's emit_indirect_call / emit_cross_module_call.
//
// • Traps — a C++ exception (struct InterpTrap { TrapReason reason; }) thrown
//   on a trap, caught at the top-level interpret_thin call (or at TryCatch
//   boundaries for in-language catch). The WASM build (-fno-exceptions) will
//   swap this to setjmp/longjmp or error-code return; for the NATIVE
//   validation build, C++ exceptions are fine. The trap policy is isolated
//   behind EMBER_INTERP_TRAP_THROW / EMBER_INTERP_TRAP_RAISE macros so it can
//   be swapped without touching the interpreter loop.
//
// • Try/catch — pc-restore + call_depth-restore, NOT libc longjmp (the audit's
//   CRITICAL correction). The interpreter saves (block index, instr index,
//   call_depth) at TryCatch; Throw restores them + jumps to the catch entry
//   (the block at meta.slot). CatchCleanup pops the catch stack. CatchEntry
//   loads the thrown value into the catch_name slot (meta.frame_off). A
//   per-invocation catch-stack is maintained. Unhandled throw -> trap
//   (UnhandledThrow).
//
// • GC shadow-stack linkage (W2 testing, but the HOOK is built now) — on entry
//   to a fn with thf.frame.gc_ptr_frame_offs non-empty, the interpreter
//   allocates a GcFrameRecord, sets its map to the gc_ptr_frame_offs, links it
//   onto ctx->gc_frame_head; on exit, unlinks. This lets gc_collect() during
//   an interpreted lambda-using script find the roots (the collector walks the
//   gc_frame_head chain via ext_gc's trace callback).
//
// • Coroutines — STUB for W0. The design (paused interpreter frame
//   {ThinFunction*, pc, frame copy, call_depth}; yield = save + return; resume
//   = re-enter) is noted in the progress doc; full coroutine support is deferred.
//
// See src/thin_interp.cpp for the implementation + src/thin_emit_arm64.cpp for
// the reference semantics being mirrored.
#pragma once
#include "thin_ir.hpp"       // ThinFunction, ThinOp, ThinMeta, ...
#include "context.hpp"       // context_t, TrapReason
#include "codegen.hpp"       // CodeGenCtx (for natives/structs/globals/...)
#include "sema.hpp"          // NativeSig, StructLayoutTable
#include "gc_roots.hpp"      // gc::GcFrameRecord, GcFrameMap

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ember {

// A trap raised by the interpreter. Thrown as a C++ exception in the native
// build (EMBER_INTERP_TRAP_THROW); the WASM build will swap the policy to
// setjmp/longjmp or error-code return. Caught at the top-level interpret_thin
// call (sets ctx->last_trap + returns a sentinel) or at TryCatch boundaries
// (restores to the catch entry). The `reason` matches TrapReason.
struct InterpTrap {
    TrapReason reason = TrapReason::None;
    std::string detail;
    Loc loc{0, 0};   // source line/col of the trapping instruction (0 = unknown)
    // GA-DIAG-04 (only filled under CodeGenCtx::debug_trap_locs): the frame
    // that stamped `loc`, its callers (innermost first, {call-site loc, fn}),
    // and the bounds-check operands. The pointers are valid while the
    // ThinFunctions the interpreter ran are (record_interp_trap copies names).
    const ThinFunction* fn = nullptr;
    std::vector<std::pair<Loc, const ThinFunction*>> callers;
    bool callers_truncated = false;
    uint8_t n_ops = 0;
    bool ops_unsigned = false;
    int64_t ops[3] = {0, 0, 0};
    InterpTrap() = default;
    InterpTrap(TrapReason r, std::string d = {}) : reason(r), detail(std::move(d)) {}
};

// The interpreter's dispatch table: slot -> ThinFunction*. For CallScript /
// CallIndirect (intra-module), the interpreter indexes this by slot. For
// CallCrossModule, see interpret_thin's `cross_module_tables` param (a
// mod_id -> dispatch-table map); null = no cross-module calls.
using InterpDispatch = std::vector<const ThinFunction*>;

// Per-module handle-records for CallIndirect cross-module handles (bit 63).
// Each record is {dispatch_base (InterpDispatch*), allowlist bytes, slot_count}.
// Mirrors emit_arm64's module_handle_records_base table (the JIT bakes raw
// ptrs; the interpreter uses this struct). Null entries = module not wired.
struct InterpHandleRecord {
    const InterpDispatch* dispatch = nullptr;  // target module's dispatch table
    const std::vector<uint8_t>* allowlist = nullptr;  // bit per slot (set = registered)
    int64_t slot_count = 0;
};
using InterpHandleRecords = std::vector<InterpHandleRecord>;

// The cross-module dispatch map: mod_id -> the target module's InterpDispatch.
// Used by CallCrossModule (meta.mod_id + meta.slot). Null = no cross-module.
using InterpCrossModuleTables = std::vector<const InterpDispatch*>;

// ─── the interpreter entry points ───
//
// All overloads allocate a frame_size byte buffer, place the incoming args
// into the callee's frame per thf.frame.params (one int64_t word per param;
// slices consume 2 consecutive words {ptr, len}; struct/array params consume
// 1 word holding a const void* to the struct bytes — the interpreter memcpys
// value_bytes(ty) bytes into the frame slot; floats are bit-cast into the
// word), walk blocks from block 0, execute instrs, follow the term, and
// return the result.
//
// `struct_ret_dest` — when thf.frame.returns_struct_by_ptr, the caller
// provides a buffer the callee writes the struct result into (the hidden
// return-ptr). Null = no struct return (the fn does not return a struct).
// Calling a struct-returning function with a null buffer traps BadCallTarget
// (it never writes through address 0). `nargs` must equal the callee's
// parameter word count exactly; a mismatch traps BadCallTarget.
//
// Traps: a trap throws InterpTrap (native build) which is caught at the
// top-level call; the caught trap sets ctx->last_trap + ctx->last_error and
// returns 0 (for the i64/f64 overloads). No InterpTrap or host C++ exception
// ever escapes an entry point. On a trap the entry point restores
// ctx->call_depth and ctx->catch_depth to their values at entry, so the same
// context_t can be reused for the next call without reset_for_call() (the
// JIT host path still needs reset_for_call(), see codegen.hpp).
// ctx->thrown_value is left as the trap left it.
//
// Every script call (CallScript / CallIndirect / CallCrossModule) checks the
// callee's declared parameter word layout + return shape against the call
// site and traps BadCallTarget on a mismatch (security audit K1).
//
// String-literal copies (ConstStringRef / StringDecrypt) are private to each
// (literal, recursion depth) and live until the OUTERMOST entry point on the
// thread returns (a native->script re-entry shares the running set). A slice
// to one must not be kept past that call (sema keeps literal slices
// frame-local). Malformed IR — a read of a never-defined VReg, a scalar
// frame load/store (LoadFrame / StoreFrame / param placement) outside the
// frame — traps IllegalInstruction; so do a by-value struct parameter, a
// struct call argument or a struct-return destination slot that does not fit
// the frame (round 2), and a StoreGlobal of a slice/lambda pair with no
// meta.type (round 2, RC40: ambiguous K2 rebase; ARM64 refuses it at compile
// time). Other address-forming ops (FieldAddr, CopyBytes) still trust the
// lowering's frame offsets.
//
// Parameters are NOT pre-seeded as VRegs 1..N (round 2, RC40 / F21, as on
// ARM64): IR reads a parameter with a LoadFrame of its slot (all the lowering
// emits); hand-built IR must do the same. A use of an undefined VReg that
// happens to share a parameter's number traps IllegalInstruction instead of
// reading the (script-chosen) argument.
//
// Struct classification (round 2, TC5 / F32): only a by-value struct type
// (prim Void + struct_name, not slice / lambda / fn handle / array) whose
// name is in ctx.structs takes the struct convention / layout size; an
// opaque handle (prim I64 + struct_name) is a plain one-word scalar.

// A run is one entry from the host with everything that starts again below it. At the first use in a run the interpreter makes sure that a
// function is still the one its tables were made for, and that a native is still bound as it was: a walk over the function's blocks and a search
// by name, every time. A host that never changes either once a module stands makes an InterpEpoch with the module and holds it at every entry:
// then that is done once. It promises that neither the functions nor the table of the natives change as long as it uses the same epoch (a pass
// that edits a function calls ThinFunction::invalidate_interp_side all the same).
class InterpEpoch {
public:
    InterpEpoch();
    uint64_t no;
};
class InterpHold {   // all entries of this thread while it lives belong to the epoch
public:
    explicit InterpHold(const InterpEpoch& e);
    ~InterpHold();
    InterpHold(const InterpHold&) = delete;
    InterpHold& operator=(const InterpHold&) = delete;
private:
    uint64_t before_;
};

// For tests. With the audit on, every function is checked when it is decoded (interp_bc::audit: operands, jumps, tables), and the program ends with
// a message (exit code 99) when something is wrong. A fault (interp_bc::BcFault, 0 = none) makes the decoder wrong in one place: the comparison of
// the back ends, or the audit, must then fail. Functions that were decoded before keep what they have. Neither does anything in the web modules.
void interp_set_audit_for_test(bool on);
void interp_set_fault_for_test(int fault);
// Why every operation of `f` runs on its general handler (several times slower), or "" when the function is decoded. Nothing is kept: for tests and
// tools that count such functions (console_run and backend_conf_runner with --interp-audit).
std::string interp_canonical_reason(const ThinFunction& f, bool use_gc_env);

// Call a script fn returning i64 (int/bool/fn-handle/string-handle). Returns
// the i64 result, or 0 if a trap was caught at the top level (ctx->last_trap
// is set). `args` is one int64_t word per param (slices = 2 words, structs =
// 1 word = const void*). `nargs` is the word count.
int64_t interpret_thin_i64(const ThinFunction& thf,
                           const InterpDispatch& dispatch,
                           const CodeGenCtx& ctx,
                           context_t* ectx,
                           const int64_t* args, size_t nargs,
                           void* struct_ret_dest = nullptr,
                           const InterpCrossModuleTables* cross_module_tables = nullptr,
                           const InterpHandleRecords* handle_records = nullptr);

// Call a script fn returning f64 (float). The float result is returned as a
// double. Same arg convention.
double interpret_thin_f64(const ThinFunction& thf,
                          const InterpDispatch& dispatch,
                          const CodeGenCtx& ctx,
                          context_t* ectx,
                          const int64_t* args, size_t nargs,
                          void* struct_ret_dest = nullptr,
                          const InterpCrossModuleTables* cross_module_tables = nullptr,
                          const InterpHandleRecords* handle_records = nullptr);

// Call a script fn returning void. Same arg convention.
void interpret_thin_void(const ThinFunction& thf,
                         const InterpDispatch& dispatch,
                         const CodeGenCtx& ctx,
                         context_t* ectx,
                         const int64_t* args, size_t nargs,
                         void* struct_ret_dest = nullptr,
                         const InterpCrossModuleTables* cross_module_tables = nullptr,
                         const InterpHandleRecords* handle_records = nullptr);

// A recoverable-trap variant (mirrors emit_arm64_test's call0_safe): a trap
// (or a host C++ exception, reported as BudgetExceeded) is caught and recorded
// on ectx->last_trap/last_error. Sets *trapped = true and returns the trap
// reason ordinal if one fired; otherwise returns the i64 result. No setjmp
// checkpoint is involved — the C++ exception is the recovery mechanism.
// For the tests: the bytes of this thread's interpreter arena that are in use (0 when no interpretation is running).
size_t interp_arena_in_use_for_test();

int64_t interpret_thin_i64_safe(const ThinFunction& thf,
                                const InterpDispatch& dispatch,
                                const CodeGenCtx& ctx,
                                context_t* ectx,
                                const int64_t* args, size_t nargs,
                                bool* trapped,
                                void* struct_ret_dest = nullptr,
                                const InterpCrossModuleTables* cross_module_tables = nullptr,
                                const InterpHandleRecords* handle_records = nullptr);

// The source location (1-based line/col; 0/0 = unknown) of the instruction that raised
// the last trap caught by a top-level entry point on this thread. Valid right after an
// entry point reported a trap.
// True when the interpreter's TYPED native list (the only native call in WebAssembly, where a call through a pointer must
// match the callee's types exactly) has a shape for this native. Natively a shape the list lacks is still called, by the general
// call (native_call_generic.hpp); the conformance tests ask this so that a native no web build could call is found at once.
// Only the shape is asked: nothing of the native is called.
bool interp_native_shape_typed(const NativeSig& sig);

Loc interp_last_trap_loc();
// The index and the length of the last interpreted bounds check that stopped (false when the last stop was another kind).
bool interp_last_trap_ops(int64_t* a, int64_t* b);

} // namespace ember
