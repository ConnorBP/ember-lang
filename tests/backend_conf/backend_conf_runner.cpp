// backend_conf_runner - runs one script's entry points on the ThinIR interpreter and the native JIT of this host, and writes the
// WebAssembly module for the same IR. Part of the backend conformance suite (docs/planning/plan_WASM_BACKEND.md section 8).
//
//   backend_conf_runner [--passes SPEC] [--mutant N] [--wasm-out FILE] [--cases a,b,c] [--no-interp] [--no-jit] FILE
//
// Output, one line per case and backend, identical in form on every backend so the driver can compare them as text:
//   <backend> <fn> RESULT <hex>  UNITS <n> GHASH <hash>
//   <backend> <fn> TRAP <reason> LOC <line>:<col> OPS <a>,<b>|- UNITS <n> GHASH <hash>
// A script the wasm emitter refuses prints `REFUSED <construct>` lines (one per reason) and `wasm-refused` and writes no module.
#include "../../src/codegen.hpp"
#include "../../src/context.hpp"
#include "../../src/dispatch_table.hpp"
#include "../../src/engine.hpp"
#include "../../src/thin_interp.hpp"
#include "../../src/trap_locs.hpp"
#include "../../src/thin_ir.hpp"
#include "../../src/wasm_build.hpp"
#include "../../src/store_context.hpp"
#include "ext_array.hpp"
#include "ext_audio.hpp"
#include "ext_map.hpp"
#include "ext_math.hpp"
#include "ext_mat.hpp"
#include "ext_quat.hpp"
#include "ext_string.hpp"
#include "ext_vec.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#ifndef _WIN32
#include <pthread.h>
#endif

using namespace ember;

namespace {

struct Opts {
    std::string file, passes = "default", wasm_out, cases_arg;
    int mutant = 0;
    bool interp = true, jit = true;
};

constexpr int64_t kBudget = 50000000;   // keep in step with BUDGET in run_wasm.cjs

std::string hex64(uint64_t v) { char b[32]; std::snprintf(b, sizeof b, "0x%016llx", (unsigned long long)v); return b; }

uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

int64_t canon(int64_t v, const Type* t) {
    // A return value's bits as the language defines them: normalised to the declared width.
    if (!t || !t->is_int()) return v;
    switch (t->prim) {
    case Prim::Bool: case Prim::U8: return int64_t(uint8_t(v));
    case Prim::I8: return int64_t(int8_t(v));
    case Prim::U16: return int64_t(uint16_t(v));
    case Prim::I16: return int64_t(int16_t(v));
    case Prim::U32: return int64_t(uint32_t(v));
    case Prim::I32: return int64_t(int32_t(v));
    default: return v;
    }
}

struct CaseResult {
    bool trapped = false;
    int64_t value = 0;
    TrapReason reason = TrapReason::None;
    uint32_t line = 0, col = 0;
    bool has_ops = false;
    int64_t ops[2] = {0, 0};
    int64_t units = 0;
    uint64_t ghash = 0;
};

void print_case(const char* backend, const std::string& fn, CaseResult r) {
    // control: CONF_PERTURB=<backend> makes that backend disagree on purpose, to prove the driver reports a difference
    if (const char* pb = std::getenv("CONF_PERTURB")) if (!r.trapped && std::strcmp(pb, backend) == 0) r.value ^= 1;
    if (r.trapped) {
        char ops[96] = "-";
        if (r.has_ops) std::snprintf(ops, sizeof ops, "%lld,%lld", (long long)r.ops[0], (long long)r.ops[1]);
        std::printf("%s %s TRAP %s LOC %u:%u OPS %s UNITS %lld GHASH %016llx\n", backend, fn.c_str(), trap_reason_str(r.reason), r.line, r.col, ops,
                    (long long)r.units, (unsigned long long)r.ghash);
    } else {
        std::printf("%s %s RESULT %s UNITS %lld GHASH %016llx\n", backend, fn.c_str(), hex64(uint64_t(r.value)).c_str(), (long long)r.units,
                    (unsigned long long)r.ghash);
    }
}

void fill_trap(CaseResult& r, const context_t& ectx) {
    r.trapped = true;
    r.reason = ectx.last_trap;
    if (std::getenv("CONF_DETAIL")) std::fprintf(stderr, "trap detail: %s\n", ectx.last_error.c_str());
    TrapLocation l = effective_trap_loc(ectx);
    if (l.known) {
        r.line = l.site.line; r.col = l.site.col;
        if (l.operand_count == 2) { r.has_ops = true; r.ops[0] = l.operands[0]; r.ops[1] = l.operands[1]; }
    }
}

context_t* g_trap_ctx = nullptr;
extern "C" void conf_trap(context_t* ctx, int reason, const char* detail) {
    ctx->last_trap = TrapReason(reason);
    ctx->last_error = detail ? detail : "";
    if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    std::abort();
}

void reset_globals(WasmBuildOutput& bo) {
    auto& st = *bo.state;
    std::fill(st.store.begin(), st.store.end(), uint8_t(0));
    std::copy(bo.globals_image.begin(), bo.globals_image.end(), st.store.begin());
}
uint64_t globals_hash(WasmBuildOutput& bo) { return fnv(bo.state->store.data(), bo.globals_image.size()); }

}  // namespace

static int runner_main(int argc, char** argv) {
    Opts o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--passes" && i + 1 < argc) o.passes = argv[++i];
        else if (a == "--mutant" && i + 1 < argc) o.mutant = std::atoi(argv[++i]);
        else if (a == "--wasm-out" && i + 1 < argc) o.wasm_out = argv[++i];
        else if (a == "--cases" && i + 1 < argc) o.cases_arg = argv[++i];
        else if (a == "--no-interp") o.interp = false;
        else if (a == "--no-jit") o.jit = false;
        else if (!a.empty() && a[0] != '-' && o.file.empty()) o.file = a;
        else { std::fprintf(stderr, "usage: backend_conf_runner [--passes SPEC] [--mutant N] [--wasm-out FILE] [--cases a,b] [--no-interp] [--no-jit] FILE\n"); return 2; }
    }
    if (o.file.empty()) { std::fprintf(stderr, "backend_conf_runner: no file\n"); return 2; }

    WasmBuildInput bi;
    {
        std::ifstream f(o.file, std::ios::binary);
        if (!f) { std::fprintf(stderr, "backend_conf_runner: cannot read %s\n", o.file.c_str()); return 2; }
        std::stringstream ss; ss << f.rdbuf();
        bi.source = ss.str();
        bi.path = o.file;
    }
    bi.passes = o.passes;
    bi.mutant = o.mutant;
    bi.depth_elision = true;
    bi.allow_imports = false;   // library functions are not compared bit for bit (docs 1.4)
    // The corpus scripts use the whole standard extension set at the front end; the wasm emitter then refuses what it cannot do.
    std::unordered_map<std::string, NativeSig> natives;
    {
        const char* skip = std::getenv("CONF_SKIP");   // debugging: comma list of extensions to leave out
        auto on = [&](const char* n) { return !skip || !std::strstr(skip, n); };
        if (on("vec")) ext_vec::register_natives(natives);
        if (on("quat")) ext_quat::register_natives(natives);
        if (on("mat")) ext_mat::register_natives(natives);
        if (on("string")) ext_string::register_natives(natives);
        if (on("array")) ext_array::register_natives(natives);
        if (on("map")) ext_map::register_natives(natives);
    }
    ext_math::register_natives(natives); ext_audio::register_natives(natives);
    bi.natives = &natives;
    bi.profile = WasmEmitOptions::Profile::Script;

    WasmBuildOutput bo;
    build_wasm_module(bi, bo);
    if (!bo.error.empty()) { { std::string e = bo.error; for (auto& ch : e) if (ch == '\n') ch = ';'; std::printf("COMPILE-ERROR %s\n", e.substr(0, 300).c_str()); } return 4; }
    WasmBuildState& st = *bo.state;
    // Hand-built IR for the cases the front end never produces (the plan, section 8.3). The script only supplies a function named
    // main; its body is replaced here so that every backend runs the same synthetic function.
    if (bo.thfs.size() >= 1 && bi.source.find("// synthetic: home_alias") != std::string::npos) {
        // A vreg's frame home is also a variable slot: ConstInt writes 7 to the home at -16 and a LoadFrame of -16 must read it back.
        ThinFunction& f = bo.thfs[0];
        f.blocks.clear();
        ThinBlock b0; b0.id = 0;
        ThinInstr c; c.op = ThinOp::ConstInt; c.dst = 1; c.imm.i = 7; c.meta.frame_off = -16; c.meta.type = &type_i64(); c.meta.width = 8;
        ThinInstr l; l.op = ThinOp::LoadFrame; l.dst = 2; l.meta.frame_off = -16; l.meta.type = &type_i64(); l.meta.width = 8;
        b0.instrs = {c, l};
        b0.term.kind = TermKind::Return; b0.term.ret = 2;
        f.blocks.push_back(b0);
        std::vector<const ThinFunction*> ptrs{&f};
        WasmEmitOptions opt;
        opt.profile = WasmEmitOptions::Profile::Script;
        opt.globals_image = &bo.globals_image;
        opt.mutant = o.mutant;
        bo.emit = emit_wasm_module(ptrs, st.ctx, opt);
        o.jit = false;   // the JIT compiles the original source, not this hand-built function: interpreter against wasm only
        std::printf("SKIP jit synthetic-ir\n");
    }
    if (std::getenv("CONF_DUMP_IR")) for (auto& t : bo.thfs) std::fprintf(stderr, "%s\n", dump(t).c_str());

    // Programs on the tracing GC heap need the collector attached to every context; their natives are out of scope for the wasm
    // emitter (it refuses the heap natives), so only the front end and the refusal list are reported for them.
    if (st.program.uses_gc_heap) {
        if (!o.wasm_out.empty() && !bo.emit.ok())
            for (size_t i = 0; i < bo.emit.refusals.size(); ++i)
                std::printf("REFUSED %s :: %s\n", i < bo.emit.refused_ops.size() ? bo.emit.refused_ops[i].c_str() : "?", bo.emit.refusals[i].c_str());
        std::printf("NATIVE-SKIP gc-heap\n");
        return 0;
    }
    // the entry points: main plus the requested cases
    std::vector<std::string> cases;
    if (!o.cases_arg.empty()) {
        std::stringstream cs(o.cases_arg);
        std::string c;
        while (std::getline(cs, c, ',')) if (!c.empty()) cases.push_back(c);
    } else cases.push_back("main");

    auto fn_ret = [&](const std::string& name) -> const Type* {
        for (const auto& t : bo.thfs) if (t.name == name) return t.ret_type;
        return nullptr;
    };
    auto fn_slot = [&](const std::string& name) -> int {
        auto it = st.slots.find(name);
        return it == st.slots.end() ? -1 : it->second;
    };

    // the module for the wasm backend
    if (!o.wasm_out.empty()) {
        if (!bo.emit.ok()) {
            for (size_t i = 0; i < bo.emit.refusals.size(); ++i)
                std::printf("REFUSED %s :: %s\n", i < bo.emit.refused_ops.size() ? bo.emit.refused_ops[i].c_str() : "?", bo.emit.refusals[i].c_str());
            std::printf("wasm-refused\n");
        } else {
            std::ofstream out(o.wasm_out, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bo.emit.bytes.data()), std::streamsize(bo.emit.bytes.size()));
        }
    }

    // ----- the interpreter -----
    if (o.interp) {
        InterpDispatch dispatch(st.program.funcs.size(), nullptr);
        for (auto& t : bo.thfs) if (t.slot >= 0 && size_t(t.slot) < dispatch.size()) dispatch[size_t(t.slot)] = &t;
        for (const auto& name : cases) {
            CaseResult r;
            const int slot = fn_slot(name);
            if (slot < 0 || !dispatch[size_t(slot)]) { r.trapped = true; r.reason = TrapReason::IllegalInstruction; print_case("interp", name, r); continue; }
            reset_globals(bo);
            auto ectx = std::make_unique<context_t>();
            ectx->budget_remaining = kBudget;
            ectx->max_call_depth = st.ctx.max_call_depth;
            CodeGenCtx ctx = st.ctx;
            ctx.debug_trap_locs = true;
            bool trapped = false;
            StoreContextScope store_scope(ectx.get());
            int64_t v = interpret_thin_i64_safe(*dispatch[size_t(slot)], dispatch, ctx, ectx.get(), nullptr, 0, &trapped);
            if (trapped) fill_trap(r, *ectx); else r.value = canon(v, fn_ret(name));
            r.units = kBudget - ectx->budget_remaining;
            r.ghash = globals_hash(bo);
            print_case("interp", name, r);
        }
    }

    // ----- the native JIT of this host (x64 or aarch64) -----
    if (o.jit) {
        DispatchTable table(st.program.funcs.size());
        CodeGenCtx ctx = st.ctx;
        ctx.dispatch_base = int64_t(table.base());
        ctx.trap_stub = reinterpret_cast<void*>(&conf_trap);
        ctx.debug_trap_locs = true;
        std::vector<CompiledFn> fns;
        fns.reserve(st.program.funcs.size());
        bool compiled = true;
        for (auto& fn : st.program.funcs) {
            CompileResult cr = compile_func_checked(fn, ctx);
            if (!cr.ok()) { std::printf("jit-compile-failed %s: %s\n", fn.name.c_str(), cr.reason.c_str()); compiled = false; break; }
            CompiledFn cf = std::move(cr.compiled);
            if (!finalize(cf)) { std::printf("jit-compile-failed %s: finalize\n", fn.name.c_str()); compiled = false; break; }
            table.set(fn.slot, cf.entry);
            fns.push_back(std::move(cf));
        }
        if (compiled) {
            for (const auto& name : cases) {
                CaseResult r;
                const int slot = fn_slot(name);
                if (slot < 0) { r.trapped = true; r.reason = TrapReason::IllegalInstruction; print_case("jit", name, r); continue; }
                reset_globals(bo);
                auto ectx = std::make_unique<context_t>();
                ectx->budget_remaining = kBudget;
                ectx->max_call_depth = st.ctx.max_call_depth;
                ectx->has_checkpoint = true;
                StoreContextScope store_scope(ectx.get());
                int64_t v = 0;
                if (EMBER_SETJMP(ectx->checkpoint)) {
                    ectx->has_checkpoint = false;
                    fill_trap(r, *ectx);
                } else {
                    v = ember_call_void(table.get(slot), ectx.get());
                    ectx->has_checkpoint = false;
                    r.value = canon(v, fn_ret(name));
                }
                r.units = kBudget - ectx->budget_remaining;
                r.ghash = globals_hash(bo);
                print_case("jit", name, r);
            }
        }
    }
    return 0;
}

// The scripts run on a thread with its own 256 MiB stack, so a deep case (stack_frames.ember: frames of 16 KB to the depth limit of
// 512, about 8 MiB; the front end allows frames up to 32 KB, 16 MiB) does not depend on the process's stack limit (8 MiB on Linux and
// macOS main threads, 1 MiB on Windows). The mapping is lazy; only the pages a script touches are committed.
#ifndef _WIN32
namespace {
struct MainArgs { int argc; char** argv; int rc; };
void* runner_thread(void* p) { auto* a = static_cast<MainArgs*>(p); a->rc = runner_main(a->argc, a->argv); return nullptr; }
}  // namespace
int main(int argc, char** argv) {
    MainArgs a{argc, argv, 2};
    pthread_attr_t at;
    pthread_t th;
    if (pthread_attr_init(&at) != 0 || pthread_attr_setstacksize(&at, size_t(256) << 20) != 0 || pthread_create(&th, &at, runner_thread, &a) != 0)
        return runner_main(argc, argv);  // no thread: run on the main stack
    pthread_join(th, nullptr);
    return a.rc;
}
#else
int main(int argc, char** argv) { return runner_main(argc, argv); }
#endif
