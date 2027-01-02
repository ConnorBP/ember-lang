// console/native/pocket_audio_kern.hpp - the inner loops of the native synth, four samples at a time.
//
// Every loop is written twice: with NEON for the handhelds (an in-order core: a multiplication's result comes four cycles later, so four
// samples side by side cost little more than one) and in plain C++ over four lanes, which a compiler for x64 turns into vectors by itself.
// Both do the same float operations in the same order, so they give the same bits (no fused multiply-add: the program is built with
// -ffp-contract=off); pocket_audio_test compares them.
#pragma once

#include <cmath>
#include <cstdint>

#if defined(__aarch64__) && !defined(EMBER_AUDIO_PLAIN)
#include <arm_neon.h>
#define EMBER_AUDIO_NEON 1
#endif

namespace ember::pocket::kern {

// A wave table read with a position in 32 bits: the top bits are the entry, the rest the way to the next one. hi and lo are the tables of
// the two nearest pitch ranges (each with its first sample once more behind its last), tf says how much of lo. The position moves by inc a
// sample. In a sweep (tfs is not null) inc itself moves by dinc a sample and tfs[k] is the tf of sample k. n is a multiple of four.
struct Tone { const float *hi, *lo; uint32_t ph, inc, dinc; float tf; const float* tfs; int bits; };   // bits: the table has 1 << bits entries

inline void tone_plain(const Tone& t, float* out, int n) {
    const int sh = 32 - t.bits;
    uint32_t ph = t.ph, inc = t.inc;
    for (int i = 0; i < n; i += 4) {
        uint32_t p[4];
        float a[4], b[4], c[4], d[4], fr[4], tf[4];
        for (int k = 0; k < 4; ++k) { p[k] = ph; ph += inc; inc += t.dinc; }
        for (int k = 0; k < 4; ++k) { const uint32_t x = p[k] >> sh; a[k] = t.hi[x]; b[k] = t.hi[x + 1]; c[k] = t.lo[x]; d[k] = t.lo[x + 1]; }
        for (int k = 0; k < 4; ++k) fr[k] = float(p[k] << t.bits) * 2.3283064365386963e-10f;      // 2^-32
        for (int k = 0; k < 4; ++k) tf[k] = t.tfs ? t.tfs[i + k] : t.tf;
        for (int k = 0; k < 4; ++k) {
            const float s = a[k] + fr[k] * (b[k] - a[k]), u = c[k] + fr[k] * (d[k] - c[k]);
            out[i + k] = s + tf[k] * (u - s);
        }
    }
}
// out[k] *= e0 + k * de; out[k] *= e0 * m^k (m4 = m^4). n is a multiple of four.
inline void ramp_plain(float* out, int n, float e0, float de) {
    for (int i = 0; i < n; i += 4) for (int k = 0; k < 4; ++k) out[i + k] *= e0 + float(i + k) * de;
}
inline void decay_plain(float* out, int n, const float e[4], float m4) {
    float v[4] = {e[0], e[1], e[2], e[3]};
    for (int i = 0; i < n; i += 4) { for (int k = 0; k < 4; ++k) out[i + k] *= v[k]; for (int k = 0; k < 4; ++k) v[k] *= m4; }
}
// out[k] = in[k] * (post * sin(pi / 2 * g[k])), g from 0 to 1. The sine as an odd polynomial of the ninth degree (error 4e-9).
constexpr float kS1 = 1.57079631847f, kS3 = -0.64596371106f, kS5 = 0.07968967928f, kS7 = -0.00467376557f, kS9 = 0.00015148419f;
inline void warp_plain(const float* in, const float* g, float post, float* out, int n) {
    for (int k = 0; k < n; ++k) { const float x = g[k], z = x * x; out[k] = in[k] * (post * (x * (kS1 + z * (kS3 + z * (kS5 + z * (kS7 + z * kS9)))))); }
}
inline void add_plain(float* to, const float* x, int n) { for (int k = 0; k < n; ++k) to[k] += x[k]; }
inline void add_scaled_plain(float* to, const float* x, float g, int n) { for (int k = 0; k < n; ++k) to[k] += x[k] * g; }
// out[k] = (a[k] + b[k]) * g
inline void sum_scaled_plain(float* out, const float* a, const float* b, float g, int n) { for (int k = 0; k < n; ++k) out[k] = (a[k] + b[k]) * g; }
inline void clip_plain(float* x, int n) { for (int k = 0; k < n; ++k) { const float v = x[k]; x[k] = v < -1.0f ? -1.0f : (v > 1.0f ? 1.0f : v); } }
inline float peak_plain(const float* x, int n) { float p = 0.0f; for (int k = 0; k < n; ++k) { const float v = std::fabs(x[k]); if (v > p) p = v; } return p; }
// Each sample twice (left and right) as a whole number of 32 bits, cut towards zero and held at the ends of the range: what ALSA's plug makes of a float.
inline void stereo32_plain(const float* x, int32_t* out, int n) {
    for (int k = 0; k < n; ++k) {
        const float v = x[k];
        const int32_t q = v >= 1.0f ? INT32_MAX : v <= -1.0f ? INT32_MIN : v == v ? int32_t(v * 2147483648.0f) : 0;
        out[2 * k] = q; out[2 * k + 1] = q;
    }
}

#if defined(EMBER_AUDIO_NEON)
inline void stereo32_neon(const float* x, int32_t* out, int n) {
    int k = 0;
    for (; k + 4 <= n; k += 4) {
        const int32x4_t q = vcvtq_n_s32_f32(vld1q_f32(x + k), 31);
        vst1q_s32(out + 2 * k, vzip1q_s32(q, q));
        vst1q_s32(out + 2 * k + 4, vzip2q_s32(q, q));
    }
    stereo32_plain(x + k, out + 2 * k, n - k);
}
inline void tone_neon(const Tone& t, float* out, int n) {
    const int32x4_t down = vdupq_n_s32(-(32 - t.bits)), up = vdupq_n_s32(t.bits);
    uint32_t ph = t.ph, inc = t.inc;
    const bool even = t.tfs == nullptr;
    uint32_t first[4];
    for (int k = 0; k < 4; ++k) { first[k] = ph; ph += inc; inc += t.dinc; }
    uint32x4_t p = vld1q_u32(first);
    const uint32x4_t step = vdupq_n_u32(4 * t.inc);
    float32x4_t tf = vdupq_n_f32(t.tf);
    for (int i = 0; i < n; i += 4) {
        const uint32x4_t x = vshlq_u32(p, down);
        const float32x4_t fr = vcvtq_n_f32_u32(vshlq_u32(p, up), 32);
        const uint64_t x01 = vgetq_lane_u64(vreinterpretq_u64_u32(x), 0), x23 = vgetq_lane_u64(vreinterpretq_u64_u32(x), 1);
        const size_t i0 = uint32_t(x01), i1 = size_t(x01 >> 32), i2 = uint32_t(x23), i3 = size_t(x23 >> 32);
        const float32x4_t h01 = vcombine_f32(vld1_f32(t.hi + i0), vld1_f32(t.hi + i1)), h23 = vcombine_f32(vld1_f32(t.hi + i2), vld1_f32(t.hi + i3));
        const float32x4_t l01 = vcombine_f32(vld1_f32(t.lo + i0), vld1_f32(t.lo + i1)), l23 = vcombine_f32(vld1_f32(t.lo + i2), vld1_f32(t.lo + i3));
        const float32x4_t a = vuzp1q_f32(h01, h23), b = vuzp2q_f32(h01, h23), c = vuzp1q_f32(l01, l23), d = vuzp2q_f32(l01, l23);
        if (!even) tf = vld1q_f32(t.tfs + i);
        const float32x4_t s = vaddq_f32(a, vmulq_f32(fr, vsubq_f32(b, a))), u = vaddq_f32(c, vmulq_f32(fr, vsubq_f32(d, c)));
        vst1q_f32(out + i, vaddq_f32(s, vmulq_f32(tf, vsubq_f32(u, s))));
        if (even) p = vaddq_u32(p, step);
        else { for (int k = 0; k < 4; ++k) { first[k] = ph; ph += inc; inc += t.dinc; } p = vld1q_u32(first); }
    }
}
inline void ramp_neon(float* out, int n, float e0, float de) {
    static const float kIota[4] = {0.0f, 1.0f, 2.0f, 3.0f};
    const float32x4_t e = vdupq_n_f32(e0), d = vdupq_n_f32(de), four = vdupq_n_f32(4.0f);
    float32x4_t ik = vld1q_f32(kIota);
    for (int i = 0; i < n; i += 4) { vst1q_f32(out + i, vmulq_f32(vld1q_f32(out + i), vaddq_f32(e, vmulq_f32(ik, d)))); ik = vaddq_f32(ik, four); }
}
inline void decay_neon(float* out, int n, const float e[4], float m4) {
    float32x4_t v = vld1q_f32(e);
    const float32x4_t m = vdupq_n_f32(m4);
    for (int i = 0; i < n; i += 4) { vst1q_f32(out + i, vmulq_f32(vld1q_f32(out + i), v)); v = vmulq_f32(v, m); }
}
inline void warp_neon(const float* in, const float* g, float post, float* out, int n) {
    const float32x4_t c1 = vdupq_n_f32(kS1), c3 = vdupq_n_f32(kS3), c5 = vdupq_n_f32(kS5), c7 = vdupq_n_f32(kS7), c9 = vdupq_n_f32(kS9), pg = vdupq_n_f32(post);
    int k = 0;
    for (; k + 4 <= n; k += 4) {
        const float32x4_t x = vld1q_f32(g + k), z = vmulq_f32(x, x);
        const float32x4_t q = vaddq_f32(c1, vmulq_f32(z, vaddq_f32(c3, vmulq_f32(z, vaddq_f32(c5, vmulq_f32(z, vaddq_f32(c7, vmulq_f32(z, c9))))))));
        vst1q_f32(out + k, vmulq_f32(vld1q_f32(in + k), vmulq_f32(pg, vmulq_f32(x, q))));
    }
    warp_plain(in + k, g + k, post, out + k, n - k);
}
inline void add_neon(float* to, const float* x, int n) {
    int k = 0;
    for (; k + 4 <= n; k += 4) vst1q_f32(to + k, vaddq_f32(vld1q_f32(to + k), vld1q_f32(x + k)));
    add_plain(to + k, x + k, n - k);
}
inline void add_scaled_neon(float* to, const float* x, float g, int n) {
    const float32x4_t v = vdupq_n_f32(g);
    int k = 0;
    for (; k + 4 <= n; k += 4) vst1q_f32(to + k, vaddq_f32(vld1q_f32(to + k), vmulq_f32(vld1q_f32(x + k), v)));
    add_scaled_plain(to + k, x + k, g, n - k);
}
inline void sum_scaled_neon(float* out, const float* a, const float* b, float g, int n) {
    const float32x4_t v = vdupq_n_f32(g);
    int k = 0;
    for (; k + 4 <= n; k += 4) vst1q_f32(out + k, vmulq_f32(vaddq_f32(vld1q_f32(a + k), vld1q_f32(b + k)), v));
    sum_scaled_plain(out + k, a + k, b + k, g, n - k);
}
inline void clip_neon(float* x, int n) {
    const float32x4_t lo = vdupq_n_f32(-1.0f), hi = vdupq_n_f32(1.0f);
    int k = 0;
    for (; k + 4 <= n; k += 4) vst1q_f32(x + k, vminq_f32(vmaxq_f32(vld1q_f32(x + k), lo), hi));
    clip_plain(x + k, n - k);
}
inline float peak_neon(const float* x, int n) {
    float32x4_t p = vdupq_n_f32(0.0f);
    int k = 0;
    for (; k + 4 <= n; k += 4) p = vmaxnmq_f32(p, vabsq_f32(vld1q_f32(x + k)));
    const float r = vmaxvq_f32(p), s = peak_plain(x + k, n - k);
    return r > s ? r : s;
}
#define EMBER_AUDIO_KERN(name) name##_neon
#else
#define EMBER_AUDIO_KERN(name) name##_plain
#endif

inline void tone(const Tone& t, float* out, int n) { EMBER_AUDIO_KERN(tone)(t, out, n); }
inline void ramp(float* out, int n, float e0, float de) { EMBER_AUDIO_KERN(ramp)(out, n, e0, de); }
inline void decay(float* out, int n, const float e[4], float m4) { EMBER_AUDIO_KERN(decay)(out, n, e, m4); }
inline void warp(const float* in, const float* g, float post, float* out, int n) { EMBER_AUDIO_KERN(warp)(in, g, post, out, n); }
inline void add(float* to, const float* x, int n) { EMBER_AUDIO_KERN(add)(to, x, n); }
inline void add_scaled(float* to, const float* x, float g, int n) { EMBER_AUDIO_KERN(add_scaled)(to, x, g, n); }
inline void sum_scaled(float* out, const float* a, const float* b, float g, int n) { EMBER_AUDIO_KERN(sum_scaled)(out, a, b, g, n); }
inline void clip(float* x, int n) { EMBER_AUDIO_KERN(clip)(x, n); }
inline void stereo32(const float* x, int32_t* out, int n) { EMBER_AUDIO_KERN(stereo32)(x, out, n); }
inline float peak(const float* x, int n) { return EMBER_AUDIO_KERN(peak)(x, n); }

}  // namespace ember::pocket::kern
