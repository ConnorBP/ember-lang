// console_noise.hpp - noise and hashes that are the same on every chip (docs/planning/plan_GPU_SHADERS.md 10.4).
// Whole numbers decide everything: a 32-bit hash gives the corners, the place between them is cut to 1/4096 and blended in whole numbers, so the
// same x and y give the same bits on a graphics chip, on the processor and in the browser. The GLSL twin of every function is kNoiseGlsl in
// shader_glsl.cpp: keep them equal (shader_noise in the tests pins 4,096 values and draws the same picture on both sides).
#pragma once
#include <cmath>
#include <cstdint>

namespace ember::console::nz {

inline uint32_t hh(int32_t x, int32_t y) {
    uint32_t h = uint32_t(x) * 0x9E3779B1u ^ uint32_t(y) * 0x85EBCA77u;
    h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
    return h ^ (h >> 13);
}
inline uint32_t hh3(int32_t x, int32_t y, int32_t z) {
    uint32_t h = uint32_t(x) * 0x9E3779B1u ^ uint32_t(y) * 0x85EBCA77u ^ uint32_t(z) * 0xC2B2AE3Du;
    h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
    return h ^ (h >> 13);
}
// What a float that is no number (or infinite) becomes is said here: C++ leaves it open, x86-64 and ARM64 give different whole numbers.
inline int32_t fl(float x) {   // floor as a whole number; far past 2^30 it stops (a graphics chip would not know); a NaN is the lowest, as the chip's clamp has it
    const float f = std::floor(x);
    return int32_t(!(f > -1073741824.0f) ? -1073741824.0f : (f > 1073741824.0f ? 1073741824.0f : f));
}
inline int32_t sm(int32_t w) { return ((w * w >> 12) * (12288 - 2 * w)) >> 12; }   // 3t^2 - 2t^3 in 1/4096
inline int32_t lp(int32_t a, int32_t b, int32_t w) { return a + (((b - a) * w) >> 12); }
inline int32_t fx12(float v) {   // the part past the whole number, 0 to 4096 (an infinity and a NaN have none: 0)
    const float p = (v - std::floor(v)) * 4096.0f;
    return p > 0.0f ? int32_t(p) : 0;
}

// value noise, 0 to 1
inline float noise2(float x, float y) {
    const int32_t ix = fl(x), iy = fl(y), wx = sm(fx12(x)), wy = sm(fx12(y));
    return float(lp(lp(int32_t(hh(ix, iy) >> 16), int32_t(hh(ix + 1, iy) >> 16), wx), lp(int32_t(hh(ix, iy + 1) >> 16), int32_t(hh(ix + 1, iy + 1) >> 16), wx), wy)) * (1.0f / 65536.0f);
}
inline int32_t c3(int32_t x, int32_t y, int32_t z) { return int32_t(hh3(x, y, z) >> 16); }
inline float noise3(float x, float y, float z) {
    const int32_t ix = fl(x), iy = fl(y), iz = fl(z), wx = sm(fx12(x)), wy = sm(fx12(y)), wz = sm(fx12(z));
    const int32_t a = lp(lp(c3(ix, iy, iz), c3(ix + 1, iy, iz), wx), lp(c3(ix, iy + 1, iz), c3(ix + 1, iy + 1, iz), wx), wy);
    const int32_t b = lp(lp(c3(ix, iy, iz + 1), c3(ix + 1, iy, iz + 1), wx), lp(c3(ix, iy + 1, iz + 1), c3(ix + 1, iy + 1, iz + 1), wx), wy);
    return float(lp(a, b, wz)) * (1.0f / 65536.0f);
}

// gradient noise: a random slope at each corner (8 in 2D, the 12 of improved Perlin noise in 3D), 0 to 1 with the middle at 0.5
inline int32_t g2(uint32_t h, int32_t dx, int32_t dy) {
    const int32_t k = int32_t((h >> 16) & 7u);
    const int32_t u = k < 6 ? dx : dy, v = k < 4 ? dy : 0;
    return (k & 1 ? -u : u) + (k & 2 ? -v : v);
}
inline int32_t g3(uint32_t h, int32_t dx, int32_t dy, int32_t dz) {
    const int32_t k = int32_t((h >> 16) & 15u);
    const int32_t u = k < 8 ? dx : dy, v = k < 4 ? dy : ((k == 12 || k == 14) ? dx : dz);
    return (k & 1 ? -u : u) + (k & 2 ? -v : v);
}
// the slope sums reach about 0.7 of their 8192 at most: doubled, so that the picture uses the range
inline float pn(int32_t v) { v = v * 2 + 8192; return float(v < 0 ? 0 : (v > 16384 ? 16384 : v)) * (1.0f / 16384.0f); }
inline float perlin2(float x, float y) {
    const int32_t ix = fl(x), iy = fl(y), fx = fx12(x), fy = fx12(y), wx = sm(fx), wy = sm(fy);
    const int32_t a = lp(g2(hh(ix, iy), fx, fy), g2(hh(ix + 1, iy), fx - 4096, fy), wx);
    const int32_t b = lp(g2(hh(ix, iy + 1), fx, fy - 4096), g2(hh(ix + 1, iy + 1), fx - 4096, fy - 4096), wx);
    return pn(lp(a, b, wy));
}
inline float perlin3(float x, float y, float z) {
    const int32_t ix = fl(x), iy = fl(y), iz = fl(z), fx = fx12(x), fy = fx12(y), fz = fx12(z), wx = sm(fx), wy = sm(fy), wz = sm(fz);
    const int32_t a = lp(lp(g3(hh3(ix, iy, iz), fx, fy, fz), g3(hh3(ix + 1, iy, iz), fx - 4096, fy, fz), wx),
                         lp(g3(hh3(ix, iy + 1, iz), fx, fy - 4096, fz), g3(hh3(ix + 1, iy + 1, iz), fx - 4096, fy - 4096, fz), wx), wy);
    const int32_t b = lp(lp(g3(hh3(ix, iy, iz + 1), fx, fy, fz - 4096), g3(hh3(ix + 1, iy, iz + 1), fx - 4096, fy, fz - 4096), wx),
                         lp(g3(hh3(ix, iy + 1, iz + 1), fx, fy - 4096, fz - 4096), g3(hh3(ix + 1, iy + 1, iz + 1), fx - 4096, fy - 4096, fz - 4096), wx), wy);
    return pn(lp(a, b, wz));
}

// n octaves, each twice as fine and half as strong, scaled back to 0 to 1: `which` 0 noise2, 1 noise3, 2 perlin2, 3 perlin3
inline float layers(int32_t n, int which, float x, float y, float z) {
    n = n < 1 ? 1 : (n > 6 ? 6 : n);
    float sum = 0.0f, amp = 1.0f, s = 1.0f;
    for (int32_t k = 0; k < n; ++k) {
        const float v = which == 0 ? noise2(x * s, y * s) : (which == 1 ? noise3(x * s, y * s, z * s) : (which == 2 ? perlin2(x * s, y * s) : perlin3(x * s, y * s, z * s)));
        sum += v * amp;
        amp *= 0.5f;
        s *= 2.0f;
    }
    // the weights add up to 2 - 2^(1-n): its reciprocal is a literal, so the chip and the processor both only multiply (a division need not be rounded the same on every chip)
    static const float inv[7] = {0.0f, 1.0f, 0.666666687f, 0.571428597f, 0.533333361f, 0.516129017f, 0.507936537f};
    return sum * inv[n];
}

// whole places as far out as 32 bits go: value noise on a lattice of 2^size blocks, 0 to 65535, one seed for each land
inline uint32_t mix(uint32_t h) { h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15; return h; }
inline uint32_t sh2(uint32_t s, int32_t x, int32_t z) { return mix(s + uint32_t(x) * 0x9E3779B1u + uint32_t(z) * 0x85EBCA77u); }
inline uint32_t sh3(uint32_t s, int32_t x, int32_t y, int32_t z) { return mix(s + uint32_t(x) * 0x9E3779B1u + uint32_t(z) * 0x85EBCA77u + uint32_t(y) * 0xC2B2AE3Du); }
inline int32_t fade8(int32_t i) { return (i * i * (768 - 2 * i)) >> 16; }                 // 3t^2 - 2t^3 of i/256, 0 to 255
inline int32_t frac8(int32_t v, int32_t s) { const int32_t m = (1 << s) - 1; return s >= 8 ? (v & m) >> (s - 8) : (v & m) << (8 - s); }
inline int32_t l8(int32_t a, int32_t b, int32_t f) { return a + (((b - a) * f) >> 8); }
inline int32_t hills(uint32_t seed, int32_t s, int32_t x, int32_t z) {
    s = s < 0 ? 0 : (s > 16 ? 16 : s);
    const int32_t i = x >> s, k = z >> s, fx = fade8(frac8(x, s)), fz = fade8(frac8(z, s));
    const int32_t a = int32_t(sh2(seed, i, k) & 65535u), b = int32_t(sh2(seed, i + 1, k) & 65535u);
    const int32_t c = int32_t(sh2(seed, i, k + 1) & 65535u), d = int32_t(sh2(seed, i + 1, k + 1) & 65535u);
    return l8(l8(a, b, fx), l8(c, d, fx), fz);
}
inline int32_t hills3(uint32_t seed, int32_t s, int32_t x, int32_t y, int32_t z) {
    s = s < 0 ? 0 : (s > 16 ? 16 : s);
    const int32_t i = x >> s, j = y >> s, k = z >> s, fx = fade8(frac8(x, s)), fy = fade8(frac8(y, s)), fz = fade8(frac8(z, s));
    auto H = [&](int32_t a, int32_t b, int32_t c) { return int32_t(sh3(seed, a, b, c) & 65535u); };
    const int32_t p = l8(l8(H(i, j, k), H(i + 1, j, k), fx), l8(H(i, j, k + 1), H(i + 1, j, k + 1), fx), fz);
    const int32_t q = l8(l8(H(i, j + 1, k), H(i + 1, j + 1, k), fx), l8(H(i, j + 1, k + 1), H(i + 1, j + 1, k + 1), fx), fz);
    return l8(p, q, fy);
}

}  // namespace ember::console::nz
