// Standalone test for GA-SAFE-04 granular permission bits in src/binding_builder.hpp
// and granular sema() enforcement in src/sema.cpp.
#include "../src/binding_builder.hpp"
#include "../src/codegen.hpp"
#include "../src/engine.hpp"
#include "../src/lexer.hpp"
#include "../src/lifecycle.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/thin_interp.hpp"
#include "../src/thin_lower.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

static int g_fail = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL: %s\n", (msg));                         \
            ++g_fail;                                                          \
        }                                                                      \
    } while (0)

static ember::SemaResult run_sema(
    const char* src,
    const std::unordered_map<std::string, ember::NativeSig>& natives,
    uint32_t perms) {
    auto lr = ember::tokenize(src, "permissions_test.ember");
    CHECK(lr.ok, "tokenize succeeded");
    auto pr = ember::parse(std::move(lr.toks));
    CHECK(pr.ok, "parse succeeded");
    auto slots = ember::assign_script_slots(pr.program);
    auto layouts = ember::build_struct_layouts(pr.program);
    return ember::sema(pr.program, natives, slots, perms, nullptr, &layouts);
}

static bool has_err(const ember::SemaResult& sr, const std::string& needle) {
    for (const auto& e : sr.errors) {
        if (e.msg.find(needle) != std::string::npos) return true;
    }
    return false;
}

// Synthetic natives for GA-EMBED-03 ember::bind<&fn> tests.
static int64_t g_void_calls = 0;
static void bind_fn_void() { ++g_void_calls; }
static int64_t bind_fn_i64(int64_t x) { return x * 3 + 7; }
static uint64_t bind_fn_u64_u8(uint64_t a, uint8_t b) { return a + uint64_t(b); }
static int32_t bind_fn_i32(int32_t x) { return x - 5; }
static int16_t bind_fn_i16(int16_t x) { return int16_t(x + 2); }
static int8_t bind_fn_i8(int8_t x) { return int8_t(-x); }
static uint32_t bind_fn_u32(uint32_t x) { return x ^ 0x5Au; }
static uint16_t bind_fn_u16(uint16_t x) { return uint16_t(x * 2u); }
static bool bind_fn_bool(bool v) { return !v; }
static float bind_fn_f32(float x) { return x * 2.0f; }
static double bind_fn_f64(double x) { return x + 0.5; }
static int64_t bind_fn_noexcept(int64_t x) noexcept { return x + 100; }
static int64_t bind_fn_const_val(const int64_t x) { return x * 2; }
static uint64_t bind_fn_perm(uint64_t x) { return x + 1; }

static bool native_sigs_equal(const ember::NativeSig& a, const ember::NativeSig& b) {
    if (a.name != b.name || a.fn_ptr != b.fn_ptr || a.permission != b.permission ||
        a.retains != b.retains || a.intrinsic != b.intrinsic ||
        a.slice_readonly != b.slice_readonly || a.slice_written != b.slice_written ||
        a.weak != b.weak || !a.ret.same(b.ret) || a.params.size() != b.params.size()) {
        return false;
    }
    for (size_t i = 0; i < a.params.size(); ++i) {
        if (!a.params[i].same(b.params[i])) return false;
    }
    return true;
}

static void test_typed_bind() {
    using namespace ember;

    // Compile-time checks: unsupported types are cleanly rejected by traits
    // (raw pointers including void*, references, bare char, void param, structs).
    struct DummyStruct { int64_t x; };
    static_assert(!binding_detail::native_type_traits<void*>::supported);
    static_assert(!binding_detail::native_type_traits<const void*>::supported);
    static_assert(!binding_detail::native_type_traits<int32_t*>::supported);
    static_assert(!binding_detail::native_type_traits<const int64_t&>::supported);
    static_assert(!binding_detail::native_type_traits<char>::supported);
    static_assert(!binding_detail::native_type_traits<DummyStruct>::supported);
    static_assert(!binding_detail::native_param_traits<void>::supported);
    static_assert(binding_detail::native_ret_traits<void>::supported);
    static_assert(!binding_detail::native_fn_traits<int>::is_fn_ptr);
    static_assert(!binding_detail::native_fn_traits<int64_t(*)(int64_t, ...)>::is_fn_ptr);
    static_assert(!binding_detail::native_fn_traits<void(DummyStruct::*)() const>::is_fn_ptr);
    static_assert(binding_detail::native_fn_traits<decltype(&bind_fn_noexcept)>::is_noexcept);
    static_assert(!binding_detail::native_fn_traits<decltype(&bind_fn_i64)>::is_noexcept);

    // Build table via ember::bind<&fn> and verify identical NativeSig to manual add().
    BindingBuilder deduced;
    bind<&bind_fn_void>(deduced, "b_void");
    bind<&bind_fn_i64>(deduced, "b_i64");
    bind<&bind_fn_u64_u8>(deduced, "b_u64_u8");
    bind<&bind_fn_i32>(deduced, "b_i32");
    bind<&bind_fn_i16>(deduced, "b_i16");
    bind<&bind_fn_i8>(deduced, "b_i8");
    bind<&bind_fn_u32>(deduced, "b_u32");
    bind<&bind_fn_u16>(deduced, "b_u16");
    bind<&bind_fn_bool>(deduced, "b_bool");
    bind<&bind_fn_f32>(deduced, "b_f32");
    bind<&bind_fn_f64>(deduced, "b_f64");
    bind<&bind_fn_noexcept>(deduced, "b_noexcept");
    bind<&bind_fn_const_val>(deduced, "b_const_val");
    bind<&bind_fn_perm>(deduced, "b_perm", PERM_FS_READ | PERM_THREAD);
    // Also verify chaining return value (BindingBuilder&).
    bind<&bind_fn_i64>(deduced, "b_chain", PERM_CONSOLE).add("b_manual_tail", bind_prim(Prim::Void), {}, nullptr);
    NativeTable td = deduced.build();

    BindingBuilder manual;
    manual.add("b_void",     bind_prim(Prim::Void), {},                                     reinterpret_cast<void*>(&bind_fn_void),      0);
    manual.add("b_i64",      bind_prim(Prim::I64),  {bind_prim(Prim::I64)},                 reinterpret_cast<void*>(&bind_fn_i64),       0);
    manual.add("b_u64_u8",   bind_prim(Prim::U64),  {bind_prim(Prim::U64), bind_prim(Prim::U8)}, reinterpret_cast<void*>(&bind_fn_u64_u8), 0);
    manual.add("b_i32",      bind_prim(Prim::I32),  {bind_prim(Prim::I32)},                 reinterpret_cast<void*>(&bind_fn_i32),       0);
    manual.add("b_i16",      bind_prim(Prim::I16),  {bind_prim(Prim::I16)},                 reinterpret_cast<void*>(&bind_fn_i16),       0);
    manual.add("b_i8",       bind_prim(Prim::I8),   {bind_prim(Prim::I8)},                  reinterpret_cast<void*>(&bind_fn_i8),        0);
    manual.add("b_u32",      bind_prim(Prim::U32),  {bind_prim(Prim::U32)},                 reinterpret_cast<void*>(&bind_fn_u32),       0);
    manual.add("b_u16",      bind_prim(Prim::U16),  {bind_prim(Prim::U16)},                 reinterpret_cast<void*>(&bind_fn_u16),       0);
    manual.add("b_bool",     bind_prim(Prim::Bool), {bind_prim(Prim::Bool)},                reinterpret_cast<void*>(&bind_fn_bool),      0);
    manual.add("b_f32",      bind_prim(Prim::F32),  {bind_prim(Prim::F32)},                 reinterpret_cast<void*>(&bind_fn_f32),       0);
    manual.add("b_f64",      bind_prim(Prim::F64),  {bind_prim(Prim::F64)},                 reinterpret_cast<void*>(&bind_fn_f64),       0);
    manual.add("b_noexcept", bind_prim(Prim::I64),  {bind_prim(Prim::I64)},                 reinterpret_cast<void*>(&bind_fn_noexcept),  0);
    manual.add("b_const_val",bind_prim(Prim::I64),  {bind_prim(Prim::I64)},                 reinterpret_cast<void*>(&bind_fn_const_val), 0);
    manual.add("b_perm",     bind_prim(Prim::U64),  {bind_prim(Prim::U64)},                 reinterpret_cast<void*>(&bind_fn_perm),      PERM_FS_READ | PERM_THREAD);
    manual.add("b_chain",    bind_prim(Prim::I64),  {bind_prim(Prim::I64)},                 reinterpret_cast<void*>(&bind_fn_i64),       PERM_CONSOLE);
    manual.add("b_manual_tail", bind_prim(Prim::Void), {}, nullptr, 0);
    NativeTable tm = manual.build();

    CHECK(td.natives.size() == tm.natives.size(), "ember::bind table size matches manual add()");
    for (const auto& kv : tm.natives) {
        auto it = td.natives.find(kv.first);
        CHECK(it != td.natives.end(), ("ember::bind registered " + kv.first).c_str());
        if (it != td.natives.end()) {
            CHECK(native_sigs_equal(it->second, kv.second),
                  ("ember::bind NativeSig matches manual add() for " + kv.first).c_str());
        }
    }

    // Permission forwarding enforced by sema().
    {
        auto sr = run_sema("fn main() -> u64 { return b_perm(41); }\n", td.natives, 0u);
        CHECK(!sr.ok && has_err(sr, "PERM_FS_READ|PERM_THREAD"),
              "ember::bind forwards perm bits to sema rejection");
    }
    {
        auto sr = run_sema("fn main() -> u64 { return b_perm(41); }\n",
                           td.natives, PERM_FS_READ | PERM_THREAD);
        CHECK(sr.ok, "ember::bind forwards perm bits allowing granted calls");
    }

    // End-to-end compile-and-call smoke test via ThinIR interpreter.
    const char* smoke_src =
        "fn main() -> i64 {\n"
        "  b_void();\n"
        "  let a: i64 = b_i64(10);\n"
        "  let u: u64 = b_u64_u8(100, 5);\n"
        "  let i32v: i32 = b_i32(25);\n"
        "  let i16v: i16 = b_i16(8);\n"
        "  let i8v: i8 = b_i8(-3);\n"
        "  let u32v: u32 = b_u32(0);\n"
        "  let u16v: u16 = b_u16(6);\n"
        "  let bv: bool = b_bool(false);\n"
        "  let f: f32 = b_f32(3.0);\n"
        "  let d: f64 = b_f64(1.5);\n"
        "  let ne: i64 = b_noexcept(23);\n"
        "  let cv: i64 = b_const_val(4);\n"
        "  let pv: u64 = b_perm(41);\n"
        "  if (!bv) { return -1; }\n"
        "  if (f != 6.0) { return -2; }\n"
        "  if (d != 2.0) { return -3; }\n"
        "  return a + (u as i64) + (i32v as i64) + (i16v as i64) + (i8v as i64) +\n"
        "         (u32v as i64) + (u16v as i64) + ne + cv + (pv as i64);\n"
        "}\n";
    auto lr = tokenize(smoke_src, "bind_smoke.ember");
    CHECK(lr.ok, "bind smoke tokenize succeeded");
    auto pr = parse(std::move(lr.toks));
    CHECK(pr.ok, "bind smoke parse succeeded");
    auto slots = assign_script_slots(pr.program);
    auto layouts = build_struct_layouts(pr.program);
    auto sr = sema(pr.program, td.natives, slots, PERM_FS_READ | PERM_THREAD, nullptr, &layouts);
    CHECK(sr.ok, "bind smoke sema succeeded");
    if (sr.ok) {
        CodeGenCtx ctx;
        ctx.natives = &td.natives;
        ctx.script_slots = &slots;
        ctx.structs = &layouts;
        ctx.use_context_reg = false;
        ctx.emit_budget_checks = false;
        ctx.emit_depth_checks = false;

        std::vector<ThinFunction> thfs;
        thfs.reserve(pr.program.funcs.size());
        InterpDispatch dispatch;
        dispatch.resize(pr.program.funcs.size(), nullptr);
        for (size_t i = 0; i < pr.program.funcs.size(); ++i) {
            thfs.push_back(lower_function(pr.program.funcs[i], ctx));
            dispatch[i] = &thfs.back();
        }
        context_t ectx{};
        g_void_calls = 0;
        const int64_t got = interpret_thin_i64(thfs[slots.at("main")], dispatch, ctx, &ectx, nullptr, 0);
        // 37 + 105 + 20 + 10 + 3 + 90 + 12 + 123 + 8 + 42 = 450
        CHECK(g_void_calls == 1, "ember::bind void() native called once");
        CHECK(got == 450, "ember::bind smoke test returned expected sum 450");
    }
}

int main() {
    using namespace ember;

    const uint32_t bits[] = {
        PERM_CONSOLE, PERM_FS_READ, PERM_FS_WRITE,
        PERM_PROCESS, PERM_NATIVE_CODE, PERM_THREAD,
    };
    uint32_t combined = 0;
    for (size_t i = 0; i < sizeof(bits) / sizeof(bits[0]); ++i) {
        CHECK(bits[i] != 0, "permission bit is non-zero");
        CHECK((bits[i] & (bits[i] - 1)) == 0, "permission bit is a single bit");
        CHECK((combined & bits[i]) == 0, "permission bits are pairwise distinct");
        combined |= bits[i];
    }
    CHECK(PERM_FFI == combined, "PERM_FFI equals the union of all capability bits");

    CHECK(has_required_perms(0, 0), "no perms satisfies no requirement");
    CHECK(has_required_perms(PERM_FFI, 0), "PERM_FFI satisfies no requirement");
    CHECK(has_required_perms(PERM_FFI, PERM_FFI), "PERM_FFI satisfies PERM_FFI");
    CHECK(has_required_perms(PERM_FFI, PERM_FS_READ | PERM_FS_WRITE),
          "PERM_FFI satisfies any subset");
    CHECK(!has_required_perms(0, PERM_FS_READ), "0 lacks PERM_FS_READ");
    CHECK(!has_required_perms(PERM_FS_READ, PERM_FS_READ | PERM_FS_WRITE),
          "partial grant fails combined requirement");
    CHECK(!has_required_perms(PERM_FS_READ, PERM_FFI),
          "partial grant fails PERM_FFI requirement");
    CHECK(has_required_perms(PERM_NATIVE_CODE, PERM_NATIVE_CODE),
          "exact single capability satisfies itself");
    CHECK(!has_required_perms(PERM_CONSOLE, PERM_NATIVE_CODE),
          "PERM_CONSOLE does not grant PERM_NATIVE_CODE");

    CHECK(missing_perms_name(PERM_FFI, PERM_FFI).empty(),
          "no missing perms yields empty string");
    CHECK(missing_perms_name(0, PERM_FFI) == "PERM_FFI",
          "missing all of PERM_FFI keeps PERM_FFI diagnostic label");
    CHECK(missing_perms_name(0, PERM_NATIVE_CODE) == "PERM_NATIVE_CODE",
          "single missing capability names itself");
    CHECK(missing_perms_name(PERM_FS_READ, PERM_FS_READ | PERM_FS_WRITE) ==
              "PERM_FS_WRITE",
          "partial grant reports only missing bit");
    CHECK(missing_perms_name(0, PERM_FS_READ | PERM_PROCESS) ==
              "PERM_FS_READ|PERM_PROCESS",
          "multiple missing capabilities joined with |");

    // Granular sema() enforcement checks using synthetic native signatures.
    BindingBuilder b;
    b.add("call_raw",      type_i64(), {type_i64(), type_i64()}, nullptr, PERM_NATIVE_CODE);
    b.add("make_executable", type_i64(), {type_i64()},           nullptr, PERM_NATIVE_CODE);
    b.add("stub_fs_rw",    type_i64(), {},                       nullptr, PERM_FS_READ | PERM_FS_WRITE);
    b.add("stub_ffi_only", type_i64(), {},                       nullptr, PERM_FFI);
    NativeTable t = b.build();

    {
        auto sr = run_sema("fn main() -> i64 { return call_raw(0, 0); }\n", t.natives, 0u);
        CHECK(!sr.ok, "sema rejects call_raw with no perms");
        CHECK(has_err(sr, "function 'call_raw' requires PERM_NATIVE_CODE permission"),
              "sema reports PERM_NATIVE_CODE for call_raw");
        CHECK(sr.first_native_code_call == "call_raw",
              "sema records first_native_code_call for call_raw");
    }
    {
        auto sr = run_sema("fn main() -> i64 { return call_raw(0, 0); }\n", t.natives, PERM_NATIVE_CODE);
        CHECK(sr.ok, "sema accepts call_raw with PERM_NATIVE_CODE");
        CHECK(sr.first_native_code_call == "call_raw",
              "sema records first_native_code_call when granted");
    }
    {
        auto sr = run_sema("fn main() -> i64 { return make_executable(0); }\n", t.natives, PERM_FFI);
        CHECK(sr.ok, "sema accepts make_executable with PERM_FFI alias");
        CHECK(sr.first_native_code_call == "make_executable",
              "sema records first_native_code_call for make_executable");
    }
    {
        auto sr = run_sema("fn main() -> i64 { return stub_fs_rw(); }\n", t.natives, PERM_FS_READ);
        CHECK(!sr.ok, "sema rejects partial grant for PERM_FS_READ|PERM_FS_WRITE");
        CHECK(has_err(sr, "function 'stub_fs_rw' requires PERM_FS_WRITE permission"),
              "sema reports only missing bit PERM_FS_WRITE");
    }
    {
        auto sr = run_sema("fn main() -> i64 { return stub_ffi_only(); }\n", t.natives, PERM_NATIVE_CODE);
        CHECK(!sr.ok, "sema rejects PERM_NATIVE_CODE alone for PERM_FFI native");
        CHECK(has_err(sr, "function 'stub_ffi_only' requires PERM_CONSOLE|PERM_FS_READ|PERM_FS_WRITE|PERM_PROCESS|PERM_THREAD permission"),
              "sema lists missing bits when partial grant fails PERM_FFI");
    }
    {
        auto sr = run_sema("fn main() -> i64 { return stub_ffi_only(); }\n", t.natives, 0u);
        CHECK(!sr.ok, "sema rejects 0 perms for PERM_FFI native");
        CHECK(has_err(sr, "function 'stub_ffi_only' requires PERM_FFI permission"),
              "sema preserves exact PERM_FFI message when no bits are granted");
    }

    test_typed_bind();

    if (g_fail != 0) return 1;
    std::printf("permissions_test: PASS\n");
    return 0;
}
