// emit_arm64_num_test.cpp - the ARM64 generator for functions that only work with numbers (src/thin_emit_arm64_num.cpp) against the ordinary one.
//
// Programs are made by chance, each with one function of every kind the generator takes (KINDS below: floats of both widths, whole numbers with and without
// a sign, bools as parameters and results, samples of a sound inside loops, calls of scripts and natives, more values alive than there are registers), and
// compiled twice, with audio.num off and on, through the same passes and switches as ember_aot uses. Both are run with the same arguments, the same sound
// (both precisions, a missing channel, a short block, no context at all), with flush-to-zero off and on as on the sound thread, and with the same budget:
// the result, every byte of the globals and of the sound, the kind of trap and what is left of the budget must be the same. Then shapes that chance seldom
// makes, and functions the generator must not take. Whether it took a function is asked of the generator itself (emit_arm64_num_made): every kind
// by its name, so that one it began to refuse would not pass as "the same".
//   emit_arm64_num_test [--programs N] [--seed S] [--show]      (it runs ARM64 code: built on ARM64 only, or run under qemu)
#include "../examples/vst3_wrapper/audio_jit_recipe.hpp"
#include "../extensions/audio/ext_audio.hpp"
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
    std::vector<std::string> names;      // of fns
    std::vector<char> taken;             // by the number generator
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
    ext_audio::register_natives(m->natives);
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
    ctx.audio.inline_samples = true;    // the filters' sample access, as inline code
    ctx.audio.num = num;
    for (auto& fn : m->prog.funcs) {
        CompiledFn cf;
        const uint64_t before = emit_arm64_num_made();
        try { cf = compile_func(fn, ctx); } catch (const std::exception& ex) { err = fn.name + ": " + ex.what(); return nullptr; }
        if (cf.bytes.empty() || !finalize(cf)) { err = fn.name + ": no code"; return nullptr; }
        m->table->set(fn.slot, cf.entry);
        m->names.push_back(fn.name);
        m->taken.push_back(char(emit_arm64_num_made() != before));
        m->fns.push_back(std::move(cf));
    }
    return m;
}

// ---- the sound a run sees: two channels of 64 samples, of which the block has 48, so that a sample read or written past the block shows ----
struct Sound {
    static constexpr int kLen = 64, kBlock = 48;
    ext_audio::AudioContext cx;
    float in32[2][kLen], out32[2][kLen];
    double in64[2][kLen], out64[2][kLen];
    void *in[2], *out[2];
    enum { F32, F64, Missing, Short, NoContext, Mono, Kinds };
    void set(int kind) {
        uint64_t s = 0x9E3779B97F4A7C15ull;
        auto r = [&s] { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return double(int64_t(s) >> 11) / 4503599627370496.0; };
        for (int c = 0; c < 2; ++c) for (int k = 0; k < kLen; ++k) { in64[c][k] = r(); in32[c][k] = float(r()); out64[c][k] = -0.5 - k; out32[c][k] = 0.25f + float(k); }
        in64[0][5] = 1e-310; in32[0][5] = 1e-40f;       // too small to be normal numbers: with flush-to-zero they count as 0
        const bool wide = kind == F64 || kind == Short || kind == Mono;
        for (int c = 0; c < 2; ++c) { in[c] = wide ? static_cast<void*>(in64[c]) : in32[c]; out[c] = wide ? static_cast<void*>(out64[c]) : out32[c]; }
        if (kind == Missing) { in[1] = nullptr; out[0] = nullptr; }
        cx = ext_audio::AudioContext{};
        cx.sample_rate = 48000; cx.block_size = kind == Short ? 9 : kBlock;
        cx.num_input_channels = kind == Mono ? 1 : 2; cx.num_output_channels = kind == Short ? 1 : 2;      // (one input with two outputs, and two with one)
        cx.input_buffer_ptr = int64_t(reinterpret_cast<uintptr_t>(in)); cx.output_buffer_ptr = int64_t(reinterpret_cast<uintptr_t>(out));
        cx.sample_precision = wide ? 64 : 32;
    }
};
static Sound g_sound;

struct How { int sound = -1; bool fz = false; };      // sound: the first argument is the sound's context (one of the kinds above); fz: flush-to-zero, as the sound thread has it
struct Outcome { int64_t result = 0, budget = 0; int trap = 0; std::vector<uint8_t> mem; };
static Outcome run(Module& m, const std::string& fn, int64_t a, int64_t b, int64_t budget, const std::vector<uint8_t>& start, How how = {}) {
    m.store = start;      // (same size: the block stays where it is)
    static int64_t first = 0;      // (static, as `was` below: a longjmp comes back over it)
    first = a;
    if (how.sound >= 0) { g_sound.set(how.sound); first = how.sound == Sound::NoContext ? 0 : int64_t(reinterpret_cast<uintptr_t>(&g_sound.cx)); }
    ext_audio::ScopedContextGuard guard(&g_sound.cx);
    alignas(16) static unsigned char room[sizeof(context_t) + 64];
    auto* c = new (room) context_t;
    c->budget_remaining = budget;
    c->call_depth = 0;
    c->last_trap = TrapReason::None;
    Outcome o;
    c->has_checkpoint = true;
#if defined(__aarch64__)
    static uint64_t was = 0;      // (static: it is read again after a longjmp)
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(was));
    if (how.fz) __asm__ __volatile__("msr fpcr, %0" :: "r"(was | (uint64_t(1) << 24)));
#endif
    if (EMBER_SETJMP(c->checkpoint)) o.trap = int(c->last_trap);
    else o.result = ember_call_i64_i64(m.table->get(m.slots.at(fn)), c, first, b);
#if defined(__aarch64__)
    __asm__ __volatile__("msr fpcr, %0" :: "r"(was));
#endif
    c->has_checkpoint = false;
    o.budget = c->budget_remaining;
    o.mem = m.store;
    if (how.sound >= 0) {
        const auto* p = reinterpret_cast<const uint8_t*>(g_sound.out32);
        o.mem.insert(o.mem.end(), p, p + sizeof g_sound.out32);
        p = reinterpret_cast<const uint8_t*>(g_sound.out64);
        o.mem.insert(o.mem.end(), p, p + sizeof g_sound.out64);
    }
    c->~context_t();
    return o;
}
static bool same(const Outcome& x, const Outcome& y) { return x.trap == y.trap && x.budget == y.budget && x.mem == y.mem && (x.trap != 0 || x.result == y.result); }

// ---- programs by chance ----
// The functions of a program, each of another kind; every one of them must be taken by the number generator.
static const char* const KINDS[] = {"help_f", "help_i", "many", "bools", "unsigned_", "small", "samples", "run"};
struct Maker {
    uint64_t s;
    explicit Maker(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
    uint64_t r() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
    int n(int k) { return int((r() >> 20) % uint64_t(k)); }
    int nf = 6, ns = 2, ni = 4, nu = 2, nb = 2;      // how many locals of each kind
    bool calls = false, sound = false;               // whether functions may be called here, and whether there is a sound (cx)
    std::string out;
    int ind = 1, names = 0, left = 0;
    std::vector<std::string> turns;                  // the counters of the loops around this place
    std::vector<int> most;                           // ... and how often they turn
    static std::string N(int k) { return std::to_string(k); }
    void line(const std::string& t) { out += std::string(size_t(ind) * 4, ' ') + t + "\n"; }
    std::string flit() {
        static const char* k[] = {"0.0", "1.0", "2.0", "0.5", "3.0", "27.0", "1.25", "0.3333333333333333", "1e-8", "-1.0", "-0.25", "31.0", "32.0", "0.1", "1e18", "1e-300", "5e-324", "123456.789", "0.125", "0.0625",
                                  "1e-308", "2.2250738585072014e-308", "0.9999999999999999", "1e-160", "1e308", "-0.0"};
        return k[n(26)];
    }
    std::string glit() { static const char* k[] = {"0.0f", "1.0f", "0.1f", "3.5f", "1000.0f", "0.001f", "-2.5f", "1e-38f", "1e-45f", "16777217.0f"}; return k[n(10)]; }
    std::string ilit() { static const char* k[] = {"0", "1", "2", "3", "7", "8", "31", "63", "4095", "4096", "-1", "-5", "-4096", "65537", "1234567890123", "-9000000000000000000", "255", "16"}; return k[n(18)]; }
    std::string ulit() { static const char* k[] = {"(0 as u64)", "(1 as u64)", "(5 as u64)", "(4096 as u64)", "(-1 as u64)", "(-3 as u64)", "(1234567890123 as u64)", "(-9000000000000000000 as u64)"}; return k[n(8)]; }
    // (an index that may lie outside the array is a trap; few programs may end there, for what stands behind it is not compared)
    std::string index() { return n(150) == 0 ? "(na" + N(n(ni)) + " + " + i(1) + ")" : n(3) == 0 ? N(n(32)) : n(3) == 0 && !turns.empty() && most.back() <= 20 ? "(" + turns.back() + " + " + N(n(9)) + ")" : "(" + i(1) + " & 31)"; }
    // a sample: mostly the one of the loop's turn, of a channel that is fixed, or changes, or is not there; no trap, whatever it is
    std::string where() {
        const std::string ch = n(3) ? N(n(8) == 0 ? 2 : n(2)) : n(2) ? "(na" + N(n(ni)) + " & 1)" : "na" + N(n(ni));
        return "cx, " + ch + ", " + (turns.empty() || n(3) == 0 ? "(" + i(1) + " & 63)" : n(2) ? turns.back() : "(" + turns.back() + " * 7 - 3)");
    }
    std::string f(int d) {
        const int k = d <= 0 ? n(3) : n(18 + (sound ? 2 : 0) + (calls ? 4 : 0));
        switch (k) {
        case 0: return flit();
        case 1: case 2: return "xa" + N(n(nf));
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
        case 15: return "(" + u(d - 1) + " as f64)";
        case 16: return "(" + flit() + (n(2) ? " * " : " - ") + flit() + ")";
        case 17: return n(3) ? "(" + f(d - 1) + " * " + flit() + ")" : "exp_f64(" + f(d - 1) + ")";
        default: break;
        }
        if (sound && k < 20) return n(3) ? "audio_load_sample_f64(" + where() + ")" : "(audio_load_sample(" + where() + ") as f64)";
        switch (n(4)) {
        case 0: return "help_f(" + f(d - 1) + ", " + i(d - 1) + ", " + f(d - 1) + ")";
        case 1: return "many(" + f(0) + ", " + i(0) + ", " + f(0) + ", " + f(0) + ", " + i(0) + ", " + f(0) + ")";
        case 2: return "(small(" + g(d - 1) + ", " + i(0) + ") as f64)";
        default: return sound ? "samples(cx, " + i(0) + ", " + f(d - 1) + ")" : "(unsigned_(" + u(0) + ", " + i(0) + ") as f64)";
        }
    }
    std::string g(int d) {
        switch (d <= 0 ? n(2) : n(sound ? 13 : 12)) {
        case 0: return glit();
        case 1: return "ya" + N(n(ns));
        case 2: return "(" + g(d - 1) + " + " + g(d - 1) + ")";
        case 3: return "(" + g(d - 1) + " - " + g(d - 1) + ")";
        case 4: return "(" + g(d - 1) + " * " + g(d - 1) + ")";
        case 5: return "(" + g(d - 1) + " / " + g(d - 1) + ")";
        case 6: return "gb[" + index() + "]";
        case 7: return "(" + f(d - 1) + " as f32)";
        case 8: { static const char* w[] = {"min_f32", "max_f32"}; return std::string(w[n(2)]) + "(" + g(d - 1) + ", " + g(d - 1) + ")"; }
        case 9: { static const char* w[] = {"abs", "sqrt", "floor"}; return std::string(w[n(3)]) + "(" + g(d - 1) + ")"; }
        case 10: return "(" + i(d - 1) + " as f32)";
        case 11: return "(" + u(d - 1) + " as f32)";
        default: return "audio_load_sample(" + where() + ")";
        }
    }
    std::string i(int d) {
        switch (d <= 0 ? n(3) : n(calls ? 16 : 15)) {
        case 0: return ilit();
        case 1: case 2: return "na" + N(n(ni));
        case 3: case 4: return "(" + i(d - 1) + " + " + i(d - 1) + ")";
        case 5: return "(" + i(d - 1) + " - " + i(d - 1) + ")";
        case 6: return "(" + i(d - 1) + " * " + i(d - 1) + ")";
        case 7: { static const char* w[] = {"&", "|", "^"}; return "(" + i(d - 1) + " " + w[n(3)] + " " + i(d - 1) + ")"; }
        case 8: return "(" + i(d - 1) + (n(2) ? " << " : " >> ") + (n(2) ? N(n(64)) : "(" + i(d - 1) + " & 63)") + ")";
        case 9: return "gi[" + index() + "]";
        case 10: return "(" + f(d - 1) + " as i64)";
        case 11: return "g_i";
        case 12: return "(" + i(d - 1) + " & 1023)";
        case 13: return "(" + g(d - 1) + " as i64)";
        case 14: return "(" + u(d - 1) + " as i64)";
        default: return "help_i(" + i(d - 1) + ", " + f(d - 1) + ")";
        }
    }
    std::string u(int d) {
        switch (d <= 0 ? n(3) : n(10)) {
        case 0: return ulit();
        case 1: case 2: return "ua" + N(n(nu));
        case 3: return "(" + u(d - 1) + " + " + u(d - 1) + ")";
        case 4: return "(" + u(d - 1) + " * " + u(d - 1) + ")";
        case 5: { static const char* w[] = {"&", "|", "^"}; return "(" + u(d - 1) + " " + w[n(3)] + " " + u(d - 1) + ")"; }
        case 6: return "(" + u(d - 1) + (n(2) ? " << " : " >> ") + "(" + N(n(64)) + " as u64))";
        case 7: return "(" + f(d - 1) + " as u64)";
        case 8: return "(" + g(d - 1) + " as u64)";
        default: return "(" + i(d - 1) + " as u64)";
        }
    }
    std::string b(int d) {
        static const char* w[] = {"<", "<=", ">", ">=", "==", "!="};
        const std::string o = std::string(" ") + w[n(6)] + " ";
        switch (n(d > 0 ? (calls ? 10 : 9) : 5)) {
        case 0: return "(" + i(1) + o + i(1) + ")";
        case 1: return "(" + f(1) + o + f(1) + ")";
        case 2: return "(" + g(1) + o + g(1) + ")";
        case 3: return "(" + u(1) + o + u(1) + ")";
        case 4: return "ba" + N(n(nb));
        case 5: return "(!" + b(d - 1) + ")";
        case 6: return "(" + b(d - 1) + " && " + b(d - 1) + ")";
        case 7: return "(" + b(d - 1) + " || " + b(d - 1) + ")";
        case 8: return "(" + b(d - 1) + (n(2) ? " == " : " != ") + b(d - 1) + ")";
        default: return "bools(" + b(d - 1) + ", " + i(0) + ", " + b(d - 1) + ")";
        }
    }
    void store() {
        if (n(2)) line("audio_store_sample_f64(" + where() + ", " + f(2) + ");");
        else line("audio_store_sample(" + where() + ", " + g(2) + ");");
    }
    void stmt(int depth) {
        if (--left < 0) return;
        const int k = n(depth > 0 ? 19 : 15);
        if (k < 4) line("xa" + N(n(nf)) + " = " + f(3) + ";");
        else if (k == 4) line("ya" + N(n(ns)) + " = " + g(2) + ";");
        else if (k < 7) line("na" + N(n(ni)) + " = " + i(2) + ";");
        else if (k == 7) line("ga[" + index() + "] = " + f(2) + ";");
        else if (k == 8) line(n(2) ? "gb[" + index() + "] = " + g(2) + ";" : "gi[" + index() + "] = " + i(2) + ";");
        else if (k == 9) line(n(2) ? "g_f = " + f(2) + ";" : "g_i = " + i(2) + ";");
        else if (k == 10) { line("{"); ++ind; const std::string t = "t" + N(names++); line("let " + t + ": f64 = " + f(3) + ";"); line("xa" + N(n(nf)) + " = " + t + " * " + t + " + xa" + N(n(nf)) + ";"); --ind; line("}"); }
        else if (k == 11) line("ua" + N(n(nu)) + " = " + u(2) + ";");
        else if (k == 12) line("ba" + N(n(nb)) + " = " + b(2) + ";");
        else if (k < 15) { if (sound) store(); else line("xa" + N(n(nf)) + " = xa" + N(n(nf)) + " - " + f(2) + ";"); }
        else if (k < 17) {
            line("if (" + b(2) + ") {"); ++ind; for (int q = 1 + n(3); q > 0; --q) stmt(depth - 1); --ind;
            if (n(2)) { line("} else {"); ++ind; for (int q = 1 + n(3); q > 0; --q) stmt(depth - 1); --ind; }
            line("}");
        } else loop(depth, 2 + n(9));
    }
    void loop(int depth, int times) {
        const std::string c = "k" + N(names++);
        line("let mut " + c + ": i64 = 0;");
        line("while (" + c + " < " + N(times) + ") {"); ++ind;
        turns.push_back(c); most.push_back(times);
        if (sound) { line("xa0 = xa0 * 0.5 + audio_load_sample_f64(cx, " + N(n(2)) + ", " + c + ") + (audio_load_sample(cx, " + N(n(2)) + ", " + c + ") as f64);"); }
        for (int q = 2 + n(4); q > 0; --q) stmt(depth - 1);
        if (sound) line(n(2) ? "audio_store_sample_f64(cx, 1, " + c + ", xa0);" : "audio_store_sample(cx, 1, " + c + ", xa0 as f32);");
        if (n(6) == 0) line("if (" + b(1) + ") { " + c + " = " + c + " + 1; continue; }");
        if (n(6) == 0) line("if (" + b(1) + ") { break; }");
        line(c + " = " + c + " + 1;"); --ind; line("}");
        turns.pop_back(); most.pop_back();
    }
    // The locals, `size` statements, and the locals into the arrays. from: what the first locals of each kind begin with (the parameters).
    void body(int size, const std::string& f0, const std::string& g0, const std::string& i0, const std::string& u0, const std::string& b0, int at) {
        for (int k = 0; k < nf; ++k) line("let mut xa" + N(k) + ": f64 = " + (k == 0 && !f0.empty() ? f0 : n(2) ? "ga[" + N(k % 32) + "]" : flit()) + ";");
        for (int k = 0; k < ns; ++k) line("let mut ya" + N(k) + ": f32 = " + (k == 0 && !g0.empty() ? g0 : "gb[" + N(k) + "]") + ";");
        for (int k = 0; k < ni; ++k) line("let mut na" + N(k) + ": i64 = " + (k == 0 ? i0 : n(2) ? ilit() : "gi[" + N(k) + "]") + ";");
        for (int k = 0; k < nu; ++k) line("let mut ua" + N(k) + ": u64 = " + (k == 0 && !u0.empty() ? u0 : ulit()) + ";");
        for (int k = 0; k < nb; ++k) line("let mut ba" + N(k) + ": bool = " + (k == 0 && !b0.empty() ? b0 : "(na0 > " + N(k) + ")") + ";");
        left = size;
        loop(1, sound ? 50 : 3);      // one loop in every function (over a sound: past the end of its block)
        while (left > 0) stmt(2);
        for (int k = 0; k < nf; ++k) line("ga[" + N((at + k) % 32) + "] = xa" + N(k) + ";");
        for (int k = 0; k < ns; ++k) line("gb[" + N((at + k) % 32) + "] = ya" + N(k) + ";");
        line("gi[" + N(at % 32) + "] = gi[" + N(at % 32) + "] * 31 + na0;");
        for (int k = 0; k < nu; ++k) line("gi[" + N((at + 1 + k) % 32) + "] = ua" + N(k) + " as i64;");
        for (int k = 0; k < nb; ++k) line("if (ba" + N(k) + ") { gi[" + N((at + 4) % 32) + "] = gi[" + N((at + 4) % 32) + "] + " + N(1 << k) + "; }");
    }
    void few() { nf = 2 + n(4); ns = 1 + n(3); ni = 2 + n(3); nu = 1 + n(3); nb = 1 + n(3); }
    std::string program() {
        out = "global ga: f64[32] = [0.0; 32];\nglobal gb: f32[32] = [0.0f; 32];\nglobal gi: i64[32] = [0; 32];\nglobal g_f: f64 = 1.5;\nglobal g_i: i64 = 3;\n"
              "fn help_f(x: f64, k: i64, y: f64) -> f64 {\n    let mut z: f64 = x * 0.5;\n    if (k > 3) { z = z + y; }\n    let mut j: i64 = 0;\n    while (j < 3) { z = z * 1.25 - y; ga[j + 5] = z; j = j + 1; }\n    return z;\n}\n"
              "fn help_i(k: i64, y: f64) -> i64 {\n    if (y > 1.0) { return k * 3; }\n    g_i = g_i + 1;\n    return k - 2;\n}\n"
              "fn many(a: f64, k: i64, b: f64, c: f64, m: i64, d: f64) -> f64 {\n    gi[7] = k ^ m;\n    return (a - b) * c + d * (k as f64);\n}\n";
        few();
        out += "fn bools(p: bool, k: i64, q: bool) -> bool {\n"; body(3 + n(6), "", "", "k", "", "(p != q)", 8); line("return " + b(1) + " || (p && !q);"); out += "}\n";
        few();
        out += "fn unsigned_(p: u64, k: i64) -> u64 {\n"; body(3 + n(8), "(p as f64)", "", "k", "p", "(p > (k as u64))", 12); line("return " + u(2) + " ^ (xa0 as u64) ^ (ya0 as u64);"); out += "}\n";
        few();
        out += "fn small(w: f32, k: i64) -> f32 {\n"; body(3 + n(8), "", "w", "k", "", "(w < ya" + std::string("0") + ")", 16); line("return max_f32(" + g(2) + ", ya0) + ((ya0 as i64) as f32);"); out += "}\n";
        few(); sound = true;
        out += "fn samples(cx: i64, k: i64, z: f64) -> f64 {\n"; body(3 + n(8), "z", "", "k", "", "", 20); line("return " + f(2) + ";"); out += "}\n";
        const bool wide = n(4) == 0;
        few();
        if (wide) { nf = 24 + n(20); ns = 1 + n(8); ni = 3 + n(20); } else { nf = 2 + n(10); ni = 3 + n(4); }
        calls = true;
        out += "fn run(cx: i64, b: i64) -> i64 {\n";
        body(10 + n(24), "", "", "b", "", "", 0);
        line("ga[28] = samples(cx, na1, xa0);"); line("gb[28] = small(ya0, na1);"); line("gi[28] = unsigned_(ua0, na0) as i64;"); line("if (bools(ba0, na0, (na1 > 3))) { gi[29] = 1; }");
        line("ga[29] = help_f(xa0, na0, xa1) + many(xa0, na0, xa1, 2.0, na1, 0.5);");
        std::string sum = "na0";
        for (int k = 1; k < ni; ++k) sum += " ^ na" + N(k);
        line("return help_i(" + sum + ", xa1);");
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
    for (size_t k = 0; k < 32 && 384 + k * 8 + 8 <= v.size(); ++k) { const int64_t x = int64_t(r.n(4) ? r.n(2000) - 1000 : int(r.r())); std::memcpy(&v[384 + k * 8], &x, 8); }
    return v;
}

// One source, both generators, every one of the given runs. Returns how many functions the number generator took; `who` counts them by name.
struct Run { int64_t a, b, budget; How how; };
using Who = std::map<std::string, std::pair<long, long>>;      // name -> taken, all
static constexpr int64_t kFull = int64_t(1) << 40;
static int pair(const std::string& src, const std::string& what, const std::vector<Run>& with, long* runs, long* traps, const char* fn = "run", Who* who = nullptr) {
    std::string e1, e2;
    auto x = build(src, false, e1), y = build(src, true, e2);
    if (!x || !y) { ck(false, what + ": does not compile: " + e1 + e2 + "\n" + src); return 0; }
    int took = 0;
    for (size_t k = 0; k < y->fns.size(); ++k) {
        ck(!x->taken[k], what + ": the number generator is not asked when it is switched off");
        if (y->taken[k]) ++took;
        if (who) { auto& w = (*who)[y->names[k]]; w.first += y->taken[k] ? 1 : 0; ++w.second; }
    }
    const std::vector<uint8_t> s = filled(*x, 7);
    for (const Run& r : with) {
        const Outcome p = run(*x, fn, r.a, r.b, r.budget, s, r.how), q = run(*y, fn, r.a, r.b, r.budget, s, r.how);
        ++*runs;
        if (p.trap) ++*traps;
        if (!same(p, q)) {
            size_t at = 0;
            while (at < p.mem.size() && p.mem[at] == q.mem[at]) ++at;
            ck(false, what + ": " + fn + "(" + std::to_string(r.a) + ", " + std::to_string(r.b) + ") with a budget of " + std::to_string(r.budget) + ", sound " + std::to_string(r.how.sound) + (r.how.fz ? ", flush-to-zero" : "") + ": trap " + std::to_string(p.trap) + "/" + std::to_string(q.trap) +
                   ", result " + std::to_string(p.result) + "/" + std::to_string(q.result) + ", budget " + std::to_string(p.budget) + "/" + std::to_string(q.budget) + ", first byte that differs " + std::to_string(at) + " of " + std::to_string(s.size()) + " and the sound\n" + src);
            return took;
        }
    }
    return took;
}

int main(int argc, char** argv) {
    long programs = 240; uint64_t seed = 1; bool show = false;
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
    long runs = 0, traps = 0, made = 0;
    Who who;
    for (long k = 0; k < programs && g_fail < 5; ++k, ++made) {
        Maker m(seed + uint64_t(k));
        const std::string src = m.program();
        if (show) std::printf("%s\n", src.c_str());
        // every sound, with flush-to-zero and without, to the end; and one run whose budget ends somewhere
        const std::vector<Run> with = {{0, 5, kFull, {Sound::F32, true}}, {0, 1000000007, kFull, {Sound::F64, false}}, {0, 0, kFull, {Sound::F64, true}}, {0, -7, kFull, {Sound::Missing, false}},
                                       {0, 3, kFull, {Sound::Short, true}}, {0, 31, kFull, {Sound::NoContext, true}}, {0, 2, kFull, {Sound::Mono, true}}, {0, 5, 200 + m.n(20000), {Sound::F32, false}}};
        pair(src, "program " + std::to_string(seed + uint64_t(k)), with, &runs, &traps, "run", &who);
    }
    std::printf("%ld programs by chance, %ld runs of each form, %ld of them ended in a trap; taken by the number generator:", made, runs, traps);
    for (const auto& w : who) std::printf(" %s %ld of %ld", w.first.c_str(), w.second.first, w.second.second);
    std::printf("\n");
    for (const char* k : KINDS) ck(who[k].second == made && who[k].first == made, std::string("every function of the kind '") + k + "' is taken");
    ck(traps * 20 > runs, "a good part of the runs ends in a trap");
    ck(traps * 10 < runs * 3, "most of the runs go through to the end, so that what they left is compared");

    const std::vector<Run> some = {{1, 2, kFull, {}}, {-9, 40, kFull, {}}, {0, 31, kFull, {-1, true}}};
    const std::string glob = "global ga: f64[32] = [0.0; 32];\nglobal gb: f32[32] = [0.0f; 32];\nglobal gi: i64[32] = [0; 32];\n";
    long n1 = 0, n2 = 0;
    // parameters that change places in the call, and all sixteen registers of them
    ck(pair(glob + "fn turn(a: f64, b: f64, c: f64, d: f64, k: i64, m: i64, n: i64) -> f64 {\n    ga[k & 3] = a * 2.0 + b * 3.0 + c * 5.0 + d * 7.0 + ((k * 11 + m * 13 + n * 17) as f64);\n    return a - b;\n}\n"
            "fn twist(a: f64, b: f64, c: f64, d: f64, k: i64, m: i64, n: i64) -> f64 {\n    let x: f64 = turn(b, c, d, a, m, n, k);\n    let y: f64 = turn(d, c, b, a, n, m, k);\n    return x * y + a + b * 2.0 + c * 4.0 + d * 8.0 + ((k - m * 2 + n * 3) as f64);\n}\n"
            "fn run(a: i64, b: i64) -> i64 {\n    ga[9] = twist(a as f64, b as f64, 0.5, 0.25, a, b, a + b);\n    return (ga[9] * 1000.0) as i64;\n}\n", "turned parameters", some, &n1, &n2) == 3, "turned parameters: taken");
    ck(pair(glob + "fn all(a: f64, b: f64, c: f64, d: f64, e: f64, f: f64, g: f64, h: f64, i: i64, j: i64, k: i64, l: i64, m: i64, n: i64, o: i64, p: i64) -> f64 {\n"
            "    return ((((((a * 2.0 + b) * 2.0 + c) * 2.0 + d) * 2.0 + e) * 2.0 + f) * 2.0 + g) * 2.0 + h + (((((((i * 3 + j) * 3 + k) * 3 + l) * 3 + m) * 3 + n) * 3 + o) * 3 + p) as f64;\n}\n"
            "fn run(a: i64, b: i64) -> i64 {\n    return all(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, a as f64, a, b, 3, 4, 5, 6, 7, 8) as i64;\n}\n", "sixteen parameters", some, &n1, &n2) == 2, "sixteen parameters: taken");
    // variables that change places in a loop (the copies at its end are a circle), floats and whole numbers, and one that is kept from the turn before
    ck(pair(glob + "fn run(a: i64, b: i64) -> i64 {\n    let mut x: f64 = 1.5; let mut y: f64 = -2.25; let mut z: f64 = a as f64; let mut i: i64 = a; let mut j: i64 = b; let mut k: i64 = 7; let mut n: i64 = 0; let mut was: f64 = 0.0;\n"
            "    while (n < 23) {\n        let t: f64 = x; x = y; y = z; z = t * 1.0625;\n        let u: i64 = i; i = j; j = k; k = u + 1;\n        ga[n] = was - x; was = x; gi[n] = i * 3 + j;\n        let m: i64 = n; n = n + 1; gi[(m + n) & 31] = gi[m] ^ n;\n    }\n"
            "    ga[30] = x; ga[31] = y * z;\n    return i * 100 + j * 10 + k;\n}\n", "a round of variables", some, &n1, &n2) == 1, "a round of variables: taken");
    // shifts of numbers below zero, with and without a sign, by constants and by what is only known at run time
    ck(pair(glob + "fn run(a: i64, b: i64) -> i64 {\n    let mut r: i64 = 0; let mut i: i64 = 0;\n    while (i < 24) {\n        let x: i64 = (a - i * 1000003) * 977;\n"
            "        r = r * 3 + (x >> 1) + (x >> 13) + (x >> i) + (x << 5) + (b << i);\n        let u: u64 = x as u64;\n        r = r ^ ((u >> 3) as i64) ^ ((u >> 61) as i64);\n        gi[i] = r;\n        i = i + 1;\n    }\n    return r;\n}\n",
            "shifts", some, &n1, &n2) == 1, "shifts: taken");
    // more values alive at once than there are registers of either kind, all of them written and read in every turn: some have to wait on the stack
    std::string crowd = glob + "fn run(a: i64, b: i64) -> i64 {\n", sum = "0.0", mix = "0";
    for (int k = 0; k < 44; ++k) { const std::string n = std::to_string(k); crowd += "    let mut x" + n + ": f64 = ((a + " + n + ") as f64) * 0.5;\n"; sum += " + x" + n + " * " + std::to_string(k + 1) + ".0"; }
    for (int k = 0; k < 34; ++k) { const std::string n = std::to_string(k); crowd += "    let mut m" + n + ": i64 = b * " + std::to_string(k + 1) + " + a;\n"; mix = "(" + mix + " ^ m" + n + ")"; }
    crowd += "    let mut t: i64 = 0;\n    while (t < 9) {\n";
    for (int k = 0; k < 44; ++k) crowd += "        x" + std::to_string(k) + " = x" + std::to_string(k) + " * 0.5 + x" + std::to_string((k + 7) % 44) + ";\n";
    for (int k = 0; k < 34; ++k) crowd += "        m" + std::to_string(k) + " = m" + std::to_string(k) + " * 3 + m" + std::to_string((k + 5) % 34) + ";\n";
    crowd += "        t = t + 1;\n    }\n    ga[3] = " + sum + ";\n    return " + mix + ";\n}\n";
    ck(pair(crowd, "more values than registers", some, &n1, &n2) == 1, "more values than registers: taken");
    // zeros of both signs, infinities and what is not a number, through every float operation and compare that asks for an order
    ck(pair(glob + "fn run(a: i64, b: i64) -> i64 {\n    ga[0] = 0.0; ga[1] = -1.0 * ga[0]; ga[2] = 1.0 / ga[0]; ga[3] = -1.0 / ga[0]; ga[4] = ga[2] - ga[2]; ga[5] = 1.0;\n"
            "    let mut r: i64 = 0; let mut i: i64 = 0;\n    while (i < 6) {\n        let mut j: i64 = 0;\n        while (j < 6) {\n            let p: f64 = ga[i]; let q: f64 = ga[j];\n            let lo: f64 = min_f64(p, q); let hi: f64 = max_f64(p, q);\n"
            "            r = r * 3 + ((1.0 / lo) as i64 & 7) + ((1.0 / hi) as i64 & 3);\n            if (p < q) { r = r + 1; }\n            if (p <= q) { r = r + 2; }\n            if (p > q) { r = r + 4; }\n            if (p >= q) { r = r + 8; }\n            if (p == q) { r = r + 16; }\n            if (p != q) { r = r + 32; }\n"
            "            if (!(p < q)) { r = r ^ 64; }\n            if (!(p >= q)) { r = r ^ 128; }\n            ga[8 + ((i * 6 + j) & 15)] = lo; gb[(i * 6 + j) & 31] = hi as f32; gi[(i * 6 + j) & 31] = (p as i64) ^ r;\n            j = j + 1;\n        }\n        i = i + 1;\n    }\n    return r;\n}\n",
            "orders of floats", some, &n1, &n2) == 1, "orders of floats: taken");
    // whole numbers without a sign: every compare, and to and from both floats, at the edges of their range
    ck(pair(glob + "fn run(a: i64, b: i64) -> i64 {\n    gi[0] = 0; gi[1] = 1; gi[2] = -1; gi[3] = 9223372036854775807; gi[4] = -9223372036854775807 - 1; gi[5] = 4503599627370497; gi[6] = -1025;\n"
            "    ga[0] = 0.0; ga[1] = -1.5; ga[2] = 1.9; ga[3] = 9223372036854775808.0; ga[4] = 18446744073709549568.0; ga[5] = 18446744073709551616.0; ga[6] = 1e300; ga[7] = (0.0 / ga[0]);\n"
            "    let mut r: i64 = a; let mut i: i64 = 0;\n    while (i < 8) {\n        let p: u64 = gi[i] as u64; let mut j: i64 = 0;\n        while (j < 8) {\n            let q: u64 = gi[j] as u64;\n"
            "            if (p < q) { r = r * 3 + 1; }\n            if (p <= q) { r = r * 3 + 2; }\n            if (p > q) { r = r * 5 + 1; }\n            if (p >= q) { r = r * 5 + 2; }\n            if (p == q) { r = r * 7; }\n            if (p != q) { r = r + 11; }\n"
            "            j = j + 1;\n        }\n        gi[8 + i] = ga[i] as u64 as i64; gi[16 + i] = (ga[i] as f32) as u64 as i64; gi[24 + i] = (ga[i] as f32) as i64;\n        ga[8 + i] = p as f64; gb[i] = p as f32; gb[8 + i] = gi[i] as f32; ga[16 + i] = gi[i] as f64;\n        i = i + 1;\n    }\n"
            "    return r + b;\n}\n", "without a sign", some, &n1, &n2) == 1, "without a sign: taken");
    // the natives of 32-bit floats, with zeros of both signs, what is not a number, infinities and numbers too small to be normal ones
    ck(pair(glob + "fn run(a: i64, b: i64) -> i64 {\n    gb[0] = 0.0f; gb[1] = -1.0f * gb[0]; gb[2] = 1.0f / gb[0]; gb[3] = gb[2] - gb[2]; gb[4] = -2.5f; gb[5] = 1e-45f; gb[6] = 7.75f; gb[7] = 1e-38f;\n"
            "    let mut r: i64 = 0; let mut i: i64 = 0;\n    while (i < 8) {\n        let mut j: i64 = 0;\n        while (j < 8) {\n            let lo: f32 = min_f32(gb[i], gb[j]); let hi: f32 = max_f32(gb[i], gb[j]);\n"
            "            r = r * 3 + ((1.0f / lo) as i64 & 7) + ((1.0f / hi) as i64 & 3);\n            if (gb[i] < gb[j]) { r = r + 1; }\n            if (!(gb[i] >= gb[j])) { r = r ^ 32; }\n            gb[16 + ((i * 8 + j) & 15)] = lo + hi * 0.5f;\n            j = j + 1;\n        }\n"
            "        ga[i] = (abs(gb[i]) + sqrt(gb[i]) * 2.0f) as f64; ga[8 + i] = floor(gb[i]) as f64; gb[8 + i] = gb[i] * 0.5f;\n        i = i + 1;\n    }\n    return r + a * b;\n}\n", "32-bit floats", some, &n1, &n2) == 1, "32-bit floats: taken");
    // constants that are worked out while the function is made: with flush-to-zero, numbers too small to be normal ones count as 0, before a result is rounded
    ck(pair(glob + "fn run(a: i64, b: i64) -> i64 {\n    ga[0] = 1e-160 * 1e-160; ga[1] = 1e-308 * 4.0; ga[2] = 0.9999999999999999 * 2.2250738585072014e-308; ga[3] = 3e-308 - 2.9e-308; ga[4] = 5e-324 + 0.0; ga[5] = -1.0 * 1e-310;\n"
            "    ga[6] = 1e-200 * 1e-200; ga[7] = -1e-200 * 1e-200; ga[8] = 2.5e-308 * 1.0; ga[9] = 2.2250738585072014e-308 * 1.0; ga[10] = 1e308 * 10.0; ga[11] = 0.1 + 0.2; ga[12] = -1.0 * 0.0;\n    return a - b;\n}\n",
            "constants", {{1, 2, kFull, {-1, false}}, {1, 2, kFull, {-1, true}}}, &n1, &n2) == 1, "constants: taken");
    // samples: in front of the block and behind it, a channel and a context that change inside the loop, a loop that never turns, one loop in another
    std::vector<Run> sounds;
    for (int k = 0; k < Sound::Kinds; ++k) for (int z = 0; z < 2; ++z) sounds.push_back({0, 5, kFull, {k, z == 1}});
    for (const char* t : {"fn run(cx: i64, b: i64) -> i64 {\n    let mut k: i64 = -2; let mut s: f64 = 0.0; let mut t: f32 = 0.0f;\n    while (k < 52) {\n        s = s * 0.5 + audio_load_sample_f64(cx, 0, k); t = t * 0.5f + audio_load_sample(cx, 0, k);\n"
                          "        audio_store_sample_f64(cx, 1, k, s); audio_store_sample(cx, 1, k, t); ga[k & 31] = s + (t as f64);\n        k = k + 1;\n    }\n    return b;\n}\n",
                          "fn run(cx: i64, b: i64) -> i64 {\n    let mut k: i64 = 0; let mut c: i64 = 0; let mut s: f64 = 0.0;\n    while (k < 48) {\n        s = s * 0.5 + audio_load_sample_f64(cx, c, k) + (audio_load_sample(cx, c, k) as f64);\n"
                          "        audio_store_sample_f64(cx, c, k, s); audio_store_sample(cx, c, k, s as f32);\n        if (k == 20) { c = c + 1; }\n        if (k == 40) { c = c + 1; }\n        k = k + 1;\n    }\n    ga[0] = s;\n    return c;\n}\n",
                          "fn run(cx: i64, b: i64) -> i64 {\n    let mut k: i64 = 0; let mut x: i64 = cx; let mut s: f64 = 0.0;\n    while (k < 48) {\n        s = s * 0.5 + audio_load_sample_f64(x, 1, k) + (audio_load_sample(x, 1, k) as f64);\n"
                          "        audio_store_sample_f64(x, 0, k, s); audio_store_sample(x, 0, k, s as f32);\n        if (k == 30) { x = 0; }\n        k = k + 1;\n    }\n    ga[0] = s;\n    return b;\n}\n",
                          "fn run(cx: i64, b: i64) -> i64 {\n    let mut c: i64 = 0; let mut s: f64 = 0.0; let mut k: i64 = b;\n    while (k < 0) { s = s + audio_load_sample_f64(cx, 7, k); k = k + 1; }\n    while (c < 3) {\n        k = 0;\n"
                          "        while (k < 48) { let y: f64 = audio_load_sample_f64(cx, c, k) * 0.5 + (audio_load_sample(cx, c, k) as f64); s = s * 0.25 + y; audio_store_sample_f64(cx, c, k, s); audio_store_sample(cx, c, k, y as f32); k = k + 1; }\n"
                          "        ga[c] = s; c = c + 1;\n    }\n    return k;\n}\n"})
        ck(pair(glob + t, "samples", sounds, &n1, &n2) == 1, std::string("samples: taken: ") + t);
    // a bool parameter is the low byte of its register, whatever the caller left above it
    ck(pair(glob + "fn flags(p: bool, q: bool) -> i64 {\n    let mut r: i64 = 0;\n    if (p) { r = r + 1; }\n    if (!p) { r = r + 2; }\n    if (q) { r = r + 4; }\n    if (!q) { r = r + 8; }\n    if (p == q) { r = r + 16; }\n    if (p != q) { r = r + 32; }\n"
            "    if (p && !q) { r = r + 64; }\n    if (p || q) { r = r + 128; }\n    let s: bool = p; let mut k: i64 = 0;\n    while (k < 3) { if (s) { gi[k] = r; } k = k + 1; }\n    return r;\n}\n",
            "bool parameters", {{0, 1, kFull, {}}, {1, 0, kFull, {}}, {0x100, 1, kFull, {}}, {0x101, 0x7FFFFFFF00, kFull, {}}, {-256, -255, kFull, {}}, {int64_t(0xAA) << 56, 0x0101010101010100, kFull, {}}}, &n1, &n2, "flags") == 1, "bool parameters: taken");
    // an index at the edges of an array and beyond them, below zero too: read, written, twice the same, and with an array of each kind
    {
        std::vector<Run> edges;
        for (int64_t k : {int64_t(0), int64_t(31), int64_t(32), int64_t(33), int64_t(-1), int64_t(-32), int64_t(1) << 32, -(int64_t(1) << 32), INT64_MAX, INT64_MIN}) for (int64_t b = 0; b < 4; ++b) edges.push_back({k, b, kFull, {}});
        long m1 = 0, m2 = 0;
        ck(pair(glob + "fn run(a: i64, b: i64) -> i64 {\n    gi[5] = 77;\n    if (b == 0) { ga[1] = ga[a] + ga[a]; }\n    if (b == 1) { gb[a] = 2.5f; }\n    if (b == 2) { gi[a] = gi[a] + 1; }\n"
                "    if (b == 3) { let mut k: i64 = a; while (k < a + 3) { gi[k & 7] = gi[k] + 1; k = k + 1; } }\n    return gi[5];\n}\n", "edges of an array", edges, &m1, &m2) == 1, "edges of an array: taken");
        ck(m2 >= 32 && m2 < m1, "edges of an array: outside is a trap, inside is none (" + std::to_string(m2) + " of " + std::to_string(m1) + ")");
    }
    // a loop that stores before it traps: what was stored is there, nothing behind the trap is
    const std::string loop = glob + "fn run(a: i64, b: i64) -> i64 {\n    let mut j: i64 = 0;\n    let mut x: f64 = 1.0;\n    while (j < 40) {\n        ga[j] = x;\n        gi[j & 31] = j * 7;\n        x = x * 1.5 + ga[(j + b) & 31];\n        j = j + 1;\n    }\n    return j;\n}\n";
    ck(pair(loop, "a trap in a loop", some, &n1, &n2) == 1 && n2 >= 3, "a trap in a loop: taken, and it traps");
    // a budget that ends at every place the function can end at
    std::vector<Run> every;
    for (int64_t k = 0; k < 2200; k += 7) every.push_back({1, 2, k, {}});
    pair(loop, "every budget", every, &n1, &n2);
    // not for it: a division of whole numbers, a 32-bit whole number, a struct
    for (const char* t : {"fn run(a: i64, b: i64) -> i64 { return a / (b + 1); }\n", "fn run(a: i64, b: i64) -> i64 { let x: i32 = a as i32; return (x * 2) as i64; }\n",
                          "struct P { x: f64; y: f64; }\nfn run(a: i64, b: i64) -> i64 { let p: P = P { x: 1.0, y: a as f64 }; return (p.x + p.y) as i64; }\n"})
        ck(pair(glob + t, "left to the ordinary generator", {{5, 2, kFull, {}}, {-8, 3, kFull, {}}}, &n1, &n2) == 0, std::string("left to the ordinary generator: ") + t);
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
        // A function too long for the reach of its branches is left to the ordinary generator, without an exception; half as long it is taken. (Calls with all
        // sixteen registers of parameters: the longest code for the fewest values.)
        {
            static const Type f64 = [] { Type t; t.prim = Prim::F64; return t; }();
            for (const int many : {2000, 16000}) {
                ThinBlock d;
                d.instrs = {op(ThinOp::LoadFrame, 1, 0, 0, 0, -16), op(ThinOp::LoadFrame, 2, 0, 0, 0, -24)};
                { ThinInstr w = op(ThinOp::Cast, 3, 1, 0, 0, -32); w.meta.type = &f64; d.instrs.push_back(w); }
                for (int k = 0; k < many; ++k) {
                    ThinInstr w = op(ThinOp::CallScript, 0, 0, 0, 0, 0);
                    w.meta.type = nullptr; w.meta.slot = 0;
                    for (int q = 0; q < 8; ++q) { w.args.push_back(VReg(1 + (k + q) % 2)); w.arg_types.push_back(&i64); }
                    for (int q = 0; q < 8; ++q) { w.args.push_back(3); w.arg_types.push_back(&f64); }
                    d.instrs.push_back(w);
                }
                d.term.kind = TermKind::Return; d.term.ret = 1;
                f.blocks = {d};
                CompiledFn ch;
                bool took2 = false, threw = false;
                try { took2 = emit_arm64_num(f, ctx, ch); } catch (const std::exception& ex) { threw = true; std::printf("%s\n", ex.what()); }
                ck(!threw, "by hand, " + std::to_string(many) + " calls: no exception");
                ck(took2 == (many == 2000), "by hand, " + std::to_string(many) + " calls: " + (many == 2000 ? "taken" : "left to the ordinary generator") + " (" + std::to_string(ch.bytes.size()) + " bytes)");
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
