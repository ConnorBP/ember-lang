// math_matrix_runner: runs one fixture (or every `// matrix-case:` entry of it)
// on a chosen backend, with an optional pass pipeline, so tests/run_math_matrix.sh
// can compare the arithmetic semantics of every backend against one expectation.
//
//   math_matrix_runner --backend interp|tw|a64-emit [--debug] [--passes SPEC] [--mba]
//                      [--gc-env] (--fn NAME | --all-cases) FILE
//
//   interp    lower (+ passes) and run through the ThinIR interpreter
//   tw        the x86-64 tree-walker (codegen.cpp), executed natively (x86-64 hosts only)
//   a64-emit  lower (+ passes) and emit ARM64 for every function; never executes
//
// Output contract = ember_cli: with --fn the exit code is (result & 0xFF), a trap
// prints "ember: RUNTIME TRAP: <detail> (<reason>)" to stderr and exits 70, a compile
// error exits 2. With --all-cases main and every matrix-case run in ONE process and
// one line per case is printed: "CASE <fn> RESULT <n>" or "CASE <fn> TRAP <reason>".
//
// GC programs: the ext_gc natives (gc_collect, gc_live, ...) are registered, the GC heap
// is reset per case and attached to the run context with the precise global-root
// descriptor, and ctx.use_gc_env is set when the program uses the GC heap (or --gc-env
// forces it), so interp and tw both build and publish GC frame records. Limits of the
// tw backend: no context register (so no try/catch), only the ext_gc natives (no
// string/array/coroutine/thread natives), and on non-Windows hosts each ext_gc native is
// reached through an ms_abi trampoline (integer-only signatures; anything else fails
// closed). tests/run_math_matrix.sh does not feed GC files to this runner.

#include "../src/engine.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/globals.hpp"
#include "../src/lifecycle.hpp"
#include "../src/context.hpp"
#include "../src/thin_interp.hpp"
#include "../src/thin_lower.hpp"
#include "../src/thin_emit.hpp"
#include "../src/ember_pass_registry.hpp"
#include "../src/ember_pass_pipeline.hpp"
#include "../src/jit_memory.hpp"
#include "../src/list_store.hpp"
#include "../src/import.hpp"
#include "../src/trap_locs.hpp"
#include "../src/source_map.hpp"
#include "../src/gc_roots.hpp"
#include "../extensions/opt/ext_opt.hpp"
#include "../extensions/gc/ext_gc.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace ember;

#if defined(__x86_64__) || defined(_M_X64)
#define MM_HAVE_TW 1
#else
#define MM_HAVE_TW 0
#endif

#if defined(__GNUC__) && !defined(_WIN32)
#define MM_W64 __attribute__((ms_abi))
#else
#define MM_W64
#endif

namespace {

struct Opts {
    std::string backend;
    std::string passes;
    std::string file;
    std::string fn;
    bool debug = false;
    bool mba = false;
    bool all_cases = false;
    bool gc_env = false;
};

// Everything the three backends share after the front end.
struct Module {
    Program prog;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, NativeSig> natives;
    StructLayoutTable layouts;
    OpOverloadTable overloads;
    GlobalsBlock gb;
    HostGlobalsLayout tgl;
    std::vector<uint8_t> gb_store;
    std::vector<uint8_t> allowlist;
    gc::GcGlobalRoots gc_roots;
    CodeGenCtx ctx;
    std::vector<std::string> cases;  // matrix-case entry points (in file order)
    std::string source;
    std::shared_ptr<SourceMap> smap;
};

std::vector<std::string> parse_cases(const std::string& src) {
    std::vector<std::string> out;
    std::istringstream in(src);
    std::string line;
    const std::string tag = "// matrix-case:";
    while (std::getline(in, line)) {
        if (line.compare(0, tag.size(), tag) != 0) continue;
        size_t p = tag.size();
        while (p < line.size() && line[p] == ' ') ++p;
        size_t e = p;
        while (e < line.size() && (std::isalnum(static_cast<unsigned char>(line[e])) || line[e] == '_')) ++e;
        if (e > p) out.push_back(line.substr(p, e - p));
    }
    return out;
}

#if MM_HAVE_TW && !defined(_WIN32)
// The ext_gc natives are SysV; tree-walker code calls natives with the Win64 ABI. Wrap
// each one in an ms_abi thunk (integer args only, at most 4 words).
void* g_mm_real[24];
typedef int64_t (*MmSysV4)(int64_t, int64_t, int64_t, int64_t);
template <int I> MM_W64 int64_t mm_thunk(int64_t a, int64_t b, int64_t c, int64_t d) {
    return reinterpret_cast<MmSysV4>(g_mm_real[I])(a, b, c, d);
}
template <int... Is> struct MmThunks { static inline void* const v[] = { reinterpret_cast<void*>(&mm_thunk<Is>)... }; };
template <int N, int... Is> struct MmMk : MmMk<N - 1, N - 1, Is...> {};
template <int... Is> struct MmMk<0, Is...> { using T = MmThunks<Is...>; };

bool wrap_natives_ms_abi(std::unordered_map<std::string, NativeSig>& natives) {
    int n = 0;
    for (auto& kv : natives) {
        NativeSig& s = kv.second;
        int words = 0;
        bool ok = !s.ret.is_float() && s.fn_ptr != nullptr;
        for (auto& p : s.params) {
            if (p.is_float() || p.is_lambda) ok = false;
            words += p.is_slice ? 2 : 1;   // a text is a pointer and a length
        }
        if (words > 4 || n >= 24) ok = false;
        if (!ok) {
            std::fprintf(stderr, "ember: tw: cannot wrap native '%s' in an ms_abi thunk\n", kv.first.c_str());
            return false;
        }
        g_mm_real[n] = s.fn_ptr;
        s.fn_ptr = MmMk<24>::T::v[n];
        ++n;
    }
    return true;
}
#endif

// Reset the globals block to zero and evaluate the initializers (as ember_cli does).
void init_globals(Module& m) {
    std::fill(m.gb_store.begin(), m.gb_store.end(), uint8_t(0));
    GlobalInitCtx gic{m.gb_store, m.gb.index, m.gb.types};
    gic.offsets = &m.gb.offsets;
    gic.sizes = &m.gb.sizes;
    gic.backing_offsets = &m.tgl.backing_offsets;
    gic.structs = &m.layouts;
    eval_global_initializers(m.prog, gic);
}

// lex/parse/sema + globals layout. Returns false (after printing) on a compile error.
bool front_end(Module& m, const Opts& o) {
    std::ifstream in(o.file, std::ios::binary);
    if (!in) { std::fprintf(stderr, "ember: cannot open %s\n", o.file.c_str()); return false; }
    std::stringstream ss; ss << in.rdbuf();
    std::string raw = ss.str();
    m.smap = std::make_shared<SourceMap>();
    {
        namespace fs = std::filesystem;
        std::unordered_set<std::string> seen;
        try {
            seen.insert(fs::weakly_canonical(fs::path(o.file)).string());
            m.source = resolve_imports(raw, fs::path(o.file).parent_path().string(), seen, m.smap.get(), o.file);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "ember: import error: %s\n", e.what());
            return false;
        }
    }
    m.cases = parse_cases(m.source);
    auto lr = tokenize(m.source, o.file.c_str());
    if (!lr.ok) { std::fprintf(stderr, "ember: lex error: %s\n", lr.error.c_str()); return false; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::fprintf(stderr, "ember: parse error: %s\n", pr.error.c_str()); return false; }
    m.prog = std::move(pr.program);
    m.slots = assign_script_slots(m.prog);   // namespace-qualified keys, like ember_cli
    m.layouts = build_struct_layouts(m.prog);
    m.prog.string_xor_key = 0;
    ext_gc::register_natives(m.natives);
    {   // the two behind `a == b` and `a < b` of texts
        std::unordered_map<std::string, NativeSig> lists;
        register_list_natives(lists);
        for (const char* n : {"__ember_text_eq", "__ember_text_cmp"}) m.natives[n] = lists.at(n);
    }
#if MM_HAVE_TW && !defined(_WIN32)
    if (o.backend == "tw" && !wrap_natives_ms_abi(m.natives)) return false;
#endif
    SemaLimits limits;
    limits.checked_arith = o.debug;
    limits.gc_env = o.gc_env;
    auto sr = sema(m.prog, m.natives, m.slots, 0, &m.overloads, &m.layouts, nullptr, &limits);
    if (!sr.ok) {
        std::fprintf(stderr, "ember: sema errors (%zu):\n", sr.errors.size());
        for (auto& e : sr.errors) std::fprintf(stderr, "  line %u: %s\n", e.line, e.msg.c_str());
        return false;
    }
    std::string lerr;
    if (!compute_host_globals_layout(m.prog, m.layouts, m.tgl, &lerr) ||
        !register_host_globals(m.prog, m.tgl, m.gb, &lerr)) {
        std::fprintf(stderr, "ember: globals layout error: %s\n", lerr.c_str());
        return false;
    }
    m.gb_store.assign(size_t(m.tgl.total_size) + 16, 0);
    m.gb.base = int64_t(reinterpret_cast<intptr_t>(m.gb_store.data()));
    g_globals_for_codegen = &m.gb;
    init_globals(m);
    m.gc_roots.base = uint64_t(m.gb.base);
    for (const auto& g : m.prog.globals) {
        if (!g.ty) continue;
        auto oit = m.gb.offsets.find(g.key());
        if (oit != m.gb.offsets.end())
            collect_gc_ref_offsets(g.ty.get(), int32_t(oit->second), &m.layouts, m.gc_roots.offs);
    }
    m.ctx.use_gc_env = m.prog.uses_gc_heap || o.gc_env;
    m.ctx.checked_arith = o.debug;
    m.ctx.debug_trap_locs = o.debug;       // GA-DIAG-04 (same --debug source)
    if (o.debug) m.ctx.debug_source_map = m.smap;
    m.ctx.globals_base = m.gb.base;
    m.ctx.globals_index = &m.gb.index;
    m.ctx.globals_types = &m.gb.types;
    m.ctx.globals_offsets = &m.gb.offsets;
    m.ctx.dispatch_base = 0;
    m.ctx.natives = &m.natives;
    m.ctx.script_slots = &m.slots;
    m.ctx.structs = &m.layouts;
    return true;
}

// The same ThinIR pipeline ember_cli builds from --passes.
struct Pipeline {
    EmberPassRegistry reg;
    EmberPassManager pm;
    EmberAnalysisManager am;
    bool active = false;
    bool init(const std::string& spec) {
        if (spec.empty()) return true;
        ext_opt::register_passes(reg);
        std::string err;
        if (!build_pipeline_from_string(spec, reg, pm, &err)) {
            std::fprintf(stderr, "ember: --passes: %s\n", err.c_str());
            return false;
        }
        active = true;
        return true;
    }
    void run(ThinFunction& thf) { if (active) pm.run(thf, am); }
};

// ---------------------------------------------------------------- interp
struct InterpState {
    std::vector<ThinFunction> thfs;
    InterpDispatch dispatch;
};

bool lower_all(Module& m, const Opts& o, Pipeline& pl, InterpState& st) {
    m.ctx.use_context_reg = true;
    m.ctx.emit_budget_checks = true;
    m.ctx.emit_depth_checks = true;
    m.ctx.max_call_depth = 512;
    m.allowlist = build_fn_allowlist(m.slots, int(m.prog.funcs.size()));
    m.ctx.fn_allowlist_base = int64_t(reinterpret_cast<intptr_t>(m.allowlist.data()));
    m.ctx.fn_slot_count = int64_t(m.prog.funcs.size());
    st.thfs.reserve(m.prog.funcs.size());
    st.dispatch.resize(m.prog.funcs.size(), nullptr);
    (void)o;
    for (auto& fn : m.prog.funcs) {
        ThinFunction thf = lower_function(fn, m.ctx);
        if (thf.blocks.empty()) {
            std::fprintf(stderr, "ember: %s: not lowerable to ThinIR (%s)\n", fn.name.c_str(),
                         thf.non_serializable_reason.c_str());
            return false;
        }
        try {
            pl.run(thf);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "ember: --passes: %s: %s\n", fn.name.c_str(), e.what());
            return false;
        }
        st.thfs.push_back(std::move(thf));
        st.dispatch[fn.slot] = &st.thfs.back();
    }
    return true;
}

struct CaseResult {
    bool trapped = false;
    int64_t value = 0;
    std::string reason;
    std::string detail;
    TrapReason trap = TrapReason::None;
    TrapLocation loc;   // GA-DIAG-04 (empty unless --debug)
};

CaseResult run_interp(Module& m, InterpState& st, const std::string& fn) {
    CaseResult r;
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) { r.trapped = true; r.reason = "missing"; r.detail = "no function " + fn; return r; }
    init_globals(m);
    auto ectx = std::make_unique<context_t>();
    ectx->budget_remaining = 1000000000;
    ectx->max_call_depth = 512;
    bool trapped = false;
    ext_gc::gc_init();
    ext_gc::gc_reset();
    ectx->gc_frame_head = nullptr;
    ext_gc::gc_attach_context(ectx.get(), m.gc_roots.empty() ? nullptr : &m.gc_roots);
    int64_t v = interpret_thin_i64_safe(*st.dispatch[it->second], st.dispatch, m.ctx, ectx.get(),
                                        nullptr, 0, &trapped);
    ext_gc::gc_detach_context(ectx.get());
    if (trapped) {
        r.trapped = true;
        r.reason = trap_reason_str(ectx->last_trap);
        r.detail = ectx->last_error;
        r.trap = ectx->last_trap;
        r.loc = effective_trap_loc(*ectx);
    } else {
        r.value = v;
    }
    return r;
}

// a64-emit --debug only: an address for ctx.trap_stub (emitted, never run).
static void mm_a64_dummy_stub(context_t*, int, const char*) {}

// ---------------------------------------------------------------- tw
#if MM_HAVE_TW
context_t* g_tw_ctx = nullptr;
extern "C" MM_W64 void mm_tw_trap(context_t* ctx, int reason, const char* detail) {
    ctx->last_trap = TrapReason(reason);
    ctx->last_error = detail ? detail : "";
    if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    std::abort();
}
typedef int64_t (MM_W64* MmMainFn)();
#if defined(__GNUC__)
__attribute__((noinline))
#endif
int64_t tw_call(void* entry, bool* trapped) {
    *trapped = false;
    g_tw_ctx->has_checkpoint = true;
    if (EMBER_SETJMP(g_tw_ctx->checkpoint)) {
        *trapped = true;
        g_tw_ctx->has_checkpoint = false;
        return 0;
    }
    int64_t r = reinterpret_cast<MmMainFn>(entry)();
    g_tw_ctx->has_checkpoint = false;
    return r;
}
#endif

// EMBER_CODE_DUMP=<dir>: <id>.bin per function + index.txt (release-identity tooling).
struct CodeDump {
    std::string dir, idx;
    bool on = false;
    CodeDump() {
        const char* d = std::getenv("EMBER_CODE_DUMP");
        if (d && *d) { dir = d; on = true; std::error_code ec; std::filesystem::create_directories(dir, ec); }
    }
    void add(int id, const std::string& name, const uint8_t* p, size_t n) {
        std::string path = dir + "/" + std::to_string(id) + ".bin";
        if (FILE* f = std::fopen(path.c_str(), "wb")) { if (n) std::fwrite(p, 1, n, f); std::fclose(f); }
        idx += std::to_string(id) + " " + name + " " + std::to_string(n) + "\n";
    }
    void finish() {
        if (FILE* f = std::fopen((dir + "/index.txt").c_str(), "wb")) { std::fwrite(idx.data(), 1, idx.size(), f); std::fclose(f); }
    }
};

}  // namespace

static void usage() {
    std::fprintf(stderr,
        "usage: math_matrix_runner --backend interp|tw|a64-emit [--debug] [--passes SPEC] [--mba]\n"
        "                          [--gc-env] (--fn NAME | --all-cases) FILE\n");
}

static int report(const Opts& o, const std::string& fn, const CaseResult& r) {
    if (o.all_cases) {
        if (r.trapped) std::printf("CASE %s TRAP %s\n", fn.c_str(), r.reason.c_str());
        else std::printf("CASE %s RESULT %lld\n", fn.c_str(), (long long)r.value);
        return 0;
    }
    if (r.trapped) {
        // Same text as ember_cli (GA-DIAG-04: with --debug, the location and caller lines).
        if (r.loc.known) {
            std::fprintf(stderr, "ember: RUNTIME TRAP: %s\n",
                         format_trap_message(r.detail, r.trap, r.loc).c_str());
            for (const std::string& l : format_trap_callers(r.loc))
                std::fprintf(stderr, "ember:   %s\n", l.c_str());
        } else {
            std::fprintf(stderr, "ember: RUNTIME TRAP: %s (%s)\n", r.detail.c_str(), r.reason.c_str());
        }
        return 70;
    }
    return int(r.value & 0xFF);
}

int main(int argc, char** argv) {
    Opts o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--backend" && i + 1 < argc) o.backend = argv[++i];
        else if (a == "--passes" && i + 1 < argc) o.passes = argv[++i];
        else if (a == "--fn" && i + 1 < argc) o.fn = argv[++i];
        else if (a == "--debug") o.debug = true;
        else if (a == "--mba") o.mba = true;
        else if (a == "--gc-env") o.gc_env = true;
        else if (a == "--all-cases") o.all_cases = true;
        else if (!a.empty() && a[0] != '-' && o.file.empty()) o.file = a;
        else { usage(); return 2; }
    }
    if (o.file.empty() || o.backend.empty() || (o.fn.empty() && !o.all_cases)) { usage(); return 2; }
    if (o.backend != "interp" && o.backend != "tw" && o.backend != "a64-emit") { usage(); return 2; }

    Module m;
    if (!front_end(m, o)) return 2;
    std::vector<std::string> entries;
    if (o.all_cases) { entries.push_back("main"); for (auto& c : m.cases) entries.push_back(c); }
    else entries.push_back(o.fn);

    if (o.backend == "interp" || o.backend == "a64-emit") {
        Pipeline pl;
        if (!pl.init(o.passes)) return 2;
        InterpState st;
        if (!lower_all(m, o, pl, st)) return 2;
        if (o.backend == "a64-emit") {
            // --debug only: a dummy trap stub so the ARM64 capture sequence is
            // emitted (never executed). Release dumps stay unchanged.
            if (o.debug) m.ctx.trap_stub = reinterpret_cast<void*>(&mm_a64_dummy_stub);
            CodeDump cd;
            int ai = 0;
            for (auto& thf : st.thfs) {
                try {
                    auto cf = emit_arm64(thf, m.ctx);
                    if (cd.on) cd.add(ai, thf.name, cf.bytes.data(), cf.bytes.size());
                    ++ai;
                } catch (const std::exception& e) {
                    std::fprintf(stderr, "ember: emit_arm64 %s: %s\n", thf.name.c_str(), e.what());
                    return 2;
                }
            }
            if (cd.on) cd.finish();
            return 0;
        }
        int rc = 0;
        for (auto& e : entries) {
            CaseResult r = run_interp(m, st, e);
            int x = report(o, e, r);
            if (!o.all_cases) rc = x;
        }
        return rc;
    }

    // tw
#if MM_HAVE_TW
    if (!o.passes.empty()) { std::fprintf(stderr, "ember: tw ignores --passes\n"); }
    m.ctx.obf.mba = o.mba;
    m.ctx.use_context_reg = false;
    auto ectx = std::make_unique<context_t>();
    g_tw_ctx = ectx.get();
    m.ctx.trap_stub = reinterpret_cast<void*>(&mm_tw_trap);
    m.ctx.trap_ctx = ectx.get();
    m.ctx.gc_frame_head_ptr = reinterpret_cast<void**>(&ectx->gc_frame_head);
    DispatchTable table(m.prog.funcs.size());
    m.ctx.dispatch_base = int64_t(table.base());
    std::vector<CompiledFn> fns;
    fns.reserve(m.prog.funcs.size());
    for (auto& fn : m.prog.funcs) {
        CompiledFn cf; std::string err;
        if (!compile_tree_walker_emit_only(fn, m.ctx, &cf, &err)) {
            std::fprintf(stderr, "ember: tw compile %s: %s\n", fn.name.c_str(), err.c_str());
            return 2;
        }
        if (!finalize(cf)) { std::fprintf(stderr, "ember: tw finalize failed\n"); return 2; }
        table.set(fn.slot, cf.entry);
        fns.push_back(std::move(cf));
    }
    {
        CodeDump cd;
        if (cd.on) {
            for (size_t i = 0; i < fns.size(); ++i)
                cd.add(m.prog.funcs[i].slot, m.prog.funcs[i].name, fns[i].bytes.data(), fns[i].bytes.size());
            cd.finish();
            return 0;
        }
    }
    int rc = 0;
    for (auto& e : entries) {
        CaseResult r;
        auto it = m.slots.find(e);
        if (it == m.slots.end()) { r.trapped = true; r.reason = "missing"; r.detail = "no function " + e; }
        else {
            init_globals(m);
            ectx->last_trap = TrapReason::None;
            ectx->last_error.clear();
            ectx->last_trap_loc = TrapLocation{};
            bool trapped = false;
            ext_gc::gc_init();
            ext_gc::gc_reset();
            ectx->gc_frame_head = nullptr;
            ext_gc::gc_attach_context(ectx.get(), m.gc_roots.empty() ? nullptr : &m.gc_roots);
            int64_t v = tw_call(table.get(it->second), &trapped);
            ext_gc::gc_detach_context(ectx.get());
            if (trapped) { r.trapped = true; r.reason = trap_reason_str(ectx->last_trap); r.detail = ectx->last_error;
                           r.trap = ectx->last_trap; r.loc = effective_trap_loc(*ectx); }
            else r.value = v;
        }
        int x = report(o, e, r);
        if (!o.all_cases) rc = x;
    }
    return rc;
#else
    std::printf("tw: unsupported\n");
    return 3;
#endif
}
