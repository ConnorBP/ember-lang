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
#include "../src/ast.hpp"
#include "../src/binding_builder.hpp"
#include "../src/globals.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"

#include <cstdio>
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

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    test_cross_module_struct_identity();
    test_host_struct_layouts();
    test_xmod_callables();
    test_lambda_env_escape_marker();
    test_global_initializers();
    test_globals_cap();
    test_struct_chain();
    test_else_if_chain();
    test_slot_from_decl();
    std::printf("sema_fix_test: %s (%d failure%s)\n", g_fail ? "FAIL" : "PASS", g_fail,
                g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
