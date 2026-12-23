// hb_gen_equal and hb_make (plan_MUSIC_PLUGIN section 11)
//   hb_gen_equal: the compiled Ember generator equals the pinned goldens (console/tests/music/g01..g16), the six presets, and
//                 3 x N random cases written by the JavaScript (gen_sets.cjs): the committed hash, or the live file given with --expect.
//   hb_make:      locks keep their rows byte for byte; retarget (new seed with locks) and reroll equal the JavaScript's; the text
//                 prints and parses back; slides obey the slide rules.
#include "corpus.hpp"
#include "make.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

using namespace hb;

static int g_fail = 0;
static void check(bool ok, const std::string& n, const std::string& why = "") { std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", n.c_str(), why.empty() ? "" : ": ", why.c_str()); if (!ok) ++g_fail; }

static std::string bars(const std::string& r, int total) { std::string s; for (int i = 0; i < total; ++i) { if (i && i % 16 == 0) s += '|'; s += r[std::size_t(i)]; } return s; }
static std::string line(const char* tag, const Recipe& r, const Rows& w) {
    const int t = r.bars * 16;
    return std::string(tag) + " " + bars(w.lead, t) + " " + bars(w.bass, t) + " " + bars(w.arp, t) + " " + bars(w.drums, t) + " " + w.chords;
}

namespace {
struct Stream {
    std::uint32_t x {12345};
    int r(int n) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return int((x >> 8) % std::uint32_t(n)); }
};
Recipe draw(Stream& s) {
    static const int B[4] = {1, 2, 4, 8};
    Recipe p;
    p.mood = s.r(4); p.mode = s.r(8); p.bars = B[s.r(4)]; p.seed = s.r(1000000);
    for (int i = 0; i < 5; ++i) p.rolls[i] = s.r(1000);
    p.drums = s.r(2) != 0; p.arp = s.r(2) != 0; p.tps = 5 + s.r(12); p.key = 0;
    return p;
}
std::uint64_t fnv(const std::string& s) { std::uint64_t h = 14695981039346656037ULL; for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; } return h; }
}

int main(int argc, char** argv) {
    const std::string root = argc > 1 ? argv[1] : ".";
    std::string expectFile; int N = 20000; bool control = true;
    for (int i = 2; i < argc; ++i) { if (!std::strcmp(argv[i], "--expect") && i + 1 < argc) expectFile = argv[++i]; else if (!std::strcmp(argv[i], "-n") && i + 1 < argc) N = std::atoi(argv[++i]); }
    Maker mk;
    check(mk.ok(), "hb_gen_equal: the generator instance starts");
    if (!mk.ok()) return 1;

    // ---- goldens: g01..g16 and the six presets, printed and compared with the pinned texts
    static const int G[16][8] = {{0,5,6,4,1,10,0,1},{0,0,0,1,42,5,1,1},{0,9,7,8,777,10,1,0},{0,2,3,2,123456,16,0,0},{1,4,2,4,777,7,1,0},{1,9,5,8,31337,7,1,1},{1,1,1,1,9,16,0,1},{1,11,4,2,2024,7,1,0},{2,7,4,4,5,6,1,1},{2,0,0,8,64,6,1,1},{2,6,6,2,999999,5,0,1},{2,3,5,1,0,6,1,0},{3,2,1,4,11,10,1,1},{3,9,5,8,808,10,0,1},{3,8,7,2,3,10,1,0},{3,4,2,1,65535,10,0,0}};
    int goldOk = 0;
    for (int i = 0; i < 16; ++i) {
        Recipe r; r.mood = G[i][0]; r.key = G[i][1]; r.mode = G[i][2]; r.bars = G[i][3]; r.seed = G[i][4]; r.tps = G[i][5]; r.drums = G[i][6]; r.arp = G[i][7];
        char nm[8]; std::snprintf(nm, sizeof nm, "g%02d", i + 1); std::strcpy(r.name, nm);
        Rows w; if (!mk.run(r, Rows{}, true, true, w)) { check(false, std::string("hb_gen_equal ") + nm, "generator failed"); continue; }
        const std::string want = hbtest::readFile(root + "/console/tests/music/" + nm + ".tune"), got = printTune(r, w);
        if (got == want) ++goldOk; else { check(false, std::string("hb_gen_equal ") + nm, "text differs:\n" + got + "---- want\n" + want); }
    }
    check(goldOk == 16, "hb_gen_equal: the 16 golden tunes print as pinned", std::to_string(goldOk) + " of 16");
    static const int P[6][7] = {{5,6,0,10,4,0,1},{2,1,3,10,4,1,1},{7,4,2,6,4,1,1},{4,2,1,7,4,1,0},{9,5,3,9,8,0,1},{0,0,2,7,8,1,1}};
    int presOk = 0;
    for (int i = 0; i < 6; ++i) {
        Recipe r; r.key = P[i][0]; r.mode = P[i][1]; r.mood = P[i][2]; r.tps = P[i][3]; r.bars = P[i][4]; r.drums = P[i][5]; r.arp = P[i][6]; r.seed = 1;
        Rows w; mk.run(r, Rows{}, true, true, w);
        const std::string want = hbtest::readFile(root + "/console/tests/music/preset_" + std::to_string(i + 1) + ".tune");
        if (printTune(r, w) == want) ++presOk; else std::printf("  preset %d differs\n%s---- want\n%s", i + 1, printTune(r, w).c_str(), want.c_str());
    }
    check(presOk == 6, "hb_gen_equal: the six presets print as pinned", std::to_string(presOk) + " of 6");

    // ---- the random families
    std::string all;
    {   // A: generate
        Stream s;
        std::vector<std::string> lines;
        for (int i = 0; i < N; ++i) { Recipe p = draw(s); Rows w; if (!mk.run(p, Rows{}, true, true, w)) { check(false, "hb_gen_equal A", "generator failed"); return 1; } lines.push_back(line("A", p, w)); }
        // B: retarget with locks
        for (int i = 0; i < N; ++i) {
            Recipe p0 = draw(s); Rows prior; mk.run(p0, Rows{}, true, true, prior);
            const int mood2 = s.r(4), seed2 = s.r(1000000); int rolls2[5]; for (int& q : rolls2) q = s.r(1000); const int lk = s.r(32);
            Recipe r = p0; r.mood = mood2; r.seed = seed2; for (int k = 0; k < 5; ++k) r.rolls[k] = rolls2[k];
            r.arp = prior.arp.find_first_of("234") != std::string::npos; r.drums = prior.drums.find_first_of("1234567") != std::string::npos;
            r.locks = (lk & 1 ? 1u << kLead : 0) | (lk & 2 ? 1u << kBass : 0) | (lk & 4 ? 1u << kArp : 0) | (lk & 8 ? 1u << kDrums : 0) | (lk & 16 ? 1u << kChords : 0);
            Rows w; if (!mk.makeTune(r, prior, w)) { check(false, "hb_make B", "failed"); return 1; }
            // the locks hold byte for byte (the voice pass may thin a locked lead or bass? it must not)
            if ((lk & 1) && w.lead != prior.lead) check(false, "hb_make: a locked lead stays", "case " + std::to_string(i));
            if ((lk & 2) && w.bass != prior.bass) check(false, "hb_make: a locked bass stays", "case " + std::to_string(i));
            if ((lk & 4) && w.arp != prior.arp) check(false, "hb_make: a locked arp stays", "case " + std::to_string(i));
            if ((lk & 8) && w.drums != prior.drums) check(false, "hb_make: locked drums stay", "case " + std::to_string(i));
            if ((lk & 16) && w.chords != prior.chords) check(false, "hb_make: locked chords stay", "case " + std::to_string(i));
            lines.push_back(line(("B" + std::to_string(lk)).c_str(), r, w));
        }
        // C: reroll
        for (int i = 0; i < N; ++i) {
            Recipe p0 = draw(s); Rows prior; mk.run(p0, Rows{}, true, true, prior);
            const int lane = s.r(5);       // the JavaScript's lane: 0 lead, 1 bass, 2 arp, 3 drums, 4 chords
            static const int toPart[5] = {kLead, kBass, kArp, kDrums, kChords};
            Recipe r = p0; if (toPart[lane] == kDrums) r.drums = true;
            Rows w; if (!mk.reroll(r, toPart[lane], prior, w)) { check(false, "hb_make C", "failed"); return 1; }
            lines.push_back(line(("C" + std::to_string(lane)).c_str(), p0, w));
        }
        for (const auto& l : lines) { all += l; all += '\n'; }
        char h[32]; std::snprintf(h, sizeof h, "%016llx", (unsigned long long)fnv(all));
        std::string want = hbtest::readFile(root + "/examples/music_plugin/tests/gen_sets.hash");
        while (!want.empty() && (want.back() == '\n' || want.back() == ' ')) want.pop_back();
        if (N == 20000) check(want == h, "hb_gen_equal: 3 x 20,000 random cases (generate, retarget with locks, reroll) equal the committed hash of the JavaScript's", std::string("got ") + h + " want " + want);
        else std::printf("INFO N=%d: hash %s (the committed one is for 20000)\n", N, h);
        if (!expectFile.empty()) {
            std::ifstream f(expectFile); std::string l; long n = 0, bad = 0; std::size_t k = 0;
            while (std::getline(f, l)) { if (k >= lines.size() || lines[k] != l) { if (++bad < 4) std::printf("  differs at %zu\n  js : %s\n  ours: %s\n", k, l.c_str(), k < lines.size() ? lines[k].c_str() : "-"); } ++k; ++n; }
            check(bad == 0 && n == long(lines.size()), "hb_gen_equal: equal to the JavaScript run live", std::to_string(n) + " lines, " + std::to_string(bad) + " differ");
        }
        // control: a different seed must not give the committed hash
        if (control) { std::string alt = all; alt[alt.size() / 2] ^= 1; char h2[32]; std::snprintf(h2, sizeof h2, "%016llx", (unsigned long long)fnv(alt)); check(want != h2, "hb_gen_equal control: one changed character changes the hash"); }
    }
    // ---- hb_make: the text round trip, slides and the controls
    {
        int bad = 0, slid = 0, plain = 0, total = 0;
        Stream s;
        for (int i = 0; i < 2000; ++i) {
            Recipe r = draw(s); r.slides = 1 + (i & 1); r.vary = (i % 3) == 0; r.slideRoll = i; std::strcpy(r.name, "t");
            Rows w; mk.run(r, Rows{}, true, true, w);
            Rows base = w; applySlides(r, w);
            for (std::size_t k = 0; k < w.lead.size(); ++k) if (w.lead[k] == '~') ++slid;
            const std::string text = printTune(r, w);
            TuneBox tb; std::string err;
            if (!parseTune(text.data(), int(text.size()), tb, err)) { if (++bad < 4) std::printf("  rejected: %s\n%s", err.c_str(), text.c_str()); }
            Rows back; if (!rowsFromText(text, back) || back.lead != w.lead || back.bass != w.bass || back.chords != w.chords) ++bad;
            Recipe off = r; off.slides = 0; Rows w2 = base; applySlides(off, w2); plain += w2.lead == base.lead;
            ++total;
        }
        char b[96]; std::snprintf(b, sizeof b, "%d texts with slides parse and read back, %d slides made", total - bad, slid);
        check(bad == 0 && slid > 500, "hb_make: slides and vary lines give texts the console's parser accepts", b);
        check(plain == total, "hb_make: slides off leaves the lead as generated");
        // a lock that is ignored must fail: the control builds with locks cleared and expects a difference somewhere
        Stream s2; int differ = 0;
        for (int i = 0; i < 200; ++i) {
            Recipe p0 = draw(s2); Rows prior; mk.run(p0, Rows{}, true, true, prior);
            Recipe r = p0; r.seed += 17; r.locks = 1u << kLead; Rows kept, loose;
            mk.makeTune(r, prior, kept); r.locks = 0; mk.makeTune(r, prior, loose);
            differ += kept.lead != loose.lead;
        }
        check(differ > 100, "hb_make control: ignoring a lock changes the lead", std::to_string(differ) + " of 200");
    }
    std::printf("%s\n", g_fail ? "FAILED" : "all passed");
    return g_fail ? 1 : 0;
}
