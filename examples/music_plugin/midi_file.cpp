#include "midi_file.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace hb {

namespace {
constexpr int kPpq = 480;
constexpr int kStepTicks = kPpq / 4;

struct Ev { std::int64_t tick; int order; std::vector<std::uint8_t> bytes; };

void vlq(std::vector<std::uint8_t>& v, std::uint32_t x) {
    std::uint8_t b[5]; int n = 0;
    b[n++] = x & 0x7F;
    while ((x >>= 7) != 0) b[n++] = std::uint8_t((x & 0x7F) | 0x80);
    while (n > 0) v.push_back(b[--n]);
}
void be32(std::vector<std::uint8_t>& v, std::uint32_t x) { for (int i = 3; i >= 0; --i) v.push_back(std::uint8_t(x >> (8 * i))); }
void be16(std::vector<std::uint8_t>& v, std::uint32_t x) { v.push_back(std::uint8_t(x >> 8)); v.push_back(std::uint8_t(x)); }

std::vector<std::uint8_t> trackBytes(std::vector<Ev>& evs) {
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.tick != b.tick ? a.tick < b.tick : a.order < b.order; });
    std::vector<std::uint8_t> t;
    std::int64_t last = 0;
    for (const Ev& e : evs) { vlq(t, std::uint32_t(e.tick - last)); last = e.tick; t.insert(t.end(), e.bytes.begin(), e.bytes.end()); }
    vlq(t, 0); t.push_back(0xFF); t.push_back(0x2F); t.push_back(0x00);
    return t;
}
Ev metaText(int type, const std::string& s) { Ev e{0, -1, {0xFF, std::uint8_t(type), std::uint8_t(s.size())}}; e.bytes.insert(e.bytes.end(), s.begin(), s.end()); return e; }
int chanOf(int part) { return part == kDrums ? 9 : part; }
int clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
}

std::vector<std::uint8_t> makeMidiFile(const TuneBox& tune, const MidiOpts& o) {
    TuneInfo ti;
    tuneInfo(tune, ti);
    const double stepMs = 15000.0 / std::max(1.0, o.tempo);
    const double gap = 20.0 / stepMs;
    const double slideOverlap = 10.0 / stepMs;
    const int bars = o.bars > 0 ? o.bars : ti.passBars;
    Seq seq;
    seq.load(tune);
    seq.setTranspose(o.transpose); seq.setModeOverride(o.modeOverride); seq.setSection(o.section);
    for (int l = 0; l < 4; ++l) seq.setVaryOff(l, o.varyOff[l]);
    seq.seek(std::int64_t(o.startBar) * 16);

    std::vector<Ev> tracks[kParts];
    struct Open { std::int64_t onTick; int pitch; int idx; };   // the note-off event of a note still sounding
    int openLead = -1;                                           // index in tracks[kLead] of the lead's off event
    std::int64_t openLeadOn = 0;
    auto note = [&](int part, double pos, int pitch, int vel, double lenSteps, bool slide) {
        const std::int64_t on = std::int64_t(std::llround(pos * kStepTicks));
        std::int64_t off = std::int64_t(std::llround((pos + lenSteps) * kStepTicks));
        if (off <= on) off = on + 1;
        const int ch = chanOf(part);
        if (part == kLead && slide && openLead >= 0) {          // the old note ends a little after the new one starts
            Ev& e = tracks[kLead][std::size_t(openLead)];
            const std::int64_t to = on + std::int64_t(std::llround(slideOverlap * kStepTicks));
            if (to < e.tick) e.tick = std::max(to, openLeadOn + 1);
        }
        tracks[part].push_back(Ev{on, 1, {std::uint8_t(0x90 | ch), std::uint8_t(pitch), std::uint8_t(vel)}});
        tracks[part].push_back(Ev{off, 0, {std::uint8_t(0x80 | ch), std::uint8_t(pitch), 0}});
        if (part == kLead) { openLead = int(tracks[kLead].size()) - 1; openLeadOn = on; }
    };
    const int total = bars * 16;
    for (int n = 0; n < total; ++n) {
        Rec r[16];
        int cnt = seq.step(r);
        const int T = seq.ticks(), ar = seq.arpTicks();
        auto put = [&](const Rec& rec, double pos) {
            if (!(o.partMask & (1 << rec.part))) return;
            const int vel = clampi(int(std::lround(rec.vol * 127.0 / 15.0)), 1, 127);
            double len;
            switch (rec.part) {
            case kLead: case kBass: len = rec.steps - (rec.hold ? 0.0 : gap); break;
            case kArp: len = double(std::max(1, ar)) / double(std::max(1, T)) - gap; break;
            case kChords: len = 16.0 - gap; break;
            default: len = 0.5; break;
            }
            if (len < 0.05) len = 0.05;
            note(rec.part, pos, rec.midi, vel, len, rec.slide);
        };
        for (int i = 0; i < cnt; ++i) put(r[i], n);
        for (int j = 1; j < T; ++j) { Rec a[2]; if (seq.tick(a) > 0) put(a[0], n + double(j) / double(T)); }
    }
    static const char* names[kParts] = {"Lead", "Bass", "Arp", "Chords", "Drums"};
    std::vector<std::vector<std::uint8_t>> chunks;
    {
        std::vector<Ev> meta;
        meta.push_back(metaText(0x03, o.title));
        const std::uint32_t us = std::uint32_t(std::llround(60000000.0 / std::max(1.0, o.tempo)));
        meta.push_back(Ev{0, -1, {0xFF, 0x51, 0x03, std::uint8_t(us >> 16), std::uint8_t(us >> 8), std::uint8_t(us)}});
        meta.push_back(Ev{0, -1, {0xFF, 0x58, 0x04, 0x04, 0x02, 0x18, 0x08}});
        chunks.push_back(trackBytes(meta));
    }
    int ntracks = 1;
    for (int p = 0; p < kParts; ++p) {
        if (!(o.partMask & (1 << p))) continue;
        tracks[p].insert(tracks[p].begin(), metaText(0x03, names[p]));
        chunks.push_back(trackBytes(tracks[p]));
        ++ntracks;
    }
    std::vector<std::uint8_t> f;
    f.insert(f.end(), {'M', 'T', 'h', 'd'}); be32(f, 6); be16(f, 1); be16(f, std::uint32_t(ntracks)); be16(f, kPpq);
    for (auto& c : chunks) { f.insert(f.end(), {'M', 'T', 'r', 'k'}); be32(f, std::uint32_t(c.size())); f.insert(f.end(), c.begin(), c.end()); }
    return f;
}

} // namespace hb
