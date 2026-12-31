// ember execution context (docs/spec/SAFETY_AND_SANDBOX.md Section 2/Section 3/Section 4).
//
// The non-local abort primitive + the two quantity budgets (coarse execution
// budget, combined script/native call-stack depth). A host that requires
// recoverable traps establishes a checkpoint (setjmp) before entering JIT'd
// code; any trap (bounds check,
// budget exhaustion, stack overflow, @obf_keyed gate mismatch, bad call target)
// calls the host-provided trap stub, which longjmps back to that checkpoint.
// The raw B1 helpers ember_call_void/ember_call_i64 only install r14 and call;
// they do NOT reset this context or establish a recoverable checkpoint. Manual
// setjmp/has_checkpoint management (as in ember_cli), or a host safe-call
// wrapper providing it, is required.
//
// context_t currently stores one host-managed checkpoint (one jmp_buf).
// A nested checkpoint stack remains deferred; hosts use single-call-per-entry
// discipline and manage has_checkpoint around each raw B1 thunk invocation.
//
// THREAD-SAFETY (v1.0, Option D + B1): a context_t is NOT shared across
// threads. Each concurrent caller thread allocates its own context_t (private
// checkpoint/budget/combined depth); they share the dispatch table, JIT'd code,
// and module registry (all read-only after compile). The JIT'd budget/depth/trap
// reads go through a context pointer passed per-call (CodeGenCtx::use_context_reg),
// so one compiled body serves N per-thread contexts — no per-context recompile.
// The host's raw B1 thunk sets the context register before entry; script-to-script
// calls forward it (callee-saved). SAFETY §8 + HOT_RELOAD §5 document this
// multi-context model. Hot-reload participation is deliberately not stored in
// context_t: the host wraps each OUTER host-to-script call in the reloadable
// table's HotReloadDomain::ExecutionGuard. Nested script calls share that guard.
// This keeps contexts independent of domains and avoids a global registry.
//
// IN-CONTEXT THREADS (v1 Tier 4, `thread` addon): the residual case where a
// compute-heavy mod needs parallelism WITHIN ONE script context — two ember-
// calling OS threads sharing ONE context_t. The single checkpoint/budget/depth
// are not concurrently-safe, so context_t carries a coarse `call_mutex`. Every
// ember_call into this context (the host's outer call AND each spawned thread's
// call) locks it, serializing the script-side execution while the host + sibling
// threads run concurrently off-context. A spawned thread additionally saves +
// restores the per-call fields (budget/depth/catch/checkpoint) around its own
// call so the caller's in-progress state survives the interleaving (a thread_join
// releases the mutex while it waits, letting the spawned call run to completion).
// This is the coarse-grained-but-correct option; per-thread persistent copies of
// the fields remain a future refinement. The multi-context model above is
// unchanged and `call_mutex` is uncontended there (one context per thread).
//
// LAYOUT: the JIT-read fields (budget_remaining, call_depth, max_call_depth)
// are in a POD PREFIX at the top, so [ctx_reg + offsetof(field)] is POD-safe
// and stable across compilers (offsetof on the non-POD trailing std::string
// would be UB). context_offsets() below gives the exact byte offsets the
// codegen bakes into [r14 + off].
#pragma once
#include <cstdint>
#include <cstring>
#include <csetjmp>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>
#include "store_context.hpp"  // StoreQuota (per-context extension-store quota)
#include "gc_roots.hpp"  // ember::gc::GcFrameRecord, GcGlobalRoots (precise GC root scanning)

// Portable setjmp/longjmp for the host-managed trap-recovery checkpoint.
// The JIT'd try/catch mechanism uses a CUSTOM register save/restore (not libc
// jmp_buf), so this only affects the HOST-side checkpoint in context_t. On
// Windows/MinGW, __builtin_setjmp/__builtin_longjmp save+restore the FULL
// register file (including callee-saved r14/r15 + SSE) the JIT'd code and the
// C++ frame rely on; the MSVCRT setjmp/longjmp save fewer registers, which
// corrupts the caller's callee-saved state across a trap longjmp and crashes
// the host (SEGFAULT before/inside main). On Linux/Clang the jmp_buf type is
// __jmp_buf_tag[1] (incompatible with __builtin_setjmp's void**), so the
// standard setjmp/longjmp is used there. The macros resolve to the correct
// primitive per platform; all host checkpoint call sites use them.
#if defined(__GNUC__) && (defined(_WIN32) || defined(__MINGW32__) || defined(__MINGW64__))
  #define EMBER_SETJMP(buf) __builtin_setjmp(buf)
  #define EMBER_LONGJMP(buf, val) __builtin_longjmp(buf, val)
#else
  #define EMBER_SETJMP(buf) setjmp(buf)
  #define EMBER_LONGJMP(buf, val) longjmp(buf, val)
#endif

namespace ember {

namespace gc {
// A PARKED shadow-stack chain: the GcFrameRecord chain of a stack that holds
// live JIT frames but is NOT the stack currently executing on this context
// (a suspended coroutine). The owning extension (ext_coroutine) links one node
// per suspended stack into an intrusive list whose head slot it owns; the
// context points at that slot (context_t::gc_parked_chains) so the collector's
// context trace callback (ext_gc) walks every parked chain exactly like
// gc_frame_head. Not read by JIT code.
struct GcParkedChain {
    GcFrameRecord* head = nullptr;  // the parked stack's chain head
    GcParkedChain* next = nullptr;
    GcParkedChain* prev = nullptr;
};
} // namespace gc

// Default maximum simultaneously active script-issued calls (script or native,
// including native-to-script re-entry; docs/spec/SAFETY_AND_SANDBOX.md Section 4).
inline constexpr int32_t DEFAULT_MAX_CALL_DEPTH = 512;

// A trap reason, set by the trap stub before it longjmps to the host-managed
// checkpoint (the exception-as-data model, minimum form).
enum class TrapReason : uint8_t {
    None = 0,
    BoundsCheck,       // runtime slice/array index out of range
    BudgetExceeded,    // coarse budget hit zero at function entry/back-edge
    StackOverflow,     // combined script/native call depth reached its limit
    IllegalInstruction,// @obf_keyed CPUID-gate mismatch (V7) or other ud2
    DivByZero,         // integer / or % by zero (every backend, every build)
    BadCallTarget,     // v1.0 function-ref provenance guard: an i64 used as a
                       // call target wasn't a registered fn (REDSHELL guard #6)
    UnhandledThrow,    // Tier 4: a `throw` with no enclosing try/catch unwound
                       // to the host checkpoint (mirrors runtime_error severity)
    KeyedDispatchPadding, // Red 4 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md
                          // §7.3): a keyed-dispatch resolution selected an ABI-
                          // compatible padding/trap ordinal. The padding target
                          // does NOT compare a key (§7.3); it simply occupies a
                          // physical ordinal selected by the build permutation.
                          // A wrong route word that lands here is memory-safe
                          // (the entry is non-null finalized RX code) but
                          // semantically incorrect. The padding target does
                          // NOT fire the trap stub or longjmp: it records this
                          // reason in last_trap and RETURNS a neutral value
                          // (0 / {0,0} in every result register,
                          // module_layout.cpp ember_keyed_padding_trap_r14;
                          // F69). The calling script code continues with that
                          // neutral value; when the outer call returns, the
                          // safe keyed host API (ember_call_keyed_* and
                          // resolve_entry_keyed_leased, engine.cpp F150) sees
                          // last_trap == KeyedDispatchPadding and reports the
                          // call as trapped (ok=false, trapped=true, value 0)
                          // instead of returning the computed result.
    NullDeref,            // Tier 3 GC heap: null pointer dereference or
                          // use-after-free access to an explicitly deleted
                          // GC heap object (`delete p;`).
    IntegerOverflow,      // signed + - * neg ++ -- += -= *= result does not fit
                          // its type; checked (--debug) builds only.
    DivOverflow,          // signed MIN / -1 or MIN % -1 at the operand width;
                          // every build.
    OutOfMemory,          // an extension store exceeded its per-context byte or
                          // handle quota (store_context.hpp) or an allocation
                          // failed. Raised as a PENDING trap (see
                          // context_t::pending_trap): the interpreter traps at
                          // the native call, JIT code at the next budget check.
    AssertFailed,         // GA-LANG-08: `assert(cond)` / `assert(cond, "text")` saw a false condition
                          // (every build, every back end; the trap detail is "assertion failed[: text]").
    MissingReturn,        // a function with a result ran off the end of its body
                          // without returning (an enum value outside its
                          // variants slipped past an exhaustive match, ...).
                          // The detail names the function. Appended last so
                          // every serialised ordinal keeps its meaning.
};

// Highest valid TrapReason ordinal (deserializers reject anything above it).
constexpr uint8_t TRAP_REASON_LAST = uint8_t(TrapReason::MissingReturn);

// ---- GA-DIAG-04: where a runtime trap happened (debug builds only) ----
// One source position: file (mapped through the SourceMap, "<script>" with
// none), 1-based line/col (0 = unknown) and the function name.
struct TrapFrame {
    std::string fn, file;
    uint32_t line = 0, col = 0;
};
constexpr size_t kMaxTrapCallers = 8;
// Filled by code compiled with CodeGenCtx::debug_trap_locs (every JIT backend)
// and by the interpreter under the same flag; empty (known == false) otherwise.
// Hosts read it after the trap stub fires and BEFORE reset_for_call().
struct TrapLocation {
    bool known = false;
    TrapFrame site;
    std::vector<TrapFrame> callers;   // innermost first, at most kMaxTrapCallers
    bool callers_truncated = false;
    uint8_t operand_count = 0;        // 2: bounds {index, length}, div {dividend, divisor}, overflow {lhs, rhs};
                                      // 1: overflow neg {operand}; 3: slice range {lo, hi, length}
    bool operands_unsigned = false;   // true for unsigned div/rem traps (display as uint64_t)
    int64_t operands[3] = {0, 0, 0};
    int64_t thrown_value = 0;         // context_t::thrown_value at the trap
    // D7: the effective trap was a PENDING trap (raise_pending_trap) that the JIT only
    // noticed at its next budget check; `site` is where it was noticed, not where the
    // native ran. Set by effective_trap_loc(); format_trap_message qualifies the site.
    bool via_pending = false;
};

struct context_t {
    // ---- POD PREFIX: the fields JIT'd code reads via [ctx_reg + off]. ----
    // Keep these first + POD so offsetof is standard + stable. codegen bakes
    // the offsets from context_offsets() below.
    int64_t budget_remaining = INT64_MAX;  // §3: INT64_MAX = unset (no false traps)
    // §4: active script-issued call edges. A native stays counted until it
    // returns, so native->script re-entry composes with ordinary script calls.
    // This is simultaneous depth, not a sequential invocation counter.
    int32_t call_depth = 0;
    int32_t max_call_depth = DEFAULT_MAX_CALL_DEPTH;  // §4
    TrapReason last_trap = TrapReason::None;          // set by the trap stub
    // == uint8_t(pending_trap). JIT-read after every CallNative by code compiled with
    // CodeGenCtx::native_budget_recheck. It lives in the implicit padding byte at offset 17
    // (last_trap is a uint8_t at 16, catch_depth an int32 at 20) so no baked offset moves, and
    // NOT in _catch_pad (coroutines save and restore that). Written only through
    // raise_pending_trap / clear_pending_trap / set_pending_trap_carried below.
    uint8_t pending_trap_flag = 0;

    // Tier 4: in-language try/catch/throw catch stack (JIT-read/written).
    // catch_depth = number of active try/catch handlers on the catch stack.
    // A try block increments it (after saving state into catch_bufs[depth]);
    // normal try completion or a throw-to-catch decrements it. thrown_value
    // holds the most recently thrown i64 — the catch block reads it to bind
    // to the catch variable. Both live in the POD prefix so the JIT can
    // read/write them via [r14 + off] without a host call.
    int32_t catch_depth = 0;
    int32_t _catch_pad = 0;       // explicit 4-byte pad so thrown_value is 8-aligned
    int64_t thrown_value = 0;

    // ---- Precise GC root scanning (shadow stack + global roots) ----
    // The head of the active-frame chain (the "shadow stack"). Each active
    // JIT frame, on prologue, links a GcFrameRecord (living inside its own
    // stack frame) onto this head; the epilogue unlinks it. The tracing
    // collector (ext_gc) walks the chain from this head and reports each
    // frame's mapped GC-pointer slots as roots. nullptr = no JIT frames
    // active (collection finds no stack roots). JIT'd code reads/writes it via
    // [r14 + context_offsets::gc_frame_head()]. reset_for_call() clears it
    // after a trap longjmp (the abandoned frames' balanced epilogues never
    // ran, so their records are stale; clearing the head prevents the next
    // collection from walking a dead frame and dereferencing a freed env).
    gc::GcFrameRecord* gc_frame_head = nullptr;
    // The typed-global GC-root descriptor (globals base + the byte offsets of
    // the block's GC-pointer words). Host-attached before running JIT code.
    // The collector reads *(global_roots->base + off) for each off. nullptr
    // = no global roots registered. JIT'd code does NOT read this (it is
    // consumed only by the collector's trace callback), but it lives in the
    // POD prefix so the offset is stable and a host can set it once.
    gc::GcGlobalRoots* gc_global_roots = nullptr;

    // ---- Byte-based stack limit (GA-SAFE-06 / TC43). JIT code compiled with
    //      CodeGenCtx::emit_stack_limit_check reads this at every DepthCheck
    //      ([ctx_reg + context_offsets::stack_limit()]) and traps StackOverflow
    //      when the stack pointer is below it. It is an ADDRESS on the stack the
    //      script currently runs on: the lowest address a script frame may start
    //      at (the thread's stack floor plus the room one more frame, the natives
    //      and the trap path need). 0 = unchecked (the stack's bounds are not
    //      known: a private or coroutine stack, which keep the depth clamp).
    //      Set by every ember_call_* entry for the calling thread's stack and
    //      saved/restored across coroutine and thread switches with the call
    //      depth. Not cleared by reset_for_call (the stack is the same). ----
    // Kept before the jmp_buf: its offset is written into generated code, and what follows (jmp_buf, std::string, std::mutex) has
    // another size on every system.
    uintptr_t stack_limit = 0;

    // ---- checkpoint + host-side state (NOT read by JIT'd [ctx_reg+off]) ----
    jmp_buf checkpoint{};
    bool has_checkpoint = false;     // host sets true after setjmp, before raw B1 call
    std::string last_error;          // human-readable detail for last_trap

    // ---- Tier 4: try/catch save buffers (JIT-emitted setjmp/longjmp) ----
    // Each try block saves callee-saved regs (rbx, rbp, r12, r13, r14, r15) +
    // rsp + the catch-entry rip into catch_bufs[catch_depth] (a custom
    // 64-byte buffer — we control both the save and the restore, so no libc
    // jmp_buf format dependency). catch_saved_call_depths[catch_depth]
    // snapshots call_depth at try-entry so a throw-to-catch that unwinds
    // across frames restores the catching frame's call_depth (the abandoned
    // frames' depth increments are discarded, mirroring reset_for_call).
    // MAX_CATCH_DEPTH bounds the stack. Tree codegen emits an unsigned runtime
    // depth < MAX guard before indexing either array, so an over-deep or
    // corrupted catch stack traps rather than writing out of bounds.
    static constexpr int32_t MAX_CATCH_DEPTH = 256;
    static constexpr int32_t CATCH_BUF_SLOTS = 10;
    // 10 * int64_t = 80 bytes per entry:
    // Win64 x86-64: [rbx, rbp, r12, r13, r14, r15, rsp, rip, rsi, rdi] (D7)
    // AArch64:      [x19, x20, x29, x30, sp, pc, reserved...]
    int64_t catch_bufs[MAX_CATCH_DEPTH][CATCH_BUF_SLOTS]{};
    int32_t catch_saved_call_depths[MAX_CATCH_DEPTH]{};

    // ---- IN-CONTEXT THREADS: coarse serialization mutex (Tier 4 `thread` addon).
    //      NOT read by JIT'd [ctx_reg+off] code; host + spawned-thread calls lock
    //      it around every ember_call into this context. Uncontended under the
    //      multi-context model (one context_t per thread). Placed LAST so it does
    //      not perturb the POD-prefix offsets the codegen bakes above. ----
    std::mutex call_mutex{};

    // ---- Precise GC: parked chains (NOT read by JIT'd code; appended after
    //      every JIT-read field so no baked offset moves). Points at the head
    //      SLOT of an extension-owned intrusive list of GcParkedChain nodes
    //      (ext_coroutine's suspended coroutines). The slot has static storage
    //      in the extension, so resetting the extension never needs to touch
    //      this context; nullptr = no parked chains. ext_gc's context trace
    //      callback walks *gc_parked_chains in addition to gc_frame_head.
    //      Deliberately NOT cleared by reset_for_call (a suspended coroutine's
    //      frames outlive any one host call).
    gc::GcParkedChain* const* gc_parked_chains = nullptr;

    // ---- Precise GC: BLOCKED in-context joiners (NOT read by JIT'd code;
    //      appended, no baked offset moves). Head of an intrusive list with
    //      one GcParkedChain node per thread that is blocked inside a legacy
    //      thread_join on THIS context: its JIT frames stay live on its own
    //      stack while another thread runs script code on the context, so
    //      their envs must stay rooted. ext_thread links a node (living on
    //      the joiner's stack) before releasing call_mutex and unlinks it
    //      after re-acquiring it — the list is only touched under
    //      call_mutex, and ext_gc's context trace callback (which runs from
    //      script natives, i.e. under call_mutex) walks it. Deliberately NOT
    //      cleared by reset_for_call (a blocked joiner outlives another
    //      thread's trap recovery).
    gc::GcParkedChain* gc_blocked_joiners = nullptr;

    // ---- Extension-store quotas + deferred traps (NOT read by JIT'd code;
    //      appended after every JIT-read field, no baked offset moves). ----
    // The per-context quota every extension store charges (store_context.hpp).
    // Created with the defaults; hosts adjust the limits (--mem-limit).
    // reset_for_call() does NOT touch usage: handles live until their store is
    // reset.
    std::shared_ptr<StoreQuota> store_quota = std::make_shared<StoreQuota>();
    // A trap a native raised without being able to longjmp (OutOfMemory from a
    // store). First one wins. Raising saturates budget_remaining to 0 so the
    // next JIT budget check traps; hosts report it with effective_trap() and
    // also look at it after a normal return. Survives coroutine/thread switches
    // (not part of any saved state); cleared by reset_for_call().
    // The interpreter, and JIT code compiled with CodeGenCtx::native_budget_recheck, trap right
    // after the native; other JIT code at its next budget check.
    TrapReason pending_trap = TrapReason::None;
    std::string pending_detail;
    // budget_remaining when the pending trap was raised (raise_pending_trap saturates the
    // budget to 0 afterwards). Hosts charge work done from this, so the units reported for a
    // pending trap are equal on every backend.
    int64_t pending_budget_left = 0;

    // GA-DIAG-04: the location of the last trap (debug builds only). Appended
    // AFTER every field JIT code reads at a baked offset; keep it last.
    TrapLocation last_trap_loc;

    // GA-LANG-15: runtime type tag of the most recently thrown value (0 for
    // plain integers; non-zero FNV-1a 64-bit hash of the typed-enum name for
    // typed-enum throws). Appended AFTER every existing field so no baked
    // offset moves.
    int64_t thrown_type_id = 0;

    // GA-LANG-13 Slice 2: bounded by-value buffer for throwing POD payload
    // enums. When thrown_payload_len > 0, thrown_payload[0..thrown_payload_len)
    // holds the raw tagged-union bytes (with thrown_type_id =
    // enum_error_tag(name)). Plain integers and scalar typed enums leave
    // thrown_payload_len == 0. Appended after thrown_type_id so no baked
    // offset moves.
    static constexpr int32_t MAX_THROWN_PAYLOAD_BYTES = 256;
    int32_t thrown_payload_len = 0;
    alignas(8) uint8_t thrown_payload[MAX_THROWN_PAYLOAD_BYTES]{};

    void reset_for_call() {
        if (last_trap_loc.known) last_trap_loc = TrapLocation{};   // guarded: release stays free
        pending_trap = TrapReason::None;
        pending_trap_flag = 0;
        pending_detail.clear();
        pending_budget_left = 0;
        // Required after longjmp recovery: balanced leave instructions on the
        // abandoned JIT/native stack cannot execute, so discard their depth.
        call_depth = 0;
        last_trap = TrapReason::None;
        last_error.clear();
        // Tier 4: a host-level trap recovery (longjmp to the host checkpoint)
        // abandons the entire JIT call stack, so any active try/catch handlers
        // are gone too. Discard the catch stack so a subsequent call starts
        // clean (a throw with no try after a trap-recovered call must unwind
        // to the host, not to a stale buffer from the previous call).
        catch_depth = 0;
        thrown_value = 0;
        thrown_type_id = 0;
        if (thrown_payload_len != 0) {
            thrown_payload_len = 0;
            std::memset(thrown_payload, 0, sizeof(thrown_payload));
        }
        // Precise GC: a host-level trap recovery (longjmp to the host
        // checkpoint) abandons the entire JIT call stack. The abandoned frames'
        // balanced epilogues never executed, so their GcFrameRecords are still
        // linked onto gc_frame_head — walking them would dereference freed env
        // pointers and corrupt the collector. Clear the head so the next call
        // starts with an empty shadow stack (the freed envs become collectable
        // on the next collect, which is correct: nothing reachable reaches them
        // after the trap). The global-root descriptor is retained (it is host-
        // owned and independent of the call stack).
        gc_frame_head = nullptr;
        // budget_remaining is NOT reset here — a host may set one budget for
        // a whole batch of calls; reset is the host's responsibility.
    }
};

// Byte offsets of the JIT-read fields within context_t, for codegen to bake
// into [ctx_reg + off]. Computed (not hardcoded) so they track the struct
// layout automatically. POD-prefix fields only.
struct context_offsets {
    static int32_t budget()    { return int32_t(offsetof(context_t, budget_remaining)); }
    static int32_t depth()     { return int32_t(offsetof(context_t, call_depth)); }
    static int32_t max_depth() { return int32_t(offsetof(context_t, max_call_depth)); }
    // Tier 4: try/catch catch stack (POD-prefix fields)
    static int32_t pending_trap_flag() { return int32_t(offsetof(context_t, pending_trap_flag)); }
    static int32_t catch_depth()     { return int32_t(offsetof(context_t, catch_depth)); }
    static int32_t thrown_value()       { return int32_t(offsetof(context_t, thrown_value)); }
    static int32_t thrown_type_id()     { return int32_t(offsetof(context_t, thrown_type_id)); }
    static int32_t thrown_payload_len() { return int32_t(offsetof(context_t, thrown_payload_len)); }
    static int32_t thrown_payload()     { return int32_t(offsetof(context_t, thrown_payload)); }
    static int32_t catch_bufs()      { return int32_t(offsetof(context_t, catch_bufs)); }
    static int32_t catch_saved_depths() { return int32_t(offsetof(context_t, catch_saved_call_depths)); }
    static int32_t catch_buf_stride()   { return int32_t(sizeof(context_t::catch_bufs[0])); }
    // Precise GC root scanning: shadow-stack head + global-root descriptor.
    // Both are POD-prefix pointers the JIT reads/writes via [r14 + off].
    static int32_t gc_frame_head()    { return int32_t(offsetof(context_t, gc_frame_head)); }
    static int32_t gc_global_roots()  { return int32_t(offsetof(context_t, gc_global_roots)); }
    // GA-SAFE-06: byte-based stack limit (read at every DepthCheck).
    static int32_t stack_limit()      { return int32_t(offsetof(context_t, stack_limit)); }
};

// Nothing moved: the flag took padding (see context_t).
static_assert(offsetof(context_t, stack_limit) % 8 == 0 && offsetof(context_t, stack_limit) / 8 <= 4095,
              "context_t::stack_limit must be reachable by an ARM64 scaled LDR (the depth check reads it)");
static_assert(sizeof(void*) != 8 || offsetof(context_t, stack_limit) == 56, "stack_limit must not depend on the size of jmp_buf (one code on every system)");
static_assert(offsetof(context_t, last_trap) == 16, "context_t::last_trap offset (hand-written stubs store here)");
static_assert(offsetof(context_t, pending_trap_flag) == 17, "pending_trap_flag is the padding byte after last_trap");
static_assert(offsetof(context_t, catch_depth) == 20, "catch_depth offset moved");
static_assert(offsetof(context_t, thrown_value) == 32, "thrown_value offset moved");

// The trap-stub function signature: a host-provided C function the JIT'd
// code calls (never returns) when a trap fires. It must longjmp to the
// innermost context_t checkpoint. The `reason` + `detail` let it record
// what happened on the context before the longjmp. Code compiled with
// CodeGenCtx::debug_trap_locs also fills context_t::last_trap_loc just before
// this stub is called (see docs/spec/SAFETY_AND_SANDBOX.md).
//   void my_trap(ember::context_t* ctx, ember::TrapReason reason, const char* detail);
using TrapStub = void(*)(context_t*, TrapReason, const char*);

// Map a TrapReason to a stable string (for error reporting / tests).
inline const char* trap_reason_str(TrapReason r) {
    switch (r) {
    case TrapReason::None:               return "none";
    case TrapReason::BoundsCheck:        return "bounds check";
    case TrapReason::BudgetExceeded:     return "budget exceeded";
    case TrapReason::StackOverflow:      return "stack overflow";
    case TrapReason::IllegalInstruction: return "illegal instruction";
    case TrapReason::DivByZero:          return "divide by zero";
    case TrapReason::BadCallTarget:      return "bad call target";
    case TrapReason::UnhandledThrow:     return "unhandled throw";
    case TrapReason::KeyedDispatchPadding: return "keyed dispatch padding";
    case TrapReason::NullDeref:          return "null dereference";
    case TrapReason::IntegerOverflow:    return "integer overflow";
    case TrapReason::DivOverflow:        return "division overflow";
    case TrapReason::OutOfMemory:        return "out of memory";
    case TrapReason::AssertFailed:       return "assertion failed";
    case TrapReason::MissingReturn:      return "missing return";
    }
    return "unknown";
}

// The text of a trap terminator's detail: a MissingReturn names the function (the others keep the plain word "trap"). The
// JIT backends bake the pointer into code, so the text is interned for the life of the process (one entry per function name).
inline std::string trap_term_detail(uint8_t reason, const std::string& fn) {
    return reason == uint8_t(TrapReason::MissingReturn) ? "missing return in function '" + fn + "'" : std::string("trap");
}
inline const char* intern_trap_detail(const std::string& text) {
    static std::mutex m;
    static std::set<std::string> pool;
    std::lock_guard<std::mutex> g(m);
    return pool.insert(text).first->c_str();
}

// Raise a trap from a native that cannot longjmp: record it (first one wins),
// saturate the budget so the next JIT budget check traps, and return. Never
// call this while holding a store table lock. This is the ONLY writer of
// pending_trap (with clear_pending_trap / set_pending_trap_carried; a lint test
// enforces it): the flag and the budget-left record must stay in step.
inline void raise_pending_trap(context_t* ctx, TrapReason r, const char* detail) {
    if (!ctx || ctx->pending_trap != TrapReason::None) return;
    ctx->pending_trap = r;
    ctx->pending_trap_flag = uint8_t(r);
    ctx->pending_budget_left = ctx->budget_remaining;   // BEFORE the saturation below
    ctx->budget_remaining = 0;
    // A bad_alloc must never escape a noexcept native shim: reason, flag and budget are recorded.
    try { ctx->pending_detail = detail ? detail : ""; } catch (...) {}
}
// Drop any pending trap (a host-level recovery that starts a fresh call).
inline void clear_pending_trap(context_t* ctx) {
    ctx->pending_trap = TrapReason::None;
    ctx->pending_trap_flag = 0;
    ctx->pending_detail.clear();
    ctx->pending_budget_left = 0;
}
// Install a pending trap carried over from another context (thread join).
inline void set_pending_trap_carried(context_t* ctx, TrapReason r, std::string detail, int64_t left) {
    ctx->pending_trap = r;
    ctx->pending_trap_flag = uint8_t(r);
    ctx->pending_detail = std::move(detail);
    ctx->pending_budget_left = left;
}

// The trap a host should report: the pending trap when one was raised, else the
// recorded last_trap/last_error.
inline TrapReason effective_trap(const context_t& c) {
    return c.pending_trap != TrapReason::None ? c.pending_trap : c.last_trap;
}
inline const std::string& effective_trap_detail(const context_t& c) {
    return c.pending_trap != TrapReason::None ? c.pending_detail : c.last_error;
}
// The location to report next to effective_trap(): last_trap_loc, flagged when the
// reported reason is a pending trap (the captured site is then only where the next
// budget check noticed it). Call it BEFORE reset_for_call().
inline TrapLocation effective_trap_loc(const context_t& c) {
    TrapLocation l = c.last_trap_loc;
    if (l.known && c.pending_trap != TrapReason::None) l.via_pending = true;
    return l;
}

// The context whose script code an extension-created OS thread is running
// (an in-context thread_spawn worker sets it around its call). Optional and
// NOT read by JIT code: natives that receive no context argument but must
// charge the execution budget (ext_gc collection metering) fall back to it
// when no context is attached to their thread. nullptr = unknown.
inline thread_local context_t* tls_worker_context = nullptr;

} // namespace ember
