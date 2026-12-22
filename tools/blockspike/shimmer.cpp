// shimmer.cpp <ticks> <cart.ember> ...   SPIKE ONLY. How much a moving picture flickers.
// For every cart: runs it, and over all pairs of ticks counts pixels that change (moved) and pixels that change and change
// straight back (A, B, A over three ticks: flicker). Colour index and light level both count. Prints percent of the screen a tick.
// Also prints how much of the picture each of the 16 colours fills (--colours) and a hash of every frame (parity checks).
// g++ -O2 -std=c++17 -Iconsole/core tools/blockspike/shimmer.cpp build_spike/lib*.a (see TEXTURES_AND_LIGHT.md)
#include "ember_console.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
int main(int argc, char** argv) {
    const int n = std::atoi(argv[1]);
    bool colours = false;
    for (int a = 2; a < argc; ++a) {
        if (!std::strcmp(argv[a], "--colours")) { colours = true; continue; }
        long hist[16] = {};
        uint32_t hash = 2166136261u;
        std::string src;
        FILE* f = std::fopen(argv[a], "rb");
        if (!f) return 2;
        char buf[8192];
        size_t k;
        while ((k = std::fread(buf, 1, sizeof buf, f)) > 0) src.append(buf, k);
        std::fclose(f);
        std::memcpy(ec_src_buffer(int(src.size())), src.data(), src.size());
        if (ec_load(int(src.size()), 1) < 0) { std::printf("%s: load failed\n%s", argv[a], ec_diag_ptr()); return 1; }
        std::vector<std::vector<int>> fr;
        for (int t = 0; t < n; ++t) {
            if (ec_tick(0) != 0) { std::printf("trap\n"); return 1; }
            std::vector<int> v(160 * 72);
            const uint8_t* fb = ec_framebuffer();
            const uint8_t* lp = ec_display()[2] ? ec_light_plane() : nullptr;
            for (int i = 0; i < 160 * 72; ++i) { const int j = (i / 160) * 320 + i % 160; v[size_t(i)] = fb[j] | (lp ? (lp[j] > 100 ? 100 : lp[j]) << 8 : 0); }
            for (int i = 0; i < 160 * 144; ++i) { hash ^= fb[i]; hash *= 16777619u; if (lp) { hash ^= lp[i]; hash *= 16777619u; } ++hist[fb[i] & 15]; }
            fr.push_back(v);
        }
        long moved = 0, flick = 0;
        for (int t = 2; t < n; ++t)
            for (size_t i = 0; i < 160 * 72; ++i) {
                const int A = fr[size_t(t - 2)][i], B = fr[size_t(t - 1)][i], C = fr[size_t(t)][i];
                moved += B != C;
                // a level step of up to 3 in 100 is a gradient sliding past, not flicker
                const bool ab = (A & 15) != (B & 15) || std::abs((A >> 8) - (B >> 8)) > 3;
                flick += ab && (A & 15) == (C & 15) && std::abs((A >> 8) - (C >> 8)) <= 3;
            }
        const double d = double(n - 2) * 160 * 72 / 100;
        const char* s = std::strrchr(argv[a], '/');
        std::printf("%-28s moved %6.2f%%  flicker %5.2f%%  all_frames=%08x\n", s ? s + 1 : argv[a], double(moved) / d, double(flick) / d, hash);
        if (colours) { for (int c = 0; c < 16; ++c) std::printf(" %d:%.2f", c, double(hist[c]) * 100 / (double(n) * 160 * 144)); std::printf("\n"); }
    }
}
