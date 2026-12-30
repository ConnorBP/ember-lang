// console_jit.hpp - the console's native-JIT backend (docs/planning/plan_CONSOLE_JIT.md 4.1, 4.2, 4.6.3).
//
// The core always lowers every function to ThinIR and keeps the interpreter's dispatch table. When the JIT is
// selected, the ALREADY LOWERED functions (no second lowering) are verified and emitted by the engine's own
// emitter (emit_x64 / emit_arm64); any refusal makes the whole module fall back to the interpreter with a reason.
// The web build (EMBER_WASM_INTERP) has no executable memory: there jit_supported() is false and nothing here
// links against the emitters.
#pragma once
#include "codegen.hpp"
#include "context.hpp"
#include "thin_interp.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#if !defined(EMBER_NO_JIT) && !defined(EMBER_WASM_INTERP) && (defined(__aarch64__) || (defined(__linux__) && defined(__x86_64__)))
#define EMBER_CONSOLE_HAS_JIT 1
#endif

namespace ember::console {

// 0 when this build cannot JIT (the web, an unsupported host), else the ec_stat(16) value: 1 = x86-64, 2 = AArch64.
int jit_backend_id();

#if defined(EMBER_CONSOLE_HAS_JIT)
// CodeGenCtx::native_budget_recheck for the modules jit_build emits (default true). Tests only: see
// debug::set_jit_native_recheck.
void set_native_recheck(bool on);

// The executable pages of one module, owned by the Module and freed with it (after the hot-swap migration, when
// no JIT frame is live). Constructed only by jit_build.
struct JitModule {
    std::vector<void*> table;          // entry address per script slot (nullptr = no function): the JIT dispatch table
    std::vector<CompiledFn> fns;       // in slot order; `entry` points into `image`
    void* image = nullptr;             // the one executable mapping with the code of all functions (finalize_image)
    uint32_t max_stack_bytes = 0;      // the largest CompiledFn::stack_bytes of the module
    JitModule() = default;
    JitModule(const JitModule&) = delete;
    JitModule& operator=(const JitModule&) = delete;
    ~JitModule();
};

// Emits every function of `dispatch` (indexed by script slot) from its lowered ThinIR with `base` (the module's
// lowering context) plus the JIT additions (trap stub, JIT dispatch table, trap locations). Returns nullptr and
// sets `reason` on the first refusal (verify, emitter, exception, executable memory), first in slot order; nothing stays
// allocated then. `threads`: how many threads emit (load_workers.hpp); the code and the reason are the same for every number.
std::unique_ptr<JitModule> jit_build(const InterpDispatch& dispatch, const CodeGenCtx& base, std::string& reason, int threads = 1);

// The part of jit_build that makes bytes, without a mapping: verifies and emits the functions in `slots` of `dispatch` with `j`, for the
// architecture `arch` (1 = x86-64, 2 = AArch64). out[k] belongs to slots[k]. Returns the index of the first slot that was refused, with
// `reason`, or slots.size(). debug::jit_emit_digest uses the same call, so what it compares is what the console runs.
size_t emit_functions(const InterpDispatch& dispatch, const std::vector<size_t>& slots, const CodeGenCtx& j, int arch, int threads,
                      std::vector<CompiledFn>& out, std::string& reason);

// Calls `entry` (a no-argument host entry) on `ctx` under a trap checkpoint. Returns true when the call trapped
// (ctx.last_trap / last_error / last_trap_loc are set); otherwise stores the return value in *value.
bool jit_call(void* entry, context_t& ctx, int64_t* value);

// The native-stack rule of 4.6.3: one call tree of `depth` calls of at most `max_stack_bytes` each, plus the host
// native reserve, must fit the loading thread's remaining stack. Returns true when it fits; otherwise `reason`
// is "stack: need N KiB, headroom M KiB" or "stack: headroom unknown" (unknown bounds fail closed).
bool jit_stack_fits(uint32_t max_stack_bytes, int depth, std::string* reason, size_t slack = 0);
// The slack the most recent jit_stack_fits call was given (tests: the load path really passes kJitLoadStackSlackBytes).
size_t jit_last_stack_slack();

// The same rule as a pure function of the measured headroom (testable with any number): fits when
// depth x max_stack_bytes + kHostNativeReserveBytes + slack <= headroom. SIZE_MAX headroom (unknown bounds: a
// foreign or private stack) fails closed with "stack: headroom unknown". The reported need includes the slack.
bool jit_stack_rule(size_t headroom, uint32_t max_stack_bytes, int depth, size_t slack, std::string* reason);

// Margin kept free at LOAD time (not per call): the loading thread's frame sits above the stack it measured, and a
// module that only just fits would otherwise fall back on the first call from slightly deeper frames.
inline constexpr size_t kJitLoadStackSlackBytes = size_t(64) << 10;
#endif

}  // namespace ember::console
