// console_runtime.cpp - the console's compile pipeline, current module, hot-swap migration, lifecycle
// (cold start / hot swap / tick / resume / reset), traps and diagnostics.
// Contract: docs/planning/plan_RETRO_CONSOLE.md sections 2.12 to 2.14 and 4.A.4.
//
// The pipeline is `compile_source` of examples/ember_wasm.cpp with these differences: a size check first;
// every parse error recorded; `link` rejected; no resolve_imports; the natives are the console natives plus
// ext_math and nothing else; coroutines rejected; string globals cannot allocate (string_alloc_fn = nullptr).
#include <cstring>
#include "console_internal.hpp"
#include "console_jit.hpp"
#include "console_vox_flow.hpp"
#include "console_vox.hpp"
#include "console_vox_far.hpp"
#include "console_vox_region.hpp"
#include "console_wasm.hpp"
#include "console_shader.hpp"
#include "console_catalog.hpp"
#include "console_land.hpp"
#include "load_workers.hpp"
#if defined(EMBER_CONSOLE_HAS_JIT)
#include "trap_locs.hpp"
#endif
#include "ember_console.hpp"

#include "ast.hpp"
#include "codegen.hpp"
#include "call_layout.hpp"
#include "cart_image.hpp"
#include "shader_text.hpp"
#include "thin_ir_ser.hpp"
#include "load_timing.hpp"
#include "context.hpp"
#include "globals.hpp"
#include "list_store.hpp"
#include "typed_containers.hpp"
#include "store_context.hpp"
#include "lexer.hpp"
#include "lifecycle.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "thin_interp.hpp"
#if !defined(__EMSCRIPTEN__)
#include "thin_emit_wasm.hpp"   // the census only; the web module takes the emitter in with J1b
#endif
#include "thin_ir.hpp"
#include "thin_lower.hpp"
#if defined(EMBER_CONSOLE_HAS_JIT)
#include "thin_emit.hpp"   // jit_emit_digest: the emitters of both architectures
#endif

#include <algorithm>
#include <atomic>
#if defined(__linux__)
#include <sys/resource.h>
#endif
#include <climits>
#include <cstdlib>
#include <stdexcept>
#include <utility>
#include <set>
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif
#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ember::console {
namespace {
// All functions of one cart together may lower to this many IR instructions (each function has its own, smaller limit in the lowering): the
// lowered program stays in memory while the cart runs.
constexpr size_t kMaxCartInstrs = size_t(1) << 19;

enum Status { kRunning = 0, kTrapped = 1, kIdle = 2 };

struct Module {
    InterpEpoch epoch;   // neither the functions nor the natives change once the module stands (a hot swap makes a new one)
    std::vector<ThinFunction> thfs;
    std::vector<ThinCallFacts> call_facts;   // of thfs, one each
    InterpDispatch dispatch;
    std::unordered_map<std::string, int> slots;
    GlobalsBlock gb;
    std::vector<uint8_t> gb_store;
    std::vector<uint8_t> initial_image;   // the store right after eval_global_initializers (for ec_reset)
    // Growable lists `T[..]`: the memory of every list global, freed with the module. 16 MiB for all of them (the console's
    // own limit, GA-LANG-14 4.9); null when the cart declares no list. Declared after gb_store so it goes first.
    std::shared_ptr<StoreQuota> list_quota;
    std::unique_ptr<ListStore> lists;
    StructLayoutTable layouts;
    Program prog;
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    std::vector<uint8_t> fn_allowlist;
    std::unique_ptr<FnLayoutTable> fn_layouts;   // one layout number per dispatch slot (the JIT's check of an indirect call)
    // checked_arith stays false (release arithmetic): the console never runs --debug.
    CodeGenCtx ctx;
    std::string src;                      // the source this module was compiled from (reset-record lookup)
    std::string warn_text;                // the non-blocking records of the compile (restored by ec_reset)
    int entry_slot = -1, tick_slot = -1, reload_slot = -1;
    int land_newest = 1;      // the newest land rule (@land(2)); 1 without a number
    int land_slot = -1;       // the generated driver of the @land function (console_land.hpp)
    int far_slot = -1;        // the generated driver of the @far function
    int wake_slot = -1;       // the generated driver of the @wake function
    std::string wake_name;    // its name (a trap names it)
    bool entry_returns_value = false;
    Loc entry_loc{0, 0};
    ShaderSet shaders;          // the @shader functions, written as GLSL (empty for nearly every cart)
    int64_t code_ops = 0;       // instructions plus one terminator per block
    int64_t literal_bytes = 0;
    // What a cart image (cart_image.hpp) needs besides: which groups of natives the cart got, the natives its own functions replaced, its list places, and the slice globals that
    // point into the block (the offset of the global, the offset it points to). An image's types live in image_types.
    bool shader_natives = false, land_natives = false;
    std::vector<std::string> natives_gone;
    std::vector<ListPlace> places;
    std::vector<std::pair<uint32_t, uint32_t>> inner_slices;
#if defined(EMBER_CART_IMAGES) && defined(__EMSCRIPTEN__)
    struct ImageWork;
    std::shared_ptr<ImageWork> image_work;   // the image of this game while it is made (image_step)
#endif
    std::vector<std::shared_ptr<Type>> image_types;
    bool from_image = false;
#if defined(EMBER_LOAD_HAS_THREADS)
    std::thread image_job;   // writes the image of this module while the cart already runs (it reads what nothing changes after a load); the module waits for it before it goes
    ~Module() { if (image_job.joinable()) image_job.join(); }
#endif
    // Which engine runs this module's functions: the JIT (jit != null) or the interpreter. The interpreter's
    // table (`dispatch`) always exists. backend_reason says why a module is on the interpreter ("" on the JIT).
    std::string backend_reason = "interpreter selected";
#if defined(EMBER_CONSOLE_HAS_JIT)
    std::unique_ptr<JitModule> jit;       // the executable pages live and die with the Module
    int jit_level = 0;                    // the code generation level it was emitted at (ec_stat(19))
    int jit_min_depth = 0;                // 0: the JIT code counts call depth. N > 0: level 2 left the count out (nothing calls itself, no indirect call): the code is right at depth limits >= N, below that a call runs on the interpreter
    bool stack_event_logged = false;
#endif
#if defined(EMBER_CONSOLE_HAS_WASM)
    // The web build's tier-up (console_wasm.hpp): the cart starts on the interpreter, wasm is built in the background and
    // used from wstate kReady on. The cart lives and dies with the Module, so a result that arrives after a hot swap or a
    // load has nowhere to go (its JavaScript side is freed with it).
    enum WState { kWNone = 0, kWCompiling, kWWarming, kWReady, kWRefused };
    std::unique_ptr<WasmCart> wasm;
    WState wstate = kWNone;
    int64_t ticks_run = 0;                // ticks this module has run (the source "has settled" after kWasmSettleTicks)
    double t_loaded_ms = 0;
#endif
};

// ------------------------------------------------------------------ diagnostics (2.14)
void sanitize_append(std::string& out, const std::string& s) {
    for (char c : s) { const unsigned char u = static_cast<unsigned char>(c); out.push_back((u < 0x20 || u == 0x7f) ? ' ' : c); }
}
void append_record(std::string& out, const char* kind, uint32_t line, uint32_t col, const std::string& msg) {
    out += kind;
    out += '\t';
    out += std::to_string(line);
    out += '\t';
    out += std::to_string(col);
    out += '\t';
    sanitize_append(out, msg);
    out += '\n';
}

struct DiagSink {
    std::string text;
    int errs = 0, others = 0, dropped = 0;
    static bool blocking(const char* k) {
        return !std::strcmp(k, "lex") || !std::strcmp(k, "parse") || !std::strcmp(k, "sema") ||
               !std::strcmp(k, "load") || !std::strcmp(k, "lower") || !std::strcmp(k, "internal");
    }
    void add(const char* kind, uint32_t line, uint32_t col, const std::string& msg) {
        if (blocking(kind)) {
            if (errs >= kMaxErrorRecords) { ++dropped; return; }
            ++errs;
        } else {
            if (others >= 200) return;
            ++others;
        }
        append_record(text, kind, line, col, msg);
    }
    void finish() {
        if (dropped > 0) append_record(text, "load", 0, 0, "(" + std::to_string(dropped) + " more errors)");
    }
    bool failed() const { return errs > 0 || dropped > 0; }
};

// RAII: g_globals_for_codegen is set only while lowering.
struct GlobalsGuard {
    ~GlobalsGuard() { g_globals_for_codegen = nullptr; }
};

// ------------------------------------------------------------------ compile
// Defence in depth. sema's struct walks (type_contains_callable, struct_layout_fingerprint) are now linear in the
// struct GRAPH, but layout sizing and the runtime's own state walks still scale with the tree-expanded size of a
// `struct Sk { a: Sk-1; b: Sk-1; }` ladder (2^K from ~1 KB of source). Count the tree-expanded nodes once
// (memoized, saturating) and refuse carts past a bound before sema.
bool struct_tree_too_big(const StructLayoutTable& L) {
    // Real carts have a few dozen structs; no legitimate cart in the sweep comes near this.
    constexpr uint64_t kLimit = 4096;
    constexpr int kMaxDepth = 256;   // a longer by-value chain would overflow the (wasm) stack when recursing
    int depth = 0;
    std::unordered_map<std::string, uint64_t> memo;
    std::unordered_map<std::string, bool> open;
    std::function<uint64_t(const std::string&)> count = [&](const std::string& name) -> uint64_t {
        const auto mi = memo.find(name);
        if (mi != memo.end()) return mi->second;
        if (open[name]) return 0;   // a cycle: sema reports it
        const auto it = L.find(name);
        if (it == L.end()) return 0;
        if (depth >= kMaxDepth) return kLimit + 1;
        ++depth;
        open[name] = true;
        uint64_t n = 1;
        for (const std::string& f : it->second.field_names) {
            const auto fi = it->second.fields.find(f);
            if (fi == it->second.fields.end() || !fi->second.ty) continue;
            const Type* t = fi->second.ty;
            while ((t->array_len > 0 || t->is_slice) && t->elem) t = t->elem.get();   // sema peels slices too
            if (!t->struct_name.empty()) n = std::min<uint64_t>(kLimit + 1, n + count(t->struct_name));
        }
        open[name] = false;
        --depth;
        memo[name] = n;
        return n;
    };
    for (const auto& kv : L)
        if (count(kv.first) > kLimit) return true;
    return false;
}

// Backend preference for the NEXT load (ec_set_backend): 0 auto (the JIT, whole-module fallback to the
// interpreter with a logged reason), 1 interpreter. The core's own default is the interpreter.
int g_backend_pref = 1;

// The code generation level of the NEXT JIT load (ec_set_codegen_level / ec_set_codegen_spec): a spec as codegen.hpp says (0, 1,
// 2 or a list of option words). Until a host sets one it is resolved on the first load: EMBER_JIT_LEVEL, else the build's default.
std::string g_codegen_spec;
bool g_codegen_spec_set = false;
[[maybe_unused]] const std::string& codegen_spec() {
    if (!g_codegen_spec_set) {
        g_codegen_spec = resolve_codegen_spec(nullptr);
        std::string err;
        if (!valid_codegen_spec(g_codegen_spec, &err)) {
            std::fprintf(stderr, "console: EMBER_JIT_LEVEL: %s; using level 0\n", err.c_str());
            g_codegen_spec = "0";
        }
        g_codegen_spec_set = true;
    }
    return g_codegen_spec;
}
[[maybe_unused]] int current_depth_limit();   // g_rt.depth (the runtime state is defined below)

// Level 2 (word nodepth): where nothing in the module calls itself and no call is indirect, the call depth count cannot fire at the limits
// from the returned one up, so the code leaves it out (about 9 instructions a call). 0: the code keeps the count. A host that sets a lower
// limit gets the interpreter for that call (run_slot).
[[maybe_unused]] int apply_nodepth(const Module& m, CodeGenCtx& cg) {
    if (!cg.audio.nodepth || !cg.emit_depth_checks) return 0;
    std::vector<int32_t> slots;
    slots.reserve(m.thfs.size());
    for (const ThinFunction& f : m.thfs) slots.push_back(f.slot);
    const int worst = thin_call_graph_depth(slots, m.call_facts);
    if (worst < 0 || worst + 3 > 1024) return 0;   // the console never sets a limit above 1024
    cg.emit_depth_checks = false;
    return worst + 3;
}

static bool g_layout_check = true;   // debug::set_jit_layout_check

// How many threads the per-function work of a load may use, the loading thread among them (load_workers.hpp): the number a test set
// (debug::set_load_threads), else EMBER_LOAD_THREADS, else all the cores, 4 at most. One core used to be left to the window and the sound; on a
// handheld with four slow cores the largest game then loads in 1.74 seconds, and in 1.61 on all four (at the very first start, while the driver compiles the shaders of the
// screen beside it, 1.91 and 1.95). The sound's thread sleeps nearly always and gets a core when it wakes. What a load gives does not depend on the number.
int g_load_threads = 0;   // 0: not set
#if defined(EMBER_LOAD_HAS_THREADS)
// EMBER_LOAD_THREADS is read when the program starts, not at the first load: a host may load its first cart on a thread of its own while
// its main thread brings up libraries that change the environment, and the environment must not be read beside a change. 0: not given.
const int g_env_load_threads = [] {
    if (const char* e = std::getenv("EMBER_LOAD_THREADS")) {
        char* end = nullptr;
        const long v = std::strtol(e, &end, 10);   // (a plain number, in range: atoi gives nothing for garbage and is undefined past int)
        if (end != e && *end == '\0' && v >= 1) return int(std::min<long>(v, kMaxLoadThreads));
    }
    return 0;
}();
#endif
int load_threads() {
    if (g_load_threads > 0) return g_load_threads;
#if defined(EMBER_LOAD_HAS_THREADS)
    if (g_env_load_threads > 0) return g_env_load_threads;
    static const int n = std::clamp(int(std::thread::hardware_concurrency()), 1, 4);
    return n;
#else
    return 1;
#endif
}

// Emits the module's already-lowered functions with the JIT, or records why it stays on the interpreter.
// Never throws and never leaves a half-emitted module: any refusal frees what was emitted.
void select_jit_backend(Module& m) {
#if defined(EMBER_CONSOLE_HAS_JIT)
    if (g_backend_pref != 0) return;   // m.backend_reason keeps "interpreter selected"
    std::string why;
    CodeGenCtx cg = m.ctx;   // the level's switches go on a copy: the interpreter and the other emitters read m.ctx
    int level = 0;
    apply_codegen_spec(cg, codegen_spec(), &level, nullptr);   // checked when it was set
    LtMark lt;
    const int min_depth = apply_nodepth(m, cg);
    lt.to(LtPhase::Nodepth);
    std::unique_ptr<JitModule> jm = jit_build(m.dispatch, cg, why, load_threads());
    if (jm && !jit_stack_fits(jm->max_stack_bytes, current_depth_limit(), &why, kJitLoadStackSlackBytes)) jm.reset();
    if (jm) {
        m.jit_level = level;
        m.jit_min_depth = min_depth;
        m.jit = std::move(jm);
        m.backend_reason.clear();
        return;
    }
    m.backend_reason = why;
    std::fprintf(stderr, "console: native JIT not used, running on the interpreter: %s\n", why.c_str());
#else
#if defined(EMBER_CONSOLE_HAS_WASM)
    m.backend_reason = g_backend_pref == 0 ? "WebAssembly: waiting for the cart to settle" : "interpreter selected";
#else
    m.backend_reason = "built without a JIT";
#endif
    (void)m;
#endif
}

// The shaders of the cart written as GLSL: one piece of work that may run beside the lowering of the functions.
struct ShaderJob {
    const ShadePrep* prep = nullptr;   // null: the cart has no shader
    std::vector<ShaderDiag> errs, warns;
    bool ok = false, done = false;
    void run(Module& m) {
        errs.clear(); warns.clear();
        m.shaders = ShaderSet{};
        ok = shader_build(m.prog, m.slots, m.gb, m.layouts, *prep, m.shaders, errs, warns);
        done = true;
    }
};

// Every function of the checked program lowered on `threads` threads (and `shaders` run beside them, on the calling thread), one result per function in the program's
// order. Empty: lower them one after the other on this thread instead (one thread, a tiny program, an exception, a shader that was refused, or a
// cart over kMaxCartInstrs, whose message names the function at which the limit was passed).
struct Lowered { ThinFunction fn; ThinCallFacts facts; };
std::vector<Lowered> lower_ahead(Module& m, int threads, ShaderJob& shaders) {
    const std::vector<FuncDecl>& funcs = m.prog.funcs;
    const size_t n = funcs.size();
    std::vector<Lowered> out;
    if (threads < 2 || n < 8) return out;
    // The longest functions first, so that no thread starts a long one when the others are done: the lines up to the next function say it well enough.
    std::vector<std::pair<uint32_t, uint32_t>> order(n);
    for (size_t k = 0; k < n; ++k) {
        const uint32_t a = funcs[k].loc.line, b = k + 1 < n ? funcs[k + 1].loc.line : a;
        order[k] = {b > a ? b - a : 0, uint32_t(k)};
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
    out.resize(n);
    std::atomic<size_t> instrs{0};
    const bool ok = for_each_on(threads, n, [&](size_t i) {
        const size_t k = order[i].second;
        out[k].fn = lower_function(funcs[k], m.ctx);
        out[k].facts = thin_call_facts(out[k].fn);
        size_t c = 0;
        for (const ThinBlock& b : out[k].fn.blocks) c += b.instrs.size();
        if (instrs.fetch_add(c, std::memory_order_relaxed) + c > kMaxCartInstrs) throw std::length_error("too many instructions");
    }, [&] {
        // The shaders, on this thread: their work is sized for the stack of the thread that loads, and a helper's stack can be a
        // fraction of it (load_workers.hpp).
        if (!shaders.prep) return;
        shaders.run(m);
        if (!shaders.ok) throw std::runtime_error("shader");   // the cart is refused: the functions are not needed any more
    });
    if (!ok) out.clear();
    return out;
}

// The memory of the lists and the context the functions are lowered and emitted with: the same for a cart that was just checked and for one from an image.
void make_lists(Module& m) {
    if (m.places.empty()) return;
    m.list_quota = std::make_shared<StoreQuota>();
    m.list_quota->set_mem_limit(uint64_t(16) << 20);   // the console: 16 MiB of list memory in all
    m.lists = std::make_unique<ListStore>(m.gb_store.data(), m.gb_store.size(), m.places, m.list_quota);
}
void make_context(Module* m) {
    m->ctx.globals_base = m->gb.base;
    m->ctx.globals_index = &m->gb.index;
    m->ctx.globals_types = &m->gb.types;
    m->ctx.globals_offsets = &m->gb.offsets;
    m->ctx.dispatch_base = 0;
    m->ctx.natives = &m->natives;
    m->ctx.script_slots = &m->slots;
    m->ctx.structs = &m->layouts;
    m->ctx.use_context_reg = true;
    m->ctx.emit_budget_checks = true;
    m->ctx.emit_depth_checks = true;
    m->ctx.use_gc_env = false;
    m->ctx.gc_frame_head_ptr = nullptr;
    m->fn_allowlist = build_fn_allowlist(m->slots, int(m->slots.size()));
    m->ctx.fn_allowlist_base = int64_t(reinterpret_cast<intptr_t>(m->fn_allowlist.data()));
    m->ctx.fn_slot_count = int64_t(m->slots.size());
    m->fn_layouts = std::make_unique<FnLayoutTable>(m->slots.size());
    if (g_layout_check) {
        m->ctx.fn_layouts = m->fn_layouts.get();
        m->ctx.fn_layout_base = m->fn_layouts->base();
    }
}
void make_natives(Module* m) {
    build_native_table(m->natives);   // the whole FFI surface: console natives + ext_math
    register_list_natives(m->natives);   // growable lists T[..] (the module's ListStore owns the memory)
    if (m->shader_natives) register_shader_natives(m->natives);
    if (m->land_natives) register_land_natives(m->natives);
    // A cart that defines a function with the name of a native added after runtime 1.2.0 (stick, palette, ...) keeps its
    // own: without this the native wins, and the cart either stops compiling or never has its function called.
    // A namespaced Foo::stick leaves the native in place: only a bare stick() inside Foo means the cart's function (NativeSig::weak).
    for (auto& [name, sig] : m->natives) sig.weak = native_is_overridable(name);
    for (const std::string& name : m->natives_gone) m->natives.erase(name);
}
void count_ops(Module* m) {
    for (const ThinFunction& f : m->thfs) {
        m->literal_bytes += int64_t(f.rodata.size());
        m->code_ops += int64_t(f.blocks.size());
        for (const ThinBlock& b : f.blocks) m->code_ops += int64_t(b.instrs.size());
    }
}

std::unique_ptr<Module> compile_inner(const std::string& src, DiagSink& d, bool want_jit) {
    auto m = std::make_unique<Module>();
    m->src = src;
    LtMark lt;

    LexResult lr = tokenize(src, "<cart>");
    lt.to(LtPhase::Lex);
    if (!lr.ok) {
        d.add("lex", lr.err_line, lr.err_col, lr.error);
        return nullptr;
    }
    ParseResult pr = parse(std::move(lr.toks));
    lt.to(LtPhase::Parse);
    if (!pr.ok) {
        for (const auto& e : pr.errors) d.add("parse", e.line, e.col, e.msg);
        if (pr.errors.empty()) d.add("parse", pr.err_line, pr.err_col, pr.error);
        return nullptr;
    }
    m->prog = std::move(pr.program);
    if (!m->prog.links.empty()) {
        d.add("load", m->prog.links[0].loc.line, m->prog.links[0].loc.col, "link is not available in the console");
        return nullptr;
    }
    if (m->prog.funcs.empty()) {
        d.add("load", 1, 1, "no functions in the cart");
        return nullptr;
    }
    // @shader (plan_GPU_SHADERS 2.8, 3): a cart without one compiles exactly as before; with one, the hidden names exist
    ShadePrep sprep;
    {
        std::vector<ShaderDiag> sd;
        shader_prepare(m->prog, sprep, sd, src);
        if (!sd.empty()) {
            for (const ShaderDiag& e : sd) d.add("sema", e.line, e.col, e.msg);
            return nullptr;
        }
    }
    lt.to(LtPhase::Prep);
    LandPrep lprep;
    {
        std::string why;
        uint32_t ll = 0, lc = 0;
        if (!land_prepare(m->prog, lprep, &why, &ll, &lc)) {
            d.add("load", ll, lc, why);
            return nullptr;
        }
    }
    lt.to(LtPhase::LandPrep);
    m->land_newest = lprep.newest;
    m->slots = assign_script_slots(m->prog);
    m->shader_natives = sprep.active;
    m->land_natives = lprep.active || lprep.far_active || lprep.wake_active;
    for (const FuncDecl& fn : m->prog.funcs)
        if (fn.ns.empty() && native_is_overridable(fn.name)) m->natives_gone.push_back(fn.name);
    make_natives(m.get());
    m->layouts = build_struct_layouts(m->prog);
    if (struct_tree_too_big(m->layouts)) {
        d.add("sema", 1, 1, "struct nesting is too large (expanded field tree over 4096 nodes)");
        return nullptr;
    }
    m->prog.string_xor_key = 0;
    lt.to(LtPhase::Layouts);
    SemaLimits limits;
    limits.share_number_types = true;   // the console runs no IR passes
    SemaResult sr = sema(m->prog, m->natives, m->slots, 0u, &m->overloads, &m->layouts, nullptr, &limits);
    lt.to(LtPhase::Sema);
    for (const auto& w : sr.warnings) d.add("warn", w.line, w.col, w.msg);
    if (!sr.ok) {
        const SemaError* before = nullptr;   // a shader's text is checked twice (the picture's and the processor's): say a mistake once
        for (const auto& e : sr.errors) {
            if (!before || before->line != e.line || before->col != e.col || before->msg != e.msg)
                d.add("sema", e.line, e.col, sprep.active ? shader_plain_message(e.msg) : e.msg);
            before = &e;
        }
        if (!d.failed()) d.add("sema", 0, 0, "semantic error");
        return nullptr;
    }

    // Coroutines: sema sets is_coroutine on any function with a `yield` (lambda bodies included).
    for (const FuncDecl& fn : m->prog.funcs)
        if (fn.is_coroutine)
            d.add("load", fn.loc.line, fn.loc.col,
                  "yield/coroutines are not available on the console (fn '" + fn.name + "')");
    if (d.failed()) return nullptr;

    if (lprep.active) {
        const auto li = m->slots.find(kLandDriverName);
        if (li != m->slots.end()) m->land_slot = li->second;
    }
    if (lprep.wake_active) {
        const auto li = m->slots.find(kWakeDriverName);
        if (li != m->slots.end()) { m->wake_slot = li->second; m->wake_name = lprep.wake_name; }
    }
    if (lprep.far_active) {
        const auto li = m->slots.find(kFarDriverName);
        if (li != m->slots.end()) m->far_slot = li->second;
    }
    // Lifecycle annotations (2.13).
    struct Ann { const char* name; int* slot; };
    Ann anns[3] = {{"entry", &m->entry_slot}, {"on_tick", &m->tick_slot}, {"on_reload", &m->reload_slot}};
    for (const Ann& a : anns) {
        const auto v = get_annotated_functions(m->prog, a.name);
        for (size_t k = 0; k < v.size(); ++k) {
            const FuncDecl* fd = find_func_by_slot(m->prog, v[k].slot);
            const uint32_t line = fd ? fd->loc.line : 0, col = fd ? fd->loc.col : 0;
            if (k > 0) {
                d.add("load", line, col, std::string("more than one @") + a.name + " function");
                continue;
            }
            std::string why;
            if (!fd || !host_signature_ok(*fd, HostThunk::Void, &why)) {
                d.add("load", line, col,
                      std::string("@") + a.name + " function '" + v[k].name + "' cannot be called by the host: " + why);
                continue;
            }
            *a.slot = v[k].slot;
        }
    }
    if (d.failed()) return nullptr;

    // Globals block.
    HostGlobalsLayout tgl;
    std::string lerr;
    if (!compute_host_globals_layout(m->prog, m->layouts, tgl, &lerr, uint64_t(1) << 40)) {
        d.add("load", 0, 0, "globals too large or invalid: " + lerr);
        return nullptr;
    }
    if (tgl.total_size > uint64_t(kMaxGlobalsBytes)) {
        d.add("load", 0, 0,
              "globals too large (" + std::to_string(tgl.total_size) + " bytes, max " +
                  std::to_string(kMaxGlobalsBytes) + ")");
        return nullptr;
    }
    if (!register_host_globals(m->prog, tgl, m->gb, &lerr)) {
        d.add("load", 0, 0, "globals layout: " + lerr);
        return nullptr;
    }
    m->gb_store.assign(size_t(tgl.total_size), 0);
    m->gb.base = int64_t(reinterpret_cast<intptr_t>(m->gb_store.data()));

    lt.to(LtPhase::Prep2);
    GlobalsGuard guard;
    g_globals_for_codegen = &m->gb;
    {
        GlobalInitCtx gic{m->gb_store, m->gb.index, m->gb.types};
        gic.string_alloc_fn = nullptr;   // no ext_string: a string global is a clean sema or initializer error
        gic.offsets = &m->gb.offsets;
        gic.sizes = &m->gb.sizes;
        gic.backing_offsets = &tgl.backing_offsets;
        gic.structs = &m->layouts;
        eval_global_initializers(m->prog, gic);
    }
    lt.to(LtPhase::GlobInit);
    m->initial_image = m->gb_store;
    for (const auto& b : tgl.backing_offsets) { const auto o = m->gb.offsets.find(b.first); if (o != m->gb.offsets.end()) m->inner_slices.push_back({o->second, b.second}); }
    std::sort(m->inner_slices.begin(), m->inner_slices.end());
    m->places = list_places(m->prog, m->gb.offsets, m->layouts);
    make_lists(*m);

    m->call_facts.reserve(m->prog.funcs.size());
    m->thfs.reserve(m->prog.funcs.size());   // stable addresses for the dispatch pointers
    m->dispatch.resize(m->prog.funcs.size(), nullptr);
    make_context(m.get());
    size_t cart_instrs = 0;
    lt.to(LtPhase::Prep2);
    // lower_function reads the checked program and the module's tables and writes only what it returns, so the functions can be lowered on
    // several threads, and the shaders written as GLSL beside them (shader_build reads the same and writes m->shaders, which nothing else looks at
    // here). The loop below then takes the functions in the program's order; whatever goes wrong ahead is done again there, one after the other.
    ShaderJob shaders{sprep.active ? &sprep : nullptr};
    std::vector<Lowered> ahead = lower_ahead(*m, load_threads(), shaders);
    if (sprep.active) {
        if (!shaders.done) shaders.run(*m);
        for (const ShaderDiag& w : shaders.warns) d.add("warn", w.line, w.col, w.msg);
        if (!shaders.ok) {
            for (const ShaderDiag& e : shaders.errs) d.add("sema", e.line, e.col, e.msg);
            if (!d.failed()) d.add("sema", 0, 0, "a shader is not inside what a shader can do");
            return nullptr;
        }
    }
    for (size_t k = 0; k < m->prog.funcs.size(); ++k) {
        const FuncDecl& fn = m->prog.funcs[k];
        ThinFunction thf = ahead.empty() ? lower_function(fn, m->ctx) : std::move(ahead[k].fn);
        if (thf.blocks.empty()) {
            d.add("lower", fn.loc.line, fn.loc.col, "cannot lower " + fn.name + ": " + thf.non_serializable_reason);
            continue;
        }
        for (const ThinBlock& b : thf.blocks) cart_instrs += b.instrs.size();
        if (cart_instrs > kMaxCartInstrs) {   // every function is within its own limit, all of them together are not
            d.add("lower", fn.loc.line, fn.loc.col, "the cart needs more than " + std::to_string(kMaxCartInstrs) + " IR instructions in all; make it smaller");
            break;
        }
        const size_t idx = m->thfs.size();
        m->thfs.push_back(std::move(thf));
        m->call_facts.push_back(ahead.empty() ? thin_call_facts(m->thfs[idx]) : std::move(ahead[k].facts));
        m->dispatch[fn.slot] = &m->thfs[idx];
        m->fn_layouts->set_slot(size_t(fn.slot), m->thfs[idx], &m->layouts);
    }
    ahead = {};
    if (d.failed()) return nullptr;
    m->fn_layouts->freeze();   // the numbers in the code must not depend on which function is emitted first
    // The console registers no heap natives (no GC, no allocator): `new` and `delete` lower to calls of the
    // __ember_gc_* natives, which no backend can run. Refuse them here, once per place, never let a null target reach
    // the JIT (a call at address 0) or the interpreter (an illegal-instruction trap at run time).
    for (size_t k = 0; k < m->thfs.size(); ++k) {
        if (!m->call_facts[k].null_native) continue;
        const ThinFunction& f = m->thfs[k];
        std::set<std::pair<uint32_t, uint32_t>> seen;
        for (const ThinBlock& b : f.blocks)
            for (const ThinInstr& in : b.instrs) {
                if (in.op != ThinOp::CallNative || in.native_fn) continue;
                const std::string& nm = in.meta.native_name;
                if (m->natives.count(nm)) continue;
                if (!seen.insert({in.loc.line, in.loc.col}).second) continue;
                std::string msg;
                if (nm == "__ember_gc_alloc_obj" || nm == "__ember_gc_ref_begin" || nm == "__ember_gc_ref_add" ||
                    nm == "__ember_gc_alloc_staged")
                    msg = "`new` is not available on the console: a cart has no heap. Use a fixed array of structs as a pool.";
                else if (nm == "__ember_gc_delete_obj")
                    msg = "`delete` is not available on the console: a cart has no heap. Use a fixed array of structs as a pool.";
                else
                    msg = "this cart calls '" + nm + "', which the console does not provide";
                d.add("load", in.loc.line, in.loc.col, msg);
            }
    }
    if (d.failed()) return nullptr;
    lt.to(LtPhase::Lower);
    if (want_jit) select_jit_backend(*m);
    lt.to(LtPhase::Other);
    count_ops(m.get());

    if (m->entry_slot >= 0) {
        const FuncDecl* fd = find_func_by_slot(m->prog, m->entry_slot);
        if (fd) {
            m->entry_loc = fd->loc;
            m->entry_returns_value = fd->ret && !fd->ret->is_void();
        }
    }
    if (m->tick_slot < 0)
        d.add("warn", 0, 0, m->entry_slot < 0
            ? "no @on_tick function: nothing runs each frame, and there is no @entry function either, so this cart "
              "does nothing; write `@on_tick fn tick() { ... }` (runs 60 times a second)"
            : "no @on_tick function: nothing runs each frame");
    return m;
}

// ------------------------------------------------------------------ the image of a compiled cart (cart_image.hpp)
#if defined(EMBER_CART_IMAGES)
CartImageStore* g_image_store = nullptr;
#if !defined(__EMSCRIPTEN__)
constexpr size_t kImageLeastText = 32 * 1024;   // a smaller cart is compiled as fast as its image is fetched
#endif
// Everything besides the text that the front end and the lowering look at: an image is only right for the same. (The program itself is the store's business: it binds the bytes to its build.)
std::string image_switches() {
    return std::to_string(kCartImageFormat) + "," + std::to_string(g_shader_see_gpu) + "," + std::to_string(int(glsl_text_kind())) + "," + std::to_string(g_layout_check) + "," + std::to_string(native_is_overridable("stick")) + "," + std::to_string(std::getenv("EMBER_SHADER_KEEP_PICTURE") != nullptr);
}

#if defined(__EMSCRIPTEN__)
// (no address of this program may lie in the globals' first values but the ones of `inner_slices`. Addresses are small numbers here, and looking for one among the bytes finds
// plain numbers of the game: so the globals are asked by their types. One that can hold an address is a slice whose place is known, or holds nothing yet.)
bool type_may_point(const Type* t, const StructLayoutTable& structs, int depth = 0) {
    if (!t) return false;
    if (t->is_slice || t->is_lambda || t->is_fn_handle || t->is_cross_module_handle || t->is_gc_ref || depth > 32) return true;
    if (t->array_len > 0) return type_may_point(t->elem.get(), structs, depth + 1);
    if (t->struct_name.empty()) return false;
    const auto it = structs.find(t->struct_name);
    if (it == structs.end()) return true;
    for (const auto& f : it->second.fields) if (type_may_point(f.second.ty, structs, depth + 1)) return true;
    for (const auto& v : it->second.variants) for (const auto& f : v.fields) if (type_may_point(f.ty, structs, depth + 1)) return true;
    return false;
}
bool globals_hold_addresses(const Module& m, const std::vector<uint8_t>& block) {
    for (const auto& kv : m.gb.types) {
        const auto o = m.gb.offsets.find(kv.first), z = m.gb.sizes.find(kv.first);
        if (o == m.gb.offsets.end() || z == m.gb.sizes.end() || uint64_t(o->second) + z->second > block.size()) return true;
        if (!type_may_point(kv.second, m.layouts)) continue;
        if (kv.second->is_slice && std::any_of(m.inner_slices.begin(), m.inner_slices.end(), [&](const auto& s) { return s.first == o->second; })) continue;
        for (uint32_t i = 0; i < z->second; ++i) if (block[o->second + i]) return true;
    }
    return false;
}
#endif

void image_front(ImageWriter& w, const Module& m, const std::string& warn_text) {   // what comes before the functions
    w.num(m.src.size());
    w.u8(m.shader_natives); w.u8(m.land_natives);
    w.num(m.natives_gone.size()); for (const std::string& s : m.natives_gone) w.str(s);
    w.str(warn_text);
    w.snum(m.entry_slot); w.snum(m.tick_slot); w.snum(m.reload_slot); w.snum(m.land_newest); w.snum(m.land_slot); w.snum(m.far_slot); w.snum(m.wake_slot); w.str(m.wake_name);
    w.u8(m.entry_returns_value); w.num(m.entry_loc.line); w.num(m.entry_loc.col);
    { const std::map<std::string, int> v(m.slots.begin(), m.slots.end()); w.num(v.size()); for (const auto& kv : v) { w.str(kv.first); w.snum(kv.second); } }
    w.structs(m.layouts);
    // the globals: where each lies, and what the block holds at the start; a slice that points into the block is written without its address
    std::vector<uint8_t> block = m.initial_image;
    for (const auto& s : m.inner_slices) {
        int64_t at = 0;
        if (size_t(s.first) + 8 > block.size()) { w.refuse("a slice global outside the block"); break; }
        std::memcpy(&at, &block[s.first], 8);
        if (at == 0) continue;
        if (at != m.gb.base + int64_t(s.second)) { w.refuse("a slice global that points elsewhere"); break; }
        std::memset(&block[s.first], 0, 8);
    }
#if defined(__EMSCRIPTEN__)
    if (globals_hold_addresses(m, block)) w.refuse("an address in the globals");
#else
    for (size_t i = 0; i + 8 <= block.size(); ++i) {   // no other address may lie in it
        int64_t v;
        std::memcpy(&v, &block[i], 8);
        if (v >= m.gb.base && v <= m.gb.base + int64_t(block.size())) { w.refuse("an address in the globals"); break; }
    }
#endif
    w.bytes(block);
    w.num(m.inner_slices.size());
    for (const auto& s : m.inner_slices) { int64_t at = 0; if (size_t(s.first) + 8 <= m.initial_image.size()) std::memcpy(&at, &m.initial_image[s.first], 8); w.num(s.first); w.num(s.second); w.u8(at != 0); }
    {
        const std::map<std::string, uint32_t> v(m.gb.index.begin(), m.gb.index.end());
        if (m.gb.offsets.size() != v.size() || m.gb.sizes.size() != v.size() || m.gb.types.size() != v.size()) w.refuse("the tables of the globals do not hold the same names");
        w.num(v.size());
        for (const auto& kv : v) {
            const auto o = m.gb.offsets.find(kv.first), s = m.gb.sizes.find(kv.first);
            const auto t = m.gb.types.find(kv.first);
            if (o == m.gb.offsets.end() || s == m.gb.sizes.end() || t == m.gb.types.end()) { w.refuse("a global without a place"); break; }
            w.str(kv.first); w.num(kv.second); w.num(o->second); w.num(s->second); w.type(t->second);
        }
    }
    w.num(m.places.size()); for (const ListPlace& p : m.places) { w.num(p.off); w.num(p.esz); w.num(p.ksz); w.str(p.name); w.num(p.text); }
    w.num(m.prog.globals.size()); for (const GlobalDecl& g : m.prog.globals) { w.str(g.name); w.str(g.ns); w.num(g.loc.line); w.num(g.loc.col); w.u8(g.is_const); }
    { const std::map<uint64_t, std::string> v(m.prog.index_names.begin(), m.prog.index_names.end()); w.num(v.size()); uint64_t last = 0; for (const auto& kv : v) { w.num(kv.first - last); last = kv.first; w.str(kv.second); } }
    w.num(m.dispatch.size());
}
void image_back(ImageWriter& w, const Module& m) {   // what comes after them
    w.num(m.shaders.list.size());
    for (const ShaderEntry& e : m.shaders.list) {
        w.str(e.name); w.snum(e.fn_slot); w.snum(e.drv_slot); w.num(e.loc.line); w.num(e.loc.col); w.snum(e.pw); w.snum(e.ph); w.u64(e.hash); w.u8(e.needs_pic); w.snum(e.twin); w.u8(e.for_endless); w.snum(e.grid); w.snum(e.gw); w.snum(e.gh); w.u8(e.gfloat);
        const GlslOut& g = e.g;
        w.str(g.glsl);
        w.num(g.uniforms.size()); for (const ShaderUniform& u : g.uniforms) { w.str(u.key); w.str(u.glsl_name); w.snum(u.kind); w.num(u.off); w.num(u.size); w.u8(u.is_signed); }
        w.num(g.arrays.size()); for (const ShaderArray& a : g.arrays) { w.str(a.key); w.str(a.glsl_name); w.num(a.off); w.num(a.len); }
        for (bool b : {g.reads_pict, g.ret_dyn, g.can_leave, g.reads_last, g.grid_float, g.uses_lit, g.uses_frame, g.uses_vox, g.uses_skin, g.uses_see, g.uses_behind, g.uses_deep, g.far, g.endless, g.turns_pass, g.needs_turns}) w.u8(b);
        w.snum(g.grid_w); w.snum(g.grid_h); w.num(g.grid_reads); w.str(g.see_reach); w.snum(g.cost); w.snum(g.size); w.snum(g.pw); w.snum(g.ph);
        w.num(g.turn_cost.size()); for (const auto& kv : g.turn_cost) { w.snum(kv.first); w.snum(kv.second); }
    }
    w.num(m.shaders.turn_cost.size()); for (int v : m.shaders.turn_cost) w.snum(v);
}
bool module_to_image(const Module& m, const std::string& warn_text, std::vector<uint8_t>* out, std::string* why) {
    ImageWriter w(m.natives);
    image_front(w, m, warn_text);
    w.fns(m.thfs);
    image_back(w, m);
    *out = w.finish();
    if (!w.ok()) { if (why) *why = w.why(); return false; }
    return true;
}

// The module of an image, emitted as a freshly compiled one is. Null when anything does not fit: then the cart is compiled from its text.
std::unique_ptr<Module> module_from_image(const std::string& src, const std::vector<uint8_t>& bytes, DiagSink& d) {
    LtMark lt;
    auto m = std::make_unique<Module>();
    m->src = src;
    m->from_image = true;
    ImageReader r(bytes.data(), bytes.size());
    if (!r.open() || r.num() != src.size()) return nullptr;
    m->shader_natives = r.u8() != 0; m->land_natives = r.u8() != 0;
    for (size_t n = r.count(); n > 0 && !r.bad(); --n) m->natives_gone.push_back(r.str());
    const std::string warn = r.str();
    make_natives(m.get());
    r.bind(m->natives);
    m->entry_slot = r.i32(); m->tick_slot = r.i32(); m->reload_slot = r.i32(); m->land_newest = r.i32(); m->land_slot = r.i32(); m->far_slot = r.i32(); m->wake_slot = r.i32(); m->wake_name = r.str();
    m->entry_returns_value = r.u8() != 0; m->entry_loc.line = r.u32(); m->entry_loc.col = r.u32();
    for (size_t n = r.count(2); n > 0 && !r.bad(); --n) { const std::string& s = r.str(); m->slots[s] = r.i32(); }
    if (!r.structs(m->layouts)) return nullptr;
    if (!r.bytes(m->gb_store, size_t(kMaxGlobalsBytes))) return nullptr;
    const size_t block = m->gb_store.size();
    m->gb.base = int64_t(reinterpret_cast<intptr_t>(m->gb_store.data()));
    for (size_t n = r.count(3); n > 0 && !r.bad(); --n) {
        const uint32_t at = r.u32(), to = r.u32();
        const bool set = r.u8() != 0;
        if (size_t(at) + 16 > block || size_t(to) > block) return nullptr;
        m->inner_slices.push_back({at, to});
        if (set) { const int64_t v = m->gb.base + int64_t(to); std::memcpy(&m->gb_store[at], &v, 8); }
    }
    for (size_t n = r.count(5); n > 0 && !r.bad(); --n) {
        const std::string& s = r.str();
        const uint32_t ix = r.u32(), off = r.u32(), size = r.u32();
        const Type* t = r.type();
        if (!t || uint64_t(off) + size > block) return nullptr;
        m->gb.index[s] = ix; m->gb.offsets[s] = off; m->gb.sizes[s] = size; m->gb.types[s] = t;
    }
    for (size_t n = r.count(5); n > 0 && !r.bad(); --n) { ListPlace p; p.off = r.u32(); p.esz = r.u32(); p.ksz = r.u32(); p.name = r.str(); p.text = r.u32(); if (p.off >= block) return nullptr; m->places.push_back(std::move(p)); }
    { const size_t n = r.count(5); m->prog.globals.reserve(n); for (size_t i = 0; i < n && !r.bad(); ++i) { GlobalDecl g; g.name = r.str(); g.ns = r.str(); g.loc.line = r.u32(); g.loc.col = r.u32(); g.is_const = r.u8() != 0; m->prog.globals.push_back(std::move(g)); } }
    { const size_t n = r.count(2); m->prog.index_names.reserve(n); uint64_t at = 0; for (size_t i = 0; i < n && !r.bad(); ++i) { at += r.num(); m->prog.index_names[at] = r.str(); } }
    const size_t slots = r.count(0 + 1);
    if (r.bad() || slots != m->slots.size()) return nullptr;
    m->initial_image = m->gb_store;
    make_lists(*m);
    lt.to(LtPhase::Prep2);
    if (!r.fns(m->thfs, load_threads(), kMaxCartInstrs) || m->thfs.size() != slots) return nullptr;
    lt.to(LtPhase::Lower);
    for (size_t n = r.count(20); n > 0 && !r.bad(); --n) {
        ShaderEntry e;
        e.name = r.str(); e.fn_slot = r.i32(); e.drv_slot = r.i32(); e.loc.line = r.u32(); e.loc.col = r.u32(); e.pw = r.i32(); e.ph = r.i32(); e.hash = r.u64(); e.needs_pic = r.u8() != 0; e.twin = r.i32(); e.for_endless = r.u8() != 0; e.grid = r.i32(); e.gw = r.i32(); e.gh = r.i32(); e.gfloat = r.u8() != 0;
        GlslOut& g = e.g;
        g.glsl = r.str();
        for (size_t k = r.count(6); k > 0 && !r.bad(); --k) { ShaderUniform u; u.key = r.str(); u.glsl_name = r.str(); u.kind = r.i32(); u.off = r.u32(); u.size = r.u32(); u.is_signed = r.u8() != 0; if (uint64_t(u.off) + u.size > block) return nullptr; g.uniforms.push_back(std::move(u)); }
        for (size_t k = r.count(4); k > 0 && !r.bad(); --k) { ShaderArray a; a.key = r.str(); a.glsl_name = r.str(); a.off = r.u32(); a.len = r.u32(); if (!(a.off == kSpriteSheetOff && a.len == kSpriteSheetLen) && uint64_t(a.off) + a.len > block) return nullptr; g.arrays.push_back(std::move(a)); }
        for (bool* b : {&g.reads_pict, &g.ret_dyn, &g.can_leave, &g.reads_last, &g.grid_float, &g.uses_lit, &g.uses_frame, &g.uses_vox, &g.uses_skin, &g.uses_see, &g.uses_behind, &g.uses_deep, &g.far, &g.endless, &g.turns_pass, &g.needs_turns}) *b = r.u8() != 0;
        g.grid_w = r.i32(); g.grid_h = r.i32(); g.grid_reads = r.u32(); g.see_reach = r.str(); g.cost = r.snum(); g.size = r.snum(); g.pw = r.i32(); g.ph = r.i32();
        for (size_t k = r.count(2); k > 0 && !r.bad(); --k) { const int a = r.i32(); g.turn_cost[a] = r.i32(); }
        const auto slot_ok = [&](int s) { return s >= 0 && size_t(s) < slots; };
        if (!slot_ok(e.fn_slot) || !slot_ok(e.drv_slot) || e.twin < -1) return nullptr;
        m->shaders.list.push_back(std::move(e));
    }
    for (const ShaderEntry& e : m->shaders.list) if (e.twin >= int(m->shaders.list.size())) return nullptr;
    for (size_t n = r.count(); n > 0 && !r.bad(); --n) m->shaders.turn_cost.push_back(r.i32());
    if (!r.at_end()) return nullptr;
    // every slot holds one function, and every slot that is named is one
    m->dispatch.resize(slots, nullptr);
    for (const ThinFunction& f : m->thfs) { if (f.slot < 0 || size_t(f.slot) >= slots || m->dispatch[size_t(f.slot)] || f.blocks.empty()) return nullptr; m->dispatch[size_t(f.slot)] = &f; }
    for (int s : {m->entry_slot, m->tick_slot, m->reload_slot, m->land_slot, m->far_slot, m->wake_slot}) if (s < -1 || (s >= 0 && size_t(s) >= slots)) return nullptr;
    for (const auto& kv : m->slots) if (kv.second < 0 || size_t(kv.second) >= slots) return nullptr;
    m->image_types = r.take_types();
    GlobalsGuard guard;
    g_globals_for_codegen = &m->gb;
    make_context(m.get());
    m->call_facts.resize(slots);
    std::atomic<bool> good{true};
    const bool ran = for_each_on(load_threads(), slots, [&](size_t i) {   // the check a function that was loaded from a file must pass: slots, registers, blocks, texts and every place in the globals
        std::string why;
        if (!validate_thin_function(m->thfs[i], &why, uint32_t(slots), 0, nullptr, false, block, false)) good.store(false, std::memory_order_relaxed);
        m->call_facts[i] = thin_call_facts(m->thfs[i]);
    });
    if (!ran || !good.load()) return nullptr;
    for (const ThinFunction& f : m->thfs) m->fn_layouts->set_slot(size_t(f.slot), f, &m->layouts);
    m->fn_layouts->freeze();
    lt.to(LtPhase::Layouts);
    select_jit_backend(*m);
    lt.to(LtPhase::Other);
    count_ops(m.get());
    d.text = warn;
    return m;
}

// The native compiler was wanted and did not take the cart: its image is not stored, and an image that ends like this is not used (the text has the last word).
bool jit_missing(const Module& m) {
#if defined(EMBER_CONSOLE_HAS_JIT)
    return g_backend_pref == 0 && !m.jit;
#else
    (void)m;
    return false;
#endif
}
#endif   // EMBER_CART_IMAGES

std::unique_ptr<Module> compile(const std::string& src, DiagSink& d, bool want_jit) {
    try {
#if defined(EMBER_CART_IMAGES)
#if defined(__EMSCRIPTEN__)
        const bool store = g_image_store != nullptr;   // (small games too: a browser compiles each function of the front end when it is called first, which costs more than the work itself)
#else
        const bool store = want_jit && g_image_store && src.size() >= kImageLeastText;
#endif
        if (store) {
            std::vector<uint8_t> bytes;
            LtMark lt;
            const bool got = g_image_store->get(src, image_switches(), bytes);
            lt.to(LtPhase::ImageCopy);
            if (got) {
                std::unique_ptr<Module> m;
                try { m = module_from_image(src, bytes, d); } catch (...) { m.reset(); }   // (no memory, or a limit of the emitter: the text says what is wrong, if anything is)
                g_globals_for_codegen = nullptr;
                if (m && jit_missing(*m)) m.reset();
                lt_report(m ? "image" : "image_refused");
                if (m) { m->warn_text = d.text; return m; }
                d = DiagSink{};
            }
        }
#endif
        auto m = compile_inner(src, d, want_jit);
        lt_report("cart");
        if (!m && shader_take_retry()) {   // a shader over the work limit has loops with an exit: prepared again, with the turn counter (plan_GPU_SHADERS 10.1)
            d = DiagSink{};
            shader_force_turns(true);
            try { m = compile_inner(src, d, want_jit); } catch (...) { shader_force_turns(false); throw; }
            shader_force_turns(false);
        }
        if (m) {
            // everything recorded so far is non-blocking
            m->warn_text = d.text;
#if defined(EMBER_CART_IMAGES) && !defined(__EMSCRIPTEN__)
            if (store && !jit_missing(*m)) {   // (a third of a second on the handheld for the largest game: beside the game, not before its first picture)
                const auto job = [mod = m.get(), to = g_image_store, switches = image_switches()] {
                    try {
                        const uint64_t t0 = lt_now();
                        std::vector<uint8_t> bytes;
                        std::string why;
                        if (module_to_image(*mod, mod->warn_text, &bytes, &why)) to->put(mod->src, switches, std::move(bytes));
                        else std::fprintf(stderr, "console: this cart is compiled at every start: %s\n", why.c_str());
                        if (lt_on()) std::fprintf(stderr, "LTCACHE cart image written in %.1f ms\n", double(lt_now() - t0) / 1e6);
                    } catch (...) {}   // (no memory: no image)
                };
#if defined(EMBER_LOAD_HAS_THREADS)
                try {
                    m->image_job = std::thread([job] {
#if defined(__linux__)
                        setpriority(PRIO_PROCESS, 0, 10);   // (of this thread alone: the game's own threads go first)
#endif
                        job();
                    });
                } catch (...) {}
#else
                job();
#endif
            }
#endif
        }
        return m;
    } catch (const std::exception& e) {
        if (std::strstr(e.what(), "recursion depth exceeded"))
            d.add("load", 0, 0, "expression or nesting too deep for the console: split it into smaller pieces");
        else
            d.add("internal", 0, 0, std::string("compile error: ") + e.what());
    } catch (...) {
        d.add("internal", 0, 0, "internal compiler error");
    }
    g_globals_for_codegen = nullptr;
    return nullptr;
}

// ------------------------------------------------------------------ migration (2.13)
bool is_ident_byte(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
bool is_ws_byte(unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// The 1-based line/col of the `global` keyword of the declaration of `name` that ends at `loc` (the
// terminating `;`). Falls back to `loc` when no match is found.
size_t loc_offset(const std::string& src, const std::vector<size_t>& line_starts, Loc loc) {
    // byte offset of loc (line_starts[i] is the offset of line i+1)
    size_t off = src.size();
    if (loc.line >= 1 && loc.line <= line_starts.size()) off = line_starts[loc.line - 1];
    return std::min(src.size(), off + (loc.col > 0 ? loc.col - 1 : 0));
}

// `lb`: the scan stops there (just past the previous global's `;`), so the cost is the declaration's own length.
void find_global_keyword(const std::string& src, const std::vector<size_t>& line_starts, Loc loc, size_t lb,
                         const std::string& name, uint32_t* line, uint32_t* col) {
    *line = loc.line;
    *col = loc.col;
    const size_t off = loc_offset(src, line_starts, loc);
    static const char kKw[] = "global";
    const size_t kwlen = sizeof kKw - 1;
    if (src.size() < kwlen + 2) return;
    size_t p = std::min(off, src.size() - kwlen);
    for (; p >= lb; --p) {
        if (!src.compare(p, kwlen, kKw) && (p == 0 || !is_ident_byte(static_cast<unsigned char>(src[p - 1])))) {
            size_t q = p + kwlen;
            const size_t ws0 = q;
            while (q < src.size() && is_ws_byte(static_cast<unsigned char>(src[q]))) ++q;
            if (q > ws0 && !src.compare(q, name.size(), name) &&
                (q + name.size() >= src.size() || !is_ident_byte(static_cast<unsigned char>(src[q + name.size()])))) {
                const size_t li = size_t(std::upper_bound(line_starts.begin(), line_starts.end(), p) -
                                         line_starts.begin());   // 1-based line number
                *line = uint32_t(li);
                *col = uint32_t(p - line_starts[li - 1] + 1);
                return;
            }
        }
        if (p == 0) break;
    }
}

// A "plain" type is bytes only: no slice, handle or lambda anywhere in its by-value closure. Per module the answer
// is memoized per STRUCT NAME for the whole migrate() call (no depth parameter: a by-value chain is already bounded
// by struct_tree_too_big's depth cap, so the recursion here is bounded too).
struct PlainMemo {
    std::unordered_map<std::string, bool> plain;       // struct name -> no slice/handle/lambda in its closure
    std::unordered_map<std::string, uint64_t> fp;      // struct name -> layout fingerprint (plain structs only)
};

bool plain_struct(const std::string& name, const StructLayoutTable& L, PlainMemo& memo, int depth);

bool plain_type(const Type* ty, const StructLayoutTable& L, PlainMemo& memo, int depth) {
    if (!ty) return false;
    const Type* t = ty;
    while (t->array_len > 0 && t->elem) t = t->elem.get();
    if (t->array_len > 0) return false;   // malformed fixed array
    if (t->is_slice || t->is_lambda || t->is_fn_handle || t->is_cross_module_handle) return false;
    if (!t->struct_name.empty()) {
        if (t->prim != Prim::Void) return false;   // opaque handle
        return plain_struct(t->struct_name, L, memo, depth);
    }
    return true;
}

bool plain_struct(const std::string& name, const StructLayoutTable& L, PlainMemo& memo, int depth) {
    const auto mi = memo.plain.find(name);
    if (mi != memo.plain.end()) return mi->second;
    const auto it = L.find(name);
    if (it == L.end()) return false;
    if (depth > 512) return false;   // not cached: only a layout that skipped the depth guard gets here
    memo.plain[name] = false;        // provisional: a cycle (impossible in a valid layout) answers false
    bool ok = true;
    for (const std::string& f : it->second.field_names) {
        const auto fi = it->second.fields.find(f);
        if (fi == it->second.fields.end() || !plain_type(fi->second.ty, L, memo, depth + 1)) { ok = false; break; }
    }
    memo.plain[name] = ok;
    return ok;
}

// Layout fingerprint of a PLAIN struct, bottom-up (a Merkle hash over the by-value DAG), memoized per name so a
// whole migrate() costs O(structs + fields) per module however many globals share the types. Plain closures have
// no slice cycles, so this is exact: two layouts that differ anywhere in the closure hash differently.
uint64_t plain_fingerprint(const std::string& name, const StructLayoutTable& L, PlainMemo& memo) {
    const auto mi = memo.fp.find(name);
    if (mi != memo.fp.end()) return mi->second;
    const auto it = L.find(name);
    if (it == L.end()) return 0;
    auto mix = [](uint64_t& h, uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); h *= 0x100000001b3ULL; };
    // every string is length-prefixed so names at a field boundary cannot shift into each other
    auto mix_str = [&](uint64_t& h, const std::string& s) { mix(h, s.size()); for (unsigned char c : s) mix(h, c); };
    uint64_t h = 0xcbf29ce484222325ULL;
    mix_str(h, name);
    mix(h, uint64_t(uint32_t(it->second.size)));
    mix(h, uint64_t(it->second.alignment));
    mix(h, it->second.field_names.size());
    for (const std::string& f : it->second.field_names) {
        mix_str(h, f);
        const auto fi = it->second.fields.find(f);
        if (fi == it->second.fields.end() || !fi->second.ty) { mix(h, 0xBAD); continue; }
        mix(h, uint64_t(uint32_t(fi->second.offset)));
        const Type* t = fi->second.ty;
        while (t->array_len > 0 && t->elem) { mix(h, uint64_t(t->array_len)); mix_str(h, t->enum_name); t = t->elem.get(); }
        mix(h, uint64_t(t->prim));
        mix_str(h, t->enum_name);
        mix_str(h, t->struct_name);
        if (!t->struct_name.empty() && t->prim == Prim::Void) mix(h, plain_fingerprint(t->struct_name, L, memo));
    }
    h = h ? h : 1;
    memo.fp[name] = h;
    return h;
}

struct MigrateStats { int kept = 0, added = 0, reset = 0; };

MigrateStats migrate(const Module& old_m, Module& new_m, std::string& diag) {
    MigrateStats st;
    PlainMemo new_memo, old_memo;   // shared by every global of this call (see plain_struct)
    std::vector<size_t> end_offs;      // sorted byte offsets of every global's terminating `;`
    bool offs_ready = false;
    std::vector<size_t> line_starts;   // built once: reset records convert offsets with a binary search
    auto ensure_lines = [&]() {
        if (!line_starts.empty()) return;
        line_starts.push_back(0);
        for (size_t i = 0; i < new_m.src.size(); ++i)
            if (new_m.src[i] == '\n') line_starts.push_back(i + 1);
    };
    // A global that was a const in the old module is not runtime state: its new initializer wins.
    std::unordered_set<std::string> old_consts;
    for (const GlobalDecl& g : old_m.prog.globals)
        if (g.is_const) old_consts.insert(g.ns.empty() ? g.name : g.ns + "::" + g.name);
    for (const GlobalDecl& g : new_m.prog.globals) {
        if (g.is_const) continue;   // the new initializer value always wins for consts
        const std::string key = g.ns.empty() ? g.name : g.ns + "::" + g.name;
        const auto no = new_m.gb.offsets.find(key);
        if (no == new_m.gb.offsets.end()) continue;
        const auto oo = old_m.gb.offsets.find(key);
        if (oo == old_m.gb.offsets.end() || old_consts.count(key)) { ++st.added; continue; }
        const auto nt_it = new_m.gb.types.find(key);
        const auto ot_it = old_m.gb.types.find(key);
        const auto ns_it = new_m.gb.sizes.find(key);
        const auto os_it = old_m.gb.sizes.find(key);
        // A growable list global of the same type keeps its elements: the new module takes over the old blocks (GA-LANG-14 4.8).
        // A global struct that holds a list is not plain data, so it starts over like any other changed global.
        // "The same type" is what it is for a plain global: the element (and a map's key) must have the same layout, not only the
        // same name and size, or old bytes would be read as another type (a bounded list's length, an enum, a bool).
        auto same_layout = [&](const Type* a, const Type* b) {
            if (!a || !b || a->to_string() != b->to_string()) return false;
            if (!plain_type(a, new_m.layouts, new_memo, 0) || !plain_type(b, old_m.layouts, old_memo, 0)) return false;
            while (a->array_len > 0 && a->elem && b->array_len > 0 && b->elem) {
                if (a->array_len != b->array_len) return false;
                a = a->elem.get();
                b = b->elem.get();
            }
            if (a->array_len != b->array_len || a->prim != b->prim || a->enum_name != b->enum_name || a->struct_name != b->struct_name)
                return false;
            return a->struct_name.empty() || plain_fingerprint(a->struct_name, new_m.layouts, new_memo) ==
                                             plain_fingerprint(b->struct_name, old_m.layouts, old_memo);
        };
        auto part = [](const Type* t, const StructLayoutTable& L, const char* field) -> const Type* {   // the element or key type of a list or map
            const auto st = L.find(t->struct_name);
            if (st == L.end()) return nullptr;
            const auto sf = st->second.fields.find("s");
            if (sf == st->second.fields.end() || !sf->second.ty || !sf->second.ty->elem) return nullptr;
            const auto core = L.find(sf->second.ty->elem->struct_name);
            if (core == L.end()) return nullptr;
            const auto f = core->second.fields.find(field);
            if (f == core->second.fields.end() || !f->second.ty || !f->second.ty->elem) return nullptr;
            return &*f->second.ty->elem;
        };
        auto same_list_type = [&](const Type* a, const Type* b) {
            if (!same_layout(part(a, new_m.layouts, "v"), part(b, old_m.layouts, "v"))) return false;
            const Type* ka = part(a, new_m.layouts, "k");
            const Type* kb = part(b, old_m.layouts, "k");
            return (!ka && !kb) || same_layout(ka, kb);
        };
        if (nt_it != new_m.gb.types.end() && ot_it != old_m.gb.types.end() && nt_it->second && ot_it->second &&
            tc::is_growable(nt_it->second) && nt_it->second->to_string() == ot_it->second->to_string() &&
            new_m.lists && old_m.lists && same_list_type(nt_it->second, ot_it->second) &&
            new_m.lists->adopt(const_cast<ListStore&>(*old_m.lists), oo->second, no->second)) {
            ++st.kept;
            continue;
        }
        bool ok = nt_it != new_m.gb.types.end() && ot_it != old_m.gb.types.end() &&
                  ns_it != new_m.gb.sizes.end() && os_it != old_m.gb.sizes.end();
        if (ok) {
            const Type* nt = nt_it->second;
            const Type* ot = ot_it->second;
            const size_t sz = ns_it->second;
            ok = nt && ot && nt->to_string() == ot->to_string() && ns_it->second == os_it->second &&
                 size_t(no->second) + sz <= new_m.gb_store.size() && size_t(oo->second) + sz <= old_m.gb_store.size() &&
                 plain_type(nt, new_m.layouts, new_memo, 0) && plain_type(ot, old_m.layouts, old_memo, 0);
            if (ok) {
                const Type* ni = nt;
                const Type* oi = ot;
                // to_string() prints only a typed enum's or struct's NAME, so compare the peeled leaf identity
                // explicitly: struct<->enum under one name and an enum backing change must both reset.
                while (ni->array_len > 0 && ni->elem && oi->array_len > 0 && oi->elem) {
                    if (ni->array_len != oi->array_len) { ok = false; break; }
                    ni = ni->elem.get();
                    oi = oi->elem.get();
                }
                if (ok && (ni->array_len > 0 || oi->array_len > 0) && (ni->array_len != oi->array_len)) ok = false;
                if (ok)
                    ok = ni->prim == oi->prim && ni->enum_name == oi->enum_name && ni->struct_name == oi->struct_name;
                if (ok && (!ni->struct_name.empty() || !oi->struct_name.empty()))
                    ok = plain_fingerprint(ni->struct_name, new_m.layouts, new_memo) ==
                         plain_fingerprint(oi->struct_name, old_m.layouts, old_memo);
            }
            if (ok) {
                std::memcpy(new_m.gb_store.data() + no->second, old_m.gb_store.data() + oo->second, sz);
                ++st.kept;
                continue;
            }
        }
        ++st.reset;
        if (st.reset > 32) continue;   // only the first 32 resets get a record (2.13); the count stays exact
        uint32_t line = 0, col = 0;
        ensure_lines();
        if (!offs_ready) {
            offs_ready = true;
            for (const GlobalDecl& o : new_m.prog.globals) end_offs.push_back(loc_offset(new_m.src, line_starts, o.loc));
            std::sort(end_offs.begin(), end_offs.end());
        }
        const size_t goff = loc_offset(new_m.src, line_starts, g.loc);
        const auto pi = std::lower_bound(end_offs.begin(), end_offs.end(), goff);   // first >= goff
        const size_t lb = pi == end_offs.begin() ? 0 : *(pi - 1) + 1;
        find_global_keyword(new_m.src, line_starts, g.loc, lb, g.name, &line, &col);
        append_record(diag, "reset", line, col, key);
    }
    return st;
}

// ------------------------------------------------------------------ runtime state
struct Runtime {
    std::unique_ptr<Module> mod;
    std::string diag;
    int status = kIdle;
    int trap_phase = 0;       // 0 none, 1 @entry, 2 @on_reload, 3 @on_tick
    int trap_line = 0;
    int64_t tick_budget = kDefaultTickBudget;
    int64_t setup_budget = kDefaultSetupBudget;
    int depth = kDefaultMaxDepth;
    int64_t last_tick_units = 0, max_tick_units = 0, last_setup_units = 0, flow_debt = 0;
    int last_rc = 0, kept = 0, added = 0, reset_n = 0, build_id = 0;
    bool entry_failed = false;
    bool held = false;        // a cold start stands before its @entry: the host hands the big saves over first (runtime_hold_start, runtime_begin)
};
bool g_hold_start = false;
Runtime g_rt;
bool g_far_warned = false;   // the log has said that an @far call failed
int64_t g_land_worst = 0;   // the most a land rule has cost since the cart started (so only a worse piece is named again)
int current_depth_limit() { return g_rt.depth; }

struct CallOutcome {
    bool trapped = false;
    int64_t value = 0;
    int64_t used = 0;
    std::string message;
    Loc loc{0, 0};
};

struct ActiveCtxScope {
    explicit ActiveCtxScope(context_t* c) { device_set_active_ctx(c); }
    ~ActiveCtxScope() { device_set_active_ctx(nullptr); }
};

// "<phase>: <reason>[: <detail>]" of a trapped call. last_error often restates the reason ("budget exceeded"):
// print it once.
std::string trap_message(const context_t& ectx, const char* phase) {
    const std::string reason = trap_reason_str(effective_trap(ectx));
    const std::string& last_err = effective_trap_detail(ectx);
    std::string detail = reason;
    if (!last_err.empty())
        detail = last_err.compare(0, reason.size(), reason) == 0 ? last_err : reason + ": " + last_err;
    return std::string(phase) + ": " + detail;
}

// The stop of an index out of range names the list: "index 10 is outside the list 'nums' (7 elements)". Only when the compiler's own
// text is there (a native that stopped keeps its own) and the position is the index of one growable or bounded list (Program::index_names).
// `out.message` is "<phase>: <reason>[: <detail>]"; only the part after the phase changes.
void name_the_list(const Module& m, const char* phase, bool has_ops, int64_t index, int64_t length, const std::string& detail, CallOutcome& out) {
    if (!has_ops || detail != "bounds check: index out of range" || out.loc.line == 0) return;
    const auto it = m.prog.index_names.find((uint64_t(out.loc.line) << 32) | uint64_t(out.loc.col));
    if (it == m.prog.index_names.end() || it->second.empty()) return;
    out.message = std::string(phase) + ": bounds check: index " + std::to_string(index) + " is outside the list '" + it->second + "' (" +
                  std::to_string(length) + (length == 1 ? " element)" : " elements)");
}

// Per-call interpreter fallbacks of JIT modules (the per-call stack check failed): console_run --backend jit and
// cart_cmp.sh report any as a failure. Process-wide; debug::reset_jit_call_fallbacks() zeroes them.
uint64_t g_jit_call_fallbacks = 0;
std::string g_jit_call_fallback_reason;

// Units charged by a call. A pending trap saturates the budget to 0 when it is raised, so its units are what was
// left at that moment (context_t::pending_budget_left): equal on the interpreter, the JIT and the web.
int64_t units_used(const context_t& ectx, int64_t budget) {
    const int64_t left = ectx.pending_trap != TrapReason::None ? ectx.pending_budget_left : ectx.budget_remaining;
    return std::max<int64_t>(0, budget - std::max<int64_t>(left, 0));
}

// One call (a lifecycle hook) with a fresh context (2.12), on the module's backend.
CallOutcome run_slot(Module& m, int slot, int64_t budget, const char* phase) {
    CallOutcome out;
    if (slot < 0 || size_t(slot) >= m.dispatch.size() || !m.dispatch[slot]) return out;
    context_t ectx;
    ectx.budget_remaining = budget;
    ectx.max_call_depth = g_rt.depth;
    ectx.last_trap = TrapReason::None;
    ectx.catch_depth = 0;
    ectx.has_checkpoint = false;
    bool trapped = false;
#if defined(EMBER_CONSOLE_HAS_WASM)
    // The compiled module, when this module has one, the page asks for it (ec_set_backend 0), and the call is one it can run: a
    // module built without depth checks is right only at limits from min_call_depth up; below that this call runs on the
    // interpreter (same slots, same globals; a call tree never mixes back ends).
    if (m.wstate == Module::kWReady && g_backend_pref == 0 && !(m.wasm->depth_elided() && g_rt.depth < m.wasm->min_call_depth()
#if defined(EMBER_WASM_MUTANTS)
                                                                                    && wasm_mutant() != 101
#endif
                                                                                    )) {
        context_t& wctx = m.wasm->begin_call(budget, g_rt.depth);
        ActiveCtxScope scope(&wctx);
        StoreContextScope store_scope(&wctx);
        const int fn = int(m.dispatch[slot] - m.thfs.data());
        const WasmCallResult wr = m.wasm->call(fn, m.thfs);
        out.used = units_used(wctx, budget);
        if (wr.trapped) {
            wctx.last_trap = wr.reason;
            wctx.last_error = wr.detail;
            out.trapped = true;
            out.loc = Loc{wr.line, wr.col};
            out.message = trap_message(wctx, phase);
            name_the_list(m, phase, wr.has_ops, wr.op0, wr.op1, wr.detail, out);
        } else {
            out.value = wr.value;
            if (wctx.pending_trap != TrapReason::None) {   // a native raised a pending trap and nothing checked it: the same backstop as the JIT's
                out.trapped = true;
                out.loc = Loc{0, 0};
                out.message = trap_message(wctx, phase);
            }
        }
        return out;
    }
#endif
#if defined(EMBER_CONSOLE_HAS_JIT)
    if (m.jit && m.jit->table[slot] && g_rt.depth >= m.jit_min_depth) {
        std::string why;
        if (jit_stack_fits(m.jit->max_stack_bytes, g_rt.depth, &why)) {
            ActiveCtxScope scope(&ectx);
            StoreContextScope store_scope(&ectx);
            trapped = jit_call(m.jit->table[slot], ectx, &out.value);
            out.used = units_used(ectx, budget);
            if (trapped) {
                out.trapped = true;
                out.loc = Loc{ectx.last_trap_loc.site.line, ectx.last_trap_loc.site.col};
                out.message = trap_message(ectx, phase);
                name_the_list(m, phase, ectx.last_trap_loc.known && ectx.last_trap_loc.operand_count == 2, ectx.last_trap_loc.operands[0],
                              ectx.last_trap_loc.operands[1], effective_trap_detail(ectx), out);
            } else if (ectx.pending_trap != TrapReason::None) {
                // Backstop: a native raised a pending trap and the call returned normally. Unreachable while the
                // modules are emitted with CodeGenCtx::native_budget_recheck (the check traps right after the
                // native); it keeps the contract when the recheck is off (tests) or a path escapes it.
                out.trapped = true;
                out.loc = ectx.last_trap_loc.known ? Loc{ectx.last_trap_loc.site.line, ectx.last_trap_loc.site.col} : Loc{0, 0};
                out.message = trap_message(ectx, phase);
            }
            return out;
        }
        // A host calling from another thread or from much deeper in the stack: this one call runs on the
        // interpreter (same slots, same globals; a call tree never mixes backends).
        ++g_jit_call_fallbacks;
        if (g_jit_call_fallback_reason.empty()) g_jit_call_fallback_reason = why;
        if (!m.stack_event_logged) {
            m.stack_event_logged = true;
            std::fprintf(stderr, "console: this call runs on the interpreter: %s\n", why.c_str());
        }
    }
#endif
    try {
        ActiveCtxScope scope(&ectx);
        StoreContextScope store_scope(&ectx);   // GA-SAFE-03: stores charge this call's quota
        const InterpHold hold(m.epoch);
        out.value = interpret_thin_i64_safe(*m.dispatch[slot], m.dispatch, m.ctx, &ectx, nullptr, 0, &trapped);
    } catch (const std::exception& e) {
        trapped = true;
        ectx.last_trap = TrapReason::BudgetExceeded;
        ectx.last_error = std::string("host exception: ") + e.what();
    }
    out.used = units_used(ectx, budget);
    if (trapped) {
        out.trapped = true;
        out.loc = interp_last_trap_loc();
        out.message = trap_message(ectx, phase);
        int64_t ia = 0, ib = 0;
        const bool has = interp_last_trap_ops(&ia, &ib);
        name_the_list(m, phase, has, ia, ib, effective_trap_detail(ectx), out);
    }
    return out;
}

void record_trap(const CallOutcome& o, int phase) {
    g_rt.status = kTrapped;
    g_rt.trap_phase = phase;
    g_rt.trap_line = int(o.loc.line);
    append_record(g_rt.diag, "trap", o.loc.line, o.loc.col, o.message);
}

// The CPU version of `shade`: one pixel of a shader is a call of its generated driver, with its own budget. The cart is not charged.
bool shader_driver_runner(int drv_slot, int64_t* value, int64_t* used) {
    if (!g_rt.mod) return false;
    const CallOutcome o = run_slot(*g_rt.mod, drv_slot, 200000, "shader");
    *value = o.value;
    *used = o.used;
    if (o.trapped) shade_note_stop(o.message, int(o.loc.line));
    return !o.trapped;
}

// @entry of a program that was just installed. 0, or -2 when it trapped or declined to start.
int run_entry() {
    Runtime& R = g_rt;
    Module& m = *R.mod;
    R.held = false;
    if (m.entry_slot < 0) return 0;
    CallOutcome o = run_slot(m, m.entry_slot, R.setup_budget, "@entry");
    R.last_setup_units = o.used;
    if (o.trapped) {
        R.entry_failed = true;
        record_trap(o, 1);
        return -2;
    }
    if (m.entry_returns_value && o.value <= 0) {
        R.entry_failed = true;
        R.status = kIdle;
        append_record(R.diag, "warn", m.entry_loc.line, m.entry_loc.col,
                      "@entry returned " + std::to_string((long long)o.value) +
                          ": the program declined to start");
        return -2;
    }
    return 0;
}

// Installs state after a successful compile (the "install" step of 2.13) and runs the entry or reload hook.
// `cold` selects the cold-start branch. Returns the ec_load result code.
int start_module(bool cold) {
    Runtime& R = g_rt;
    Module& m = *R.mod;
    ++R.build_id;
    R.trap_phase = 0;
    R.trap_line = 0;
    R.status = m.tick_slot >= 0 ? kRunning : kIdle;
    shade_install(m.shaders.list.empty() ? nullptr : &m.shaders, m.gb_store.empty() ? nullptr : m.gb_store.data(), &shader_driver_runner);
    R.max_tick_units = 0;
    R.last_tick_units = 0;
    R.flow_debt = 0;
    R.last_setup_units = 0;
    g_land_worst = 0;
    g_far_warned = false;
    vox::reg_set_newest(m.land_newest);
    if (cold) {
        device_reset(device().host_seed);
        R.entry_failed = false;
        R.held = g_hold_start;
        return R.held ? 0 : run_entry();
    }
    if (m.reload_slot >= 0) {
        CallOutcome o = run_slot(m, m.reload_slot, R.setup_budget, "@on_reload");
        R.last_setup_units = o.used;
        if (o.trapped) {
            record_trap(o, 2);
            return -2;
        }
    }
    return 1;
}

}  // namespace

// ------------------------------------------------------------------ lifecycle entry points
#if defined(EMBER_CART_IMAGES)
void wait_cart_image() {
#if defined(EMBER_LOAD_HAS_THREADS)
    if (g_rt.mod && g_rt.mod->image_job.joinable()) g_rt.mod->image_job.join();
#endif
}
void set_cart_image_store(CartImageStore* s) { wait_cart_image(); g_image_store = s; }
#endif

#if defined(EMBER_CART_IMAGES) && defined(__EMSCRIPTEN__)
// The images the web page keeps (docs/planning/plan_WEB_RUNTIME.md, 7). What the page gets begins with what it belongs to: the switches, a mark of the text and one of the
// bytes that follow. What it offers is right for the next load only, and is used when all of it fits. That program and image are of one build is the page's to see (it
// knows the build, this code does not); the marks are against a mix-up and against damage, not against malice: whoever can write into the page's store is the page.
namespace {
constexpr char kOfferMagic[8] = {'E', 'M', 'O', 'F', 'F', 'E', 'R', '1'};
uint64_t bytes_mark(const uint8_t* p, size_t n) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ n, v = 0;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) { std::memcpy(&v, p + i, 8); h = (h ^ v) * 0xFF51AFD7ED558CCDull; h ^= h >> 32; }
    v = 0;
    if (i < n) std::memcpy(&v, p + i, n - i);
    h = (h ^ v) * 0xC4CEB9FE1A85EC53ull;
    return h ^ (h >> 29);
}
std::vector<uint8_t> offer_head(const std::string& src, const std::string& switches) {
    std::vector<uint8_t> h(kOfferMagic, kOfferMagic + 8);
    for (const uint64_t v : {uint64_t(switches.size()), bytes_mark(reinterpret_cast<const uint8_t*>(src.data()), src.size())}) { const uint8_t* p = reinterpret_cast<const uint8_t*>(&v); h.insert(h.end(), p, p + 8); }
    h.insert(h.end(), switches.begin(), switches.end());
    return h;
}
struct OfferStore : CartImageStore {
    std::vector<uint8_t> offered;
    bool get(const std::string& src, const std::string& switches, std::vector<uint8_t>& out) override {
        const std::vector<uint8_t> h = offer_head(src, switches);
        const size_t at = h.size() + 8;
        if (offered.size() <= at || !std::equal(h.begin(), h.end(), offered.begin())) return false;
        uint64_t mark = 0;
        std::memcpy(&mark, &offered[h.size()], 8);
        if (mark != bytes_mark(&offered[at], offered.size() - at)) return false;
        out.assign(offered.begin() + std::ptrdiff_t(at), offered.end());
        return true;
    }
    void put(const std::string&, const std::string&, std::vector<uint8_t>&&) override {}
};
OfferStore g_offer;
}  // namespace
// The image of the running game while it is made, one function at a time. It goes with the module.
struct Module::ImageWork {
    ImageWriter w;
    size_t next = 0;
    std::vector<uint8_t> made;
    explicit ImageWork(const Module& m) : w(m.natives) { image_front(w, m, m.warn_text); w.fns_begin(); }
};
uint8_t* image_buffer(int n) {
    if (n <= 0 || n > 64 * 1024 * 1024) return nullptr;
    g_offer.offered.assign(size_t(n), 0);
    return g_offer.offered.data();
}
int image_step(int max_ms) {
    if (!g_rt.mod || g_rt.mod->from_image) return -1;
    Module& m = *g_rt.mod;
    const double end = emscripten_get_now() + max_ms;
    if (!m.image_work) { m.image_work = std::make_shared<Module::ImageWork>(m); if (emscripten_get_now() >= end) return 0; }
    Module::ImageWork& k = *m.image_work;
    if (!k.w.ok()) return -1;
    if (k.made.empty()) {
        while (k.next < m.thfs.size()) { k.w.fns_one(m.thfs[k.next++]); if (emscripten_get_now() >= end) return k.w.ok() ? 0 : -1; }
        k.w.fns_end();
        image_back(k.w, m);
        if (!k.w.ok()) return -1;
        const std::vector<uint8_t> body = k.w.finish();
        k.made = offer_head(m.src, image_switches());
        const uint64_t mark = bytes_mark(body.data(), body.size());
        k.made.insert(k.made.end(), reinterpret_cast<const uint8_t*>(&mark), reinterpret_cast<const uint8_t*>(&mark) + 8);
        k.made.insert(k.made.end(), body.begin(), body.end());
    }
    return int(k.made.size());
}
const uint8_t* image_made() { return g_rt.mod && g_rt.mod->image_work ? g_rt.mod->image_work->made.data() : nullptr; }
void image_drop() { if (g_rt.mod) g_rt.mod->image_work.reset(); }
bool image_used() { return g_rt.mod && g_rt.mod->from_image; }
struct OfferScope {   // what was offered is for one load, however it ends
    OfferScope() { g_image_store = g_offer.offered.empty() ? nullptr : &g_offer; }
    ~OfferScope() { g_image_store = nullptr; std::vector<uint8_t>().swap(g_offer.offered); }
};
#endif

int runtime_load_bad_length() {
    Runtime& R = g_rt;
    R.diag.clear();
    device_clear_audio();
    append_record(R.diag, "load", 0, 0, "bad source length");
    R.last_rc = -1;
    return -1;
}

int runtime_load(const char* src, size_t len, int flags) {
    Runtime& R = g_rt;
    R.diag.clear();
    device_clear_audio();
    R.kept = R.added = R.reset_n = 0;
    DiagSink sink;
    std::unique_ptr<Module> nm;
#if defined(EMBER_CART_IMAGES) && defined(__EMSCRIPTEN__)
    const OfferScope offer;
#endif
    if (len > size_t(kMaxSourceBytes)) {
        sink.add("load", 0, 0,
                 "source too large (" + std::to_string(len) + " bytes, max " + std::to_string(kMaxSourceBytes) + ")");
    } else if (const int need = parse_cart_header_meta(src ? src : "", src ? len : 0).min_runtime_version; need > kRuntimeVersion) {
        // a game that asks for a newer console than this one: said plainly, before anything is compiled (its natives may be unknown here)
        auto ver = [](int v) { return std::to_string(v / 10000) + "." + std::to_string(v / 100 % 100) + "." + std::to_string(v % 100); };
        sink.add("load", 1, 1, "this game needs Ember Pocket " + ver(need) + " or newer; this console is " + std::string(kRuntimeVersionStr) + ". Update the console to play it.");
    } else {
        nm = compile(std::string(src ? src : "", src ? len : 0), sink, /*want_jit=*/true);
    }
    sink.finish();
    R.diag = sink.text;
    if (!nm || sink.failed()) {
        R.last_rc = -1;
        return -1;   // the old program, its state and status are untouched
    }
    const bool cold = (flags & 1) != 0 || !R.mod || R.entry_failed || R.held;
    if (!cold) {
        const MigrateStats st = migrate(*R.mod, *nm, R.diag);
        R.kept = st.kept;
        R.added = st.added;
        R.reset_n = st.reset;
    }
    R.mod = std::move(nm);   // the old module is destroyed after migration
    if (!cold) device_music_hot_swap(src, len);   // the ring and the ghost rule, before @on_reload
    if (!cold) device_palette_hot_swap(src, len); // the console palette returns when the source no longer sets colours
    const int rc = start_module(cold);
    R.last_rc = rc;
    return rc;
}

void runtime_hold_start(bool on) { g_hold_start = on; }

int runtime_begin() {
    Runtime& R = g_rt;
    if (!R.held || !R.mod) return 0;
    device_clear_audio();
    return R.last_rc = run_entry();
}

bool runtime_validate_source(const char* src, size_t len) {
    if (!src || len == 0 || len > size_t(kMaxSourceBytes)) return false;
    DiagSink sink;
    std::unique_ptr<Module> nm = compile(std::string(src, len), sink, /*want_jit=*/false);   // never emits code
    sink.finish();
    return nm && !sink.failed();
}

int runtime_reset() {
    Runtime& R = g_rt;
    R.diag.clear();
    device_clear_audio();
    R.kept = R.added = R.reset_n = 0;
    if (!R.mod) {
        append_record(R.diag, "load", 0, 0, "nothing to reset");
        R.last_rc = 2;
        return 2;
    }
    Module& m = *R.mod;
    if (m.initial_image.size() == m.gb_store.size() && !m.gb_store.empty())
        std::memcpy(m.gb_store.data(), m.initial_image.data(), m.gb_store.size());
    R.diag = m.warn_text;
    const int rc = start_module(true);
    R.last_rc = rc;
    return rc;
}

// ------------------------------------------------------------------ the land of an endless block world
namespace {
constexpr int64_t kLandPieceBudget = 3000000;   // one piece at most: a rule that needs more is stopped and the piece stays empty
bool land_rule(void* ctx, int64_t x0, int64_t z0, int64_t* units) {
    Module& m = *static_cast<Module*>(ctx);
    const CallOutcome o = run_slot(m, m.land_slot, kLandPieceBudget, "@land");
    *units = o.used;
    const std::string at = "(" + std::to_string(x0) + ", " + std::to_string(z0) + ")";
    if (o.trapped) {
        device_log_text("land: the rule failed for the piece at " + at + " after " + std::to_string(o.used) + " units, the piece is empty: " + o.message);
        return false;
    }
    if (o.used > vox::kLandSlow && o.used > g_land_worst + g_land_worst / 4) {
        g_land_worst = o.used;
        device_log_text("land: the rule is too slow: the piece at " + at + " cost " + std::to_string(o.used) + " units (a piece should cost under " +
                        std::to_string(vox::kLandSlow) + "; the game falls behind while the land is made)");
    }
    if (vox::land_strays() > 0)
        device_log_text("land: the rule wrote outside its piece at " + at + "; those cells were dropped (a rule writes only the piece it is given)");
    return true;
}

// @wake: the things whose pieces are ready wake, at most 256 a tick (the rest wait, hidden, and vox_ready says 0 until they are done).
// The calls of one tick share a budget as the land rule's pieces do: a cheap function (a plant that grows by the ticks it slept) wakes 256 things in a tick, a costly one
// fewer, so the work a cart gets outside its tick stays small whatever it writes. One call always runs.
constexpr int kWakesTick = 256;
constexpr int64_t kWakeBudget = 200000;       // one call at most
constexpr int64_t kWakeTickBudget = 300000;   // the calls of one tick together: no further call starts once this is spent
constexpr int64_t kWakeCallCost = 100;        // the console's own work for one call
void wake_things(Module& m) {
    if (m.wake_slot < 0) return;
    int64_t id = 0, kind = 0, slept = 0, spent = 0;
    for (int n = 0; n < kWakesTick && spent < kWakeTickBudget && vox::wake_take(&id, &kind, &slept); ++n) {
        wake_current_set(id, kind, slept);
        const CallOutcome o = run_slot(m, m.wake_slot, kWakeBudget, "@wake");
        spent += o.used + kWakeCallCost;
        if (o.trapped) {
            device_log_text("wake: the @wake function '" + m.wake_name + "' failed for the thing " + std::to_string(id) + " (kind " + std::to_string(kind) + ", slept " + std::to_string(slept) + " ticks) after " + std::to_string(o.used) + " units: " + o.message);
            continue;   // the thing stays as it was, awake and unchanged
        }
        vox::wake_done(id);
    }
}

void land_tick(Module& m) {
    if (!vox::state().endless) return;
    vox::reg_tick();   // the regions: loads, saves
    if (const char* msg = vox::reg_take_message()) device_log_text(msg);
    int made = 0;
    vox::wake_set_active(m.wake_slot >= 0);
    vox::land_step(vox::kLandTickBudget, m.land_slot >= 0 ? &land_rule : nullptr, &m, &made);
    wake_things(m);
}

// the far map (console_vox_far.hpp): one cell of the author's @far function; its answer is far(height, block)
constexpr int64_t kFarCellBudget = 200000;   // one cell at most: a rule that needs more is stopped and the cell stays empty (the log says so once)
bool far_rule(void* ctx, int64_t x, int64_t z, int64_t* units, int64_t* out) {
    Module& m = *static_cast<Module*>(ctx);
    const CallOutcome o = run_slot(m, m.far_slot, kFarCellBudget, "@far");
    *units = o.used;
    if (o.trapped) {
        if (!g_far_warned) {
            g_far_warned = true;
            device_log_text("far: the rule failed for the block (" + std::to_string(x) + ", " + std::to_string(z) + ") after " + std::to_string(o.used) + " units, the cell stays empty: " + o.message);
        }
        return false;
    }
    *out = o.value;
    return true;
}
void far_tick(Module& m) {
    if (m.far_slot < 0 || !vox::state().endless) return;
    vox::far_set_active(true);
    const bool hurry = vox::far_ok_cells() < 24;   // the first rings: the horizon is wanted soon (twice the budget; four times made a tick of 7 ms on the interpreter at a start and after a long jump)
    vox::far_step(hurry ? vox::kFarTickBudget * 2 : vox::kFarTickBudget, &far_rule, &m);
}
}  // namespace

int runtime_tick(int buttons, const int axes[4]) {
    Runtime& R = g_rt;
    device_clear_audio();
    if (!R.mod) return 2;
    if (R.held && runtime_begin() != 0) return R.status == kTrapped ? 1 : 2;   // (a host that forgot to: the game starts before its first tick)
    if (R.status == kTrapped) return 1;
    if (R.status == kIdle || R.mod->tick_slot < 0) return 2;
    device_begin_tick(uint32_t(buttons), axes);
#if defined(EMBER_CONSOLE_HAS_WASM)
    ++R.mod->ticks_run;
#endif
    // the running liquids' work of the tick before, beyond what is free, is taken from this tick's budget (at most a tenth of it): a cart that makes it dear pays for it
    const int64_t pay = std::min<int64_t>(R.flow_debt, R.tick_budget / 10);
    R.flow_debt = 0;
    CallOutcome o = run_slot(*R.mod, R.mod->tick_slot, R.tick_budget - pay, "@on_tick");
    R.last_tick_units = o.used;
    R.max_tick_units = std::max(R.max_tick_units, o.used);
    if (o.trapped) {
        record_trap(o, 3);
        return 1;   // a trapped tick runs no sequencer step
    }
    device_music_tick();
    shade_compact();   // calls whose pixels no longer show are dropped
    shade_end_tick();  // a cart that reads before() has this picture kept for the next tick
    land_tick(*R.mod);   // the pieces of an endless block world that the camera has come near
    far_tick(*R.mod);    // the far map of an endless block world (the horizon)
    const int64_t fu = vox::flow_tick();    // the liquids that run (nothing until a cart calls vox_flow): its units are shown with the tick's, and what is over the free part is paid in the next one
    R.flow_debt = fu > vox::kFlowFreeUnits ? fu - vox::kFlowFreeUnits : 0;
    R.last_tick_units += fu > 1 ? fu : 0;
    R.max_tick_units = std::max(R.max_tick_units, R.last_tick_units);
    return 0;
}

int runtime_resume() {
    Runtime& R = g_rt;
    if (R.status == kTrapped && (R.trap_phase == 2 || R.trap_phase == 3) && R.mod) {
        // drop the trap records
        std::string keep;
        size_t i = 0;
        while (i < R.diag.size()) {
            size_t e = R.diag.find('\n', i);
            if (e == std::string::npos) e = R.diag.size() - 1;
            if (R.diag.compare(i, 5, "trap\t") != 0) keep.append(R.diag, i, e - i + 1);
            i = e + 1;
        }
        R.diag = keep;
        R.trap_phase = 0;
        R.trap_line = 0;
        R.status = R.mod->tick_slot >= 0 ? kRunning : kIdle;
    }
    return R.status;
}

void runtime_set_limits(int tick_budget, int setup_budget, int max_depth) {
    if (tick_budget > 0) g_rt.tick_budget = tick_budget;
    if (setup_budget > 0) g_rt.setup_budget = setup_budget;
    if (max_depth > 0) g_rt.depth = std::min(max_depth, 1024);
}

const std::string& runtime_diag() { return g_rt.diag; }

void runtime_set_backend(int backend) {
    // 0 auto (JIT with whole-module fallback), 1 interpreter; anything else is ignored. The web has no JIT: its
    // modules are built without one and every module there is on the interpreter.
    if (backend == 0 || backend == 1) g_backend_pref = backend;
}
void runtime_set_codegen_level(int level) {
    if (level >= kCodegenLevelPlain && level <= kCodegenLevelLean) {
        g_codegen_spec = std::to_string(level);
        g_codegen_spec_set = true;
    }
}
bool runtime_set_codegen_spec(const char* spec, std::string* err) {
    if (!spec || !valid_codegen_spec(spec, err)) {
        if (!spec && err) *err = "no spec";
        return false;
    }
    g_codegen_spec = spec;
    g_codegen_spec_set = true;
    return true;
}
const char* runtime_backend_reason() { return g_rt.mod ? g_rt.mod->backend_reason.c_str() : ""; }

#if defined(EMBER_CONSOLE_HAS_WASM)
namespace {
constexpr int64_t kWasmSettleTicks = 30;   // plan_WASM_BACKEND.md 12.8: typing in the IDE must not compile every edit

void wasm_refuse(Module& m, const std::string& why) {
    m.wstate = Module::kWRefused;
    m.wasm.reset();
    m.backend_reason = why;
    std::fprintf(stderr, "console: WebAssembly backend not used, running on the interpreter: %s\n", why.c_str());
}
}  // namespace

// One slice of the background build (docs: ec_wasm_step). Returns 0 nothing to do (the interpreter is asked for, no cart, or no
// @on_tick), 1 working, 2 compiled and in use, 3 refused (ec_backend_reason says why). max_ms < 0 builds to the end at once: tests.
int runtime_wasm_step(int max_ms) {
    Runtime& R = g_rt;
    if (!R.mod || g_backend_pref != 0) return 0;
    Module& m = *R.mod;
    if (m.wstate == Module::kWRefused) return 3;
    if (m.tick_slot < 0) return 0;
    const bool sync = max_ms < 0;
    const double t0 = emscripten_get_now();
    if (m.wstate == Module::kWNone) {
        if (!sync && m.ticks_run < kWasmSettleTicks) { m.backend_reason = "WebAssembly: waiting for the cart to settle"; return 1; }
        if (!m.wasm) m.wasm = std::make_unique<WasmCart>();
        std::string why;
        const int made = m.wasm->emit(m.thfs, m.ctx, sync, sync ? -1.0 : std::max(0.2, double(max_ms)), why);
        if (made < 0) { wasm_refuse(m, why); return 3; }
        if (made == 0) { m.backend_reason = "WebAssembly: compiling"; return 1; }
        m.wstate = Module::kWCompiling;
        m.backend_reason = "WebAssembly: compiling";
        if (!sync) return 1;
    }
    if (m.wstate == Module::kWCompiling) {
        std::string why;
        const int st = m.wasm->poll(why);
        if (st < 0) { wasm_refuse(m, why); return 3; }
        if (st == 0) return 1;
        if (!m.wasm->instantiate(m.thfs, m.natives, why)) { wasm_refuse(m, why); return 3; }
        m.wstate = Module::kWWarming;
        m.backend_reason = "WebAssembly: warming up";
    }
    if (m.wstate == Module::kWWarming) {
        const double left = sync ? -1.0 : std::max(0.2, double(max_ms) - (emscripten_get_now() - t0));
        if (!m.wasm->warm(left)) return 1;
        if (R.status == kTrapped) return 1;   // a trapped cart is not switched until it is resumed
        m.wstate = Module::kWReady;
        m.backend_reason.clear();
    }
    return m.wstate == Module::kWReady ? 2 : 1;
}

int runtime_wasm_stat(int which) {
    const Runtime& R = g_rt;
    if (which == 7) return wasm_live_carts();
    if (!R.mod || !R.mod->wasm) return which == 0 ? int(R.mod ? R.mod->wstate : 0) : 0;
    const Module& m = *R.mod;
    switch (which) {
        case 0: return int(m.wstate == Module::kWNone ? Module::kWCompiling : m.wstate);   // (the module is being made, piece by piece)
        case 1: return int(m.wasm->module_bytes());
        case 2: return int(m.wasm->emit_ms() * 1000.0);
        case 3: return int(m.wasm->compile_ms() * 1000.0);
        case 4: return m.wasm->depth_elided() ? 1 : 0;
        case 5: return m.wasm->min_call_depth();
        case 6: return int(m.thfs.size());
        default: return 0;
    }
}
#else
int runtime_wasm_step(int) { return 0; }
int runtime_wasm_stat(int) { return 0; }
#endif

// What the WebAssembly emitter (imported-memory mode, plan_WASM_BACKEND.md 12) makes of the loaded cart: one line, COMPILED with the
// sizes or REFUSED with every reason. Addresses are placeholders: the report says whether the cart compiles, the module is not run.
// With out_path the module's bytes are written there, so a test can have the browser's engine validate them.
#if !defined(__EMSCRIPTEN__)
const std::string& runtime_wasm_check(const char* out_path) {
    static std::string report;
    report.clear();
    if (!g_rt.mod) { report = "REFUSED no cart is loaded\n"; return report; }
    const Module& m = *g_rt.mod;
    std::vector<const ThinFunction*> fp;
    for (const ThinFunction& f : m.thfs) fp.push_back(&f);
    WasmEmitOptions o;
    o.memory = WasmEmitOptions::Memory::Imported;
    o.budget_addr = 64; o.trap_addr = 128; o.depth_limit_addr = 96;
    o.stack_base = 4096; o.stack_size = 4u << 20;
    const WasmEmitResult r = emit_wasm_module(fp, m.ctx, o);
    if (!r.ok()) {
        report = "REFUSED " + std::to_string(r.refusals.size()) + "\n";
        for (size_t i = 0; i < r.refusals.size(); ++i) report += "  " + (i < r.refused_ops.size() ? r.refused_ops[i] : std::string("?")) + " :: " + r.refusals[i] + "\n";
        return report;
    }
    report = "COMPILED functions=" + std::to_string(fp.size()) + " bytes=" + std::to_string(r.bytes.size()) + " imports=" + std::to_string(r.native_imports.size()) +
             " depth_elided=" + (r.depth_elided ? "1" : "0") + " min_call_depth=" + std::to_string(r.min_call_depth) + " literal_copies=" + std::to_string(r.literal_copies) +
             " max_frame=" + std::to_string(r.max_frame) + "\n";
    if (out_path && *out_path) {
        if (FILE* f = std::fopen(out_path, "wb")) { std::fwrite(r.bytes.data(), 1, r.bytes.size(), f); std::fclose(f); }
        else report += "cannot write " + std::string(out_path) + "\n";
    }
    return report;
}
#else
const std::string& runtime_wasm_check(const char*) { static const std::string r = "REFUSED the web module has no emitter yet\n"; return r; }
#endif

int runtime_stat(int which) {
    const Runtime& R = g_rt;
    auto sat = [](int64_t v) { return int(v > INT_MAX ? INT_MAX : (v < INT_MIN ? INT_MIN : v)); };
    switch (which) {
        case 0: return int(device().frame_no & 0x7fffffff);
        case 1: return sat(R.last_tick_units);
        case 2: return sat(R.max_tick_units);
        case 3: {
            uint32_t h = 2166136261u;
            for (int i = 0; i < kFbBytes; ++i) { h ^= device().fb[i]; h *= 16777619u; }
            return int(h & 0x7fffffffu);
        }
        case 4: return R.status;
        case 5: return sat(R.tick_budget);
        case 6: return R.last_rc;
        case 7: return R.kept;
        case 8: return R.added;
        case 9: return R.reset_n;
        case 10: return R.build_id;
        case 11: return R.status == kTrapped ? R.trap_line : 0;
        case 12: return R.status == kTrapped ? R.trap_phase : 0;
        case 13: return sat(R.last_setup_units);
        case 14: return R.mod ? sat(R.mod->code_ops) : 0;
        case 15: return R.mod ? sat(R.mod->literal_bytes) : 0;
        case 18: {   // microseconds spent in vox_draw since the last read (read and clear): the picture's cost apart from the tick
            const int64_t v = device().draw_us;
            device().draw_us = 0;
            return sat(v);
        }
        case 19:   // the code generation level the current module's JIT code was made at: 0, 1, 2, or 3 for a list of option words; 0 on the interpreter
#if defined(EMBER_CONSOLE_HAS_JIT)
            return R.mod && R.mod->jit ? R.mod->jit_level : 0;
#else
            return 0;
#endif
        case 17: return int(vox::world_hash());   // the block world: FNV-1a over its size and cells, 0 without one
        case 16:   // the backend of the current module: 0 interpreter, 1 JIT x86-64, 2 JIT AArch64
#if defined(EMBER_CONSOLE_HAS_JIT)
            return R.mod && R.mod->jit ? jit_backend_id() : 0;
#elif defined(EMBER_CONSOLE_HAS_WASM)
            return R.mod && R.mod->wstate == Module::kWReady && g_backend_pref == 0 ? wasm_backend_id() : 0;
#else
            return 0;
#endif
        default: return 0;
    }
}

// ------------------------------------------------------------------ test helpers
namespace debug {
std::string jit_code_map() {
    std::string out;
#if defined(EMBER_CONSOLE_HAS_JIT)
    if (g_rt.mod && g_rt.mod->jit)
        for (const CompiledFn& f : g_rt.mod->jit->fns) {
            char line[64];
            std::snprintf(line, sizeof line, "%llx %zu ", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(f.entry)),
                          f.bytes.size() + f.rodata.size());
            out += line;
            out += f.name;
            out += '\n';
        }
#endif
    return out;
}
std::string jit_emit_digest(int arch, const char* spec) {
#if defined(EMBER_CONSOLE_HAS_JIT)
    if (!g_rt.mod || (arch != 1 && arch != 2)) return "";
    const Module& m = *g_rt.mod;
    CodeGenCtx c = m.ctx;
    int level = 0;
    std::string err;
    if (!apply_codegen_spec(c, spec && *spec ? spec : "0", &level, &err)) return "error: " + err + "\n";
    // Every address the emitters bake in, made fixed (the fixup cells are zeroed below).
    c.dispatch_base = 0x00007f1000100000LL;
    c.globals_base = 0x00007f1000200000LL;
    c.registry_base = 0x00007f1000300000LL;
    c.trap_stub = reinterpret_cast<void*>(0x00007f1000400010ULL);
    c.fn_allowlist_base = 0x00007f1000500000LL;
    if (c.fn_layouts) c.fn_layout_base = 0x00007f1000600000LL;
    c.module_handle_records_base = 0;
    c.native_budget_recheck = true;
    c.debug_trap_locs = true;
    c.target_arch = TargetArch::X64_SysV;
    c.stable_host_addresses = true;
    (void)apply_nodepth(m, c);
    uint64_t total = 14695981039346656037ULL;
    size_t bytes = 0, fns = 0;
    std::string lines;
    auto mix = [](uint64_t h, const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ULL; }
        return h;
    };
    std::vector<size_t> slots;
    for (size_t slot = 0; slot < m.dispatch.size(); ++slot)
        if (m.dispatch[slot]) slots.push_back(slot);
    std::vector<CompiledFn> made;
    if (emit_functions(m.dispatch, slots, c, arch, load_threads(), made, err) != slots.size()) return "error: " + err + "\n";
    for (size_t k = 0; k < slots.size(); ++k) {
        CompiledFn& cf = made[k];
        for (const AbsFixup& f : cf.abs_fixups)
            if (size_t(f.code_offset) + 8 <= cf.bytes.size()) std::memset(&cf.bytes[f.code_offset], 0, 8);
        for (const CompiledNativeBinding& f : cf.native_fixups)
            if (size_t(f.code_offset) + 8 <= cf.bytes.size()) std::memset(&cf.bytes[f.code_offset], 0, 8);
        uint64_t h = 14695981039346656037ULL;
        h = mix(h, cf.name.data(), cf.name.size());
        h = mix(h, cf.bytes.data(), cf.bytes.size());
        h = mix(h, cf.rodata.data(), cf.rodata.size());
        total = mix(total, &h, sizeof h);
        bytes += cf.bytes.size() + cf.rodata.size();
        ++fns;
        char line[64];
        std::snprintf(line, sizeof line, " %zu %016llx\n", cf.bytes.size() + cf.rodata.size(), static_cast<unsigned long long>(h));
        lines += "fn " + cf.name + line;
    }
    lt_report("digest");
    char head[96];
    std::snprintf(head, sizeof head, "fns=%zu bytes=%zu hash=%016llx\n", fns, bytes, static_cast<unsigned long long>(total));
    return head + lines;
#else
    (void)arch; (void)spec;
    return "";
#endif
}
std::string lowered_digest(const std::vector<uint8_t>* shift) {
    if (!g_rt.mod) return "";
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ULL; }
    };
    auto num = [&](int64_t v) { mix(&v, sizeof v); };
    size_t fns = 0, instrs = 0;
    for (const ThinFunction* f : g_rt.mod->dispatch) {
        if (!f) continue;
        ++fns;
        ThinFunction moved;   // the places are in the printed form, too, so they are moved before it is made
        if (shift) {
            moved = *f;
            auto move = [&](auto& loc) { if (loc.line >= 1 && loc.line <= shift->size()) loc.col += (*shift)[loc.line - 1]; };
            for (ThinBlock& b : moved.blocks) {
                for (ThinInstr& in : b.instrs) move(in.loc);
                move(b.term.loc);
            }
            f = &moved;
        }
        const std::string text = dump(*f);
        mix(text.data(), text.size());
        mix(f->rodata.data(), f->rodata.size());
        num(f->slot); num(f->frame.frame_size); num(f->frame.next_local_off); num(f->frame.spill_base); num(int64_t(f->frame.agg_exts.size()));
        for (const auto& e : f->frame.agg_exts) { num(e.off); num(e.size); }
        for (const ThinBlock& b : f->blocks) {
            instrs += b.instrs.size();
            for (const ThinInstr& in : b.instrs) {
                num(int64_t(in.op)); num(in.dst); num(in.src1); num(in.src2); num(in.imm.i); mix(&in.imm.f, sizeof in.imm.f);
                num(in.meta.frame_off); num(in.meta.width); num(in.meta.len); num(in.meta.slot); num(in.meta.field_off); num(in.meta.addend);
                num(in.meta.trap_reason); num(in.meta.cmp); num(in.loc.line); num(in.loc.col); num(in.tc_scope);
                mix(in.meta.native_name.data(), in.meta.native_name.size());
                if (!in.args.empty()) mix(in.args.data(), in.args.size() * sizeof in.args[0]);
                if (!in.arg_frame_offs.empty()) mix(in.arg_frame_offs.data(), in.arg_frame_offs.size() * sizeof in.arg_frame_offs[0]);
            }
            num(int64_t(b.term.kind)); num(b.term.cond); num(b.term.target); num(b.term.false_target); num(b.term.ret); num(b.term.loc.line);
            const std::string& t = trap_text_of(b.term.trap_text);
            mix(t.data(), t.size());
        }
    }
    char line[96];
    std::snprintf(line, sizeof line, "fns=%zu instrs=%zu hash=%016llx", fns, instrs, static_cast<unsigned long long>(h));
    return line;
}
bool loaded_from_image() { return g_rt.mod && g_rt.mod->from_image; }
#if defined(EMBER_CART_IMAGES)
bool cart_image(std::vector<uint8_t>* out, std::string* why) { return g_rt.mod && module_to_image(*g_rt.mod, g_rt.mod->warn_text, out, why); }
bool image_readable(const std::string& src, const std::vector<uint8_t>& bytes) {
    DiagSink d;
    std::unique_ptr<Module> m;
    try { m = module_from_image(src, bytes, d); } catch (...) {}
    g_globals_for_codegen = nullptr;
    return m != nullptr && !jit_missing(*m);
}
#endif
void set_load_threads(int n) { g_load_threads = std::clamp(n, 0, kMaxLoadThreads); }
int load_threads_used() { return ember::console::load_threads(); }
int jit_live_ranges() {
#if defined(EMBER_CONSOLE_HAS_JIT)
    return int(debug_locs_count());
#else
    return 0;
#endif
}
int jit_module_functions() {
#if defined(EMBER_CONSOLE_HAS_JIT)
    return g_rt.mod && g_rt.mod->jit ? int(g_rt.mod->jit->fns.size()) : 0;
#else
    return 0;
#endif
}
void set_jit_layout_check(bool on) { g_layout_check = on; }
std::vector<std::string> interp_canonical(int* functions) {
    std::vector<std::string> out;
    if (functions) *functions = g_rt.mod ? int(g_rt.mod->thfs.size()) : 0;
    if (g_rt.mod)
        for (const ThinFunction& f : g_rt.mod->thfs) {
            const std::string why = interp_canonical_reason(f, g_rt.mod->ctx.use_gc_env);
            if (!why.empty()) out.push_back(f.name + ": " + why);
        }
    return out;
}
int function_slot(const char* name) {
    if (!g_rt.mod || !name) return -1;
    const auto it = g_rt.mod->slots.find(name);
    return it == g_rt.mod->slots.end() ? -1 : it->second;
}
bool write_global_i64(const char* qualified_name, int64_t value) {
    Runtime& R = g_rt;
    if (!R.mod || !qualified_name) return false;
    Module& m = *R.mod;
    const std::string key = qualified_name;
    const auto o = m.gb.offsets.find(key);
    const auto s = m.gb.sizes.find(key);
    if (o == m.gb.offsets.end() || s == m.gb.sizes.end() || s->second != 8 || size_t(o->second) + 8 > m.gb_store.size()) return false;
    std::memcpy(m.gb_store.data() + o->second, &value, 8);
    return true;
}
bool read_global_i64(const char* qualified_name, int64_t* out) {
    const Runtime& R = g_rt;
    if (!R.mod || !qualified_name || !out) return false;
    const Module& m = *R.mod;
    const std::string key = qualified_name;
    const auto o = m.gb.offsets.find(key);
    const auto s = m.gb.sizes.find(key);
    const auto t = m.gb.types.find(key);
    if (o == m.gb.offsets.end() || s == m.gb.sizes.end() || t == m.gb.types.end() || !t->second) return false;
    const Type* ty = t->second;
    if (ty->is_slice || ty->is_lambda || ty->array_len > 0 || !ty->struct_name.empty() || ty->is_float()) return false;
    if (!(ty->is_int() || ty->is_bool())) return false;
    const uint32_t sz = s->second;
    if (sz == 0 || sz > 8 || size_t(o->second) + sz > m.gb_store.size()) return false;
    uint64_t v = 0;
    std::memcpy(&v, m.gb_store.data() + o->second, sz);   // little-endian host (arm64, x86-64, wasm)
    if (ty->is_bool()) { *out = (v & 0xff) ? 1 : 0; return true; }
    if (!ty->is_uint() && sz < 8) {
        const uint64_t sign = uint64_t(1) << (sz * 8 - 1);
        if (v & sign) v |= ~((sign << 1) - 1);
    }
    *out = int64_t(v);
    return true;
}
bool read_global_field_i64(const char* qualified_name, int64_t off, int64_t* out) {
    const Runtime& R = g_rt;
    if (!R.mod || !qualified_name || !out || off < 0) return false;
    const Module& m = *R.mod;
    const std::string key = qualified_name;
    const auto o = m.gb.offsets.find(key);
    const auto s = m.gb.sizes.find(key);
    if (o == m.gb.offsets.end() || s == m.gb.sizes.end()) return false;
    if (uint64_t(off) + 8 > s->second || size_t(o->second) + size_t(off) + 8 > m.gb_store.size()) return false;
    std::memcpy(out, m.gb_store.data() + o->second + off, 8);
    return true;
}
// One scalar as text for --watch and ec_watch: integers and enums as decimals, a bool as 0 or 1, a float as %g. False for anything that is
// not one number (a slice, a lambda, a struct, an array).
static bool watch_scalar_text(const Module& m, const Type* et, const uint8_t* p, std::string* s) {
    if (!et || !p || et->is_slice || et->is_lambda || et->array_len > 0 || !et->struct_name.empty()) return false;
    if (et->is_float()) {
        char b[32];
        if (et->prim == Prim::F32) {
            float f = 0; std::memcpy(&f, p, 4);
            std::snprintf(b, sizeof b, "%g", numconv::one_nan(f));   // "nan" on every machine, never "-nan"
        } else if (et->prim == Prim::F64) {
            double d = 0; std::memcpy(&d, p, 8);
            std::snprintf(b, sizeof b, "%g", numconv::one_nan(d));
        } else return false;
        *s = b;
        return true;
    }
    if (!(et->is_int() || et->is_bool() || !et->enum_name.empty())) return false;
    const size_t sz = size_t(global_value_bytes(et, &m.layouts));
    if (sz == 0 || sz > 8) return false;
    uint64_t x = 0;
    std::memcpy(&x, p, sz);
    if (et->is_bool()) { *s = (x & 0xff) ? "1" : "0"; return true; }
    if (!et->is_uint() && sz < 8 && (x & (uint64_t(1) << (sz * 8 - 1)))) x |= ~((uint64_t(1) << (sz * 8)) - 1);
    *s = et->is_uint() ? std::to_string(x) : std::to_string(int64_t(x));
    return true;
}
// Fields of structs for ec_watch: `rest` is what follows the name of a global or an element of a list: `.x`, `[2].pos.y`, `.cells[3]`. `p` is where
// the value of type `ty` lies and `avail` how many bytes of storage are left from there. Ends in one number (as watch_scalar_text) or in a whole fixed
// array of numbers; a struct itself is not printed. False when a field or an index does not exist or lies outside the storage.
static bool watch_walk(const Module& m, const Type* ty, const uint8_t* p, uint64_t avail, const std::string& rest, std::string* out, int depth = 0) {
    if (!ty || !p || depth > 16 || ty->is_slice || ty->is_lambda) return false;
    const uint64_t size = uint64_t(global_value_bytes(ty, &m.layouts));
    if (size == 0 || size > avail) return false;
    if (rest.empty()) {
        if (ty->array_len > 0) {
            if (!ty->elem) return false;
            const uint64_t esz = uint64_t(global_value_bytes(ty->elem.get(), &m.layouts));
            const uint64_t n = uint64_t(ty->array_len);
            if (esz == 0 || n * esz > size) return false;
            std::string r = std::to_string(n) + "[";
            for (uint64_t i = 0; i < n && i < 8; ++i) {
                std::string b;
                if (!watch_scalar_text(m, ty->elem.get(), p + i * esz, &b)) return false;
                r += (i ? "," : "") + b;
            }
            *out = r + (n > 8 ? "..]" : "]");
            return true;
        }
        return watch_scalar_text(m, ty, p, out);
    }
    if (rest[0] == '[') {
        const size_t close = rest.find(']');
        if (ty->array_len <= 0 || !ty->elem || close == std::string::npos || close < 2) return false;
        char* end = nullptr;
        const std::string sub = rest.substr(1, close - 1);
        const long long i = std::strtoll(sub.c_str(), &end, 10);
        if (!end || *end || i < 0 || i >= ty->array_len) return false;
        const uint64_t esz = uint64_t(global_value_bytes(ty->elem.get(), &m.layouts));
        if (esz == 0 || (uint64_t(i) + 1) * esz > size) return false;
        return watch_walk(m, ty->elem.get(), p + uint64_t(i) * esz, esz, rest.substr(close + 1), out, depth + 1);
    }
    if (rest[0] == '.') {
        if (ty->array_len > 0 || ty->struct_name.empty()) return false;
        size_t e = 1;
        while (e < rest.size() && rest[e] != '.' && rest[e] != '[') ++e;
        if (e == 1) return false;
        const auto st = m.layouts.find(ty->struct_name);
        if (st == m.layouts.end() || st->second.is_payload_enum) return false;
        const auto f = st->second.fields.find(rest.substr(1, e - 1));
        if (f == st->second.fields.end() || !f->second.ty || f->second.offset < 0 || uint64_t(f->second.offset) >= size) return false;
        return watch_walk(m, f->second.ty, p + f->second.offset, size - uint64_t(f->second.offset), rest.substr(e), out, depth + 1);
    }
    return false;
}
// The value of a list or map global for --watch (plan_MAP_STRING_KEYS.md section 4): `nums` = `5[0,11,22,33,44]` (the first 8, then `..`),
// `nums[2]` = `22` (`none` out of range), a map `stock` = `3{0:0,7:1,14:2}` (text keys in quotes), `stock[7]`, `ages[Romi]` = the value by
// its key (`none` when it is not there). A list of structs prints its length only. A bounded list (`T[..N]`) prints like a growable one.
// No blanks inside a value. False: not a list or map.
bool watch_value(const char* name, std::string* out) {
    const Runtime& R = g_rt;
    if (!R.mod || !name || !out) return false;
    const Module& m = *R.mod;
    std::string base = name, sub;
    bool indexed = false;
    const size_t lb = base.find('[');
    std::string tail;   // `boats[2].x`: what follows the element (fields of a struct)
    if (lb != std::string::npos) {
        const size_t rb = base.find(']', lb);
        if (rb == std::string::npos || rb < lb + 2) return false;
        sub = base.substr(lb + 1, rb - lb - 1);
        tail = base.substr(rb + 1);
        if (!tail.empty() && tail[0] != '.' && tail[0] != '[') return false;
        base.resize(lb);
        indexed = true;
    } else if (base.find('.') != std::string::npos) return false;
    const auto t = m.gb.types.find(base);
    const auto o = m.gb.offsets.find(base);
    if (t == m.gb.types.end() || o == m.gb.offsets.end() || !t->second) return false;
    const Type* ty = t->second;
    const bool bounded = tc::is_bounded(ty);   // `T[..N]`: the length and the elements lie in the globals themselves
    if (!bounded && (!tc::is_growable(ty) || !m.lists)) return false;
    const bool is_map = !bounded && tc::is_map(ty);
    const auto st = m.layouts.find(ty->struct_name);
    if (st == m.layouts.end()) return false;
    ListStore::View v;
    const Type* vt = nullptr;
    const Type* kt = nullptr;
    if (bounded) {
        const auto lf = st->second.fields.find("len");
        const auto itf = st->second.fields.find("items");
        if (lf == st->second.fields.end() || itf == st->second.fields.end() || !itf->second.ty || !itf->second.ty->elem) return false;
        vt = itf->second.ty->elem.get();
        const uint64_t esz = uint64_t(global_value_bytes(vt, &m.layouts));
        const uint64_t room = uint64_t(itf->second.ty->array_len);
        const uint64_t at = uint64_t(o->second);
        if (esz == 0 || at + uint64_t(lf->second.offset) + 8 > m.gb_store.size() || at + uint64_t(itf->second.offset) + room * esz > m.gb_store.size()) return false;
        int64_t n = 0;
        std::memcpy(&n, m.gb_store.data() + at + lf->second.offset, 8);
        v.len = n < 0 ? 0 : (uint64_t(n) > room ? int64_t(room) : n);
        v.esz = uint32_t(esz);
        v.values = m.gb_store.data() + at + itf->second.offset;
    } else {
        const auto sf = st->second.fields.find("s");
        if (sf == st->second.fields.end() || !sf->second.ty || !sf->second.ty->elem) return false;
        const auto core = m.layouts.find(sf->second.ty->elem->struct_name);
        if (core == m.layouts.end()) return false;
        auto part = [&](const char* f) -> const Type* {
            const auto it = core->second.fields.find(f);
            return it != core->second.fields.end() && it->second.ty ? it->second.ty->elem.get() : nullptr;
        };
        if (!m.lists->view(uint32_t(o->second + sf->second.offset), &v)) { *out = "?"; return true; }
        vt = part("v");
        kt = part("k");
    }
    const bool text_keys = (v.text & 1) != 0;
    const bool text_vals = (v.text & 2) != 0;
    auto scalar = [&](const Type* et, const uint8_t* p, std::string* s) { return watch_scalar_text(m, et, p, s); };
    auto quote_text = [&](const uint8_t* entry, uint32_t stride, int64_t i, size_t max_chars, std::string* s) {
        if (!entry || !v.letters || stride < 8) return false;
        uint32_t a, e;
        std::memcpy(&a, entry + uint64_t(i) * stride, 4);
        std::memcpy(&e, entry + uint64_t(i) * stride + 4, 4);
        if (a > e || int64_t(e) > v.letters_len) return false;
        std::string r = "\"";
        for (uint32_t j = a; j < e; ++j) {
            const unsigned char c = v.letters[j];
            if (c == '"' || c == '\\') { r += '\\'; r += char(c); }
            else if (c > 32 && c < 127) r += char(c);
            else { char b[8]; std::snprintf(b, sizeof b, "\\x%02x", c); r += b; }   // a blank too: no blanks inside a value
            if (r.size() > max_chars) { r += "..."; break; }
        }
        *s = r + "\"";
        return true;
    };
    auto val_at = [&](int64_t i, std::string* s) {
        if (text_vals) return quote_text(v.values, v.esz, i, 32, s);
        return scalar(vt, v.values + uint64_t(i) * v.esz, s);
    };
    auto key_at = [&](int64_t i, std::string* s) {
        if (text_keys) return quote_text(v.keys, v.ksz, i, 80, s);
        return scalar(kt, v.keys + uint64_t(i) * v.ksz, s);
    };
    // the index of a map key given as text (a number for a number map)
    auto find_key = [&](const std::string& want) -> int64_t {
        if (text_keys) {
            for (int64_t i = 0; i < v.len; ++i) {
                uint32_t a, e;
                std::memcpy(&a, v.keys + uint64_t(i) * v.ksz, 4);
                std::memcpy(&e, v.keys + uint64_t(i) * v.ksz + 4, 4);
                if (a <= e && int64_t(e) <= v.letters_len && size_t(e - a) == want.size() && std::memcmp(v.letters + a, want.data(), want.size()) == 0) return i;
            }
            return -1;
        }
        char* end = nullptr;
        const long long k = std::strtoll(want.c_str(), &end, 0);
        if (want.empty() || !end || *end) return -2;
        for (int64_t i = 0; i < v.len; ++i) {
            std::string s;
            if (key_at(i, &s) && s == std::to_string(k)) return i;
        }
        return -1;
    };
    if (indexed) {
        std::string s;
        int64_t at = -1;
        if (is_map) at = find_key(sub);
        else {
            char* end = nullptr;
            const long long i = std::strtoll(sub.c_str(), &end, 10);
            at = (!sub.empty() && end && !*end && i >= 0 && i < v.len) ? i : -1;
        }
        if (!tail.empty()) {
            if (at < 0) { *out = "none"; return true; }
            if (text_vals || !vt || vt->struct_name.empty()) return false;
            return watch_walk(m, vt, v.values + uint64_t(at) * v.esz, v.esz, tail, out);
        }
        *out = (at >= 0 && val_at(at, &s)) ? s : "none";
        return true;
    }
    if (!tail.empty()) return false;
    std::string r = std::to_string(v.len);
    std::string sv;
    const bool shown = v.len > 0 && val_at(0, &sv);
    if (is_map) {
        std::string sk;
        if (v.len == 0) {
            r += "{}";
        } else if (key_at(0, &sk)) {
            r += "{";
            for (int64_t i = 0; i < v.len && i < 8; ++i) {
                std::string a, b;
                if (!key_at(i, &a)) a = "?";
                r += (i ? "," : "") + a;
                if (shown && val_at(i, &b)) r += ":" + b;
            }
            r += v.len > 8 ? "..}" : "}";
        }
    } else if (shown) {
        r += "[";
        for (int64_t i = 0; i < v.len && i < 8; ++i) {
            std::string b;
            r += (i ? "," : "") + (val_at(i, &b) ? b : std::string("?"));
        }
        r += v.len > 8 ? "..]" : "]";
    }
    *out = r;
    return true;
}
// ec_watch (a read-only look at the game's globals for hosts and tests): a scalar global `score` (see watch_scalar_text), an element
// `grid[3]` of a fixed array, a whole fixed array `grid` (`16[0,0,1,..]`: the length, then the first 8), and what watch_value reads: a list or a
// map and an element of it. False when the name is not one of those or the index is outside a fixed array.
bool watch_any(const char* name, std::string* out) {
    if (!name || !out) return false;
    if (watch_value(name, out)) return true;
    const Runtime& R = g_rt;
    if (!R.mod) return false;
    const Module& m = *R.mod;
    std::string base = name;
    long long index = -1;
    const size_t lb = base.find('[');
    const size_t dot = base.find('.');
    if (dot != std::string::npos || (lb != std::string::npos && !base.empty() && base.back() != ']')) {
        // fields of structs: `pos.x`, `boats[2].x` (a fixed array of structs), `world.cells[3]`
        const size_t cut = std::min(dot, lb);
        if (cut == 0 || cut == std::string::npos) return false;
        const std::string head = base.substr(0, cut);
        const auto t = m.gb.types.find(head);
        const auto o = m.gb.offsets.find(head);
        const auto sz = m.gb.sizes.find(head);
        if (t == m.gb.types.end() || o == m.gb.offsets.end() || sz == m.gb.sizes.end() || !t->second) return false;
        if (size_t(o->second) + sz->second > m.gb_store.size()) return false;
        return watch_walk(m, t->second, m.gb_store.data() + o->second, sz->second, base.substr(cut), out);
    }
    if (lb != std::string::npos) {
        if (base.size() < lb + 3 || base.back() != ']') return false;
        char* end = nullptr;
        const std::string sub = base.substr(lb + 1, base.size() - lb - 2);
        index = std::strtoll(sub.c_str(), &end, 10);
        if (sub.empty() || !end || *end || index < 0) return false;
        base.resize(lb);
    }
    const auto t = m.gb.types.find(base);
    const auto o = m.gb.offsets.find(base);
    if (t == m.gb.types.end() || o == m.gb.offsets.end() || !t->second) return false;
    const Type* ty = t->second;
    if (ty->is_slice || ty->is_lambda || !ty->struct_name.empty()) return false;
    if (ty->array_len > 0) {
        if (!ty->elem) return false;
        const uint64_t esz = uint64_t(global_value_bytes(ty->elem.get(), &m.layouts));
        const uint64_t at = uint64_t(o->second);
        const uint64_t n = uint64_t(ty->array_len);
        if (esz == 0 || at + n * esz > m.gb_store.size()) return false;
        if (index >= 0) return uint64_t(index) < n && watch_scalar_text(m, ty->elem.get(), m.gb_store.data() + at + uint64_t(index) * esz, out);
        std::string r = std::to_string(n) + "[";
        for (uint64_t i = 0; i < n && i < 8; ++i) {
            std::string b;
            if (!watch_scalar_text(m, ty->elem.get(), m.gb_store.data() + at + i * esz, &b)) return false;
            r += (i ? "," : "") + b;
        }
        *out = r + (n > 8 ? "..]" : "]");
        return true;
    }
    if (index >= 0) return false;
    const auto s = m.gb.sizes.find(base);
    if (s == m.gb.sizes.end() || size_t(o->second) + s->second > m.gb_store.size()) return false;
    return watch_scalar_text(m, ty, m.gb_store.data() + o->second, out);
}
int mutable_global_count() {
    if (!g_rt.mod) return 0;
    int n = 0;
    for (const GlobalDecl& g : g_rt.mod->prog.globals)
        if (!g.is_const) ++n;
    return n;
}
int load_source(const char* src, size_t len, int flags) { return runtime_load(src, len, flags); }
uint64_t jit_call_fallbacks() { return g_jit_call_fallbacks; }
const char* jit_call_fallback_reason() { return g_jit_call_fallback_reason.c_str(); }
void reset_jit_call_fallbacks() {
    g_jit_call_fallbacks = 0;
    g_jit_call_fallback_reason.clear();
}
size_t jit_last_stack_slack() {
#if defined(EMBER_CONSOLE_HAS_JIT)
    return ember::console::jit_last_stack_slack();
#else
    return 0;
#endif
}
bool jit_stack_rule(size_t headroom, uint32_t max_stack_bytes, int depth, bool at_load, std::string* reason) {
#if defined(EMBER_CONSOLE_HAS_JIT)
    return ember::console::jit_stack_rule(headroom, max_stack_bytes, depth, at_load ? kJitLoadStackSlackBytes : 0, reason);
#else
    (void)headroom; (void)max_stack_bytes; (void)depth; (void)at_load;
    if (reason) *reason = "built without a JIT";
    return false;
#endif
}
void set_jit_native_recheck(bool on) {
#if defined(EMBER_CONSOLE_HAS_JIT)
    set_native_recheck(on);
#else
    (void)on;
#endif
}
}  // namespace debug

}  // namespace ember::console
