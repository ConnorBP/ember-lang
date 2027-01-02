// jit_runner - runs programs on the ThinIR interpreter and on the machine code of this host under every setting of the JIT:
// levels 0, 1 and 2, each with and without register allocation, and (x64) the tree-walking generator. tools/fuzz/README.md.
//
//   jit_runner [--passes SPEC]... [--mutant N] [--quick] FILE... | @LIST
//
// Each program's `main` is built and run with every pass setting, once more with checked arithmetic and once with a call depth of
// four. The whole outcome must be equal to the interpreter's: result bits or trap (reason, place, operands), budget units and a hash
// of the globals; against the tree-walker only result or reason and the globals. A program whose first line is `// model: N` must
// give N, one with `// model-trap: TEXT` must stop with that reason. A program on the collector's heap is lowered for it, and its
// globals are not compared (they hold addresses). Lines: DIFF, MODEL, JITFAIL, CRASH (then exit 99), and at the end SUM. Exit 0: no difference, 1: some.
#define CONF_RUNNER_PARTS_ONLY 1
#include "../../tests/backend_conf/backend_conf_runner.cpp"

#include "ext_gc.hpp"
#include "../../src/ember_pass.hpp"

#include <csignal>
#ifndef _WIN32
#include <unistd.h>
#endif

#ifdef EMBER_JIT_MUTANTS
namespace ember { extern int g_jit_mutant; }   // thin_emit.cpp: the deliberate fault to switch on
#endif

namespace {

char g_now[512];   // what runs at the moment, for the crash line

#ifndef _WIN32
void on_crash(int sig) {
    char b[640];
    const int n = std::snprintf(b, sizeof b, "CRASH sig=%d %s\n", sig, g_now);
    (void)!write(1, b, size_t(n));
    _exit(99);
}
void catch_crashes() {
    static char alt[1 << 16];
    stack_t ss{};
    ss.ss_sp = alt; ss.ss_size = sizeof alt;
    sigaltstack(&ss, nullptr);
    for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) {
        struct sigaction sa{};
        sa.sa_handler = on_crash; sa.sa_flags = SA_ONSTACK;
        sigaction(s, &sa, nullptr);
    }
}
#else
void catch_crashes() {}
#endif

struct Setting {
    const char* name;
    bool regalloc;
    const char* spec;      // apply_codegen_spec: a level or a list of option words
    bool recheck;          // the budget is looked at again after every native, as the console does
    bool tree = false;     // the tree-walking generator instead of the ThinIR backend
};
const Setting kSettings[] = {
    {"l0", false, "0", false},      {"l1", false, "1", false},      {"l2", false, "2", true},
    {"ra-l0", true, "0", false},    {"ra-l1", true, "1", false},    {"ra-l2", true, "2", false},
    {"ra-regs", true, "regs", false}, {"ra-l2-recheck", true, "2", true},
#if defined(__x86_64__)
    {"tree", false, "0", false, true},
#endif
};
const Setting kQuick[] = {{"l2", false, "2", true}, {"ra-l0", true, "0", false}, {"ra-l2", true, "2", false}};

const char* const kPasses[] = {
    "none",
    "default",
    "constprop,copyprop,instcombine,inline,forward,licm,gvn,sccp,lsr,bounds-elim,tco,dce,simplifycfg",
    "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco",
};

// A program on the collector's heap: whether, and where its globals hold pointers.
struct Heap {
    bool on = false;
    gc::GcGlobalRoots roots;
};

struct Totals { int files = 0, ran = 0, trapped = 0, refused = 0, diffs = 0, fns = 0, fns_ra = 0; } g_sum;

std::string outcome(CaseResult r, bool strict, bool globals = true) {
    char b[256];
    if (!globals) r.ghash = 0;
    if (r.trapped) {
        std::snprintf(b, sizeof b, "TRAP %s", trap_reason_str(r.reason));
        if (!strict) { char h[40]; std::snprintf(h, sizeof h, " GLOBALS %016llx", (unsigned long long)r.ghash); return std::string(b) + h; }
        std::string s = b;
        std::snprintf(b, sizeof b, " AT %u:%u OPS %lld,%lld", r.line, r.col, (long long)(r.has_ops ? r.ops[0] : 0), (long long)(r.has_ops ? r.ops[1] : 0));
        s += b;
        std::snprintf(b, sizeof b, " UNITS %lld GLOBALS %016llx", (long long)r.units, (unsigned long long)r.ghash);
        return s + b;
    }
    if (strict) std::snprintf(b, sizeof b, "RESULT %016llx UNITS %lld GLOBALS %016llx", (unsigned long long)r.value, (long long)r.units, (unsigned long long)r.ghash);
    else        std::snprintf(b, sizeof b, "RESULT %016llx GLOBALS %016llx", (unsigned long long)r.value, (unsigned long long)r.ghash);
    return b;
}

std::unordered_map<std::string, NativeSig>& natives() {
    static std::unordered_map<std::string, NativeSig> m;
    if (m.empty()) {
        ext_vec::register_natives(m); ext_quat::register_natives(m); ext_mat::register_natives(m);
        ext_string::register_natives(m); ext_array::register_natives(m); ext_map::register_natives(m);
        ext_math::register_natives(m); ext_audio::register_natives(m);
        ext_gc::register_natives(m);
        register_test_natives(m); register_list_natives(m);
    }
    return m;
}

// build_wasm_module lowers without the collector's frame records. Does it again with them (and the same passes), and finds the
// globals that hold pointers.
bool relower_for_gc(WasmBuildOutput& bo, Heap& heap, std::string* err) {
    WasmBuildState& st = *bo.state;
    st.ctx.use_gc_env = true;
    st.ctx.inline_funcs = nullptr;
    heap.on = true;
    heap.roots.base = uint64_t(st.gb.base);
    for (const auto& g : st.program.globals) {
        auto at = g.ty ? st.gb.offsets.find(g.key()) : st.gb.offsets.end();
        if (at != st.gb.offsets.end()) collect_gc_ref_offsets(g.ty.get(), int32_t(at->second), &st.layouts, heap.roots.offs);
    }
    size_t i = 0;
    for (auto& fn : st.program.funcs) {
        ThinFunction t = lower_function(fn, st.ctx);
        if (t.blocks.empty() || t.non_serializable) { *err = fn.name + " is not lowerable"; return false; }
        if (st.ctx.pass_manager) {
            EmberAnalysisManager am;
            const PassRunReport rep = st.ctx.pass_manager->run_checked(t, am);
            if (rep.stop_reason != PassStopReason::Completed && rep.stop_reason != PassStopReason::Converged) { *err = rep.error; return false; }
        }
        t.name = bo.thfs[i].name;
        bo.thfs[i++] = std::move(t);
    }
    return true;
}
// The heap of one run: empty before and after, the context's frames and the globals are its roots.
struct HeapScope {
    context_t* ctx = nullptr;
    HeapScope(Heap& heap, context_t* c) {
        if (!heap.on) return;
        ctx = c;
        ext_gc::gc_init(); ext_gc::gc_reset();
        ctx->gc_frame_head = nullptr;
        ext_gc::gc_attach_context(ctx, heap.roots.empty() ? nullptr : &heap.roots);
    }
    ~HeapScope() { if (ctx) { ext_gc::gc_detach_context(ctx); ext_gc::gc_reset(); } }
};

CaseResult run_interp(WasmBuildOutput& bo, Heap& heap, int slot, const Type* rt) {
    WasmBuildState& st = *bo.state;
    InterpDispatch dispatch(st.program.funcs.size(), nullptr);
    for (auto& t : bo.thfs) if (t.slot >= 0 && size_t(t.slot) < dispatch.size()) dispatch[size_t(t.slot)] = &t;
    CaseResult r;
    reset_globals(bo); conf_reset();
    auto ectx = std::make_unique<context_t>();
    g_cur_ctx = ectx.get();
    ectx->budget_remaining = kBudget; ectx->max_call_depth = st.ctx.max_call_depth;
    CodeGenCtx ctx = st.ctx;
    ctx.debug_trap_locs = true;
    StoreContextScope scope(ectx.get());
    std::unique_ptr<ListStore> lists = make_list_store(bo);
    HeapScope on_heap(heap, ectx.get());
    bool trapped = false;
    const int64_t v = interpret_thin_i64_safe(*dispatch[size_t(slot)], dispatch, ctx, ectx.get(), nullptr, 0, &trapped);
    if (trapped) { fill_trap(r, *ectx); ++g_sum.trapped; } else r.value = canon(v, rt);
    r.units = kBudget - (r.pending ? ectx->pending_budget_left : ectx->budget_remaining);
    r.ghash = globals_hash(bo);
    return r;
}

CaseResult run_entry(WasmBuildOutput& bo, Heap& heap, void* entry, const Type* rt) {
    CaseResult r;
    reset_globals(bo); conf_reset();
    auto ectx = std::make_unique<context_t>();
    g_cur_ctx = ectx.get();
    ectx->budget_remaining = kBudget; ectx->max_call_depth = bo.state->ctx.max_call_depth; ectx->has_checkpoint = true;
    StoreContextScope scope(ectx.get());
    std::unique_ptr<ListStore> lists = make_list_store(bo);
    HeapScope on_heap(heap, ectx.get());
    if (EMBER_SETJMP(ectx->checkpoint)) {
        ectx->has_checkpoint = false;
        fill_trap(r, *ectx);
    } else {
        const int64_t v = ember_call_void(entry, ectx.get());
        ectx->has_checkpoint = false;
        r.value = canon(v, rt);
    }
    r.units = kBudget - (r.pending ? ectx->pending_budget_left : ectx->budget_remaining);
    r.ghash = globals_hash(bo);
    return r;
}

// Compiles the program with one setting and runs main. False (and a JITFAIL line) when a function does not compile.
bool run_jit(WasmBuildOutput& bo, Heap& heap, const Setting& c, int slot, const Type* rt, CaseResult& r) {
    WasmBuildState& st = *bo.state;
    DispatchTable table(st.program.funcs.size());
    CodeGenCtx ctx = st.ctx;
    ctx.dispatch_base = int64_t(table.base());
    ctx.trap_stub = reinterpret_cast<void*>(&conf_trap);
    ctx.debug_trap_locs = true;
    ctx.enable_regalloc = c.regalloc;
    if (c.tree) { ctx.enable_ir_backend = false; ctx.pass_manager = nullptr; ctx.inline_funcs = nullptr; }
    if (c.recheck) ctx.native_budget_recheck = true;
    int level = 0;
    std::string err;
    if (!apply_codegen_spec(ctx, c.spec, &level, &err)) { std::printf("JITFAIL %s: %s\n", g_now, err.c_str()); return false; }
    std::vector<CompiledFn> fns;
    fns.reserve(st.program.funcs.size());
    bool ok = true;
    for (auto& fn : st.program.funcs) {
        CompileResult cr = compile_func_checked(fn, ctx);
        if (!cr.ok()) { std::printf("JITFAIL %s: %s: %s\n", g_now, fn.name.c_str(), cr.reason.c_str()); ok = false; break; }
        if (c.regalloc) {   // did the allocator have anything to do? (a run in which it never does proves nothing)
            ++g_sum.fns;
            CodeGenCtx off = ctx;
            off.enable_regalloc = false;
            CompileResult plain = compile_func_checked(fn, off);
            if (plain.ok() && plain.compiled.bytes != cr.compiled.bytes) ++g_sum.fns_ra;
        }
        CompiledFn cf = std::move(cr.compiled);
        if (!finalize(cf)) { std::printf("JITFAIL %s: %s: no executable memory\n", g_now, fn.name.c_str()); ok = false; break; }
        table.set(fn.slot, cf.entry);
        fns.push_back(std::move(cf));
    }
    if (ok) r = run_entry(bo, heap, table.get(slot), rt);
    for (auto& f : fns) free_executable(f.exec);
    return ok;
}

void run_file(const std::string& file, const std::string& passes, bool debug, int depth, bool quick) {
    WasmBuildInput bi;
    {
        std::ifstream f(file, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        bi.source = ss.str(); bi.path = file;
    }
    bi.passes = passes; bi.debug = debug; bi.depth_elision = true; bi.allow_imports = false;
    bi.natives = &natives(); bi.profile = WasmEmitOptions::Profile::Script;
    WasmBuildOutput bo;
    build_wasm_module(bi, bo);
    if (!bo.error.empty()) {
        ++g_sum.refused;
        if (std::getenv("JIT_RUNNER_ERRORS")) std::printf("REFUSED %s %s: %s\n", file.c_str(), passes.c_str(), bo.error.substr(0, 300).c_str());
        return;
    }
    WasmBuildState& st = *bo.state;
    Heap heap;
    if (std::string why; st.program.uses_gc_heap && !relower_for_gc(bo, heap, &why)) {
        ++g_sum.diffs;
        std::printf("JITFAIL %s passes=%s lowering for the collector: %s\n", file.c_str(), passes.c_str(), why.c_str());
        return;
    }
    g_list_places = list_places(st.program, st.gb.offsets, st.layouts);
    if (depth > 0) st.ctx.max_call_depth = depth;
    const Type* rt = nullptr;
    for (const auto& t : bo.thfs) if (t.name == "main") rt = t.ret_type;
    auto it = st.slots.find("main");
    if (it == st.slots.end()) { ++g_sum.refused; return; }
    const int slot = it->second;
    const std::string where = file + " passes=" + passes + (debug ? " debug" : "") + (depth ? " depth" : "");
    std::snprintf(g_now, sizeof g_now, "%.400s setting=interp", where.c_str());
    const CaseResult ref = run_interp(bo, heap, slot, rt);
    ++g_sum.ran;
    // what the generator's own model of the program says
    const std::string head = bi.source.substr(0, bi.source.find('\n')), kResult = "// model: ", kTrap = "// model-trap: ";
    std::string model;
    if (head.rfind(kResult, 0) == 0) {
        const long long want = std::strtoll(head.c_str() + kResult.size(), nullptr, 10);
        if (ref.trapped || ref.value != int64_t(want)) model = "a result of " + std::to_string(want);
    } else if (head.rfind(kTrap, 0) == 0) {
        const std::string want = head.substr(kTrap.size());
        if (!ref.trapped || want != trap_reason_str(ref.reason)) model = "a trap: " + want;
    }
    if (!model.empty() && !debug && depth == 0) {
        ++g_sum.diffs;
        std::printf("MODEL %s\n   model  %s\n   interp %s\n", g_now, model.c_str(), outcome(ref, true).c_str());
    }
    auto each = [&](const Setting& c) {
        if (c.tree && depth > 0) return;   // the tree-walker spends the call depth differently
        std::snprintf(g_now, sizeof g_now, "%.400s setting=%s", where.c_str(), c.name);
        CaseResult r;
        if (!run_jit(bo, heap, c, slot, rt, r)) { ++g_sum.diffs; return; }
        const std::string want = outcome(ref, !c.tree, !heap.on), got = outcome(r, !c.tree, !heap.on);
        if (got != want) { ++g_sum.diffs; std::printf("DIFF %s\n   interp %s\n   jit    %s\n", g_now, want.c_str(), got.c_str()); }
    };
    if (quick) for (const Setting& c : kQuick) each(c);
    else       for (const Setting& c : kSettings) each(c);
}

int jit_runner_main(int argc, char** argv) {
    std::vector<std::string> passes, files;
    bool quick = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--passes" && i + 1 < argc) passes.push_back(argv[++i]);
        else if (a == "--quick") quick = true;
        else if (a == "--mutant" && i + 1 < argc) {
#ifdef EMBER_JIT_MUTANTS
            ember::g_jit_mutant = std::atoi(argv[++i]);
#else
            std::fprintf(stderr, "jit_runner: --mutant needs the runner built with the faults (jit_runner_mut)\n");
            return 2;
#endif
        } else if (a[0] == '@') {
            std::ifstream f(a.substr(1));
            for (std::string l; std::getline(f, l);) if (!l.empty()) files.push_back(l);
        } else if (a[0] != '-') files.push_back(a);
        else { std::fprintf(stderr, "usage: jit_runner [--passes SPEC]... [--mutant N] [--quick] FILE... | @LIST\n"); return 2; }
    }
    if (files.empty()) { std::fprintf(stderr, "jit_runner: no file\n"); return 2; }
    if (passes.empty()) passes.assign(std::begin(kPasses), std::end(kPasses));
    catch_crashes();
    for (const auto& f : files) {
        ++g_sum.files;
        for (const auto& p : passes) run_file(f, p, false, 0, quick);
        if (!quick) {
            run_file(f, passes[passes.size() > 2 ? 2 : 0], true, 0, false);
            run_file(f, passes[0], false, 4, false);
        }
        std::fflush(stdout);
    }
    std::printf("SUM files=%d ran=%d trapped=%d refused=%d functions=%d allocated=%d diffs=%d\n", g_sum.files, g_sum.ran, g_sum.trapped,
                g_sum.refused, g_sum.fns, g_sum.fns_ra, g_sum.diffs);
    return g_sum.diffs ? 1 : 0;
}

struct JitArgs { int argc; char** argv; int rc; };

}  // namespace

// Deep programs run on the interpreter too: a thread with a stack of its own.
int main(int argc, char** argv) {
#ifndef _WIN32
    JitArgs a{argc, argv, 2};
    pthread_attr_t at;
    pthread_t th;
    auto body = [](void* p) -> void* { auto* x = static_cast<JitArgs*>(p); x->rc = jit_runner_main(x->argc, x->argv); return nullptr; };
    if (pthread_attr_init(&at) == 0 && pthread_attr_setstacksize(&at, size_t(256) << 20) == 0 && pthread_create(&th, &at, body, &a) == 0) {
        pthread_join(th, nullptr);
        return a.rc;
    }
#endif
    return jit_runner_main(argc, argv);
}
