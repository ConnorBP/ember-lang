// console_jit.cpp - see console_jit.hpp.
#include "console_jit.hpp"

#include <string>

#if defined(EMBER_CONSOLE_HAS_JIT)
#include "engine.hpp"
#include "jit_memory.hpp"
#include "load_timing.hpp"
#include "lifecycle.hpp"
#include "safety.hpp"
#include "thin_emit.hpp"
#include "thin_ir.hpp"
#include "thin_ir_ser.hpp"

#include <algorithm>
#include <cstdlib>
#include <exception>
#endif

namespace ember::console {

#if defined(EMBER_CONSOLE_HAS_JIT)
int jit_backend_id() {
#if defined(__aarch64__)
    return 2;
#else
    return 1;
#endif
}

namespace {

// The trap stub every JIT trap site calls (CodeGenCtx::trap_stub): record the reason and detail, then jump back
// to the checkpoint jit_call set. It never returns; jit_call always sets the checkpoint, so the abort below is
// unreachable (a JIT entry is only ever called through jit_call).
extern "C" void console_jit_trap(context_t* ctx, int reason, const char* detail) {
    ctx->last_trap = static_cast<TrapReason>(reason & 0xFF);
    ctx->last_error = detail ? detail : "";
    if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    std::abort();
}

bool g_native_recheck = true;

}  // namespace

void set_native_recheck(bool on) { g_native_recheck = on; }

JitModule::~JitModule() {
    for (CompiledFn& f : fns)
        if (f.exec) free_executable(f.exec);   // also unregisters the trap-location table of that range
}

std::unique_ptr<JitModule> jit_build(const InterpDispatch& dispatch, const CodeGenCtx& base, std::string& reason) {
    auto jm = std::make_unique<JitModule>();
    jm->table.assign(dispatch.size(), nullptr);
    jm->fns.reserve(dispatch.size());
    CodeGenCtx j = base;
    j.dispatch_base = int64_t(reinterpret_cast<intptr_t>(jm->table.data()));
    j.trap_stub = reinterpret_cast<void*>(&console_jit_trap);
    j.native_budget_recheck = g_native_recheck;   // RC58 + pending traps: trap right after the native (Stage 2)
    j.debug_trap_locs = true;   // trap line/column, as the interpreter reports them (cold paths only)
    for (size_t slot = 0; slot < dispatch.size(); ++slot) {
        if (!dispatch[slot]) continue;
        const ThinFunction& src = *dispatch[slot];
        try {
            LtMark lt;
            std::string verr;
            if (!verify_thin_function_for_codegen(src, &verr)) {
                reason = "verify " + src.name + ": " + verr;
                return nullptr;
            }
            lt.to(LtPhase::Verify);
            // The emitter reads the function and never writes it, so the interpreter's own IR is used as it is. A function that carries a
            // register allocation (the lowering never makes one) is copied and cleared: no register allocation in v1.
            ThinFunction cleared;
            const bool has_ra = src.ra.enabled || !src.ra.map.empty() || !src.ra.frame_reg_map.empty() || !src.ra.used_reg_ids.empty() ||
                                !src.ra.save_offsets.empty() || src.ra.num_regs != 0;
            if (has_ra) { cleared = src; cleared.ra = RegAllocResult{}; }
            const ThinFunction& thf = has_ra ? cleared : src;
            lt.to(LtPhase::CopyFn);
#if defined(__aarch64__)
            CompiledFn cf = emit_arm64(thf, j);
#else
            CompiledFn cf = emit_x64(thf, j);
#endif
            if (cf.bytes.empty()) {
                reason = "emit " + src.name + ": the emitter produced no code";
                return nullptr;
            }
            cf.name = src.name;
            lt.to(LtPhase::Emit);
            const bool fin_ok = finalize(cf);
            lt.to(LtPhase::MapPage);
            if (!fin_ok) {
                reason = "executable memory: cannot map the code of " + src.name;
                return nullptr;
            }
            jm->table[slot] = cf.entry;
            jm->max_stack_bytes = std::max(jm->max_stack_bytes, cf.stack_bytes);
            jm->fns.push_back(std::move(cf));
        } catch (const std::exception& e) {
            reason = "emit " + src.name + ": " + e.what();
            return nullptr;
        } catch (...) {
            reason = "emit " + src.name + ": internal error";
            return nullptr;
        }
    }
    return jm;
}

bool jit_call(void* entry, context_t& ctx, int64_t* value) {
    volatile bool trapped = false;
    volatile int64_t v = 0;
    ctx.has_checkpoint = true;
    if (EMBER_SETJMP(ctx.checkpoint)) {
        trapped = true;
    } else {
        v = ember_call_void(entry, &ctx);
    }
    ctx.has_checkpoint = false;
    if (!trapped && value) *value = v;
    return trapped;
}

bool jit_stack_rule(size_t headroom, uint32_t max_stack_bytes, int depth, size_t slack, std::string* reason) {
    const size_t need = size_t(depth > 0 ? depth : 0) * size_t(max_stack_bytes) + kHostNativeReserveBytes + slack;
    if (headroom == SIZE_MAX) {
        if (reason) *reason = "stack: headroom unknown";
        return false;
    }
    if (need > headroom) {
        if (reason)
            *reason = "stack: need " + std::to_string((need + 1023) / 1024) + " KiB, headroom " +
                      std::to_string(headroom / 1024) + " KiB";
        return false;
    }
    return true;
}

static size_t g_last_stack_slack = 0;
size_t jit_last_stack_slack() { return g_last_stack_slack; }

bool jit_stack_fits(uint32_t max_stack_bytes, int depth, std::string* reason, size_t slack) {
    g_last_stack_slack = slack;
    return jit_stack_rule(safety::stack_headroom_bytes(), max_stack_bytes, depth, slack, reason);
}
#else
int jit_backend_id() { return 0; }
#endif

}  // namespace ember::console
