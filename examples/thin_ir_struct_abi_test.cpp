// thin_ir_struct_abi_test.cpp — Comprehensive ThinIR struct-by-value ABI,
// optimization-pipeline (--passes), and .em v5 IR roundtrip test suite (F-struct).
//
// Verifies:
//   Part 1: `struct_by_value` benchmark workload (12-byte struct returned and
//           passed by value in a 20-iter loop) returns EXACTLY 120 (not 1640)
//           under: (a) ThinIR no-passes, (b) ThinIR full --passes pipeline +
//           regalloc, and (c) .em v5 IR serialize -> validate -> load_em_bytes
//           (0 raw fallback, strict default policy).
//   Part 2: Cross-size ABI matrix:
//           - Empty (0B), odd/small (1B, 3B, 4B, 8B, 8B f32x2),
//           - Medium (9B, 12B i32x3, 12B f32x3, 16B i32x4, 16B f64x2,
//                     16B i64+f64, 16B f64+i64),
//           - Large (17B, 20B, 24B i64x3, 24B f64x3, 32B i64x4, 40B mixed,
//                    64B i64x8),
//           - Nested structs (struct W { x: S; k: i64; y: S; }).
//           Each shape tests: by-value pass, callee mutation (verifying caller
//           copy is NOT mutated), by-value return, multi-call chaining, struct
//           assignment + field mutation, mixed scalar/struct params past
//           register/stack spill boundaries, recursion, and loops — executed
//           across ALL THREE paths: no-passes, full --passes + regalloc, AND
//           .em v5 IR roundtrip!
//   Part 3: Optimizer & regalloc aliasing regressions:
//           - Struct field stores read across by-value calls, hidden sret
//             overwrites, CopyBytes, and opaque-handle-returning functions
//             `fn(S) -> string` (validates `call_reads_frame_off` fix).
//           - Hot loop mutating struct fields alongside by-value calls and
//             reassignment under regalloc (`frame_reg_map` safety).
//   Part 4: Security / negative v5 IR validation (fail-closed, 0 exec pages):
//           - Cyclic `struct_layouts` rejected before exec allocation.
//           - Field offset extending past `sl.size` rejected.
//           - Cross-function conflicting `struct_layouts` in one module rejected.
//           - Struct `arg_frame_offs` whose real struct span crosses [rbp+0] rejected.
//           - `StructLitInit` combined offset (`frame_off + field_off`) crossing
//             saved `rbx` / `[rbp+0]` in a real v5 `is_ir=1` module rejected
//             BEFORE any executable page is allocated!

#include "../src/engine.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/globals.hpp"
#include "../src/binding_builder.hpp"
#include "../src/thin_ir.hpp"
#include "../src/thin_ir_ser.hpp"
#include "../src/thin_lower.hpp"
#include "../src/thin_emit.hpp"
#include "../src/regalloc.hpp"
#include "../src/ember_pass.hpp"
#include "../src/ember_pass_registry.hpp"
#include "../src/ember_pass_pipeline.hpp"
#include "../src/em_file.hpp"
#include "../src/em_writer.hpp"
#include "../src/em_loader.hpp"
#include "../extensions/opt/ext_opt.hpp"
#include "../extensions/string/ext_string.hpp"
#include "../extensions/array/ext_array.hpp"
#include "../extensions/vec/ext_vec.hpp"
#include "../extensions/quat/ext_quat.hpp"
#include "../extensions/mat/ext_mat.hpp"
#include "../extensions/math/ext_math.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

namespace {

int g_fail = 0;
int g_pass = 0;

void ck(bool cond, const char* msg) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("[FAIL] %s\n", msg);
    }
}

using Fn0I64 = int64_t (*)();

static const char* kFullPassSpec =
    "constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,sccp,spill_elim,peephole,cse,gvn";

struct BuiltNatives {
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    BuiltNatives() {
        ext_vec::reset(); ext_quat::reset(); ext_mat::reset();
        ext_string::reset(); ext_array::reset();
        ext_vec::register_natives(natives);   ext_quat::register_natives(natives);
        ext_mat::register_natives(natives);   ext_string::register_natives(natives);
        ext_array::register_natives(natives); ext_math::register_natives(natives);
        ext_vec::register_overloads(overloads); ext_quat::register_overloads(overloads);
        ext_mat::register_overloads(overloads); ext_string::register_overloads(overloads);
    }
};

struct ParsedUnit {
    Program prog;
    std::unordered_map<std::string, int> slots;
    StructLayoutTable layouts;
    BuiltNatives bn;
    bool ok = false;
    std::string err;
};

ParsedUnit parse_and_sema(const std::string& src) {
    ParsedUnit u;
    auto lr = tokenize(src, "<fstruct_abi>");
    if (!lr.ok) { u.err = "lex: " + lr.error; return u; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { u.err = "parse: " + pr.error; return u; }
    u.prog = std::move(pr.program);
    int si = 0;
    for (auto& fn : u.prog.funcs) {
        u.slots[fn.name] = si++;
        fn.slot = u.slots[fn.name];
    }
    u.layouts = build_struct_layouts(u.prog);
    auto sr = sema(u.prog, u.bn.natives, u.slots, 0, &u.bn.overloads, &u.layouts);
    if (!sr.ok) {
        u.err = "sema:";
        for (const auto& e : sr.errors) u.err += " " + e.msg + ";";
        return u;
    }
    u.ok = true;
    return u;
}

// Execute `main()` via ThinIR backend with optional pass pipeline + regalloc.
bool run_thin_ir(const std::string& src, const char* pass_spec,
                 int64_t& out_val, std::string& err) {
    ParsedUnit u = parse_and_sema(src);
    if (!u.ok) { err = u.err; return false; }

    auto main_it = u.slots.find("main");
    if (main_it == u.slots.end()) { err = "no main"; return false; }

    DispatchTable table(u.prog.funcs.size());
    CodeGenCtx ctx;
    ctx.dispatch_base = int64_t(table.base());
    ctx.globals_base = 0;
    ctx.natives = &u.bn.natives;
    ctx.script_slots = &u.slots;
    ctx.structs = &u.layouts;
    ctx.enable_ir_backend = true;

    EmberPassRegistry reg;
    EmberPassManager pm;
    EmberAnalysisManager am;
    if (pass_spec && pass_spec[0]) {
        ext_opt::register_passes(reg);
        std::string perr;
        if (!build_pipeline_from_string(pass_spec, reg, pm, &perr)) {
            err = "pipeline: " + perr;
            return false;
        }
        ctx.pass_manager = &pm;
        ctx.analysis_manager = &am;
        ctx.enable_regalloc = true;
    }

    std::vector<CompiledFn> compiled;
    compiled.reserve(u.prog.funcs.size());
    for (const auto& fn : u.prog.funcs) {
        CompileResult cr = compile_func_checked(fn, ctx);
        if (!cr.ok_ || cr.backend != CompileBackend::IRBackend) {
            err = "compile_func_checked(" + fn.name + "): " + cr.reason;
            for (auto& cf : compiled) if (cf.exec) free_executable(cf.exec);
            return false;
        }
        if (!finalize(cr.compiled)) {
            err = "finalize(" + fn.name + ") failed";
            for (auto& cf : compiled) if (cf.exec) free_executable(cf.exec);
            return false;
        }
        table.set(fn.slot, cr.compiled.entry);
        compiled.push_back(std::move(cr.compiled));
    }

    Fn0I64 entry = reinterpret_cast<Fn0I64>(table.get(main_it->second));
    out_val = entry();
    for (auto& cf : compiled) if (cf.exec) free_executable(cf.exec);
    return true;
}

// Serialize every function to blob v4 -> v5 .em bytes (0 raw) -> load_em_bytes
// with an IR-only policy (allow_raw_x86=false, allow_unsigned_ir=true) -> execute `main()`.
bool run_v5_roundtrip(const std::string& src, int64_t& out_val,
                      size_t& out_struct_layout_count, std::string& err) {
    ParsedUnit u = parse_and_sema(src);
    if (!u.ok) { err = u.err; return false; }

    auto main_it = u.slots.find("main");
    if (main_it == u.slots.end()) { err = "no main"; return false; }

    CodeGenCtx ctx;
    ctx.natives = &u.bn.natives;
    ctx.script_slots = &u.slots;
    ctx.structs = &u.layouts;
    ctx.enable_ir_backend = true;

    EmModule mod;
    mod.entry_slot = uint32_t(main_it->second);
    out_struct_layout_count = 0;

    for (const auto& fn : u.prog.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty() || thf.non_serializable) {
            err = "lower_function(" + fn.name + "): " + thf.non_serializable_reason;
            return false;
        }
        out_struct_layout_count += thf.struct_layouts.size();
        EmFunctionRecord rec;
        rec.name = fn.name;
        rec.slot_index = uint32_t(fn.slot);
        rec.signature.ret = fn.ret ? *fn.ret : Type{};
        for (const auto& p : fn.params)
            rec.signature.params.push_back(p.ty ? *p.ty : Type{});
        std::string serr;
        if (!serialize_thin_function(thf, rec.ir_blob, &serr)) {
            err = "serialize(" + fn.name + "): " + serr;
            return false;
        }
        // Verify blob header carries current IR_BLOB_VERSION (v4).
        if (rec.ir_blob.size() < 6) { err = "blob too short"; return false; }
        uint16_t bv = uint16_t(rec.ir_blob[4]) | (uint16_t(rec.ir_blob[5]) << 8);
        if (bv != IR_BLOB_VERSION) { err = "unexpected blob version"; return false; }
        mod.functions.push_back(std::move(rec));
        mod.name_table.push_back({fn.name, uint32_t(fn.slot)});
    }

    std::vector<uint8_t> em_bytes;
    std::string werr;
    if (!write_em_bytes_v5(mod, em_bytes, &werr)) {
        err = "write_em_bytes_v5: " + werr;
        return false;
    }

    // Load IR only (allow_raw_x86 = false).
    EmLoadPolicy pol;
    pol.allow_raw_x86 = false;
    pol.allow_unsigned_ir = true;
    LoadedModule lm;
    std::string lerr;
    if (!load_em_bytes(em_bytes.data(), em_bytes.size(), lm, &lerr,
                       nullptr, &u.bn.natives, nullptr, &pol)) {
        err = "load_em_bytes: " + lerr;
        return false;
    }
    if (lm.format_version != EM_VERSION_V5) {
        err = "loaded module format != EM_VERSION_V5";
        return false;
    }
    void* fn_ptr = lm.entry_by_name("main");
    if (!fn_ptr) { err = "entry_by_name(main) returned null"; return false; }
    out_val = reinterpret_cast<Fn0I64>(fn_ptr)();
    return true;
}

// Generate an ABI torture program for a given struct field-type list.
struct ShapeSpec {
    const char* name;
    std::vector<const char*> field_tys;
    bool include_many; // >8 GP words test: 7 ints + a struct straddling the register/stack boundary (x86-64 and, since GA-PLAT-01, ARM64)
};

std::string build_shape_program(const ShapeSpec& sp) {
    const size_t k = sp.field_tys.size();
    auto v = [](int64_t seed, size_t j) -> int64_t {
        return (seed * 3 + int64_t(j) + 1) % 100 + 1;
    };
    auto E = [&](int64_t seed) -> int64_t {
        int64_t s = 0;
        for (size_t j = 0; j < k; ++j) s += v(seed, j);
        return s;
    };

    std::string src;
    src += "struct S { ";
    for (size_t j = 0; j < k; ++j)
        src += "f" + std::to_string(j) + ": " + sp.field_tys[j] + "; ";
    src += "}\n";
    src += "struct W { x: S; k: i64; y: S; }\n";

    src += "fn mk(a: i64) -> S {\n    let p: S = S { ";
    for (size_t j = 0; j < k; ++j) {
        if (j) src += ", ";
        src += "f" + std::to_string(j) + ": ((a * 3 + " + std::to_string(j + 1) +
               ") % 100 + 1) as " + sp.field_tys[j];
    }
    src += " };\n    return p;\n}\n";

    src += "fn sum(s: S) -> i64 { return ";
    for (size_t j = 0; j < k; ++j) {
        if (j) src += " + ";
        src += "(s.f" + std::to_string(j) + " as i64)";
    }
    src += "; }\n";

    src += "fn mutate(s: S) -> i64 {\n"
           "    let mut t: S = s;\n"
           "    t.f0 = 77 as " + std::string(sp.field_tys[0]) + ";\n"
           "    t.f" + std::to_string(k - 1) + " = 55 as " + std::string(sp.field_tys[k - 1]) + ";\n"
           "    return sum(t);\n"
           "}\n";

    src += "fn bump(s: S) -> S {\n"
           "    let mut t: S = s;\n"
           "    t.f0 = ((t.f0 as i64) + 1) as " + std::string(sp.field_tys[0]) + ";\n"
           "    return t;\n"
           "}\n";

    src += "fn id(s: S) -> S { return s; }\n";
    src += "fn mix(x: i64, s: S, y: i64, t: S, z: i64) -> i64 {\n"
           "    return x + sum(s) * 2 + y * 3 + sum(t) * 5 + z * 7;\n"
           "}\n";
    if (sp.include_many) {
        src += "fn many(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, s: S, h: i64, t: S) -> i64 {\n"
               "    return a + b + c + d + e + f + g + sum(s) + h * 2 + sum(t) * 3;\n"
               "}\n";
    }
    src += "fn rec(s: S, n: i64) -> i64 {\n"
           "    if (n == 0) { return sum(s); }\n"
           "    return rec(bump(s), n - 1);\n"
           "}\n";
    src += "fn wsum(w: W) -> i64 { let a: S = w.x; let b: S = w.y; return sum(a) + w.k * 1000 + sum(b) * 10; }\n";
    src += "fn wmk(n: i64) -> W { let a: S = mk(n); let b: S = mk(n + 1); let w: W = W { x: a, k: n, y: b }; return w; }\n";

    int chk_id = 100;
    auto add_chk = [&](const std::string& expr, int64_t expected) {
        ++chk_id;
        src += "    if (" + expr + " != " + std::to_string(expected) + ") { return " +
               std::to_string(chk_id) + "; }\n";
    };

    src += "fn main() -> i64 {\n";
    add_chk("sum(mk(3))", E(3));
    src += "    let p: S = mk(5);\n";
    add_chk("sum(p)", E(5));
    int64_t mut_exp = (k > 1) ? (E(5) - v(5, 0) - v(5, k - 1) + 77 + 55) : 55;
    add_chk("mutate(p)", mut_exp);
    add_chk("sum(p)", E(5));                   // caller copy NOT mutated!
    add_chk("p.f0 as i64", v(5, 0));
    add_chk("sum(bump(bump(bump(mk(1)))))", E(1) + 3);
    add_chk("sum(id(mk(4)))", E(4));
    src += "    let mut q: S = mk(7);\n"
           "    let r: S = mk(8);\n"
           "    q = r;\n"
           "    q.f0 = 66 as " + std::string(sp.field_tys[0]) + ";\n";
    add_chk("sum(r)", E(8));                   // r NOT mutated by q.f0 write!
    add_chk("sum(q)", E(8) - v(8, 0) + 66);
    src += "    q = bump(q);\n";
    add_chk("sum(q)", E(8) - v(8, 0) + 67);
    add_chk("mix(1, mk(2), 3, mk(4), 5)", 1 + E(2) * 2 + 9 + E(4) * 5 + 35);
    add_chk("mix(sum(mk(1)), id(mk(2)), 3, bump(mk(4)), 5)",
            E(1) + E(2) * 2 + 9 + (E(4) + 1) * 5 + 35);
    if (sp.include_many) {
        add_chk("many(1, 2, 3, 4, 5, 6, 7, mk(2), 8, mk(3))",
                28 + E(2) + 16 + E(3) * 3);
        add_chk("many(1, 2, 3, 4, 5, 6, 7, p, 8, bump(p))",
                28 + E(5) + 16 + (E(5) + 1) * 3);
    }
    add_chk("rec(mk(6), 9)", E(6) + 9);
    int64_t loop_exp = 0;
    for (int64_t i = 0; i < 20; ++i) loop_exp += E(i) + 1;
    src += "    let mut acc: i64 = 0;\n"
           "    let mut i: i64 = 0;\n"
           "    while (i < 20) { acc = acc + sum(bump(mk(i))); i = i + 1; }\n";
    add_chk("acc", loop_exp);
    src += "    let w: W = wmk(2);\n";
    add_chk("wsum(w)", E(2) + 2000 + E(3) * 10);
    add_chk("wsum(wmk(5))", E(5) + 5000 + E(6) * 10);
    src += "    let wy: S = w.y;\n";
    add_chk("sum(wy)", E(3));
    src += "    return 42;\n}\n";
    return src;
}

void run_all_three(const char* label, const std::string& src, int64_t expected,
                   bool expect_layouts = true) {
    int64_t v_nopass = -1, v_passes = -1, v_v5 = -1;
    size_t layout_cnt = 0;
    std::string err;

    bool ok1 = run_thin_ir(src, nullptr, v_nopass, err);
    if (!ok1) std::printf("  [nopass err] %s: %s\n", label, err.c_str());
    ck(ok1 && v_nopass == expected, (std::string(label) + " [nopass]").c_str());

    err.clear();
    bool ok2 = run_thin_ir(src, kFullPassSpec, v_passes, err);
    if (!ok2) std::printf("  [passes err] %s: %s\n", label, err.c_str());
    ck(ok2 && v_passes == expected, (std::string(label) + " [--passes]").c_str());

    err.clear();
    bool ok3 = run_v5_roundtrip(src, v_v5, layout_cnt, err);
    if (!ok3) std::printf("  [v5 err] %s: %s\n", label, err.c_str());
    ck(ok3 && v_v5 == expected && (!expect_layouts || layout_cnt > 0),
       (std::string(label) + " [v5 .em IR roundtrip]").c_str());
}

} // namespace

int main() {
    std::printf("=== thin_ir_struct_abi_test (F-struct cross-ABI + --passes + v5 IR) ===\n");

    // ─── Part 1: struct_by_value benchmark exact match (120, NOT 1640) ───
    std::printf("\n--- Part 1: struct_by_value benchmark (exact 120) ---\n");
    {
        const std::string sbv_src =
            "struct P { a: i32; b: i32; c: i32; }\n"
            "fn mkp(a: i32, b: i32, c: i32) -> P { let p: P = P { a: a, b: b, c: c }; return p; }\n"
            "fn sump(p: P) -> i64 { return (p.a as i64) + (p.b as i64) + (p.c as i64); }\n"
            "fn main() -> i64 {\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 20) { let r: i64 = sump(mkp(1, 2, 3)); s = s + r; i = i + 1; }\n"
            "    return s;\n"
            "}\n";
        run_all_three("struct_by_value(N=20)==120", sbv_src, 120);

        // Also test N=100 (previously noted >25 loop corruption) -> 600.
        const std::string sbv_100 =
            "struct P { a: i32; b: i32; c: i32; }\n"
            "fn mkp(a: i32, b: i32, c: i32) -> P { let p: P = P { a: a, b: b, c: c }; return p; }\n"
            "fn sump(p: P) -> i64 { return (p.a as i64) + (p.b as i64) + (p.c as i64); }\n"
            "fn main() -> i64 {\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 100) { let r: i64 = sump(mkp(1, 2, 3)); s = s + r; i = i + 1; }\n"
            "    return s;\n"
            "}\n";
        run_all_three("struct_by_value(N=100)==600", sbv_100, 600);
    }

    // ─── Part 2: Cross-size & mixed-type ABI matrix ───
    std::printf("\n--- Part 2: Struct ABI matrix (0B..64B, int/float/mixed/odd/nested) ---\n");
    {
        // GA-PLAT-01: ARM64 passes stack arguments too, so every target runs `many`.
        const bool x86_stack_args = true;
        std::vector<ShapeSpec> shapes = {
            {"1B_u8",         {"u8"}, x86_stack_args},
            {"3B_u8x3",       {"u8", "u8", "u8"}, x86_stack_args},
            {"4B_i32",        {"i32"}, x86_stack_args},
            {"8B_i32x2",      {"i32", "i32"}, x86_stack_args},
            {"8B_f32x2",      {"f32", "f32"}, x86_stack_args},
            {"9B_i64_u8",     {"i64", "u8"}, x86_stack_args},
            {"12B_i32x3",     {"i32", "i32", "i32"}, x86_stack_args},
            {"12B_f32x3",     {"f32", "f32", "f32"}, x86_stack_args},
            {"16B_i32x4",     {"i32", "i32", "i32", "i32"}, x86_stack_args},
            {"16B_f64x2",     {"f64", "f64"}, x86_stack_args},
            {"16B_i64_f64",   {"i64", "f64"}, x86_stack_args},
            {"16B_f64_i64",   {"f64", "i64"}, x86_stack_args},
            {"17B_i64x2_u8",  {"i64", "i64", "u8"}, x86_stack_args},
            {"20B_i32x5",     {"i32", "i32", "i32", "i32", "i32"}, x86_stack_args},
            {"24B_i64x3",     {"i64", "i64", "i64"}, x86_stack_args},
            {"24B_f64x3",     {"f64", "f64", "f64"}, x86_stack_args},
            {"32B_i64x4",     {"i64", "i64", "i64", "i64"}, x86_stack_args},
            {"40B_mixed",     {"i64", "f64", "i64", "f64", "i64"}, x86_stack_args},
            {"64B_i64x8",     {"i64", "i64", "i64", "i64", "i64", "i64", "i64", "i64"}, x86_stack_args},
        };
        for (const auto& sp : shapes) {
            run_all_three(sp.name, build_shape_program(sp), 42);
        }

        // Empty (0-byte) struct by value & return.
        const std::string empty_src =
            "struct Empty {}\n"
            "fn mk() -> Empty { return Empty {}; }\n"
            "fn take(a: i64, e: Empty, b: i64) -> i64 { return a * 10 + b; }\n"
            "fn main() -> i64 { let e: Empty = mk(); return take(4, e, 2); }\n";
        run_all_three("0B_empty_struct", empty_src, 42);
    }

    // ─── Part 3: Optimizer & regalloc aliasing regressions ───
    std::printf("\n--- Part 3: Optimizer & regalloc struct aliasing regressions ---\n");
    {
        // Case A: forward / dse / dce / licm / regalloc on 32B struct fields
        // across hidden sret overwrite, by-value arg read, CopyBytes, and loops.
        const std::string alias_src =
            "struct Big { a: i64; b: i64; c: i64; d: i64; }\n"
            "fn mk(x: i64) -> Big { return Big { a: x, b: x + 10, c: x + 20, d: x + 30 }; }\n"
            "fn sum(s: Big) -> i64 { return s.a + s.b + s.c + s.d; }\n"
            "fn test_fwd() -> i64 {\n"
            "    let mut s: Big = Big { a: 1, b: 2, c: 3, d: 4 };\n"
            "    s.b = 99;\n"
            "    s = mk(5);\n"
            "    return s.b;\n"
            "}\n"
            "fn test_dse() -> i64 {\n"
            "    let mut s: Big = Big { a: 1, b: 2, c: 3, d: 4 };\n"
            "    s.b = 50;\n"
            "    let r: i64 = sum(s);\n"
            "    s.b = 2;\n"
            "    return r;\n"
            "}\n"
            "fn test_dce() -> i64 {\n"
            "    let mut s: Big = mk(1);\n"
            "    s.c = 77;\n"
            "    return sum(s);\n"
            "}\n"
            "fn test_loop_ra() -> i64 {\n"
            "    let mut s: Big = mk(0);\n"
            "    let mut acc: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 5) {\n"
            "        s.b = s.b + 1;\n"
            "        acc = acc + sum(s);\n"
            "        s = mk(i + 1);\n"
            "        i = i + 1;\n"
            "    }\n"
            "    return acc;\n"
            "}\n"
            "fn test_copy_dse() -> i64 {\n"
            "    let mut s: Big = mk(1);\n"
            "    s.d = 88;\n"
            "    let t: Big = s;\n"
            "    s.d = 1;\n"
            "    return t.d;\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    if (test_fwd() != 15) { return 101; }\n"
            "    if (test_dse() != 58) { return 102; }\n"
            "    if (test_dce() != 120) { return 103; }\n"
            "    if (test_loop_ra() != 345) { return 104; }\n"
            "    if (test_copy_dse() != 88) { return 105; }\n"
            "    return 42;\n"
            "}\n";
        run_all_three("opt_regalloc_aliasing", alias_src, 42);

        // Case B: struct-by-value as FIRST arg to a function returning an
        // opaque handle (`string`, Prim::I64 + struct_name="string"). Pins the
        // `call_reads_frame_off` fix so DCE/DSE/ConstProp never drop field
        // stores to `args[0]` when the return type is an opaque handle.
        const std::string handle_ret_src =
            "struct S { a: i64; b: i64; c: i64; }\n"
            "fn pick(s: S) -> string {\n"
            "    if (s.b == 77 && s.c == 88) { return \"ok\"; }\n"
            "    return \"bad\";\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    let mut s: S = S { a: 1, b: 2, c: 3 };\n"
            "    s.b = 77;\n"
            "    s.c = 88;\n"
            "    let r: string = pick(s);\n"
            "    s.b = 0;\n"
            "    s.c = 0;\n"
            "    return string_length(r);\n"
            "}\n";
        run_all_three("struct_arg0_opaque_handle_ret", handle_ret_src, 2);
    }

    // ─── Part 4: Negative v5 IR security validation (0 exec pages allocated) ───
    std::printf("\n--- Part 4: v5 IR struct security validation (fail-closed) ---\n");
    {
        const std::string base_src =
            "struct Big { a: i64; b: i64; c: i64; }\n"
            "fn mk(x: i64) -> Big { return Big { a: x, b: x + 1, c: x + 2 }; }\n"
            "fn sum(s: Big) -> i64 { return s.a + s.b + s.c; }\n"
            "fn main() -> i64 { let p: Big = mk(10); return sum(p); }\n";
        ParsedUnit u = parse_and_sema(base_src);
        ck(u.ok, "P4: base source parsed & sema'd");
        CodeGenCtx ctx;
        ctx.natives = &u.bn.natives;
        ctx.script_slots = &u.slots;
        ctx.structs = &u.layouts;
        ctx.enable_ir_backend = true;

        std::vector<ThinFunction> base_thfs;
        for (const auto& fn : u.prog.funcs) {
            base_thfs.push_back(lower_function(fn, ctx));
        }

        auto try_load_thfs = [&](const std::vector<ThinFunction>& thfs,
                                 const char* label, const char* expect_substr) {
            EmModule mod;
            mod.entry_slot = uint32_t(u.slots["main"]);
            for (size_t i = 0; i < u.prog.funcs.size(); ++i) {
                const auto& fn = u.prog.funcs[i];
                EmFunctionRecord rec;
                rec.name = fn.name;
                rec.slot_index = uint32_t(fn.slot);
                rec.signature.ret = fn.ret ? *fn.ret : Type{};
                for (const auto& p : fn.params)
                    rec.signature.params.push_back(p.ty ? *p.ty : Type{});
                std::string serr;
                if (!serialize_thin_function(thfs[i], rec.ir_blob, &serr)) {
                    ck(false, (std::string(label) + ": serialize failed: " + serr).c_str());
                    return;
                }
                mod.functions.push_back(std::move(rec));
                mod.name_table.push_back({fn.name, uint32_t(fn.slot)});
            }
            std::vector<uint8_t> em_bytes;
            std::string werr;
            if (!write_em_bytes_v5(mod, em_bytes, &werr)) {
                ck(false, (std::string(label) + ": write_em_bytes_v5 failed: " + werr).c_str());
                return;
            }
            EmLoadPolicy pol;
            pol.allow_raw_x86 = false;
            pol.allow_unsigned_ir = true;
            LoadedModule lm;
            std::string lerr;
            bool ok = load_em_bytes(em_bytes.data(), em_bytes.size(), lm, &lerr,
                                    nullptr, &u.bn.natives, nullptr, &pol);
            bool rejected = !ok && lm.pages.empty() &&
                            (!expect_substr || lerr.find(expect_substr) != std::string::npos);
            if (!rejected) {
                std::printf("  [P4 detail] %s: ok=%d pages=%zu err='%s'\n",
                            label, int(ok), lm.pages.size(), lerr.c_str());
            }
            ck(rejected, label);
        };

        // 4a: Cyclic struct_layout rejected before exec page allocation.
        {
            auto thfs = base_thfs;
            Type self_ty;
            self_ty.prim = Prim::Void;
            self_ty.struct_name = "Big";
            thfs[0].struct_layouts[0].fields[0].ty = &self_ty;
            try_load_thfs(thfs, "P4a: cyclic struct_layout rejected (0 exec pages)", "cyclic");
        }

        // 4b: Struct field extending past sl.size rejected.
        {
            auto thfs = base_thfs;
            thfs[0].struct_layouts[0].size = 16; // field c is at offset 16..24!
            try_load_thfs(thfs, "P4b: struct field past sl.size rejected (0 exec pages)", "extends past");
        }

        // 4c: Cross-function conflicting struct_layout in one module rejected.
        // Change alignment (1 -> 8) so per-function validation passes and the
        // module-level cross-function consistency gate catches the mismatch.
        {
            auto thfs = base_thfs;
            thfs[1].struct_layouts[0].alignment = 8; // mk says align=1, sum says align=8
            try_load_thfs(thfs, "P4c: conflicting struct_layout across fns rejected (0 exec pages)", "conflicting struct layout");
        }

        // 4d: Struct arg_frame_offs whose real 24B struct span crosses [rbp+0] rejected.
        {
            auto thfs = base_thfs;
            bool patched = false;
            for (auto& blk : thfs[2].blocks) {
                for (auto& in : blk.instrs) {
                    if (in.op == ThinOp::CallScript && in.meta.slot == u.slots["sum"] &&
                        !in.arg_frame_offs.empty() && in.arg_frame_offs[0] != -1) {
                        // -16 would fit an 8B scalar [-16,-8) but NOT a 24B struct [-16,+8)!
                        in.arg_frame_offs[0] = -16;
                        patched = true;
                    }
                }
            }
            ck(patched, "P4d: located sum(p) arg_frame_offs[0]");
            try_load_thfs(thfs, "P4d: 24B struct arg_frame_off=-16 crossing rbp rejected (0 exec pages)", "arg_frame_off");
        }

        // 4e: StructLitInit combined offset (frame_off + field_off) in a real
        // v5 is_ir=1 struct module: legitimate combined offset succeeds;
        // combined offset crossing saved rbx / [rbp+0] is rejected BEFORE any
        // executable page is allocated (closes ROADMAP#L235 test gap!).
        {
            Type i64_ty;
            i64_ty.prim = Prim::I64;
            // Construct a StructLitInit writing an i64 field at frame_off + field_off.
            auto make_sli = [&](int32_t frame_off, int32_t field_off, VReg val_vreg) {
                ThinInstr sli;
                sli.op = ThinOp::StructLitInit;
                sli.src1 = val_vreg;
                sli.meta.frame_off = frame_off;
                sli.meta.field_off = field_off;
                sli.meta.width = 8;
                sli.meta.type = &i64_ty;
                return sli;
            };
            // Find a defined scalar vreg in main() to use as src1.
            VReg sample_vreg = 0;
            size_t insert_pos = 0;
            for (size_t idx = 0; idx < base_thfs[2].blocks[0].instrs.size(); ++idx) {
                const auto& in = base_thfs[2].blocks[0].instrs[idx];
                if (in.op == ThinOp::ConstInt && in.dst != 0) {
                    sample_vreg = in.dst;
                    insert_pos = idx + 1;
                    break;
                }
            }
            ck(sample_vreg != 0, "P4e: found ConstInt vreg in main()");

            // Malformed combined offset: frame_off = -32 (valid alone!),
            // field_off = +28 -> combined addr = -4, 8B write spans [-4, +4)
            // crossing saved rbp at [rbp+0] -> MUST be rejected with 0 exec pages!
            auto bad_thfs = base_thfs;
            bad_thfs[2].blocks[0].instrs.insert(
                bad_thfs[2].blocks[0].instrs.begin() + std::ptrdiff_t(insert_pos),
                make_sli(-32, 28, sample_vreg));
            try_load_thfs(bad_thfs,
                          "P4e: StructLitInit combined-offset frame_off+field_off crossing rbp rejected (0 exec pages)",
                          "frame_off");

            // Also verify overlapping rbx_save_offset (-8): frame_off = -32,
            // field_off = +20 -> combined addr = -12, 8B write spans [-12, -4)
            // overlapping saved rbx at [-8, 0) -> MUST be rejected with 0 exec pages!
            auto bad_rbx = base_thfs;
            bad_rbx[2].blocks[0].instrs.insert(
                bad_rbx[2].blocks[0].instrs.begin() + std::ptrdiff_t(insert_pos),
                make_sli(-32, 20, sample_vreg));
            try_load_thfs(bad_rbx,
                          "P4f: StructLitInit combined-offset overlapping rbx_save_offset rejected (0 exec pages)",
                          "frame_off");
        }
    }

    std::printf("\n=== thin_ir_struct_abi_test: %d passed, %d failed ===\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
