// seq.cpp - console_music.inc included unmodified, once, with a small device of our own behind it. Several instances of
// Seq can live in one process: the current device is a thread_local pointer set by every call.
#include "seq.hpp"

#include "console_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace ember::console::seq {
static inline int64_t clampi(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
struct Work { int64_t extra = 0; };
struct SeqDevice { int32_t aq[(kMaxAudioEvents + kMusicEvents) * kAudioFields]; int aq_n = 0; int aq_music = 0; Music mu; int32_t fltab[kFilterLanes * kFilterFields] = {}; int32_t mixtab[kMixFields] = {}; };   // fltab: the music core writes the filter table; Hearthbox has no filters
static thread_local SeqDevice* t_dev = nullptr;
static void log_str(const std::string&) {}
#define Device SeqDevice
#define g_dev (*t_dev)
#include "console_music.inc"
#undef Device
#undef g_dev
}  // namespace ember::console::seq

namespace hb {
using namespace ember::console;
using namespace ember::console::seq;

static_assert(sizeof(Tune) <= kTuneBytes, "a console Tune must fit a TuneBox");
static_assert(std::is_trivially_copyable<Tune>::value, "a Tune is copied as bytes");
static_assert(sizeof(SeqDevice) <= kMusicBytes + 4096, "Music size changed");

struct Seq::Impl {
    SeqDevice dev;
    bool varyOff[4] {false, false, false, false};
};

namespace {
struct Scope {
    SeqDevice* prev;
    explicit Scope(SeqDevice* d) : prev(t_dev) { t_dev = d; }
    ~Scope() { t_dev = prev; }
};

const Tune& tuneOf(const TuneBox& b) { return *reinterpret_cast<const Tune*>(b.raw); }
Tune& tuneOf(TuneBox& b) { return *reinterpret_cast<Tune*>(b.raw); }

int midiOfHz(int hz) {
    for (int m = 12; m <= 107; ++m) if (mhz(m) == hz) return m;
    return 60;
}

// what the records do not say: the part, the note, the length; asked right after a step, as the probe did
int decorate(const Music& m, Rec* out, const int32_t* rec, int nrec) {
    const SecView sv = sec_view(m.t, m.cur_sec);
    const int s = m.last, b = s / 16, st = s % 16, i = s + b;
    const bool hv = eff_has_vary(m, sv);
    const int c = int(clampi(sv.chords[b] - '0', 0, 6)), md = eff_mode(m, sv.mode);
    const int tm = (sv.key >= 6 ? 48 + sv.key : 60 + sv.key) + m.key_shift, bm = 36 + sv.key + m.key_shift;
    int n = 0;
    auto fill = [&](Rec& r, int part, const int32_t* e) {
        r = Rec{};
        r.part = part;
        r.wave = e[0]; r.f0 = e[1]; r.f1 = e[2]; r.ms = e[3]; r.vol = e[4];
        r.hold = (e[0] & kAudioHold) != 0; r.slide = (e[0] & kAudioSlide) != 0;
    };
    int k = 0;
    const int ch = active_at(m, sv, 0, i, st, hv), dg = vary_lead_deg(uint8_t(ch));
    if (dg >= 0 && k < nrec) {
        Rec& r = out[n++]; fill(r, kLead, rec + 5 * k++);
        r.midi = tm + mdeg(md, dg); r.steps = active_run(m, sv, 0, i, st, hv);
    }
    const int bi = vary_bass_idx(uint8_t(active_at(m, sv, 1, i, st, hv)));
    static const int off[4] = {0, 2, 4, 7};
    if (bi >= 0 && k < nrec) {
        Rec& r = out[n++]; fill(r, kBass, rec + 5 * k++);
        r.midi = bm + mdeg(md, c + off[bi]); r.steps = active_run(m, sv, 1, i, st, hv);
    }
    if (m.ar > 0 && m.q == 0 && k < nrec) {
        Rec& r = out[n++]; fill(r, kArp, rec + 5 * k++);
        r.midi = tm + mdeg(md, c); r.steps = 0;
    }
    const int dr = active_at(m, sv, 3, i, st, hv) - '0';
    if (dr > 0 && dr < 8 && m.q == 0)
        for (int q = 0; q < 3; ++q)
            if ((dr & (1 << q)) && k < nrec) {
                Rec& r = out[n++]; fill(r, kDrums, rec + 5 * k++);
                r.sub = q; r.midi = q == 0 ? 36 : q == 1 ? 38 : 42; r.steps = 0;
            }
    // the chords part is ours: the console never sounds the row. The triad of the bar, once, at its first step.
    if (st == 0) {
        static const int tri[3] = {0, 2, 4};
        for (int q = 0; q < 3; ++q) {
            Rec& r = out[n++];
            r = Rec{};
            r.part = kChords; r.sub = q;
            r.midi = tm - 12 + mdeg(md, c + tri[q]);
            r.steps = 16 - 0;
            r.wave = 1; r.f0 = r.f1 = mhz(r.midi); r.vol = 5; r.ms = 1500;
        }
    }
    return n;
}

void startTune(SeqDevice& d, const Tune& t) {
    Music& m = d.mu;
    m = Music{};
    m.t = t;
    mu_reset_dyn(m);
    if (t.order_n > 0) m.cur_sec = t.order[0].sec;
    m.on = true;
}
}  // namespace

Seq::Seq() : d_(new Impl) { std::memset(d_->dev.aq, 0, sizeof d_->dev.aq); }
Seq::~Seq() { delete d_; }

bool parseTune(const char* text, int len, TuneBox& out, std::string& err) {
    Tune t;
    err.clear();
    if (len < 0 || !text) { err = "no text"; return false; }
    if (!parse_tune(reinterpret_cast<const uint8_t*>(text), int64_t(len), t, err)) return false;
    std::memcpy(out.raw, &t, sizeof(Tune));
    out.valid = true;
    return true;
}

bool tuneInfo(const TuneBox& b, TuneInfo& o) {
    if (!b.valid) return false;
    const Tune& t = tuneOf(b);
    o = TuneInfo{};
    std::memcpy(o.name, t.name, std::min<size_t>(sizeof o.name - 1, size_t(t.name_len)));
    o.tps = t.tps; o.key = t.key; o.mode = t.mode; o.lead = t.lw; o.vol = t.lv;
    o.sections = 1 + t.alt_n;
    o.bars[0] = t.bars;
    for (int i = 0; i < t.alt_n && i < 4; ++i) o.bars[1 + i] = t.alt[i].bars;
    o.orderLen = t.order_n;
    o.vary = t.has_vary ? 1 : 0;
    o.key2[0] = t.key;
    for (int i = 0; i < t.alt_n && i < 4; ++i) o.key2[1 + i] = t.alt[i].key;
    int pass = 0;
    if (t.order_n > 0) for (int k = 0; k < t.order_n; ++k) pass += t.order[k].bars ? t.order[k].bars : sec_view(t, t.order[k].sec).bars;
    else pass = t.bars;
    o.passBars = pass > 0 ? pass : 1;
    return true;
}

void Seq::load(const TuneBox& tb) {
    if (!tb.valid) { loaded_ = false; return; }
    Scope sc(&d_->dev);
    Music& m = d_->dev.mu;
    const int ks = m.key_shift, mo = m.mode_ovr, ps = m.pending_sec;
    (void)ps;
    startTune(d_->dev, tuneOf(tb));
    m.key_shift = ks; m.mode_ovr = mo;
    for (int l = 0; l < 4; ++l) if (d_->varyOff[l]) { m.vary_ovr_set[l] = true; m.vary_ovr[l] = VaryRule{}; }
    loaded_ = tb.valid;
}

void Seq::setTranspose(int semis) {
    Music& m = d_->dev.mu;
    const int v = int(clampi(semis, -24, 24));
    if (m.key_shift != v) { m.key_shift = v; m.vary_bar = ~0u; }
}
void Seq::setModeOverride(int mode) {
    Music& m = d_->dev.mu;
    const int v = (mode >= 0 && mode <= 7) ? mode : -1;
    if (m.mode_ovr != v) { m.mode_ovr = v; m.vary_bar = ~0u; }
}
void Seq::setSection(int index) {
    Music& m = d_->dev.mu;
    if (index < 0) { m.manual_sec = false; m.pending_sec = -1; return; }
    if (index > m.t.alt_n) index = 0;
    m.manual_sec = true;
    m.pending_sec = (index == m.cur_sec) ? -1 : index;     // takes effect at the next bar
}
void Seq::setVaryOff(int lane, bool off) {
    if (lane < 0 || lane > 3) return;
    Music& m = d_->dev.mu;
    d_->varyOff[lane] = off;
    if (off) { m.vary_ovr_set[lane] = true; m.vary_ovr[lane] = VaryRule{}; }
    else { m.vary_ovr_set[lane] = false; m.vary_ovr[lane] = VaryRule{}; }
    m.vary_bar = ~0u;
}

// The jump of the probe: the section and order position follow from bar arithmetic, then 8 bars run silently up to the step.
void Seq::seek(std::int64_t step, int preroll) {
    if (!loaded_) return;
    Scope sc(&d_->dev);
    Music& m = d_->dev.mu;
    const Tune t = m.t;
    const int ks = m.key_shift, mo = m.mode_ovr;
    const bool vo[4] = {m.vary_ovr_set[0], m.vary_ovr_set[1], m.vary_ovr_set[2], m.vary_ovr_set[3]};
    const VaryRule vr[4] = {m.vary_ovr[0], m.vary_ovr[1], m.vary_ovr[2], m.vary_ovr[3]};
    const bool manual = m.manual_sec; const int cs = m.cur_sec;
    startTune(d_->dev, t);
    m.key_shift = ks; m.mode_ovr = mo;
    for (int l = 0; l < 4; ++l) { m.vary_ovr_set[l] = vo[l]; m.vary_ovr[l] = vr[l]; }
    if (step <= 0) { if (manual) { m.manual_sec = true; m.cur_sec = cs; } return; }
    const int64_t B = step / 16, P = std::max<int64_t>(0, B - preroll);
    int64_t cyc = 0;
    for (int k = 0; k < t.order_n; ++k) cyc += t.order[k].bars ? t.order[k].bars : sec_view(t, t.order[k].sec).bars;
    int64_t b0 = 0;
    if (cyc > 0) b0 = P / cyc * cyc;
    for (int64_t b = b0; b < P; ++b) {
        if (t.order_n > 0) {
            const OrderEntry& oe = t.order[m.order_idx];
            const int tgt = oe.bars ? oe.bars : sec_view(t, m.cur_sec).bars;
            if (m.sec_bars_done >= tgt) { m.order_idx = (m.order_idx + 1) % t.order_n; m.cur_sec = t.order[m.order_idx].sec; m.sec_bars_done = 0; }
        }
        ++m.sec_bars_done;
        if (t.order_n == 0) break;
    }
    if (t.order_n == 0) m.s = int(P % sec_view(t, 0).bars) * 16;
    else if (P > 0) {
        const int nb = sec_view(t, m.cur_sec).bars;
        const int done = m.sec_bars_done;
        m.s = (done % nb) * 16;
        if (b0 == P) {
            m.order_idx = t.order_n - 1; m.cur_sec = t.order[m.order_idx].sec;
            const int g = t.order[m.order_idx].bars ? t.order[m.order_idx].bars : sec_view(t, m.cur_sec).bars;
            m.sec_bars_done = g; m.s = 0;
        }
    }
    if (P > 0) m.last = 0;
    m.bar_count = uint32_t(P);
    for (int64_t k = P * 16; k < step; ++k) { d_->dev.aq_n = 0; mu_step(); }
    m.k = 0;
}

int Seq::step(Rec* out) {
    if (!loaded_) return 0;
    Scope sc(&d_->dev);
    SeqDevice& d = d_->dev;
    d.aq_n = 0;
    d.mu.k = 0;                 // a step starts at tick 0
    seq::device_music_tick();
    return decorate(d.mu, out, d.aq, d.aq_n);
}

int Seq::ticks() const { return eff_tps(d_->dev.mu); }

int Seq::tick(Rec* out) {
    if (!loaded_) return 0;
    Scope sc(&d_->dev);
    SeqDevice& d = d_->dev;
    d.aq_n = 0;
    seq::device_music_tick();
    if (d.aq_n < 1) return 0;
    Rec& r = out[0];
    r = Rec{};
    r.part = kArp; r.wave = d.aq[0]; r.f0 = d.aq[1]; r.f1 = d.aq[2]; r.ms = d.aq[3]; r.vol = d.aq[4];
    r.midi = midiOfHz(r.f0);
    return 1;
}

int Seq::section() const { return d_->dev.mu.cur_sec; }
int Seq::stepInSection() const { return std::max(0, d_->dev.mu.last); }
int Seq::barsOfSection() const { return sec_view(d_->dev.mu.t, d_->dev.mu.cur_sec).bars; }
std::int64_t Seq::barCount() const { return d_->dev.mu.bar_count; }
int Seq::tps() const { return eff_tps(d_->dev.mu); }
int Seq::arpTicks() const { return d_->dev.mu.ar; }

}  // namespace hb
