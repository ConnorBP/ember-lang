// console/display/plane_words.hpp: the words of the one texture in which a picture's planes go to the graphics chip (ShaderGl::send_planes). A plain C++ routine and, on
// AArch64, a NEON one under the rules of console/kern/kern.hpp; console/tests/kern_test.cpp compares them. (Not in kern.hpp: the web's modules are made from that one and do not need this.)
#pragma once
#include <cstdint>

#include "../kern/kern.hpp"

namespace ember::display {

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
#else
inline bool plane_words(const uint8_t* fb, const uint8_t* lp, const uint8_t* hu, const uint16_t* dz, int n, uint32_t* out) { return plane_words_plain(fb, lp, hu, dz, n, out); }
#endif

}  // namespace ember::display
