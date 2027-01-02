// sema_fix_test — regression coverage for security-audit fixes in the sema /
// types / globals / binding-builder layer that cannot be expressed as a
// single-module tests/lang script (they need a host-built struct table, a
// hand-built cross-module export table, or direct access to the globals
// initializer). Every case is sema / layout / initializer level: no JIT.
//
//   F19  cross-module struct identity is structural (layout fingerprints)
//   F4   calls / handles to signature-less (v1 .em) exports are rejected
//   F48  a script struct embedding a host struct registered AFTER the script
//        layouts were built is rejected; host-first order gets the real size
//   F99  register_struct sizes/aligns nested host structs and arrays of them
//   F47  global array-of-struct initializer stride = struct layout size, and
//        writes never leave the block
//   K2   embedded slice headers are never baked from literal data
//   K6   the total globals block is capped at 64 MiB
//   F111 a very deep by-value struct chain fails layout instead of crashing
//   R4   register_struct replaces a same-named SCRIPT entry; sema rejects it
//   R3/R9 fn handles / lambdas never cross a module boundary
//   R10  a fn whose capturing lambda escapes is marked lambda_env_escapes
//   RC17/TS11 (round 2) sema walks an else-if chain iteratively: a 1000-arm
//        chain (the parser allows 1024) type-checks on a 512 KiB thread stack
//        (the per-arm recursion hit the stack guard there, and the 256-level
//        WASM cap at ~128 arms), with the same all-paths-return /
//        unreachable-code verdicts as the nested form
//   TS7  (round 2) a direct call / `&f` takes its dispatch slot from the
//        FuncDecl it is type-checked against, not from a bare-name host map;
//        a host-map name with no declaration is an error
//   RV1/RV2 (round 3) the slice borrow/retain pre-pass is a worklist: a
//        program of many one-line fn-handle forwarders compiles in well under
//        a second (was minutes: every opaque call rescanned every FuncDecl in
//        every fixpoint round), a forwarding chain longer than the old
//        1024-round cap still reaches its head, a hub fn in a cycle with a
//        3000-link chain does not trip the work budget, and the RC44 handle
//        reject is unchanged
//   RV-frontend-0 (round 3b) that pre-pass is METERED in real steps (every
//        node walked, every loop iteration, long names by length) against a
//        budget a test can inject (SemaLimits): a small budget gives the
//        budget error at exactly that many steps, even inside one analysis;
//        a 600-param rotation stops at the default budget instead of running
//        on; a 150-param rotation still converges exactly; a 3-way struct
//        DAG no longer makes each slice-type query exponential
//   slice views (this branch) a view `X[..]` of GLOBAL storage (a global
//        array, a struct field or fixed-array element of a global) may be
//        returned or stored in a slice global, while every view of a frame
//        copy (local, by-value parameter, local struct field, local copy of
//        a global, a name that shadows the global) and every slice
//        ArrayLit stays rejected with the stack-local message
//   migration hints (this branch) every breaking-change diagnostic that has a
//        known fix names it in one line after its original text (the idiom
//        for a slice return, a slice-global initializer, a nested slice in a
//        global, a handle or lambda across modules, bare fn, lambda vs
//        handle, duplicate global names, @entry parameters, a host-map name
//        without a declaration, coroutine_start / thread_spawn bodies and the
//        borrow/retain budget): one failing program per rule must still
//        carry its original text AND the hint
#include "../src/ast.hpp"
#include "../src/binding_builder.hpp"
#include "../src/globals.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/sysv_x64_classify.hpp"
#include "../src/thin_ir_ser.hpp"
#include "../src/thin_lower.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#if !defined(_WIN32)
#include <pthread.h>
#endif
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_fail = 0;
// Wall-clock bounds below are for native runs. Under a cross-compiling
// emulator (qemu-user) CMake sets EMBER_TEST_TIME_SCALE (see the end of
// CMakeLists.txt) and every bound is multiplied by it; native runs use 1.
static double test_time_scale() {
    const char* s = std::getenv("EMBER_TEST_TIME_SCALE");
    double v = s ? std::atof(s) : 1.0;
    return v >= 1.0 ? v : 1.0;
}
static const double kTimeScale = test_time_scale();

static void check(bool ok, const char* what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_fail;
}

static bool parse_src(const std::string& src, Program& out) {
    auto lr = tokenize(src, "<sema_fix_test>");
    if (!lr.ok) return false;
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) return false;
    out = std::move(pr.program);
    return true;
}

static std::unordered_map<std::string, int> slots_for(Program& p) {
    std::unordered_map<std::string, int> slots;
    int i = 0;
    for (auto& f : p.funcs) { f.slot = i; slots[f.name] = i++; }
    return slots;
}

static const std::unordered_map<std::string, NativeSig>& natives_none() {
    static const std::unordered_map<std::string, NativeSig> n;
    return n;
}

static bool has_error(const SemaResult& r, const char* needle) {
    for (const auto& e : r.errors)
        if (e.msg.find(needle) != std::string::npos) return true;
    return false;
}

// ---------------------------------------------------------------- F19 / F4
static void test_cross_module_struct_identity() {
    const std::unordered_map<std::string, NativeSig> natives;
    // The library: P = { s: u8[] } (16 bytes), count(p: P) -> i64.
    Program lib;
    const bool lib_parsed = parse_src("struct P { s: u8[]; }\n"
                    "fn count(p: P) -> i64 { let mut n: i64 = 0; for (b in p.s) { n = n + 1; } return n; }\n",
                    lib);
    check(lib_parsed && !lib.funcs.empty(), "F19: lib parses");
    if (!lib_parsed || lib.funcs.empty()) return;
    auto lib_slots = slots_for(lib);
    auto lib_layouts = build_struct_layouts(lib);
    SemaResult lr = sema(lib, natives, lib_slots, 0, nullptr, &lib_layouts, nullptr);
    check(lr.ok, "F19: lib sema ok");
    ModuleExport exp;
    exp.fn_name = "count";
    exp.module_id = 1;
    exp.slot = lib_slots["count"];
    exp.ret = *lib.funcs[0].ret;
    for (const auto& p : lib.funcs[0].params) exp.params.push_back(*p.ty);
    ModuleExport exp_fp = exp;
    fill_export_struct_fingerprints(exp_fp, lib_layouts);
    check(exp_fp.struct_fingerprints.count("P") == 1, "F19: exporter fills a fingerprint for P");

    auto run_main = [&](const char* src, const ModuleExport& e) {
        Program m;
        if (!parse_src(src, m)) return SemaResult{};
        auto slots = slots_for(m);
        auto layouts = build_struct_layouts(m);
        ModuleExportTable mt;
        mt["lib"].push_back(e);
        return sema(m, natives, slots, 0, nullptr, &layouts, &mt);
    };
    // (a) same name, different layout {a: i64; b: i64}: forged {ptr,len}
    const char* forged =
        "link \"lib\";\n"
        "struct P { a: i64; b: i64; }\n"
        "fn main() -> i64 { let p = P { a: 4096, b: 777 }; return lib::count(p); }\n";
    SemaResult r1 = run_main(forged, exp_fp);
    check(!r1.ok && has_error(r1, "does not have the same layout"),
          "F19: same-named struct with a different layout is rejected (call)");
    // (b) handle form
    const char* forged_h =
        "link \"lib\";\n"
        "struct P { a: i64; b: i64; }\n"
        "fn main() -> i64 { let h = &lib::count; return 0; }\n";
    SemaResult r2 = run_main(forged_h, exp_fp);
    check(!r2.ok && has_error(r2, "does not have the same layout"),
          "F19: same-named struct with a different layout is rejected (&lib::f)");
    // (c) importer never declares P
    const char* undeclared =
        "link \"lib\";\n"
        "fn main() -> i64 { return 0; }\n"
        "fn g() -> i64 { let h = &lib::count; return 0; }\n";
    SemaResult r3 = run_main(undeclared, exp_fp);
    check(!r3.ok, "F19: struct the importer does not declare is rejected");
    // (d) exporter published no fingerprints (e.g. a .em export)
    const char* matching =
        "link \"lib\";\n"
        "struct P { s: u8[]; }\n"
        "fn main() -> i64 { let h = &lib::count; return 0; }\n";
    SemaResult r4 = run_main(matching, exp);
    check(!r4.ok, "F19: struct signature without a published layout is rejected");
    // (e) identical layout + fingerprint: accepted
    SemaResult r5 = run_main(matching, exp_fp);
    check(r5.ok, "F19: identical layout with a matching fingerprint is accepted");

    // K1: a cross-module handle in a global initializer cannot be baked (its
    // module id is process-local) and would start as a zero handle.
    {
        ModuleExport sc;
        sc.fn_name = "twice"; sc.module_id = 3; sc.slot = 0;
        sc.ret = make_prim(Prim::I64);
        sc.params.push_back(make_prim(Prim::I64));
        Program g;
        check(parse_src("link \"lib\";\nglobal gh: fn(i64) -> i64 = &lib::twice;\n"
                        "fn main() -> i64 { return 0; }\n", g), "K1: parse global xmod handle");
        auto gs = slots_for(g);
        auto gl = build_struct_layouts(g);
        ModuleExportTable gt; gt["lib"].push_back(sc);
        SemaResult gr = sema(g, natives, gs, 0, nullptr, &gl, &gt);
        check(!gr.ok && has_error(gr, "global initializer must be"),
              "K1: `&mod::fn` in a global initializer is rejected (not bakeable)");
    }

    // F4: a signature-less (v1 .em) export can be neither called nor handled
    ModuleExport v1;
    v1.fn_name = "f"; v1.module_id = 2; v1.slot = 0; v1.unknown_sig = true;
    Program m;
    check(parse_src("link \"lib\";\nfn main() -> i64 { return lib::f(4096, 1); }\n", m), "F4: parse");
    auto ms = slots_for(m);
    auto ml = build_struct_layouts(m);
    ModuleExportTable mt; mt["lib"].push_back(v1);
    SemaResult r6 = sema(m, natives, ms, 0, nullptr, &ml, &mt);
    check(!r6.ok && has_error(r6, "no recorded signature"), "F4: call to a signature-less export rejected");
    Program m2;
    check(parse_src("link \"lib\";\nfn main() -> i64 { let h = &lib::f; return 0; }\n", m2), "F4: parse handle");
    auto ms2 = slots_for(m2);
    auto ml2 = build_struct_layouts(m2);
    SemaResult r7 = sema(m2, natives, ms2, 0, nullptr, &ml2, &mt);
    check(!r7.ok && has_error(r7, "no recorded signature"), "F4: handle to a signature-less export rejected");
}

// ---------------------------------------------------------------- F48 / F99
static void test_host_struct_layouts() {
    const std::unordered_map<std::string, NativeSig> natives;
    const char* src =
        "struct R { id: i64; pos: Vec3; }\n"
        "fn main() -> i64 { let g: i64 = 1234;\n"
        "  let r: R = R { id: 1, pos: Vec3 { x: 1.0f, y: 2.0f, z: 3.0f } };\n"
        "  let g2: i64 = 5678; return g * 10000 + g2; }\n";
    // documented-but-unsafe order: build script layouts, THEN register Vec3
    {
        Program p;
        check(parse_src(src, p), "F48: parse");
        auto slots = slots_for(p);
        auto layouts = build_struct_layouts(p);
        bool reg = register_struct(layouts, "Vec3", {{"x", bind_prim(Prim::F32)},
                                                    {"y", bind_prim(Prim::F32)},
                                                    {"z", bind_prim(Prim::F32)}});
        check(reg, "F48: register_struct(Vec3) after build");
        SemaResult r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr);
        check(!r.ok && has_error(r, "inconsistent layout"),
              "F48: script struct sized before the host struct was registered is rejected");
    }
    // safe order: register first, then build against the host table
    {
        Program p;
        check(parse_src(src, p), "F48: parse (host-first)");
        auto slots = slots_for(p);
        StructLayoutTable host;
        register_struct(host, "Vec3", {{"x", bind_prim(Prim::F32)},
                                       {"y", bind_prim(Prim::F32)},
                                       {"z", bind_prim(Prim::F32)}});
        auto layouts = build_struct_layouts(p, &host);
        check(layouts.count("R") && layouts.at("R").size == 20 &&
              layouts.at("R").fields.at("pos").offset == 8,
              "F48: host-first build gives R.size == 20, pos@8");
        SemaResult r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr);
        check(r.ok, "F48: host-first order passes sema");
    }
    // F99: nested host structs take the inner layout's size and alignment
    {
        StructLayoutTable t;
        check(register_struct(t, "Inner", {{"a", bind_prim(Prim::I64)}, {"b", bind_prim(Prim::I64)}}),
              "F99: register Inner");
        check(register_struct(t, "Outer", {{"inner", bind_struct("Inner")}, {"x", bind_prim(Prim::I64)}}),
              "F99: register Outer");
        const auto& o = t.at("Outer");
        check(o.size == 24 && o.fields.at("inner").offset == 0 && o.fields.at("x").offset == 16 &&
              o.alignment == 8, "F99: Outer = {Inner, i64} has size 24, inner@0, x@16, align 8");
        check(register_struct(t, "Padded", {{"tag", bind_prim(Prim::U8)}, {"inner", bind_struct("Inner")}}),
              "F99: register Padded");
        check(t.at("Padded").fields.at("inner").offset == 8 && t.at("Padded").size == 24,
              "F99: u8 then an 8-aligned nested struct pads to offset 8");
        Type arr = make_array(std::make_shared<Type>(bind_struct("Inner")), 2);
        check(register_struct(t, "Arr", {{"v", arr}, {"y", bind_prim(Prim::I32)}}),
              "F99: register an array-of-struct field");
        check(t.at("Arr").fields.at("y").offset == 32 && t.at("Arr").size == 40,
              "F99: Inner[2] field occupies 32 bytes");
        check(!register_struct(t, "Bad", {{"m", bind_struct("Missing")}}),
              "F99: a field of an unregistered by-value struct is refused");
        check(!register_struct(t, "Inner", {{"q", bind_prim(Prim::I64)}}),
              "F99: re-registering an existing name is refused");
        check(t.at("Inner").size == 16, "F99: a refused registration leaves the table unchanged");
    }
    // Repair R4 (F99): build-then-register order with a SCRIPT struct of the
    // same name as the host struct. register_struct used to refuse the name,
    // keeping the script layout that natives bound with bind_struct("Vec3")
    // were then called/returned through. The host layout now replaces the
    // script entry and sema rejects the script declaration.
    {
        Program p;
        check(parse_src("struct Vec3 { s: u8[]; }\nfn main() -> i64 { return 0; }\n", p),
              "R4: parse a script struct shadowing a host struct");
        auto slots = slots_for(p);
        auto layouts = build_struct_layouts(p);
        const bool reg = register_struct(layouts, "Vec3", {{"x", bind_prim(Prim::F32)},
                                                           {"y", bind_prim(Prim::F32)},
                                                           {"z", bind_prim(Prim::F32)}});
        check(reg && layouts.at("Vec3").size == 12 && !layouts.at("Vec3").owned_field_types.empty(),
              "R4: the host layout replaces the script entry of the same name");
        check(!register_struct(layouts, "Vec3", {{"q", bind_prim(Prim::I64)}}),
              "R4: a second HOST registration of the same name is still refused");
        SemaResult r = sema(p, natives_none(), slots, 0, nullptr, &layouts, nullptr);
        check(!r.ok && has_error(r, "conflicts with a host-registered struct"),
              "R4: sema rejects the script struct that shadows the host struct");
        StructLayoutTable t2;
        check(!register_struct(t2, "Self", {{"me", bind_struct("Self")}}),
              "R4: a host struct embedding itself is refused");
    }
}

// ---------------------------------------- R3/R9 K1-XMOD-HANDLE-SPACE
// A fn handle is a slot in ITS OWN module's dispatch table: an intra-module
// handle / lambda / callable-holding aggregate must never cross a module
// boundary (call args, call returns, `&mod::fn` signatures).
static void test_xmod_callables() {
    const std::unordered_map<std::string, NativeSig> natives;
    Type fn_i64 = make_prim(Prim::I64);
    fn_i64.is_fn_handle = true;
    fn_i64.has_recorded_sig = true;
    fn_i64.recorded_params.push_back(std::make_shared<Type>(make_prim(Prim::I64)));
    fn_i64.recorded_ret = std::make_shared<Type>(make_prim(Prim::I64));
    ModuleExport apply;   // apply(g: fn(i64)->i64, v: i64) -> i64
    apply.fn_name = "apply"; apply.module_id = 4; apply.slot = 1;
    apply.ret = make_prim(Prim::I64);
    apply.params.push_back(fn_i64);
    apply.params.push_back(make_prim(Prim::I64));
    ModuleExport get;     // get() -> fn(i64)->i64
    get.fn_name = "get"; get.module_id = 4; get.slot = 2;
    get.ret = fn_i64;
    ModuleExport inc;     // inc(x: i64) -> i64 (control)
    inc.fn_name = "inc"; inc.module_id = 4; inc.slot = 0;
    inc.ret = make_prim(Prim::I64);
    inc.params.push_back(make_prim(Prim::I64));
    ModuleExportTable mt;
    mt["lib"] = {apply, get, inc};
    auto run = [&](const char* src) {
        Program m;
        if (!parse_src(src, m)) { SemaResult bad; bad.ok = false; return bad; }
        auto slots = slots_for(m);
        auto layouts = build_struct_layouts(m);
        return sema(m, natives, slots, 0, nullptr, &layouts, &mt);
    };
    SemaResult a = run("link \"lib\";\nfn mine(x: i64) -> i64 { return x + 40; }\n"
                       "fn main() -> i64 { return lib::apply(&mine, 2); }\n");
    check(!a.ok && has_error(a, "cannot cross a module boundary"),
          "R3: an intra-module `&fn` passed to another module's fn-handle param is rejected");
    SemaResult b = run("link \"lib\";\nfn main() -> i64 { let h = lib::get(); return h(41); }\n");
    check(!b.ok && has_error(b, "cannot cross a module boundary"),
          "R9: a fn handle returned from another module is rejected");
    SemaResult c = run("link \"lib\";\nfn main() -> i64 { let ap = &lib::apply; return 0; }\n");
    check(!c.ok && has_error(c, "cannot cross a module boundary"),
          "R9: `&mod::fn` whose signature holds a fn handle is rejected");
    SemaResult d = run("link \"lib\";\nfn main() -> i64 { let k: i64 = 1;\n"
                       "  let l = fn(x: i64) -> i64 { return x + k; }; return lib::apply(l, 2); }\n");
    check(!d.ok, "R9: a lambda passed across a module boundary is rejected");
    SemaResult e = run("link \"lib\";\nfn main() -> i64 { let h = &lib::inc; return lib::inc(1) + h(1); }\n");
    check(e.ok, "R9: scalar cross-module calls and `&mod::fn` handles still compile");
}

// ------------------------------------------- R10 K1-LAMBDA-ENV-UAR
// Sema marks a fn whose capturing lambda escapes its frame (lowering refuses
// to compile it without GC lambda envs); a capture-free literal is not marked.
static void test_lambda_env_escape_marker() {
    const std::unordered_map<std::string, NativeSig> natives;
    Program p;
    check(parse_src("global gl: fn(i64) -> i64 = fn(x: i64) -> i64 { return x; };\n"
                    "fn plant(c: i64) -> i64 { gl = fn(x: i64) -> i64 { return x + c; }; return 0; }\n"
                    "fn keep(l: fn(i64) -> i64) -> i64 { gl = l; return 0; }\n"
                    "fn clean() -> i64 { gl = fn(x: i64) -> i64 { return x * 2; }; return 0; }\n"
                    "fn local_only(c: i64) -> i64 { let f = fn(x: i64) -> i64 { return x + c; }; return f(1); }\n"
                    "fn main() -> i64 { let k: i64 = 3; plant(1);\n"
                    "  keep(fn(x: i64) -> i64 { return x + k; }); clean(); return local_only(2); }\n", p),
          "R10: parse");
    auto slots = slots_for(p);
    auto layouts = build_struct_layouts(p);
    SemaResult r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr);
    check(r.ok, "R10: sema accepts (escape is a lowering-time decision)");
    for (const auto& e : r.errors) std::printf("  sema error: line %u: %s\n", e.line, e.msg.c_str());
    auto flag = [&](const char* n) {
        for (const auto& f : p.funcs) if (f.name == n) return f.lambda_env_escapes;
        return false;
    };
    check(flag("plant"), "R10: a capturing lambda stored in a global marks its fn");
    check(flag("keep"), "R10: a lambda param stored in a global marks its fn");
    check(!flag("clean"), "R10: a capture-free lambda literal stored in a global is not marked");
    check(!flag("local_only"), "R10: a lambda used only inside its frame is not marked");
}

// ---------------------------------------------------------------- F47 / K2
static void test_global_initializers() {
    const std::unordered_map<std::string, NativeSig> natives;
    Program p;
    check(parse_src("struct P { a: i64; b: i64; }\n"
                    "struct B { a: u8; }\n"
                    "global ps: P[2] = [P { a: 1, b: 2 }, P { a: 3, b: 4 }];\n"
                    "global bs: B[4] = [B { a: 65 }, B { a: 66 }, B { a: 67 }, B { a: 68 }];\n"
                    "fn main() -> i64 { return 0; }\n", p), "F47: parse");
    auto slots = slots_for(p);
    auto layouts = build_struct_layouts(p);
    SemaResult r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr);
    check(r.ok, "F47: sema ok");
    // exact-size block: ps at 0 (32 bytes), bs at 32 (4 bytes) -> 36 bytes
    std::vector<uint8_t> block(36, 0);
    std::unordered_map<std::string, uint32_t> index{{"ps", 0}, {"bs", 1}};
    std::unordered_map<std::string, const Type*> types{{"ps", p.globals[0].ty.get()},
                                                       {"bs", p.globals[1].ty.get()}};
    std::unordered_map<std::string, uint32_t> offsets{{"ps", 0}, {"bs", 32}};
    std::unordered_map<std::string, uint32_t> sizes{{"ps", 32}, {"bs", 4}};
    GlobalInitCtx gic{block, index, types};
    gic.offsets = &offsets;
    gic.sizes = &sizes;
    gic.structs = &layouts;
    eval_global_initializers(p, gic);
    int64_t w[4];
    std::memcpy(w, block.data(), 32);
    check(w[0] == 1 && w[1] == 2 && w[2] == 3 && w[3] == 4,
          "F47: {i64,i64}[2] elements land at stride 16 (no overlap)");
    check(block[32] == 65 && block[33] == 66 && block[34] == 67 && block[35] == 68,
          "F47: {u8}[4] elements land at stride 1 inside an exact-size block");
    // the old stride-8 code would have written bs[3] at offset 32+24: a block
    // truncated right after bs must not be overrun
    std::vector<uint8_t> small(34, 0);
    GlobalInitCtx gic2{small, index, types};
    gic2.offsets = &offsets; gic2.sizes = &sizes; gic2.structs = &layouts;
    eval_global_initializers(p, gic2);   // bs does not fit -> skipped, no write
    check(small[32] == 0 && small[33] == 0, "F47: a global that does not fit the block is not written");

    // K2: a nested slice in a global initializer is rejected by sema and
    // never baked by the initializer (header stays {0,0}).
    Program q;
    check(parse_src("global gs: i64[][] = [[4096, 1]];\nfn main() -> i64 { return 0; }\n", q), "K2: parse");
    auto qs = slots_for(q);
    auto ql = build_struct_layouts(q);
    SemaResult qr = sema(q, natives, qs, 0, nullptr, &ql, nullptr);
    check(!qr.ok && has_error(qr, "no backing storage"), "K2: nested slice initializer rejected by sema");
    std::vector<uint8_t> qb(64, 0xAB);
    std::fill(qb.begin(), qb.end(), 0);
    std::unordered_map<std::string, uint32_t> qi{{"gs", 0}}, qo{{"gs", 0}}, qsz{{"gs", 16}}, qback{{"gs", 16}};
    std::unordered_map<std::string, const Type*> qt{{"gs", q.globals[0].ty.get()}};
    GlobalInitCtx qg{qb, qi, qt};
    qg.offsets = &qo; qg.sizes = &qsz; qg.backing_offsets = &qback; qg.structs = &ql;
    eval_global_initializers(q, qg);
    int64_t inner[2];
    std::memcpy(inner, qb.data() + 16, 16);
    check(inner[0] == 0 && inner[1] == 0, "K2: embedded slice header is never forged from literal data");
}

// ---------------------------------------------------------------- one NaN
// The bytes a global starts with are the same on every machine: a NaN folded by the compiler is the one pattern, whatever the
// processor makes of 0.0 / 0.0 (x86-64 sets the sign, so this test is red there without numconv::f64_bits / f32_bits).
static void test_global_nan_bytes() {
    const std::unordered_map<std::string, NativeSig> natives;
    Program p;
    check(parse_src("struct P { a: f32; b: f64; }\n"
                    "global d: f64 = (0.0 / 0.0);\n"
                    "global f: f32 = -(0.0f / 0.0f);\n"
                    "global a: f64[2] = [1.5, (1e300 * 1e300) - (1e300 * 1e300)];\n"
                    "global s: P = P { a: (0.0f / 0.0f), b: -(0.0 / 0.0) };\n"
                    "fn main() -> i64 { return 0; }\n", p), "NaN: parse");
    auto slots = slots_for(p);
    auto layouts = build_struct_layouts(p);
    check(sema(p, natives, slots, 0, nullptr, &layouts, nullptr).ok, "NaN: sema ok");
    std::vector<uint8_t> block(48, 0);
    std::unordered_map<std::string, uint32_t> index{{"d", 0}, {"f", 1}, {"a", 2}, {"s", 3}};
    std::unordered_map<std::string, uint32_t> offsets{{"d", 0}, {"f", 8}, {"a", 16}, {"s", 32}}, sizes{{"d", 8}, {"f", 4}, {"a", 16}, {"s", 16}};
    std::unordered_map<std::string, const Type*> types;
    for (const auto& g : p.globals) types[g.name] = g.ty.get();
    GlobalInitCtx gic{block, index, types};
    gic.offsets = &offsets; gic.sizes = &sizes; gic.structs = &layouts;
    eval_global_initializers(p, gic);
    auto u64_at = [&](size_t o) { uint64_t v; std::memcpy(&v, block.data() + o, 8); return v; };
    auto u32_at = [&](size_t o) { uint32_t v; std::memcpy(&v, block.data() + o, 4); return v; };
    const uint64_t nan64 = 0x7ff8000000000000ull;
    const uint32_t nan32 = 0x7fc00000u;
    check(u64_at(0) == nan64, "NaN: an f64 global");
    check(u32_at(8) == nan32, "NaN: an f32 global, with a minus in front");
    check(u64_at(16) == 0x3ff8000000000000ull && u64_at(24) == nan64, "NaN: an element of an array, and its neighbour keeps its bits");
    check(u32_at(32 + size_t(layouts.at("P").fields.at("a").offset)) == nan32 &&
          u64_at(32 + size_t(layouts.at("P").fields.at("b").offset)) == nan64, "NaN: the fields of a struct");
}

// ---------------------------------------------------------------- K6
static void test_globals_cap() {
    const std::unordered_map<std::string, NativeSig> natives;
    Program p;
    check(parse_src("fn main() -> i64 { return 0; }\n", p), "K6: parse");
    for (int i = 0; i < 2; ++i) {
        GlobalDecl g;
        g.name = "big" + std::to_string(i);
        g.ty = std::make_shared<Type>(make_array(std::make_shared<Type>(make_prim(Prim::U8)), 40u << 20));
        g.loc = {1, 1};
        p.globals.push_back(std::move(g));
    }
    auto slots = slots_for(p);
    auto layouts = build_struct_layouts(p);
    SemaResult r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr);
    check(!r.ok && has_error(r, "globals-block budget"), "K6: 80 MiB of globals is rejected");
    // R5/R19: a single global larger than INT32_MAX bytes used to be sized
    // "unknown" (-1) and counted as 8 bytes, so sema accepted it.
    for (uint32_t len : {268435456u, 536870912u}) {
        Program q;
        check(parse_src("fn main() -> i64 { return 0; }\n", q), "K6: parse (oversized)");
        GlobalDecl g;
        g.name = "huge";
        g.ty = std::make_shared<Type>(make_array(std::make_shared<Type>(make_prim(Prim::I64)), len));
        g.loc = {1, 1};
        q.globals.push_back(std::move(g));
        auto qs = slots_for(q);
        auto ql = build_struct_layouts(q);
        SemaResult qr = sema(q, natives, qs, 0, nullptr, &ql, nullptr);
        check(!qr.ok && has_error(qr, "globals-block budget"),
              len == 268435456u ? "R5: a 2 GiB i64 array global is rejected by sema"
                                : "R5: a 4 GiB i64 array global is rejected by sema");
    }
}

// ---------------------------------------------------------------- F111
static void test_struct_chain() {
    std::string src;
    const int n = 5000;
    for (int i = 0; i < n; ++i)
        src += "struct S" + std::to_string(i) + " { x: S" + std::to_string(i + 1) + "; }\n";
    src += "struct S" + std::to_string(n) + " { x: i64; }\nfn main() -> i64 { return 1; }\n";
    Program p;
    check(parse_src(src, p), "F111: parse a 5000-link struct chain");
    auto layouts = build_struct_layouts(p);   // must not crash
    check(layouts.count("S0") == 0, "F111: an over-deep chain is left out of the layout table");
    auto slots = slots_for(p);
    const std::unordered_map<std::string, NativeSig> natives;
    SemaResult r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr);
    check(!r.ok, "F111: sema reports the over-deep struct");
}

// ---------------------------------------------------------- RC17 / TS11
// Runs `fn` on a thread with a 512 KiB stack, so safety::stack_exhausted()
// (128 KiB reserve) trips long before a per-arm recursion over 1000 arms
// completes. Falls back to the calling thread where pthreads are unavailable.
static void run_on_small_stack(const std::function<void()>& fn) {
#if !defined(_WIN32)
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    pthread_t th;
    auto tramp = [](void* arg) -> void* {
        (*static_cast<const std::function<void()>*>(arg))();
        return nullptr;
    };
    if (pthread_create(&th, &attr, tramp, const_cast<std::function<void()>*>(&fn)) == 0) {
        pthread_join(th, nullptr);
        pthread_attr_destroy(&attr);
        return;
    }
    pthread_attr_destroy(&attr);
#endif
    fn();
}

static std::string else_if_chain_fn(int arms, bool final_else, bool middle_arm_returns,
                                    const char* after) {
    std::string src = "fn main() -> i64 {\n    let x: i64 = 7;\n    if (x == 0) {\n        return 0;\n";
    for (int i = 1; i < arms; ++i) {
        src += "    } else if (x == " + std::to_string(i) + ") {\n";
        if (i == arms / 2 && !middle_arm_returns) src += "        let y: i64 = 1;\n";
        else src += "        return " + std::to_string(i % 100) + ";\n";
    }
    if (final_else) src += "    } else {\n        return 99;\n";
    src += "    }\n";
    src += after;
    src += "}\n";
    return src;
}

static void test_else_if_chain() {
    const std::unordered_map<std::string, NativeSig> natives;
    struct Case { bool final_else; bool middle_returns; const char* after; bool want_ok; const char* needle; const char* what; };
    const Case cases[] = {
        {true,  true,  "",                 true,  nullptr,
         "RC17: a 1000-arm else-if chain ending in else, every arm returning, type-checks"},
        {false, true,  "    return 5;\n",  true,  nullptr,
         "RC17: a 1000-arm chain without a final else falls through to a later return"},
        {true,  false, "",                 false, "not all paths return",
         "RC17: one non-returning arm in a 1000-arm chain is still 'not all paths return'"},
        {true,  true,  "    return 5;\n",  false, "unreachable code",
         "RC17: code after a fully-returning 1000-arm chain is still unreachable"},
    };
    for (const auto& k : cases) {
        Program p;
        if (!parse_src(else_if_chain_fn(1000, k.final_else, k.middle_returns, k.after), p)) {
            check(false, k.what);
            continue;
        }
        auto slots = slots_for(p);
        auto layouts = build_struct_layouts(p);
        SemaResult r;
        run_on_small_stack([&] { r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr); });
        bool ok = k.want_ok ? r.ok : (!r.ok && has_error(r, k.needle));
        if (!ok) for (const auto& e : r.errors) std::printf("    err: %s\n", e.msg.c_str());
        check(ok && !has_error(r, "recursion depth"), k.what);
    }
}

// ---------------------------------------------------------------- TS7
static const CallExpr* first_return_call(const FuncDecl& f) {
    for (const auto& st : f.body.stmts)
        if (auto* rs = dynamic_cast<const ReturnStmt*>(st.get()))
            return dynamic_cast<const CallExpr*>(rs->value.get());
    return nullptr;
}

static void test_slot_from_decl() {
    const std::unordered_map<std::string, NativeSig> natives;
    // A legacy host keys its slot map by BARE name, so `Ns::foo` (declared
    // last) overwrites `foo`'s entry. The call below is type-checked as the
    // top-level foo() and must dispatch to foo's own slot (0), not Ns::foo's.
    const char* src =
        "fn foo() -> i64 { return 1; }\n"
        "namespace Ns { fn foo(a: i64, b: i64) -> i64 { return a + b; } }\n"
        "fn main() -> i64 { return foo(); }\n"
        "fn via_handle() -> i64 { let h = &foo; return h(); }\n";
    Program p;
    check(parse_src(src, p), "TS7: parse");
    std::unordered_map<std::string, int> slots;
    int i = 0;
    for (auto& f : p.funcs) { f.slot = i; slots[f.name] = i++; }   // bare names, last wins
    const int foo_slot = p.funcs[0].slot;
    auto layouts = build_struct_layouts(p);
    SemaResult r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr);
    check(r.ok, "TS7: the program type-checks under a bare-name host map");
    const FuncDecl* main_fn = nullptr;
    const FuncDecl* via = nullptr;
    for (const auto& f : p.funcs) {
        if (f.name == "main" && f.ns.empty()) main_fn = &f;
        if (f.name == "via_handle") via = &f;
    }
    const CallExpr* call = main_fn ? first_return_call(*main_fn) : nullptr;
    check(call && call->script_slot == foo_slot,
          "TS7: foo() dispatches to foo's own slot (was Ns::foo's from the bare-name map)");
    const FnHandleExpr* h = nullptr;
    if (via && !via->body.stmts.empty())
        if (auto* ls = dynamic_cast<const LetStmt*>(via->body.stmts[0].get()))
            h = dynamic_cast<const FnHandleExpr*>(ls->init.get());
    check(h && h->slot == foo_slot, "TS7: &foo carries foo's own slot (its signature's owner)");

    // A name in the host's slot map with no declaration in this module used
    // to type the call void and skip every argument check.
    Program q;
    check(parse_src("fn main() -> i64 { ghost(1); return 0; }\n", q), "TS7: parse (ghost)");
    auto qs = slots_for(q);
    qs["ghost"] = 5;
    auto ql = build_struct_layouts(q);
    SemaResult qr = sema(q, natives, qs, 0, nullptr, &ql, nullptr);
    check(!qr.ok && has_error(qr, "has a dispatch slot in the host's slot map"),
          "TS7: a host-map name with no declaration is a sema error (was an unchecked void call)");
}

// ---------------------------------------------------------- RV1 / RV2
// A forward-declared forwarding chain c0 -> c1 -> ... -> c{hops-1} whose tail
// stores its slice to a global, plus `forwarders` one-line fns that call a
// fn-handle param with their slice param, plus `tail` (extra decls).
static std::string borrow_retain_src(int hops, int forwarders, const std::string& tail) {
    std::string src = "global gs: i64[] = [1];\n";
    for (int k = 0; k + 1 < hops; ++k)
        src += "fn c" + std::to_string(k) + "(s: i64[]) -> i64 { return c" + std::to_string(k + 1) + "(s); }\n";
    src += "fn c" + std::to_string(hops - 1) + "(s: i64[]) -> i64 { gs = s; return 0; }\n";
    for (int q = 0; q < forwarders; ++q)
        src += "fn q" + std::to_string(q) + "(h: fn(i64[]) -> i64, s: i64[]) -> i64 { return h(s); }\n";
    src += tail;
    src += "fn main() -> i64 { return 0; }\n";
    return src;
}

static void test_borrow_retain_worklist() {
    const std::unordered_map<std::string, NativeSig> natives;
    auto run = [&](const std::string& src, SemaResult& r, double& secs) {
        Program p;
        if (!parse_src(src, p)) return false;
        auto slots = slots_for(p);
        auto layouts = build_struct_layouts(p);
        const auto t0 = std::chrono::steady_clock::now();
        r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr);
        secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return true;
    };
    SemaResult r;
    double secs = 0;
    // RV1: the round-2 repro pf_b (1000-hop chain + 3000 handle forwarders)
    // took ~180 s in sema; it now takes milliseconds. 20 s leaves room for
    // sanitizer / debug builds without letting the quadratic cost back in.
    bool parsed = run(borrow_retain_src(1000, 3000, ""), r, secs);
    std::printf("    RV1 forwarders: %.3f s\n", secs);
    check(parsed && r.ok && secs < 20.0 * kTimeScale,
          "RV1: 1000-hop chain + 3000 fn-handle forwarders type-checks quickly");
    // RC44 is not weakened: a stack view handed to a forwarder whose handle
    // may reach a retaining fn of the same arity (the chain) is rejected.
    parsed = run(borrow_retain_src(1000, 30,
                     "fn lit() -> i64 { let a: i64[2] = [1, 2]; return q0(&c0, a[..]); }\n"), r, secs);
    check(parsed && !r.ok && has_error(r, "cannot pass a slice derived from a stack local to 'q0'"),
          "RV1: a stack view through a forwarder whose handle may retain it is still rejected");
    // RV2: 1500 hops (> the old 1024-round cap, reverse-declared so facts
    // used to move one hop per round): the head is still known to retain.
    parsed = run(borrow_retain_src(1500, 0,
                     "fn lit() -> i64 { let a: i64[4] = [7, 7, 7, 7]; return c0(a[..]); }\n"), r, secs);
    std::printf("    RV2 1500-hop chain: %.3f s\n", secs);
    check(parsed && !r.ok && has_error(r, "cannot pass a slice derived from a stack local to 'c0'"),
          "RV2: a 1500-hop forward-declared retain chain still rejects a stack view at its head");
    // Control: the same chain fed a GLOBAL slice is fine.
    parsed = run(borrow_retain_src(1500, 0, "fn lit() -> i64 { return c0(gs); }\n"), r, secs);
    check(parsed && r.ok, "RV2: the 1500-hop chain accepts a global slice");
    // A hub in a cycle with a long chain: the tail may call `big`, which
    // calls every link. Each link's fact change makes `big` stale again; the
    // worklist's (visits, rank) order keeps it from being re-analysed once
    // per link (callee-first order alone tripped the work budget at ~1500
    // links). Must type-check, quickly, without the budget error.
    {
        const int hops = 3000;
        std::string src = "global gs: i64[] = [5, 6];\n";
        for (int k = 0; k + 1 < hops; ++k)
            src += "fn c" + std::to_string(k) + "(s: i64[]) -> i64 { return c" + std::to_string(k + 1) + "(s); }\n";
        src += "fn c" + std::to_string(hops - 1) +
               "(s: i64[]) -> i64 { gs = s; if (s[0] < 0) { return big(s); } return 0; }\n";
        src += "fn big(s: i64[]) -> i64 { let mut r: i64 = 0;";
        for (int k = 0; k < hops; ++k) src += " r = r + c" + std::to_string(k) + "(s);";
        src += " return r; }\n";
        src += "fn main() -> i64 { return c" + std::to_string(hops - 1) + "(gs) + gs[0]; }\n";
        parsed = run(src, r, secs);
        std::printf("    RV1/RV2 3000-link hub: %.3f s\n", secs);
        if (!r.ok) for (const auto& e : r.errors) std::printf("    err: %s\n", e.msg.c_str());
        check(parsed && r.ok && secs < 20.0 * kTimeScale,
              "RV1/RV2: a 3000-link chain in a cycle with a hub calling every link type-checks quickly");
    }
}

// ---------------------------------------------------------- RV-frontend-0
// A rotation: fn c0 with P slice params stores s0 to a global and calls
// itself with its params rotated one place (arg q = s{q-1}), so each analysis
// learns exactly one more retained param: P analyses, ~P^3/2 metered steps.
// `name_pad` pads every param name to that many bytes.
static std::string rotation_src(int P, const std::string& main_body, size_t name_pad = 0) {
    auto nm = [&](int j) {
        std::string s = "s" + std::to_string(j);
        if (s.size() < name_pad) s += "_" + std::string(name_pad - s.size() - 1, 'x');
        return s;
    };
    std::string params, args;
    for (int j = 0; j < P; ++j) {
        params += (j ? ", " : "") + nm(j) + ": i64[]";
        args += (j ? ", " : "") + nm((j + P - 1) % P);
    }
    return "global gs: i64[] = [1];\n"
           "fn c0(" + params + ") -> i64 { gs = " + nm(0) + "; if (" + nm(0) + "[0] > 0) { return c0(" + args +
           "); } return 0; }\n"
           "fn main() -> i64 { " + main_body + " }\n";
}
// `c0(gs, ..., gs)` with arg `pos` replaced by `arg`.
static std::string rotation_call(int P, int pos, const std::string& arg) {
    std::string s = "return c0(";
    for (int j = 0; j < P; ++j) s += std::string(j ? ", " : "") + (j == pos ? arg : "gs");
    return s + ");";
}

static void test_borrow_retain_step_budget() {
    const std::unordered_map<std::string, NativeSig> natives;
    auto run = [&](const std::string& src, uint64_t budget, SemaResult& r, double& secs) {
        Program p;
        if (!parse_src(src, p)) return false;
        auto slots = slots_for(p);
        auto layouts = build_struct_layouts(p);
        SemaLimits lim;
        lim.borrow_retain_steps = budget;
        const auto t0 = std::chrono::steady_clock::now();
        r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr, &lim);
        secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return true;
    };
    const char* kBudget = "slice borrow/retain analysis exceeded its work budget";
    SemaResult r;
    double secs = 0;
    // Default budget: the larger of 2^23 and 64 per AST node.
    const uint64_t kFloor = uint64_t(1) << 23;

    // The fixed point is still exact under the meter: a 150-param rotation
    // (~2.5M steps, well inside the default budget) learns its LAST param
    // (s1) only after 150 analyses, and a stack view at that position is
    // rejected; all-global arguments are accepted.
    bool parsed = run(rotation_src(150, "let a: i64[2] = [1, 2]; " + rotation_call(150, 1, "a[..]")), 0, r, secs);
    std::printf("    rotation P=150: %llu steps (budget %llu), %.3f s\n",
                (unsigned long long)r.borrow_retain_steps, (unsigned long long)r.borrow_retain_budget, secs);
    check(parsed && !r.ok && has_error(r, "cannot pass a slice derived from a stack local to 'c0'") &&
              !has_error(r, kBudget) && r.borrow_retain_budget == kFloor && r.borrow_retain_steps < kFloor,
          "RV-frontend-0: a 150-param rotation converges under the default budget (last-learned param rejects a stack view)");
    parsed = run(rotation_src(150, rotation_call(150, 1, "gs")), 0, r, secs);
    check(parsed && r.ok, "RV-frontend-0: the 150-param rotation accepts global slices");

    // An injected budget drives the error path with a small program: the
    // compile fails with the budget error and stops right at the budget.
    parsed = run(rotation_src(40, rotation_call(40, 0, "gs")), 2000, r, secs);
    std::printf("    rotation P=40, budget 2000: %llu steps\n", (unsigned long long)r.borrow_retain_steps);
    check(parsed && !r.ok && has_error(r, kBudget) && has_error(r, "at fn 'c0'") &&
              r.borrow_retain_budget == 2000 && r.borrow_retain_steps > 2000 && r.borrow_retain_steps <= 2000 + 64,
          "RV-frontend-0: an injected small budget gives the budget error, metered to the step");
    // Same program, default budget: fine (the error above is the budget's).
    parsed = run(rotation_src(40, rotation_call(40, 0, "gs")), 0, r, secs);
    const uint64_t p40_steps = r.borrow_retain_steps;
    check(parsed && r.ok && p40_steps > 2000, "RV-frontend-0: the 40-param rotation compiles under the default budget");

    // The abort happens INSIDE one analysis: a single fn (analysed once: it
    // calls nothing) whose analysis walks a 1,500-element literal of slices
    // per slice param (about 3,000 steps) stops within a step of a
    // 1,000-step budget - the round-3 estimate charged this whole analysis a
    // handful of units and checked only between analyses.
    {
        std::string big = "let big: i64[][1500] = [";
        for (int k = 0; k < 1500; ++k) big += k ? ", z" : "z";
        big += "];";
        const std::string src = "global gs: i64[] = [1];\n"
                                "fn f(s: i64[], t: i64[]) -> i64 { gs = s; let z: i64[] = gs; " + big +
                                " return big[0][0]; }\nfn main() -> i64 { return f(gs, gs); }\n";
        parsed = run(src, 0, r, secs);
        const uint64_t one_analysis = r.borrow_retain_steps;
        if (!r.ok) for (const auto& e : r.errors) std::printf("    err: %s\n", e.msg.c_str());
        std::printf("    big-literal fn, one analysis: %llu steps\n", (unsigned long long)one_analysis);
        check(parsed && r.ok && one_analysis > 2000,
              "RV-frontend-0: one analysis of the big-literal fn costs > 2,000 metered steps");
        parsed = run(src, 1000, r, secs);
        check(parsed && !r.ok && has_error(r, kBudget) && has_error(r, "at fn 'f'") &&
                  r.borrow_retain_steps > 1000 && r.borrow_retain_steps <= 1000 + 64,
              "RV-frontend-0: the budget stops a single oversized analysis mid-walk");
    }

    // Long names are charged by length (one more step per 64 bytes of a
    // hashed name), so a 1 KB identifier cannot make a step 1 KB of work.
    parsed = run(rotation_src(40, rotation_call(40, 0, "gs"), 1024), 0, r, secs);
    check(parsed && r.ok && r.borrow_retain_steps > 5 * p40_steps,
          "RV-frontend-0: 1 KB param names charge more steps than short ones");

    // Default budget, adversarial size: a 600-param rotation needs ~150M
    // steps (> 2^23). It is rejected - a valid program the budget does not
    // cover - and the pass stops at the budget (under a second in a release
    // build; it ran ~9 s to acceptance before, and the round-3 estimate let
    // larger shapes run for minutes before its error). The wall-clock bound
    // is loose on purpose (sanitizer builds, loaded hosts).
    parsed = run(rotation_src(600, rotation_call(600, 0, "gs")), 0, r, secs);
    std::printf("    rotation P=600 (default budget): %llu steps, %.3f s\n",
                (unsigned long long)r.borrow_retain_steps, secs);
    check(parsed && !r.ok && has_error(r, kBudget) && r.borrow_retain_budget == kFloor &&
              r.borrow_retain_steps <= kFloor + 64 && secs < 120.0 * kTimeScale,
          "RV-frontend-0: a 600-param rotation hits the default budget and stops there");

    // Valid large shapes stay far below the budget: the pf_b repro and the
    // 3000-link chain + hub use well under 1% of it.
    parsed = run(borrow_retain_src(1000, 3000, ""), 0, r, secs);
    check(parsed && r.ok && r.borrow_retain_steps < kFloor / 100,
          "RV-frontend-0: 1000-hop chain + 3000 forwarders use < 1% of the default budget");

    // A struct-type DAG (each S{k} has three S{k-1} fields) made every
    // type_contains_slice query walk 3^k paths; the pre-pass asks once per
    // alias-closure step (S17: minutes). Memoized per struct: instant.
    {
        std::string src = "struct S0 { x: i64; }\n";
        for (int k = 1; k <= 17; ++k)
            src += "struct S" + std::to_string(k) + " { a: S" + std::to_string(k - 1) + "; b: S" +
                   std::to_string(k - 1) + "; c: S" + std::to_string(k - 1) + "; }\n";
        src += "global gs: i64[] = [1];\nfn f(s: i64[], tv: S17) -> i64 {";
        for (int k = 0; k < 50; ++k) src += " let w" + std::to_string(k) + ": S17 = tv;";
        src += " return 0; }\nfn main() -> i64 { return 0; }\n";
        parsed = run(src, 0, r, secs);
        std::printf("    struct DAG S17: %.3f s\n", secs);
        check(parsed && secs < 20.0 * kTimeScale, "RV-frontend-0: a 3-way struct-type DAG of depth 17 type-checks quickly");
    }
    // ... and the memoized answer is the walk's: a slice deep in a shared
    // struct DAG still makes the param slice-holding (a stack view stored
    // through it is rejected), and a DAG with no slice does not.
    {
        const std::string defs = "struct A { s: i64[]; n: i64; }\nstruct B { a: A; b: A; }\nstruct C { x: B; y: B; }\n"
                                 "global gc: C = C{ x: B{ a: A{ s: [1], n: 0 }, b: A{ s: [1], n: 0 } }, "
                                 "y: B{ a: A{ s: [1], n: 0 }, b: A{ s: [1], n: 0 } } };\n"
                                 "fn keep(c: C) -> i64 { gc = c; return 0; }\n";
        parsed = run(defs + "fn main() -> i64 { let v: i64[2] = [4, 5]; let a: A = A{ s: v[..], n: 1 }; "
                            "let c: C = C{ x: B{ a: a, b: a }, y: B{ a: a, b: a } }; return keep(c); }\n",
                     0, r, secs);
        check(parsed && !r.ok && has_error(r, "keep"),
              "RV-frontend-0: a slice deep in a shared struct DAG is still seen (stack view rejected)");
    }
    // The memo is filled without recursion (the old walk stopped at 65
    // frames; a recursive memo would follow the whole chain): a 3000-deep
    // struct chain, each struct wrapping the previous in a one-element
    // array, type-checks on a 512 KiB thread without a depth error.
    {
        std::string src = "struct S0 { f0: i64; }\n";
        for (int k = 1; k <= 3000; ++k)
            src += "struct S" + std::to_string(k) + " { f0: S" + std::to_string(k - 1) + "[1]; }\n";
        src += "global gs: i64[] = [1];\n"
               "fn keep(dst: S3000[], p: S3000) -> i64 { dst[0] = p; return 0; }\n"
               "fn shallow(dst: S10[], p: S10) -> i64 { dst[0] = p; return 0; }\n"
               "fn main() -> i64 { return 0; }\n";
        Program p;
        parsed = parse_src(src, p);
        bool threw = false;
        if (parsed) {
            auto slots = slots_for(p);
            auto layouts = build_struct_layouts(p);
            run_on_small_stack([&] {
                try { r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr); }
                catch (...) { threw = true; }
            });
        }
        check(parsed && !threw && r.ok, "RV-frontend-0: a 3000-deep struct chain type-checks on a 512 KiB stack");
    }
    // The memo walks StructLayout::fields, as the old walk did: a table whose
    // entry fills `fields` without `field_names` (a hand-built host table)
    // still has its slice field seen, so a stack view stored through it is
    // rejected. The same program with the table intact is the control.
    {
        const std::string src = "struct H { s: i64[]; n: i64; }\n"
                                "fn keep(dst: H[], h: H) -> i64 { dst[0] = h; return 0; }\n"
                                "fn main() -> i64 { let v: i64[2] = [4, 5]; let a: H[1] = [H{ s: [1], n: 0 }]; "
                                "return keep(a[..], H{ s: v[..], n: 1 }); }\n";
        for (int strip = 0; strip < 2; ++strip) {
            Program p;
            parsed = parse_src(src, p);
            if (!parsed) break;
            auto slots = slots_for(p);
            auto layouts = build_struct_layouts(p);
            if (strip) layouts["H"].field_names.clear();
            r = sema(p, natives, slots, 0, nullptr, &layouts, nullptr);
            if (strip && !has_error(r, "stack local to 'keep'"))
                for (const auto& e : r.errors) std::printf("    err: %s\n", e.msg.c_str());
            check(parsed && !r.ok && has_error(r, "cannot pass a slice derived from a stack local to 'keep'"),
                  strip ? "RV-frontend-0: a fields-only layout entry still exposes its slice field"
                        : "RV-frontend-0: a stack view stored through a struct's slice field is rejected");
        }
    }
}


// ------------------------------------------------------ slice views
// A view of global storage points into the globals block (it outlives every
// frame); a view of anything in a frame does not. The same cases, as source
// text, run through sema alone (the tests/lang valid_global_view_* and
// sema_invalid_global_view_* files run them end to end).
static SemaResult sema_src(const std::string& src) {
    const std::unordered_map<std::string, NativeSig> natives;
    Program p;
    if (!parse_src(src, p)) { SemaResult bad; bad.ok = false; return bad; }
    auto slots = slots_for(p);
    auto layouts = build_struct_layouts(p);
    return sema(p, natives, slots, 0, nullptr, &layouts, nullptr);
}

static void test_global_slice_views() {
    const std::string decl =
        "struct Pad { n: i64; data: i64[4]; }\n"
        "struct Inner { d: i64[2]; }\n"
        "struct Outer { items: Inner[]; }\n"
        "global TABLE: i64[3] = [1, 2, 3];\n"
        "global CUR: i64[] = [0];\n"
        "global PAD: Pad = PAD;\n"
        "global ROWS: Pad[3] = ROWS;\n"
        "global GRID: i64[2][3] = GRID;\n"
        "global STORE: Inner[2] = STORE;\n"
        "global G: Outer = Outer { };\n";
    struct Case { const char* name; const char* body; bool ok; };
    const Case cases[] = {
        {"return a view of a global array", "fn f() -> i64[] { return TABLE[..]; }", true},
        {"return a view of a global struct's array field", "fn f() -> i64[] { return PAD.data[..]; }", true},
        {"return a view of an array-of-struct element's field (runtime index)",
         "fn f(i: i64) -> i64[] { return ROWS[i].data[..]; }", true},
        {"return a view of a global array of arrays, element and nested view",
         "fn f() -> i64[] { return GRID[1][..]; } fn g() -> i64[] { return GRID[..][2][..]; }", true},
        {"store a global view into a slice global", "fn f() -> i64 { CUR = TABLE[..]; return 0; }", true},
        {"store a global view into a global struct's slice field",
         "fn f() -> i64 { G.items = STORE[..]; return 0; }", true},
        {"return a slice-typed global", "fn f() -> i64[] { return CUR; }", true},
        {"return a global view through two call levels",
         "fn a() -> i64[] { return TABLE[..]; } fn b() -> i64[] { return a(); } fn c() -> i64[] { return b(); }", true},
        {"return a global view through a borrowing parameter",
         "fn id(s: i64[]) -> i64[] { return s; } fn f() -> i64[] { return id(TABLE[..]); }", true},
        {"alias of a global view returned", "fn f() -> i64[] { let v: i64[] = TABLE[..]; return v; }", true},
        {"alias of a nested global view returned", "fn f() -> i64[] { let v: i64[] = GRID[..][2][..]; return v; }", true},
        {"alias of a nested global view struct field returned",
         "fn f(i: i64) -> i64[] { let v: i64[] = ROWS[..][i].data[..]; return v; }", true},
        {"alias of a global view stored in a slice global",
         "fn f() -> i64 { let v = TABLE[..]; CUR = v; return 0; }", true},
        {"slice ArrayLit return stays rejected", "fn f() -> i64[] { return [1, 2, 3]; }", false},
        {"view of a local array", "fn f() -> i64[] { let a: i64[3]; return a[..]; }", false},
        {"view of a by-value array parameter", "fn f(a: i64[3]) -> i64[] { return a[..]; }", false},
        {"view of a by-value struct parameter's array", "fn f(p: Pad) -> i64[] { return p.data[..]; }", false},
        {"view of a local struct's array field",
         "fn f() -> i64[] { let p: Pad = PAD; return p.data[..]; }", false},
        {"view of a local copy of a global",
         "fn f() -> i64[] { let a: i64[3] = TABLE; return a[..]; }", false},
        {"view of a local that shadows the global",
         "fn f() -> i64[] { let TABLE: i64[3]; return TABLE[..]; }", false},
        {"view of a parameter that shadows the global",
         "fn f(TABLE: i64[3]) -> i64[] { return TABLE[..]; }", false},
        {"view of a local declared in an inner scope that shadows the global",
         "fn f(c: bool) -> i64[] { if (c) { let TABLE: i64[3]; return TABLE[..]; } return TABLE[..]; }", false},
        {"alias re-bound from a view of a shadowing local in an inner scope",
         "fn f(c: bool) -> i64[] { let mut v: i64[] = TABLE[..]; "
         "if (c) { let TABLE: i64[3]; v = TABLE[..]; } return v; }", false},
        {"alias that may hold a local view on one path",
         "fn f(c: bool) -> i64[] { let a: i64[3]; let mut v: i64[] = TABLE[..]; if (c) { v = a[..]; } return v; }", false},
        {"loop: return before the store that shadows the global",
         "fn f(n: i64) -> i64[] { let mut v: i64[] = TABLE[..]; let mut i: i64 = 0; "
         "while (i < n) { if (i == 1) { return v; } let TABLE: i64[3]; v = TABLE[..]; i = i + 1; } return v; }", false},
        {"view of an element reached through a slice field of a global",
         "fn f() -> i64[] { return G.items[0].d[..]; }", false},
        {"view of a slice parameter's element",
         "fn f(ps: Pad[]) -> i64[] { return ps[0].data[..]; }", false},
        {"a stack view stored into a slice global stays rejected",
         "fn f() -> i64 { let a: i64[3]; CUR = a[..]; return 0; }", false},
        {"stack view returned through an assignment expression",
         "fn f() -> i64[] { let a: i64[3]; let mut s: i64[] = [0]; return (s = a[..]); }", false},
        {"stack view stored into a global through an assignment expression",
         "fn f() -> i64 { let a: i64[3]; let mut s: i64[] = [0]; CUR = (s = a[..]); return 0; }", false},
        {"stack view passed to a retaining callee through an assignment expression",
         "fn keep(s: i64[]) -> i64 { CUR = s; return 0; } "
         "fn f() -> i64 { let a: i64[3]; let mut s: i64[] = [0]; return keep(s = a[..]); }", false},
        {"stack view passed to an opaque callee through an assignment expression",
         "fn f(cb: fn(i64[]) -> i64) -> i64 { let a: i64[3]; let mut s: i64[] = [0]; return cb(s = a[..]); }", false},
    };
    for (const auto& c : cases) {
        const SemaResult r = sema_src(decl + c.body + "\n");
        if (c.ok) {
            if (!r.ok) for (const auto& e : r.errors) std::printf("    err: line %u: %s\n", e.line, e.msg.c_str());
            check(r.ok, (std::string("slice views: ") + c.name + " compiles").c_str());
        } else {
            check(!r.ok && has_error(r, "derived from a stack local"),
                  (std::string("slice views: ") + c.name + " is rejected as a stack view").c_str());
        }
    }
    // By-ref capturing lambda wrapped in an assignment expression must still be rejected on escape.
    {
        const SemaResult r = sema_src(
            "global GL: fn(i64) -> i64 = fn(y: i64) -> i64 { return y; };\n"
            "fn make() -> i64 {\n"
            "    let mut x: i64 = 10;\n"
            "    let mut l = fn(y: i64) -> i64 { return y; };\n"
            "    GL = (l = fn[&x](y: i64) -> i64 { x = x + y; return x; });\n"
            "    return 0;\n"
            "}\n");
        check(!r.ok && has_error(r, "by-ref capture escapes creating frame"),
              "slice views: by-ref lambda stored via AssignExpr is rejected");
    }
}


// ------------------------------------------------------ migration hints
// One failing program per breaking rule: the original diagnostic text stays
// (tests and users grep for it) and the one-line fix follows it.
static void test_migration_hints() {
    auto handle_i64_i64 = [](bool recorded) {
        Type t = make_prim(Prim::I64);
        t.is_fn_handle = true;
        if (recorded) {
            t.has_recorded_sig = true;
            t.recorded_params.push_back(std::make_shared<Type>(make_prim(Prim::I64)));
            t.recorded_ret = std::make_shared<Type>(make_prim(Prim::I64));
        }
        return t;
    };
    std::unordered_map<std::string, NativeSig> natives;
    {
        NativeSig cs;   // coroutine_start(body: fn, arg: i64) -> i64: the body stays a bare fn
        cs.name = "coroutine_start";
        cs.ret = make_prim(Prim::I64);
        cs.params = {handle_i64_i64(false), make_prim(Prim::I64)};
        natives["coroutine_start"] = cs;
        NativeSig ts;   // thread_spawn(worker: fn(i64) -> i64, arg: i64) -> i64
        ts.name = "thread_spawn";
        ts.ret = make_prim(Prim::I64);
        ts.params = {handle_i64_i64(true), make_prim(Prim::I64)};
        natives["thread_spawn"] = ts;
    }
    // A linked module `lib`: apply(g: fn(i64)->i64, v) and get() -> fn(i64)->i64.
    ModuleExport apply;
    apply.fn_name = "apply"; apply.module_id = 4; apply.slot = 1;
    apply.ret = make_prim(Prim::I64);
    apply.params = {handle_i64_i64(true), make_prim(Prim::I64)};
    ModuleExport get;
    get.fn_name = "get"; get.module_id = 4; get.slot = 2;
    get.ret = handle_i64_i64(true);
    ModuleExportTable mt;
    mt["lib"] = {apply, get};

    auto run = [&](const std::string& src, const SemaLimits* lim = nullptr, const char* ghost = nullptr) {
        Program p;
        if (!parse_src(src, p)) { SemaResult bad; bad.ok = false; return bad; }
        auto slots = slots_for(p);
        if (ghost) slots[ghost] = 5;
        auto layouts = build_struct_layouts(p);
        return sema(p, natives, slots, 0, nullptr, &layouts, &mt, lim);
    };
    struct Rule { const char* what; std::string src; const char* text; const char* hint; };
    const std::string rd =
        "fn rd(s: i64[], i: i64) -> i64 { return s[i]; }\n"
        "fn inc(x: i64) -> i64 { return x + 1; }\n";
    const Rule rules[] = {
        {"a: slice literal return", "fn mk() -> i64[] { return [1, 2, 3]; }",
         "cannot return a slice/view derived from a stack local",
         "pass a caller-owned buffer (fn fill(out: i64[]) ... let b: i64[3]; fill(b[..])) "
         "or return a slice of a global array or a slice global"},
        {"a: view of a stack array return", "fn mk() -> i64[] { let a: i64[2]; return a[..]; }",
         "cannot return a slice/view derived from a stack local",
         "or return a slice of a global array or a slice global"},
        {"b: slice global initializer", "global MSG: u8[] = \"he\";\nfn main() -> i64 { return 0; }",
         "slice global 'MSG' initializer must be an array literal",
         "to start from a string's bytes write them as an array literal ([104, 101]); for a view or "
         "alias declare a global fixed array and use ARR[..] where you need the slice"},
        {"c: nested slice in a global initializer",
         "struct H { s: u8[]; n: i64; }\nglobal G: H = H { s: [1, 2, 3], n: 7 };",
         "a slice nested inside a global's aggregate initializer",
         "omit the slice field (or initialize u8[] with \"\") and assign a slice global or "
         "global-array view in your @entry function, or use a fixed-array field"},
        {"d: handle passed to another module", "link \"lib.em\" as lib;\n" + rd +
         "fn main() -> i64 { return lib::apply(&inc, 1); }",
         "cannot cross a module boundary",
         "compile the modules together with import so handles and lambdas stay in one module, "
         "or pass data (an op code) and match on it inside the callee module"},
        {"d: handle returned by another module", "link \"lib.em\" as lib;\n"
         "fn main() -> i64 { let h = lib::get(); return h(1); }",
         "returns a fn handle / lambda, which cannot cross a module boundary",
         "compile the modules together with import so handles and lambdas stay in one module"},
        {"d: &mod::fn of a handle-taking export", "link \"lib.em\" as lib;\n"
         "fn main() -> i64 { let h = &lib::apply; return 0; }",
         "its signature holds a fn handle / lambda, which cannot cross a module boundary",
         "or pass data (an op code) and match on it inside the callee module"},
        {"e: recorded handle into a bare fn param", rd +
         "fn call(f: fn) -> i64 { return 0; }\nfn main() -> i64 { return call(&rd); }",
         "expected fn, got fn(i64[], i64) -> i64",
         "declare the parameter as fn(i64[], i64) -> i64 instead of bare fn"},
        {"e: more than 4 args through a bare fn",
         "fn call(f: fn) -> i64 { return f(1, 2, 3, 4, 5); }",
         "may pass at most 4 scalar args",
         "declare the parameter as fn(i64, i64, i64, i64, i64) -> i64 (the full signature) instead of bare fn"},
        {"e: a slice through a bare fn", "fn call(f: fn, a: i64[]) -> i64 { return f(a, 1); }",
         "cannot be passed through a bare `fn` handle",
         "declare the parameter as fn(i64[], i64) -> i64 instead of bare fn"},
        {"e: a struct through a bare fn names the actual arg type",
         "struct P { x: i64; }\nfn call(f: fn, p: P) -> i64 { return f(p); }",
         "cannot be passed through a bare `fn` handle",
         "declare the parameter as fn(P) -> i64 instead of bare fn"},
        {"e: struct return into a bare fn",
         "struct P { x: i64; }\nfn mk(x: i64) -> P { return P { x: x }; }\n"
         "fn call(f: fn) -> i64 { return 0; }\nfn main() -> i64 { return call(&mk); }",
         "expected fn, got fn(i64) -> P",
         "declare the parameter as fn(i64) -> P instead of bare fn"},
        {"f: lambda where a handle is used elsewhere",
         "fn inc(x: i64) -> i64 { return x + 1; }\n"
         "fn twice(f: fn(i64) -> i64, x: i64) -> i64 { return f(f(x)); }\n"
         "fn main() -> i64 { let l = fn(x: i64) -> i64 { return x + 10; };\n"
         "  return twice(l, 1) + twice(&inc, 1); }",
         "expected lambda fn(i64) -> i64, got fn(i64) -> i64",
         "a plain function and a lambda are different types: wrap the function in a lambda "
         "(fn(x: i64) -> i64 { return f(x); }) or make every use the same kind"},
        {"f: lambda stored in a slot that holds a plain handle",
         "fn id(x: i64) -> i64 { return x; }\nglobal CB: fn(i64) -> i64 = &id;\n"
         "fn install(k: i64) { CB = fn(x: i64) -> i64 { return x + k; }; }",
         "assignment type mismatch (fn(i64) -> i64 = lambda fn(i64) -> i64)",
         "pass &f of a named function here, or make every use of this slot a lambda"},
        {"h: @entry with a parameter", "@entry fn main(seed: i64) -> i64 { return seed; }",
         "cannot be called by the host",
         "annotated host functions take no parameters; keep state in a global and read host data "
         "through natives (see docs/LIFECYCLE.md)"},
        {"j: coroutine_start body with two parameters",
         "fn body(a: i64, b: i64) -> i64 { yield a; return b; }\n"
         "fn main() -> i64 { return coroutine_start(&body, 1); }",
         "coroutine_start: the coroutine body must be",
         "the body must be fn() -> i64 or fn(i64) -> i64; return 0 from a void body and pass extra state "
         "through a global"},
        {"k: thread_spawn worker with two parameters",
         "fn worker(a: i64, b: i64) { }\nfn main() -> i64 { return thread_spawn(&worker, 1); }",
         "arg 1 of 'thread_spawn': expected fn(i64) -> i64",
         "a thread worker must be fn(i64) -> i64; return 0 from a void worker and pass extra state "
         "through a global"},
        {"k: thread_spawn worker passed as method receiver",
         "fn worker(a: i64, b: i64) -> i64 { return a + b; }\n"
         "fn main() -> i64 { let f = &worker; return f.thread_spawn(1); }",
         "receiver of 'thread_spawn': expected fn(i64) -> i64",
         "a thread worker must be fn(i64) -> i64; return 0 from a void worker and pass extra state "
         "through a global"},
    };
    for (const auto& rule : rules) {
        const SemaResult r = run(rule.src);
        const bool text = has_error(r, rule.text);
        const bool hint = has_error(r, rule.hint);
        if (!(text && hint)) for (const auto& e : r.errors) std::printf("    err: %s\n", e.msg.c_str());
        check(!r.ok && text && hint, (std::string("hint ") + rule.what + ": original text and fix").c_str());
    }
    // g (was: "same global name in two namespaces" rejected): globals are keyed by
    // QUALIFIED name now, so the same bare name in distinct namespaces / top level
    // is accepted; a duplicate within ONE namespace (or two top-level globals) is
    // still a sema error.
    {
        const SemaResult ok = run("namespace a { global count: i64 = 1; }\nnamespace b { global count: i32 = 2; }\n"
                                  "global count: f64 = 3.0;\nfn main() -> i64 { return a::count + (b::count as i64); }");
        if (!ok.ok) for (const auto& e : ok.errors) std::printf("    err: %s\n", e.msg.c_str());
        check(ok.ok, "g: the same global name in two namespaces + top level is accepted");
        const SemaResult dn = run("namespace a { global count: i64 = 1; global count: i64 = 2; }\n"
                                  "fn main() -> i64 { return 0; }");
        check(!dn.ok && has_error(dn, "duplicate global declaration 'a::count'"),
              "g: a duplicate global inside ONE namespace is still rejected");
        const SemaResult dt = run("global count: i64 = 1;\nglobal count: i64 = 2;\nfn main() -> i64 { return 0; }");
        check(!dt.ok && has_error(dt, "duplicate global declaration 'count'"),
              "g: two top-level globals of one name are still rejected");
    }
    // i: a host-map name with no declaration (the host's slot map names it).
    {
        const SemaResult r = run("fn main() -> i64 { ghost(1); return 0; }", nullptr, "ghost");
        check(!r.ok && has_error(r, "has a dispatch slot in the host's slot map") &&
                  has_error(r, "declare it, or build the slot map for this module with assign_script_slots"),
              "hint i: a host-map name without a declaration names assign_script_slots");
    }
    // k2: the worker hint belongs to the worker argument only; a plain scalar mismatch gets none.
    {
        const SemaResult r = run("fn worker(a: i64) -> i64 { return a; }\n"
                                 "fn main() -> i64 { return thread_spawn(&worker, 1.5); }");
        check(!r.ok && has_error(r, "arg 2 of 'thread_spawn'") && !has_error(r, "a thread worker must be"),
              "hint k: the thread worker hint is not shown for a scalar argument mismatch");
    }
    // l: the borrow/retain budget names the embedder knob and the script fixes.
    {
        SemaLimits lim;
        lim.borrow_retain_steps = 2000;
        const SemaResult r = run(rotation_src(40, rotation_call(40, 0, "gs")), &lim);
        check(!r.ok && has_error(r, "slice borrow/retain analysis exceeded its work budget") &&
                  has_error(r, "SemaLimits::borrow_retain_steps") &&
                  has_error(r, "pass fewer slice params around call cycles (a struct param containing a "
                               "slice still counts), pass one slice plus offsets or use a global, "
                               "or break the call cycles"),
              "hint l: the budget error names SemaLimits::borrow_retain_steps and the script fixes");
    }
}

// ---------------------------------------------------------------- K1 callable reachability
// type_contains_callable is a reachability question on the struct GRAPH,
// answered by one linear reverse-edge pass per Checker (seed = structs with a
// callable field; propagate to every struct that reaches one). The old walk
// expanded the struct TREE: ~1 KB of doubling structs was exponential, and a
// self-referential slice cycle was unrolled to depth 64 and then answered a
// conservative `true`.
// Behaviour change pinned here: any type with NO reachable callable now
// answers false (a recursive struct, a 70-deep by-value chain and a 40-deep
// slice chain used to answer true at the depth-64 cap).
static SemaResult k1_run(const std::string& src, double& secs) {
    Program p;
    if (!parse_src(src, p)) { secs = 0; return SemaResult{}; }
    auto slots = slots_for(p);
    auto layouts = build_struct_layouts(p);
    auto t0 = std::chrono::steady_clock::now();
    SemaResult r = sema(p, natives_none(), slots, 0, nullptr, &layouts, nullptr);
    secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return r;
}
static int count_errors(const SemaResult& r, const char* needle) {
    int n = 0;
    for (const auto& e : r.errors)
        if (e.msg.find(needle) != std::string::npos) ++n;
    return n;
}
static void test_k1_callable_reachability() {
    const char* kInit = "must be initialized";
    double secs = 0;
    SemaResult r;

    // (e) existing behaviour on the simple shapes
    r = k1_run("struct H { f: fn(i64) -> i64; n: i64; }\nstruct P { a: i64; }\n"
               "fn main() -> i64 { let a: fn(i64) -> i64; let b: H; let c: H[2]; let d: P; let e: P[2]; return 0; }\n", secs);
    check(!r.ok && count_errors(r, kInit) == 3,
          "K1: typed let w/o initializer rejected for fn handle, struct-with-handle, array-of-struct-with-handle only");
    r = k1_run("fn main() -> i64 { let l: fn(i64) -> i64 = fn(x: i64) -> i64 { return x; }; let g: fn(i64) -> i64; return l(1); }\n", secs);
    check(!r.ok && count_errors(r, kInit) == 1, "K1: a lambda-capable fn-typed let w/o initializer is rejected");

    // (a) exponential bombs: slice version to S30, with and without a callable at the bottom
    for (int callable = 0; callable < 2; ++callable) {
        std::string src = callable ? "struct S0 { f: fn(i64) -> i64; }\n" : "struct S0 { x: i64; }\n";
        for (int k = 1; k <= 30; ++k)
            src += "struct S" + std::to_string(k) + " { a: S" + std::to_string(k - 1) + "[]; b: S" +
                   std::to_string(k - 1) + "[]; }\n";
        src += "fn main() -> i64 { let v: S30; let w: S30[2]; let u: S15; return 0; }\n";
        r = k1_run(src, secs);
        std::printf("    slice bomb S30 (callable=%d): %.4f s\n", callable, secs);
        check(secs < 1.0 * kTimeScale && (callable ? (!r.ok && count_errors(r, kInit) == 3) : r.ok),
              callable ? "K1: slice bomb S30 with a callable at the bottom: 3 rejections, fast"
                       : "K1: slice bomb S30 with no callable: accepted, fast");
    }
    // value bomb (a by-value doubling chain, size 2^12 * 8)
    for (int callable = 0; callable < 2; ++callable) {
        std::string src = callable ? "struct S0 { f: fn(i64) -> i64; }\n" : "struct S0 { x: i64; }\n";
        for (int k = 1; k <= 12; ++k)
            src += "struct S" + std::to_string(k) + " { a: S" + std::to_string(k - 1) + "; b: S" +
                   std::to_string(k - 1) + "; }\n";
        src += "fn main() -> i64 { let v: S12; return 0; }\n";
        r = k1_run(src, secs);
        check(secs < 1.0 * kTimeScale && (callable ? (!r.ok && count_errors(r, kInit) == 1) : r.ok),
              callable ? "K1: by-value bomb S12 with a callable: rejected" : "K1: by-value bomb S12 with none: accepted");
    }

    // (b)/(c) the A/B cycle, BOTH field orders and BOTH query orders. A reaches
    // the callable directly and B only through A: the reverse-edge pass must
    // mark B (a source of an edge into A) whatever order the fields or the
    // queries come in.
    for (int fo = 0; fo < 2; ++fo)
        for (int qo = 0; qo < 2; ++qo) {
            std::string a = fo ? "struct A { f: fn(i64) -> i64; b: B[]; }\n" : "struct A { b: B[]; f: fn(i64) -> i64; }\n";
            std::string src = a + "struct B { a: A[]; }\n" + "fn main() -> i64 { " +
                              (qo ? "let b: B; let a: A;" : "let a: A; let b: B;") + " return 0; }\n";
            r = k1_run(src, secs);
            check(!r.ok && count_errors(r, kInit) == 2,
                  "K1: A/B cycle with a callable: both A and B lets rejected (field/query order variants)");
            // separate functions (the reachable set is built once per Checker, so it spans the program)
            src = a + "struct B { a: A[]; }\n" + "fn f1() -> i64 { " + (qo ? "let b: B;" : "let a: A;") +
                  " return 0; }\nfn f2() -> i64 { let b: B; return 0; }\n"
                  "fn f3() -> i64 { let a: A; return 0; }\nfn main() -> i64 { return 0; }\n";
            r = k1_run(src, secs);
            check(!r.ok && count_errors(r, kInit) == 3, "K1: A/B cycle: the reachable set spans functions (3 rejections)");
        }
    // a cycle through a third struct, and a second root outside the cycle
    r = k1_run("struct A { x: B[]; }\nstruct B { y: C[]; z: A[]; }\nstruct C { w: A[]; f: fn(i64) -> i64; }\n"
               "fn main() -> i64 { let b: B; let a: A; let c: C; return 0; }\n", secs);
    check(!r.ok && count_errors(r, kInit) == 3, "K1: three-struct cycle, callable at one node: all three roots rejected");
    // (c) the same cycle with no callable at all is accepted (the old depth-64 cut-off said true)
    for (int fo = 0; fo < 2; ++fo) {
        std::string a = fo ? "struct A { n: i64; b: B[]; }\n" : "struct A { b: B[]; n: i64; }\n";
        r = k1_run(a + "struct B { a: A[]; }\nfn main() -> i64 { let a: A; let b: B; let c: A[2]; return 0; }\n", secs);
        check(r.ok, "K1: self-referential slice cycle with NO callable is accepted");
    }
    // the cycle amplifier from the review: A { y: A[]; x: S11[]; } over a doubling DAG
    {
        std::string src = "struct S0 { x: i64; }\n";
        for (int k = 1; k <= 11; ++k)
            src += "struct S" + std::to_string(k) + " { a: S" + std::to_string(k - 1) + "[]; b: S" +
                   std::to_string(k - 1) + "[]; }\n";
        src += "struct A { y: A[]; x: S11[]; }\nstruct Z { y: Z[]; x: S11[]; f: fn(i64) -> i64; }\n"
               "fn main() -> i64 { let a: A; let a2: A; let z: Z; return 0; }\n";
        r = k1_run(src, secs);
        check(secs < 1.0 * kTimeScale && !r.ok && count_errors(r, kInit) == 1, "K1: self-referential cycle over a doubling DAG: fast, exact");
    }
    // global initializer: a non-bakeable handle is rejected with exactly ONE error (the handle position),
    // and the `&two` twin is accepted, so the test depends on the handle detection and nothing else
    for (int fo = 0; fo < 2; ++fo) {
        std::string a = fo ? "struct A { f: fn(i64) -> i64; n: i64; }\n" : "struct A { n: i64; f: fn(i64) -> i64; }\n";
        std::string pre = a + "struct C { n: i64; }\nstruct B { a: A; c: C; }\n"
                          "fn two(x: i64) -> i64 { return x * 2; }\nfn mk() -> fn(i64) -> i64 { return &two; }\n";
        // a sibling query first (fills the callable set), then the guarded global
        r = k1_run(pre + "global gc: C = C { n: 1 };\nglobal gbad: B = B { a: A { f: mk(), n: 1 }, c: C { n: 2 } };\n"
                         "fn main() -> i64 { return 0; }\n", secs);
        check(!r.ok && r.errors.size() == 1 && has_error(r, "global initializer must be"),
              "K1: global B with a non-bakeable handle: exactly one error (the handle)");
        r = k1_run(pre + "global gok: B = B { a: A { f: &two, n: 1 }, c: C { n: 2 } };\nfn main() -> i64 { return 0; }\n", secs);
        check(r.ok, "K1: the same global with a bakeable `&fn` is accepted");
    }
    // a root that reaches a callable through one slice field: A is marked (it has an edge into B, which
    // holds the handle); C, the target of its other field, is not (the pass marks only structs that reach a seed)
    for (int fo = 0; fo < 2; ++fo) {
        std::string ab = fo ? "struct A { x: C[]; y: B[]; }\n" : "struct A { y: B[]; x: C[]; }\n";
        r = k1_run("struct C { n: i64; }\nstruct B { f: fn(i64) -> i64; }\n" + ab +
                   "fn main() -> i64 { let a: A; let c: C; return 0; }\n", secs);
        check(!r.ok && count_errors(r, kInit) == 1 && r.errors.size() == 1,
              "K1: A reaches a handle through one slice field, C does not: exactly one error");
    }
    // deep acyclic chains: with no callable they are accepted (old depth-64 cap said true); with one, rejected
    for (int slice = 0; slice < 2; ++slice)
        for (int callable = 0; callable < 2; ++callable) {
            const int n = slice ? 40 : 70;
            std::string src = callable ? "struct C0 { f: fn(i64) -> i64; }\n" : "struct C0 { x: i64; }\n";
            for (int k = 1; k <= n; ++k)
                src += "struct C" + std::to_string(k) + " { a: C" + std::to_string(k - 1) + (slice ? "[]" : "") + "; }\n";
            src += "fn main() -> i64 { let v: C" + std::to_string(n) + "; return 0; }\n";
            r = k1_run(src, secs);
            check(callable ? (!r.ok && count_errors(r, kInit) == 1) : r.ok,
                  slice ? "K1: 40-deep slice chain: answer follows reachability, not the depth cap"
                        : "K1: 70-deep by-value chain: answer follows reachability, not the depth cap");
        }
    // shared callable-free region + many callable roots (the shape that re-walked the region once per root)
    {
        const int N = 4095;   // region: a binary tree of N structs linked by slices
        std::string src;
        for (int i = N - 1; i >= 0; --i) {
            const int l = 2 * i + 1, rr = 2 * i + 2;
            src += "struct T" + std::to_string(i) + " {";
            if (l < N) src += " l: T" + std::to_string(l) + "[];";
            if (rr < N) src += " r: T" + std::to_string(rr) + "[];";
            if (l >= N) src += " n: i64;";
            src += " }\n";
        }
        const int K = 4000;
        for (int i = 0; i < K; ++i) src += "struct R" + std::to_string(i) + " { z: fn(i64) -> i64; a: T0[]; }\n";
        src += "fn main() -> i64 {";
        for (int i = 0; i < K; ++i) src += " let v" + std::to_string(i) + ": R" + std::to_string(i) + ";";
        src += " let t: T0; return 0; }\n";
        r = k1_run(src, secs);
        std::printf("    shared region x %d callable roots: %.3f s\n", K, secs);
        check(secs < 1.5 * kTimeScale && !r.ok && count_errors(r, kInit) == K, "K1: 4095-struct shared region under 4000 callable roots: linear, exact");
    }
    // (d) wide leaves: 4000 structs, 2000 leaves of 50 primitive fields, 1000 typed lets
    {
        std::string src;
        for (int i = 0; i < 2000; ++i) {
            src += "struct L" + std::to_string(i) + " {";
            for (int f = 0; f < 50; ++f) src += " p" + std::to_string(f) + ": i64;";
            src += " }\n";
        }
        for (int i = 1999; i >= 0; --i) {
            auto child = [&](int c) {
                return c < 2000 ? "T" + std::to_string(c) : "L" + std::to_string(c - 2000);
            };
            src += "struct T" + std::to_string(i) + " { l: " + child(2 * i + 1) + "[]; r: " + child(2 * i + 2) + "[]; }\n";
        }
        src += "fn main() -> i64 {";
        for (int i = 0; i < 1000; ++i) src += " let v" + std::to_string(i) + ": T0;";
        src += " return 0; }\n";
        r = k1_run(src, secs);
        std::printf("    wide leaves, 1000 typed lets: %.3f s\n", secs);
        check(secs < 2.0 * kTimeScale && r.ok, "K1: 4000-struct tree with wide leaves, 1000 typed lets: accepted, fast");
    }
}

// ------------------------------------------------ struct_layout_fingerprint
// The fingerprint of a root struct hashes the closure of the structs it
// reaches (through fields, elements and recorded signatures), each visited
// once. These checks pin the behaviour, not the implementation: a change
// anywhere in the closure changes the root; a struct outside the closure does
// not; a slice cycle terminates; a widened slice DAG is not expanded as a tree.
static uint64_t fp_of(const std::string& src, const char* root, double* secs = nullptr) {
    Program p;
    check(parse_src(src, p), "FP: parse");
    auto layouts = build_struct_layouts(p);
    auto t0 = std::chrono::steady_clock::now();
    const uint64_t h = struct_layout_fingerprint(root, layouts);
    if (secs) *secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return h;
}
static void test_struct_fingerprint_closure() {
    // (a) a layout change two levels down (A -> B -> C) changes the ROOT
    const uint64_t base = fp_of("struct C { x: i64; }\nstruct B { c: C; }\nstruct A { b: B; }\n", "A");
    check(base != 0, "FP: root fingerprint is nonzero");
    check(base != fp_of("struct C { x: i32; y: i32; }\nstruct B { c: C; }\nstruct A { b: B; }\n", "A"),
          "FP: leaf layout change two levels down (by value) changes the root fingerprint");
    check(base != fp_of("struct C { x: i64; y: i64; }\nstruct B { c: C; }\nstruct A { b: B; }\n", "A"),
          "FP: a field added to the leaf two levels down changes the root fingerprint");
    check(fp_of("struct C { x: i64; }\nstruct B { c: C[]; }\nstruct A { b: B[]; }\n", "A") !=
          fp_of("struct C { x: i32; }\nstruct B { c: C[]; }\nstruct A { b: B[]; }\n", "A"),
          "FP: leaf change two levels down (through slices) changes the root fingerprint");
    // (b) a struct the root does not reach leaves it unchanged
    check(base == fp_of("struct C { x: i64; }\nstruct B { c: C; }\nstruct A { b: B; }\n"
                        "struct Z { q: i64; r: Z[]; }\n", "A"),
          "FP: an unrelated struct leaves the root fingerprint unchanged");
    // (c) a self-referential slice struct: terminates, stable, nonzero, sensitive
    const char* self_ref = "struct N { next: N[]; v: i64; }\n";
    const uint64_t s1 = fp_of(self_ref, "N"), s2 = fp_of(self_ref, "N");
    check(s1 != 0 && s1 == s2, "FP: self-referential slice struct terminates with a stable, nonzero fingerprint");
    check(s1 != fp_of("struct N { next: N[]; v: i32; }\n", "N"),
          "FP: a field change in a self-referential slice struct changes its fingerprint");
    // (d) a 16-level tripling slice DAG must not be expanded as a tree (3^16 visits; the old
    // tree-expanding walk took about 10 s here, the closure takes microseconds)
    std::string src = "struct S0 { x: i64; }\n";
    for (int k = 1; k <= 16; ++k) {
        const std::string prev = "S" + std::to_string(k - 1) + "[]";
        src += "struct S" + std::to_string(k) + " { a: " + prev + "; b: " + prev + "; c: " + prev + "; }\n";
    }
    double secs = 0;
    const uint64_t d1 = fp_of(src, "S16", &secs);
    std::printf("    S16 slice DAG fingerprint: %.6f s\n", secs);
    check(d1 != 0 && secs < 1.0 * kTimeScale, "FP: 16-level tripling slice DAG fingerprints in under 1 s");
}

// ------------------------------------------------ ConstInitPass regression tests
// Pins three fixes in ConstInitPass / sema:
//  (1) function-body constexpr folding runs AFTER ConstInitPass so heavy
//      runtime-body folds cannot starve const-from-const global initializers;
//  (2) global-init typechecking sets current_ns = g.ns so a bare in-namespace
//      constexpr call taking another const resolves;
//  (3) ConstInitPass::visit uses an iterative DFS so deep reversed const
//      chains fold cleanly on a 512 KiB thread stack (and cycles still error).
static void test_const_init_fixes() {
    auto qualified_slots = [](Program& p) {
        std::unordered_map<std::string, int> slots;
        int i = 0;
        for (auto& f : p.funcs) {
            f.slot = i;
            slots[f.ns.empty() ? f.name : f.ns + "::" + f.name] = i++;
        }
        return slots;
    };
    auto find_const_int = [](const Program& p, const char* name, int64_t& out) -> bool {
        for (const auto& g : p.globals) {
            if (g.name == name && g.init) {
                if (auto* lit = dynamic_cast<const IntLit*>(g.init.get())) {
                    out = lit->v;
                    return true;
                }
            }
        }
        return false;
    };

    // (1) Step-budget starvation: unrelated fn body burns > 8M constexpr steps,
    // yet const B = burn(A) still folds before fn bodies run.
    {
        std::string src =
            "constexpr fn burn(n: i64) -> i64 {\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < n) { s = s + 1; i = i + 1; }\n"
            "    return s;\n"
            "}\n"
            "const A: i64 = 5;\n"
            "const B: i64 = burn(A);\n"
            "fn unrelated() -> i64 {\n"
            "    let mut acc: i64 = 0;\n";
        for (int k = 0; k < 25; ++k) src += "    acc = acc + burn(80000);\n";
        src += "    return acc;\n}\nfn main() -> i64 { return B; }\n";
        Program p;
        check(parse_src(src, p), "CI1: parse step-budget test");
        auto slots = qualified_slots(p);
        auto layouts = build_struct_layouts(p);
        SemaResult r = sema(p, natives_none(), slots, 0, nullptr, &layouts, nullptr);
        int64_t bv = -1;
        check(r.ok && find_const_int(p, "B", bv) && bv == 5,
              "CI1: heavy fn-body constexpr folds do not starve const-from-const global init");
    }

    // (2) Namespaced bare constexpr call in a const initializer taking another const.
    {
        const char* src =
            "namespace N {\n"
            "    constexpr fn dbl(x: i64) -> i64 { return x * 2; }\n"
            "    const X: i64 = 10;\n"
            "    const A: i64 = dbl(X);\n"
            "}\n"
            "fn main() -> i64 { return N::A; }\n";
        Program p;
        check(parse_src(src, p), "CI2: parse namespaced const-from-const test");
        auto slots = qualified_slots(p);
        auto layouts = build_struct_layouts(p);
        SemaResult r = sema(p, natives_none(), slots, 0, nullptr, &layouts, nullptr);
        int64_t av = -1;
        check(r.ok && find_const_int(p, "A", av) && av == 20,
              "CI2: bare in-namespace constexpr call in const init resolves and folds");
    }

    // (3) Deep reversed const chain on a 512 KiB stack + cycle detection parity.
    {
        const int N = 4000;
        std::string src;
        for (int i = 0; i < N - 1; ++i)
            src += "const C" + std::to_string(i) + ": i64 = C" + std::to_string(i + 1) + " + 1;\n";
        src += "const C" + std::to_string(N - 1) + ": i64 = 1;\n"
               "fn main() -> i64 { return C0; }\n";
        Program p;
        check(parse_src(src, p), "CI3: parse 4000-deep reversed const chain");
        auto slots = qualified_slots(p);
        auto layouts = build_struct_layouts(p);
        SemaResult r;
        run_on_small_stack([&] { r = sema(p, natives_none(), slots, 0, nullptr, &layouts, nullptr); });
        int64_t c0 = -1;
        check(r.ok && find_const_int(p, "C0", c0) && c0 == N,
              "CI3: 4000-deep reversed const chain folds cleanly on a 512 KiB stack");
    }
    {
        const char* src =
            "const A: i64 = B + 1;\n"
            "const B: i64 = A + 1;\n"
            "fn main() -> i64 { return A; }\n";
        Program p;
        check(parse_src(src, p), "CI3: parse const cycle");
        auto slots = qualified_slots(p);
        auto layouts = build_struct_layouts(p);
        SemaResult r = sema(p, natives_none(), slots, 0, nullptr, &layouts, nullptr);
        check(!r.ok && has_error(r, "depends on itself"),
              "CI3: iterative DFS still rejects circular const dependencies");
    }
}

// ---------------------------------------------------------------- GA-SAFE-02
// A non-const global initializer that cannot fold is a warning, an error under
// SemaLimits::strict_globals; a foldable one (literal, const, const aggregate,
// chain) is silent; a const aggregate named by a global bakes its value.
static void test_global_init_diagnostics() {
    auto run = [&](const std::string& src, bool strict, Program& p) {
        check(parse_src(src, p), "GA-SAFE-02: parse");
        auto slots = slots_for(p);
        auto layouts = build_struct_layouts(p);
        SemaLimits lim;
        lim.strict_globals = strict;
        return sema(p, natives_none(), slots, 0, nullptr, &layouts, nullptr, &lim);
    };
    const std::string bad = "fn seven() -> i64 { return 7; }\nglobal N: i64 = seven();\n"
                            "fn main() -> i64 { return N; }\n";
    {
        Program p;
        SemaResult r = run(bad, false, p);
        check(r.ok && r.warnings.size() == 1 &&
                  r.warnings[0].msg.find("global 'N' initializer is not a compile-time constant") !=
                      std::string::npos,
              "GA-SAFE-02: a call initializer warns by default and still compiles");
    }
    {
        Program p;
        SemaResult r = run(bad, true, p);
        check(!r.ok && has_error(r, "global 'N' initializer is not a compile-time constant"),
              "GA-SAFE-02: --strict-globals makes it a sema error");
    }
    const std::string good =
        "struct P { x: i64; y: i64; }\nconst K: i64 = 3;\nconst Z: i64[2] = [100, 20];\n"
        "const S: P = P { x: 4, y: 5 };\n"
        "global a: i64 = 1 + 2 * 3;\nglobal b: i64 = K;\nglobal c: i64[2] = Z;\nglobal d: P = S;\n"
        "global e: i64 = Z[1];\nglobal f: i64 = S.y;\nglobal g: P = P { x: Z[0], y: S.x };\n"
        "fn main() -> i64 { return a; }\n";
    {
        Program p;
        SemaResult r = run(good, true, p);
        check(r.ok && r.warnings.empty(), "GA-SAFE-02: foldable initializers are silent under strict");
        // bake and read back through eval_global_initializers
        auto layouts = build_struct_layouts(p);
        std::vector<uint8_t> block(8 * 4 + 16 * 2 + 8 * 2 + 16 + 8, 0);   // generous
        std::unordered_map<std::string, uint32_t> index, offsets, sizes;
        std::unordered_map<std::string, const Type*> types;
        uint32_t off = 0, i = 0;
        for (auto& gd : p.globals) {
            if (gd.is_const) continue;
            const size_t sz = global_value_bytes(gd.ty.get(), &layouts);
            index[gd.key()] = i++; offsets[gd.key()] = off; sizes[gd.key()] = uint32_t(sz);
            types[gd.key()] = gd.ty.get();
            off += uint32_t((sz + 7) & ~size_t(7));
        }
        block.assign(off, 0);
        GlobalInitCtx gic{block, index, types};
        gic.offsets = &offsets; gic.sizes = &sizes; gic.structs = &layouts;
        eval_global_initializers(p, gic);
        auto rd = [&](const char* n, size_t k) { int64_t v; std::memcpy(&v, block.data() + offsets[n] + 8 * k, 8); return v; };
        check(rd("c", 0) == 100 && rd("c", 1) == 20, "B-F9: global array from a const array");
        check(rd("d", 0) == 4 && rd("d", 1) == 5, "B-F9: global struct from a const struct");
        check(rd("e", 0) == 20 && rd("f", 0) == 5, "B-F9: scalar globals from Z[1] / S.y");
        check(rd("g", 0) == 100 && rd("g", 1) == 4, "B-F9: struct fields from const array element / field");
    }
}

// ------------------------------------------------- GA-LANG-07 stage 1
// A match / switch on a typed enum or bool with no default misses variants:
// a WARNING naming them (and the line), never an error.
static void test_match_exhaustiveness_warning() {
    auto run = [&](const std::string& src, Program& p) {
        check(parse_src(src, p), "GA-LANG-07: parse");
        auto slots = slots_for(p);
        auto layouts = build_struct_layouts(p);
        return sema(p, natives_none(), slots, 0, nullptr, &layouts, nullptr, nullptr);
    };
    const std::string hdr = "enum Color : i32 { Red = 0, Green = 1, Blue = 2 }\n";
    auto one = [&](const std::string& body, const char* want, const char* what) {
        Program p;
        SemaResult r = run(hdr + body, p);
        bool ok = r.ok && r.errors.empty();
        if (want) ok = ok && r.warnings.size() == 1 && r.warnings[0].msg == want;
        else ok = ok && r.warnings.empty();
        if (!ok) {
            std::printf("  errors=%zu warnings=%zu\n", r.errors.size(), r.warnings.size()); for (auto& e : r.errors) std::printf("  err line %u: %s\n", e.line, e.msg.c_str());
            for (auto& w : r.warnings) std::printf("  warn line %u: %s\n", w.line, w.msg.c_str());
        }
        check(ok, what);
        return r;
    };
    {   // line: hdr is line 1, fn on 2, match on 4
        SemaResult r = one("fn f(c: Color) -> i64 {\n    let mut x: i64 = 0;\n    match (c) {\n"
                           "        Color::Red => { x = 1; },\n    }\n    return x;\n}\n"
                           "fn main() -> i64 { return f(Color::Red); }\n",
            "match on enum 'Color' is not exhaustive: missing variant(s) Green, Blue; add the arm(s) or a '_' arm",
            "GA-LANG-07: enum match missing two variants warns with the exact text");
        check(!r.warnings.empty() && r.warnings[0].line == 4, "GA-LANG-07: the warning carries the match line");
    }
    one("fn f(c: Color) -> i64 {\n    let mut x: i64 = 0;\n    switch (c) {\n"
        "        case Color::Red: x = 1; break;\n    }\n    return x;\n}\n"
        "fn main() -> i64 { return f(Color::Red); }\n",
        "switch on enum 'Color' has no default and does not cover variant(s) Green, Blue; add the case(s) or a default",
        "GA-LANG-07: enum switch without default warns");
    one("fn f(b: bool) -> i64 {\n    let mut x: i64 = 0;\n    match (b) {\n"
        "        true => { x = 1; },\n    }\n    return x;\n}\n"
        "fn main() -> i64 { return f(true); }\n",
        "match on bool is not exhaustive: missing false; add the arm or a '_' arm",
        "GA-LANG-07: bool match missing false warns");
    one("fn f(b: bool) -> i64 {\n    let mut x: i64 = 0;\n    match (b) {\n"
        "        true => { x = 1; },\n        false => { x = 2; },\n    }\n    return x;\n}\n"
        "fn main() -> i64 { return f(true); }\n",
        nullptr, "GA-LANG-07: an exhaustive bool match is silent");
    one("fn f(c: Color) -> i64 {\n    let mut x: i64 = 0;\n    match (c) {\n"
        "        Color::Red => { x = 1; },\n        Color::Green => { x = 2; },\n"
        "        Color::Blue if x == 5 => { x = 3; },\n    }\n    return x;\n}\n"
        "fn main() -> i64 { return f(Color::Red); }\n",
        "match on enum 'Color' is not exhaustive: missing variant(s) Blue; add the arm(s) or a '_' arm",
        "GA-LANG-07: a guarded arm does not cover its variant");
    one("fn f(c: Color) -> i64 {\n    let mut x: i64 = 0;\n    match (c) {\n"
        "        Color::Red => { x = 1; },\n        _ => { x = 2; },\n    }\n"
        "    switch (c) {\n        case Color::Red: x = 1; break;\n        default: break;\n    }\n    return x;\n}\n"
        "fn main() -> i64 { return f(Color::Red); }\n",
        nullptr, "GA-LANG-07: '_' and default silence the warning");
    one("fn f(c: Color) -> i64 {\n    let mut x: i64 = 0;\n    match (c) {\n"
        "        Color::Red => { x = 1; },\n        Color::Green => { x = 2; },\n"
        "        Color::Blue => { x = 3; },\n    }\n    return x;\n}\n"
        "fn main() -> i64 { return f(Color::Red); }\n",
        nullptr, "GA-LANG-07: an exhaustive enum match is silent");
    {   // i64 subject and an untyped enum stay silent
        Program p;
        SemaResult r = run("enum U { A, B }\nfn f(n: i64) -> i64 {\n    let mut x: i64 = 0;\n    match (n) {\n"
                           "        1 => { x = 1; },\n    }\n    match (U::A) {\n        0 => { x = 2; },\n    }\n"
                           "    return x;\n}\nfn main() -> i64 { return f(1); }\n", p);
        check(r.ok && r.warnings.empty(), "GA-LANG-07: an i64 subject and an untyped enum are silent");
    }
    {   // duplicate variant values are a sema error (stricter than C), so two
        // variants can never share one covered value; the error path is unchanged.
        Program p;
        SemaResult r = run("enum D : i32 { A = 1, B = 1 }\nfn main() -> i64 { return 0; }\n", p);
        check(!r.ok && has_error(r, "duplicate value 1"), "GA-LANG-07: same-value variants stay a sema error");
    }
}

// GA-SAFE-01b: a const view reaching a callee that cannot be proven read-only is a WARNING
// (exact text), never an error.
static void test_const_view_warnings() {
    NativeSig nat; nat.name = "poke"; nat.ret = type_i64();
    { Type sl; sl.is_slice = true; sl.elem = std::make_shared<Type>(type_i64()); nat.params.push_back(sl); }
    std::unordered_map<std::string, NativeSig> natives; natives["poke"] = nat;
    auto run = [&](const std::string& src, Program& p) {
        check(parse_src(src, p), "GA-SAFE-01b: parse");
        auto slots = slots_for(p);
        auto layouts = build_struct_layouts(p);
        return sema(p, natives, slots, 0, nullptr, &layouts, nullptr, nullptr);
    };
    const std::string hdr = "const C: i64[4] = [1, 2, 3, 4];\n";
    auto one = [&](const std::string& body, const char* want, const char* what) {
        Program p;
        SemaResult r = run(hdr + body, p);
        bool ok = r.ok && r.errors.empty() && r.warnings.size() == 1 && r.warnings[0].msg == want;
        if (!ok) {
            std::printf("  errors=%zu warnings=%zu\n", r.errors.size(), r.warnings.size());
            for (auto& e : r.errors) std::printf("  err line %u: %s\n", e.line, e.msg.c_str());
            for (auto& w : r.warnings) std::printf("  warn line %u: %s\n", w.line, w.msg.c_str());
        }
        check(ok, what);
    };
    one("fn main() -> i64 { return poke(C[..]); }\n",
        "'poke' may write through parameter 1; 'C' is const (cannot be proven read-only)",
        "GA-SAFE-01b: a const view passed to a native warns");
    one("fn rd(s: i64[]) -> i64 { return s[0]; }\n"
        "fn main() -> i64 {\n    let f: fn(i64[]) -> i64 = &rd;\n    return f(C[..]);\n}\n",
        "a function handle call may write through parameter 1; 'C' is const (cannot be proven read-only)",
        "GA-SAFE-01b: a const view passed through a fn handle warns");
    one("fn view() -> i64[] { return C[..]; }\nfn main() -> i64 { return view()[0]; }\n",
        "const data escapes as a mutable slice ('C' is const)",
        "GA-SAFE-01b: returning a const view warns");
    // A const view stored in a struct literal or an array literal: warns on escape and (GA-SAFE-11)
    // rejects subsequent direct writes through the local aggregate field / element.
    const char* esc = "const data escapes as a mutable slice ('C' is const)";
    {
        Program p;
        SemaResult r = run(hdr + "struct V { v: i64[]; n: i64; }\n"
                                 "fn main() -> i64 {\n    let h: V = V { v: C[..], n: 1 };\n    h.v[0] = 55;\n    return C[0];\n}\n", p);
        bool ok = !r.ok && r.errors.size() == 1 && r.errors[0].msg.find("is const") != std::string::npos &&
                  r.warnings.size() == 1 && r.warnings[0].msg == esc;
        check(ok, "GA-SAFE-01b/11: a const view in a struct literal warns and rejects write through the field");
    }
    one("struct V { v: i64[]; n: i64; }\n"
        "fn wrv(h: V) -> i64 { h.v[0] = 77; return 0; }\n"
        "fn main() -> i64 {\n    let h: V = V { v: C[..], n: 1 };\n    wrv(h);\n    return C[0];\n}\n",
        esc, "GA-SAFE-01b: a const view in a struct literal warns (callee writes the field)");
    {   // array literal of a const view: one warning per element (b17), and write rejected (GA-SAFE-11)
        Program p;
        SemaResult r = run(hdr + "fn main() -> i64 {\n    let mut v: i64[] = C[..];\n"
                                 "    let mut vs: i64[][2] = [v, v];\n    vs[0][0] = 31;\n    return C[0];\n}\n", p);
        bool ok = !r.ok && r.errors.size() == 1 && r.errors[0].msg.find("is const") != std::string::npos &&
                  r.warnings.size() == 2;
        for (auto& w : r.warnings) ok = ok && w.msg == esc;
        check(ok, "GA-SAFE-01b/11: a const view in an array literal warns once per element and rejects write");
    }
    {   // a differently named slice local that never holds a const view is not blamed
        Program p;
        SemaResult r = run(hdr + "fn rd(s: i64[]) -> i64 { return s[0]; }\n"
                                 "fn main() -> i64 {\n    let mut t: i64[2] = [0, 0];\n    let mut w: i64[] = t[..];\n"
                                 "    w[0] = 5;\n    let v: i64[] = C[..];\n    return rd(v) + w[0];\n}\n", p);
        check(r.ok && r.errors.empty() && r.warnings.empty(),
              "GA-SAFE-01b: the flow-insensitive taint does not blame an unrelated slice local");
    }
}

// ------------------------------------------------ GA-LANG-17 @layout(c) tests
static void test_layout_c() {
    // 1. Exact C++ ABI match (sizes, alignments, field offsets, trailing padding)
    struct CInnerCpp { int32_t x; uint8_t y; };
    struct COuterCpp { uint8_t a; CInnerCpp in; uint16_t b; int32_t arr[3]; uint8_t c; int64_t d; };
    const std::string src =
        "@layout(c) struct CInner { x: i32; y: u8; }\n"
        "@layout(c) struct COuter { a: u8; in_f: CInner; b: u16; arr: i32[3]; c: u8; d: i64; }\n"
        "struct PSmall { a: u8; b: i32; }\n"
        "@layout(c) struct CSmall { a: u8; b: i32; }\n"
        "struct PSameSize { a: i64; }\n"
        "@layout(c) struct CSameSize { a: i64; }\n"
        "fn use_c(o: COuter, s: CSmall, p: PSmall) -> i64 {\n"
        "    return (o.a as i64) + (o.in_f.x as i64) + (o.in_f.y as i64) + (o.b as i64) +\n"
        "           (o.arr[2] as i64) + (o.c as i64) + o.d + (s.b as i64) + (p.b as i64);\n"
        "}\n";
    auto lr = tokenize(src, "<layout_c_test>");
    check(lr.ok, "GA-LANG-17: tokenize succeeds");
    ParseResult pr = parse(std::move(lr.toks));
    check(pr.ok, "GA-LANG-17: parse succeeds");
    StructLayoutTable layouts = build_struct_layouts(pr.program);
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, int> slots;
    for (size_t i = 0; i < pr.program.funcs.size(); ++i) slots[pr.program.funcs[i].name] = int(i);
    SemaResult sr = sema(pr.program, natives, slots, 0, nullptr, &layouts);
    check(sr.ok, "GA-LANG-17: sema succeeds");

    const StructLayout& li = layouts.at("CInner");
    check(li.size == int32_t(sizeof(CInnerCpp)) && li.alignment == uint32_t(alignof(CInnerCpp)) &&
          li.fields.at("x").offset == int32_t(offsetof(CInnerCpp, x)) &&
          li.fields.at("y").offset == int32_t(offsetof(CInnerCpp, y)),
          "GA-LANG-17: CInner matches C++ sizeof/alignof/offsetof");
    const StructLayout& lo = layouts.at("COuter");
    check(lo.size == int32_t(sizeof(COuterCpp)) && lo.alignment == uint32_t(alignof(COuterCpp)) &&
          lo.fields.at("a").offset == int32_t(offsetof(COuterCpp, a)) &&
          lo.fields.at("in_f").offset == int32_t(offsetof(COuterCpp, in)) &&
          lo.fields.at("b").offset == int32_t(offsetof(COuterCpp, b)) &&
          lo.fields.at("arr").offset == int32_t(offsetof(COuterCpp, arr)) &&
          lo.fields.at("c").offset == int32_t(offsetof(COuterCpp, c)) &&
          lo.fields.at("d").offset == int32_t(offsetof(COuterCpp, d)),
          "GA-LANG-17: COuter matches C++ sizeof/alignof/offsetof");

    // 2. F19 fingerprints distinguish packed vs @layout(c) (both size-diff & align-only)
    const StructLayout& lp = layouts.at("PSmall");
    const StructLayout& lc = layouts.at("CSmall");
    check(lp.size == 5 && lp.alignment == 1 && lp.fields.at("b").offset == 1,
          "GA-LANG-17: packed default PSmall unchanged");
    check(lc.size == 8 && lc.alignment == 4 && lc.fields.at("b").offset == 4,
          "GA-LANG-17: @layout(c) CSmall aligned with trailing pad");
    check(struct_layout_fingerprint("PSmall", layouts) != struct_layout_fingerprint("CSmall", layouts),
          "GA-LANG-17: F19 fingerprint differs between packed and @layout(c)");
    // Alignment-only difference (both size 8, field at offset 0)
    StructLayoutTable t_p, t_c;
    t_p["S"] = layouts.at("PSameSize");
    t_c["S"] = layouts.at("CSameSize");
    check(t_p["S"].size == 8 && t_p["S"].alignment == 1 &&
          t_c["S"].size == 8 && t_c["S"].alignment == 8,
          "GA-LANG-17: same-size alignment differs (1 vs 8)");
    check(struct_layout_fingerprint("S", t_p) != struct_layout_fingerprint("S", t_c),
          "GA-LANG-17: F19 fingerprint distinguishes alignment-only difference");

    // 3. SysV x64 ABI classification: aligned CSmall fits DirectRegs; packed PSmall forces Memory
    Type ty_c; ty_c.prim = Prim::Void; ty_c.struct_name = "CSmall";
    Type ty_p; ty_p.prim = Prim::Void; ty_p.struct_name = "PSmall";
    SysVRegState st_c, st_p;
    SysVArgClass cls_c = classify_sysv_arg(&ty_c, &layouts, st_c);
    SysVArgClass cls_p = classify_sysv_arg(&ty_p, &layouts, st_p);
    check(cls_c.kind == SysVArgClass::Kind::DirectRegs && cls_c.byte_size == 8,
          "GA-LANG-17: SysV classifies @layout(c) CSmall in DirectRegs");
    check(cls_p.kind == SysVArgClass::Kind::Memory && cls_p.byte_size == 5,
          "GA-LANG-17: SysV classifies packed PSmall in Memory");

    // 4. ThinIR blob v4 round-trip preserves size, alignment, and field offsets
    CodeGenCtx ctx;
    ctx.structs = &layouts;
    ctx.natives = &natives;
    ThinFunction tf = lower_function(pr.program.funcs[0], ctx);
    check(!tf.non_serializable, "GA-LANG-17: lower_function succeeds for @layout(c) fn");
    std::vector<uint8_t> blob;
    std::string err;
    check(serialize_thin_function(tf, blob, &err), "GA-LANG-17: serialize_thin_function succeeds");
    ThinFunction tf2;
    const uint8_t* cur = blob.data();
    const uint8_t* end = cur + blob.size();
    check(deserialize_thin_function(cur, end, "use_c", 0, tf2, &err) &&
          validate_thin_function(tf2, &err),
          "GA-LANG-17: deserialize + validate ThinIR v4 succeeds");
    bool found_outer = false, found_small = false, found_packed = false;
    for (const auto& sl : tf2.struct_layouts) {
        if (sl.name == "COuter") {
            found_outer = (sl.size == int32_t(sizeof(COuterCpp)) &&
                           sl.alignment == uint32_t(alignof(COuterCpp)) &&
                           sl.fields.size() == 6 &&
                           sl.fields[5].offset == int32_t(offsetof(COuterCpp, d)));
        } else if (sl.name == "CSmall") {
            found_small = (sl.size == 8 && sl.alignment == 4 &&
                           sl.fields.size() == 2 && sl.fields[1].offset == 4);
        } else if (sl.name == "PSmall") {
            found_packed = (sl.size == 5 && sl.alignment == 1 &&
                            sl.fields.size() == 2 && sl.fields[1].offset == 1);
        }
    }
    check(found_outer && found_small && found_packed,
          "GA-LANG-17: ThinIR v4 round-trip preserves COuter, CSmall, and PSmall layouts");

    // Tampered size not a multiple of alignment must fail validation
    for (auto& sl : tf2.struct_layouts) {
        if (sl.name == "CSmall") sl.size = 7;
    }
    std::string bad_err;
    check(!validate_thin_function(tf2, &bad_err) &&
          bad_err.find("not a multiple of alignment") != std::string::npos,
          "GA-LANG-17: validate_thin_function rejects size % alignment != 0");
}

// The body of a function literal is checked with the scopes put back that stood round it. A scope with many names is looked through by an index, and that index must be the
// one of the same scope, not the one of whatever function was checked last.
static void test_literal_scope_index() {
    auto many = [](const char* letter, int n) {
        std::string s;
        for (int i = 0; i < n; ++i) s += std::string("    let ") + letter + std::to_string(i) + ": i64 = " + std::to_string(i) + ";\n";
        return s;
    };
    for (const int place : {3, 71, 900}) {       // where the last function has a variable called like the global: inside the first function's list, at its end, far beyond it
        const std::string src = "global helper: i64 = 7;\nfn take(f: fn(i64) -> i64) -> i64 { return f(1); }\n"
            "fn first() -> i64 {\n" + many("a", 71) + "    return take(fn(q: i64) -> i64 { return helper + q; });\n}\n"
            "fn last() -> i64 {\n" + many("b", place) + "    let helper: i64 = 5;\n" + many("c", 80) + "    return c1;\n}\n";
        Program p;
        if (!parse_src(src, p)) { check(false, "a literal's names after a function with many: parse"); continue; }
        auto slots = slots_for(p);
        auto layouts = build_struct_layouts(p);
        const SemaResult r = sema(p, natives_none(), slots, 0, nullptr, &layouts, nullptr, nullptr);
        for (const auto& e : r.errors) std::printf("    err: %s\n", e.msg.c_str());
        check(r.ok && r.errors.empty(), "a literal finds the global it names, whatever the last function calls its variables");
    }
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    test_cross_module_struct_identity();
    test_host_struct_layouts();
    test_xmod_callables();
    test_lambda_env_escape_marker();
    test_global_initializers();
    test_global_nan_bytes();
    test_globals_cap();
    test_struct_chain();
    test_else_if_chain();
    test_slot_from_decl();
    test_borrow_retain_worklist();
    test_borrow_retain_step_budget();
    test_global_slice_views();
    test_migration_hints();
    test_k1_callable_reachability();
    test_struct_fingerprint_closure();
    test_const_init_fixes();
    test_global_init_diagnostics();
    test_match_exhaustiveness_warning();
    test_const_view_warnings();
    test_layout_c();
    test_literal_scope_index();
    std::printf("sema_fix_test: %s (%d failure%s)\n", g_fail ? "FAIL" : "PASS", g_fail,
                g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
