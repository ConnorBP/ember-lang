// game_host - the v1.0 example game-engine integration.
//
// Proves ember works as a game-logic embedding target: a host compiles+runs a
// script with @entry / @on_tick / @event, the script drives HOST-OWNED entity
// state through natives registered via BindingBuilder, and the host hot-reloads
// a gameplay fn mid-loop. This is the first real "ember as embedding target"
// proof (every prior test is a language-feature test, not an end-to-end host).
//
// The shape the spec's v1.0 milestone asks for: "example game-engine integration
// (event hooks via annotations)." The event hooks shipped in v0.6 (lifecycle);
// this is the integration that uses them for real.
//
// natives (host C++ via BindingBuilder, the existing API — no fluent
// TypeBuilder needed; this is the test of whether that trigger fires):
//   get_entity_count() -> i64
//   get_entity_x(i) -> f32 / set_entity_x(i, x)
//   get_delta_time() -> f32
//   log(code) -> void   (a script->host signal, asserted in the test)
#include "lexer.hpp"
#include "parser.hpp"
#include "diag_util.hpp"
#include "sema.hpp"
#include "codegen.hpp"
#include "engine.hpp"
#include "dispatch_table.hpp"
#include "binding_builder.hpp"
#include "lifecycle.hpp"
#include "globals.hpp"
#include "hot_reload.hpp"
#include "context.hpp"

#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <functional>  // R3-1: run_on_script_stack bodies
#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>   // R3-1: CreateThread with a reserved big stack
#else
#  include <pthread.h>   // R3-1: big-stack thread (pthread_attr_setstacksize)
#endif

using namespace ember;

// ---- host-owned game state (the script reads/writes it through natives) ----
struct Entity { float x, y; };
static std::vector<Entity> g_entities;
static float g_dt = 0.016f;       // ~60fps frame delta
static float g_speed = 10.0f;     // host-owned movement speed (get/set_speed natives)
static int g_last_log_code = 0;    // the log() native records the script's signal here

extern "C" {
static int64_t n_get_entity_count() { return int64_t(g_entities.size()); }
static float    n_get_entity_x(int64_t i) {
    if (i < 0 || size_t(i) >= g_entities.size()) return 0.0f;
    return g_entities[size_t(i)].x;
}
static void     n_set_entity_x(int64_t i, float x) {
    if (i < 0 || size_t(i) >= g_entities.size()) return;
    g_entities[size_t(i)].x = x;
}
static float    n_get_entity_y(int64_t i) {
    if (i < 0 || size_t(i) >= g_entities.size()) return 0.0f;
    return g_entities[size_t(i)].y;
}
static void     n_set_entity_y(int64_t i, float y) {
    if (i < 0 || size_t(i) >= g_entities.size()) return;
    g_entities[size_t(i)].y = y;
}
static float    n_get_delta_time() { return g_dt; }
static float    n_get_speed() { return g_speed; }
static void     n_set_speed(float s) { g_speed = s; }
static void     n_log(int64_t code) { g_last_log_code = int(code); }
}

// ---- the sandboxed host configuration (mirrors ember_cli) ----
// Game mods (argv[1]) are UNTRUSTED scripts, so this reference embedding runs
// them exactly like the CLI does (F123/F92): a trap stub + per-call
// checkpoint (bounds/div/budget/depth traps become a reported error instead
// of SIGILL/SIGSEGV process death), context-register budget + depth guards,
// the registered-fn allowlist (forged fn handles trap instead of branching to
// dispatch_base + 8*h), the typed, size-checked globals layout (aggregate
// globals get their real size instead of 8 bytes each), and a K5 signature
// check on every function the host calls through the fixed thunk.
extern "C" void game_host_trap(context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<TrapReason>(reason);
        ctx->last_error = detail ? detail : "<no detail>";
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    // Never return into JIT code: the trapped operation would execute.
    std::fprintf(stderr, "game_host: unhandled trap (no checkpoint): %s\n", detail ? detail : "?");
    std::abort();
}

static constexpr int64_t kGameCallBudget = 100000000;  // per host -> script call

// Why compile_func + finalize produced no executable. The legacy compile_func
// wrapper drops the structured failure reason, so on the ERROR path only it is
// recomputed through the checked boundary (compile never allocates exec
// memory; finalize does, so the extra compile leaks nothing).
static std::string compile_fail_reason(const ember::FuncDecl& fn, const ember::CodeGenCtx& ctx,
                                       const ember::CompiledFn& cf) {
    if (!cf.bytes.empty()) return "alloc_executable failed";
    try {
        ember::CompileResult cr = ember::compile_func_checked(fn, ctx);
        if (!cr.reason.empty()) return "compile failed: " + cr.reason;
    } catch (const std::exception& e) {
        return std::string("compile failed: ") + e.what();
    }
    return "compile produced no code";
}

// ---- compile a .ember file to a runnable module (mirrors ember_cli) ----
struct GameModule {
    std::vector<CompiledFn> fns;
    std::unique_ptr<DispatchTable> table;
    HotReloadDomain reload_domain;
    std::unordered_map<std::string,int> slots;
    GlobalsBlock gb; std::vector<uint8_t> gbs;
    Program prog;
    StructLayoutTable layouts;
    // Baked by address into every call-target guard: lives as long as the code.
    std::vector<uint8_t> fn_allowlist;
    // The execution context every host call runs on (budget/depth counters,
    // trap checkpoint). JIT code reads it through the context register.
    context_t ectx;
    std::vector<std::string> rodata;
    GameModule() : table(std::make_unique<DispatchTable>(0)) {}
    ~GameModule() { for (auto& fn : fns) if (fn.exec) free_executable(fn.exec); }
};

// One CodeGenCtx recipe for the initial compile AND hot reloads, so the two
// can never drift apart (the reload ctx used to be a second bare copy).
static CodeGenCtx make_game_ctx(GameModule& m, const NativeTable& natives) {
    CodeGenCtx ctx;
    ctx.globals_base = m.gb.base;
    ctx.globals_index = &m.gb.index;
    ctx.globals_types = &m.gb.types;
    ctx.globals_offsets = &m.gb.offsets;
    ctx.dispatch_base = int64_t(m.table->base());
    ctx.natives = &natives.natives;
    ctx.script_slots = &m.slots;
    ctx.structs = &m.layouts;
    ctx.trap_stub = reinterpret_cast<void*>(&game_host_trap);
    ctx.use_context_reg = true;
    ctx.safe_defaults();
    ctx.max_call_depth = m.ectx.max_call_depth;
    ctx.fn_allowlist_base = int64_t(m.fn_allowlist.data());
    ctx.fn_slot_count = int64_t(m.slots.size());
    return ctx;
}

static std::unique_ptr<GameModule> compile_game(const std::string& src, const NativeTable& natives) {
    auto m = std::make_unique<GameModule>();
    SourceMap smap; smap.files.push_back("<game>");  // no imports: identity map
    auto lr = tokenize(src, "<game>"); if (!lr.ok) { std::fprintf(stderr, "lex: %s\n", format_diag(smap, lr.err_line, lr.err_col, lr.error).c_str()); return nullptr; }
    auto pr = parse(std::move(lr.toks)); if (!pr.ok) { std::fprintf(stderr, "parse: %s\n", parse_diag_text(smap, pr).c_str()); return nullptr; }
    m->prog = std::move(pr.program);
    m->slots = assign_script_slots(m->prog);   // qualified keys (F89)
    OpOverloadTable ov;  // game natives have no operator overloads
    m->layouts = build_struct_layouts(m->prog); m->prog.string_xor_key = 0;
    auto sr = sema(m->prog, natives.natives, m->slots, 0, &ov, &m->layouts);
    if (!sr.ok) { std::fprintf(stderr, "sema:\n"); for (auto& e : sr.errors) std::fprintf(stderr, "  %s\n", format_diag(smap, e.line, e.col, e.msg).c_str()); return nullptr; }
    // K5: every function the host will call through ember_call_void.
    for (const char* ann : {"entry", "on_tick", "event"}) {
        for (const auto& af : get_annotated_functions(m->prog, ann)) {
            std::string why;
            if (!host_signature_ok(af, HostThunk::Void, &why)) {
                std::fprintf(stderr, "game_host: @%s function '%s' cannot be called by the host: %s\n",
                             ann, af.name.c_str(), why.c_str());
                return nullptr;
            }
        }
    }
    // K6: the typed, overflow-checked layout (was globals.size()*8 with no
    // offsets, so an aggregate global indexed far past an 8-byte slot).
    HostGlobalsLayout L;
    { std::string lerr;
      if (!compute_host_globals_layout(m->prog, m->layouts, L, &lerr)) {
          std::fprintf(stderr, "game_host: %s\n", lerr.c_str()); return nullptr; } }
    m->gbs.assign(size_t(L.total_size), 0); m->gb.base = int64_t(m->gbs.data());
    { std::string rerr;   // bare + `Ns::` keys, never overwriting (K6)
      if (!register_host_globals(m->prog, L, m->gb, &rerr)) {
          std::fprintf(stderr, "game_host: %s\n", rerr.c_str()); return nullptr; } }
    g_globals_for_codegen = nullptr;   // typed offsets are wired through the ctx
    {
        GlobalInitCtx gic{m->gbs, m->gb.index, m->gb.types};   // v1.0: seed const global inits
        gic.offsets = &m->gb.offsets; gic.sizes = &m->gb.sizes;
        gic.backing_offsets = &L.backing_offsets; gic.structs = &m->layouts;
        eval_global_initializers(m->prog, gic);
    }
    m->table = std::make_unique<DispatchTable>(m->prog.funcs.size());
    m->fn_allowlist = build_fn_allowlist(m->slots, int(m->slots.size()));
    CodeGenCtx ctx = make_game_ctx(*m, natives);
    try {
        for (auto& fn : m->prog.funcs) {
            auto cf = compile_func(fn, ctx);
            if (!finalize(cf) || !cf.entry) {
                std::fprintf(stderr, "game_host: %s for %s\n",
                             compile_fail_reason(fn, ctx, cf).c_str(), fn.name.c_str());
                if (cf.exec) free_executable(cf.exec);
                return nullptr;
            }
            m->table->set(fn.slot, cf.entry);
            m->fns.push_back(std::move(cf));
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "game_host: compile error: %s\n", e.what());
        return nullptr;
    }
    return m;
}

// Call a script function by SLOT through the context-aware thunk under a
// trap checkpoint with a fresh budget. Returns false on a trap (reported) or
// a missing entry; the host then skips that callback instead of dying.
static bool call_script(GameModule& m, int slot, int64_t& out) {
    auto guard = m.reload_domain.guard();
    void* e = m.table->get(slot);
    if (!e) return false;
    context_t& c = m.ectx;
    c.reset_for_call();
    c.budget_remaining = kGameCallBudget;
    // FX17 / R3-1: the depth limit must fit the stack this call really runs
    // on, or deep recursion overruns it before the StackOverflow trap (was
    // SIGSEGV 139). main() runs the whole host on a stack sized for
    // DEFAULT_MAX_CALL_DEPTH worst-case frames (run_on_script_stack), so this
    // returns the full 512 there; it only clamps (to ~60 on an 8 MiB main
    // thread) when that thread could not be created. See src/lifecycle.hpp.
    c.max_call_depth = host_stack_depth_limit(DEFAULT_MAX_CALL_DEPTH);
    c.has_checkpoint = true;
    StoreContextScope store_scope(&c);   // GA-SAFE-03: stores charge this context's quota
    if (EMBER_SETJMP(c.checkpoint)) {
        c.has_checkpoint = false;
        std::fprintf(stderr, "game_host: script trap: %s (%s)\n", effective_trap_detail(c).c_str(),
                     trap_reason_str(effective_trap(c)));
        c.reset_for_call();
        return false;
    }
    out = ember_call_void(e, &c);
    c.has_checkpoint = false;
    if (c.pending_trap != TrapReason::None) {
        std::fprintf(stderr, "game_host: script trap: %s (%s)\n", c.pending_detail.c_str(),
                     trap_reason_str(c.pending_trap));
        c.reset_for_call();
        return false;
    }
    return true;
}
static int64_t call_void(GameModule& m, int slot) {
    int64_t r = 0;
    if (!call_script(m, slot, r)) return 0;
    return r;
}

static std::string read_file(const std::string& path) {
    std::ifstream f(path); if (!f) return "";
    std::stringstream ss; ss << f.rdbuf(); return ss.str();
}

// ---- R3-1: a stack that holds the whole call-depth limit ----
// The depth counter is the only guard against script recursion, and every
// backend caps one frame at THIN_MAX_FRAME_BYTES, so DEFAULT_MAX_CALL_DEPTH
// (512) needs host_script_stack_bytes(512) (~82 MiB, reserved and committed
// lazily) of real stack. The process main thread (8 MiB macOS/Linux, 1 MiB
// Windows) holds ~60 / ~5 worst-case frames, so clamping on it (the FX17
// fix) made ordinary small-frame recursion past depth ~57 trap. Like
// ember_cli (RC54), the whole host - compile, every call_script, the hot
// reload - runs on one joined big-stack thread; if it cannot be created,
// body() runs on the calling thread and call_script's host_stack_depth_limit
// clamps the depth to that smaller stack. (Same code as ember_cli's
// cli_run_on_big_stack; kept per host rather than in src/lifecycle.hpp so the
// public header does not pull <windows.h> into every engine TU.)
static constexpr size_t kGameScriptStackBytes = host_script_stack_bytes(DEFAULT_MAX_CALL_DEPTH);
#if defined(_WIN32)
static DWORD WINAPI script_stack_proc(LPVOID p) {
    (*static_cast<const std::function<void()>*>(p))();
    return 0;
}
static void run_on_script_stack(const std::function<void()>& body) {
    HANDLE h = CreateThread(nullptr, kGameScriptStackBytes, script_stack_proc,
                            const_cast<std::function<void()>*>(&body),
                            STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!h) { body(); return; }
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
}
#else
static void* script_stack_proc(void* p) {
    (*static_cast<const std::function<void()>*>(p))();
    return nullptr;
}
static void run_on_script_stack(const std::function<void()>& body) {
    pthread_attr_t attr;
    bool ran = false;
    if (pthread_attr_init(&attr) == 0) {
        pthread_t t;
        if (pthread_attr_setstacksize(&attr, kGameScriptStackBytes) == 0 &&
            pthread_create(&t, &attr, script_stack_proc,
                           const_cast<std::function<void()>*>(&body)) == 0) {
            pthread_join(t, nullptr);
            ran = true;
        }
        pthread_attr_destroy(&attr);
    }
    if (!ran) body();
}
#endif

static int game_main(int argc, char** argv);

int main(int argc, char** argv) {
    int rc = 1;
    run_on_script_stack([&]() { rc = game_main(argc, argv); });
    return rc;
}

static int game_main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // unbuffered: a SIGSEGV skips flush-on-exit
    std::printf("=== ember v1.0 example game-engine integration ===\n");

    // locate the game_logic.ember script (next to this exe in examples/scripts/, or argv[1])
    std::string script = (argc > 1) ? argv[1]
        : (std::filesystem::path(__FILE__).parent_path() / "scripts" / "game_logic.ember").string();
    // fallback: try relative to cwd (the CTest run dir is the build dir; examples/scripts is one up)
    if (!std::filesystem::exists(script)) {
        for (auto cand : { "examples/scripts/game_logic.ember", "../examples/scripts/game_logic.ember" }) {
            if (std::filesystem::exists(cand)) { script = cand; break; }
        }
    }
    std::string src = read_file(script);
    if (src.empty()) { std::fprintf(stderr, "game_host: cannot read %s\n", script.c_str()); return 1; }

    // ---- register the game natives via BindingBuilder (the existing API) ----
    BindingBuilder bb;
    bb.add("get_entity_count", type_i64(), {}, (void*)&n_get_entity_count);
    bb.add("get_entity_x", type_f32(), {type_i64()}, (void*)&n_get_entity_x);
    bb.add("set_entity_x", type_void(), {type_i64(), type_f32()}, (void*)&n_set_entity_x);
    bb.add("get_entity_y", type_f32(), {type_i64()}, (void*)&n_get_entity_y);
    bb.add("set_entity_y", type_void(), {type_i64(), type_f32()}, (void*)&n_set_entity_y);
    bb.add("get_delta_time", type_f32(), {}, (void*)&n_get_delta_time);
    bb.add("get_speed", type_f32(), {}, (void*)&n_get_speed);
    bb.add("set_speed", type_void(), {type_f32()}, (void*)&n_set_speed);
    bb.add("log", type_void(), {type_i64()}, (void*)&n_log);
    NativeTable natives = bb.build();

    // ---- host game state: 3 entities at x=0,1,2; speed=10 (host-owned) ----
    g_entities = { {0.0f,0.0f}, {1.0f,0.0f}, {2.0f,0.0f} };
    g_dt = 1.0f;  // 1s per tick so movement is visible (speed=10 -> +10/tick)
    g_speed = 10.0f;
    g_last_log_code = 0;

    auto m = compile_game(src, natives);
    if (!m) { std::fprintf(stderr, "game_host: compile failed\n"); return 1; }

    int failures = 0;
    auto ck = [&](bool cond, const char* msg){ std::printf("[%s] %s\n", cond?"PASS":"FAIL", msg); if(!cond) failures++; };

    // ---- @entry: run once, must return >0 (stay loaded) + log(100) ----
    auto entry = get_entry_function(m->prog);
    ck(entry != nullptr, "@entry discovered");
    if (!entry) { std::printf("\ngame_host integration: FAIL (no @entry)\n"); return 1; }
    int64_t entry_r = call_void(*m, entry->slot);
    ck(entry_r > 0, "@entry returned >0 (stay loaded)");
    ck(g_last_log_code == 100, "@entry called log(100) (script->host signal works)");

    // ---- @on_tick: 5 frames, each entity moves right by speed*dt = 10*1 = 10 ----
    auto ticks = get_annotated_functions(m->prog, "@on_tick");
    ck(ticks.size() == 1, "@on_tick discovered (1 fn)");
    float x0_before = g_entities[0].x;
    for (int f = 0; f < 5; ++f) for (auto& af : ticks) call_void(*m, af.slot);
    ck(g_entities[0].x == x0_before + 50.0f, "5 @on_tick frames moved entity[0] by +50 (10/frame)");
    ck(g_entities[2].x == 2.0f + 50.0f, "entity[2] moved by +50 too (script iterated all entities)");

    // ---- @event("player_input"): fires once, doubles g_speed + log(200) ----
    // (g_speed is a script global; the event fn mutates it. After: speed=20.)
    auto handlers = get_event_handlers(m->prog, "player_input");
    ck(handlers.size() == 1, "@event(\"player_input\") discovered (1 handler)");
    g_last_log_code = 0;
    for (auto& af : handlers) call_void(*m, af.slot);
    ck(g_last_log_code == 200, "@event called log(200)");
    // g_speed is host-owned now (set_speed native); @event doubled it 10->20.
    ck(g_speed == 20.0f, "@event doubled host speed 10->20 (via set_speed native)");

    // ---- hot reload mid-loop: reload `update` to move LEFT (x - speed*dt) ----
    // Build the codegen ctx matching the initial compile.
    OpOverloadTable ov;
    CodeGenCtx ctx = make_game_ctx(*m, natives);   // same sandboxed recipe as the initial compile
    float x0_before_reload = g_entities[0].x;
    auto rr = reload_function(
        "fn update() -> i64 { let n : i64 = get_entity_count(); let dt : f32 = get_delta_time();"
        " let speed : f32 = get_speed(); let mut i : i64 = 0; while (i < n) { let x : f32 = get_entity_x(i);"
        " set_entity_x(i, x - speed * dt); i = i + 1; } return n; }\n",
        m->prog, *m->table, m->reload_domain, ctx, natives.natives, &ov, &m->layouts);
    ck(rr.ok, "hot reload of `update` succeeded (mid-loop)");
    if (!rr.ok) std::printf("  [reload error] %s\n", rr.error.c_str());
    if (rr.ok) {
        // 5 more frames, now moving LEFT by 20*1 = 20/frame (speed is 20 after the event)
        for (int f = 0; f < 5; ++f) for (auto& af : ticks) call_void(*m, af.slot);
        ck(g_entities[0].x == x0_before_reload - 100.0f, "post-reload: 5 frames moved entity[0] LEFT by 100 (20/frame, new body)");
        // The domain owns the retired page; the host retains only the new page.
        for (auto& fn : m->fns) if (fn.name == rr.new_fn.name) { fn.exec = nullptr; fn.entry = nullptr; }
        m->fns.push_back(std::move(rr.new_fn));
        ck(m->reload_domain.quiesce() == 1, "retired update page reclaimed at host quiescence");
    }

    std::printf("\n=== binding API friction check (v1.0 fluent-API decision) ===\n");
    std::printf("The host used BindingBuilder + i64 handles + StructLayoutTable for all game\n");
    std::printf("natives. No friction hit — the fluent TypeBuilder/StructBuilder/engine_t\n");
    std::printf("surface is NOT needed for this integration (the v0.3 re-entry trigger\n");
    std::printf("remains unfired). Defer per the v0.3 deferred-binding analysis.\n");

    std::printf("\ngame_host integration: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
