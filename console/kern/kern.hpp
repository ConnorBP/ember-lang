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

inline int spr_row(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) { return spr_row_neon(fb, lp, src, n, rev, pal, level); }
inline int spr_row2(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) { return spr_row2_neon(fb, lp, src, n, rev, pal, level); }
inline void pal_rgba(const uint8_t* fb, uint32_t* dst, int n, const uint32_t colours[16]) { pal_rgba_neon(fb, dst, n, colours); }
inline void pal_rgba_plane(const uint8_t* fb, const uint8_t* plane, uint32_t* dst, int n, int shown, const uint32_t rows[101][16]) { pal_rgba_plane_neon(fb, plane, dst, n, shown, rows); }
#else
inline int spr_row(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) { return spr_row_plain(fb, lp, src, n, rev, pal, level); }
inline int spr_row2(uint8_t* fb, uint8_t* lp, const uint8_t* src, int n, bool rev, const uint8_t pal[16], uint8_t level) { return spr_row2_plain(fb, lp, src, n, rev, pal, level); }
inline void pal_rgba(const uint8_t* fb, uint32_t* dst, int n, const uint32_t colours[16]) { pal_rgba_plain(fb, dst, n, colours); }
inline void pal_rgba_plane(const uint8_t* fb, const uint8_t* plane, uint32_t* dst, int n, int shown, const uint32_t rows[101][16]) { pal_rgba_plane_plain(fb, plane, dst, n, shown, rows); }
#endif

}  // namespace kern
