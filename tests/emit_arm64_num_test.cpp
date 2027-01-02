// emit_arm64_num_test.cpp - the ARM64 generator for functions that only work with numbers (src/thin_emit_arm64_num.cpp) against the ordinary one.
//
// Programs of numbers are made by chance (floats of both widths, whole numbers, bools, arrays, loops, calls of scripts and natives, more values alive than
// there are registers) and compiled twice, with audio.num off and on, through the same passes as ember_aot uses. Both are run with the same arguments and
// the same budget: the result, every byte of the globals, the kind of trap and what is left of the budget must be the same. Then shapes that chance seldom
// makes: parameters that change places, sixteen parameters, a trap in the middle of a loop, a budget that ends at every possible place, and functions the
// generator must not take.
//   emit_arm64_num_test [--programs N] [--seed S] [--show]      (it runs ARM64 code: built on ARM64 only, or run under qemu)
#include "../examples/vst3_wrapper/audio_jit_recipe.hpp"
#include "../extensions/math/ext_math.hpp"
#include "../extensions/opt/ext_opt.hpp"
#include "../src/ast.hpp"
#include "../src/codegen.hpp"
#include "../src/binding_builder.hpp"
#include "../src/context.hpp"
#include "../src/dispatch_abi.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/ember_pass.hpp"
#include "../src/ember_pass_pipeline.hpp"
#include "../src/ember_pass_registry.hpp"
#include "../src/engine.hpp"
#include "../src/globals.hpp"
#include "../src/jit_memory.hpp"
#include "../src/lexer.hpp"
#include "../src/lifecycle.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/thin_emit.hpp"
#include "../src/thin_ir.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void ck(bool c, const std::string& m) { if (!c) { ++g_fail; std::printf("[FAIL] %s\n", m.c_str()); } }

extern "C" void num_test_trap(context_t* c, int reason, const char*) { c->last_trap = TrapReason(reason); if (c->has_checkpoint) EMBER_LONGJMP(c->checkpoint, 1); std::abort(); }

struct Module {
    std::vector<CompiledFn> fns;
    std::unique_ptr<DispatchTable> table;
    std::unordered_map<std::string, int> slots;
    StructLayoutTable layouts;
    Program prog;
    std::unordered_map<std::string, NativeSig> natives;
    std::vector<uint8_t> store;
    ~Module() { for (auto& f : fns) if (f.exec) free_executable(f.exec); }
};

static std::unique_ptr<Module> build(const std::string& src, bool num, std::string& err) {
    auto m = std::make_unique<Module>();
    auto lr = tokenize(src, "num");
    if (!lr.ok) { err = "lex: " + lr.error; return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { err = "parse: " + pr.error; return nullptr; }
    m->prog = std::move(pr.program);
    m->slots = assign_script_slots(m->prog);
    ext_math::register_natives(m->natives);
    m->layouts = build_struct_layouts(m->prog);
    m->prog.string_xor_key = 0;
    auto sr = sema(m->prog, m->natives, m->slots, PERM_FFI, nullptr, &m->layouts);
    if (!sr.ok) { err = "sema: " + (sr.errors.empty() ? std::string() : std::to_string(sr.errors[0].line) + ": " + sr.errors[0].msg); return nullptr; }
    HostGlobalsLayout gl;
    GlobalsBlock g;
    std::string e;
    if (!compute_host_globals_layout(m->prog, m->layouts, gl, &e) || !register_host_globals(m->prog, gl, g, &e)) { err = "globals: " + e; return nullptr; }
    m->store.assign(size_t(gl.total_size) + 64, 0);
    g.base = int64_t(reinterpret_cast<uintptr_t>(m->store.data()));
    {
        GlobalInitCtx init{m->store, g.index, g.types};
        init.offsets = &g.offsets; init.sizes = &g.sizes; init.backing_offsets = &gl.backing_offsets; init.structs = &m->layouts;
        eval_global_initializers(m->prog, init);
    }
    m->table = std::make_unique<DispatchTable>(m->prog.funcs.size());
    std::vector<uint8_t> allow = build_fn_allowlist(m->slots, int(m->slots.size()));
    CodeGenCtx ctx;
    ctx.globals_base = g.base; ctx.globals_index = &g.index; ctx.globals_offsets = &g.offsets; ctx.globals_types = &g.types;
    ctx.dispatch_base = int64_t(reinterpret_cast<uintptr_t>(m->table->base()));
    ctx.natives = &m->natives; ctx.script_slots = &m->slots; ctx.structs = &m->layouts;
    ctx.trap_stub = reinterpret_cast<void*>(&num_test_trap);
    ctx.use_context_reg = true;
    ctx.max_call_depth = DEFAULT_MAX_CALL_DEPTH;
    ctx.safe_defaults();
    ctx.fn_allowlist_base = int64_t(reinterpret_cast<uintptr_t>(allow.data()));
    ctx.fn_slot_count = int64_t(m->slots.size());
    EmberPassRegistry reg;
    EmberPassManager passes;
    ext_opt::register_passes(reg);
    if (!build_pipeline_from_string(EmberVst3::kAudioPassRecipe, reg, passes, &e)) { err = e; return nullptr; }
    ctx.pass_manager = &passes;
    ctx.enable_ir_backend = true;
    ctx.inline_funcs = &m->prog.funcs;
    ctx.inline_assume_static_module = true;
    ctx.enable_regalloc = true;
    if (!apply_codegen_spec(ctx, "2", nullptr, &e)) { err = e; return nullptr; }
    ctx.emit_depth_checks = false;      // as ember_aot: no function here calls itself
    ctx.audio.num = num;
    for (auto& fn : m->prog.funcs) {
        CompiledFn cf;
        try { cf = compile_func(fn, ctx); } catch (const std::exception& ex) { err = fn.name + ": " + ex.what(); return nullptr; }
        if (cf.bytes.empty() || !finalize(cf)) { err = fn.name + ": no code"; return nullptr; }
        m->table->set(fn.slot, cf.entry);
        m->fns.push_back(std::move(cf));
    }
    return m;
}

struct Outcome { int64_t result = 0, budget = 0; int trap = 0; std::vector<uint8_t> mem; };
static Outcome run(Module& m, const std::string& fn, int64_t a, int64_t b, int64_t budget, const std::vector<uint8_t>& start) {
    m.store = start;      // (same size: the block stays where it is)
    alignas(16) static unsigned char room[sizeof(context_t) + 64];
    auto* c = new (room) context_t;
    c->budget_remaining = budget;
    c->call_depth = 0;
    c->last_trap = TrapReason::None;
    Outcome o;
    c->has_checkpoint = true;
    if (EMBER_SETJMP(c->checkpoint)) o.trap = int(c->last_trap);
    else o.result = ember_call_i64_i64(m.table->get(m.slots.at(fn)), c, a, b);
    c->has_checkpoint = false;
    o.budget = c->budget_remaining;
    o.mem = m.store;
    c->~context_t();
    return o;
}
static bool same(const Outcome& x, const Outcome& y) { return x.trap == y.trap && x.budget == y.budget && x.mem == y.mem && (x.trap != 0 || x.result == y.result); }

// ---- programs by chance ----
struct Maker {
    uint64_t s;
    explicit Maker(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
    uint64_t r() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
    int n(int k) { return int(r() >> 20) % k < 0 ? 0 : int((r() >> 20) % uint64_t(k)); }
    int nf = 6, ns = 2, ni = 4, calls = 0;      // how many locals of each kind; whether functions may be called here
    std::string out;
    int ind = 1, loops = 0, left = 0;
    void line(const std::string& t) { out += std::string(size_t(ind) * 4, ' ') + t + "\n"; }
    std::string flit() {
        static const char* k[] = {"0.0", "1.0", "2.0", "0.5", "3.0", "27.0", "1.25", "0.3333333333333333", "1e-8", "-1.0", "-0.25", "31.0", "32.0", "0.1", "1e18", "1e-300", "5e-324", "123456.789", "0.125", "0.0625"};
        return k[n(20)];
    }
    std::string ilit() { static const char* k[] = {"0", "1", "2", "3", "7", "8", "31", "63", "4095", "4096", "-1", "-5", "-4096", "65537", "1234567890123", "-9000000000000000000", "255", "16"}; return k[n(18)]; }
    std::string index() { return n(12) == 0 ? "(na" + std::to_string(n(ni)) + " + " + i(1) + ")" : n(3) == 0 ? std::to_string(n(32)) : "(" + i(1) + " & 31)"; }
    std::string f(int d) {
        const int k = d <= 0 ? n(3) : n(calls ? 17 : 15);
        switch (k) {
        case 0: return flit();
        case 1: case 2: return "xa" + std::to_string(n(nf));
        case 3: case 4: return "(" + f(d - 1) + " + " + f(d - 1) + ")";
        case 5: return "(" + f(d - 1) + " - " + f(d - 1) + ")";
        case 6: case 7: return "(" + f(d - 1) + " * " + f(d - 1) + ")";
        case 8: return "(" + f(d - 1) + " / " + f(d - 1) + ")";
        case 9: { static const char* w[] = {"min_f64", "max_f64"}; return std::string(w[n(2)]) + "(" + f(d - 1) + ", " + f(d - 1) + ")"; }
        case 10: { static const char* w[] = {"abs_f64", "sqrt_f64", "floor_f64"}; return std::string(w[n(3)]) + "(" + f(d - 1) + ")"; }
        case 11: return "ga[" + index() + "]";
        case 12: return "(" + i(d - 1) + " as f64)";
        case 13: return "(" + g(d - 1) + " as f64)";
        case 14: return "g_f";
        case 15: return "help_f(" + f(d - 1) + ", " + i(d - 1) + ", " + f(d - 1) + ")";
        default: return n(2) ? "exp_f64(" + f(d - 1) + ")" : "many(" + f(0) + ", " + i(0) + ", " + f(0) + ", " + f(0) + ", " + i(0) + ", " + f(0) + ")";
        }
    }
    std::string g(int d) {
        switch (d <= 0 ? n(2) : n(8)) {
        case 0: { static const char* k[] = {"0.0f", "1.0f", "0.1f", "3.5f", "1000.0f", "0.001f"}; return k[n(6)]; }
        case 1: return "ya" + std::to_string(n(ns));
        case 2: return "(" + g(d - 1) + " + " + g(d - 1) + ")";
        case 3: return "(" + g(d - 1) + " - " + g(d - 1) + ")";
        case 4: return "(" + g(d - 1) + " * " + g(d - 1) + ")";
        case 5: return "(" + g(d - 1) + " / " + g(d - 1) + ")";
        case 6: return "gb[" + index() + "]";
        default: return "(" + f(d - 1) + " as f32)";
        }
    }
    std::string i(int d) {
        switch (d <= 0 ? n(3) : n(calls ? 14 : 13)) {
        case 0: return ilit();
        case 1: case 2: return "na" + std::to_string(n(ni));
        case 3: case 4: return "(" + i(d - 1) + " + " + i(d - 1) + ")";
        case 5: return "(" + i(d - 1) + " - " + i(d - 1) + ")";
        case 6: return "(" + i(d - 1) + " * " + i(d - 1) + ")";
        case 7: { static const char* w[] = {"&", "|", "^"}; return "(" + i(d - 1) + " " + w[n(3)] + " " + i(d - 1) + ")"; }
        case 8: return "(" + i(d - 1) + (n(2) ? " << " : " >> ") + (n(2) ? std::to_string(n(64)) : "(" + i(d - 1) + " & 63)") + ")";
        case 9: return "gi[" + index() + "]";
        case 10: return "(" + f(d - 1) + " as i64)";
        case 11: return "g_i";
        case 12: return "(" + i(d - 1) + " & 1023)";
        default: return "help_i(" + i(d - 1) + ", " + f(d - 1) + ")";
        }
    }
    std::string b(int d) {
        static const char* w[] = {"<", "<=", ">", ">=", "==", "!="};
        const std::string o = std::string(" ") + w[n(6)] + " ";
        switch (n(d > 0 ? 6 : 3)) {
        case 0: return i(1) + o + i(1);
        case 1: return f(1) + o + f(1);
        case 2: return g(1) + o + g(1);
        case 3: return "!(" + b(d - 1) + ")";
        case 4: return "(" + b(d - 1) + " && " + b(d - 1) + ")";
        default: return "(" + b(d - 1) + " || " + b(d - 1) + ")";
        }
    }
    void stmt(int depth) {
        if (--left < 0) return;
        const int k = n(depth > 0 ? 16 : 12);
        if (k < 5) line("xa" + std::to_string(n(nf)) + " = " + f(3) + ";");
        else if (k == 5) line("ya" + std::to_string(n(ns)) + " = " + g(2) + ";");
        else if (k < 8) line("na" + std::to_string(n(ni)) + " = " + i(2) + ";");
        else if (k == 8) line("ga[" + index() + "] = " + f(2) + ";");
        else if (k == 9) line(n(2) ? "gb[" + index() + "] = " + g(2) + ";" : "gi[" + index() + "] = " + i(2) + ";");
        else if (k == 10) line(n(2) ? "g_f = " + f(2) + ";" : "g_i = " + i(2) + ";");
        else if (k == 11) { line("{"); ++ind; const std::string t = "t" + std::to_string(loops++); line("let " + t + ": f64 = " + f(3) + ";"); line("xa" + std::to_string(n(nf)) + " = " + t + " * " + t + " + xa" + std::to_string(n(nf)) + ";"); --ind; line("}"); }
        else if (k < 14) {
            line("if (" + b(2) + ") {"); ++ind; for (int q = 1 + n(3); q > 0; --q) stmt(depth - 1); if (n(12) == 0) line("return na" + std::to_string(n(ni)) + ";"); --ind;
            if (n(2)) { line("} else {"); ++ind; for (int q = 1 + n(3); q > 0; --q) stmt(depth - 1); --ind; }
            line("}");
        } else {
            const std::string c = "k" + std::to_string(loops++);
            line("let mut " + c + ": i64 = 0;");
            line("while (" + c + " < " + std::to_string(2 + n(9)) + ") {"); ++ind;
            for (int q = 2 + n(5); q > 0; --q) stmt(depth - 1);
            if (n(6) == 0) line("if (" + b(1) + ") { " + c + " = " + c + " + 1; continue; }");
            if (n(6) == 0) line("if (" + b(1) + ") { break; }");
            line(c + " = " + c + " + 1;"); --ind; line("}");
        }
    }
    void body(int size) {
        for (int k = 0; k < nf; ++k) line("let mut xa" + std::to_string(k) + ": f64 = " + (n(2) ? "ga[" + std::to_string(k % 32) + "]" : flit()) + ";");
        for (int k = 0; k < ns; ++k) line("let mut ya" + std::to_string(k) + ": f32 = gb[" + std::to_string(k) + "];");
        for (int k = 0; k < ni; ++k) line("let mut na" + std::to_string(k) + ": i64 = " + (k == 0 ? "a" : k == 1 ? "b" : ilit()) + ";");
        left = size;
        while (left > 0) stmt(3);
        for (int k = 0; k < nf; ++k) line("ga[" + std::to_string(k % 32) + "] = xa" + std::to_string(k) + ";");
        for (int k = 0; k < ns; ++k) line("gb[" + std::to_string(k) + "] = ya" + std::to_string(k) + ";");
        std::string sum = "na0";
        for (int k = 1; k < ni; ++k) sum += " ^ na" + std::to_string(k);
        line("return " + sum + ";");
    }
    std::string program() {
        out = "global ga: f64[32] = [0.0; 32];\nglobal gb: f32[32] = [0.0f; 32];\nglobal gi: i64[32] = [0; 32];\nglobal g_f: f64 = 1.5;\nglobal g_i: i64 = 3;\n"
              "fn help_f(x: f64, k: i64, y: f64) -> f64 {\n    let mut z: f64 = x * 0.5;\n    if (k > 3) { z = z + y; }\n    let mut j: i64 = 0;\n    while (j < 3) { z = z * 1.25 - y; ga[j + 5] = z; j = j + 1; }\n    return z;\n}\n"
              "fn help_i(k: i64, y: f64) -> i64 {\n    if (y > 1.0) { return k * 3; }\n    g_i = g_i + 1;\n    return k - 2;\n}\n"
              "fn many(a: f64, k: i64, b: f64, c: f64, m: i64, d: f64) -> f64 {\n    gi[7] = k ^ m;\n    return (a - b) * c + d * (k as f64);\n}\n";
        const bool wide = n(4) == 0;
        nf = wide ? 24 + n(20) : 2 + n(10); ns = 1 + n(wide ? 8 : 3); ni = 2 + n(wide ? 20 : 5);
        calls = n(2);
        out += "fn run(a: i64, b: i64) -> i64 {\n";
        body(12 + n(40));
        out += "}\n";
        return out;
    }
};

static std::vector<uint8_t> filled(const Module& m, uint64_t seed) {
    std::vector<uint8_t> v = m.store;
    Maker r(seed);
    // the arrays come first in the block: 32 f64, 32 f32, 32 i64 (each at a multiple of 8)
    for (size_t k = 0; k < 32 && k * 8 + 8 <= v.size(); ++k) { const double x = (double(r.n(2000001)) - 1000000.0) / (r.n(3) ? 1e5 : 1e-3); std::memcpy(&v[k * 8], &x, 8); }
    for (size_t k = 0; k < 32 && 256 + k * 4 + 4 <= v.size(); ++k) { const float x = float(r.n(20001) - 10000) / 1000.0f; std::memcpy(&v[256 + k * 4], &x, 4); }
    return v;
}

// One source, both generators, the given arguments and budgets. Returns how many functions the number generator took.
static int pair(const std::string& src, const std::string& what, const std::vector<std::pair<int64_t, int64_t>>& args, const std::vector<int64_t>& budgets, long* runs, long* traps) {
    std::string e1, e2;
    auto x = build(src, false, e1), y = build(src, true, e2);
    if (!x || !y) { ck(false, what + ": does not compile: " + e1 + e2 + "\n" + src); return 0; }
    int took = 0;
    for (size_t k = 0; k < x->fns.size(); ++k) if (x->fns[k].bytes != y->fns[k].bytes) ++took;
    const std::vector<uint8_t> s = filled(*x, 7);
    for (auto& a : args) for (int64_t b : budgets) {
        const Outcome p = run(*x, "run", a.first, a.second, b, s), q = run(*y, "run", a.first, a.second, b, s);
        ++*runs;
        if (p.trap) ++*traps;
        if (!same(p, q)) {
            size_t at = 0;
            while (at < p.mem.size() && p.mem[at] == q.mem[at]) ++at;
            ck(false, what + ": run(" + std::to_string(a.first) + ", " + std::to_string(a.second) + ") with a budget of " + std::to_string(b) + ": trap " + std::to_string(p.trap) + "/" + std::to_string(q.trap) +
                   ", result " + std::to_string(p.result) + "/" + std::to_string(q.result) + ", budget " + std::to_string(p.budget) + "/" + std::to_string(q.budget) + ", first byte that differs " + std::to_string(at) + "\n" + src);
            return took;
        }
    }
    return took;
}

int main(int argc, char** argv) {
    long programs = 400; uint64_t seed = 1; bool show = false;
    for (int k = 1; k < argc; ++k) {
        const std::string a = argv[k];
        if (a == "--programs" && k + 1 < argc) programs = std::atol(argv[++k]);
        else if (a == "--seed" && k + 1 < argc) seed = std::strtoull(argv[++k], nullptr, 10);
        else if (a == "--show") show = true;
    }
#if !defined(__aarch64__)
    std::printf("emit_arm64_num_test: this machine does not run ARM64 code\n");
    return 77;
#endif
    long runs = 0, traps = 0, took = 0, fns = 0;
    for (long k = 0; k < programs && g_fail < 5; ++k) {
        Maker m(seed + uint64_t(k));
        const std::string src = m.program();
        if (show) std::printf("%s\n", src.c_str());
        took += pair(src, "program " + std::to_string(seed + uint64_t(k)), {{3, 5}, {-7, 1000000007}, {0, 0}}, {int64_t(1) << 40, 200 + m.n(3000)}, &runs, &traps);
        fns += 4;
    }
    std::printf("%ld programs by chance, %ld runs of each form, %ld of them ended in a trap; the number generator took %ld of %ld functions\n", programs, runs, traps, took, fns);
    ck(took * 10 > fns * 9, "most functions are of the kind it takes");
    ck(traps * 20 > runs && traps * 10 < runs * 9, "both kinds of end are there, a trap and a result");

    const std::vector<std::pair<int64_t, int64_t>> some = {{1, 2}, {-9, 40}, {0, 31}};
    const std::vector<int64_t> full = {int64_t(1) << 40};
    const std::string glob = "global ga: f64[32] = [0.0; 32];\nglobal gb: f32[32] = [0.0f; 32];\nglobal gi: i64[32] = [0; 32];\n";
    long n1 = 0, n2 = 0;
    // parameters that change places in the call, and all sixteen registers of them
    ck(pair(glob + "fn turn(a: f64, b: f64, c: f64, d: f64, k: i64, m: i64, n: i64) -> f64 {\n    ga[k & 3] = a * 2.0 + b * 3.0 + c * 5.0 + d * 7.0 + ((k * 11 + m * 13 + n * 17) as f64);\n    return a - b;\n}\n"
            "fn twist(a: f64, b: f64, c: f64, d: f64, k: i64, m: i64, n: i64) -> f64 {\n    let x: f64 = turn(b, c, d, a, m, n, k);\n    let y: f64 = turn(d, c, b, a, n, m, k);\n    return x * y + a + b * 2.0 + c * 4.0 + d * 8.0 + ((k - m * 2 + n * 3) as f64);\n}\n"
            "fn run(a: i64, b: i64) -> i64 {\n    ga[9] = twist(a as f64, b as f64, 0.5, 0.25, a, b, a + b);\n    return (ga[9] * 1000.0) as i64;\n}\n", "turned parameters", some, full, &n1, &n2) == 3, "turned parameters: taken");
    ck(pair(glob + "fn all(a: f64, b: f64, c: f64, d: f64, e: f64, f: f64, g: f64, h: f64, i: i64, j: i64, k: i64, l: i64, m: i64, n: i64, o: i64, p: i64) -> f64 {\n"
            "    return ((((((a * 2.0 + b) * 2.0 + c) * 2.0 + d) * 2.0 + e) * 2.0 + f) * 2.0 + g) * 2.0 + h + (((((((i * 3 + j) * 3 + k) * 3 + l) * 3 + m) * 3 + n) * 3 + o) * 3 + p) as f64;\n}\n"
            "fn run(a: i64, b: i64) -> i64 {\n    return all(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, a as f64, a, b, 3, 4, 5, 6, 7, 8) as i64;\n}\n", "sixteen parameters", some, full, &n1, &n2) == 2, "sixteen parameters: taken");
    // variables that change places in a loop (the copies at its end are a circle), floats and whole numbers, and one that is kept from the turn before
    ck(pair(glob + "fn run(a: i64, b: i64) -> i64 {\n    let mut x: f64 = 1.5; let mut y: f64 = -2.25; let mut z: f64 = a as f64; let mut i: i64 = a; let mut j: i64 = b; let mut k: i64 = 7; let mut n: i64 = 0; let mut was: f64 = 0.0;\n"
            "    while (n < 23) {\n        let t: f64 = x; x = y; y = z; z = t * 1.0625;\n        let u: i64 = i; i = j; j = k; k = u + 1;\n        ga[n] = was - x; was = x; gi[n] = i * 3 + j;\n        let m: i64 = n; n = n + 1; gi[(m + n) & 31] = gi[m] ^ n;\n    }\n"
            "    ga[30] = x; ga[31] = y * z;\n    return i * 100 + j * 10 + k;\n}\n", "a round of variables", some, full, &n1, &n2) == 1, "a round of variables: taken");
    // shifts of numbers below zero, with and without a sign, by constants and by what is only known at run time
    ck(pair(glob + "fn run(a: i64, b: i64) -> i64 {\n    let mut r: i64 = 0; let mut i: i64 = 0;\n    while (i < 24) {\n        let x: i64 = (a - i * 1000003) * 977;\n"
            "        r = r * 3 + (x >> 1) + (x >> 13) + (x >> i) + (x << 5) + (b << i);\n        let u: u64 = x as u64;\n        r = r ^ ((u >> 3) as i64) ^ ((u >> 61) as i64);\n        gi[i] = r;\n        i = i + 1;\n    }\n    return r;\n}\n",
            "shifts", some, full, &n1, &n2) == 1, "shifts: taken");
    // more values alive at once than there are registers of either kind, all of them written and read in every turn: some have to wait on the stack
    std::string crowd = glob + "fn run(a: i64, b: i64) -> i64 {\n", sum = "0.0", mix = "0";
    for (int k = 0; k < 44; ++k) { const std::string n = std::to_string(k); crowd += "    let mut x" + n + ": f64 = ((a + " + n + ") as f64) * 0.5;\n"; sum += " + x" + n + " * " + std::to_string(k + 1) + ".0"; }
    for (int k = 0; k < 34; ++k) { const std::string n = std::to_string(k); crowd += "    let mut m" + n + ": i64 = b * " + std::to_string(k + 1) + " + a;\n"; mix = "(" + mix + " ^ m" + n + ")"; }
    crowd += "    let mut t: i64 = 0;\n    while (t < 9) {\n";
    for (int k = 0; k < 44; ++k) crowd += "        x" + std::to_string(k) + " = x" + std::to_string(k) + " * 0.5 + x" + std::to_string((k + 7) % 44) + ";\n";
    for (int k = 0; k < 34; ++k) crowd += "        m" + std::to_string(k) + " = m" + std::to_string(k) + " * 3 + m" + std::to_string((k + 5) % 34) + ";\n";
    crowd += "        t = t + 1;\n    }\n    ga[3] = " + sum + ";\n    return " + mix + ";\n}\n";
    ck(pair(crowd, "more values than registers", some, full, &n1, &n2) == 1, "more values than registers: taken");
    // zeros of both signs, infinities and what is not a number, through every float operation and compare that asks for an order
    ck(pair(glob + "fn run(a: i64, b: i64) -> i64 {\n    ga[0] = 0.0; ga[1] = -1.0 * ga[0]; ga[2] = 1.0 / ga[0]; ga[3] = -1.0 / ga[0]; ga[4] = ga[2] - ga[2]; ga[5] = 1.0;\n"
            "    let mut r: i64 = 0; let mut i: i64 = 0;\n    while (i < 6) {\n        let mut j: i64 = 0;\n        while (j < 6) {\n            let p: f64 = ga[i]; let q: f64 = ga[j];\n            let lo: f64 = min_f64(p, q); let hi: f64 = max_f64(p, q);\n"
            "            r = r * 3 + ((1.0 / lo) as i64 & 7) + ((1.0 / hi) as i64 & 3);\n            if (p < q) { r = r + 1; }\n            if (p <= q) { r = r + 2; }\n            if (p > q) { r = r + 4; }\n            if (p >= q) { r = r + 8; }\n            if (p == q) { r = r + 16; }\n            if (p != q) { r = r + 32; }\n"
            "            if (!(p < q)) { r = r ^ 64; }\n            if (!(p >= q)) { r = r ^ 128; }\n            ga[8 + ((i * 6 + j) & 15)] = lo; gb[(i * 6 + j) & 31] = hi as f32; gi[(i * 6 + j) & 31] = (p as i64) ^ r;\n            j = j + 1;\n        }\n        i = i + 1;\n    }\n    return r;\n}\n",
            "orders of floats", some, full, &n1, &n2) == 1, "orders of floats: taken");
    // a loop that stores before it traps: what was stored is there, nothing behind the trap is
    const std::string loop = glob + "fn run(a: i64, b: i64) -> i64 {\n    let mut j: i64 = 0;\n    let mut x: f64 = 1.0;\n    while (j < 40) {\n        ga[j] = x;\n        gi[j & 31] = j * 7;\n        x = x * 1.5 + ga[(j + b) & 31];\n        j = j + 1;\n    }\n    return j;\n}\n";
    ck(pair(loop, "a trap in a loop", some, full, &n1, &n2) == 1 && n2 >= 3, "a trap in a loop: taken, and it traps");
    // a budget that ends at every place the function can end at
    std::vector<int64_t> every;
    for (int64_t k = 0; k < 2200; k += 7) every.push_back(k);
    pair(loop, "every budget", {{1, 2}}, every, &n1, &n2);
    // not for it: a division of whole numbers, a 32-bit whole number, a struct
    for (const char* t : {"fn run(a: i64, b: i64) -> i64 { return a / (b + 1); }\n", "fn run(a: i64, b: i64) -> i64 { let x: i32 = a as i32; return (x * 2) as i64; }\n",
                          "struct P { x: f64; y: f64; }\nfn run(a: i64, b: i64) -> i64 { let p: P = P { x: 1.0, y: a as f64 }; return (p.x + p.y) as i64; }\n"})
        ck(pair(glob + t, "left to the ordinary generator", {{5, 2}, {-8, 3}}, full, &n1, &n2) == 0, std::string("left to the ordinary generator: ") + t);
    // code no script leads to, made by hand: a value is copied, its source is written again, and both are read; the same for a checked index
    {
        static const Type i64 = [] { Type t; t.prim = Prim::I64; return t; }();
        auto op = [&](ThinOp o, VReg d, VReg a, VReg b, int64_t imm, int32_t off) { ThinInstr i; i.op = o; i.dst = d; i.src1 = a; i.src2 = b; i.imm.i = imm; i.meta.frame_off = off; i.meta.type = o == ThinOp::BoundsCheck ? nullptr : &i64; if (o == ThinOp::BoundsCheck) i.meta.trap_reason = uint8_t(TrapReason::BoundsCheck); return i; };
        ThinFunction f;
        f.name = "by_hand";
        f.ret_type = &i64;
        f.frame.frame_size = 128;
        f.frame.params.resize(2);
        for (int k = 0; k < 2; ++k) { f.frame.params[size_t(k)].name = k ? "b" : "a"; f.frame.params[size_t(k)].ty = &i64; f.frame.params[size_t(k)].off = -16 - 8 * k; f.frame.params[size_t(k)].word0 = k; }
        ThinBlock b;
        b.instrs = {op(ThinOp::LoadFrame, 1, 0, 0, 0, -16), op(ThinOp::LoadFrame, 2, 0, 0, 0, -24), op(ThinOp::BoundsCheck, 0, 1, 0, 8, 0), op(ThinOp::Move, 3, 1, 0, 0, -32), op(ThinOp::Move, 1, 2, 0, 0, -40),
                    op(ThinOp::BoundsCheck, 0, 1, 0, 8, 0), op(ThinOp::Mul, 4, 3, 0, 100, -48), op(ThinOp::Add, 5, 4, 1, 0, -56)};
        b.term.kind = TermKind::Return; b.term.ret = 5;
        f.blocks.push_back(b);
        std::unordered_map<std::string, NativeSig> natives;
        ext_math::register_natives(natives);
        CodeGenCtx ctx;
        ctx.natives = &natives; ctx.use_context_reg = true; ctx.trap_stub = reinterpret_cast<void*>(&num_test_trap);
        ctx.safe_defaults();
        ctx.emit_depth_checks = false;
        CompiledFn cf;
        const bool took = emit_arm64_num(f, ctx, cf);
        ck(took && finalize(cf), "by hand: taken");
        if (took && cf.exec) {
            Module m;
            m.table = std::make_unique<DispatchTable>(1); m.table->set(0, cf.entry); m.slots["run"] = 0;
            const std::vector<uint8_t> empty;
            const Outcome p = run(m, "run", 5, 3, 1 << 20, empty), q = run(m, "run", 5, 9, 1 << 20, empty), r = run(m, "run", 9, 3, 1 << 20, empty);
            ck(p.trap == 0 && p.result == 503, "by hand: the copy keeps what it was given (" + std::to_string(p.result) + ", want 503)");
            ck(q.trap == int(TrapReason::BoundsCheck) && r.trap == int(TrapReason::BoundsCheck), "by hand: an index is checked again after it was written");
            m.fns.push_back(std::move(cf));
        }
        // the place of an array element, asked for before its index variable is written again and read after
        {
            static int64_t arr[8] = {10, 11, 12, 13, 14, 15, 16, 17};
            ThinBlock d;
            ThinInstr ix = op(ThinOp::IndexAddr, 3, 0, 1, 0, 0), ld = op(ThinOp::LoadFrame, 4, 3, 0, 0, -32), st = op(ThinOp::StoreFrame, 0, 2, 0, 0, -16);
            ix.meta.base_kind = AbsFixup::GlobalsBase; ix.meta.addend = 0; ix.meta.width = 8;
            d.instrs = {op(ThinOp::LoadFrame, 1, 0, 0, 0, -16), op(ThinOp::LoadFrame, 2, 0, 0, 0, -24), ix, st, ld, op(ThinOp::LoadFrame, 5, 0, 0, 0, -16), op(ThinOp::Mul, 6, 4, 0, 100, -40), op(ThinOp::Add, 7, 6, 5, 0, -48)};
            d.term.kind = TermKind::Return; d.term.ret = 7;
            f.blocks = {d};
            ctx.globals_base = int64_t(reinterpret_cast<uintptr_t>(arr));
            CompiledFn ch;
            ck(emit_arm64_num(f, ctx, ch) && finalize(ch), "by hand, an element: taken");
            if (ch.exec) {
                Module m;
                m.table = std::make_unique<DispatchTable>(1); m.table->set(0, ch.entry); m.slots["run"] = 0;
                const std::vector<uint8_t> empty;
                const int64_t x = run(m, "run", 2, 5, 1 << 20, empty).result;
                ck(x == 1205, "by hand, an element: it is the one of the index as it was (" + std::to_string(x) + ", want 1205)");
                m.fns.push_back(std::move(ch));
            }
        }
        // a value read from a variable and checked, the variable written again, and both read after: a copy and a check are kept for the variable itself, so a write to it must end them (what was written in is itself written over, so that the variable stands for itself again)
        {
            ThinBlock d;
            d.instrs = {op(ThinOp::LoadFrame, 1, 0, 0, 0, -16), op(ThinOp::LoadFrame, 2, 0, 0, 0, -24), op(ThinOp::BoundsCheck, 0, 1, 0, 8, 0), op(ThinOp::Move, 3, 1, 0, 0, -32), op(ThinOp::Add, 7, 2, 0, 1, -56), op(ThinOp::StoreFrame, 0, 7, 0, 0, -16),
                        op(ThinOp::Add, 7, 2, 0, 50, -56), op(ThinOp::Mul, 4, 3, 0, 100, -40), op(ThinOp::LoadFrame, 5, 0, 0, 0, -16), op(ThinOp::BoundsCheck, 0, 5, 0, 8, 0), op(ThinOp::Add, 6, 4, 5, 0, -48)};
            d.term.kind = TermKind::Return; d.term.ret = 6;
            f.blocks = {d};
            CompiledFn ch;
            ck(emit_arm64_num(f, ctx, ch) && finalize(ch), "by hand, a variable: taken");
            if (ch.exec) {
                Module m;
                m.table = std::make_unique<DispatchTable>(1); m.table->set(0, ch.entry); m.slots["run"] = 0;
                const std::vector<uint8_t> empty;
                const int64_t x = run(m, "run", 5, 2, 1 << 20, empty).result;
                ck(x == 503, "by hand, a variable: the copy keeps what it was given (" + std::to_string(x) + ", want 503)");
                ck(run(m, "run", 5, 7, 1 << 20, empty).trap == int(TrapReason::BoundsCheck), "by hand, a variable: it is checked again after it was written");
                m.fns.push_back(std::move(ch));
            }
        }
        // a compare whose operand is written again before the branch that asks for it
        f.blocks.clear();
        ThinBlock c, yes, no;
        ThinInstr less = op(ThinOp::Cmp, 3, 1, 0, 8, -32);
        less.meta.cmp = 2;
        c.instrs = {op(ThinOp::LoadFrame, 1, 0, 0, 0, -16), op(ThinOp::LoadFrame, 2, 0, 0, 0, -24), less, op(ThinOp::StoreFrame, 0, 2, 0, 0, -16)};
        c.term.kind = TermKind::Branch; c.term.cond = 3; c.term.target = 1; c.term.false_target = 2;
        yes.id = 1; yes.instrs = {op(ThinOp::LoadFrame, 1, 0, 0, 0, -16), op(ThinOp::Add, 4, 1, 0, 1000, -48)}; yes.term.kind = TermKind::Return; yes.term.ret = 4;
        no.id = 2; no.instrs = {op(ThinOp::LoadFrame, 1, 0, 0, 0, -16), op(ThinOp::Add, 5, 1, 0, 2000, -56)}; no.term.kind = TermKind::Return; no.term.ret = 5;
        f.blocks = {c, yes, no};
        CompiledFn cg;
        ck(emit_arm64_num(f, ctx, cg) && finalize(cg), "by hand, a compare: taken");
        if (cg.exec) {
            Module m;
            m.table = std::make_unique<DispatchTable>(1); m.table->set(0, cg.entry); m.slots["run"] = 0;
            const std::vector<uint8_t> empty;
            const int64_t x = run(m, "run", 5, 90, 1 << 20, empty).result, y = run(m, "run", 90, 5, 1 << 20, empty).result;
            ck(x == 1090 && y == 2005, "by hand, a compare: it asks for the value it had (" + std::to_string(x) + ", " + std::to_string(y) + "; want 1090, 2005)");
            m.fns.push_back(std::move(cg));
        }
    }
    // the comparison itself: a program with one other constant must not pass as the same
    {
        std::string e;
        std::string changed = loop;
        changed.replace(changed.find("1.5"), 3, "1.6");
        auto x = build(loop, false, e), y = build(changed, true, e);
        ck(x && y, "control: compiles");
        if (x && y) { const auto s = filled(*x, 7); ck(!same(run(*x, "run", 1, 2, 1 << 20, s), run(*y, "run", 1, 2, 1 << 20, s)), "control: another constant is seen"); }
    }
    std::printf("emit_arm64_num_test: %s\n", g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
