// console/kern/kern.hpp: byte-row routines of the Ember Pocket engine, each with a plain C++ twin and (on AArch64) a NEON version.
//
// Rules (docs/planning/plan_ARM_SPEED.md section 5):
//   * Every routine exists as <name>_plain (portable C++, the reference and the code of every other target) and, when KERN_NEON is
//     defined, as <name>_neon. <name> itself is the one the engine calls: NEON where there is NEON, the twin elsewhere.
//   * Whole numbers only: no float, no fused operation, so the two versions are equal by construction, and console/tests/kern_test.cpp
//     proves it byte for byte (random and nasty input, lengths 0 to 40, every alignment, both flips, guard bytes on both sides).
//   * No read or write outside [0, n) of any row (a game chooses sizes and positions): vector loops run only on whole blocks, the
//     tail is plain. The reversed reads of a flipped sprite stay inside the source row too.
//   * -DEMBER_KERN_PLAIN (CMake option EMBER_KERN_PLAIN) builds the twins on ARM as well: no NEON, for comparison and as a fallback.
//   * Intrinsics, not assembly text (plan section 5, rule 4). Files that include this header are built with -ffp-contract=off.
#pragma once
#include <cstddef>
#include <cstdint>

#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(EMBER_KERN_PLAIN)
#include <arm_neon.h>
#define KERN_NEON 1
#endif

namespace kern {

// ---- sprite rows -------------------------------------------------------------------------------------------------------------------
// A sprite row of n source pixels goes to the framebuffer row `fb`: source value 255 is clear (nothing is written); any other value v
// writes pal[v & 15] to fb[i] and, when `lp` (the light plane) is not null, `level` to lp[i]. Returns the number of pixels that were
// not clear: the engine charges exactly that many to the budget. `rev` reads src[-i] instead of src[i] (a sprite flipped sideways: the
// pixels of the row run backwards from `src`, which points at the first pixel to draw).
inline int spr_row_plain(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) {
    int count = 0;
    for (int i = 0; i < n; ++i) {
        const uint8_t v = rev ? src[-i] : src[i];
        if (v == 255) continue;
        ++count;
        fb[i] = pal[v & 15];
        if (lp) lp[i] = level;
    }
    return count;
}

// The same for a doubled sprite (every source pixel makes two pixels side by side): writes 2n pixels of one destination row, returns the
// number of source pixels that were not clear (the caller calls it for both destination rows of a source row, and charges 4 per pixel).
inline int spr_row2_plain(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) {
    int count = 0;
    for (int i = 0; i < n; ++i) {
        const uint8_t v = rev ? src[-i] : src[i];
        if (v == 255) continue;
        ++count;
        fb[2 * i] = fb[2 * i + 1] = pal[v & 15];
        if (lp) lp[2 * i] = lp[2 * i + 1] = level;
    }
    return count;
}

// ---- palette to colours ------------------------------------------------------------------------------------------------------------
// dst[i] = colours[fb[i] & 15] for n pixels, colours being the 16 entries of one light level.
inline void pal_rgba_plain(const uint8_t* fb, uint32_t* dst, int n, const uint32_t colours[16]) {
    for (int i = 0; i < n; ++i) dst[i] = colours[fb[i] & 15];
}

// With a light plane: the level of pixel i is plane[i] when that is at most 100, else `shown`; dst[i] = rows[level][fb[i] & 15].
inline void pal_rgba_plane_plain(const uint8_t* fb, const uint8_t* plane, uint32_t* dst, int n, int shown, const uint32_t rows[101][16]) {
    for (int i = 0; i < n; ++i) {
        const int l = plane[i] <= 100 ? plane[i] : shown;
        dst[i] = rows[l][fb[i] & 15];
    }
}


// ---- the sun map (console/core/console_vox_sun.cpp) ---------------------------------------------------------------------------------
// One step of a line class through a row of occluders, all heights whole numbers of 16 bits (1/256 block; a wrap-round of a sum is the same in the twin and in
// the vector version). For every j in [0, M): s[j] is the height up to which the line lies in shadow, [b0[j], b1[j]] one band above it (an arch, a crown; kSunNone0
// and kSunNone1 when there is none). The light first falls d2 over the whole row; then what stands in column j + dj (when dj is not 0: the line is leaving into the next
// column after d1) and in column j shades the line. g, k, t: the ground's top, the band's underside and its top of each column; they must be readable from index
// -1 to M (one more on either side); s, b0, b1 are read and written only in [0, M).
constexpr int16_t kSunNone0 = 20000, kSunNone1 = -12000;
inline void sun_cell(int16_t& S, int16_t& B0, int16_t& B1, int16_t g0, int16_t k0, int16_t t0, int16_t g1, int16_t k1, int16_t t1, bool two, int16_t d1, int16_t d2) {
    int16_t c = int16_t(S - d2), q = int16_t(B1 - d2), p = int16_t(B0 - d2);
    const bool no = q <= 0;
    c = c > 0 ? c : int16_t(0); p = no ? kSunNone0 : p; q = no ? kSunNone1 : q;
    auto one = [&](int16_t G1, int16_t K1, int16_t T1, int16_t up, int16_t low) {
        const int16_t g2 = int16_t(G1 - up), n0 = int16_t(K1 - low), n1 = int16_t(T1 - up);
        const bool apart = (n0 > q) | (n1 < p), more = int16_t(n1 - n0) > int16_t(q - p);
        const int16_t lo = p < n0 ? p : n0, hi = q > n1 ? q : n1, wp = more ? n0 : p, wq = more ? n1 : q;
        c = c > g2 ? c : g2; p = apart ? wp : lo; q = apart ? wq : hi;
    };
    if (two) one(g1, k1, t1, d1, d2);
    one(g0, k0, t0, 0, two ? d1 : d2);
    const bool in = p <= c, up = in & (q > c);   // a band that has come down to the ground's shadow is part of it
    S = up ? q : c; B0 = in ? kSunNone0 : p; B1 = in ? kSunNone1 : q;
}
inline void sun_step_plain(const int16_t* g, const int16_t* k, const int16_t* t, int dj, int16_t d1, int16_t d2, int M, int16_t* s, int16_t* b0, int16_t* b1) {
    for (int j = 0; j < M; ++j) sun_cell(s[j], b0[j], b1[j], g[j], k[j], t[j], g[j + dj], k[j + dj], t[j + dj], dj != 0, d1, d2);
}
// The columns of one row as the sun sees them: three planes of 256 bytes (the ground's top, the band's underside and its top of each column), read from column `first` on
// and round at 256; for j in [0, M) (M at most 256): g[j] = ground << 8, k[j] = underside << 8 and t[j] = top << 8 (all as the 16-bit numbers they wrap to), the band being
// none (kSunNone0, kSunNone1) where its top is 0 or `bands` is false.
inline void sun_gather_plain(const uint8_t* gp, const uint8_t* kp, const uint8_t* tp, int first, int M, bool bands, int16_t* g, int16_t* k, int16_t* t) {
    for (int j = 0; j < M; ++j) {
        const int c = (j + first) & 255;
        const bool no = tp[c] == 0 || !bands;
        g[j] = int16_t(gp[c] << 8); k[j] = no ? kSunNone0 : int16_t(kp[c] << 8); t[j] = no ? kSunNone1 : int16_t(tp[c] << 8);
    }
}
// n words of a row of the map: shadow top (1/64 block, at most 4095) in bits 20..31, the band's underside and top (1/16 block, 0 to 1023) in bits 10..19 and 0..9.
// s must not be negative (it never is: the step keeps it at 0 or more).
inline void sun_pack_plain(const int16_t* s, const int16_t* b0, const int16_t* b1, int n, uint32_t* out) {
    for (int j = 0; j < n; ++j) {
        const int a = s[j] >> 2, p = b0[j] >> 4, q = b1[j] >> 4;
        const uint32_t a1 = uint32_t(a > 4095 ? 4095 : a), q1 = uint32_t(q < 0 ? 0 : q > 1023 ? 1023 : q), p1 = uint32_t(p < 0 ? 0 : p > 1023 ? 1023 : p);
        out[j] = (a1 << 20) | (p1 << 10) | q1;
    }
}

// ---- the planes a picture sends to the graphics chip (console/display/shader_gl.cpp, send_planes) -------------------------------------
// One word a pixel: bits 0..7 the picture (fb < 16: the colour, and in bits 4..7 one more than the shader call a sprite waits on, hu - 16, when hu is 16 or more; fb >= 16: fb + 128),
// bits 8..15 the light plane (0 where a call draws), bits 16..31 the sprite's distance (0 where none waits): what is never read must not make a row look changed.
// lp may be null, hu and dz together too (their bits are 0). Returns whether any word differs from what `out` held.
inline bool plane_words_plain(const uint8_t* fb, const uint8_t* lp, const uint8_t* hu, const uint16_t* dz, int n, uint32_t* out) {
    uint32_t diff = 0;
    for (int i = 0; i < n; ++i) {
        const uint32_t f = fb[i], h = hu ? hu[i] : 0;
        uint32_t w = (f + 128) & 255;
        if (f < 16) {
            w = f | (lp ? uint32_t(lp[i]) << 8 : 0);
            if (h >= 16) w |= (((h - 15) << 4) & 255) | uint32_t(dz[i]) << 16;
        }
        diff |= w ^ out[i];
        out[i] = w;
    }
    return diff != 0;
}

#ifdef KERN_NEON
inline int spr_row_neon(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) {
    int count = 0, i = 0;
    const uint8x16_t tab = vld1q_u8(pal), k255 = vdupq_n_u8(255), m15 = vdupq_n_u8(15), lv = vdupq_n_u8(level);
    for (; i + 16 <= n; i += 16) {
        uint8x16_t v;
        if (!rev) {
            v = vld1q_u8(src + i);
        } else {
            v = vld1q_u8(src - i - 15);                       // src[-i-15] .. src[-i], then the 16 bytes turned round
            v = vextq_u8(vrev64q_u8(v), vrev64q_u8(v), 8);
        }
        const uint8x16_t solid = vmvnq_u8(vceqq_u8(v, k255));
        const uint8x16_t col = vqtbl1q_u8(tab, vandq_u8(v, m15));
        vst1q_u8(fb + i, vbslq_u8(solid, col, vld1q_u8(fb + i)));
        if (lp) vst1q_u8(lp + i, vbslq_u8(solid, lv, vld1q_u8(lp + i)));
        count += vaddvq_u8(vshrq_n_u8(solid, 7));
    }
    if (i + 8 <= n) {
        const uint8x8_t v = rev ? vrev64_u8(vld1_u8(src - i - 7)) : vld1_u8(src + i);
        const uint8x8_t solid = vmvn_u8(vceq_u8(v, vdup_n_u8(255)));
        const uint8x8_t col = vqtbl1_u8(tab, vand_u8(v, vdup_n_u8(15)));
        vst1_u8(fb + i, vbsl_u8(solid, col, vld1_u8(fb + i)));
        if (lp) vst1_u8(lp + i, vbsl_u8(solid, vdup_n_u8(level), vld1_u8(lp + i)));
        count += vaddv_u8(vshr_n_u8(solid, 7));
        i += 8;
    }
    for (; i < n; ++i) {
        const uint8_t v = rev ? src[-i] : src[i];
        if (v == 255) continue;
        ++count;
        fb[i] = pal[v & 15];
        if (lp) lp[i] = level;
    }
    return count;
}

inline int spr_row2_neon(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) {
    int count = 0, i = 0;
    const uint8x16_t tab = vld1q_u8(pal), m15 = vdupq_n_u8(15), lv = vdupq_n_u8(level);
    for (; i + 8 <= n; i += 8) {                              // 8 source pixels make 16 destination pixels
        const uint8x8_t v8 = rev ? vrev64_u8(vld1_u8(src - i - 7)) : vld1_u8(src + i);
        const uint8x8_t solid8 = vmvn_u8(vceq_u8(v8, vdup_n_u8(255)));
        const uint8x8_t col8 = vqtbl1_u8(tab, vand_u8(v8, vget_low_u8(m15)));
        const uint8x16_t solid = vzip1q_u8(vcombine_u8(solid8, solid8), vcombine_u8(solid8, solid8));   // every lane twice
        const uint8x16_t col = vzip1q_u8(vcombine_u8(col8, col8), vcombine_u8(col8, col8));
        vst1q_u8(fb + 2 * i, vbslq_u8(solid, col, vld1q_u8(fb + 2 * i)));
        if (lp) vst1q_u8(lp + 2 * i, vbslq_u8(solid, lv, vld1q_u8(lp + 2 * i)));
        count += vaddv_u8(vshr_n_u8(solid8, 7));
    }
    for (; i < n; ++i) {
        const uint8_t v = rev ? src[-i] : src[i];
        if (v == 255) continue;
        ++count;
        fb[2 * i] = fb[2 * i + 1] = pal[v & 15];
        if (lp) lp[2 * i] = lp[2 * i + 1] = level;
    }
    return count;
}

inline void pal_rgba_neon(const uint8_t* fb, uint32_t* dst, int n, const uint32_t colours[16]) {
    uint8_t plane[4][16];                                     // the 16 colours as four byte planes: one table look-up each, one st4 for 16 pixels
    for (int k = 0; k < 16; ++k) {
        plane[0][k] = uint8_t(colours[k]); plane[1][k] = uint8_t(colours[k] >> 8);
        plane[2][k] = uint8_t(colours[k] >> 16); plane[3][k] = uint8_t(colours[k] >> 24);
    }
    const uint8x16_t t0 = vld1q_u8(plane[0]), t1 = vld1q_u8(plane[1]), t2 = vld1q_u8(plane[2]), t3 = vld1q_u8(plane[3]), m15 = vdupq_n_u8(15);
    int i = 0;
    for (; i + 16 <= n; i += 16) {
        const uint8x16_t ix = vandq_u8(vld1q_u8(fb + i), m15);
        uint8x16x4_t o;
        o.val[0] = vqtbl1q_u8(t0, ix); o.val[1] = vqtbl1q_u8(t1, ix); o.val[2] = vqtbl1q_u8(t2, ix); o.val[3] = vqtbl1q_u8(t3, ix);
        // st4 writes byte 0 of every pixel first: that is the little-endian layout of a uint32_t, as the plain twin stores
        vst4q_u8(reinterpret_cast<uint8_t*>(dst + i), o);
    }
    for (; i < n; ++i) dst[i] = colours[fb[i] & 15];
}

// 16 pixels at a time when all 16 plane bytes are the same level (a smooth light field: most of a picture); otherwise the plain loop.
inline void pal_rgba_plane_neon(const uint8_t* fb, const uint8_t* plane, uint32_t* dst, int n, int shown, const uint32_t rows[101][16]) {
    int i = 0;
    const uint8x16_t m15 = vdupq_n_u8(15);
    for (; i + 16 <= n; i += 16) {
        const uint8x16_t p = vld1q_u8(plane + i);
        const uint8_t p0 = plane[i];
        if (vminvq_u8(p) == p0 && vmaxvq_u8(p) == p0) {
            const uint32_t* row = rows[p0 <= 100 ? p0 : shown];
            const uint8x16_t ix = vandq_u8(vld1q_u8(fb + i), m15);
            const uint8x16x4_t t = vld4q_u8(reinterpret_cast<const uint8_t*>(row));   // the four byte planes of the 16 colours
            uint8x16x4_t o;
            o.val[0] = vqtbl1q_u8(t.val[0], ix); o.val[1] = vqtbl1q_u8(t.val[1], ix);
            o.val[2] = vqtbl1q_u8(t.val[2], ix); o.val[3] = vqtbl1q_u8(t.val[3], ix);
            vst4q_u8(reinterpret_cast<uint8_t*>(dst + i), o);
        } else {
            pal_rgba_plane_plain(fb + i, plane + i, dst + i, 16, shown, rows);
        }
    }
    pal_rgba_plane_plain(fb + i, plane + i, dst + i, n - i, shown, rows);
}

// eight lanes at a time on whole blocks, the tail through the same cell as the twin; the loads and stores are those of the twin (no access outside [0, M) of s, b0, b1)
inline void sun_step_neon(const int16_t* g, const int16_t* k, const int16_t* t, int dj, int16_t d1, int16_t d2, int M, int16_t* s, int16_t* b0, int16_t* b1) {
    const int16x8_t zero = vdupq_n_s16(0), none0 = vdupq_n_s16(kSunNone0), none1 = vdupq_n_s16(kSunNone1), vd2 = vdupq_n_s16(d2), vd1 = vdupq_n_s16(d1);
    int j = 0;
    for (; j + 8 <= M; j += 8) {
        int16x8_t c = vsubq_s16(vld1q_s16(s + j), vd2), q = vsubq_s16(vld1q_s16(b1 + j), vd2), p = vsubq_s16(vld1q_s16(b0 + j), vd2);
        const uint16x8_t no = vcleq_s16(q, zero);
        c = vmaxq_s16(c, zero); p = vbslq_s16(no, none0, p); q = vbslq_s16(no, none1, q);
        auto one = [&](int16x8_t G1, int16x8_t K1, int16x8_t T1, int16x8_t up, int16x8_t low) {
            const int16x8_t g2 = vsubq_s16(G1, up), n0 = vsubq_s16(K1, low), n1 = vsubq_s16(T1, up);
            const uint16x8_t apart = vorrq_u16(vcgtq_s16(n0, q), vcltq_s16(n1, p)), more = vcgtq_s16(vsubq_s16(n1, n0), vsubq_s16(q, p));
            const int16x8_t lo = vminq_s16(p, n0), hi = vmaxq_s16(q, n1), wp = vbslq_s16(more, n0, p), wq = vbslq_s16(more, n1, q);
            c = vmaxq_s16(c, g2); p = vbslq_s16(apart, wp, lo); q = vbslq_s16(apart, wq, hi);
        };
        if (dj != 0) one(vld1q_s16(g + j + dj), vld1q_s16(k + j + dj), vld1q_s16(t + j + dj), vd1, vd2);
        one(vld1q_s16(g + j), vld1q_s16(k + j), vld1q_s16(t + j), zero, dj != 0 ? vd1 : vd2);
        const uint16x8_t in = vcleq_s16(p, c);
        vst1q_s16(s + j, vbslq_s16(in, vmaxq_s16(q, c), c));   // (in and q > c) ? q : c
        vst1q_s16(b0 + j, vbslq_s16(in, none0, p)); vst1q_s16(b1 + j, vbslq_s16(in, none1, q));
    }
    for (; j < M; ++j) sun_cell(s[j], b0[j], b1[j], g[j], k[j], t[j], g[j + dj], k[j + dj], t[j + dj], dj != 0, d1, d2);
}
inline void sun_gather_neon(const uint8_t* gp, const uint8_t* kp, const uint8_t* tp, int first, int M, bool bands, int16_t* g, int16_t* k, int16_t* t) {
    const int16x8_t none0 = vdupq_n_s16(kSunNone0), none1 = vdupq_n_s16(kSunNone1);
    int j = 0;
    while (j < M) {   // runs that do not wrap round at 256 columns: blocks of 16 (the planes are plain runs of bytes), the rest by the twin
        const int at = (j + first) & 255, run = (M - j < 256 - at) ? M - j : 256 - at;
        int i = 0;
        for (; i + 16 <= run; i += 16) {
            const uint8x16_t a = vld1q_u8(gp + at + i), lo = vld1q_u8(kp + at + i), hi = vld1q_u8(tp + at + i);
            const int8x16_t none = vreinterpretq_s8_u8(bands ? vceqq_u8(hi, vdupq_n_u8(0)) : vdupq_n_u8(255));   // 0xff where there is no band
            const int16x8_t nl = vmovl_s8(vget_low_s8(none)), nh = vmovl_s8(vget_high_s8(none));   // 0xff of a byte becomes 0xffff
            const uint16x8_t ml = vreinterpretq_u16_s16(nl), mh = vreinterpretq_u16_s16(nh);
            int16_t* gd = g + j + i; int16_t* kd = k + j + i; int16_t* td = t + j + i;
            vst1q_s16(gd, vreinterpretq_s16_u16(vshll_n_u8(vget_low_u8(a), 8))); vst1q_s16(gd + 8, vreinterpretq_s16_u16(vshll_n_u8(vget_high_u8(a), 8)));
            vst1q_s16(kd, vbslq_s16(ml, none0, vreinterpretq_s16_u16(vshll_n_u8(vget_low_u8(lo), 8)))); vst1q_s16(kd + 8, vbslq_s16(mh, none0, vreinterpretq_s16_u16(vshll_n_u8(vget_high_u8(lo), 8))));
            vst1q_s16(td, vbslq_s16(ml, none1, vreinterpretq_s16_u16(vshll_n_u8(vget_low_u8(hi), 8)))); vst1q_s16(td + 8, vbslq_s16(mh, none1, vreinterpretq_s16_u16(vshll_n_u8(vget_high_u8(hi), 8))));
        }
        sun_gather_plain(gp, kp, tp, at + i, run - i, bands, g + j + i, k + j + i, t + j + i);
        j += run;
    }
}
inline void sun_pack_neon(const int16_t* s, const int16_t* b0, const int16_t* b1, int n, uint32_t* out) {
    const int16x8_t zero = vdupq_n_s16(0), m1023 = vdupq_n_s16(1023), m4095 = vdupq_n_s16(4095);
    int j = 0;
    for (; j + 8 <= n; j += 8) {
        const int16x8_t a = vminq_s16(vshrq_n_s16(vld1q_s16(s + j), 2), m4095);
        const int16x8_t p = vminq_s16(vmaxq_s16(vshrq_n_s16(vld1q_s16(b0 + j), 4), zero), m1023), q = vminq_s16(vmaxq_s16(vshrq_n_s16(vld1q_s16(b1 + j), 4), zero), m1023);
        const uint16x8_t ua = vreinterpretq_u16_s16(a), up = vreinterpretq_u16_s16(p), uq = vreinterpretq_u16_s16(q);
        // the word is a << 20 | p << 10 | q: its high half is a << 4 | p >> 6, its low half (p << 10) | q (the shift drops the bits of p that went up), stored as pairs
        uint16x8x2_t w;
        w.val[0] = vorrq_u16(vshlq_n_u16(up, 10), uq);
        w.val[1] = vorrq_u16(vshlq_n_u16(ua, 4), vshrq_n_u16(up, 6));
        vst2q_u16(reinterpret_cast<uint16_t*>(out + j), w);   // little-endian: low half first
    }
    sun_pack_plain(s + j, b0 + j, b1 + j, n - j, out + j);
}

inline bool plane_words_neon(const uint8_t* fb, const uint8_t* lp, const uint8_t* hu, const uint16_t* dz, int n, uint32_t* out) {
    const uint8x16_t k16 = vdupq_n_u8(16), k128 = vdupq_n_u8(128), k15 = vdupq_n_u8(15), zero = vdupq_n_u8(0);
    uint32x4_t diff = vdupq_n_u32(0);
    int i = 0;
    for (; i + 16 <= n; i += 16) {
        const uint8x16_t f = vld1q_u8(fb + i), call = vcgeq_u8(f, k16);
        uint8x16_t code = f;
        uint16x8_t d0 = vreinterpretq_u16_u8(zero), d1 = d0;
        if (hu) {
            const uint8x16_t h = vld1q_u8(hu + i), waits = vbicq_u8(vcgeq_u8(h, k16), call);
            code = vorrq_u8(f, vandq_u8(waits, vshlq_n_u8(vsubq_u8(h, k15), 4)));
            d0 = vandq_u16(vld1q_u16(dz + i), vreinterpretq_u16_u8(vzip1q_u8(waits, waits)));
            d1 = vandq_u16(vld1q_u16(dz + i + 8), vreinterpretq_u16_u8(vzip2q_u8(waits, waits)));
        }
        code = vbslq_u8(call, vaddq_u8(f, k128), code);
        const uint8x16_t l = lp ? vbicq_u8(vld1q_u8(lp + i), call) : zero;
        const uint16x8_t a0 = vreinterpretq_u16_u8(vzip1q_u8(code, l)), a1 = vreinterpretq_u16_u8(vzip2q_u8(code, l));
        const uint32x4_t w[4] = {vreinterpretq_u32_u16(vzip1q_u16(a0, d0)), vreinterpretq_u32_u16(vzip2q_u16(a0, d0)), vreinterpretq_u32_u16(vzip1q_u16(a1, d1)), vreinterpretq_u32_u16(vzip2q_u16(a1, d1))};
        for (int k = 0; k < 4; ++k) { diff = vorrq_u32(diff, veorq_u32(w[k], vld1q_u32(out + i + k * 4))); vst1q_u32(out + i + k * 4, w[k]); }
    }
    const bool rest = plane_words_plain(fb + i, lp ? lp + i : nullptr, hu ? hu + i : nullptr, dz ? dz + i : nullptr, n - i, out + i);
    return vmaxvq_u32(diff) != 0 || rest;
}
inline bool plane_words(const uint8_t* fb, const uint8_t* lp, const uint8_t* hu, const uint16_t* dz, int n, uint32_t* out) { return plane_words_neon(fb, lp, hu, dz, n, out); }
inline int spr_row(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) { return spr_row_neon(fb, lp, src, n, rev, pal, level); }
inline int spr_row2(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) { return spr_row2_neon(fb, lp, src, n, rev, pal, level); }
inline void pal_rgba(const uint8_t* fb, uint32_t* dst, int n, const uint32_t colours[16]) { pal_rgba_neon(fb, dst, n, colours); }
inline void pal_rgba_plane(const uint8_t* fb, const uint8_t* plane, uint32_t* dst, int n, int shown, const uint32_t rows[101][16]) { pal_rgba_plane_neon(fb, plane, dst, n, shown, rows); }
inline void sun_step(const int16_t* g, const int16_t* k, const int16_t* t, int dj, int16_t d1, int16_t d2, int M, int16_t* s, int16_t* b0, int16_t* b1) { sun_step_neon(g, k, t, dj, d1, d2, M, s, b0, b1); }
inline void sun_pack(const int16_t* s, const int16_t* b0, const int16_t* b1, int n, uint32_t* out) { sun_pack_neon(s, b0, b1, n, out); }
inline void sun_gather(const uint8_t* gp, const uint8_t* kp, const uint8_t* tp, int first, int M, bool bands, int16_t* g, int16_t* k, int16_t* t) { sun_gather_neon(gp, kp, tp, first, M, bands, g, k, t); }
#else
inline bool plane_words(const uint8_t* fb, const uint8_t* lp, const uint8_t* hu, const uint16_t* dz, int n, uint32_t* out) { return plane_words_plain(fb, lp, hu, dz, n, out); }
inline int spr_row(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) { return spr_row_plain(fb, lp, src, n, rev, pal, level); }
inline int spr_row2(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) { return spr_row2_plain(fb, lp, src, n, rev, pal, level); }
inline void pal_rgba(const uint8_t* fb, uint32_t* dst, int n, const uint32_t colours[16]) { pal_rgba_plain(fb, dst, n, colours); }
inline void pal_rgba_plane(const uint8_t* fb, const uint8_t* plane, uint32_t* dst, int n, int shown, const uint32_t rows[101][16]) { pal_rgba_plane_plain(fb, plane, dst, n, shown, rows); }
inline void sun_step(const int16_t* g, const int16_t* k, const int16_t* t, int dj, int16_t d1, int16_t d2, int M, int16_t* s, int16_t* b0, int16_t* b1) { sun_step_plain(g, k, t, dj, d1, d2, M, s, b0, b1); }
inline void sun_pack(const int16_t* s, const int16_t* b0, const int16_t* b1, int n, uint32_t* out) { sun_pack_plain(s, b0, b1, n, out); }
inline void sun_gather(const uint8_t* gp, const uint8_t* kp, const uint8_t* tp, int first, int M, bool bands, int16_t* g, int16_t* k, int16_t* t) { sun_gather_plain(gp, kp, tp, first, M, bands, g, k, t); }
#endif

}  // namespace kern
