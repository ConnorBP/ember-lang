// thin_ir_slice_string_test.cpp — ThinIR --passes parity verification for
// `slice_bounds` and `string_decrypt` (closing the final two Stage A IR gaps
// in bench/bench_codegen_paths.cpp).
//
// Verifies across:
//   (a) ThinIR no-passes
//   (b) ThinIR 7-pass bench pipeline (constprop,forward,copyprop,instcombine,
//       dce,licm,dse) + Stage 3 linear-scan regalloc (safety=off and safety=on)
//   (c) ThinIR full Stage 3 pipeline (ssa,constprop,forward,copyprop,
//       instcombine,dce,licm,dse,bounds-elim,simplifycfg,sccp,spill_elim,
//       peephole,inline,tco) + Stage 3 regalloc
//   (d) Strict .em v5 IR serialization -> load_em_bytes (allow_raw_x86=false,
//       0 raw fallback) -> execute
//
// Coverage:
//   1. `slice_bounds` benchmark workload (i64[64], a[i % 64]) exact match vs C++
//   2. Multi-element slice sums, slice views/sub-slicing, in-place mutation
//   3. Out-of-bounds trap preservation under --passes (incl. bounds-elim & licm)
//   4. `string_decrypt` benchmark workload (string_xor_key = 0x00 and 0xA5)
//   5. Empty (0B), medium (200B, disp32 unrolled), and long (320B, loop)
//      encrypted StringDecrypt + multi-literal concat/equals/byte checks.

#include "../src/engine.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/context.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/globals.hpp"
#include "../src/lifecycle.hpp"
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

#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const std::string& label, const std::string& detail = "") {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL: %s%s%s\n", label.c_str(),
                     detail.empty() ? "" : " — ", detail.c_str());
    }
}

int g_last_trap_reason = 0;

void test_trap(context_t* ctx, int reason, const char* msg) {
    g_last_trap_reason = reason;
    if (ctx) {
        ctx->last_trap = static_cast<TrapReason>(reason);
        ctx->last_error = msg ? msg : "";
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::abort();
}

struct ParsedUnit {
    Program prog;
    std::unordered_map<std::string, int> slots;
    NativeTable bn;
    StructLayoutTable layouts;
    bool ok = false;
    std::string err;
};

ParsedUnit parse_and_sema(const std::string& src, uint8_t string_xor_key) {
    ParsedUnit u;
    ext_vec::reset(); ext_quat::reset(); ext_mat::reset();
    ext_string::reset(); ext_array::reset();
    ext_vec::register_natives(u.bn.natives);
    ext_quat::register_natives(u.bn.natives);
    ext_mat::register_natives(u.bn.natives);
    ext_string::register_natives(u.bn.natives);
    ext_array::register_natives(u.bn.natives);
    ext_math::register_natives(u.bn.natives);
    ext_vec::register_overloads(u.bn.overloads);
    ext_quat::register_overloads(u.bn.overloads);
    ext_mat::register_overloads(u.bn.overloads);
    ext_string::register_overloads(u.bn.overloads);
    for (const auto& kv : u.bn.overloads.entries) {
        const OpOverload& o = kv.second;
        NativeSig sig; sig.name = o.fn_name; sig.fn_ptr = o.fn_ptr;
        sig.ret = o.ret; sig.params = o.params;
        u.bn.natives[o.fn_name] = std::move(sig);
    }

    auto lr = tokenize(src, "<thin_ir_slice_string>");
    if (!lr.ok) { u.err = "lex: " + lr.error; return u; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { u.err = "parse: " + pr.error; return u; }
    u.prog = std::move(pr.program);
    u.prog.string_xor_key = string_xor_key;

    int si = 0;
    for (auto& fn : u.prog.funcs) {
        u.slots[fn.name] = si++;
        fn.slot = u.slots[fn.name];
    }
    u.layouts = build_struct_layouts(u.prog);
    auto sr = sema(u.prog, u.bn.natives, u.slots, 0, &u.bn.overloads, &u.layouts);
    if (!sr.ok) {
        u.err = "sema: " + (sr.errors.empty() ? std::string("unknown") : sr.errors[0].msg);
        return u;
    }
    u.ok = true;
    return u;
}

struct RunOutcome {
    bool ok = false;
    bool trapped = false;
    int trap_reason = 0;
    int64_t value = 0;
    std::string err;
};

RunOutcome run_ir(const std::string& src, uint8_t string_xor_key,
                  const char* pass_spec, bool safety_on) {
    RunOutcome res;
    ParsedUnit u = parse_and_sema(src, string_xor_key);
    if (!u.ok) { res.err = u.err; return res; }
    auto main_it = u.slots.find("main");
    if (main_it == u.slots.end()) { res.err = "no main"; return res; }

    GlobalsBlock gb;
    std::vector<uint8_t> gbs;
    HostGlobalsLayout tgl;
    std::string gerr;
    if (!compute_host_globals_layout(u.prog, u.layouts, tgl, &gerr)) {
        res.err = "globals layout: " + gerr;
        return res;
    }
    gbs.assign(size_t(tgl.total_size) + 16, 0);
    gb.base = int64_t(gbs.data());
    if (!register_host_globals(u.prog, tgl, gb, &gerr)) {
        res.err = "globals: " + gerr;
        return res;
    }
    GlobalInitCtx gic{gbs, gb.index, gb.types};
    gic.offsets = &gb.offsets; gic.sizes = &gb.sizes;
    gic.backing_offsets = &tgl.backing_offsets; gic.structs = &u.layouts;
    gic.string_alloc_fn = [](const char* bytes, int64_t len) -> int64_t {
        return ext_string::alloc(std::string(bytes, size_t(len > 0 ? len : 0)));
    };
    eval_global_initializers(u.prog, gic);

    DispatchTable table(u.prog.funcs.size());
    CodeGenCtx ctx;
    ctx.dispatch_base = int64_t(table.base());
    ctx.globals_base = gb.base;
    ctx.globals_index = &gb.index;
    ctx.globals_types = &gb.types;
    ctx.globals_offsets = &gb.offsets;
    ctx.natives = &u.bn.natives;
    ctx.script_slots = &u.slots;
    ctx.structs = &u.layouts;
    ctx.use_context_reg = true;
    ctx.enable_ir_backend = true;
    if (safety_on) {
        ctx.emit_budget_checks = true;
        ctx.emit_depth_checks = true;
        ctx.trap_stub = reinterpret_cast<void*>(&test_trap);
    }

    EmberPassRegistry reg;
    EmberPassManager pm;
    EmberAnalysisManager am;
    if (pass_spec && pass_spec[0]) {
        ext_opt::register_passes(reg);
        std::string perr;
        if (!build_pipeline_from_string(pass_spec, reg, pm, &perr)) {
            res.err = "pipeline: " + perr;
            return res;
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
            res.err = "compile_func_checked(" + fn.name + "): " + cr.reason;
            for (auto& cf : compiled) if (cf.exec) free_executable(cf.exec);
            return res;
        }
        if (!finalize(cr.compiled)) {
            res.err = "finalize(" + fn.name + ") failed";
            for (auto& cf : compiled) if (cf.exec) free_executable(cf.exec);
            return res;
        }
        table.set(fn.slot, cr.compiled.entry);
        compiled.push_back(std::move(cr.compiled));
    }

    g_last_trap_reason = 0;
    context_t ectx;
    ectx.reset_for_call();
    ectx.budget_remaining = 1000000000LL;
    ectx.has_checkpoint = true;
    if (EMBER_SETJMP(ectx.checkpoint) == 0) {
        res.value = ember_call_void(table.get(main_it->second), &ectx);
        ectx.has_checkpoint = false;
        res.ok = true;
    } else {
        ectx.has_checkpoint = false;
        res.ok = true;
        res.trapped = true;
        res.trap_reason = g_last_trap_reason;
    }

    for (auto& cf : compiled) if (cf.exec) free_executable(cf.exec);
    return res;
}

RunOutcome run_v5_roundtrip(const std::string& src, uint8_t string_xor_key,
                            const char* pass_spec) {
    RunOutcome res;
    ParsedUnit u = parse_and_sema(src, string_xor_key);
    if (!u.ok) { res.err = u.err; return res; }
    auto main_it = u.slots.find("main");
    if (main_it == u.slots.end()) { res.err = "no main"; return res; }

    CodeGenCtx ctx;
    ctx.natives = &u.bn.natives;
    ctx.script_slots = &u.slots;
    ctx.structs = &u.layouts;
    ctx.use_context_reg = true;
    ctx.enable_ir_backend = true;

    EmberPassRegistry reg;
    EmberPassManager pm;
    EmberAnalysisManager am;
    if (pass_spec && pass_spec[0]) {
        ext_opt::register_passes(reg);
        std::string perr;
        if (!build_pipeline_from_string(pass_spec, reg, pm, &perr)) {
            res.err = "pipeline: " + perr;
            return res;
        }
        ctx.pass_manager = &pm;
        ctx.analysis_manager = &am;
    }

    EmModule mod;
    mod.entry_slot = uint32_t(main_it->second);
    for (const auto& fn : u.prog.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty() || thf.non_serializable) {
            res.err = "lower_function(" + fn.name + "): " + thf.non_serializable_reason;
            return res;
        }
        if (ctx.pass_manager) {
            ctx.pass_manager->run(thf, am);
        }
        EmFunctionRecord rec;
        rec.name = fn.name;
        rec.slot_index = uint32_t(fn.slot);
        rec.signature.ret = fn.ret ? *fn.ret : Type{};
        for (const auto& p : fn.params)
            rec.signature.params.push_back(p.ty ? *p.ty : Type{});
        std::string serr;
        if (!serialize_thin_function(thf, rec.ir_blob, &serr)) {
            res.err = "serialize(" + fn.name + "): " + serr;
            return res;
        }
        mod.functions.push_back(std::move(rec));
        mod.name_table.push_back({fn.name, uint32_t(fn.slot)});
    }

    std::vector<uint8_t> em_bytes;
    std::string werr;
    if (!write_em_bytes_v5(mod, em_bytes, &werr)) {
        res.err = "write_em_bytes_v5: " + werr;
        return res;
    }

    EmLoadPolicy pol;
    pol.allow_raw_x86 = false;
    pol.allow_unsigned_ir = true;
    LoadedModule lm;
    std::string lerr;
    if (!load_em_bytes(em_bytes.data(), em_bytes.size(), lm, &lerr,
                       nullptr, &u.bn.natives, nullptr, &pol)) {
        res.err = "load_em_bytes: " + lerr;
        return res;
    }
    if (lm.format_version != EM_VERSION_V5) {
        res.err = "loaded module format != EM_VERSION_V5";
        return res;
    }
    void* fn_ptr = lm.entry_by_name("main");
    if (!fn_ptr) { res.err = "entry_by_name(main) returned null"; return res; }

    g_last_trap_reason = 0;
    context_t ectx;
    ectx.reset_for_call();
    ectx.budget_remaining = 1000000000LL;
    ectx.has_checkpoint = true;
    if (EMBER_SETJMP(ectx.checkpoint) == 0) {
        res.value = ember_call_void(fn_ptr, &ectx);
        ectx.has_checkpoint = false;
        res.ok = true;
    } else {
        ectx.has_checkpoint = false;
        res.ok = true;
        res.trapped = true;
        res.trap_reason = g_last_trap_reason;
    }
    return res;
}

static constexpr const char* kBench7Passes =
    "constprop,forward,copyprop,instcombine,dce,licm,dse";
static constexpr const char* kFullStage3Passes =
    "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,sccp,spill_elim,peephole,inline,tco";

void verify_all_modes(const std::string& label, const std::string& src,
                      uint8_t string_xor_key, int64_t expected) {
    auto check_one = [&](const std::string& mode, const RunOutcome& r) {
        std::string detail;
        if (!r.ok) detail = r.err;
        else if (r.trapped) detail = "unexpected trap reason=" + std::to_string(r.trap_reason);
        else if (r.value != expected)
            detail = "got " + std::to_string(r.value) + ", expected " + std::to_string(expected);
        check(r.ok && !r.trapped && r.value == expected, label + " [" + mode + "]", detail);
    };

    check_one("ir-nopass-safety-off", run_ir(src, string_xor_key, nullptr, false));
    check_one("ir-nopass-safety-on",  run_ir(src, string_xor_key, nullptr, true));
    check_one("ir-passes7-safety-off", run_ir(src, string_xor_key, kBench7Passes, false));
    check_one("ir-passes7-safety-on",  run_ir(src, string_xor_key, kBench7Passes, true));
    check_one("ir-stage3-safety-on",   run_ir(src, string_xor_key, kFullStage3Passes, true));
    check_one("v5-roundtrip-passes7",  run_v5_roundtrip(src, string_xor_key, kBench7Passes));
}

int64_t ref_slice_bounds(int64_t n) {
    int64_t a[64];
    for (int64_t k = 0; k < 64; ++k) a[k] = k;
    int64_t s = 0;
    for (int64_t i = 0; i < n; ++i) s += a[i % 64];
    return s;
}

} // namespace

int main() {
    std::printf("=== ThinIR --passes Parity: slice_bounds & string_decrypt ===\n");

    // 1. Exact `slice_bounds` benchmark workload at N=1000 and N=10000
    {
        const std::string src_1000 =
            "fn main() -> i64 {\n"
            "    let mut a: i64[64];\n"
            "    let mut k: i64 = 0;\n"
            "    while (k < 64) { a[k] = k; k = k + 1; }\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 1000) { s = s + a[i % 64]; i = i + 1; }\n"
            "    return s;\n"
            "}\n";
        verify_all_modes("slice_bounds(N=1000)", src_1000, 0, ref_slice_bounds(1000));

        const std::string src_10000 =
            "fn main() -> i64 {\n"
            "    let mut a: i64[64];\n"
            "    let mut k: i64 = 0;\n"
            "    while (k < 64) { a[k] = k; k = k + 1; }\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 10000) { s = s + a[i % 64]; i = i + 1; }\n"
            "    return s;\n"
            "}\n";
        verify_all_modes("slice_bounds(N=10000)", src_10000, 0, ref_slice_bounds(10000));
    }

    // 2. Multi-element slice loads, sub-slices, mutation, and dynamic index
    {
        const std::string src =
            "fn dot3(x: i64[], y: i64[]) -> i64 {\n"
            "    return x[0] * y[0] + x[1] * y[1] + x[2] * y[2];\n"
            "}\n"
            "fn scale(s: i64[], n: i64, f: i64) {\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < n) { s[i] = s[i] * f; i = i + 1; }\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    let mut a: i64[4] = [2, 3, 4, 5];\n"
            "    let mut b: i64[4] = [30, 40, 50, 60];\n"
            "    scale(a[..], 4, 3);\n"
            "    let d: i64 = dot3(a[..], b[..]);\n"
            "    let s: i64[] = a[..];\n"
            "    let mut fe: i64 = 0;\n"
            "    let mut j: i64 = 0;\n"
            "    while (j < 4) { fe = fe + s[j]; j = j + 1; }\n"
            "    return d + fe + b[3];\n"
            "}\n";
        // a = [6, 9, 12, 15], fe = 42, b = [30, 40, 50, 60] => dot3 = 180 + 360 + 600 = 1140; + 42 + 60 = 1242
        verify_all_modes("slice_dot_view_mutate", src, 0, 1242);
    }

    // 3. Out-of-bounds trap preservation under --passes (including bounds-elim & licm)
    {
        const std::string oob_src =
            "fn main() -> i64 {\n"
            "    let mut a: i64[8];\n"
            "    let mut i: i64 = 0;\n"
            "    let mut s: i64 = 0;\n"
            "    while (i <= 8) { s = s + a[i]; i = i + 1; }\n"
            "    return s;\n"
            "}\n";
        for (const char* spec : {static_cast<const char*>(nullptr), kBench7Passes, kFullStage3Passes}) {
            RunOutcome r = run_ir(oob_src, 0, spec, true);
            std::string label = std::string("slice_oob_trap [") + (spec ? spec : "nopass") + "]";
            check(r.ok && r.trapped && r.trap_reason == int(TrapReason::BoundsCheck),
                  label,
                  !r.ok ? r.err
                        : (!r.trapped ? "did not trap!"
                                      : "trap_reason=" + std::to_string(r.trap_reason)));
        }
    }

    // 4. Exact `string_decrypt` benchmark workload (plaintext XOR=0 AND encrypted XOR=0xA5)
    {
        const std::string src =
            "fn main() -> i64 {\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 1000) { s = s + string_length(\"hello world!\"); i = i + 1; }\n"
            "    return s;\n"
            "}\n";
        verify_all_modes("string_decrypt(XOR=0,N=1000)", src, 0x00, 12000);
        verify_all_modes("string_decrypt(XOR=0xA5,N=1000)", src, 0xA5, 12000);
    }

    // 5. Empty (0B), medium (200B, disp32 unrolled), long (320B, loop) encrypted StringDecrypt
    //    plus multi-literal concat/equals/byte checks across --passes + regalloc
    {
        std::string med(200, 'M');
        med[0] = 'A'; med[127] = 'B'; med[128] = 'C'; med[199] = 'Z';
        std::string lng(320, 'L');
        lng[0] = 'P'; lng[255] = 'Q'; lng[256] = 'R'; lng[319] = 'S';

        const std::string src =
            "fn main() -> i64 {\n"
            "    let e: string = \"\";\n"
            "    let m: string = \"" + med + "\";\n"
            "    let l: string = \"" + lng + "\";\n"
            "    let p1: string = \"ember_\";\n"
            "    let p2: string = \"pocket\";\n"
            "    let c: string = p1 + p2;\n"
            "    let ok_eq: i64 = (c == \"ember_pocket\") ? 1 : 0;\n"
            "    let b_m: i64 = string_char_at(m, 0) + string_char_at(m, 127) + string_char_at(m, 128) + string_char_at(m, 199);\n"
            "    let b_l: i64 = string_char_at(l, 0) + string_char_at(l, 255) + string_char_at(l, 256) + string_char_at(l, 319);\n"
            "    return ok_eq * 100000 + string_length(e) * 10000 + string_length(m) * 1000 + string_length(l) + b_m + b_l;\n"
            "}\n";
        const int64_t expected =
            1 * 100000 + 0 * 10000 + 200 * 1000 + 320 +
            ('A' + 'B' + 'C' + 'Z') + ('P' + 'Q' + 'R' + 'S');
        verify_all_modes("string_decrypt_sizes_and_bytes(XOR=0xA5)", src, 0xA5, expected);
    }

    std::printf("thin_ir_slice_string_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
