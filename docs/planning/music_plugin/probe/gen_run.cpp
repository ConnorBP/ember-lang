#include "aot_info.hpp"
#include "ext_audio.hpp"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>
extern const fp::aot::FilterInfo kAot_music_gen;
int main() {
    fp::aot::Instance in(kAot_music_gen); if (!in.ok()) { std::puts("instance failed"); return 1; }
    std::ifstream f("expect.txt"); std::string line; long n = 0, bad = 0, traps = 0, fitted = 0, badhead = 0; std::vector<double> us;
    while (std::getline(f, line)) { std::istringstream s(line); long long b[600] = {0}; for (int i = 0; i < 12; ++i) s >> b[i]; b[12] = 1; std::string r[5], ch; for (auto& q : r) s >> q; s >> ch; fitted += ch == "1";
        auto t0 = std::chrono::steady_clock::now();
        if (!in.process32(*reinterpret_cast<ember::ext_audio::AudioContext*>(b), 0, 2000000000LL)) { ++traps; ++n; continue; }
        us.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count());
        const int base[4] = {16, 144, 272, 400}; bool ok = b[13] == 1; const int bars = int(b[2]);
        for (int l = 0; l < 4; ++l) { std::string o; for (int g = 0; g < bars * 16; ++g) { if (g && g % 16 == 0) o += '|'; o += char(b[base[l] + g]); } if (o != r[l]) ok = false; }
        std::string c; for (int g = 0; g < bars; ++g) c += char('0' + b[528 + g]); if (c != r[4]) ok = false;
        if (!ok) { if (n < 22) ++badhead; if (++bad <= 3) std::printf("differs: %s\n", line.c_str()); } ++n; }
    std::sort(us.begin(), us.end());
    std::printf("%ld tunes, %ld differ (of the 22 golden and preset sets: %ld), traps %ld, the voice pass changed %ld\nus a tune: median %.0f p99 %.0f max %.0f\n", n, bad, badhead, traps, fitted, us[us.size()/2], us[us.size()*99/100], us.back());
}
