#include "make.hpp"

#include "aot_info.hpp"
#include "ext_audio.hpp"

#include <algorithm>
#include <cstring>

extern const fp::aot::FilterInfo kAot_music_gen;

namespace hb {

const char* const kMoodNames[4] = {"calm", "tense", "upbeat", "wistful"};
const char* const kKeyNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
const char* const kModeWords[8] = {"major", "dorian", "phrygian", "lydian", "mixolydian", "minor", "pentatonic", "minor_pentatonic"};
const char* const kWaveWords[4] = {"square", "pulse", "triangle", "saw"};

namespace {
constexpr int kMoodWave[4] = {1, 3, 0, 1};
constexpr int kMoodVol[4] = {7, 5, 6, 6};

// the generator's stream, as music_kit.js makeRng
struct Rng {
    std::uint32_t x;
    Rng(std::int64_t seed, std::int64_t lane, std::int64_t roll) {
        x = std::uint32_t((std::uint64_t(seed) * 2654435ULL + std::uint64_t(lane) * 40503ULL + std::uint64_t(roll) * 9973ULL + 7ULL) & 0xFFFFFFFFULL);
        if (x == 0) x = 1;
        for (int i = 0; i < 8; ++i) next();
    }
    std::uint32_t next() { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; }
    int rnd(int n) { return int((next() >> 8) % std::uint32_t(n)); }
};

bool isDeg(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'e'); }
int degOf(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }
}

struct Maker::Impl {
    fp::aot::Instance inst;
    Impl() : inst(kAot_music_gen) { inst.trusted(); }
};

Maker::Maker() : d_(new Impl) {}
Maker::~Maker() { delete d_; }
bool Maker::ok() const { return d_->inst.ok(); }

bool Maker::run(const Recipe& r, const Rows& prior, bool fit, bool restoreLocked, Rows& out) {
    if (!d_->inst.ok()) return false;
    if (r.bars != 1 && r.bars != 2 && r.bars != 4 && r.bars != 8) return false;
    long long b[600] = {0};
    b[0] = r.mood & 3; b[1] = r.mode & 7; b[2] = r.bars; b[3] = r.seed;
    for (int i = 0; i < 5; ++i) b[4 + i] = r.rolls[i];
    b[9] = r.drums ? 1 : 0; b[10] = r.arp ? 1 : 0; b[11] = r.tps; b[12] = fit ? 1 : 0;
    const int total = r.bars * 16;
    long long lk = 0;
    auto load = [&](const std::string& row, int base) { for (int i = 0; i < total; ++i) b[base + i] = i < int(row.size()) ? (unsigned char)row[std::size_t(i)] : '-'; };
    if (r.locks & (1u << kLead)) { lk |= 1; load(prior.lead, 16); }
    if (r.locks & (1u << kBass)) { lk |= 2; load(prior.bass, 144); }
    if (r.locks & (1u << kArp)) { lk |= 4; load(prior.arp, 272); }
    if (r.locks & (1u << kDrums)) { lk |= 8; load(prior.drums, 400); }
    if (r.locks & (1u << kChords)) { lk |= 16; for (int i = 0; i < r.bars; ++i) b[528 + i] = i < int(prior.chords.size()) ? prior.chords[std::size_t(i)] - '0' : 0; }
    b[15] = lk;
    if (!d_->inst.process32(*reinterpret_cast<ember::ext_audio::AudioContext*>(b), 0, 2000000000LL)) { d_->inst.reset(); return false; }
    if (fit && b[13] != 1) return false;
    auto row = [&](int base) { std::string s; for (int i = 0; i < total; ++i) s.push_back(char(b[base + i])); return s; };
    out.lead = row(16); out.bass = row(144); out.arp = row(272); out.drums = row(400);
    out.chords.clear();
    for (int i = 0; i < r.bars; ++i) out.chords.push_back(char('0' + b[528 + i]));
    if (restoreLocked) {
        if (r.locks & (1u << kArp)) out.arp = prior.arp.substr(0, std::size_t(total));
        if (r.locks & (1u << kDrums)) out.drums = prior.drums.substr(0, std::size_t(total));
    }
    return true;
}

bool Maker::makeTune(const Recipe& r, const Rows& prior, Rows& out) {
    if (!run(r, prior, true, true, out)) return false;
    return true;
}

bool Maker::reroll(Recipe& r, int part, const Rows& prior, Rows& out) {
    if (part < 0 || part >= kParts) return false;
    static const int lane[5] = {0, 1, 2, 4, 3};      // our part to the generator's roll lane: lead, bass, arp, chords, drums
    Recipe q = r;
    q.locks = 0x1Fu;
    q.locks &= ~(1u << part);
    if (part == kChords) q.locks &= ~(1u << kLead);   // new chords: the lead is made again to fit them
    q.rolls[lane[part]] = (q.rolls[lane[part]] + 1) % 1000;
    if (part == kArp) q.arp = true;
    if (!run(q, prior, true, false, out)) return false;
    q.locks = r.locks;
    r = q;
    return true;
}

void applySlides(const Recipe& r, Rows& rows) {
    if (r.slides <= 0) return;
    Rng g(r.seed, 5, r.slideRoll);
    std::string& L = rows.lead;
    int prev = -1;     // the previous onset
    for (int i = 0; i < int(L.size()); ++i) {
        if (!isDeg(L[std::size_t(i)])) continue;
        if (prev >= 0) {
            const int pick = g.rnd(4);
            const bool want = r.slides == 1 ? pick == 0 : pick <= 1;
            // the previous note must run right up to the step before this one (at least two steps), no rest between
            bool held = i - 1 > prev;
            for (int j = prev + 1; j < i && held; ++j) held = L[std::size_t(j)] == '.';
            const int d0 = degOf(L[std::size_t(prev)]), d1 = degOf(L[std::size_t(i)]);
            if (want && held && d0 != d1 && std::abs(d1 - d0) <= 7) L[std::size_t(i - 1)] = '~';
        }
        prev = i;
    }
}

namespace {
std::string withBars(const std::string& r, int total) {
    std::string s;
    for (int i = 0; i < total && i < int(r.size()); ++i) { if (i > 0 && i % 16 == 0) s.push_back('|'); s.push_back(r[std::size_t(i)]); }
    return s;
}
}

std::string printTune(const Recipe& r, const Rows& rows, const std::string& tail) {
    const int total = r.bars * 16;
    const int lw = r.lw >= 0 ? r.lw : kMoodWave[r.mood & 3], lv = r.lv >= 0 ? r.lv : kMoodVol[r.mood & 3];
    std::string s = std::string("tune ") + r.name + " tps " + std::to_string(r.tps) + " key " + kKeyNames[r.key % 12] + " mode " + kModeWords[r.mode & 7] +
                    " lead " + kWaveWords[lw & 3] + " " + std::to_string(lv);
    if (r.glide != 60) s += " glide " + std::to_string(r.glide);
    s += "\nlead   " + withBars(rows.lead, total) + "\nbass   " + withBars(rows.bass, total) + "\narp    " + withBars(rows.arp, total) +
         "\ndrums  " + withBars(rows.drums, total) + "\nchords " + rows.chords + "\n";
    if (r.vary) {
        s += "vary lead every 8 for 8 mode motif\nvary bass every 8 for 4 mode drift\nvary arp every 8 for 4 mode ornament\nvary drums every 7 for 1 mode fill\n";
    }
    s += tail;
    return s;
}

bool rowsFromText(const std::string& text, Rows& rows) {
    rows = Rows{};
    bool have[5] = {false, false, false, false, false};
    std::size_t p = 0;
    while (p < text.size()) {
        std::size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        const std::string line = text.substr(p, e - p);
        p = e + 1;
        if (line.compare(0, 7, "section") == 0 || line.compare(0, 5, "order") == 0) break;      // main section only
        auto grab = [&](const char* key, std::string& dst, int idx) {
            const std::size_t k = std::strlen(key);
            if (line.size() > k && line.compare(0, k, key) == 0 && (line[k] == ' ' || line[k] == '\t')) {
                dst.clear();
                for (std::size_t i = k; i < line.size(); ++i) {
                    const char c = line[i];
                    if (c == ' ' || c == '\t' || c == '|' || c == '\r') continue;
                    dst.push_back(c);
                }
                have[idx] = true;
            }
        };
        grab("lead", rows.lead, 0); grab("bass", rows.bass, 1); grab("arp", rows.arp, 2); grab("drums", rows.drums, 3); grab("chords", rows.chords, 4);
    }
    for (char& c : rows.drums) if (c == '0') c = '.';
    return have[4] && (have[0] || have[1] || have[2] || have[3]);
}

std::string tailOfText(const std::string& text) {
    std::size_t p = 0;
    while (p < text.size()) {
        std::size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        if (text.compare(p, 7, "section") == 0 || text.compare(p, 5, "order") == 0) return text.substr(p);
        p = e + 1;
    }
    return "";
}

} // namespace hb
