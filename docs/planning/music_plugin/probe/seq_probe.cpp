// probe: console_music.inc, unmodified, once per plugin instance; seek(step) == play-through; note decoration
#include "console_internal.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>
namespace ember::console::seq {
static inline int64_t clampi(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
struct Work { int64_t extra = 0; };
struct SeqDevice { int32_t aq[(kMaxAudioEvents + kMusicEvents) * kAudioFields]; int aq_n = 0; int aq_music = 0; Music mu; };
static thread_local SeqDevice* t_dev = nullptr;
static std::string g_err;
static void log_str(const std::string& s) { g_err = s; }
#define Device SeqDevice
#define g_dev (*t_dev)
#include "console_music.inc"

struct Note { int lane, midi, steps, vel, flags; bool operator==(const Note& o) const { return !std::memcmp(this, &o, sizeof o); } };
// what the plugin needs and a record does not say: which part, the MIDI note, the length in steps
static int decorate(Note* out) {
    Music& m = g_dev.mu; const SecView sv = sec_view(m.t, m.cur_sec);
    const int s = m.last, b = s / 16, st = s % 16, i = s + b; const bool hv = eff_has_vary(m, sv);
    const int c = int(clampi(sv.chords[b] - '0', 0, 6)), md = eff_mode(m, sv.mode);
    const int tm = (sv.key >= 6 ? 48 + sv.key : 60 + sv.key) + m.key_shift, bm = 36 + sv.key + m.key_shift; int n = 0;
    const int ch = active_at(m, sv, 0, i, st, hv), dg = vary_lead_deg(uint8_t(ch));
    if (dg >= 0) out[n++] = Note{0, tm + mdeg(md, dg), active_run(m, sv, 0, i, st, hv), sv.lv, 0};
    const int bi = vary_bass_idx(uint8_t(active_at(m, sv, 1, i, st, hv))); static const int off[4] = {0, 2, 4, 7};
    if (bi >= 0) out[n++] = Note{1, bm + mdeg(md, c + off[bi]), active_run(m, sv, 1, i, st, hv), 10, 0};
    if (m.ar > 0) out[n++] = Note{2, tm + mdeg(md, c), 0, 4, m.ar};
    const int dr = active_at(m, sv, 3, i, st, hv) - '0';
    if (dr > 0 && dr < 8) for (int k = 0; k < 3; ++k) if (dr & (1 << k)) out[n++] = Note{3, k, 0, 0, 0};
    return n;
}
struct StepOut { int n = 0; int32_t rec[8 * 5] = {}; int nn = 0; Note notes[8] = {}; int ar = 0, a0 = 0, a1 = 0, a2 = 0;
    bool operator==(const StepOut& o) const { return n == o.n && !std::memcmp(rec, o.rec, sizeof rec) && ar == o.ar && (ar == 0 || (a0 == o.a0 && a1 == o.a1 && a2 == o.a2)); } };
static void run_step(StepOut& o) { SeqDevice& d = *t_dev; d.aq_n = 0; mu_step(); o = StepOut{}; o.n = d.aq_n; std::memcpy(o.rec, d.aq, size_t(d.aq_n) * 20); o.nn = decorate(o.notes);
    o.ar = d.mu.ar; o.a0 = d.mu.a0; o.a1 = d.mu.a1; o.a2 = d.mu.a2; }
static void start(const Tune& t) { Music& m = t_dev->mu; m = Music{}; m.t = t; mu_reset_dyn(m); if (t.order_n > 0) m.cur_sec = t.order[0].sec; m.on = true; }
static void seek(const Tune& t, int64_t step, int preroll) {
    start(t); Music& m = t_dev->mu; const int64_t B = step / 16, P = std::max<int64_t>(0, B - preroll);
    int64_t cyc = 0; for (int k = 0; k < t.order_n; ++k) cyc += t.order[k].bars ? t.order[k].bars : sec_view(t, t.order[k].sec).bars;
    int64_t b0 = 0; if (cyc > 0) b0 = P / cyc * cyc;       // whole passes of the order leave its state as at bar 0 of a pass
    for (int64_t b = b0; b < P; ++b) {
        if (t.order_n > 0) { const OrderEntry& oe = t.order[m.order_idx]; const int tgt = oe.bars ? oe.bars : sec_view(t, m.cur_sec).bars;
            if (m.sec_bars_done >= tgt) { m.order_idx = (m.order_idx + 1) % t.order_n; m.cur_sec = t.order[m.order_idx].sec; m.sec_bars_done = 0; } }
        ++m.sec_bars_done;
        if (t.order_n == 0) break;
    }
    if (t.order_n == 0) m.s = int(P % sec_view(t, 0).bars) * 16;
    else if (P > 0) { const OrderEntry& oe = t.order[m.order_idx]; const int nb = sec_view(t, m.cur_sec).bars; const int done = m.sec_bars_done; (void)oe; m.s = (done % nb) * 16; if (b0 == P) { /* a pass just ended */ m.order_idx = t.order_n - 1; m.cur_sec = t.order[m.order_idx].sec; const int g = t.order[m.order_idx].bars ? t.order[m.order_idx].bars : sec_view(t, m.cur_sec).bars; m.sec_bars_done = g; m.s = 0; } }
    if (P > 0) m.last = 0;
    m.bar_count = uint32_t(P);
    for (int64_t k = P * 16; k < step; ++k) { t_dev->aq_n = 0; mu_step(); }
}
}
using namespace ember::console; using namespace ember::console::seq;
int main(int argc, char** argv) {
    SeqDevice dev; t_dev = &dev; int bad = 0; std::mt19937 rng(1);
    long total_notes = 0; long decbad = 0; double worst_us = 0;
    long fails[4] = {0, 0, 0, 0}, tries = 0; const int pre[4] = {8, 1, 0, 16};
    for (int a = 1; a < argc; ++a) {
        std::ifstream f(argv[a], std::ios::binary); std::stringstream ss; ss << f.rdbuf(); std::string s = ss.str();
        Tune t; std::string err; if (!parse_tune(reinterpret_cast<const uint8_t*>(s.data()), int64_t(s.size()), t, err)) { std::printf("%s: %s\n", argv[a], err.c_str()); ++bad; continue; }
        start(t); uint32_t h = 2166136261u; char b[96];
        for (int k = 1; k <= 3600; ++k) { dev.aq_n = 0; seq::device_music_tick(); for (int e = 0; e < dev.aq_n; ++e) { const int32_t* r = dev.aq + e * 5; int n = std::snprintf(b, sizeof b, "%d,%d,%d,%d,%d,%d\n", k, r[0], r[1], r[2], r[3], r[4]); for (int q = 0; q < n; ++q) { h ^= uint8_t(b[q]); h *= 16777619u; } } }
        const char* base = std::strrchr(argv[a], '/'); std::printf("%-34s %08x sections %d order %d vary %d\n", base ? base + 1 : argv[a], h, t.alt_n, t.order_n, int(t.has_vary));
        const int N = 16 * 1200; std::vector<StepOut> ref(N); start(t); for (int k = 0; k < N; ++k) { run_step(ref[k]); total_notes += ref[k].nn; if (ref[k].nn != ref[k].n) ++decbad;
            else for (int e = 0; e < ref[k].n; ++e) if (ref[k].notes[e].lane < 3 && mhz(ref[k].notes[e].midi) != ref[k].rec[e * 5 + 2]) ++decbad; }
        for (int q = 0; q < 300; ++q) { const int n = int(rng() % (N - 80)); ++tries;
            for (int v = 0; v < 4; ++v) { auto t0 = std::chrono::steady_clock::now(); seek(t, n, pre[v]); double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count(); if (v == 0) worst_us = std::max(worst_us, us);
                bool ok = true; for (int k = 0; k < 64 && ok; ++k) { StepOut o; run_step(o); if (!(o == ref[n + k])) ok = false; } if (!ok) ++fails[v]; } }
    }
    std::printf("parse failures %d, notes %ld, decoration mismatches %ld\nseeks %ld: failures with preroll 8 bars %ld, 1 bar %ld, 0 bars %ld, 16 bars %ld; worst seek %.0f us\nsizeof Tune %zu Music %zu\n", bad, total_notes, decbad, tries, fails[0], fails[1], fails[2], fails[3], worst_us, sizeof(Tune), sizeof(Music));
}
