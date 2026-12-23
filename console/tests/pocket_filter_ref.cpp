// pocket_filter_ref: writes the native reference for console/tests/filter_lane_test.cjs (the web worklet against the native lane
// filters). For each filter type 1..8 it filters a fixed 24,000-sample signal in segments, as the scheduler does around note
// starts (events at samples 0, 8000 and 16000; the last is a legato continuation: settings change, the envelope runs on), and
// writes DIR/t<type>.in.f32 and DIR/t<type>.out.f32 plus DIR/ref.json (the quality); the events are fixed in the source
// and again in filter_lane_test.cjs.
//   pocket_filter_ref DIR [quality]
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "pocket_filters.hpp"

using ember::pocket::EmberLaneFilters;

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: pocket_filter_ref DIR [quality]\n"); return 2; }
    const std::string dir = argv[1];
    const int quality = argc > 2 ? std::atoi(argv[2]) : 1;
    const int rate = 48000, N = 24000;
    struct Ev { int at; int32_t row[8]; double note; bool retrig; };
    for (int type = 1; type <= 8; ++type) {
        EmberLaneFilters hook;   // a fresh instance per type: the script's state starts at zero, as in the worklet test
        std::string err;
        hook.init(rate, quality, err);
        if (!hook.wait_ready()) { std::fprintf(stderr, "compile failed: %s\n", hook.errors().c_str()); return 3; }
        const Ev evs[3] = {
            {0, {type, 400, 9, 8, 200, 3, 6, 0}, 110.0, true},
            {8000, {type, 1500, 12, 12, 120, 6, 10, 0}, 220.0, true},
            {16000, {type, 800, 5, 4, 300, 2, 0, 0}, 165.0, false}};
        std::vector<float> in(N), out;
        uint32_t rng = 12345u + uint32_t(type);
        double ph = 0;
        for (int i = 0; i < N; ++i) {
            ph += (i < 8000 ? 110.0 : i < 16000 ? 220.0 : 165.0) / rate;
            ph -= std::floor(ph);
            rng = rng * 1664525u + 1013904223u;
            in[size_t(i)] = float(0.35 * (2.0 * ph - 1.0) + 0.02 * (double(rng >> 8) / 8388608.0 - 1.0));
        }
        out = in;
        for (int e = 0; e < 3; ++e) {
            hook.start(0, evs[e].row, evs[e].note, evs[e].retrig);
            const int a = evs[e].at, b = e < 2 ? evs[e + 1].at : N;
            for (int c = a; c < b; c += 512) hook.process(0, out.data() + c, std::min(512, b - c));
        }
        for (const char* kind : {"in", "out"}) {
            const std::string p = dir + "/t" + std::to_string(type) + "." + kind + ".f32";
            FILE* f = std::fopen(p.c_str(), "wb");
            if (!f) { std::fprintf(stderr, "cannot write %s\n", p.c_str()); return 1; }
            const std::vector<float>& v = kind[0] == 'i' ? in : out;
            std::fwrite(v.data(), 4, v.size(), f);
            std::fclose(f);
        }
    }
    const std::string json = "{\"rate\":48000,\"frames\":24000,\"quality\":" + std::to_string(quality) + "}\n";
    FILE* f = std::fopen((dir + "/ref.json").c_str(), "wb");
    std::fwrite(json.data(), 1, json.size(), f);
    std::fclose(f);
    std::printf("pocket_filter_ref: wrote 8 types, quality %d\n", quality);
    return 0;
}
