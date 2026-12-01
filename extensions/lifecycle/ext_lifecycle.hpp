// ext_lifecycle.hpp - ember extension: dynamic routine registration
// (docs/planning/plan_FUNCTION_REFS.md §6). The Tier 2 function-ref feature enables this:
// a script passes `&fn` (a dispatch-table slot handle) to a host native that
// stores it keyed by a routine id; the host later calls the routine per frame
// via the dispatch table (the SAME call mechanism as the static @on_tick
// annotation path, just discovered by the script at runtime).
//
// An ember *extension* (see ember/extensions/README.md): reusable,
// non-cheat-specific. Host-owned routine table behind opaque i64 ids; reset()
// clears it. Mirrors ext_sync's shape (1-based ids, id(h) bounds check,
// register_natives/reset, public accessor for host-side reach-in).
//
// === SCOPE (docs/planning/plan_FUNCTION_REFS.md §6.2/§6.3) ===
// register_routine(handle, data) -> id: stores (slot=handle, data). The handle
//   is a fn-typed i64 whose provenance sema validated at the &fn site (plan
//   §4.2), but its SIGNATURE is not: the parameter is a bare `fn`, which sema
//   lets any scalar-safe handle flow into (up to 4 int/bool/float params, a
//   scalar or void return — K1), and a bare `fn` also accepts a CROSS-MODULE
//   handle (bit 63 set, another module's slot space in the low 32 bits).
// unregister_routine(id) -> i64 (1=removed, 0=no such id): drops the routine.
// The HOST calls a stored routine with ONE i64 argument (`data`) through a
//   fixed thunk (ember_call_i64 / the safe keyed API). K5 HOST OBLIGATION:
//   before EVERY call, a host iterating host_routines() must
//     1. range-check the stored handle (0 <= slot <= INT32_MAX; a negative /
//        bit-63 cross-module handle is never a slot of this module), and
//     2. check the slot's DECLARED signature with
//        host_signature_ok(decl, HostThunk::I64Arg) (src/lifecycle.hpp,
//        decl = find_func_by_slot(prog, slot)), refusing anything else
//   — a two-parameter routine called through the one-argument thunk reads its
//   second parameter from whatever register the thunk left (the context
//   pointer), and a float return is never read. ember_cli's --tick loop does
//   this (checked_routine_slot). The keyed path (lifecycle_tick_keyed[_ex])
//   gets the check from the engine: see the KEYED section below.
//   (A recorded fn(i64) -> i64 parameter type would let sema reject such
//   routines at compile time, as ext_thread does for thread_spawn; that is an
//   open decision — round-2 RC53 — because it also rejects void/bool-returning
//   routines the host contract accepts and changes ember_cli's diagnostics.)
#pragma once
#include "sema.hpp"
#include "context.hpp"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ember { struct ModuleInstance; class DispatchKeyAdapter; }

namespace ember::ext_lifecycle {

void register_natives(std::unordered_map<std::string, NativeSig>& m);
void reset();
struct Routine { int64_t slot; int64_t data; };
std::vector<Routine> host_routines();
int64_t host_count();

// ─── Red 8 (§6.5, §10.3, §12.4): per-runtime keyed lifecycle ────────────────
//
// KEYED HOST CONTRACT (TC62 / TC77, F58 / F183):
//   - Entry shapes. Each routine is entered through
//     ember_call_keyed_i64_by_slot, which refuses — before deriving a route
//     word or entering anything — a logical slot whose recorded entry shape
//     is not fn(i64 or u64) -> void|bool|integer, INCLUDING a slot whose shape
//     was never recorded (fail closed). The extension has no FuncDecls, so
//     the HOST must record shapes: record_entry_shapes(inst, prog.funcs)
//     (engine.hpp; identity instances, before or after
//     assemble_identity_dispatch_record) or ModuleCallable::host_shape
//     (plan-built keyed records), before the first tick. Without that every
//     routine is refused and counted in TickResult::failed.
//   - Budget. Every routine of a tick runs on the caller's `ctx` and the
//     engine does not reset ctx.budget_remaining (reset_for_call leaves it
//     alone), so the budget the caller set is SHARED by every routine in the
//     tick (and by later ticks unless the caller resets it). Set
//     ctx.budget_remaining before each tick. A routine that exhausts it traps
//     BudgetExceeded, and the later routines of the tick start with what is
//     left of it.
//   - Traps. A trapping routine does not abort the tick: it contributes 0
//     and the remaining routines still run. The engine resets ctx after each
//     trapped call (reset_for_call wipes ctx.last_trap / last_error), so read
//     the outcome from TickResult, not from ctx.
//   - Sum. Routine return values are summed with two's-complement wrapping
//     (no signed-overflow UB): a script controls the values.
//   - Handles. A stored handle outside [0, UINT32_MAX] (a negative or a
//     bit-63 cross-module handle; register_routine's bare `fn` admits the
//     latter) is never truncated into a local slot: it is counted as failed
//     and never entered.
//   - Keyed execution exists only where the engine implements it (GNU x86-64
//     non-Linux today); elsewhere every routine is counted as failed.
bool lifecycle_init_keyed(ModuleInstance& inst);
std::vector<Routine> host_routines_keyed(ModuleInstance& inst);

// The outcome of one keyed tick (lifecycle_tick_keyed_ex).
struct TickResult {
    int64_t  sum = 0;       // wrapping sum of the values returned by `ran` routines
    uint32_t ran = 0;       // entered and returned normally
    uint32_t trapped = 0;   // entered and trapped (contributed 0)
    uint32_t failed = 0;    // refused before entry: no provider, bad handle, unresolvable
                            // or unrecorded/mismatched entry shape, busy context, no
                            // keyed execution on this target, ...
    TrapReason first_trap = TrapReason::None;  // the first trapped routine's reason
};
// Run every active routine of `inst` once (registration order) and report
// what happened. See the KEYED HOST CONTRACT above.
TickResult lifecycle_tick_keyed_ex(ModuleInstance& inst, context_t& ctx,
                                   const DispatchKeyAdapter& adapter);
// Legacy form: lifecycle_tick_keyed_ex(...).sum (trapped and refused routines
// are indistinguishable from routines that returned 0 — prefer _ex).
int64_t lifecycle_tick_keyed(ModuleInstance& inst, context_t& ctx,
                             const DispatchKeyAdapter& adapter);

// TESTING SEAM (round 3, RV21): the tick's accounting with the per-routine
// keyed call supplied by the caller. lifecycle_tick_keyed_ex is exactly this
// with a call that forwards to ember_call_keyed_i64_by_slot (engine.hpp). It
// exists so the handle-range refusal and the ran / trapped / failed /
// first_trap accounting can be executed on targets without keyed execution
// (where the engine refuses every slot before entry). `call` receives only
// handles that passed the range check, as a uint32_t logical slot. A null
// `call` counts every routine as failed. Production hosts call
// lifecycle_tick_keyed_ex.
struct KeyedSlotOutcome {
    bool       ok = false;       // entered + returned normally (value valid)
    bool       trapped = false;  // entered + trapped
    int64_t    value = 0;
    TrapReason trap = TrapReason::None;
};
using KeyedSlotCallFn = KeyedSlotOutcome (*)(ModuleInstance& inst, uint32_t logical_slot,
                                             context_t& ctx, int64_t arg,
                                             const DispatchKeyAdapter& adapter, void* user);
TickResult lifecycle_tick_keyed_with(ModuleInstance& inst, context_t& ctx,
                                     const DispatchKeyAdapter& adapter,
                                     KeyedSlotCallFn call, void* user);

} // namespace ember::ext_lifecycle
