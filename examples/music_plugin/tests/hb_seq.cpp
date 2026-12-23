// hb_seq_equal and hb_seek (plan_MUSIC_PLUGIN section 11)
//   hb_seq_equal: the shim's streams hash to every pinned value of console/tests/music/pinned.txt
//   hb_seek:      a jump to step n equals a play-through, for the pinned tunes and the cart tunes; a jump with no
//                 run-up must fail somewhere (the control)
#include "corpus.hpp"
#include "seq.hpp"

#include <cstdio>
#include <cstring>
#include <map>
#include <random>

using namespace hb;

static int g_fail = 0;
static void check(bool ok, const std::string& n, const std::string& why = "") { std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", n.c_str(), why.empty() ? "" : ": ", why.c_str()); if (!ok) ++g_fail; }

static bool recEq(const Rec& a, const Rec& b) {
    return a.part == b.part && a.sub == b.sub && a.wave == b.wave && a.f0 == b.f0 && a.f1 == b.f1 && a.ms == b.ms && a.vol == b.vol && a.midi == b.midi && a.steps == b.steps;
}

// all records of one step including the arpeggio ticks, flattened
static void runStep(Seq& s, std::vector<Rec>& out) {
    out.clear();
    Rec r[12];
    int n = s.step(r);
    for (int i = 0; i < n; ++i) out.push_back(r[i]);
    const int T = s.ticks();
    for (int j = 1; j < T; ++j) { n = s.tick(r); for (int i = 0; i < n; ++i) out.push_back(r[i]); }
}

static std::uint32_t fnvOf(const TuneBox& tb, int ticks, bool tweak) {
    Seq s; s.load(tb);
    std::uint32_t h = 2166136261u; char b[96];
    int k = 0, j = 0, T = 0;   // tick k of the console's own counter
    for (k = 1; k <= ticks; ++k) {
        Rec r[12]; int n;
        if (j == 0) { n = s.step(r); T = s.ticks(); } else n = s.tick(r);
        j = (j + 1) % (T > 0 ? T : 1);
        for (int e = 0; e < n; ++e) {
            if (r[e].part == kChords) continue;
            const int ms = r[e].ms + (tweak && k == 7 ? 1 : 0);
            const int len = std::snprintf(b, sizeof b, "%d,%d,%d,%d,%d,%d\n", k, r[e].wave, r[e].f0, r[e].f1, ms, r[e].vol);
            for (int q = 0; q < len; ++q) { h ^= std::uint8_t(b[q]); h *= 16777619u; }
        }
    }
    return h;
}

int main(int argc, char** argv) {
    const std::string root = argc > 1 ? argv[1] : ".";
    // ---- hb_seq_equal
    std::map<std::string, std::uint32_t> pinned;
    {
        std::ifstream f(root + "/console/tests/music/pinned.txt"); std::string line;
        while (std::getline(f, line)) { if (line.empty() || line[0] == '#') continue; char n[64]; unsigned h; if (std::sscanf(line.c_str(), "%63s %x", n, &h) == 2) pinned[n] = h; }
    }
    const auto tunes = hbtest::pinnedTunes(root);
    int matched = 0;
    for (const auto& t : tunes) {
        auto it = pinned.find(t.name);
        if (it == pinned.end()) continue;
        TuneBox tb; std::string err;
        if (!parseTune(t.text.data(), int(t.text.size()), tb, err)) { check(false, "hb_seq_equal " + t.name, "parse: " + err); continue; }
        const std::uint32_t h = fnvOf(tb, 3600, false);
        char w[64]; std::snprintf(w, sizeof w, "%08x, pinned %08x", h, it->second);
        check(h == it->second, "hb_seq_equal " + t.name, w);
        ++matched;
    }
    check(matched == 22, "hb_seq_equal: all 22 pinned streams checked", std::to_string(matched));
    {   // control: one tick more in a step must change a hash
        TuneBox tb; std::string err; parseTune(tunes[0].text.data(), int(tunes[0].text.size()), tb, err);
        check(fnvOf(tb, 3600, false) != fnvOf(tb, 3600, true), "hb_seq_equal control: a changed record changes the hash");
    }
    // ---- hb_seek
    std::vector<hbtest::NamedTune> all = tunes;
    for (auto& c : hbtest::cartTunes(root)) all.push_back(c);
    std::mt19937 rng(7);
    long jumps = 0, bad = 0, ctlBad = 0, ctlJumps = 0; int used = 0, withSections = 0, withVary = 0;
    for (const auto& t : all) {
        TuneBox tb; std::string err;
        if (!parseTune(t.text.data(), int(t.text.size()), tb, err)) continue;
        TuneInfo ti; tuneInfo(tb, ti);
        ++used; if (ti.sections > 1) ++withSections; if (ti.vary) ++withVary;
        const int N = 16 * 400;
        std::vector<std::vector<Rec>> ref(N);
        { Seq s; s.load(tb); for (int k = 0; k < N; ++k) runStep(s, ref[std::size_t(k)]); }
        Seq s;
        for (int q = 0; q < 40; ++q) {
            const int n = int(rng() % (N - 80));
            for (int ctl = 0; ctl < 2; ++ctl) {
                s.load(tb); s.seek(n, ctl ? 0 : 8);
                bool ok = true;
                std::vector<Rec> got;
                for (int k = 0; k < 64 && ok; ++k) {
                    runStep(s, got);
                    const auto& want = ref[std::size_t(n + k)];
                    if (got.size() != want.size()) ok = false;
                    else for (std::size_t i = 0; i < got.size(); ++i) if (!recEq(got[i], want[i])) { ok = false; break; }
                }
                if (ctl) { ++ctlJumps; if (!ok) ++ctlBad; } else { ++jumps; if (!ok) { ++bad; if (bad < 4) std::printf("  jump to %d differs in %s\n", n, t.name.c_str()); } }
            }
        }
    }
    char w[160];
    std::snprintf(w, sizeof w, "%ld jumps in %d tunes (%d with sections, %d with vary), %ld differ", jumps, used, withSections, withVary, bad);
    check(bad == 0 && used > 30, "hb_seek: a jump equals a play-through", w);
    std::snprintf(w, sizeof w, "%ld of %ld jumps without a run-up differ", ctlBad, ctlJumps);
    check(ctlBad > 0, "hb_seek control: with no run-up some jumps fail", w);
    std::printf("%s\n", g_fail ? "FAILED" : "all passed");
    return g_fail ? 1 : 0;
}
