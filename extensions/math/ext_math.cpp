// ext_math.cpp - ember extension: math natives (sqrt/sin/cos/tan, f32).
// Relocated verbatim from prism/src/prism/prism_script_host.cpp (the
// sqrt/sin/cos/tan definitions) during the restructure Section 6 audit. Stateless
// pure functions; no host store, no reset(). Only namespace + registration
// entry point changed.
#include "ext_math.hpp"
#include "ast.hpp"
#include "binding_builder.hpp"  // BindingBuilder: deduped I/H/add registration
#include "num_convert.hpp"      // f64_bits, f32_bits: one pattern for every NaN
#include "ember_musl_libm.h"   // the transcendental natives: the same bits on every platform (GA-POCKET-08)
#include <cmath>
#include <cstdint>
#include <cstring>

using namespace ember;  // bind_handle, BindingBuilder, type_* singletons

namespace ember::ext_math {

extern "C" {
    static float n_sqrt(float v) { return std::sqrt(v); }
    static float n_sin(float v) { return ember_musl_sinf(v); }
    static float n_cos(float v) { return ember_musl_cosf(v); }
    static float n_tan(float v) { return ember_musl_tanf(v); }
    // f64 variants (deferred Tier 0 — broader f32/f64 math).
    static double n_sqrt_f64(double v) { return std::sqrt(v); }
    static double n_sin_f64(double v) { return ember_musl_sin(v); }
    static double n_cos_f64(double v) { return ember_musl_cos(v); }
    static double n_tan_f64(double v) { return ember_musl_tan(v); }
    static double n_floor_f64(double v) { return std::floor(v); }
    static double n_ceil_f64(double v) { return std::ceil(v); }
    static double n_abs_f64(double v) { return std::fabs(v); }
    static double n_pow_f64(double b, double e) { return ember_musl_pow(b, e); }
    // F137: negate in unsigned arithmetic — `-v` on INT64_MIN is signed-
    // overflow UB in host C++ (a UBSan host aborts). The result wraps exactly
    // like the script's own integer arithmetic: abs_i64(INT64_MIN) == INT64_MIN.
    static int64_t n_abs_i64(int64_t v) {
        return v < 0 ? static_cast<int64_t>(uint64_t(0) - static_cast<uint64_t>(v)) : v;
    }

    // Broader math natives (2026-07-11)
    static double n_atan_f64(double v) { return ember_musl_atan(v); }
    static double n_atan2_f64(double y, double x) { return ember_musl_atan2(y, x); }
    static double n_exp_f64(double v) { return ember_musl_exp(v); }
    static double n_log_f64(double v) { return ember_musl_log(v); }
    static double n_log2_f64(double v) { return ember_musl_log2(v); }
    static double n_log10_f64(double v) { return ember_musl_log10(v); }
    static double n_fmod_f64(double a, double b) { return std::fmod(a, b); }
    static double n_round_f64(double v) { return std::round(v); }
    static double n_trunc_f64(double v) { return std::trunc(v); }
    static double n_min_f64(double a, double b) { return a < b ? a : b; }
    static double n_max_f64(double a, double b) { return a > b ? a : b; }
    static double n_clamp_f64(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
    static int64_t n_min_i64(int64_t a, int64_t b) { return a < b ? a : b; }
    static int64_t n_max_i64(int64_t a, int64_t b) { return a > b ? a : b; }
    static int64_t n_clamp_i64(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
    static float n_atan(float v) { return ember_musl_atanf(v); }
    static float n_atan2(float y, float x) { return ember_musl_atan2f(y, x); }
    static float n_exp(float v) { return ember_musl_expf(v); }
    static float n_log(float v) { return ember_musl_logf(v); }
    static float n_floor(float v) { return std::floor(v); }
    static float n_ceil(float v) { return std::ceil(v); }
    static float n_abs(float v) { return std::fabs(v); }
    static float n_round(float v) { return std::roundf(v); }

    // Tier 0 expansion: remaining f64 / f32 / i64 helpers.
    static double n_asin_f64(double v) { return ember_musl_asin(v); }
    static double n_acos_f64(double v) { return ember_musl_acos(v); }
    static double n_hypot_f64(double a, double b) { return ember_musl_hypot(a, b); }
    static double n_lerp_f64(double a, double b, double t) { return a + (b - a) * t; }
    static int64_t n_sign_i64(int64_t v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }
    static float n_pow(float b, float e) { return ember_musl_powf(b, e); }
    static float n_fmod(float a, float b) { return std::fmod(a, b); }
    static float n_min_f32(float a, float b) { return a < b ? a : b; }
    static float n_max_f32(float a, float b) { return a > b ? a : b; }
    static float n_clamp_f32(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
    static float n_lerp_f32(float a, float b, float t) { return a + (b - a) * t; }
    // every NaN gives the same bits, whichever processor made it (num_convert.hpp)
    static uint64_t n_f64_bits(double v) { return numconv::f64_bits(v); }
    static double n_f64_from_bits(uint64_t b) { double v = 0.0; std::memcpy(&v, &b, sizeof(v)); return v; }
    static uint64_t n_f32_bits(float v) { return numconv::f32_bits(v); }
    static float n_f32_from_bits(uint64_t b) { uint32_t w = static_cast<uint32_t>(b); float v = 0.0f; std::memcpy(&v, &w, sizeof(v)); return v; }
}

// Registered surface is byte-identical to the old I/H/add lambda form
// (ext_registration_test asserts sqrt/sin/cos/tan -> f32, 1 f32 param;
//  ext_runtime_test JIT-calls sqrt through the full pipeline).
void register_natives(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    b.add("sqrt", type_f32(), {type_f32()}, (void*)&n_sqrt);
    b.add("sin",  type_f32(), {type_f32()}, (void*)&n_sin);
    b.add("cos",  type_f32(), {type_f32()}, (void*)&n_cos);
    b.add("tan",  type_f32(), {type_f32()}, (void*)&n_tan);
    // f64 math (deferred Tier 0 — broader f32/f64 math).
    b.add("sqrt_f64", type_f64(), {type_f64()}, (void*)&n_sqrt_f64);
    b.add("sin_f64",  type_f64(), {type_f64()}, (void*)&n_sin_f64);
    b.add("cos_f64",  type_f64(), {type_f64()}, (void*)&n_cos_f64);
    b.add("tan_f64",  type_f64(), {type_f64()}, (void*)&n_tan_f64);
    b.add("floor_f64",type_f64(), {type_f64()}, (void*)&n_floor_f64);
    b.add("ceil_f64", type_f64(), {type_f64()}, (void*)&n_ceil_f64);
    b.add("abs_f64",  type_f64(), {type_f64()}, (void*)&n_abs_f64);
    b.add("pow_f64",  type_f64(), {type_f64(),type_f64()}, (void*)&n_pow_f64);
    b.add("abs_i64",  type_i64(), {type_i64()}, (void*)&n_abs_i64);
    // Broader math natives (2026-07-11)
    b.add("atan_f64", type_f64(), {type_f64()}, (void*)&n_atan_f64);
    b.add("atan2_f64",type_f64(), {type_f64(),type_f64()}, (void*)&n_atan2_f64);
    b.add("exp_f64",  type_f64(), {type_f64()}, (void*)&n_exp_f64);
    b.add("log_f64",  type_f64(), {type_f64()}, (void*)&n_log_f64);
    b.add("log2_f64", type_f64(), {type_f64()}, (void*)&n_log2_f64);
    b.add("log10_f64",type_f64(), {type_f64()}, (void*)&n_log10_f64);
    b.add("fmod_f64", type_f64(), {type_f64(),type_f64()}, (void*)&n_fmod_f64);
    b.add("round_f64",type_f64(), {type_f64()}, (void*)&n_round_f64);
    b.add("trunc_f64",type_f64(), {type_f64()}, (void*)&n_trunc_f64);
    b.add("min_f64",  type_f64(), {type_f64(),type_f64()}, (void*)&n_min_f64);
    b.add("max_f64",  type_f64(), {type_f64(),type_f64()}, (void*)&n_max_f64);
    b.add("clamp_f64",type_f64(), {type_f64(),type_f64(),type_f64()}, (void*)&n_clamp_f64);
    b.add("min_i64",  type_i64(), {type_i64(),type_i64()}, (void*)&n_min_i64);
    b.add("max_i64",  type_i64(), {type_i64(),type_i64()}, (void*)&n_max_i64);
    b.add("clamp_i64",type_i64(), {type_i64(),type_i64(),type_i64()}, (void*)&n_clamp_i64);
    b.add("atan",     type_f32(), {type_f32()}, (void*)&n_atan);
    b.add("atan2",    type_f32(), {type_f32(),type_f32()}, (void*)&n_atan2);
    b.add("exp",      type_f32(), {type_f32()}, (void*)&n_exp);
    b.add("log",      type_f32(), {type_f32()}, (void*)&n_log);
    b.add("floor",    type_f32(), {type_f32()}, (void*)&n_floor);
    b.add("ceil",     type_f32(), {type_f32()}, (void*)&n_ceil);
    b.add("abs",      type_f32(), {type_f32()}, (void*)&n_abs);
    b.add("round",    type_f32(), {type_f32()}, (void*)&n_round);
    b.add("asin_f64", type_f64(), {type_f64()}, (void*)&n_asin_f64);
    b.add("acos_f64", type_f64(), {type_f64()}, (void*)&n_acos_f64);
    b.add("hypot_f64",type_f64(), {type_f64(),type_f64()}, (void*)&n_hypot_f64);
    b.add("lerp_f64", type_f64(), {type_f64(),type_f64(),type_f64()}, (void*)&n_lerp_f64);
    b.add("sign_i64", type_i64(), {type_i64()}, (void*)&n_sign_i64);
    b.add("pow",      type_f32(), {type_f32(),type_f32()}, (void*)&n_pow);
    b.add("fmod",     type_f32(), {type_f32(),type_f32()}, (void*)&n_fmod);
    b.add("min_f32",  type_f32(), {type_f32(),type_f32()}, (void*)&n_min_f32);
    b.add("max_f32",  type_f32(), {type_f32(),type_f32()}, (void*)&n_max_f32);
    b.add("clamp_f32",type_f32(), {type_f32(),type_f32(),type_f32()}, (void*)&n_clamp_f32);
    b.add("lerp_f32", type_f32(), {type_f32(),type_f32(),type_f32()}, (void*)&n_lerp_f32);
    b.add("f64_bits",      type_u64(), {type_f64()}, (void*)&n_f64_bits);
    b.add("f64_from_bits", type_f64(), {type_u64()}, (void*)&n_f64_from_bits);
    b.add("f32_bits",      type_u64(), {type_f32()}, (void*)&n_f32_bits);
    b.add("f32_from_bits", type_f32(), {type_u64()}, (void*)&n_f32_from_bits);
    NativeTable t = b.build();
    for (auto& kv : t.natives) { kv.second.no_gc = true; m[kv.first] = std::move(kv.second); }
    // The JIT may replace these by machine instructions (CodeGenCtx::audio.mathops); the inline code gives the same result
    // for every input as the function above (including NaN and -0).
    struct { const char* name; NativeIntrinsic k; } marks[] = {
        {"sqrt", NativeIntrinsic::MathSqrtF32}, {"sqrt_f64", NativeIntrinsic::MathSqrtF64},
        {"abs", NativeIntrinsic::MathAbsF32}, {"abs_f64", NativeIntrinsic::MathAbsF64}, {"abs_i64", NativeIntrinsic::MathAbsI64},
        {"floor", NativeIntrinsic::MathFloorF32}, {"floor_f64", NativeIntrinsic::MathFloorF64},
        {"min_f32", NativeIntrinsic::MathMinF32}, {"max_f32", NativeIntrinsic::MathMaxF32},
        {"min_f64", NativeIntrinsic::MathMinF64}, {"max_f64", NativeIntrinsic::MathMaxF64},
        {"min_i64", NativeIntrinsic::MathMinI64}, {"max_i64", NativeIntrinsic::MathMaxI64},
    };
    for (const auto& mk : marks) { auto it = m.find(mk.name); if (it != m.end()) it->second.intrinsic = mk.k; }
}

} // namespace ember::ext_math
