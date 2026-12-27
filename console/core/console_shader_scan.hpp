// The pixel scans of shade_compact, eight bytes at a time (kept in a header so a test can run them against the plain loops).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "console_shader.hpp"
#include "ember_console.hpp"

namespace ember::console {
namespace scan {
// shade_compact walks the 23,040 pixels eight bytes at a time: a word whose bytes are all plain colours (no high nibble) holds
// no shader pixel and is skipped; so is a word that repeats the uniform word handled just before
inline constexpr uint64_t kHighNibbles = 0xf0f0f0f0f0f0f0f0ull, kOnes = 0x0101010101010101ull;
static_assert(kFbBytes % 8 == 0, "the compact scan reads words");

inline uint64_t load64(const uint8_t* p) {
    uint64_t w;
    std::memcpy(&w, p, sizeof w);
    return w;
}

// marks the calls (numbers below `lim`) that pixels of `px` show; done as soon as every one of them is marked (a game that draws its land with one call is done at the first pixel of it)
inline void mark_live(const uint8_t* px, size_t lim, char* live) {
    size_t left = 0;
    for (size_t j = 0; j < lim; ++j) left += live[j] == 0;
    if (left == 0) return;
    uint64_t last = 0;   // the uniform word seen last (0 is skipped by the nibble test anyway)
    for (int i = 0; i < kFbBytes; i += 8) {
        const uint64_t w = load64(px + i);
        if ((w & kHighNibbles) == 0 || w == last) continue;
        for (int k = 0; k < 8; ++k) {
            const int v = px[i + k];
            if (v >= kHoleBase && size_t(v - kHoleBase) < lim && !live[v - kHoleBase]) {
                live[v - kHoleBase] = 1;
                if (--left == 0) return;
            }
        }
        if (w == (w & 0xffull) * kOnes) last = w;
    }
}

inline void remap_px(uint8_t* px, const int* remap) {
    uint64_t last = 0, last_to = 0;
    for (int i = 0; i < kFbBytes; i += 8) {
        const uint64_t w = load64(px + i);
        if ((w & kHighNibbles) == 0) continue;
        if (w == last) {
            std::memcpy(px + i, &last_to, sizeof last_to);
            continue;
        }
        for (int k = 0; k < 8; ++k)
            if (px[i + k] >= kHoleBase) px[i + k] = uint8_t(remap[px[i + k]]);
        if (w == (w & 0xffull) * kOnes) {
            last = w;
            last_to = load64(px + i);
        }
    }
}

}  // namespace scan
}  // namespace ember::console
