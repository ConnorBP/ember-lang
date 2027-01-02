// ember_wasm.cpp — WASM W1: the Emscripten WebAssembly CLI for the ember
// ThinIR interpreter.
//
// This is the WASM target's runner (plan_WASM.md Phase W1). WASM has no
// user-allocated executable memory (no PROT_EXEC pages, no JIT), so the WASM
// backend is the C++ ThinIR interpreter (src/thin_interp.cpp) — it walks a
// lowered ThinFunction instead of emitting native code. This CLI:
//
//   1. reads a .ember file (argv[1], or "-" for stdin),
//   2. lexes / parses / sema-checks / lowers every fn to a ThinFunction,
//   3. builds an InterpDispatch (a ThinFunction* table, NOT native entries),
//   4. runs the entry fn (default "main") via interpret_thin_i64,
//   5. prints "RESULT <i64>\n" to stdout + exits with (result & 0xFF).
//
// It is compiled ONLY under EMBER_WASM_INTERP (the Emscripten CMake target
// defines the macro). Natively (macOS/Windows/Linux) it is NOT built — the
// native runner is ember_cli (a JIT runner). This CLI does NOT use compile_func,
// emit_x64, emit_arm64, alloc_executable, or any JIT path — it goes straight
// AST -> ThinFunction -> interpret_thin (Shape B: full compiler-in-WASM, but
// the BACKEND is the interpreter, not a JIT).
//
// Build (from the repo root, Emscripten):
//   emcmake cmake -G Ninja -DCMAKE_CXX_COMPILER=em++ -DEMBER_WASM_INTERP=ON -B buildwasm ..
//   cmake --build buildwasm
//   node buildwasm/ember_wasm.js tests/lang/valid_arith.ember
//
// Unsupported in WASM (stubbed / not registered — scripts using them fail at
// sema with "unknown native"): coroutines (yield/coroutine_start), threads
// (thread_spawn/join), call_raw (make_executable/call_raw). See
// docs/planning/WASM_PROGRESS.md (W1).
#include "../src/thin_interp.hpp"      // interpret_thin_i64
#include "../src/thin_lower.hpp"       // lower_function
#include "../src/thin_ir.hpp"          // ThinFunction
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"          // CodeGenCtx, g_globals_for_codegen
#include "../src/globals.hpp"          // GlobalsBlock
#include "../src/context.hpp"          // context_t, TrapReason
#include "../src/ast.hpp"
#include "../src/import.hpp"             // resolve_imports (arch-neutral; Emscripten has std::filesystem)
#include "diag_util.hpp"                 // path:line:col diagnostics
#include "../src/lifecycle.hpp"        // compute_host_globals_layout (K6), host_signature_ok (K5)

// arch-neutral extensions (WASM-supported): vec/quat/mat/string/array/math/
// map/sync/lifecycle/io/gc. NOT linked: coroutine/thread/call_raw (impossible
// in WASM — no asm ctx switch, no pthreads w/o -pthread, no executable memory).
#include "../extensions/vec/ext_vec.hpp"
#include "../extensions/quat/ext_quat.hpp"
#include "../extensions/mat/ext_mat.hpp"
#include "../extensions/string/ext_string.hpp"
#include "../extensions/array/ext_array.hpp"
#include "../extensions/math/ext_math.hpp"
#include "../extensions/map/ext_map.hpp"
#include "../extensions/sync/ext_sync.hpp"
#include "../extensions/lifecycle/ext_lifecycle.hpp"
#include "../extensions/io/ext_io.hpp"
#include "../extensions/gc/ext_gc.hpp"
#include "../src/list_store.hpp"   // growable lists and maps: the module-owned store and its natives

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <climits>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace ember;

// Default script call-depth limit for the WASM runner (see main): half the
// native JIT's DEFAULT_MAX_CALL_DEPTH, because each interpreted level also
// costs V8 native-stack frames.
static constexpr int32_t kWasmDefaultMaxDepth = 256;

// ─── the module: lowered ThinFunctions + the interpreter dispatch table ───
struct WasmModule {
    std::vector<ThinFunction> thfs;     // owns the lowered ThinFunctions
    InterpDispatch dispatch;            // slot -> ThinFunction*
    std::unordered_map<std::string, int> slots;
    GlobalsBlock gb;
    std::vector<uint8_t> gb_store;      // the typed globals block (outlives the run)
    std::unique_ptr<ListStore> lists;   // growable lists and maps of the globals block and the frames (after gb_store, so it goes first)
    StructLayoutTable layouts;
    Program prog;
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    // The registered-fn allowlist (build_fn_allowlist): its address is in
    // ctx.fn_allowlist_base, read by the interpreter's CallTargetGuard before
    // every fn-handle (`&f` value) call, so it lives as long as the module.
    // thin_lower emits no CallTargetGuard on the lambda-call path: a lambda
    // call is checked only by CallIndirect's slot-range and signature checks.
    std::vector<uint8_t> fn_allowlist;
    // checked_arith stays false (release arithmetic): the web console never runs --debug.
    CodeGenCtx ctx;
};

// The typed globals-block layout is the shared, overflow-checked
// ember::compute_host_globals_layout (src/lifecycle.hpp, K6). This file used
// to carry a uint32 copy that wrapped for >=4 GiB of declared globals, so the
// interpreter's LoadGlobal/StoreGlobal addressed far past a tiny block (F15).

// Read a file's full contents via plain C stdio (no std::filesystem in the CLI
// itself — the task's portability guidance). Returns "" on failure.
static std::string read_file_c(const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return {};
    std::string out;
    char buf[8192];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    std::fclose(f);
    return out;
}

// Read all of stdin (for "-" path).
static std::string read_stdin() {
    std::string out;
    char buf[8192];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), stdin)) > 0) out.append(buf, n);
    return out;
}

// The lang suite's assert_eq_* / assert_true test natives. A constant comparison is folded at compile
// time by sema; the runtime calls below used to return 0 whatever the arguments were, so a failing
// assert passed silently. They now record the failure, and the runner reports a TRAP and exits 70
// (the language-level assert(cond) is a real trap in the interpreter and does not use these).
static std::string g_assert_fail;
static void note_assert_fail(const std::string& what) { if (g_assert_fail.empty()) g_assert_fail = what; }
static int64_t n_assert_eq_i64(int64_t a, int64_t b) {
    if (a != b) note_assert_fail("assert_eq_i64(" + std::to_string(a) + ", " + std::to_string(b) + ")");
    return 0;
}
static int64_t n_assert_eq_f32(float a, float b) {
    if (!(a == b)) note_assert_fail("assert_eq_f32(" + std::to_string(a) + ", " + std::to_string(b) + ")");
    return 0;
}
static int64_t n_assert_eq_f64(double a, double b) {
    if (!(a == b)) note_assert_fail("assert_eq_f64(" + std::to_string(a) + ", " + std::to_string(b) + ")");
    return 0;
}
static int64_t n_assert_true(int64_t v) {
    if (v == 0) note_assert_fail("assert_true(0)");
    return 0;
}

// Register the arch-neutral extension natives + the test-helper asserts.
static void register_wasm_natives(std::unordered_map<std::string, NativeSig>& natives,
                                  OpOverloadTable& overloads) {
    ext_vec::register_natives(natives);
    ext_quat::register_natives(natives);
    ext_mat::register_natives(natives);
    ext_string::register_natives(natives);
    ext_array::register_natives(natives);
    ext_math::register_natives(natives);
    ext_map::register_natives(natives);
    ext_sync::register_natives(natives);
    ext_lifecycle::register_natives(natives);
    ext_io::register_natives(natives);
    ext_gc::register_natives(natives);
    register_list_natives(natives);     // growable lists T[..] and maps (src/list_store.cpp), as in ember_cli
    // operator overloads (vec/quat/mat/string) — published into the native
    // table the same way ember_cli's register_standard_bindings does, so sema
    // resolves the overload fn names.
    ext_vec::register_overloads(overloads);
    ext_quat::register_overloads(overloads);
    ext_mat::register_overloads(overloads);
    ext_string::register_overloads(overloads);
    for (const auto& item : overloads.entries) {
        const OpOverload& o = item.second;
        NativeSig sig; sig.name = o.fn_name; sig.fn_ptr = o.fn_ptr;
        sig.ret = o.ret; sig.params = o.params;
        natives[o.fn_name] = std::move(sig);
    }
    // test-helper asserts (used by some lang-suite runtime probes)
    {
        NativeSig s; s.name = "assert_eq_i64"; s.fn_ptr = (void*)&n_assert_eq_i64;
        s.ret = type_i64(); s.params = {type_i64(), type_i64()};
        natives["assert_eq_i64"] = s;
        NativeSig s2; s2.name = "assert_eq_f32"; s2.fn_ptr = (void*)&n_assert_eq_f32;
        s2.ret = type_i64(); s2.params = {type_f32(), type_f32()};
        natives["assert_eq_f32"] = s2;
        NativeSig s3; s3.name = "assert_eq_f64"; s3.fn_ptr = (void*)&n_assert_eq_f64;
        s3.ret = type_i64(); s3.params = {type_f64(), type_f64()};
        natives["assert_eq_f64"] = s3;
        NativeSig s4; s4.name = "assert_true"; s4.fn_ptr = (void*)&n_assert_true;
        s4.ret = type_i64(); s4.params = {type_i64()};
        natives["assert_true"] = s4;
    }
}

// Compile `src` through lex/parse/sema/lower_function. Returns the module
// (lowered + dispatch wired) or nullptr on a compile error (prints the error).
// `smap` (may be null) maps import-inlined lines back to original file:line;
// null (stdin / in-memory source) keeps the plain "line N" spelling.
static std::unique_ptr<WasmModule> compile_source(const std::string& src,
                                                  const std::string& /*file*/,
                                                  const SourceMap* smap = nullptr) {
    auto m = std::make_unique<WasmModule>();
    auto lr = tokenize(src, "<ember_wasm>");
    if (!lr.ok) {
        if (smap) std::fprintf(stderr, "ember_wasm: lex error: %s\n",
                               format_diag(*smap, lr.err_line, lr.err_col, lr.error).c_str());
        else std::fprintf(stderr, "ember_wasm: lex error (%u:%u): %s\n",
                          lr.err_line, lr.err_col, lr.error.c_str());
        return nullptr;
    }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) {
        if (smap) std::fprintf(stderr, "ember_wasm: parse error: %s\n", parse_diag_text(*smap, pr).c_str());
        else std::fprintf(stderr, "ember_wasm: parse error: %s\n", pr.error.c_str());
        return nullptr;
    }
    m->prog = std::move(pr.program);
    if (m->prog.funcs.empty()) {
        std::fprintf(stderr, "ember_wasm: no functions in source\n");
        return nullptr;
    }
    // slot assignment: the shared qualified-key helper (namespaced fns are
    // keyed `Ns::name` only, exactly as ember_cli — F89)
    m->slots = assign_script_slots(m->prog);

    register_wasm_natives(m->natives, m->overloads);
    m->layouts = build_struct_layouts(m->prog);
    m->prog.string_xor_key = 0;  // no string encryption (ConstStringRef path)

    auto sr = sema(m->prog, m->natives, m->slots, 0u, &m->overloads, &m->layouts);
    if (!sr.ok) {
        std::fprintf(stderr, "ember_wasm: sema errors (%zu):\n", sr.errors.size());
        for (auto& e : sr.errors) {
            if (smap) std::fprintf(stderr, "  %s\n", format_diag(*smap, e.line, e.col, e.msg).c_str());
            else std::fprintf(stderr, "  line %u: %s\n", e.line, e.msg.c_str());
        }
        return nullptr;
    }

    // ---- globals block (TYPED layout; mirrors ember_cli's setup) ----
    // The interpreter reads globals via ctx.globals_base + per-global addend
    // (LoadGlobal/StoreGlobal). Without this, a script that reads a global
    // (e.g. `global g = square(6) + 100;` or `namespace Math { global val=42; }`)
    // sees zero — the loaded bytes never get their const initializer folded
    // in. We size a typed block, fold const initializers into it, then set
    // gb.base + ctx.globals_base to the block's address.
    HostGlobalsLayout tgl;
    {
        std::string lerr;
        if (!compute_host_globals_layout(m->prog, m->layouts, tgl, &lerr)) {
            std::fprintf(stderr, "ember_wasm: globals layout error: %s\n", lerr.c_str());
            return nullptr;
        }
    }
    {
        // Bare + `Ns::` keys, never overwriting (shared with ember_cli, K6).
        std::string rerr;
        if (!register_host_globals(m->prog, tgl, m->gb, &rerr)) {
            std::fprintf(stderr, "ember_wasm: globals layout error: %s\n", rerr.c_str());
            return nullptr;
        }
    }
    m->gb_store.assign(size_t(tgl.total_size), 0);
    m->gb.base = int64_t(m->gb_store.data());
    if (auto places = list_places(m->prog, m->gb.offsets, m->layouts); !places.empty())
        m->lists = std::make_unique<ListStore>(m->gb_store.data(), m->gb_store.size(), std::move(places), nullptr, nullptr);
    g_globals_for_codegen = &m->gb;
    {
        auto string_alloc_thunk = [](const char* bytes, int64_t len) -> int64_t {
            return ember::ext_string::alloc(std::string(bytes, size_t(len > 0 ? len : 0)));
        };
        GlobalInitCtx gic{m->gb_store, m->gb.index, m->gb.types};
        gic.string_alloc_fn = string_alloc_thunk;
        gic.offsets = &m->gb.offsets;
        gic.sizes = &m->gb.sizes;
        gic.backing_offsets = &tgl.backing_offsets;
        gic.structs = &m->layouts;
        eval_global_initializers(m->prog, gic);
    }

    m->thfs.reserve(m->prog.funcs.size());  // stable addresses for dispatch ptrs
    m->dispatch.resize(m->prog.funcs.size(), nullptr);

    m->ctx.globals_base = m->gb.base;
    m->ctx.globals_index = &m->gb.index;
    m->ctx.globals_types = &m->gb.types;
    m->ctx.globals_offsets = &m->gb.offsets;
    m->ctx.dispatch_base = 0;  // the interpreter doesn't use dispatch_base
    m->ctx.natives = &m->natives;
    m->ctx.script_slots = &m->slots;
    m->ctx.structs = &m->layouts;
    // use_context_reg=true so try/catch + throw lower (thin_lower requires it
    // for the catch-stack). The interpreter does NOT use a context register —
    // it reads context_t via the passed ectx — but the LOWERER gates try/catch
    // on this flag. emit_depth_checks is ON: the interpreter recurses on the
    // C++ stack per script call, so unbounded script recursion must become a
    // recoverable StackOverflow trap instead of overflowing the wasm stack.
    // (It was previously off because call_depth leaked on every return and
    // false-trapped after max_call_depth sequential calls; that is fixed.)
    // emit_budget_checks is ON too (F149): scripts are untrusted, and with it
    // off a `while (true) {}` hung the runtime forever (the native CLI traps
    // BudgetExceeded). The budget itself is set per run in main (--budget).
    m->ctx.use_context_reg = true;
    m->ctx.emit_budget_checks = true;
    m->ctx.emit_depth_checks = true;
    m->ctx.use_gc_env = m->prog.uses_gc_heap; // auto-enable when script uses new/delete/*T/GC cells
    m->ctx.gc_frame_head_ptr = nullptr;
    // Call-target provenance (TC91/F179, FX7): as ember_cli does, give the
    // lowering the module's registered-fn allowlist. With fn_slot_count == 0
    // thin_lower emitted NO CallTargetGuard and the interpreter's guard was a
    // no-op, so a fn-handle / lambda call relied on CallIndirect's own
    // range/signature checks alone (fail-open).
    m->fn_allowlist = build_fn_allowlist(m->slots, int(m->slots.size()));
    m->ctx.fn_allowlist_base = int64_t(reinterpret_cast<intptr_t>(m->fn_allowlist.data()));
    m->ctx.fn_slot_count = int64_t(m->slots.size());

    for (auto& fn : m->prog.funcs) {
        ThinFunction thf = lower_function(fn, m->ctx);
        if (thf.blocks.empty()) {
            std::fprintf(stderr, "ember_wasm: lower_function gave empty blocks for %s (nsr='%s')\n",
                         fn.name.c_str(), thf.non_serializable_reason.c_str());
            g_globals_for_codegen = nullptr;
            return nullptr;
        }
        size_t idx = m->thfs.size();
        m->thfs.push_back(std::move(thf));
        m->dispatch[fn.slot] = &m->thfs[idx];
    }
    g_globals_for_codegen = nullptr;
    return m;
}

static void usage(FILE* out) {
    std::fprintf(out,
        "ember_wasm — ThinIR interpreter runner (WebAssembly)\n"
        "usage: ember_wasm <input.ember> [--fn NAME] [--budget N] [--max-depth N] [--mem-limit N]\n"
        "       ember_wasm -            (read source from stdin)\n"
        "  --fn NAME      entry function (default: main); must be fn() -> void|int|bool\n"
        "  --budget N     instruction budget for the run (default 100000000, the\n"
        "                 native CLI's; 0 = unlimited, for trusted long runs)\n"
        "  --max-depth N  script call-depth limit (default 256: fits V8's native\n"
        "                 stack with headroom, see below)\n"
        "  --mem-limit N  bytes the script's lists, maps, arrays and strings may hold\n"
        "                 (default: the native CLI's)\n"
        "  --help         show this help\n"
        "Prints: RESULT <i64>\\n  (or TRAP <reason> on an unhandled trap)\n"
        "Exit code: (result & 0xFF), or 2 on a compile/usage error.\n");
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    std::string file;
    std::string entry = "main";
    int64_t budget = 100000000;          // F149: the native CLI's per-call budget
    int32_t max_depth = kWasmDefaultMaxDepth;
    auto quota = std::make_shared<StoreQuota>();      // what the script's lists, maps, arrays and strings may hold
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a.rfind("--mem-limit", 0) == 0) {         // --mem-limit N or --mem-limit=N
            const char* text = a.size() > 11 && a[11] == '=' ? argv[i] + 12 : a.size() == 11 && i + 1 < argc ? argv[++i] : "";
            char* end = nullptr;
            const long long v = std::strtoll(text, &end, 10);
            if (!*text || *end != '\0' || v <= 0) { std::fprintf(stderr, "ember_wasm: --mem-limit needs a number of bytes\n"); return 2; }
            quota->set_mem_limit(uint64_t(v));
            continue;
        }
        if (a == "--help" || a == "-h") { usage(stdout); return 0; }
        if (a == "--fn") { if (++i >= argc) { usage(stderr); return 2; } entry = argv[i]; continue; }
        if (a == "--budget" || a == "--max-depth") {
            if (++i >= argc) { usage(stderr); return 2; }
            char* end = nullptr;
            const long long v = std::strtoll(argv[i], &end, 10);
            if (!end || *end != '\0' || v < 0) {
                std::fprintf(stderr, "ember_wasm: %s needs a non-negative integer\n", a.c_str());
                return 2;
            }
            if (a == "--budget") budget = (v == 0) ? INT64_MAX : int64_t(v);
            else {
                if (v < 1 || v > 4096) {
                    std::fprintf(stderr, "ember_wasm: --max-depth must be in 1..4096\n");
                    return 2;
                }
                max_depth = int32_t(v);
            }
            continue;
        }
        if (!a.empty() && a[0] == '-') { file = a; continue; }  // "-" = stdin
        if (file.empty()) file = a;
    }
    if (file.empty()) { usage(stderr); return 2; }

    // read the source
    std::string raw = (file == "-") ? read_stdin() : read_file_c(file.c_str());
    if (raw.empty()) {
        std::fprintf(stderr, "ember_wasm: cannot read '%s'\n", file.c_str());
        return 2;
    }

    // resolve `import "path";` inlining (arch-neutral; Emscripten has
    // std::filesystem). If it fails (e.g. a missing import), fall back to the
    // raw source so a script with no imports still runs.
    std::string src;
    SourceMap smap_storage;
    const SourceMap* smap = nullptr;
    {
        std::string base_dir;
        if (file != "-") {
            // derive the directory of the input file (plain string ops, no
            // std::filesystem in the CLI itself)
            auto pos = file.find_last_of("/\\");
            base_dir = (pos != std::string::npos) ? file.substr(0, pos) : ".";
        } else {
            base_dir = ".";
        }
        std::unordered_set<std::string> seen;
        try {
            if (file != "-") {
                src = resolve_imports(raw, base_dir, seen, &smap_storage, file);
                smap = &smap_storage;
            } else {
                src = resolve_imports(raw, base_dir, seen);
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr, "ember_wasm: import resolve failed (%s); running raw source\n", e.what());
            src = raw;
        }
    }

    // Any compile-stage exception (safety::DepthLimitExceeded from a deeply
    // nested script, std::bad_alloc, a lowering std::runtime_error) must be a
    // reported compile error, not an uncaught exception that aborts the wasm
    // runtime (node reports it as an unhandled rejection).
    std::unique_ptr<WasmModule> m;
    try {
        m = compile_source(src, file, smap);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ember_wasm: compile error: %s\n", e.what());
        g_globals_for_codegen = nullptr;
        return 2;
    }
    if (!m) return 2;

    // --dump-ir: print the lowered ThinIR for every fn (debug aid).
    if (std::getenv("EMBER_WASM_DUMP_IR")) {
        for (size_t i = 0; i < m->thfs.size(); ++i) {
            std::fprintf(stderr, "===== fn[%zu] %s =====\n%s\n",
                         i, m->prog.funcs[i].name.c_str(),
                         dump(m->thfs[i]).c_str());
        }
    }

    // locate the entry fn
    auto it = m->slots.find(entry);
    if (it == m->slots.end() || it->second < 0 || it->second >= int(m->dispatch.size())) {
        std::fprintf(stderr, "ember_wasm: entry '%s' not found\n", entry.c_str());
        return 2;
    }
    const ThinFunction* entry_thf = m->dispatch[it->second];
    if (!entry_thf) {
        std::fprintf(stderr, "ember_wasm: entry '%s' has no lowered ThinFunction\n", entry.c_str());
        return 2;
    }
    // K5: the entry is interpreted with NO arguments, so only a zero-parameter
    // function returning void/int/bool is callable (resolved by slot).
    {
        const FuncDecl* ed = find_func_by_slot(m->prog, it->second);
        std::string why;
        if (!ed || !host_signature_ok(*ed, HostThunk::Void, &why)) {
            std::fprintf(stderr, "ember_wasm: entry '%s' cannot be called by the host: %s\n",
                         entry.c_str(), ed ? why.c_str() : "no declaration");
            return 2;
        }
    }

    // run it via the interpreter. try/catch + the interpreter's entry budget
    // check + catch-stack need a non-null context_t, so always provide one with
    // a generous budget + a max_call_depth that fits the host stack (below). interpret_thin_i64_safe catches traps so an UNHANDLED
    // throw (no enclosing try/catch) or a depth overflow is recoverable
    // + observable (returns 0 + sets *trapped) instead of propagating an
    // InterpTrap exception. In-language try/catch uses the interpreter's
    // pc-restore catch-stack (no longjmp) + returns normally.
    context_t ectx;
    ectx.budget_remaining = budget;     // finite by default (F149); --budget 0 = unlimited
    // Each interpreted script call nests C++ frames AND (with Emscripten's
    // JS-based exception handling) JS invoke_* trampolines on V8's native
    // stack, ~1.4 KB per level. At the native default (512) runaway recursion
    // used ~730 KB of node's ~984 KB stack: a host with less headroom (deeper
    // caller frames, --stack-size <= 700) aborted the whole runtime with a
    // RangeError instead of trapping (Fu). The WASM default is 256 (~360 KB);
    // --max-depth raises it for hosts that know their stack.
    ectx.max_call_depth = max_depth;
    ectx.store_quota = quota;
    StoreContextScope store_scope(&ectx);
    ectx.last_trap = TrapReason::None;
    ectx.catch_depth = 0;
    ectx.has_checkpoint = false;

    // Precise GC (as ember_cli): attach the run's context to this thread's
    // GcHeap with the typed global roots (the env word of every lambda-typed
    // global), so a script gc_collect is budget-metered and sees the roots
    // instead of running on an unattached heap that pins every env.
    gc::GcGlobalRoots gc_global_roots;
    gc_global_roots.base = uint64_t(m->gb.base);
    for (const auto& g : m->prog.globals) {
        if (g.ty) {
            auto oit = m->gb.offsets.find(g.key());
            if (oit != m->gb.offsets.end())
                collect_gc_ref_offsets(g.ty.get(), int32_t(oit->second), &m->layouts,
                                       gc_global_roots.offs);
        }
    }
    ext_gc::gc_init();
    ectx.gc_frame_head = nullptr;
    ext_gc::gc_attach_context(&ectx, gc_global_roots.empty() ? nullptr : &gc_global_roots);

    int64_t result = 0;
    bool trapped = false;
    TrapReason trap_reason = TrapReason::None;
    std::string trap_detail;
    result = interpret_thin_i64_safe(*entry_thf, m->dispatch, m->ctx, &ectx,
                                     nullptr, 0, &trapped);
    ext_gc::gc_detach_context(&ectx);
    if (trapped) {
        trap_reason = effective_trap(ectx);
        trap_detail = effective_trap_detail(ectx);
    }

    if (!trapped && !g_assert_fail.empty()) {
        std::printf("TRAP assertion failed: %s\n", g_assert_fail.c_str());
        return 70;
    }
    if (trapped) {
        std::printf("TRAP %s%s%s\n", trap_reason_str(trap_reason),
                    trap_detail.empty() ? "" : ": ", trap_detail.c_str());
        return 70;  // the lang-suite convention for a runtime trap
    }
    std::printf("RESULT %lld\n", static_cast<long long>(result));
    std::fflush(stdout);
    return int(result & 0xFF);
}
