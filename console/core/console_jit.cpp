// console_jit.cpp - see console_jit.hpp.
#include "console_jit.hpp"

#include <string>

#if defined(EMBER_CONSOLE_HAS_JIT)
#include "engine.hpp"
#include "jit_memory.hpp"
#include "load_timing.hpp"
#include "lifecycle.hpp"
#include "load_workers.hpp"
#include "safety.hpp"
#include "thin_emit.hpp"
#include "thin_ir.hpp"
#include "thin_ir_ser.hpp"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <utility>
#include <vector>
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

JitModule::~JitModule() { free_image(image, fns); }   // also unregisters the trap-location tables

namespace {

// One function: verify, then emit. "" or why it was refused. Reads the function and the context only, writes `cf` only: any thread may call it.
std::string emit_one(const ThinFunction& src, const CodeGenCtx& j, int arch, CompiledFn& cf) {
    try {
        std::string verr;
        if (!verify_thin_function_for_codegen(src, &verr)) return "verify " + src.name + ": " + verr;
        // The emitter reads the function and never writes it, so the interpreter's own IR is used as it is. A function that carries a
        // register allocation (the lowering never makes one) is copied and cleared: no register allocation in v1.
        ThinFunction cleared;
        const bool has_ra = src.ra.enabled || !src.ra.map.empty() || !src.ra.frame_reg_map.empty() || !src.ra.used_reg_ids.empty() ||
                            !src.ra.save_offsets.empty() || src.ra.num_regs != 0;
        if (has_ra) { cleared = src; cleared.ra = RegAllocResult{}; }
        const ThinFunction& thf = has_ra ? cleared : src;
        cf = arch == 2 ? emit_arm64(thf, j) : emit_x64(thf, j);
        if (cf.bytes.empty()) return "emit " + src.name + ": the emitter produced no code";
        cf.name = src.name;
        return "";
    } catch (const std::exception& e) {
        return "emit " + src.name + ": " + e.what();
    } catch (...) {
        return "emit " + src.name + ": internal error";
    }
}

}  // namespace

size_t emit_functions(const InterpDispatch& dispatch, const std::vector<size_t>& slots, const CodeGenCtx& j, int arch, int threads,
                      std::vector<CompiledFn>& out, std::string& reason) {
    const size_t n = slots.size();
    out.clear();
    out.resize(n);
    if (threads > 1 && n > 1) {
        // The largest functions first, so that no thread starts a long one when the others are done.
        std::vector<std::pair<size_t, uint32_t>> order(n);
        for (size_t k = 0; k < n; ++k) {
            size_t size = 0;
            for (const ThinBlock& b : dispatch[slots[k]]->blocks) size += b.instrs.size() + 1;
            order[k] = {size, uint32_t(k)};
        }
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
        std::vector<uint8_t> done(n, 0);
        (void)for_each_on(threads, n, [&](size_t i) {
            const size_t k = order[i].second;
            done[k] = emit_one(*dispatch[slots[k]], j, arch, out[k]).empty();
        });
        for (size_t k = 0; k < n; ++k) {   // what a helper did not do or refused is done here, in order: the answer is the calling thread's
            if (done[k]) continue;
            out[k] = CompiledFn{};
            reason = emit_one(*dispatch[slots[k]], j, arch, out[k]);
            if (!reason.empty()) return k;
        }
        return n;
    }
    for (size_t k = 0; k < n; ++k) {
        reason = emit_one(*dispatch[slots[k]], j, arch, out[k]);
        if (!reason.empty()) return k;
    }
    return n;
}

std::unique_ptr<JitModule> jit_build(const InterpDispatch& dispatch, const CodeGenCtx& base, std::string& reason, int threads) {
    auto jm = std::make_unique<JitModule>();
    jm->table.assign(dispatch.size(), nullptr);
    CodeGenCtx j = base;
    j.dispatch_base = int64_t(reinterpret_cast<intptr_t>(jm->table.data()));
    j.trap_stub = reinterpret_cast<void*>(&console_jit_trap);
    j.native_budget_recheck = g_native_recheck;   // RC58 + pending traps: trap right after the native (Stage 2)
    j.debug_trap_locs = true;   // trap line/column, as the interpreter reports them (cold paths only)
    std::vector<size_t> slots;
    slots.reserve(dispatch.size());
    for (size_t slot = 0; slot < dispatch.size(); ++slot)
        if (dispatch[slot]) slots.push_back(slot);
    LtMark lt;
    try {
        if (emit_functions(dispatch, slots, j, jit_backend_id(), threads, jm->fns, reason) != slots.size()) return nullptr;
        lt.to(LtPhase::Emit);
        if (slots.empty()) return jm;
        size_t bad = 0;
        jm->image = finalize_image(jm->fns, &bad);
        lt.to(LtPhase::MapPage);
        if (!jm->image) {
            reason = "executable memory: cannot map the code of " + (bad < slots.size() ? dispatch[slots[bad]]->name : std::string("the module"));
            return nullptr;
        }
    } catch (const std::exception& e) {
        reason = std::string("emit: ") + e.what();
        return nullptr;
    }
    for (size_t k = 0; k < slots.size(); ++k) {
        jm->table[slots[k]] = jm->fns[k].entry;
        jm->max_stack_bytes = std::max(jm->max_stack_bytes, jm->fns[k].stack_bytes);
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
