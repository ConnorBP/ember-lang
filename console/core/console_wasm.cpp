// console_wasm.cpp - see console_wasm.hpp. The JavaScript glue is EM_JS: ASCII only, no template literals needed.
#include "console_wasm.hpp"

#include "store_context.hpp"

#if defined(EMBER_CONSOLE_HAS_WASM)
#include <emscripten.h>
#include <emscripten/em_js.h>

#include <algorithm>
#include <cstring>

EM_JS_DEPS(ecw_deps, "$wasmTable,$wasmMemory");

// ecw state per build, keyed by the cart's id: Module.ecw[id] = {state, mod, inst, err, fns, sig, safe, sp, sp0, depth, budget, trap}.
// state: 0 compiling, 1 compiled, -1 failed. A late promise looks its entry up again and drops the result when it is gone.
EM_JS(void, ecw_compile, (const uint8_t* p, int n, int id, int sync), {
    var W = Module.ecw || (Module.ecw = {});
    var bytes = HEAPU8.slice(p, p + n);
    var e = W[id] = { state: 0, mod: null, inst: null, err: "" };
    if (sync) {
        try { e.mod = new WebAssembly.Module(bytes); e.state = 1; } catch (x) { e.state = -1; e.err = String(x); }
    } else {
        try {
            WebAssembly.compile(bytes).then(function (m) { if (W[id] === e) { e.mod = m; e.state = 1; } },
                                            function (x) { if (W[id] === e) { e.state = -1; e.err = String(x); } });
        } catch (x) { e.state = -1; e.err = String(x); }
    }
});
EM_JS(int, ecw_poll, (int id), {
    var e = Module.ecw && Module.ecw[id];
    return e ? e.state : -2;
});
EM_JS(void, ecw_error, (int id, char* buf, int cap), {
    var e = Module.ecw && Module.ecw[id];
    var b = new TextEncoder().encode(e ? String(e.err) : 'unknown build');
    var n = Math.min(b.length, cap - 1);
    HEAPU8.set(b.subarray(0, n), buf);
    HEAPU8[buf + n] = 0;
});
EM_JS(void, ecw_free, (int id), {
    if (Module.ecw) delete Module.ecw[id];
});
// idx_lines: "name<TAB>table index" per native. fn_lines: "export name<TAB>param letters<TAB>warm-safe 0/1" per script function.
// Returns 0, or 1 with the error in e.err.
EM_JS(int, ecw_instantiate, (int id, const char* idx_lines, const char* fn_lines, int budget_addr, int trap_addr), {
    var e = Module.ecw && Module.ecw[id];
    if (!e || e.state !== 1) return 1;
    try {
        var idx = {};
        UTF8ToString(idx_lines).split('\n').forEach(function (l) { var t = l.indexOf('\t'); if (t > 0) idx[l.slice(0, t)] = +l.slice(t + 1); });
        var imp = { env: { memory: wasmMemory }, ember: {} };
        WebAssembly.Module.imports(e.mod).forEach(function (i) {
            if (i.module === 'env' && i.name === 'memory') return;
            if (i.module !== 'ember') throw new Error('unexpected import ' + i.module + '.' + i.name);
            if (i.name === '$fmod') { imp.ember[i.name] = function (a, b) { return a % b; }; return; }
            var k = idx[i.name];
            if (k === undefined) throw new Error('native ' + i.name + ' has no table entry');
            imp.ember[i.name] = wasmTable.get(k);
        });
        e.inst = new WebAssembly.Instance(e.mod, imp);
        e.fns = []; e.sig = []; e.safe = [];
        UTF8ToString(fn_lines).split('\n').forEach(function (l) {
            if (!l) return;
            var p = l.split('\t');
            e.fns.push(e.inst.exports[p[0]]); e.sig.push(p[1] || ""); e.safe.push(p[2] === '1');
        });
        e.sp = e.inst.exports.ember_sp; e.sp0 = e.sp.value; e.depth = e.inst.exports.ember_depth;
        e.budget = budget_addr; e.trap = trap_addr;
        return 0;
    } catch (x) { e.state = -1; e.err = String(x); return 1; }
});
EM_JS(int, ecw_warm, (int id, int k), {
    var e = Module.ecw && Module.ecw[id];
    if (!e || !e.inst || !e.safe[k] || typeof e.fns[k] !== 'function') return 0;
    var dv = new DataView(HEAPU8.buffer);
    var saved = dv.getBigInt64(e.budget, true);
    dv.setBigInt64(e.budget, 0n, true);
    var args = [], sg = e.sig[k];
    for (var j = 0; j < sg.length; ++j) args.push(sg[j] === 'I' ? 0n : 0);
    try { e.fns[k].apply(null, args); } catch (x) { }
    e.sp.value = e.sp0; e.depth.value = 0;
    dv = new DataView(HEAPU8.buffer);
    dv.setBigInt64(e.budget, saved, true);
    dv.setUint32(e.trap, 0, true);
    return 1;
});
#if defined(EMBER_WASM_MUTANTS)
// Test builds only: the deliberate fault a mutation run asks for in Module.ecwMutant (1 to 22: the emitter's, 101: the host ignores min_call_depth).
EM_JS(int, ecw_mutant, (), { return Module.ecwMutant | 0; });
#endif
// 0 returned (the i64 result, if any, is stored at out), 1 trapped (the site is in the trap record), 2 the engine's stack ran out, 3 any other error.
EM_JS(int, ecw_call, (int id, int k, int out), {
    var e = Module.ecw[id];
    new DataView(HEAPU8.buffer).setUint32(e.trap, 0, true);
    var r, rc = 0;
    try {
        r = e.fns[k]();
    } catch (x) {
        e.sp.value = e.sp0; e.depth.value = 0;
        rc = (x instanceof WebAssembly.RuntimeError) ? 1 : (x instanceof RangeError ? 2 : 3);
        if (rc === 3) e.err = String(x);
    }
    if (rc === 0 && r !== undefined) new DataView(HEAPU8.buffer).setBigInt64(out, BigInt.asIntN(64, r), true);
    return rc;
});

namespace ember::console {
namespace {
uint32_t g_serial = 0;
int g_live = 0;
constexpr uint32_t kShadowStackBytes = 1u << 20, kShadowStackBigBytes = 4u << 20;
}  // namespace

#if defined(EMBER_WASM_MUTANTS)
int wasm_mutant() { return ecw_mutant(); }
#endif
int wasm_backend_id() { return 3; }
int wasm_live_carts() { return g_live; }

WasmCart::WasmCart() : id_(++g_serial), ctx_(std::make_unique<context_t>()) { ++g_live; }

WasmCart::~WasmCart() {
    ecw_free(int(id_));
    --g_live;
}

int WasmCart::emit(const std::vector<ThinFunction>& thfs, const CodeGenCtx& cg, bool sync, double budget_ms, std::string& why) {
    const double t0 = emscripten_get_now();
    const std::function<bool()> enough = [&] { return budget_ms >= 0 && emscripten_get_now() - t0 >= budget_ms; };
    for (;;) {
        if (!job_) {
            const uint32_t stack_bytes = big_stack_ ? kShadowStackBigBytes : kShadowStackBytes;
            mem_.reset(new uint8_t[64 + stack_bytes + 16]);
            trap_ = mem_.get();
            std::memset(trap_, 0, 32);
            WasmEmitOptions o;
            o.memory = WasmEmitOptions::Memory::Imported;
            o.budget_addr = uint32_t(reinterpret_cast<uintptr_t>(&ctx_->budget_remaining));
            o.depth_limit_addr = uint32_t(reinterpret_cast<uintptr_t>(&ctx_->max_call_depth));
            o.trap_addr = uint32_t(reinterpret_cast<uintptr_t>(trap_));
            o.stack_base = (uint32_t(reinterpret_cast<uintptr_t>(mem_.get())) + 64 + 15) & ~15u;
            o.stack_size = stack_bytes;
            o.meta = false;              // the trap sites stay here (sites_)
            o.refuse_recursion = true;   // a recursive cart stays on the interpreter until the stack rule is measured (W-RUN-1)
#if defined(EMBER_WASM_MUTANTS)
            o.mutant = ecw_mutant();
#endif
            std::vector<const ThinFunction*> fp;
            fp.reserve(thfs.size());
            for (const ThinFunction& f : thfs) fp.push_back(&f);
            job_ = std::make_unique<WasmEmitJob>(fp, cg, o);
        }
        if (!job_->step(enough)) {
            emit_ms_ += emscripten_get_now() - t0;
            return 0;
        }
        const WasmEmitResult& got = job_->result();
        const bool more = !got.ok() && !big_stack_ && std::find(got.refused_ops.begin(), got.refused_ops.end(), "stack_size") != got.refused_ops.end();
        if (!more) break;
        big_stack_ = true;
        job_.reset();
    }
    WasmEmitResult r = std::move(job_->result());
    job_.reset();
    emit_ms_ += emscripten_get_now() - t0;
    if (!r.ok()) {
        why = "the WebAssembly emitter refuses this cart:";
        for (size_t i = 0; i < r.refusals.size() && i < 3; ++i) why += (i ? "; " : " ") + r.refusals[i];
        if (r.refusals.size() > 3) why += "; and " + std::to_string(r.refusals.size() - 3) + " more";
        return -1;
    }
    sites_ = std::move(r.sites);
    param_types_ = std::move(r.fn_param_types);
    warm_safe_ = std::move(r.fn_warm_safe);
    depth_elided_ = r.depth_elided;
    min_call_depth_ = r.min_call_depth;
    bytes_ = r.bytes.size();
    sync_ = sync;
    t_compile_start_ = emscripten_get_now();
    ecw_compile(r.bytes.data(), int(r.bytes.size()), int(id_), sync ? 1 : 0);
    return 1;
}

int WasmCart::poll(std::string& why) {
    const int st = ecw_poll(int(id_));
    if (st == 1) {
        compile_ms_ = emscripten_get_now() - t_compile_start_;
        return 1;
    }
    if (st == 0) return 0;
    char buf[512];
    ecw_error(int(id_), buf, int(sizeof buf));
    why = std::string("the browser could not compile the module: ") + buf;
    return -1;
}

bool WasmCart::instantiate(const std::vector<ThinFunction>& thfs, const std::unordered_map<std::string, NativeSig>& natives, std::string& why) {
    std::string idx, fns;
    for (const auto& kv : natives)
        if (kv.second.fn_ptr) idx += kv.first + "\t" + std::to_string(uint32_t(reinterpret_cast<uintptr_t>(kv.second.fn_ptr))) + "\n";
    for (size_t i = 0; i < thfs.size(); ++i)
        fns += thfs[i].name + "\t" + (i < param_types_.size() ? param_types_[i] : std::string()) + "\t" +
               (i < warm_safe_.size() && warm_safe_[i] ? "1" : "0") + "\n";
    if (ecw_instantiate(int(id_), idx.c_str(), fns.c_str(), int(reinterpret_cast<uintptr_t>(&ctx_->budget_remaining)),
                        int(reinterpret_cast<uintptr_t>(trap_))) != 0) {
        char buf[512];
        ecw_error(int(id_), buf, int(sizeof buf));
        why = std::string("the module could not be linked: ") + buf;
        return false;
    }
    return true;
}

bool WasmCart::warm(double budget_ms) {
    const double t0 = emscripten_get_now();
    while (warm_next_ < param_types_.size()) {
        ecw_warm(int(id_), int(warm_next_));
        ++warm_next_;
        if (budget_ms >= 0 && emscripten_get_now() - t0 >= budget_ms) break;
    }
    return warm_next_ >= param_types_.size();
}

context_t& WasmCart::begin_call(int64_t budget, int depth_limit) {
    context_t& c = *ctx_;
    c.reset_for_call();
    c.budget_remaining = budget;
    c.max_call_depth = depth_limit;
    c.call_depth = 0;
    c.has_checkpoint = false;
    c.store_quota = std::make_shared<StoreQuota>();
    return c;
}

WasmCallResult WasmCart::call(int fn, const std::vector<ThinFunction>& thfs) {
    (void)thfs;
    WasmCallResult r;
    alignas(8) int64_t out = 0;
    const int rc = ecw_call(int(id_), fn, int(reinterpret_cast<uintptr_t>(&out)));
    if (rc == 0) {
        r.value = out;
        return r;
    }
    r.trapped = true;
    uint32_t site = 0;
    std::memcpy(&site, trap_, 4);
    if (rc == 1 && site >= 1 && site <= sites_.size()) {
        const WasmTrapSite& s = sites_[site - 1];
        r.reason = TrapReason(s.reason);
        r.detail = s.detail;
        r.line = s.line;
        r.col = s.col;
        if (s.has_operands) {
            r.has_ops = true;
            std::memcpy(&r.op0, trap_ + 8, 8);
            std::memcpy(&r.op1, trap_ + 16, 8);
        }
    } else if (rc == 2) {
        r.reason = TrapReason::StackOverflow;
        r.detail = "stack overflow: the engine's own stack ran out";
    } else {
        r.reason = TrapReason::IllegalInstruction;
        r.detail = "illegal instruction (engine trap in compiled code)";
    }
    return r;
}

}  // namespace ember::console
#else
namespace ember::console {
int wasm_backend_id() { return 0; }
int wasm_live_carts() { return 0; }
}  // namespace ember::console
#endif
