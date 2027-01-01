// fix_hosts_cli_test — regression gate for the `hosts` fix group (POSIX).
//
// usage: fix_hosts_cli_test <ember_cli> <ember_stub_main>
//
// Part 1 (in-process) unit-tests the shared host helpers in src/lifecycle.hpp:
//   K5 host_signature_ok — the declared signature of every host-called script
//      function must match the fixed call thunk exactly;
//   K6 compute_host_globals_layout — uint64, overflow-checked, capped layout.
// Part 2 drives the real ember_cli / stub as subprocesses (fork + execv, with a
// timeout) and checks each fixed host path ends the way it must:
//   F0/F42/F120  run / --tick / pipe / --load-em / bundle refuse an entry whose
//                signature does not match the thunk (exit 2, no call);
//   decl-by-slot a namespaced `Ns::main` declared first no longer decides
//                the real `main`'s return convention;
//   F15/F43      a >= 4 GiB global is rejected instead of wrapping the block;
//   F145         pipe stages calling through fn references work (no freed
//                allowlist);
//   F147         bench / --tick refill the budget per outer call;
//   F118         an emit-em runaway loop is STOPPED under --load-em (it used
//                to run forever);
//   F90/F117     a script `link` cannot load raw native .em without
//                --allow-raw-em, nor escape its directory without
//                --link-any-path;
//   F140         --pass-seed without --profile is a usage error;
//   F160         `ember test` no longer accepts a compile failure for
//                `expect: 2` or a `return 70` for runtime_trap_*;
//   F89/F148     bundles run on macOS/Linux and keep namespaced calls apart.
// Repair pass (R-items):
//   R1/R13       two globals sharing a bare name fail the host layout, and
//                register_host_globals never overwrites a key;
//   R5/R8        compiler-generated lambda / coroutine bodies are never host
//                entries (pipe `m::__lambda_0`, a yielding main);
//   R2/R9        the bundler checks the entry AFTER sema (typed-enum return);
//   R17          the --tick thread and bench attach the precise GC;
//   R3           `ember test --strict-expect` judges the full return value;
//   R6           emit-em exports a namespaced fn only as `Ns::f`;
//   R11          `--load-em --fn <unknown>` is an error, not the entry slot;
//   R12          emit-em warns about an entry no host can call;
//   R19          a re-emitted v5 IR module loaded by the CLI is budget/depth
//                metered (exit 70; it used to hang / SIGSEGV);
//   R22          `// expect-error:` / `// expect-error-count:` are enforced.
// Round 2:
//   RC54         unjoined thread_spawn workers are joined before teardown
//                (the host used to free code/context under them: SIGSEGV),
//                and deep 30 KB-frame recursion traps (70) on main and --tick
//                instead of overflowing the native stack (139 / 138);
//   RC68         emit-em writes v5 ThinIR that every loader re-emits with
//                its own guards (runaway loop / OOB under --load-em: 70, was
//                SIGILL 132), loadable under --deny-raw-em and by a script
//                link without --allow-raw-em;
//   RC20/RC60    a v5 module whose recorded signature lies about its IR is
//                refused by --load-em and pipe;
//   TC21/41/85   `ember test` honours `// expect-trap:` and `// flags:`;
//   TC54         a `*_sema_error*` file is a sema-failure test (no Run-oracle
//                carve-out accepting any compile failure for `expect: 2`);
//   TC6          the host layout never gives a global less room than the
//                initializer's global_value_bytes();
//   RC13/F92     vst_dsp_harness resolves (aggregate) globals.
// Round-2 repair:
//   R2-1         --load-em / pipe / the bundle stub take the called pointer
//                and the K5-checked slot from one decision and never call a
//                coroutine body (a yielding main + tampered entry_slot ran a
//                struct-returning fn unchecked: SIGSEGV).
// Round 3:
//   RV16         `ember test` honours a permission-widening `// flags: --ffi`
//                only with the operator's --trust-test-flags (a test file
//                granted itself PERM_FFI, i.e. call_raw: child 139 / runner
//                crash under --in-process); --gc-env stays automatic;
//   FX39         no file name grants a compile-failure carve-out (TC54);
//   FX17         game_host clamps max_call_depth to its stack (deep 30 KB
//                frames: StackOverflow trap, was SIGSEGV 139), and ember_cli
//                big-frame recursion from main traps 70;
//   R3-1         game_host keeps the full 512-call depth (it runs on a
//                host_script_stack_bytes(512) thread): small-frame recursion
//                200 deep runs (the main-thread clamp trapped past ~57);
//   RV20         `--load-em --fn main` naming a yielding main is refused.
// Round 3b:
//   RV-runtime-10  pipe / live / run --load-em meter a script's GC work
//                (ext_gc charges and refuses against the context they now
//                declare as tls_worker_context): 40 collects over a 4M-element
//                array store trap "budget exceeded" (was ~1.6e8 units of
//                unmetered collector work, then the stage returned 7);
//   CX-26        `--load-em --fn __lambda_0` says "lambda body" (was "not
//                found").
#include "../src/lifecycle.hpp"
#include "../src/codegen.hpp"
#include "../src/em_file.hpp"
#include "../src/em_writer.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/thin_ir_ser.hpp"
#include "../src/thin_lower.hpp"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace ember;

static int g_fail = 0;
static void check(bool ok, const std::string& what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_fail;
}

// ---------------------------------------------------------------- part 1 --
static Type prim(Prim p) { Type t; t.prim = p; return t; }
static std::shared_ptr<Type> sp(const Type& t) { return std::make_shared<Type>(t); }
static Type arr(const Type& e, uint32_t n) { Type t; t.prim = e.prim; t.elem = sp(e); t.array_len = n; return t; }
static Type slice(const Type& e) { Type t; t.is_slice = true; t.elem = sp(e); return t; }

static void unit_signature() {
    const Type i64 = prim(Prim::I64), u64 = prim(Prim::U64), i32 = prim(Prim::I32);
    const Type v = Type{}, b = prim(Prim::Bool), f64 = prim(Prim::F64);
    Type handle = i64; handle.is_fn_handle = true; handle.has_recorded_sig = true;
    Type lambda = i64; lambda.is_lambda = true;
    Type strct; strct.struct_name = "Big";
    Type en = i32; en.enum_name = "Color";
    std::string why;
    check(host_signature_ok({}, i64, HostThunk::Void), "K5: fn() -> i64 is Void-callable");
    check(host_signature_ok({}, v, HostThunk::Void), "K5: fn() -> void is Void-callable");
    check(host_signature_ok({}, b, HostThunk::Void), "K5: fn() -> bool is Void-callable");
    check(host_signature_ok({}, en, HostThunk::Void), "K5: fn() -> typed enum is Void-callable");
    check(!host_signature_ok({i64}, i64, HostThunk::Void, &why) && !why.empty(),
          "K5: fn(i64) is NOT Void-callable (with a reason)");
    check(!host_signature_ok({i64, slice(i64)}, i64, HostThunk::Void), "K5: fn(i64, i64[]) rejected");
    check(!host_signature_ok({}, f64, HostThunk::Void), "K5: float return rejected (v0/xmm0 unread)");
    check(!host_signature_ok({}, strct, HostThunk::Void), "K5: struct return rejected (hidden pointer)");
    check(!host_signature_ok({}, slice(i64), HostThunk::Void), "K5: slice return rejected");
    check(!host_signature_ok({}, handle, HostThunk::Void), "K5: fn-handle return rejected");
    check(!host_signature_ok({}, lambda, HostThunk::Void), "K5: lambda return rejected");
    check(host_signature_ok({i64}, i64, HostThunk::PipeStage), "K5: fn(i64) -> i64 is a pipe stage");
    check(host_signature_ok({u64}, u64, HostThunk::PipeStage), "K5: fn(u64) -> u64 is a pipe stage");
    check(!host_signature_ok({i64}, v, HostThunk::PipeStage), "K5: void pipe stage rejected");
    check(!host_signature_ok({slice(i64)}, i64, HostThunk::PipeStage), "K5: slice pipe param rejected");
    check(!host_signature_ok({handle}, i64, HostThunk::PipeStage), "K5: fn-handle pipe param rejected");
    check(!host_signature_ok({i32}, i64, HostThunk::PipeStage), "K5: narrow int pipe param rejected");
    check(!host_signature_ok({en}, i64, HostThunk::PipeStage), "K5: typed-enum pipe param rejected");
    check(!host_signature_ok({i64, i64}, i64, HostThunk::PipeStage), "K5: 2-param pipe stage rejected");
    check(host_signature_ok({i64}, v, HostThunk::I64Arg), "K5: fn(i64) -> void is a routine");
    check(host_signature_ok({i64, i64}, v, HostThunk::I64I64), "K5: fn(i64, i64) -> void is I64I64");
}

static GlobalDecl global(const std::string& name, const Type& t) {
    GlobalDecl g; g.name = name; g.ty = sp(t); return g;
}

static void unit_layout() {
    const Type i64 = prim(Prim::I64), u8 = prim(Prim::U8);
    {
        Program p;
        p.globals.push_back(global("a", i64));
        p.globals.push_back(global("b", u8));
        p.globals.push_back(global("c", arr(i64, 3)));
        p.globals.push_back(global("s", slice(i64)));
        StructLayoutTable st;
        HostGlobalsLayout L;
        bool ok = compute_host_globals_layout(p, st, L);
        check(ok && L.offsets["a"] == 0 && L.offsets["b"] == 8 && L.offsets["c"] == 16 &&
              L.sizes["c"] == 24 && L.offsets["s"] == 40 && L.sizes["s"] == 16 && L.total_size == 56,
              "K6: small layout unchanged (0/8/16/40, total 56)");
    }
    {
        Program p;  // 2^29 * 8 = 2^32 bytes: used to wrap to a 0-byte global
        p.globals.push_back(global("w", arr(i64, 536870912u)));
        p.globals.push_back(global("t", i64));
        StructLayoutTable st; HostGlobalsLayout L; std::string err;
        check(!compute_host_globals_layout(p, st, L, &err) && !err.empty(),
              "K6: a 4 GiB global is rejected (no uint32 wrap)");
    }
    {
        Program p;  // each under 4 GiB, total wraps past 2^32
        p.globals.push_back(global("g1", arr(i64, 268435455u)));
        p.globals.push_back(global("g2", arr(i64, 268435455u)));
        p.globals.push_back(global("g3", arr(i64, 3)));
        StructLayoutTable st; HostGlobalsLayout L;
        check(!compute_host_globals_layout(p, st, L), "K6: a wrapping multi-global total is rejected");
    }
    {
        Program p;  // a struct element: 1 MiB struct x 4096 = 4 GiB
        Type big; big.struct_name = "Big";
        p.globals.push_back(global("w", arr(big, 4096)));
        StructLayoutTable st; StructLayout sl; sl.size = 1048576; st["Big"] = sl;
        HostGlobalsLayout L;
        check(!compute_host_globals_layout(p, st, L), "K6: a 4 GiB array-of-struct global is rejected");
    }
    {
        Program p;  // exactly the 64 MiB cap is accepted; one more slot is not
        p.globals.push_back(global("w", arr(i64, 8u * 1024u * 1024u)));
        StructLayoutTable st; HostGlobalsLayout L;
        check(compute_host_globals_layout(p, st, L) && L.total_size == HOST_MAX_GLOBALS_BYTES,
              "K6: a block of exactly 64 MiB is accepted");
        p.globals.push_back(global("x", i64));
        check(!compute_host_globals_layout(p, st, L), "K6: 64 MiB + 8 bytes is rejected");
    }
}

// TC6: every global's slot (and every slice backing element stride) is at
// least what globals.hpp's initializer writes for it (global_value_bytes).
static void unit_tc6_value_bytes() {
    const Type i64 = prim(Prim::I64), u8 = prim(Prim::U8), i32 = prim(Prim::I32), f32 = prim(Prim::F32);
    Type st; st.struct_name = "S";                      // by-value struct (prim Void)
    Type str = i64; str.struct_name = "string";        // opaque handle type
    Type handle = i64; handle.is_fn_handle = true;
    Type lambda = i64; lambda.is_lambda = true;
    StructLayoutTable layouts; StructLayout sl; sl.size = 12; layouts["S"] = sl;
    const std::vector<std::pair<const char*, Type>> types = {
        {"i64", i64}, {"u8", u8}, {"i32", i32}, {"f32", f32}, {"struct S", st},
        {"string", str}, {"fn handle", handle}, {"lambda", lambda},
        {"u8[5]", arr(u8, 5)}, {"S[3]", arr(st, 3)}, {"i64[]", slice(i64)}, {"S[]", slice(st)}};
    bool all = true;
    Program p;
    for (const auto& [name, t] : types) {
        uint64_t host = 0;
        const bool ok = host_value_bytes_checked(&t, &layouts, HOST_MAX_GLOBALS_BYTES, host);
        const size_t gv = global_value_bytes(&t, &layouts);
        if (!ok || host < gv) { all = false; std::printf("  TC6: %s host=%llu gv=%zu\n", name, (unsigned long long)host, gv); }
        GlobalDecl g; g.name = std::string("g_") + std::to_string(p.globals.size());
        g.ty = std::make_shared<Type>(t);
        p.globals.push_back(std::move(g));
    }
    check(all, "TC6: host_value_bytes_checked >= global_value_bytes for every global type");
    HostGlobalsLayout L; std::string err;
    bool fits = compute_host_globals_layout(p, layouts, L, &err);
    for (const auto& g : p.globals)
        fits = fits && L.sizes.count(g.name) && L.sizes.at(g.name) >= global_value_bytes(g.ty.get(), &layouts);
    check(fits, "TC6: every laid-out slot holds the initializer's global_value_bytes extent");
}

// R5/R8: compiler-generated bodies are never host entries, whatever they
// look like after sema prepends `__env`.
static void unit_generated_bodies() {
    const Type i64 = prim(Prim::I64);
    std::string why;
    FuncDecl lam;
    lam.name = "__lambda_0"; lam.is_lambda = true; lam.ret = sp(i64);
    Param env; env.name = "__env"; env.ty = sp(i64);
    lam.params.push_back(env);
    check(!host_signature_ok(lam, HostThunk::PipeStage, &why) && why.find("lambda") != std::string::npos,
          "R5: a lambda body (fn(__env: i64) -> i64) is not a pipe stage");
    check(!host_signature_ok(lam, HostThunk::I64Arg), "R5: a lambda body is not a routine");
    FuncDecl co;
    co.name = "gen"; co.is_coroutine = true; co.ret = sp(i64);
    check(!host_signature_ok(co, HostThunk::Void, &why) && why.find("coroutine") != std::string::npos,
          "R8: a coroutine body is not a Void entry");
    FuncDecl plain;
    plain.name = "f"; plain.ret = sp(i64);
    check(host_signature_ok(plain, HostThunk::Void), "R8: a plain fn() -> i64 is still a Void entry");
    AnnotatedFn af; af.ret = i64; af.is_coroutine = true;
    check(!host_signature_ok(af, HostThunk::Void), "R8: an annotated coroutine body is refused");
}

// R1/R13 (lifted): globals are keyed by their QUALIFIED name (`Ns::x`, bare `x`
// at top level), so same-named globals in different namespaces get distinct,
// non-overlapping slots; only a true duplicate qualified key fails the layout.
static void unit_ns_globals() {
    const Type i64 = prim(Prim::I64);
    {
        Program p;  // `global x: i64[1000]` + `namespace Ns { global x: i64[1] }`
        p.globals.push_back(global("x", arr(i64, 1000)));
        GlobalDecl g = global("x", arr(i64, 1)); g.ns = "Ns";
        p.globals.push_back(std::move(g));
        StructLayoutTable st; HostGlobalsLayout L; GlobalsBlock gb; std::string err;
        const bool ok = compute_host_globals_layout(p, st, L, &err) &&
                        register_host_globals(p, L, gb, &err);
        check(ok && gb.offsets.at("x") == 0 && gb.sizes.at("x") == 8000 &&
              gb.offsets.at("Ns::x") == 8000 && gb.sizes.at("Ns::x") == 8 &&
              L.total_size == 8008 && gb.index.at("x") == 0 && gb.index.at("Ns::x") == 1,
              "R1: x and Ns::x get distinct, non-overlapping slots (was: aliased, out-of-block)");
    }
    {
        Program p;  // a bare `v` is not an alias of Ns::v any more
        p.globals.push_back(global("a", i64));
        GlobalDecl g = global("v", arr(i64, 4)); g.ns = "Ns";
        p.globals.push_back(std::move(g));
        StructLayoutTable st; HostGlobalsLayout L; GlobalsBlock gb; std::string err;
        const bool ok = compute_host_globals_layout(p, st, L, &err) &&
                        register_host_globals(p, L, gb, &err);
        check(ok && gb.offsets.at("Ns::v") == 8 && gb.sizes.at("Ns::v") == 32 &&
              gb.index.at("Ns::v") == 1 && gb.offsets.at("a") == 0 &&
              !gb.offsets.count("v") && !gb.offsets.count("Ns::a"),
              "R13: register_host_globals keys a namespaced global only by its qualified name");
        GlobalsBlock again = gb;
        check(!register_host_globals(p, L, again, &err) && err.find("already registered") != std::string::npos,
              "R13: register_host_globals never overwrites an existing key");
    }
    {
        Program p;  // a true duplicate qualified key still fails closed
        GlobalDecl g1 = global("x", i64); g1.ns = "Ns";
        GlobalDecl g2 = global("x", i64); g2.ns = "Ns";
        p.globals.push_back(std::move(g1)); p.globals.push_back(std::move(g2));
        StructLayoutTable st; HostGlobalsLayout L; std::string err;
        check(!compute_host_globals_layout(p, st, L, &err) && err.find("more than once") != std::string::npos,
              "R1: a duplicate Ns::x fails the layout");
    }
    {
        // Same-named slice globals in A, B, and top-level get distinct headers
        // AND distinct backing_offsets, and eval_global_initializers bakes each
        // into its own backing region without aliasing.
        auto make_slice_lit = [](std::initializer_list<int64_t> vals) {
            auto al = std::make_unique<ArrayLit>();
            for (int64_t v : vals) {
                auto lit = std::make_unique<IntLit>();
                lit->v = v;
                al->elements.push_back(std::move(lit));
            }
            return al;
        };
        Type sl_i64; sl_i64.is_slice = true; sl_i64.elem = std::make_shared<Type>(i64);
        Type i32 = prim(Prim::I32);
        Type sl_i32; sl_i32.is_slice = true; sl_i32.elem = std::make_shared<Type>(i32);
        Program p;
        GlobalDecl g0 = global("s", sl_i64); g0.init = make_slice_lit({11, 22});
        GlobalDecl g1 = global("s", sl_i32); g1.ns = "A"; g1.init = make_slice_lit({33, 44, 55});
        GlobalDecl g2 = global("s", sl_i64); g2.ns = "B"; g2.init = make_slice_lit({66});
        p.globals.push_back(std::move(g0));
        p.globals.push_back(std::move(g1));
        p.globals.push_back(std::move(g2));
        StructLayoutTable st; HostGlobalsLayout L; GlobalsBlock gb; std::string err;
        const bool ok = compute_host_globals_layout(p, st, L, &err) &&
                        register_host_globals(p, L, gb, &err);
        std::vector<uint8_t> bytes(size_t(L.total_size), 0);
        GlobalInitCtx gic{bytes, gb.index, gb.types};
        gic.offsets = &gb.offsets; gic.sizes = &gb.sizes;
        gic.backing_offsets = &L.backing_offsets; gic.structs = &st;
        const size_t baked = ok ? eval_global_initializers(p, gic) : 0;
        auto read_u64 = [&](size_t off) {
            uint64_t v = 0; std::memcpy(&v, bytes.data() + off, 8); return v;
        };
        auto read_i32 = [&](size_t off) {
            int32_t v = 0; std::memcpy(&v, bytes.data() + off, 4); return v;
        };
        const bool headers_ok = ok && baked == 3 &&
            L.backing_offsets.at("s") != L.backing_offsets.at("A::s") &&
            L.backing_offsets.at("A::s") != L.backing_offsets.at("B::s") &&
            read_u64(gb.offsets.at("s") + 8) == 2 &&
            read_u64(gb.offsets.at("A::s") + 8) == 3 &&
            read_u64(gb.offsets.at("B::s") + 8) == 1 &&
            read_u64(L.backing_offsets.at("s")) == 11 &&
            read_u64(L.backing_offsets.at("s") + 8) == 22 &&
            read_i32(L.backing_offsets.at("A::s")) == 33 &&
            read_i32(L.backing_offsets.at("A::s") + 8) == 55 &&
            read_u64(L.backing_offsets.at("B::s")) == 66;
        check(headers_ok,
              "R1: same-named slice globals (s, A::s, B::s) get distinct headers & backings");
    }
}

// R19: an ALL-IR v5 .em of `src` (every fn is_ir=1, re-emitted by the loader).
// `forge` (RC20/RC60): record `forged_params` x i64 -> i64 as EVERY function's
// signature, whatever its IR really takes (a lying module).
// rename_from/rename_to (CX-26): store the record + export row of function
// `rename_from` under `rename_to` (e.g. a reserved `__lambda_N` name the
// parser would refuse in source); calls are by slot, so the IR is unchanged.
static bool write_v5_module(const std::string& src, const std::string& out,
                            bool forge = false, int forged_params = 0,
                            const char* rename_from = nullptr, const char* rename_to = nullptr) {
    auto lr = tokenize(src, "<v5>");
    if (!lr.ok) return false;
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) return false;
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : pr.program.funcs) { slots[fn.name] = si; fn.slot = si++; }
    std::unordered_map<std::string, NativeSig> natives;
    auto layouts = build_struct_layouts(pr.program);
    if (!sema(pr.program, natives, slots, 0, nullptr, &layouts).ok) return false;
    CodeGenCtx ctx;
    ctx.natives = &natives; ctx.script_slots = &slots; ctx.structs = &layouts;
    ctx.enable_ir_backend = true; ctx.use_context_reg = true; ctx.safe_defaults();
    EmModule mod;
    for (auto& fn : pr.program.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        std::vector<uint8_t> blob; std::string e;
        if (!serialize_thin_function(thf, blob, &e)) return false;
        EmFunctionRecord r;
        const std::string rec_name =
            (rename_from && rename_to && fn.name == rename_from) ? std::string(rename_to) : fn.name;
        r.name = rec_name; r.slot_index = uint32_t(fn.slot); r.ir_blob = blob;
        r.signature.ret = fn.ret ? *fn.ret : Type{};
        for (auto& p : fn.params) r.signature.params.push_back(*p.ty);
        if (forge) {
            r.signature.ret = type_i64();
            r.signature.params.assign(size_t(forged_params), type_i64());
        }
        mod.functions.push_back(r);
        mod.name_table.push_back({rec_name, uint32_t(fn.slot)});
    }
    mod.entry_slot = slots.count("main") ? uint32_t(slots["main"]) : 0u;
    std::vector<uint8_t> bytes; std::string e;
    if (!write_em_bytes_v5(mod, bytes, &e)) return false;
    std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),
                                               std::streamsize(bytes.size()));
    return true;
}

// ---------------------------------------------------------------- part 2 --
struct Child { int rc = -1; std::string out; };

// Run argv with stdout+stderr captured; kill after timeout_s (rc = -2).
static Child run(const std::vector<std::string>& args, int timeout_s = 60,
                 const std::string& cwd = std::string()) {
    Child c;
    const fs::path outp = fs::temp_directory_path() /
                          ("ember_fix_hosts_out_" + std::to_string(getpid()) + ".txt");
    pid_t pid = fork();
    if (pid < 0) return c;
    if (pid == 0) {
        int fd = open(outp.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(127);
        // Cross-compiled ctest (CMAKE_CROSSCOMPILING_EMULATOR): a bundled exe
        // is a foreign ELF the kernel cannot exec without binfmt_misc, so
        // prefix ELF targets with $EMBER_TEST_EMULATOR (the ember_cli path is
        // already a /bin/sh launcher). Unset on native runs: no change.
        std::vector<std::string> full;
        bool use_emu = false;
        if (const char* emu = std::getenv("EMBER_TEST_EMULATOR"); emu && *emu) {
            char magic[4] = {};
            if (FILE* f = std::fopen(args[0].c_str(), "rb")) {
                const size_t got = std::fread(magic, 1, 4, f);
                std::fclose(f);
                if (got == 4 && std::memcmp(magic, "\x7f" "ELF", 4) == 0) {
                    use_emu = true;
                    std::string w;
                    for (const char* q = emu;; ++q) {
                        if (*q == ' ' || *q == '\0') { if (!w.empty()) full.push_back(w); w.clear(); }
                        else w += *q;
                        if (*q == '\0') break;
                    }
                }
            }
        }
        full.insert(full.end(), args.begin(), args.end());
        std::vector<char*> av;
        for (const auto& a : full) av.push_back(const_cast<char*>(a.c_str()));
        av.push_back(nullptr);
        // The emulator prefix (e.g. "qemu-aarch64") is a bare name: PATH search
        // only on that path; native runs keep plain execv.
        if (use_emu) execvp(av[0], av.data());
        else         execv(av[0], av.data());
        _exit(127);
    }
    int status = 0;
    bool timed_out = false;
    for (int waited_ms = 0;; waited_ms += 20) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) break;
        if (r < 0 && errno != EINTR) break;
        if (waited_ms >= timeout_s * 1000) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            timed_out = true;
            break;
        }
        usleep(20000);
    }
    if (timed_out) c.rc = -2;
    else if (WIFEXITED(status)) c.rc = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) c.rc = 128 + WTERMSIG(status);
    std::ifstream f(outp);
    std::stringstream ss; ss << f.rdbuf(); c.out = ss.str();
    fs::remove(outp);
    return c;
}

static void write(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

static bool has(const Child& c, const char* s) { return c.out.find(s) != std::string::npos; }

// Round-2 end-to-end checks (see the header). `dir` is a scratch dir.
static void round2_cli_tests(const std::string& cli, const fs::path& dir) {
    auto P = [&](const char* name) { return (dir / name).string(); };

    // ---- RC54 (1): unjoined workers are joined before teardown ----
    write(P("unjoined.ember"),
          "fn slow(x: i64) -> i64 { let mut s: i64 = 0; let mut i: i64 = 0;\n"
          "  while (i < 300000) { s = s + i; i = i + 1; } return 1; }\n"
          "fn main() -> i64 { let a: i64 = thread_spawn(&slow, 0);\n"
          "  let b: i64 = thread_spawn(&slow, 0); return 7; }\n");
    int good = 0; const int kRuns = 15;
    for (int i = 0; i < kRuns; ++i) if (run({cli, "run", P("unjoined.ember")}, 60).rc == 7) ++good;
    check(good == kRuns, "RC54: a script returning with unjoined workers exits 7 every time (" +
                         std::to_string(good) + "/" + std::to_string(kRuns) + "; was ~30% SIGSEGV/SIGABRT)");
    write(P("unjoined_out.ember"),
          "fn w(x: i64) -> i64 { let mut i: i64 = 0; while (i < 100000) { i = i + 1; }\n"
          "  println(\"worker done\"); return 1; }\n"
          "fn main() -> i64 { let a: i64 = thread_spawn(&w, 0); return 3; }\n");
    Child c = run({cli, "run", P("unjoined_out.ember"), "--ffi"}, 60);
    check(c.rc == 3 && has(c, "worker done"), "RC54: the unjoined worker ran to completion before teardown");

    // ---- RC54 (2): deep 30 KB-frame recursion traps, it does not overflow ----
    const char* deep_rec =
        "fn rec(n: i64) -> i64 { let mut a: u8[30000]; a[0] = 1 as u8; a[29999] = 1 as u8;\n"
        "  if (n == 0) { return 0; } return rec(n - 1) + (a[0] as i64) + (a[29999] as i64) - 1; }\n";
    write(P("deep_main.ember"), std::string(deep_rec) + "fn main() -> i64 { let r: i64 = rec(100000); return 5; }\n");
    c = run({cli, "run", P("deep_main.ember")}, 60);
    check(c.rc == 70 && has(c, "stack overflow"), "RC54: 30 KB-frame recursion on the run thread traps 70 (was 139)");
    write(P("deep_tick.ember"), std::string(deep_rec) +
          "@entry\nfn main() -> i64 { return 1; }\n@on_tick\nfn t() -> i64 { let r: i64 = rec(100000); return 0; }\n");
    c = run({cli, "run", P("deep_tick.ember"), "--tick", "--tick-count", "2", "--tick-interval", "1"}, 60);
    check(c.rc == 70 && has(c, "stack overflow"), "RC54: 30 KB-frame recursion in a --tick callback traps 70 (was 138)");
    write(P("rec505.ember"), "fn rec(n: i64) -> i64 { if (n == 0) { return 0; } return rec(n - 1) + 1; }\n"
                             "fn main() -> i64 { return rec(505) - 500; }\n");
    c = run({cli, "run", P("rec505.ember")}, 60);
    check(c.rc == 5, "RC54: the 512-call depth limit is unchanged for small frames (rec(505) runs)");

    // ---- RC68: emit-em writes re-emittable v5 IR ----
    write(P("e_ok.ember"), "global g : i64[3] = [5, 6, 7];\nfn f(x: i64) -> i64 { return x * 2 + g[2]; }\n"
                           "fn main() -> i64 { return f(21) - 7; }\n");
    write(P("e_loop.ember"), "fn main() -> i64 { let mut i: i64 = 0; while (true) { i = i + 1; } return i; }\n");
    write(P("e_oob.ember"), "fn ld(i: i64) -> i64 { let a: i64[2] = [1, 2]; return a[i]; }\n"
                            "fn main() -> i64 { return ld(5); }\n");
    Child e1 = run({cli, "emit-em", P("e_ok.ember"), P("e_ok.em")});
    Child e2 = run({cli, "emit-em", P("e_loop.ember"), P("e_loop.em")});
    Child e3 = run({cli, "emit-em", P("e_oob.ember"), P("e_oob.em")});
    check(e1.rc == 0 && has(e1, "(v5,") && e2.rc == 0 && has(e2, "(v5,") && e3.rc == 0 && has(e3, "(v5,"),
          "RC68: emit-em writes v5 IR modules");
    Child l1 = run({cli, "run", "--load-em", P("e_ok.em"), "--allow-unsigned-em", "--deny-raw-em"}, 60);
    Child l2 = run({cli, "run", "--load-em", P("e_loop.em"), "--allow-unsigned-em"}, 60);
    Child l3 = run({cli, "run", "--load-em", P("e_oob.em"), "--allow-unsigned-em"}, 60);
    check(l1.rc == 42 && l2.rc == 70 && has(l2, "budget") && l3.rc == 70 && has(l3, "bounds"),
          "RC68: emitted IR loads under --deny-raw-em (42); runaway loop and OOB trap 70 (were SIGILL 132)");
    // Nobody signed these files: without a flag no way of loading takes them,
    // and raw code is not let in by the flag for IR.
    write(P("e_ok.pipe"), "module m e_ok.em\nstage m::f\ninput 1 2\n");
    Child u1 = run({cli, "run", "--load-em", P("e_ok.em")}, 60);
    Child u2 = run({cli, "run", "--load-em", P("e_ok.em"), "--backend", "interp"}, 60);
    Child u3 = run({cli, "pipe", P("e_ok.pipe")}, 60);
    Child u4 = run({cli, "pipe", P("e_ok.pipe"), "--allow-unsigned-em"}, 60);
    check(u1.rc == 2 && has(u1, "--allow-unsigned-em") && u2.rc == 2 && has(u2, "--allow-unsigned-em") &&
          u3.rc == 2 && has(u3, "--allow-unsigned-em") && has(u4, "pipe result sum"),
          "an unsigned IR module is refused by --load-em (both back ends) and pipe unless --allow-unsigned-em");
    Child e4 = run({cli, "emit-em", P("e_ok.ember"), P("e_raw.em"), "--passes", "constprop"});
    Child r1 = run({cli, "run", "--load-em", P("e_raw.em"), "--allow-unsigned-em"}, 60);
    Child r2 = run({cli, "run", "--load-em", P("e_raw.em"), "--allow-raw-em"}, 60);
    Child r3 = run({cli, "run", "--load-em", P("e_raw.em"), "--allow-raw-em", "--deny-raw-em"}, 60);
    check(e4.rc == 0 && r1.rc == 2 && has(r1, "--allow-raw-em") && r2.rc == 42 && r3.rc == 2,
          "a raw module needs --allow-raw-em, and --deny-raw-em wins over it");
    write(P("e_user.ember"), "link \"e_ok.em\" as l;\nfn main() -> i64 { return l::f(1) + 33; }\n");
    c = run({cli, "run", P("e_user.ember")}, 60);
    check(c.rc == 2 && has(c, "--allow-unsigned-em"),
          "D1(d): a script link of an unsigned v5 .em is refused by default");
    c = run({cli, "run", P("e_user.ember"), "--allow-unsigned-em"}, 60);
    check(c.rc == 42, "RC68/D1(d): a script links an emitted v5 module with --allow-unsigned-em (no --allow-raw-em)");

    // ---- RC20/RC60: a v5 signature that lies about its IR is refused ----
    const bool forged =
        write_v5_module("fn main(s: i64[]) -> i64 { return s[0] & 0x7f; }\n", P("forged_main.em"), true, 0) &&
        write_v5_module("fn st(s: i64[]) -> i64 { return s[0] & 0x7f; }\n", P("forged_stage.em"), true, 1);
    check(forged, "RC20: forged-signature v5 fixtures written");
    if (forged) {
        c = run({cli, "run", "--load-em", P("forged_main.em"), "--allow-unsigned-em"}, 60);
        check(c.rc == 2 && has(c, "does not match its recorded signature"),
              "RC20: --load-em refuses a v5 entry whose recorded fn() -> i64 hides a slice param");
        write(P("forged.pipe"), "module m forged_stage.em\nstage m::st\ninput 4096 1\n");
        c = run({cli, "pipe", P("forged.pipe"), "--allow-unsigned-em"}, 60);
        check(c.rc == 2 && has(c, "does not match its recorded signature") && !has(c, "] ->"),
              "RC20: pipe refuses a v5 stage whose recorded fn(i64) -> i64 hides a slice param");
    }

    // ---- TC21 / TC41 / TC85: `ember test` directives ----
    const fs::path td = dir / "directives";
    const char* oob = "fn ld(i: i64) -> i64 { let a: i64[2] = [1, 2]; return a[i]; }\nfn main() -> i64 { return ld(5); }\n";
    write((td / "runtime_trap_a_right.ember").string(), std::string("// expect-trap: bounds check\n") + oob);
    write((td / "runtime_trap_b_wrong.ember").string(), std::string("// expect-trap: budget exceeded\n") + oob);
    write((td / "runtime_trap_c_budget.ember").string(),
          "// expect-trap: bounds check\nfn main() -> i64 { let mut i: i64 = 0; while (true) { i = i + 1; } return 0; }\n");
    write((td / "valid_d_ffi.ember").string(), "// flags: --ffi\n// expect: 7\nfn main() -> i64 { let e: i64 = file_exists(\"/\"); println(\"\"); return 7 + e - e; }\n");
    // print needs no flag any more, so the no-ffi fixture uses a file native
    write((td / "valid_e_noffi.ember").string(), "// expect: 7\nfn main() -> i64 { let e: i64 = file_exists(\"/\"); println(\"\"); return 7 + e - e; }\n");
    write((td / "valid_f_gc.ember").string(),
          "// flags: --gc-env\n// expect: 41\nfn main() -> i64 { let k: i64 = 40; let f = fn() -> i64 { return k; };\n"
          "  if (gc_live() >= 1) { return f() + 1; } return 1; }\n");
    write((td / "valid_g_bogus.ember").string(), "// flags: --bogus\n// expect: 1\nfn main() -> i64 { return 1; }\n");
    // --trust-test-flags: the operator lets the files' `// flags: --ffi`
    // widen permissions (RV16; without it valid_d_ffi fails unrun, see the
    // round-3 section).
    c = run({cli, "test", td.string(), "--trust-test-flags"}, 120);
    check(c.rc == 1 && has(c, "ok 1 - runtime_trap_a_right") && has(c, "not ok 2 - runtime_trap_b_wrong") &&
          has(c, "not ok 3 - runtime_trap_c_budget") && has(c, "ok 4 - valid_d_ffi") &&
          has(c, "not ok 5 - valid_e_noffi") && has(c, "ok 6 - valid_f_gc") &&
          has(c, "not ok 7 - valid_g_bogus") && has(c, "3/7 passed"),
          "TC21/TC41/TC85: expect-trap pins the trap; flags --ffi (operator-trusted) / --gc-env are honoured; an unknown flag fails");

    // ---- TC54 / FX39: no compile-failure carve-out, and no name grants one ----
    // The misnamed fixture is now sema_invalid_switch_fallthrough_into_case,
    // so the temporary `*_sema_error*` name rule is gone: such a file is
    // classified like any other. With `expect: 2` it is a Run test, so a
    // compile failure is `not ok` (it never satisfies `expect: 2`), and a run
    // that returns 2 is ok.
    const fs::path sd = dir / "sema_error_names";
    write((sd / "valid_a_real_sema_error.ember").string(),
          "// expect: 2\nfn main() -> i64 { let x: i64 = 1; let mut r: i64 = 0;\n"
          "  switch (x) { case 1: r = 10; case 2: r = 20; break; default: break; } return r; }\n");
    write((sd / "valid_b_runs_sema_error.ember").string(), "// expect: 2\nfn main() -> i64 { return 2; }\n");
    c = run({cli, "test", sd.string()}, 60);
    check(c.rc == 1 && has(c, "not ok 1 - valid_a_real_sema_error") && has(c, "did not compile/run") &&
          has(c, "ok 2 - valid_b_runs_sema_error") && !has(c, "not ok 2"),
          "TC54/FX39: `expect: 2` is never met by a compile failure, whatever the file name");

    // ---- RC13/F92: vst_dsp_harness resolves aggregate globals ----
    const fs::path harness = fs::path(cli).parent_path() / "vst_dsp_harness";
    const fs::path scripts = fs::path(__FILE__).parent_path().parent_path() / "examples" / "scripts";
    if (fs::exists(harness) && fs::exists(scripts / "gain_plugin.ember")) {
        std::ifstream in(scripts / "gain_plugin.ember");
        std::stringstream ss; ss << in.rdbuf();
        std::string gain = ss.str();
        const std::string fn_kw = "@realtime\nfn process";
        const std::string store = "audio_store_sample(ctx, ch, i, s * gain);";
        const size_t a = gain.find(fn_kw), b = gain.find(store);
        if (a != std::string::npos && b != std::string::npos) {
            gain.replace(b, store.size(),
                         "audio_store_sample(ctx, ch, i, s * gain * ((g_unity.hi as i64 * g_one[1]) as f32));");
            gain.insert(a, "struct Pair { lo: i32; hi: i32; }\nglobal g_unity : Pair = Pair { lo: 0, hi: 1 };\n"
                           "global g_one : i64[3] = [0, 1, 0];\n");
            write(P("gain_globals.ember"), gain);
            c = run({harness.string(), P("gain_globals.ember"), (scripts / "delay_plugin.ember").string()}, 120);
            check(c.rc == 0 && has(c, "headless DSP harness: PASS"),
                  "RC13/F92: vst_dsp_harness lays out and resolves struct/array globals (was a compile failure)");
        } else {
            check(false, "RC13: gain_plugin.ember no longer has the expected shape");
        }
    } else {
        std::printf("(vst_dsp_harness or examples/scripts not found: RC13 harness check skipped)\n");
    }
}

// Copy the .em `in` to `out` with the header's entry_slot (offset 24, see
// em_file.hpp; little-endian) replaced: a tampered module.
static bool patch_em_entry_slot(const std::string& in, const std::string& out, uint32_t slot) {
    std::ifstream f(in, std::ios::binary);
    std::stringstream ss; ss << f.rdbuf();
    std::string b = ss.str();
    if (b.size() < EM_HEADER_SIZE) return false;
    for (int i = 0; i < 4; ++i) b[size_t(24 + i)] = char((slot >> (8 * i)) & 0xff);
    std::ofstream(out, std::ios::binary).write(b.data(), std::streamsize(b.size()));
    return true;
}

// Round-2 repair (R2-1 / RC59 follow-up): the --load-em host, the pipe's .em
// stage table and the bundle stub take the called pointer and the checked
// slot from ONE decision, and never call a coroutine body.
static void round2_repair_cli_tests(const std::string& cli, const std::string& stub, const fs::path& dir) {
    auto P = [&](const char* name) { return (dir / name).string(); };

    // A yielding `main` (slot 0) is in the export table; the header's
    // entry_slot is tampered to name foo (slot 1), which returns a struct
    // through x8/the hidden result pointer. --load-em used to check main's
    // `() -> i64` and then call foo through entry(): SIGSEGV (139).
    write(P("r2co.ember"), "struct P { a: i64; b: i64; c: i64; }\n"
                           "fn main() -> i64 { yield 5; return 9; }\n"
                           "fn foo() -> P { let p: P = P { a: 1, b: 2, c: 3 }; return p; }\n");
    write(P("r2noco.ember"), "struct P { a: i64; b: i64; c: i64; }\n"
                             "fn main() -> i64 { return 9; }\n"
                             "fn foo() -> P { let p: P = P { a: 1, b: 2, c: 3 }; return p; }\n");
    Child e1 = run({cli, "emit-em", P("r2co.ember"), P("r2co.em")});
    Child e2 = run({cli, "emit-em", P("r2noco.ember"), P("r2noco.em")});
    const bool fx = e1.rc == 0 && e2.rc == 0 &&
                    patch_em_entry_slot(P("r2co.em"), P("r2co_foo.em"), 1) &&
                    patch_em_entry_slot(P("r2noco.em"), P("r2noco_foo.em"), 1);
    check(fx, "R2-1: tampered entry_slot fixtures written");
    if (fx) {
        Child c = run({cli, "run", "--load-em", P("r2co_foo.em"), "--allow-unsigned-em"}, 60);
        check(c.rc == 2 && has(c, "coroutine body"),
              "R2-1: a yielding exported main is refused, not replaced by the tampered entry slot (was 139)");
        c = run({cli, "run", "--load-em", P("r2co_foo.em"), "--allow-unsigned-em", "--deny-raw-em"}, 60);
        check(c.rc == 2 && has(c, "coroutine body"), "R2-1: same under --deny-raw-em (all-IR module; was 139)");
        c = run({cli, "run", "--load-em", P("r2co_foo.em"), "--allow-unsigned-em", "--fn", "foo"}, 60);
        check(c.rc == 2 && has(c, "not returned in the GP register"), "R2-1: --fn foo is still refused by K5");
        c = run({cli, "run", "--load-em", P("r2noco_foo.em"), "--allow-unsigned-em"}, 60);
        check(c.rc == 9, "R2-1: control - a non-yielding exported main runs (9) whatever the entry slot says");
    }

    // No exported `main`: the default falls back to the RECORDED entry slot
    // and checks THAT slot (a coroutine body there is named as such).
    write(P("r2entry.ember"), "fn start() -> i64 { yield 1; return 3; }\n@entry\nfn ok() -> i64 { return 4; }\n");
    Child e3 = run({cli, "emit-em", P("r2entry.ember"), P("r2entry.em")});
    const bool fy = e3.rc == 0 && patch_em_entry_slot(P("r2entry.em"), P("r2entry_co.em"), 0);
    check(fy, "R2-1: entry-slot fallback fixtures written");
    if (fy) {
        Child c = run({cli, "run", "--load-em", P("r2entry.em"), "--allow-unsigned-em"}, 60);
        Child d = run({cli, "run", "--load-em", P("r2entry_co.em"), "--allow-unsigned-em"}, 60);
        check(c.rc == 4 && d.rc == 2 && has(d, "recorded entry slot 0") && has(d, "coroutine body"),
              "R2-1: no exported main -> the recorded entry slot runs (4); a coroutine body there is refused");
    }

    // Pipe over a .em module: a coroutine-body stage is not a stage (the
    // stage table walked name_table and called it as fn(i64) -> i64).
    write(P("r2stage.ember"), "fn g(x: i64) -> i64 { yield x; return x + 1; }\n"
                              "fn h(x: i64) -> i64 { return x + 2; }\nfn main() -> i64 { return h(1); }\n");
    Child e4 = run({cli, "emit-em", P("r2stage.ember"), P("r2stage.em")});
    write(P("r2ok.pipe"), "module m r2stage.em\nstage m::h\ninput 1 2\n");
    write(P("r2co.pipe"), "module m r2stage.em\nstage m::g\ninput 1 2\n");
    Child a = run({cli, "pipe", P("r2ok.pipe"), "--allow-unsigned-em"}, 60);
    Child b = run({cli, "pipe", P("r2co.pipe"), "--allow-unsigned-em"}, 60);
    check(e4.rc == 0 && a.rc == 7 && b.rc == 2 && has(b, "not found") && !has(b, "] ->"),
          "R2-1: pipe runs a .em stage (7) but never a .em coroutine body (was: ran it, sum 5)");

    // Bundle stub: its entry selection was restructured the same way (one
    // decision for pointer + slot). The stub registers no coroutine natives,
    // so a bundle holding a coroutine body does not load at all; check that
    // the bundled entry, a runtime `--fn` and an unknown `--fn` still behave.
    write(P("r2b.ember"), "fn seven() -> i64 { return 7; }\nfn main() -> i64 { return 3; }\n");
    Child c = run({cli, "bundle", P("r2b.ember"), P("r2b.bundle"), "--stub", stub});
    Child s1 = run({P("r2b.bundle")});
    Child s2 = run({P("r2b.bundle"), "--fn", "seven"});
    Child s3 = run({P("r2b.bundle"), "--fn", "nosuch"});
    check(c.rc == 0 && s1.rc == 3 && s2.rc == 7 && s3.rc == 2 && has(s3, "not found"),
          "R2-1: the bundle stub runs its entry (3), `--fn seven` (7), and refuses an unknown --fn");
    write(P("r2co_b.ember"), "fn g(x: i64) -> i64 { yield x; return x; }\nfn main() -> i64 { return 3; }\n");
    c = run({cli, "bundle", P("r2co_b.ember"), P("r2co_b.bundle"), "--stub", stub});
    s1 = run({P("r2co_b.bundle"), "--fn", "g"});
    check(s1.rc == 2, "R2-1: a bundle holding a coroutine body is never called (refused at load or entry)");
}

// Round 3 (see the header). `dir` is the scratch dir round2_repair_cli_tests
// already populated (its r2co_foo.em is reused).
static void round3_cli_tests(const std::string& cli, const fs::path& dir) {
    auto P = [&](const char* name) { return (dir / name).string(); };

    // ---- RV16: a test file cannot grant itself PERM_FFI ----
    // PERM_FFI also gates call_raw: the header used to let any .ember file
    // under the tested directory jump to an address it chose (child 139, and
    // the whole runner died under --in-process, the only mode on Windows).
    const fs::path fd = dir / "ffi_header";
    write((fd / "valid_a_io.ember").string(),
          "// flags: --ffi\n// expect: 7\nfn main() -> i64 { print_i64(7); println(\"\"); return 7; }\n");
    write((fd / "valid_b_call_raw.ember").string(),
          "// flags: --ffi\n// expect: 0\nfn main() -> i64 { return call_raw(0x41414140, 7); }\n");
    write((fd / "valid_c_gc.ember").string(),
          "// flags: --gc-env\n// expect: 41\nfn main() -> i64 { let k: i64 = 40; let f = fn() -> i64 { return k; };\n"
          "  if (gc_live() >= 1) { return f() + 1; } return 1; }\n");
    for (const char* mode : {"", "--in-process"}) {
        std::vector<std::string> args = {cli, "test", fd.string()};
        if (*mode) args.push_back(mode);
        Child c = run(args, 120);
        check(c.rc == 1 && has(c, "not ok 1 - valid_a_io.ember (`// flags: --ffi` grants PERM_FFI") &&
              has(c, "not ok 2 - valid_b_call_raw.ember (`// flags: --ffi` grants PERM_FFI") &&
              has(c, "--trust-test-flags") && has(c, "ok 3 - valid_c_gc") && !has(c, "not ok 3") &&
              !has(c, "child did not report") && !has(c, "got 139") && has(c, "1/3 passed"),
              std::string("RV16: without --trust-test-flags a `// flags: --ffi` file fails unrun (call_raw never "
                          "reached; was child 139 / runner crash), --gc-env stays automatic") +
              (*mode ? " [--in-process]" : ""));
    }
    {
        const fs::path td = dir / "ffi_trusted";
        write((td / "valid_a_io.ember").string(),
              "// flags: --ffi\n// expect: 7\nfn main() -> i64 { print_i64(7); println(\"\"); return 7; }\n");
        Child c = run({cli, "test", td.string(), "--trust-test-flags"}, 60);
        check(c.rc == 0 && has(c, "ok 1 - valid_a_io") && has(c, "1/1 passed"),
              "RV16: --trust-test-flags (operator opt-in) honours the header");
        write(P("nohdr_call_raw.ember"), "fn main() -> i64 { return call_raw(0x41414140, 7); }\n");
        c = run({cli, "run", P("nohdr_call_raw.ember")}, 60);
        check(c.rc == 2 && has(c, "requires PERM_NATIVE_CODE"), "RV16: control - call_raw without --ffi/--allow-native-code is a sema error (2)");
    }

    // ---- FX17: game_host clamps the depth to its (main-thread) stack ----
    const fs::path game = fs::path(cli).parent_path() / "game_host";
    if (fs::exists(game)) {
        write(P("gh_deep.ember"),
              "fn rec(n: i64) -> i64 { let mut a: u8[30000]; a[0] = 1 as u8; a[29999] = 1 as u8;\n"
              "  if (n == 0) { return 0; } return rec(n - 1) + (a[0] as i64) + (a[29999] as i64) - 1; }\n"
              "@entry\nfn start() { let r: i64 = rec(100000); log(r); }\n@on_tick\nfn tick() { }\n");
        Child c = run({game.string(), P("gh_deep.ember")}, 60);
        check(c.rc != 139 && c.rc >= 0 && c.rc < 128 && has(c, "script trap: stack overflow"),
              "FX17: 30 KB-frame recursion in a game_host @entry is a StackOverflow trap (was SIGSEGV 139; rc=" +
              std::to_string(c.rc) + ")");
        // R3-1: the FX17 fix clamped the depth on the 8 MiB main thread to
        // ~57 worst-case frames, so ordinary recursion deeper than that
        // trapped. game_host now runs on a stack sized for 512 frames. The
        // script does not call log(100), so the run's rc is 1 regardless:
        // assert on the @entry line, not the exit code.
        write(P("gh_sum200.ember"),
              "fn sum(n: i64) -> i64 { if (n == 0) { return 0; } return n + sum(n - 1); }\n"
              "@entry\nfn start() -> i64 { log(sum(200)); return 1; }\n@on_tick\nfn tick() { }\n");
        c = run({game.string(), P("gh_sum200.ember")}, 60);
        check(c.rc >= 0 && c.rc < 128 && has(c, "[PASS] @entry returned >0") && !has(c, "script trap"),
              "R3-1: game_host runs 200-deep small-frame recursion (was a StackOverflow trap past depth ~57; rc=" +
              std::to_string(c.rc) + ")");
        // ... and the full limit is real: ~500 deep runs, past 512 traps
        // cleanly (500/600 rather than the exact 510/511 boundary, so the
        // check does not depend on how a backend counts the entry frame).
        write(P("gh_sum500.ember"),
              "fn sum(n: i64) -> i64 { if (n == 0) { return 0; } return n + sum(n - 1); }\n"
              "@entry\nfn start() -> i64 { log(sum(500)); return 1; }\n@on_tick\nfn tick() { }\n");
        c = run({game.string(), P("gh_sum500.ember")}, 60);
        check(c.rc >= 0 && c.rc < 128 && has(c, "[PASS] @entry returned >0") && !has(c, "script trap"),
              "R3-1: game_host runs 500-deep recursion (rc=" + std::to_string(c.rc) + ")");
        write(P("gh_sum600.ember"),
              "fn sum(n: i64) -> i64 { if (n == 0) { return 0; } return n + sum(n - 1); }\n"
              "@entry\nfn start() -> i64 { log(sum(600)); return 1; }\n@on_tick\nfn tick() { }\n");
        c = run({game.string(), P("gh_sum600.ember")}, 60);
        check(c.rc >= 0 && c.rc < 128 && has(c, "script trap: stack overflow"),
              "R3-1: game_host recursion past depth 512 is a clean StackOverflow trap (rc=" +
              std::to_string(c.rc) + ")");
    } else {
        std::printf("(game_host not found next to ember_cli: FX17 game_host check skipped)\n");
    }
    // ember_cli itself (RC54): recursion through the biggest frames sema +
    // lowering produce for plain statements, called from main.
    {
        std::string src = "fn rec(d: i64) -> i64 {\n    let mut x: i64 = d;\n    let mut s: i64 = 0;\n";
        for (int i = 0; i < 2000; ++i)
            src += "    s = s + (x + (x = " + std::to_string(i % 7) + "));\n";
        src += "    if (d <= 0) { return 1; }\n    return rec(d - 1) + 1;\n}\n"
               "fn main() -> i64 { let r: i64 = rec(100000); return r; }\n";
        write(P("bigframe_rec.ember"), src);
        Child c = run({cli, "run", P("bigframe_rec.ember")}, 120);
        check(c.rc == 70 && has(c, "stack overflow"),
              "FX17: big-frame recursion called from main traps 70 in ember_cli (never 139)");
    }

    // ---- RV20: `--fn main` on the tampered coroutine-main module ----
    if (fs::exists(P("r2co_foo.em"))) {
        Child c = run({cli, "run", "--load-em", P("r2co_foo.em"), "--allow-unsigned-em", "--fn", "main"}, 60);
        check(c.rc == 2 && has(c, "coroutine body"),
              "RV20: --fn main naming a yielding main is refused (never foo, never 139)");
    }
}

// Round 3b (see the header). `dir` is the shared scratch dir.
static void round3b_cli_tests(const std::string& cli, const fs::path& dir) {
    auto P = [&](const char* name) { return (dir / name).string(); };

    // ---- RV-runtime-10: every CLI path meters script GC work ----
    // 40 gc_collect() calls over a 4M-element i64 array store (~4e6 units
    // each) need ~1.6e8 units, past the CLI's 1e8 per-call budget. `run` has
    // always trapped (its context is GC-attached); pipe, live and --load-em
    // had no metered context, so ext_gc neither charged nor refused and the
    // script returned 7. The controls (no collects) show only collection work
    // trips the budget.
    auto gc_body = [](int collects) {
        return std::string("    let q: i64 = gc_new(8);\n    let a: i64 = array_new(8, 4000000);\n"
                           "    array_set_i64(a, 0, q);\n    let mut j: i64 = 0;\n    while (j < ") +
               std::to_string(collects) + ") { gc_collect(); j = j + 1; }\n";
    };
    write(P("gcm_stage.ember"), "fn stage(x: i64) -> i64 {\n" + gc_body(40) + "    return x + 6;\n}\n");
    write(P("gcm_stage0.ember"), "fn stage(x: i64) -> i64 {\n" + gc_body(0) + "    return x + 6;\n}\n");
    write(P("gcm.pipe"), "module m gcm_stage.ember\nstage m::stage\ninput 1 1\n");
    write(P("gcm0.pipe"), "module m gcm_stage0.ember\nstage m::stage\ninput 1 1\n");
    Child c = run({cli, "pipe", P("gcm.pipe")}, 120);
    Child k = run({cli, "pipe", P("gcm0.pipe")}, 120);
    check(c.rc == 70 && has(c, "budget exceeded") && !has(c, "pipe result sum") &&
          k.rc == 7 && has(k, "pipe result sum: 7"),
          "RV-runtime-10: a pipe stage's gc_collect loop is metered (trap 70, was rc 7 unmetered); "
          "control without collects = 7 (rc=" + std::to_string(c.rc) + "/" + std::to_string(k.rc) + ")");
    write(P("gcm_live.ember"), "@on_tick\nfn t() -> i64 {\n" + gc_body(40) + "    return 7;\n}\n");
    write(P("gcm_live0.ember"), "@on_tick\nfn t() -> i64 {\n" + gc_body(0) + "    return 7;\n}\n");
    c = run({cli, "live", P("gcm_live.ember"), "--tick-count", "1", "--tick-interval", "1"}, 120);
    k = run({cli, "live", P("gcm_live0.ember"), "--tick-count", "1", "--tick-interval", "1"}, 120);
    check(c.rc == 70 && has(c, "trap: budget exceeded") && k.rc == 0 && has(k, "tick 1: 7"),
          "RV-runtime-10: an `ember live` tick's gc_collect loop is metered (trap 70, was tick 1: 7); "
          "control = tick 1: 7 (rc=" + std::to_string(c.rc) + "/" + std::to_string(k.rc) + ")");
    write(P("gcm_main.ember"), "fn main() -> i64 {\n" + gc_body(40) + "    return 7;\n}\n");
    write(P("gcm_main0.ember"), "fn main() -> i64 {\n" + gc_body(0) + "    return 7;\n}\n");
    Child e1 = run({cli, "emit-em", P("gcm_main.ember"), P("gcm_main.em")}, 120);
    Child e2 = run({cli, "emit-em", P("gcm_main0.ember"), P("gcm_main0.em")}, 120);
    c = run({cli, "run", "--load-em", P("gcm_main.em"), "--allow-unsigned-em"}, 120);
    k = run({cli, "run", "--load-em", P("gcm_main0.em"), "--allow-unsigned-em"}, 120);
    check(e1.rc == 0 && e2.rc == 0 && c.rc == 70 && has(c, "budget exceeded") && k.rc == 7,
          "RV-runtime-10: run --load-em meters the module's gc_collect loop (trap 70, was rc 7); "
          "control = 7 (rc=" + std::to_string(c.rc) + "/" + std::to_string(k.rc) + ")");
    c = run({cli, "run", P("gcm_main.ember")}, 120);
    check(c.rc == 70 && has(c, "budget exceeded"), "RV-runtime-10: control - `run` (GC-attached) traps too");

    // ---- CX-26: --load-em names a refused lambda body ----
    // emit-em and the bundler refuse modules that create lambdas, so only a
    // crafted v5 module exports a `__lambda_N` record; the loader never hands
    // one out as an entry (RX4: by its synthetic name or its `__env` param),
    // and --load-em now says why instead of "not found".
    if (write_v5_module("fn lam_0() -> i64 { return 3; }\nfn main() -> i64 { return 5; }\n",
                        P("v5lam.em"), false, 0, "lam_0", "__lambda_0")) {
        k = run({cli, "run", "--load-em", P("v5lam.em"), "--allow-unsigned-em"}, 60);
        c = run({cli, "run", "--load-em", P("v5lam.em"), "--allow-unsigned-em", "--fn", "__lambda_0"}, 60);
        check(k.rc == 5 && c.rc == 2 && has(c, "lambda body") && !has(c, "not found"),
              "CX-26: --load-em --fn __lambda_0 is refused as a lambda body (rc=" + std::to_string(k.rc) +
              "/" + std::to_string(c.rc) + ")");
    } else {
        check(false, "CX-26: v5 lambda fixture written");
    }
}

// Repair-pass end-to-end checks (see the header). `dir` is a scratch dir.
static void repair_cli_tests(const std::string& cli, const std::string& stub, const fs::path& dir) {
    auto P = [&](const char* name) { return (dir / name).string(); };

    // ---- R5/R8: generated bodies are not host entries ----
    write(P("lam.ember"), "fn addr(x: i64) -> i64 { return x; }\n"
                          "fn mk() -> i64 { let c: i64 = 7; let l = fn() -> i64 { return c; }; return l(); }\n"
                          "fn main() -> i64 { return mk(); }\n");
    write(P("lam.pipe"), "module m lam.ember\nstage m::addr\nstage m::__lambda_0\ninput 4096 1\n");
    Child c = run({cli, "pipe", P("lam.pipe")});
    check(c.rc == 2 && !has(c, "] ->"),
          "R5: pipe refuses a lambda-body stage before any value flows (was SIGSEGV, env = 4096)");
    write(P("co_main.ember"), "fn main() -> i64 { yield 5; return 9; }\n");
    c = run({cli, "run", P("co_main.ember")});
    check(c.rc == 2 && has(c, "coroutine body"), "R8: a yielding main is not a host entry (was rc 9)");

    // ---- R2/R9: the bundler checks the entry after sema ----
    write(P("en.ember"), "enum Color : i64 { Red = 3, Green = 5 }\nfn main() -> Color { return Color::Green; }\n");
    c = run({cli, "bundle", P("en.ember"), P("en.bundle"), "--stub", stub});
    Child b = run({P("en.bundle")});
    check(c.rc == 0 && b.rc == 5, "R2: a typed-enum entry bundles and runs (5, == ember run)");
    c = run({cli, "bundle", P("lam.ember"), P("lam.bundle"), "--stub", stub, "--fn", "__lambda_0"});
    check(c.rc == 2 && has(c, "lambda body"), "R9: a lambda body is refused as the bundle entry");

    // ---- R3: --strict-expect ----
    const fs::path od = dir / "oracle_mod";
    write((od / "valid_mod.ember").string(), "// expect: 0\nfn main() -> i64 { return 4864; }\n");
    c = run({cli, "test", od.string()});
    check(c.rc == 0 && has(c, "passes only modulo 256"),
          "R3: a modulo-256-only pass is reported by default");
    c = run({cli, "test", od.string(), "--strict-expect"});
    check(c.rc == 1 && has(c, "got 4864"), "R3: --strict-expect fails it on the full value");
    const fs::path sd = dir / "oracle_strict_ok";
    write((sd / "valid_neg.ember").string(), "// expect: -1\nfn main() -> i32 { let x: i32 = -1 as i32; return x; }\n");
    write((sd / "valid_big.ember").string(), "// expect: 2003\nfn main() -> i64 { return 2003; }\n");
    write((sd / "valid_u8.ember").string(), "// expect: 200\nfn main() -> u8 { let x: u8 = 200; return x; }\n");
    c = run({cli, "test", sd.string(), "--strict-expect"});
    check(c.rc == 0 && has(c, "3/3 passed"),
          "R3: --strict-expect normalizes narrow returns (i32 -1, u8 200) and keeps 2003");

    // ---- R22: expect-error annotations ----
    const fs::path ed = dir / "oracle_diag";
    write((ed / "sema_invalid_right.ember").string(),
          "// expect-error: while condition must be bool\n// expect-error-count: 1\n"
          "fn main() -> i64 { while (1) { } return 0; }\n");
    write((ed / "sema_invalid_wrong.ember").string(),
          "// expect-error: case value must be a literal constant\n"
          "fn main() -> i64 { while (1) { } return 0; }\n");
    write((ed / "sema_invalid_count.ember").string(),
          "// expect-error-count: 2\nfn main() -> i64 { while (1) { } return 0; }\n");
    c = run({cli, "test", ed.string()});
    check(c.rc == 1 && has(c, "not ok 1 - sema_invalid_count") && has(c, "ok 2 - sema_invalid_right") &&
          has(c, "not ok 3 - sema_invalid_wrong"),
          "R22: expect-error substrings and counts are enforced (an unrelated error no longer passes)");

    // ---- R6 / R11 / R12: emit-em export table, --fn, entry warning ----
    write(P("nsmain.ember"), "namespace Ns { fn main(s: i64[]) -> i64 { return 9; } }\n"
                             "fn main() -> i64 { return 7; }\n");
    c = run({cli, "emit-em", P("nsmain.ember"), P("nsmain.em")});
    Child l = run({cli, "run", "--load-em", P("nsmain.em"), "--allow-unsigned-em", "--fn", "main"});
    Child q = run({cli, "run", "--load-em", P("nsmain.em"), "--allow-unsigned-em", "--fn", "Ns::main"});
    check(c.rc == 0 && l.rc == 7 && q.rc == 2 && has(q, "takes 1 parameter"),
          "R6: emit-em exports Ns::main only under its qualified name (`--fn main` runs main: 7)");
    l = run({cli, "run", "--load-em", P("nsmain.em"), "--allow-unsigned-em", "--fn", "nosuch"});
    check(l.rc == 2 && has(l, "not found"), "R11: --load-em --fn <unknown> is an error (was: ran the entry)");
    write(P("slice_entry.ember"), "fn main(s: i64[]) -> i64 { return s[0]; }\n");
    c = run({cli, "emit-em", P("slice_entry.ember"), P("slice_entry.em")});
    check(c.rc == 0 && has(c, "warning") && has(c, "cannot be called"),
          "R12: emit-em warns when the module entry cannot be called by a host");

    // ---- R17: --tick thread and bench attach the precise GC ----
    // Unattached, every --gc-env lambda env was pinned (leaked) and
    // gc_live grew by one per call: 1 2 3 4 5 6. Attached it stays at 1.
    const char* gc_body =
        "  let c: i64 = 5;\n  let l = fn() -> i64 { return c; };\n  let v: i64 = l();\n"
        "  gc_collect();\n  print_i64(gc_live());\n  println(\"\");\n  return v;\n}\n";
    write(P("tickgc.ember"), std::string("@on_tick\nfn t() -> i64 {\n") + gc_body +
                             "fn main() -> i64 { return 1; }\n");
    c = run({cli, "run", P("tickgc.ember"), "--tick", "--tick-count", "6", "--tick-interval", "1",
             "--gc-env", "--ffi"}, 60);
    check(c.rc == 1 && has(c, "stopped after 6 ticks") && !has(c, "\n3\n") && !has(c, "\n6\n"),
          "R17: --tick attaches the GC (lambda envs collected; gc_live was 1..6)");
    write(P("benchgc.ember"), std::string("fn main() -> i64 {\n") + gc_body);
    c = run({cli, "bench", P("benchgc.ember"), "--iters", "4", "--warmup", "2", "--gc-env", "--ffi"}, 60);
    check(c.rc == 0 && !has(c, "\n3\n") && !has(c, "\n6\n"),
          "R17: bench attaches the GC (lambda envs collected; gc_live was 1..6)");

    // ---- R19: re-emitted v5 IR is metered under every CLI load path ----
    const bool gen =
        write_v5_module("fn main() -> i64 { let mut i: i64 = 0; while (true) { i = i + 1; } return i; }\n",
                        P("v5loop.em")) &&
        write_v5_module("fn r(n: i64) -> i64 { return r(n + 1) + 1; }\nfn main() -> i64 { return r(0); }\n",
                        P("v5rec.em")) &&
        write_v5_module("fn s(x: i64) -> i64 { let mut i: i64 = x; while (true) { i = i + 1; } return i; }\n"
                        "fn main() -> i64 { return 0; }\n", P("v5sloop.em")) &&
        write_v5_module("fn f(x: i64) -> i64 { return x * 2; }\nfn main() -> i64 { return f(21); }\n",
                        P("v5ok.em"));
    check(gen, "R19: v5 IR fixtures written");
    if (gen) {
        l = run({cli, "run", "--load-em", P("v5loop.em"), "--allow-unsigned-em"}, 60);
        Child r = run({cli, "run", "--load-em", P("v5rec.em"), "--allow-unsigned-em"}, 60);
        Child k = run({cli, "run", "--load-em", P("v5ok.em"), "--allow-unsigned-em"}, 60);
        check(l.rc == 70 && has(l, "budget") && r.rc == 70 && k.rc == 42,
              "R19: --load-em of v5 IR: runaway loop/recursion trap 70 (was hang / SIGSEGV), ok = 42");
        write(P("use_v5.ember"), "link \"v5loop.em\" as l;\nfn main() -> i64 { return l::main(); }\n");
        l = run({cli, "run", P("use_v5.ember"), "--allow-unsigned-em"}, 60);
        check(l.rc == 70, "R19: a script `link` of v5 IR is metered (trap 70, was a hang)");
        write(P("v5.pipe"), "module a v5ok.em\nmodule b v5sloop.em\nstage a::f\nstage b::s\ninput 1 1\n");
        l = run({cli, "pipe", P("v5.pipe"), "--allow-unsigned-em"}, 60);
        check(l.rc == 70, "R19: a v5 IR pipe stage is metered (trap 70, was a hang)");
    }
}

// First run without a flag: console output (print, println, print_i64,
// print_f64) needs no --ffi in run / test / pipe / bundled programs; files,
// folders, processes and read_line still do.
static void first_run_tests(const std::string& cli, const std::string& stub, const fs::path& dir) {
    auto P = [&](const char* name) { return (dir / name).string(); };
    write(P("fr_hello.ember"),
          "fn main() -> i64 { println(\"Hello, Ember!\"); print_i64(42); println(\"\"); print_f64(1.5); println(\"\"); print(\"x\"); return 0; }\n");
    Child c = run({cli, "run", P("fr_hello.ember")});
    check(c.rc == 0 && has(c, "Hello, Ember!") && has(c, "42") && has(c, "1.5") && !has(c, "PERM_FFI"),
          "first run: `ember run` prints without --ffi");
    write(P("fr_file.ember"), "fn main() -> i64 { return file_exists(\"/\"); }\n");
    c = run({cli, "run", P("fr_file.ember")});
    check(c.rc == 2 && has(c, "requires PERM_FS_READ") && !has(c, "PERM_FFI"), "first run control: a file native requires PERM_FS_READ");
    write(P("fr_dir.ember"), "fn main() -> i64 { return dir_exists(\"/\"); }\n");
    c = run({cli, "run", P("fr_dir.ember")});
    check(c.rc == 2 && !has(c, "Hello"), "first run control: a folder native is still refused without --ffi");
    write(P("fr_proc.ember"), "fn main() -> i64 { return exec(\"true\", 0); }\n");
    c = run({cli, "run", P("fr_proc.ember")});
    check(c.rc == 2 && !has(c, "Hello"), "first run control: a process native is still refused without --ffi");
    write(P("fr_read.ember"), "fn main() -> i64 { let s = read_line(); return 0; }\n");
    c = run({cli, "run", P("fr_read.ember")});
    check(c.rc == 2 && has(c, "requires PERM_CONSOLE") && !has(c, "PERM_FFI"), "first run control: read_line requires PERM_CONSOLE");

    const fs::path td = dir / "fr_test";
    write((td / "valid_a_print.ember").string(), "// expect: 3\nfn main() -> i64 { println(\"hi\"); return 3; }\n");
    c = run({cli, "test", td.string()}, 60);
    check(c.rc == 0 && has(c, "ok 1 - valid_a_print"), "first run: `ember test` runs a file that prints, no flag");

    write(P("fr_stages.ember"), "fn s(x: i64) -> i64 { print_i64(x); println(\"\"); return x + 1; }\nfn main() -> i64 { return 1; }\n");
    write(P("fr.pipe"), "module m fr_stages.ember\nstage m::s\ninput 1 3\n");
    c = run({cli, "pipe", P("fr.pipe")}, 60);
    check(c.rc == 9 && has(c, "pipe result sum: 9") && !has(c, "PERM_FFI"), "first run: `ember pipe` stage that prints, no flag");

    c = run({cli, "bundle", P("fr_hello.ember"), P("fr_hello.bundle"), "--stub", stub});
    check(c.rc == 0, "first run: a program that prints bundles without --permissions");
    c = run({P("fr_hello.bundle")});
    check(c.rc == 0 && has(c, "Hello, Ember!") && has(c, "42"), "first run: the bundled program prints like `ember run`");

    // `ember test --in-process` cuts the result to 8 bits like the default
    // (one child per file) mode: `// expect: 2003` passes in both.
    write((dir / "fr_big" / "valid_a_2003.ember").string(), "// expect: 2003\nfn main() -> i64 { return 2003; }\n");
    c = run({cli, "test", (dir / "fr_big").string()}, 60);
    check(c.rc == 0 && has(c, "ok 1 - valid_a_2003"), "in-process: default mode passes a result above 255");
#ifndef _WIN32
    c = run({cli, "test", (dir / "fr_big").string(), "--in-process"}, 60);
    check(c.rc == 0 && has(c, "ok 1 - valid_a_2003"), "in-process: `--in-process` passes a result above 255 too");
#endif

    // ---- --budget / --max-depth, `// flags:` headers, hints ----
    write(P("fr_spin.ember"), "fn main() -> i64 { let mut i: i64 = 0; while (true) { i = i + 1; } return 0; }\n");
    write(P("fr_count.ember"), "fn main() -> i64 { let mut i: i64 = 0; while (i < 3000000) { i = i + 1; } return 7; }\n");
    c = run({cli, "run", P("fr_count.ember")}, 60);
    check(c.rc == 7, "budget: 3M loop turns pass at the default budget");
    c = run({cli, "run", P("fr_count.ember"), "--budget", "1M"}, 60);
    check(c.rc == 70 && has(c, "(raise with --budget)"), "budget: `--budget 1M` traps the loop and says how to raise it");
    c = run({cli, "run", P("fr_count.ember"), "--budget=1G"}, 60);
    check(c.rc == 7, "budget: `--budget=1G` lets the loop finish");
    c = run({cli, "run", P("fr_count.ember"), "--budget", "5x"}, 60);
    check(c.rc == 2 && has(c, "--budget"), "budget: a malformed number is a usage error");
    c = run({cli, "run", P("fr_spin.ember")}, 120);
    check(c.rc == 70 && has(c, "(raise with --budget)"), "budget: the default budget trap carries the hint");
    write(P("fr_deep.ember"),
          "fn d(n: i64) -> i64 { if (n == 0) { return 0; } return 1 + d(n - 1); }\nfn main() -> i64 { return d(100); }\n");
    c = run({cli, "run", P("fr_deep.ember")}, 60);
    check(c.rc == 100, "max-depth: a recursion 100 deep passes by default");
    c = run({cli, "run", P("fr_deep.ember"), "--max-depth", "50"}, 60);
    check(c.rc == 70 && has(c, "(raise with --max-depth)"), "max-depth: `--max-depth 50` traps and says how to raise it");
    // The default depth is also the most there is: no "raise" hint then.
    write(P("fr_runaway.ember"), "fn d(n: i64) -> i64 { return 1 + d(n + 1); }\nfn main() -> i64 { return d(0); }\n");
    c = run({cli, "run", P("fr_runaway.ember")}, 60);
    check(c.rc == 70 && has(c, "stack overflow") && !has(c, "raise with --max-depth"),
          "max-depth: a trap at the default depth does not tell the author to raise what cannot be raised");
    c = run({cli, "run", P("fr_runaway.ember"), "--max-depth", "512"}, 60);
    check(c.rc == 70 && !has(c, "raise with --max-depth"), "max-depth: nor at an explicit --max-depth 512");
    // K/M/G are binary: the documented default is 100000000, and a header equal to it is not a raise.
    write((dir / "fr_eq" / "valid_a_eq.ember").string(), "// flags: --budget=100000000 --max-depth=512\n// expect: 1\nfn main() -> i64 { return 1; }\n");
    c = run({cli, "test", (dir / "fr_eq").string()}, 60);
    check(c.rc == 0 && has(c, "ok 1 - valid_a_eq"), "flags: a header equal to the default limits is accepted");
    c = run({cli, "run", P("fr_deep.ember"), "--max-depth", "100000"}, 60);
    check(c.rc == 2 && has(c, "--max-depth"), "max-depth: a value above the host's limit is a usage error");

    const fs::path bd = dir / "fr_flags";
    write((bd / "runtime_trap_a_lower.ember").string(),
          "// flags: --budget=1M\n// expect-trap: budget\n" + std::string("fn main() -> i64 { let mut i: i64 = 0; while (true) { i = i + 1; } return 0; }\n"));
    write((bd / "runtime_trap_b_depth.ember").string(),
          "// flags: --max-depth=20\n// expect-trap: depth\nfn d(n: i64) -> i64 { if (n == 0) { return 0; } return 1 + d(n - 1); }\nfn main() -> i64 { return d(100); }\n");
    write((bd / "valid_c_raise_budget.ember").string(), "// flags: --budget=2G\n// expect: 1\nfn main() -> i64 { return 1; }\n");
    write((bd / "valid_d_raise_depth.ember").string(), "// flags: --max-depth=4096\n// expect: 1\nfn main() -> i64 { return 1; }\n");
    c = run({cli, "test", bd.string(), "--trust-test-flags"}, 120);
    check(c.rc == 1 && has(c, "ok 1 - runtime_trap_a_lower") && has(c, "ok 2 - runtime_trap_b_depth") &&
          has(c, "not ok 3 - valid_c_raise_budget") && has(c, "can only lower it") &&
          has(c, "not ok 4 - valid_d_raise_depth"),
          "flags: a file may lower --budget / --max-depth, never raise them (not even when trusted)");
    c = run({cli, "test", bd.string(), "--budget", "1M", "--trust-test-flags"}, 120);
    check(c.rc == 1 && has(c, "not ok 3 - valid_c_raise_budget") && has(c, "raises the budget above 1048576"),
          "flags: `ember test --budget 1M` sets the base a file may only lower");

    // --debug names file and line of a trap in pipe and live too
    write(P("fr_dbg.ember"), "fn s(x: i64) -> i64 {\n  let a: i64[2] = [1, 2];\n  return a[x + 5];\n}\nfn main() -> i64 { return 1; }\n");
    write(P("fr_dbg.pipe"), "module m fr_dbg.ember\nstage m::s\ninput 1 1\n");
    c = run({cli, "pipe", P("fr_dbg.pipe"), "--debug"}, 60);
    check(c.rc == 70 && has(c, "fr_dbg.ember:3:") && has(c, " in s"), "debug: `ember pipe --debug` names file:line:col of a trap");
    c = run({cli, "pipe", P("fr_dbg.pipe")}, 60);
    check(c.rc == 70 && has(c, "bounds") && !has(c, "fr_dbg.ember:3:"), "debug: `ember pipe` without --debug prints no location");
    write(P("fr_lv.ember"), "@on_tick\nfn tick() -> i64 {\n  let a: i64[2] = [1, 2];\n  let k: i64 = 7;\n  return a[k];\n}\nfn main() -> i64 { return 1; }\n");
    c = run({cli, "live", P("fr_lv.ember"), "--tick-count", "1", "--debug"}, 30);
    check(has(c, "fr_lv.ember:5:") && has(c, " in tick"), "debug: `ember live --debug` names file:line:col of a tick trap");
    c = run({cli, "live", P("fr_lv.ember"), "--tick-count", "1"}, 30);
    check(has(c, "bounds check") && !has(c, "fr_lv.ember:5:"), "debug: `ember live` without --debug prints no location");
}

static void cli_tests(const std::string& cli, const std::string& stub) {
    const fs::path dir = fs::temp_directory_path() / ("ember_fix_hosts_" + std::to_string(getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    auto P = [&](const char* name) { return (dir / name).string(); };

    // ---- K5: run / --tick / pipe / --load-em / bundle signature checks ----
    write(P("slice_main.ember"), "fn main(a: i64, s: i64[]) -> i64 { return (s[1] >> 32) - 500; }\n");
    Child c = run({cli, "run", P("slice_main.ember")});
    check(c.rc == 2 && has(c, "cannot be called by the host"),
          "F0: run refuses `fn main(a: i64, s: i64[])` (exit 2, was a context_t alias)");
    c = run({cli, "bench", P("slice_main.ember"), "--iters", "1", "--warmup", "0"});
    check(c.rc == 2, "F42: bench refuses a parameterized entry");

    write(P("ns_main.ember"), "namespace Ns { fn main() { } }\nfn main() -> i64 { return 42; }\n");
    c = run({cli, "run", P("ns_main.ember")});
    check(c.rc == 42, "K5: entry decl resolved by slot (a void Ns::main declared first no longer wins)");

    write(P("bad_tick.ember"),
          "@on_tick\nfn t(p: i64[]) -> i64 { p[0] = 1234; return 0; }\nfn main() -> i64 { return 1; }\n");
    c = run({cli, "run", P("bad_tick.ember"), "--tick", "--tick-count", "2", "--tick-interval", "1"});
    check(c.rc == 2 && has(c, "@on_tick"), "F0: --tick refuses `@on_tick fn t(p: i64[])` before any call");

    write(P("bad_routine.ember"),
          "fn bad(a: i64, b: i64) -> i64 { if (b > 4096) { return 99; } return 1; }\n"
          "fn main() -> i64 { register_routine(&bad, 0); return 1; }\n");
    c = run({cli, "run", P("bad_routine.ember"), "--tick", "--tick-count", "3", "--tick-interval", "1"});
    check(c.rc == 70 && has(c, "dynamic routine"),
          "K5: --tick refuses a dynamic routine that is not fn(i64) (was called with b = host ptr)");

    write(P("stages.ember"),
          "fn leak(x: i64, c: i64) -> i64 { return c; }\n"
          "fn rw(p: i64[]) -> i64 { let old: i64 = p[0]; p[0] = 424242; return old; }\n"
          "fn a0(x: i64) -> i64 { return x + 1; }\nfn a1(x: i64) -> i64 { return x + 2; }\n"
          "fn a2(x: i64) -> i64 { return x + 3; }\nfn a3(x: i64) -> i64 { return x + 4; }\n"
          "fn a4(x: i64) -> i64 { return x + 5; }\nfn a5(x: i64) -> i64 { return x + 6; }\n"
          "fn a6(x: i64) -> i64 { return x + 7; }\nfn a7(x: i64) -> i64 { return x + 8; }\n"
          "fn apply(f: fn(i64) -> i64, x: i64) -> i64 { return f(x); }\n"
          "fn stage(x: i64) -> i64 { return apply(&a0, x) + apply(&a3, x) + apply(&a7, x); }\n"
          "fn main() -> i64 { return stage(1); }\n");
    write(P("bad.pipe"), "module m stages.ember\nstage m::leak\nstage m::rw\ninput 1 3\n");
    c = run({cli, "pipe", P("bad.pipe")});
    check(c.rc == 2 && has(c, "cannot be a pipe stage") && !has(c, "] ->"),
          "F42: pipe refuses (i64,i64)/slice stages before any value flows");
    write(P("fnref.pipe"), "module m stages.ember\nstage m::stage\ninput 1 2\n");
    c = run({cli, "pipe", P("fnref.pipe")});
    check(c.rc == 35 && has(c, "pipe result sum: 35"),
          "F145: pipe stage calling through fn refs works (allowlist kept alive), sum 35");

    write(P("twoint.ember"), "fn main(a: i64, b: i64) -> i64 { if (b > 4096) { return 99; } return 1; }\n");
    c = run({cli, "emit-em", P("twoint.ember"), P("twoint.em")});
    Child l = run({cli, "run", "--load-em", P("twoint.em"), "--allow-unsigned-em"});
    check(c.rc == 0 && l.rc == 2 && has(l, "cannot be called by the host"),
          "F120: --load-em refuses a 2-param entry (was: b = context_t*)");

    // ---- K6: oversized global rejected (host layout and/or sema) ----
    write(P("huge.ember"), "global w : i64[536870912] = w;\nglobal t : i64 = 5;\n"
                           "fn main() -> i64 { w[0] = 77; return t; }\n");
    c = run({cli, "run", P("huge.ember")});
    check(c.rc == 2, "F15: a 4 GiB global no longer aliases its neighbour (exit 2, was 77)");

    // ---- F147: per-outer-call budget refill ----
    write(P("bench.ember"), "fn main() -> i64 { let mut i: i64 = 0; let mut s: i64 = 0;\n"
                            "  while (i < 2000000) { s = s + i; i = i + 1; } return 5; }\n");
    c = run({cli, "bench", P("bench.ember"), "--iters", "20", "--warmup", "5"}, 120);
    check(c.rc == 0 && !has(c, "trap"), "F147: bench refills the budget per iteration");
    write(P("tick.ember"), "@on_tick\nfn t() -> i64 { let mut i: i64 = 0; let mut s: i64 = 0;\n"
                           "  while (i < 100000) { s = s + i; i = i + 1; } return s; }\n"
                           "fn main() -> i64 { return 1; }\n");
    c = run({cli, "run", P("tick.ember"), "--tick", "--tick-count", "300", "--tick-interval", "1"}, 120);
    check(c.rc == 1 && has(c, "stopped after 300 ticks"), "F147: --tick refills the budget per tick");

    // ---- F118: emit-em output carries context-register budget guards ----
    write(P("loop.ember"), "fn main() -> i64 { let mut i: i64 = 0;\n"
                           "  while (i >= 0) { i = i + 1; if (i > 1000000000000) { i = 0; } } return 1; }\n");
    c = run({cli, "emit-em", P("loop.ember"), P("loop.em")});
    l = run({cli, "run", "--load-em", P("loop.em"), "--allow-unsigned-em"}, 60);
    // Stopped by the emitted context-register budget guard: a recoverable
    // trap (70) or, with no trap stub in a raw .em, a udf/ud2 signal. Not a
    // hang (-2) and not a load/refusal error (2).
    check(c.rc == 0 && (l.rc == 70 || l.rc >= 128),
          "F118: an emit-em runaway loop is stopped under --load-em (was an endless hang)");

    // ---- F90/F117: script link policy ----
    // A --passes build is emitted as raw native code (RC68: only a plain
    // build ships ThinIR), which a script link may load only on opt-in.
    write(P("lib.ember"), "fn answer() -> i64 { return 42; }\nfn main() -> i64 { return answer(); }\n");
    c = run({cli, "emit-em", P("lib.ember"), P("lib.em"), "--passes", "constprop"});
    write(P("user.ember"), "link \"lib.em\" as l;\nfn main() -> i64 { return l::answer(); }\n");
    Child d1 = run({cli, "run", P("user.ember")});
    Child d_unsig = run({cli, "run", P("user.ember"), "--allow-unsigned-em"});
    Child d2 = run({cli, "run", P("user.ember"), "--allow-raw-em"});
    check(c.rc == 0 && has(c, "(v3,") && d1.rc == 2 && d_unsig.rc == 2 && d2.rc == 42,
          "F90/D1(d): a script link loads raw native .em only with --allow-raw-em (not default or --allow-unsigned-em)");
    write((dir / "sub" / "esc.ember").string(),
          "link \"../lib.em\" as l;\nfn main() -> i64 { return l::answer(); }\n");
    d1 = run({cli, "run", (dir / "sub" / "esc.ember").string(), "--allow-raw-em"});
    d2 = run({cli, "run", (dir / "sub" / "esc.ember").string(), "--allow-raw-em", "--link-any-path"});
    check(d1.rc == 2 && has(d1, "escapes") && d2.rc == 42,
          "F90: a script link cannot leave its directory without --link-any-path");

    // ---- F140 ----
    c = run({cli, "run", P("lib.ember"), "--passes", "const_encode", "--pass-seed", "1"});
    check(c.rc == 2 && has(c, "--pass-seed requires --profile"), "F140: --pass-seed without --profile is rejected");

    // ---- F160: test-runner oracle ----
    const fs::path td = dir / "oracle";
    write((td / "valid_broken.ember").string(), "// expect: 2\nfn main() -> i64 { return undefined_fn(); }\n");
    write((td / "runtime_trap_returns_70.ember").string(), "fn main() -> i64 { return 70; }\n");
    c = run({cli, "test", td.string()});
    check(c.rc == 1 && has(c, "not ok 1") && has(c, "not ok 2"),
          "F160: `ember test` rejects compile-failure-as-expect-2 and return-70-as-trap");
    const fs::path gd = dir / "oracle_ok";
    write((gd / "valid_two.ember").string(), "// expect: 2\nfn main() -> i64 { return 2; }\n");
    write((gd / "runtime_trap_div.ember").string(),
          "fn main() -> i64 { let z: i64 = 0; return 1 / z; }\n");
    c = run({cli, "test", gd.string()});
    check(c.rc == 0 && has(c, "2/2 passed"), "F160: genuine `return 2` and a real trap still pass");

    // ---- F148/F89: bundles (POSIX stub location + qualified slots) ----
    write(P("ns.ember"), "fn foo(a: i64, b: i64) -> i64 { return a + b; }\n"
                         "namespace Ns { fn foo(s: i64[]) -> i64 { return s[0]; } fn bar() -> i64 { return 5; } }\n"
                         "fn main() -> i64 { return foo(16, 1) + Ns::bar(); }\n");
    c = run({cli, "bundle", P("ns.ember"), P("ns.bundle"), "--stub", stub});
    Child b = run({P("ns.bundle")});
    check(c.rc == 0 && b.rc == 22,
          "F89/F148: the bundle runs here and keeps foo/Ns::foo apart (22, == ember run)");
    c = run({cli, "bundle", P("twoint.ember"), P("bad.bundle"), "--stub", stub});
    check(c.rc == 2 && has(c, "cannot be called"), "K5: bundling a parameterized entry is refused");

    repair_cli_tests(cli, stub, dir);
    round2_cli_tests(cli, dir);
    round2_repair_cli_tests(cli, stub, dir);
    first_run_tests(cli, stub, dir);
    round3_cli_tests(cli, dir);
    round3b_cli_tests(cli, dir);

    fs::remove_all(dir);
}

int main(int argc, char** argv) {
    unit_signature();
    unit_layout();
    unit_generated_bodies();
    unit_ns_globals();
    unit_tc6_value_bytes();
    if (argc >= 3) {
        cli_tests(fs::absolute(argv[1]).string(), fs::absolute(argv[2]).string());
    } else {
        std::printf("(no <ember_cli> <ember_stub_main> given: CLI checks skipped)\n");
    }
    std::printf("\nfix_hosts_cli_test: %s (%d failure(s))\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
