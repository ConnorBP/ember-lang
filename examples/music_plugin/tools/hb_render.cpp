// hb_render <out dir> [count]: generates tunes over the four moods and renders each one offline with the plugin's own engine
// to a 16-bit stereo WAV, with the same tune as a .mid file and as text. (The WAVs are turned into OGG by the caller.)
#include "hb_engine.hpp"
#include "make.hpp"
#include "midi_file.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

using namespace hb;

static void wav(const std::string& path, const std::vector<float>& l, const std::vector<float>& r, int rate) {
    std::ofstream f(path, std::ios::binary);
    const std::uint32_t n = std::uint32_t(l.size()), bytes = n * 4;
    auto w32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) f.put(char(v >> (8 * i))); };
    auto w16 = [&](std::uint16_t v) { f.put(char(v)); f.put(char(v >> 8)); };
    f.write("RIFF", 4); w32(36 + bytes); f.write("WAVEfmt ", 8); w32(16); w16(1); w16(2); w32(std::uint32_t(rate)); w32(std::uint32_t(rate) * 4); w16(4); w16(16);
    f.write("data", 4); w32(bytes);
    for (std::size_t i = 0; i < l.size(); ++i) {
        for (float x : {l[i], r[i]}) { const int v = int(std::lround(std::max(-1.0f, std::min(1.0f, x)) * 32767.0f)); w16(std::uint16_t(std::int16_t(v))); }
    }
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: hb_render <out dir> [count]\n"); return 2; }
    const std::string dir = argv[1];
    const int count = argc > 2 ? std::atoi(argv[2]) : 12;
    const int rate = 48000;
    Maker mk;
    if (!mk.ok()) { std::fprintf(stderr, "generator did not start\n"); return 1; }
    static const int keys[12] = {5, 0, 9, 2, 7, 4, 10, 3, 8, 1, 6, 11};
    static const int modes[12] = {6, 0, 5, 1, 6, 3, 5, 4, 0, 6, 1, 5};
    static const int bars[12] = {4, 4, 8, 4, 4, 8, 4, 4, 8, 4, 8, 4};
    static const int tps[12] = {10, 7, 8, 12, 9, 6, 11, 7, 6, 10, 8, 9};
    for (int i = 0; i < count; ++i) {
        Recipe r;
        r.mood = i % 4; r.key = keys[i % 12]; r.mode = modes[i % 12]; r.bars = bars[i % 12]; r.tps = tps[i % 12];
        r.seed = 1000 + 7919 * (i + 1); r.slides = i % 3; r.vary = (i % 2) == 1; r.drums = true; r.arp = true;
        std::snprintf(r.name, sizeof r.name, "%s%02d", kMoodNames[r.mood], i + 1);
        Rows w;
        if (!mk.makeTune(r, Rows{}, w)) { std::fprintf(stderr, "make failed for %d\n", i); return 1; }
        Rows s = w; applySlides(r, s);
        const std::string text = printTune(r, s);
        TuneBox tb; std::string err;
        if (!parseTune(text.data(), int(text.size()), tb, err)) { std::fprintf(stderr, "tune %d does not parse: %s\n", i, err.c_str()); return 1; }
        TuneInfo ti; tuneInfo(tb, ti);
        const std::string base = dir + "/" + r.name;
        { std::ofstream f(base + ".tune"); f << text; }
        MidiOpts mo; mo.tempo = 900.0 / ti.tps; mo.bars = 0; mo.title = r.name;
        const auto mid = makeMidiFile(tb, mo);
        { std::ofstream f(base + ".mid", std::ios::binary); f.write(reinterpret_cast<const char*>(mid.data()), std::streamsize(mid.size())); }
        // two passes of the tune, then a tail for the compressor's and the notes' release
        const double tempo = 900.0 / ti.tps;
        const double stepSec = 15.0 / tempo;
        const int total = int((double(ti.passBars) * 16.0 * 2.0 * stepSec + 2.0) * rate);
        Engine e;
        e.setNormalized(paramIndex(kLimOn), params()[paramIndex(kLimOn)].toNorm(1));
        e.activate(rate);
        e.setTune(tb, true);
        std::vector<float> L(std::size_t(total), 0.f), R(std::size_t(total), 0.f);
        int pos = 0; double ppq = 0;
        while (pos < total) {
            const int n = std::min(512, total - pos);
            Block b; b.frames = n;
            b.transport.valid = b.transport.playing = b.transport.positionValid = b.transport.tempoValid = true;
            b.transport.tempo = tempo; b.transport.ppq = ppq;
            b.out[0][0] = L.data() + pos; b.out[0][1] = R.data() + pos;
            e.process(b);
            ppq += double(n) * tempo / (60.0 * rate);
            pos += n;
        }
        const int lat = e.latency();
        std::vector<float> L2(L.begin() + lat, L.end()), R2(R.begin() + lat, R.end());
        // a short fade at the very end
        const int fade = rate / 2;
        for (int k = 0; k < fade && k < int(L2.size()); ++k) { const float g = float(k) / float(fade); L2[L2.size() - 1 - std::size_t(k)] *= g; R2[R2.size() - 1 - std::size_t(k)] *= g; }
        wav(base + ".wav", L2, R2, rate);
        double pk = 0; for (float x : L2) pk = std::max(pk, double(std::fabs(x)));
        std::printf("%s: mood %s key %s mode %s bars %d tps %d, %.1f s, peak %.3f, midi %zu bytes\n", r.name, kMoodNames[r.mood], kKeyNames[r.key], kModeWords[r.mode], r.bars, ti.tps, double(L2.size()) / rate, pk, mid.size());
    }
    return 0;
}
