#include "hb_engine.hpp"

#include "denormal_guard.hpp"
#include "ext_audio.hpp"
#include "filter_params.hpp"
#include "pocket_audio.hpp"
#include "safety_limiter.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace hb {

namespace {

using ember::pocket::AudioScheduler;
namespace dsp = ember::pocket::dsp;

constexpr int kSpan = 512;                 // the longest piece rendered at once
constexpr int kLine = 32;                  // automation, the filter parameters and the envelopes move on a 32-sample line
constexpr int kPad = 64;                   // >= kFilterLat
constexpr int kPre = 1100;                 // >= the compressor's pre-delay (1023 at most)
constexpr std::int64_t kBudget = 1LL << 44;
constexpr double kPi = 3.14159265358979323846;

double dbToLin(double db) { return db <= -60.0 ? 0.0 : std::pow(10.0, db / 20.0); }
bool allZero(const float* p, int n) { for (int i = 0; i < n; ++i) if (p[i] != 0.0f) return false; return true; }

// ---- the synth of the console, at the project's rate when it can ------------------------------------------------------
// The console's synth runs at 32 to 96 kHz. At a rate below that it runs at twice the rate and the output is averaged; above it,
// at half the rate and the output is interpolated (the start of a note is then placed on every second sample).
struct SynthPort {
    alignas(AudioScheduler) unsigned char store[sizeof(AudioScheduler)];
    AudioScheduler* s {nullptr};
    int mode {0};                // 0 same rate, 1 synth at half the rate, 2 synth at twice
    int synthRate {48000};
    bool master {false};
    float a {0.0f}, hold {0.0f};
    bool haveHold {false};
    std::vector<float> tmp;

    void create(int outRate, bool masterStage) {
        if (outRate < AudioScheduler::kMinRate) { mode = 2; synthRate = outRate * 2; }
        else if (outRate > AudioScheduler::kMaxRate) { mode = 1; synthRate = outRate / 2; }
        else { mode = 0; synthRate = outRate; }
        master = masterStage;
        tmp.assign(std::size_t(kSpan) * 2 + 8, 0.0f);
        rebuild();
    }
    void rebuild() {
        if (s) s->~AudioScheduler();
        s = new (store) AudioScheduler(synthRate);
        s->even = false;
        s->set_buffer_samples(0);
        s->set_master_stage(master);
        a = 0.0f; hold = 0.0f; haveHold = false;
        // The console's compressor has heard silence for a good while before its first note (the lead of the console's clock).
        // Ours has too: it takes about 16,000 samples of silence for its gain to settle, so 32,768 (1,024 of its groups of 32,
        // which keeps its phase) bring it to the state it has at rest, and a tune does not fade in at every start of play.
        if (master) { float z[256]; for (int k = 0; k < 128; ++k) s->render(z, 256); }
    }
    void destroy() { if (s) { s->~AudioScheduler(); s = nullptr; } }
    void queue(const std::int32_t* rec) { s->queue(rec, 1, 0, 0, 0); }
    void clear() { s->clear_voices(); }
    void render(float* out, int n) {
        if (mode == 0) { s->render(out, n); return; }
        if (mode == 2) {
            s->render(tmp.data(), 2 * n);
            for (int i = 0; i < n; ++i) out[i] = 0.5f * (tmp[std::size_t(2 * i)] + tmp[std::size_t(2 * i + 1)]);
            return;
        }
        int i = 0;
        if (haveHold && n > 0) { out[i++] = hold; haveHold = false; }
        const int m = (n - i + 1) / 2;
        if (m > 0) {
            s->render(tmp.data(), m);
            for (int j = 0; j < m; ++j) {
                const float y = tmp[std::size_t(j)];
                out[i++] = 0.5f * (a + y);
                a = y;
                if (i < n) out[i++] = y; else { hold = y; haveHold = true; }
            }
        }
    }
    // the compressor's pre-delay, in output samples
    int predelayOut() const {
        unsigned p = unsigned(0.006f * float(synthRate)); if (p > 1023) p = 1023;
        return mode == 1 ? int(p) * 2 : mode == 2 ? int(p) / 2 : int(p);
    }
};

struct Ring { float v[kPad] {}; int w {0}; };
void delayThrough(Ring& r, int d, const float* in, float* out, int n) {
    for (int i = 0; i < n; ++i) {
        const int w = r.w;
        const float x = in[i];
        r.v[w] = x;
        out[i] = d == 0 ? x : r.v[(w - d + kPad * 4) % kPad];
        r.w = (w + 1) % kPad;
    }
}

struct Pre { float v[kPre] {}; int w {0}; };
float preStep(Pre& p, int d, float x) {
    if (d <= 0) return x;
    p.v[p.w] = x;
    const float y = p.v[(p.w - d + kPre * 2) % kPre];
    p.w = (p.w + 1) % kPre;
    return y;
}

struct Smooth {
    double cur {0}, tgt {0};
    void snap(double v) { cur = tgt = v; }
    double step(double a) { cur += (tgt - cur) * a; if (std::fabs(tgt - cur) < 1e-9) cur = tgt; return cur; }
};

struct Bank {
    std::unique_ptr<fp::aot::Instance> inst;
    std::array<float, 32> pv {};
    int type {0};
    bool eco {true}, broken {false};
    int pad {kFilterLat};
    Ring ring;
};
enum class Phase { Steady, Warm, Fade };

struct PartState {
    SynthPort port;
    Bank banks[5][2];
    int curType {0}, curBank {0}, nextType {0}, nextBank {0};
    bool curEco {true};
    Phase phase {Phase::Steady};
    int counter {0}, fadePos {0};
    int desiredType {0};
    bool desiredEco {true};
    int quiet {0};
    double lastPeak {0};
    Smooth gL, gR;
    double envLevel {0}, envDecayK {0.99};
    double slot[fp::kSlotParamCount] {};
    // the settings read at each line
    bool audible {true};
    bool sends {true};      // mute and solo only: the part's notes go out as MIDI whatever its level (Chords sit at the floor by default)
    double cutoff {1000}, env {0};
    int octave {0}, voices {1}, wave {0};
    double detune {8}, sub {0}, length {100};
    bool varyOn {true};
};

struct Pending { double endPos; int chan, pitch, part; };

struct QueuedParam { std::int64_t abs; std::uint32_t index; double norm; };

} // namespace

struct Engine::Impl {
    // the clock and the sequencer
    StepClock clock;
    Seq seq;
    TuneBox tune, incoming;
    bool haveTune {false}, haveIncoming {false}, incomingNow {false};
    TuneInfo info;
    // the audio
    SynthPort ex;                          // the console's own path: one scheduler, its compressor in it
    PartState part[kParts];
    dsp::Compressor comp[kBuses][2];
    Pre pre[kBuses][2];
    Ring exPad;
    shell::SafetyLimiter safety[kBuses];
    Smooth gOut;
    int compPre {288}, exPadLen {35};
    double smoothA {0.01};
    float scr[kSpan];                      // scratch of the exact path
    float pb[kParts][kSpan], pf[kParts][kSpan];
    float busL[kBuses][kSpan], busR[kBuses][kSpan];
    float fw[2][kSpan], fo[2][kSpan];
    double go[kSpan];
    // state of the run
    std::int64_t gpos {0};
    bool prevPlaying {false};
    double origin {0.0};
    bool freeRun {false};
    int keyShift {0};
    bool keyHeld {false};
    std::vector<Pending> offs;
    std::vector<QueuedParam> pq;
    bool dirty {true};
    bool exact {false};
    // the settings read at each line
    bool bypass {false}, run {true}, studio {false}, separate {false}, midiOn {true}, eco {true};
    bool anySolo {false};
    int speedIdx {1}, startMode {0}, changeMode {1}, sectionSel {0}, keysMode {0}, modeSel {0};
    int transposeP {0};
    double kitTune {0}, kitGain[3] {1, 1, 1};
    int kit {0};
    int leadGlide {-1};
    std::vector<double> act;               // the values in force (plain), by parameter index
    // the block in progress
    const Block* blk {nullptr};
    int blockFrames {0};
    int keyPos {0};
    bool haveEv {false};
    ClockEvent ev {};
    std::int64_t lastPlain {0};

    Impl() : act() {}
};

Engine::Engine() : d_(new Impl) {
    const auto& l = params();
    staged_.resize(l.size());
    d_->act.resize(l.size());
    for (std::size_t i = 0; i < l.size(); ++i) staged_[i] = d_->act[i] = l[i].def;
    midi_.resize(2048);
    d_->offs.reserve(256);
    d_->pq.reserve(1024);
}
Engine::~Engine() { deactivate(); }

bool Engine::activate(double sampleRate) {
    deactivate();
    if (sampleRate < 100.0 || sampleRate > 1.0e8) return false;
    sr_ = sampleRate;
    Impl& m = *d_;
    const int rate = int(std::min(std::max(sampleRate, 8000.0), 400000.0));
    m.ex.create(rate, true);
    for (int p = 0; p < kParts; ++p) {
        PartState& P = m.part[p];
        P.port.create(rate, false);
        for (int t = 0; t < 5; ++t) for (int b = 0; b < 2; ++b) {
            Bank& bk = P.banks[t][b];
            bk.type = t; bk.broken = false; bk.pad = kFilterLat; bk.ring = Ring();
            bk.inst.reset();
            if (t > 0) {
                bk.inst = std::make_unique<fp::aot::Instance>(*fp::filterInfo(t));
                if (!bk.inst->ok()) { deactivate(); return false; }
            }
        }
        P.curType = P.nextType = P.desiredType = 0; P.curBank = 0; P.phase = Phase::Steady;
        P.quiet = 0; P.lastPeak = 0;
    }
    unsigned pre = unsigned(0.006f * float(sr_)); if (pre > 1023) pre = 1023;
    m.compPre = int(pre);
    latency_ = m.compPre + kFilterLat + kLimiterLat;
    m.exPadLen = std::max(0, latency_ - kLimiterLat - m.ex.predelayOut());
    if (m.exPadLen > kPad - 1) m.exPadLen = kPad - 1;
    m.smoothA = 1.0 - std::exp(-1.0 / (0.005 * sr_));
    for (int b = 0; b < kBuses; ++b) {
        m.safety[b].prepare(sr_, 2);
        for (int c = 0; c < 2; ++c) { m.comp[b][c].init(float(sr_)); m.pre[b][c] = Pre(); }
    }
    m.exPad = Ring();
    m.gpos = 0; m.prevPlaying = false; m.keyShift = 0; m.keyHeld = false;
    m.offs.clear(); m.pq.clear(); m.dirty = true;
    m.clock.reset();
    if (m.haveTune) m.seq.load(m.tune);
    for (std::size_t i = 0; i < staged_.size(); ++i) m.act[i] = staged_[i];
    m.gOut.snap(1.0);
    for (int p = 0; p < kParts; ++p) { m.part[p].gL.snap(0.0); m.part[p].gR.snap(0.0); }
    active_ = true;
    return true;
}

void Engine::deactivate() {
    active_ = false;
    Impl& m = *d_;
    m.ex.destroy();
    for (int p = 0; p < kParts; ++p) {
        m.part[p].port.destroy();
        for (int t = 0; t < 5; ++t) for (int b = 0; b < 2; ++b) m.part[p].banks[t][b].inst.reset();
    }
}

void Engine::setNormalized(std::size_t index, double norm) noexcept {
    const auto& l = params();
    if (index >= l.size()) return;
    staged_[index] = l[index].toPlain(norm);
}

void Engine::setTune(const TuneBox& t, bool now) noexcept {
    Impl& m = *d_;
    m.incoming = t;
    m.haveIncoming = t.valid;
    m.incomingNow = now;
}

std::int64_t Engine::globalPos() const noexcept { return d_->gpos; }

double Engine::reductionDb() const noexcept {
    double r = 0;
    for (int b = 0; b < kBuses; ++b) r = std::max(r, d_->safety[b].gainReductionDb());
    return r;
}
bool Engine::safetyTripped() const noexcept { for (int b = 0; b < kBuses; ++b) if (d_->safety[b].tripped()) return true; return false; }
void Engine::safetyReset() noexcept { for (int b = 0; b < kBuses; ++b) d_->safety[b].requestReset(); }
std::uint64_t Engine::nonFiniteCount() const noexcept { std::uint64_t n = 0; for (int b = 0; b < kBuses; ++b) n += d_->safety[b].nonFiniteCount(); return n; }

// ====================================================================================================================
namespace {

// the value in force of a parameter
struct Get {
    const std::vector<double>& a;
    double operator()(std::uint32_t id) const { return a[paramIndex(id)]; }
};

void applyLine(Engine::Impl& m, double sr);

} // namespace

// ---- helpers that need the whole Impl ---------------------------------------------------------------------------------
namespace {

void refresh(Engine::Impl& m, double sr) {
    Get g{m.act};
    m.bypass = g(kBypass) >= 0.5;
    m.run = g(kRun) >= 0.5;
    m.studio = int(g(kSound)) == kSoundStudio;
    m.separate = int(g(kOutputs)) == kOutSeparate;
    m.midiOn = g(kMidiOut) >= 0.5;
    const int q = int(std::lround(g(kQuality)));
    m.eco = q != kQualityGood;                       // Auto means Eco here: five filters may run
    m.speedIdx = int(g(kSpeed)); m.startMode = int(g(kStart)); m.changeMode = int(g(kChange));
    m.sectionSel = int(g(kSection)); m.keysMode = int(g(kKeys)); m.modeSel = int(g(kMode));
    m.transposeP = int(std::lround(g(kTranspose)));
    m.kit = int(g(kKit)); m.kitTune = g(kKitTune);
    m.kitGain[0] = dbToLin(g(kKick)); m.kitGain[1] = dbToLin(g(kSnare)); m.kitGain[2] = dbToLin(g(kHat));
    if (m.kitGain[0] == 0 && g(kKick) > -60) m.kitGain[0] = 1;
    m.leadGlide = int(std::lround(g(kLeadGlide)));
    m.anySolo = false;
    for (int p = 0; p < kParts; ++p) m.anySolo = m.anySolo || g(partId(p, pSolo)) >= 0.5;
    bool plain = !m.studio;
    for (int p = 0; p < kParts; ++p) {
        PartState& P = m.part[p];
        const double lvl = g(partId(p, pLevel)), pan = g(partId(p, pPan)) * 0.01;
        const bool mute = g(partId(p, pMute)) >= 0.5, solo = g(partId(p, pSolo)) >= 0.5;
        P.audible = !mute && (!m.anySolo || solo);
        P.sends = P.audible;
        if (p == kChords && lvl <= -60.0) P.audible = false;
        const double lin = dbToLin(lvl);
        const double gl = std::min(1.0, 1.0 - pan) * lin, gr = std::min(1.0, 1.0 + pan) * lin;
        P.gL.tgt = P.audible ? gl : 0.0; P.gR.tgt = P.audible ? gr : 0.0;
        P.varyOn = p == kChords ? true : g(partId(p, pVary)) >= 0.5;
        int ft = int(g(partId(p, pFilter)));
        if (ft < 0 || ft > 4) ft = 0;                // "My script" and the reserved positions: nothing yet
        P.desiredType = ft; P.desiredEco = m.eco;
        P.cutoff = g(partId(p, pCutoff)); P.env = g(partId(p, pEnv));
        const double dec = g(partId(p, pEnvDecay));
        P.envDecayK = std::exp(-double(kLine) / (std::max(1.0, dec) * 0.001 * sr));
        // the filter's own values, by the filter plugin's slot order
        double* s = P.slot;
        const double defs[fp::kSlotParamCount] = {0, 1000, 20, 0, 0, 0, 0, 80, 0, 0, 0, 0, 0, 50, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        for (std::size_t i = 0; i < fp::kSlotParamCount; ++i) s[i] = defs[i];
        s[0] = ft; s[1] = P.cutoff; s[2] = g(partId(p, pReso)); s[3] = g(partId(p, pDrive)); s[4] = g(partId(p, pFLevel));
        const int fm = int(g(partId(p, pFMode)));
        const double sh = g(partId(p, pShape));
        if (ft == kFilterHowl) { s[5] = std::min(fm, 2); s[6] = sh >= 50.0 ? 1 : 0; }
        else if (ft == kFilterCascade) { s[9] = std::min(fm, 3); s[10] = sh; }
        else if (ft == kFilterPrism) { s[11] = std::min(fm, 1); s[12] = sh; }
        else if (ft == kFilterSquelch) { s[13] = sh; }
        if (p != kDrums) {
            P.wave = int(g(partId(p, pWave))); P.octave = int(std::lround(g(partId(p, pOctave))));
            P.voices = int(std::lround(g(partId(p, pVoices)))); P.detune = g(partId(p, pDetune));
            P.sub = g(partId(p, pSub)); P.length = g(partId(p, pLength));
        }
        // is this part plain (the console's own sound passes through it untouched)?
        // a level of 0 dB comes back from the host's 0..1 value as 0 plus the last bit or two (and differently where the machine fuses a multiply and an add)
        if (p != kChords) plain = plain && std::fabs(lvl) < 1e-6 && std::fabs(pan) < 1e-9 && P.audible && ft == 0;
        else plain = plain && !P.audible;
    }
    plain = plain && !m.separate;
    m.exact = plain;
    for (int b = 0; b < kBuses; ++b) {
        m.safety[b].set(g(kLimOn) >= 0.5 && !m.bypass, g(kCeiling), g(kRelease));
    }
    m.gOut.tgt = dbToLin(g(kOutputGain) <= -24 ? -60 : g(kOutputGain));
    m.dirty = false;
}

// ---- the filter of one part -------------------------------------------------------------------------------------------
void runBank(Engine::Impl& m, PartState& P, Bank& bk, const float* in, float* out, int n, double sr, std::atomic<std::uint64_t>& traps) {
    if (bk.type == 0 || bk.broken || !bk.inst) { delayThrough(bk.ring, kFilterLat, in, out, n); return; }
    const fp::aot::FilterInfo& info = bk.inst->info();
    fp::scriptValues(info, bk.type, P.slot, bk.eco, bk.pv.data());
    // the envelope moves the cutoff
    if (P.env != 0.0 && P.envLevel > 1e-4) {
        for (std::size_t i = 0; i < info.param_count; ++i)
            if (std::strcmp(info.params[i].name, "Cutoff") == 0) {
                const double c = std::min(std::max(P.cutoff * std::pow(2.0, P.env * P.envLevel), 20.0), 20000.0);
                bk.pv[i] = float(std::min<double>(std::max<double>(c, info.params[i].lo), info.params[i].hi));
            }
    }
    const float* fi[1] = {in};
    float* fop[1] = {m.fw[1]};
    ember::ext_audio::AudioContext c;
    c.sample_rate = std::int64_t(sr); c.block_size = n; c.num_input_channels = 1; c.num_output_channels = 1;
    c.input_buffer_ptr = reinterpret_cast<std::int64_t>(fi); c.output_buffer_ptr = reinterpret_cast<std::int64_t>(fop);
    c.sample_precision = 32;
    c.parameter_count = std::int64_t(info.param_count); c.parameter_values_ptr = reinterpret_cast<std::int64_t>(bk.pv.data());
    if (!bk.inst->process32(c, n, kBudget)) {
        bk.broken = true; traps.fetch_add(1, std::memory_order_relaxed);
        delayThrough(bk.ring, kFilterLat, in, out, n);
        return;
    }
    delayThrough(bk.ring, bk.pad, m.fw[1], out, n);
}

void filterPart(Engine::Impl& m, int p, const float* in, float* out, int n, double sr, std::atomic<std::uint64_t>& traps) {
    PartState& P = m.part[p];
    const bool silentIn = allZero(in, n);
    if (silentIn && P.phase == Phase::Steady && P.curType == 0 && P.desiredType == 0) {
        // no filter and nothing in: the padding delay still has to run so that the latency stays the same
        Bank& bk = P.banks[0][0];
        delayThrough(bk.ring, kFilterLat, in, out, n);
        return;
    }
    if (silentIn && P.phase == Phase::Steady && P.desiredType == P.curType && P.lastPeak < 1e-7 && P.quiet >= int(0.1 * sr)) {
        std::memset(out, 0, sizeof(float) * std::size_t(n));      // asleep: nothing in, nothing left in the filter
        return;
    }
    if (P.phase == Phase::Steady && (P.desiredType != P.curType || (P.curType != 0 && P.desiredEco != P.curEco))) {
        const int nt = P.desiredType;
        const int nb = nt == P.curType ? 1 - P.curBank : 0;
        Bank& bk = P.banks[nt][nb];
        bk.broken = false; bk.ring = Ring(); bk.eco = P.desiredEco;
        bk.pad = nt == 0 ? kFilterLat : (bk.eco ? kFilterLat : 0);
        if (bk.inst) bk.inst->reset();
        P.nextType = nt; P.nextBank = nb;
        P.phase = Phase::Warm; P.counter = std::max(1, int(0.005 * sr)); P.fadePos = 0;
    }
    const int fadeN = std::max(1, int(0.020 * sr));
    int pos = 0;
    float* ta = m.fo[0];
    float* tb = m.fo[1];
    while (pos < n) {
        int len = n - pos;
        if (P.phase == Phase::Steady) {
            runBank(m, P, P.banks[P.curType][P.curBank], in + pos, out + pos, len, sr, traps);
        } else if (P.phase == Phase::Warm) {
            len = std::min(len, P.counter);
            runBank(m, P, P.banks[P.curType][P.curBank], in + pos, out + pos, len, sr, traps);
            runBank(m, P, P.banks[P.nextType][P.nextBank], in + pos, ta, len, sr, traps);       // heard by nobody
            P.counter -= len;
            if (P.counter == 0) { P.phase = Phase::Fade; P.fadePos = 0; }
        } else {
            len = std::min(len, fadeN - P.fadePos);
            runBank(m, P, P.banks[P.curType][P.curBank], in + pos, ta, len, sr, traps);
            runBank(m, P, P.banks[P.nextType][P.nextBank], in + pos, tb, len, sr, traps);
            for (int i = 0; i < len; ++i) {
                const double w = double(P.fadePos + i + 1) / double(fadeN);
                out[pos + i] = float((1.0 - w) * double(ta[i]) + w * double(tb[i]));
            }
            P.fadePos += len;
            if (P.fadePos >= fadeN) { P.curType = P.nextType; P.curBank = P.nextBank; P.curEco = P.banks[P.curType][P.curBank].eco; P.phase = Phase::Steady; }
        }
        pos += len;
    }
    double pk = 0;
    for (int i = 0; i < n; ++i) pk = std::max(pk, double(std::fabs(out[i])));
    P.lastPeak = pk;
    if (silentIn) P.quiet += n; else P.quiet = 0;
}

} // namespace

// ====================================================================================================================
// the block
namespace {

struct Rt {            // what the block's helpers share
    Engine::Impl& m;
    Engine& e;
    double sr;
    std::vector<MidiOut>& midi;
    std::size_t& midiN;
};

} // namespace

// the one place that turns a record of the sequencer into sound and notes
namespace {

void midiPush(Rt& r, int sample, bool on, int chan, int pitch, int vel) {
    if (!r.m.midiOn) return;
    if (r.midiN < r.midi.size()) r.midi[r.midiN++] = MidiOut{sample, on, chan, pitch, vel};
}

int chanOf(int part) { return part == kDrums ? 9 : part; }

void notesOff(Rt& r, int sample) {
    for (const Pending& n : r.m.offs) midiPush(r, sample, false, n.chan, n.pitch, 0);
    r.m.offs.clear();
}

void queueRec(Engine::Impl& m, int part, std::int32_t wave, std::int32_t f0, std::int32_t f1, std::int32_t ms, std::int32_t vol, bool toExact) {
    const std::int32_t rec[5] = {wave, f0, f1, ms, vol};
    if (toExact) m.ex.queue(rec); else m.part[part].port.queue(rec);
}

int clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }

void emit(Rt& r, const Rec& rec, int sample, double pos, int ticksInStep, int arpTicks) {
    Engine::Impl& m = r.m;
    const int p = rec.part;
    const PartState& P = m.part[p];
    if (!P.sends) return;
    const double sps = m.clock.samplesPerStep();
    const double stepMs = sps * 1000.0 / r.sr;
    std::int32_t wave = rec.wave, ms = rec.ms, vol = rec.vol, f0 = rec.f0, f1 = rec.f1;
    double lenSteps = 0.0;
    if (p == kLead || p == kBass) {
        ms = clampi(int(std::floor(double(rec.steps) * stepMs + 1e-6)) - 20, 30, 2000);
        lenSteps = rec.steps;
    } else if (p == kArp) {
        const int ar = std::max(1, arpTicks), T = std::max(1, ticksInStep);
        ms = std::max(10, int(std::floor(double(ar) * stepMs / double(T) + 1e-6)) - 20);
        lenSteps = double(ar) / double(T);
    } else if (p == kChords) {
        ms = clampi(int(std::floor(16.0 * stepMs + 1e-6)) - 20, 30, 2000);
        lenSteps = 16.0;
    } else {
        lenSteps = 0.5;
    }
    if (p == kLead && m.leadGlide >= 0 && (wave & ember::pocket::AudioScheduler::kSlide)) {
        wave = (wave & ~(1023 << AudioScheduler::kGlideShift)) | (std::min(m.leadGlide, ms) << AudioScheduler::kGlideShift);
    }
    // the sound of Studio: the console's records, changed
    int nExtra = 0;
    std::int32_t extra[6][5];
    if (m.studio && !m.exact) {
        if (p != kDrums) {
            if (P.wave > 0) wave = (wave & ~AudioScheduler::kWaveMask) | (P.wave - 1);
            if (P.octave != 0) { const double k = std::pow(2.0, P.octave); f0 = clampi(int(f0 * k), 20, 20000); f1 = clampi(int(f1 * k), 20, 20000); }
            if (P.length != 100.0) ms = clampi(int(ms * P.length * 0.01), 1, 2000);
            const std::int32_t base = wave & AudioScheduler::kWaveMask;
            if (P.voices > 1) {
                const double d1 = std::pow(2.0, P.detune / 1200.0), d2 = 1.0 / d1;
                const std::int32_t v2 = std::max(1, int(std::lround(vol * 0.7)));
                extra[nExtra][0] = base; extra[nExtra][1] = clampi(int(f0 * d1), 20, 20000); extra[nExtra][2] = clampi(int(f1 * d1), 20, 20000); extra[nExtra][3] = ms; extra[nExtra][4] = v2; ++nExtra;
                if (P.voices > 2) { extra[nExtra][0] = base; extra[nExtra][1] = clampi(int(f0 * d2), 20, 20000); extra[nExtra][2] = clampi(int(f1 * d2), 20, 20000); extra[nExtra][3] = ms; extra[nExtra][4] = v2; ++nExtra; }
                vol = v2;
            }
            if (P.sub > 0) {
                const std::int32_t sv = int(std::lround(vol * P.sub * 0.01));
                if (sv > 0) { extra[nExtra][0] = 2; extra[nExtra][1] = clampi(f0 / 2, 20, 20000); extra[nExtra][2] = clampi(f1 / 2, 20, 20000); extra[nExtra][3] = ms; extra[nExtra][4] = sv; ++nExtra; }
            }
        } else {
            const double k = std::pow(2.0, m.kitTune / 12.0) * (m.kit == 2 ? 0.8 : m.kit == 1 ? 1.15 : 1.0);
            if (k != 1.0) { f0 = clampi(int(f0 * k), 20, 20000); f1 = clampi(int(f1 * k), 20, 20000); }
            if (m.kit == 1) ms = std::max(1, int(ms * 0.6)); else if (m.kit == 2) ms = clampi(int(ms * 1.3), 1, 2000);
            const double kg = m.kitGain[clampi(rec.sub, 0, 2)];
            vol = clampi(int(std::lround(vol * kg)), 0, 15);
        }
    }
    const bool toExact = m.exact;
    if (!P.audible) {}                               // a part at its floor: no sound, but its notes still go out as MIDI
    else if (toExact) { if (p != kChords) queueRec(m, p, wave, f0, f1, ms, vol, true); }
    else if (vol > 0) {
        queueRec(m, p, wave, f0, f1, ms, vol, false);
        for (int i = 0; i < nExtra; ++i) m.part[p].port.queue(extra[i]);
    }
    // the filter's envelope restarts on every note but a slide
    if (p != kDrums && !rec.slide) m.part[p].envLevel = 1.0;
    // the notes that go out as MIDI
    if (m.midiOn && vol > 0) {
        const int chan = chanOf(p);
        const double gap = 20.0 / std::max(stepMs, 1e-6);
        if (p == kLead && rec.slide) {
            for (Pending& n : m.offs) if (n.part == kLead) n.endPos = std::min(n.endPos, pos + 10.0 / std::max(stepMs, 1e-6));
        }
        const int vel = clampi(int(std::lround(rec.vol * 127.0 / 15.0)), 1, 127);
        midiPush(r, sample, true, chan, rec.midi, vel);
        double end = pos + lenSteps - (rec.hold ? 0.0 : gap);
        if (end < pos + 0.05) end = pos + 0.05;
        if (m.offs.size() < m.offs.capacity()) m.offs.push_back(Pending{end, chan, rec.midi, p});
    }
}

void applyToSeq(Engine::Impl& m) {
    int t = m.transposeP;
    if (m.keysMode == kKeysKey || m.keysMode == kKeysTranspose) t += m.keyShift;
    m.seq.setTranspose(clampi(t, -24, 24));
    m.seq.setModeOverride(m.modeSel == 0 ? -1 : m.modeSel - 1);
    m.seq.setSection(m.sectionSel == 0 ? -1 : m.sectionSel - 1);
    for (int l = 0; l < 4; ++l) m.seq.setVaryOff(l, !m.part[l == 3 ? kDrums : l].varyOn);
}

std::int64_t passSteps(const TuneInfo& ti) { return std::int64_t(ti.passBars) * 16; }

} // namespace

// ====================================================================================================================
void Engine::process(const Block& b) noexcept {
    Impl& m = *d_;
    midiN_ = 0;
    const int frames = b.frames;
    for (int bus = 0; bus < kBuses; ++bus)
        for (int c = 0; c < 2; ++c) if (b.out[bus][c] && frames > 0) std::memset(b.out[bus][c], 0, sizeof(float) * std::size_t(frames));
    if (!active_ || frames <= 0) return;
    EmberVst3::ScopedDenormalDisabler dn;
    Rt rt{m, *this, sr_, midi_, midiN_};
    m.blk = &b;
    m.blockFrames = frames;

    // the clock for this block
    const Transport& tr = b.transport;
    const bool listen = listen_.load(std::memory_order_relaxed);
    const bool enabled = m.run && !m.bypass;
    bool hostPlay = tr.valid && tr.playing;
    ClockIn cin;
    cin.rate = sr_; cin.frames = frames;
    const double tuneTempo = m.haveTune ? 900.0 / std::max(2, m.info.tps) : 120.0;
    cin.speed = m.speedIdx == kSpeedHalf ? 0.5 : (m.speedIdx == kSpeedDouble ? 2.0 : 1.0);
    bool playing = false;
    if (enabled && hostPlay) {
        playing = true;
        if (tr.positionValid) { cin.free = false; cin.ppq = tr.ppq; cin.tempo = tr.tempoValid ? tr.tempo : tuneTempo; cin.cycle = tr.cycle; cin.cycleStart = tr.cycleStart; cin.cycleEnd = tr.cycleEnd; }
        else { cin.free = true; cin.tempo = tr.tempoValid ? tr.tempo : tuneTempo; }
    } else if (enabled && listen) {
        playing = true; cin.free = true; cin.tempo = tuneTempo;
    }
    if (cin.tempo < 1.0 || cin.tempo > 999.0 || !std::isfinite(cin.tempo)) cin.tempo = 120.0;
    runningNow_.store(playing, std::memory_order_relaxed);
    if (playing && !m.prevPlaying) {                 // play starts: everything begins from the same state
        m.ex.rebuild();
        for (int p = 0; p < kParts; ++p) {
            PartState& P = m.part[p];
            P.port.rebuild();
            for (int t = 0; t < 5; ++t) for (int bk = 0; bk < 2; ++bk) { P.banks[t][bk].ring = Ring(); if (P.banks[t][bk].inst) P.banks[t][bk].inst->reset(); }
            P.phase = Phase::Steady; P.envLevel = 0; P.quiet = 0; P.lastPeak = 0;
        }
        for (int bus = 0; bus < kBuses; ++bus) for (int c = 0; c < 2; ++c) { m.comp[bus][c].init(float(sr_)); m.pre[bus][c] = Pre(); }
        m.exPad = Ring();
        for (int bus = 0; bus < kBuses; ++bus) m.safety[bus].reset_state();
        m.clock.reset();
        m.offs.clear();
        if (m.haveTune) m.seq.load(m.tune);
        m.origin = (m.startMode == kStartFromPlay && !cin.free) ? std::floor(cin.ppq / 4.0) * 4.0 : 0.0;
        m.gpos = 0;                                    // the lines of 32 samples count from here
        m.pq.clear();
        // the filters stand as the parameters say, with no fade left over from before
        for (std::size_t i = 0; i < m.act.size(); ++i) m.act[i] = staged_[i];
        refresh(m, sr_);
        for (int p = 0; p < kParts; ++p) {
            PartState& P = m.part[p];
            P.curType = P.nextType = P.desiredType; P.curBank = P.nextBank = 0; P.curEco = P.desiredEco;
            Bank& bk = P.banks[P.curType][0];
            bk.eco = P.curEco; bk.pad = P.curType == 0 ? kFilterLat : (bk.eco ? kFilterLat : 0); bk.broken = false;
            P.gL.snap(P.gL.tgt); P.gR.snap(P.gR.tgt);
        }
        m.gOut.snap(m.gOut.tgt);
    }
    if (!playing && m.prevPlaying) {                  // stopped: the notes end, the tails ring out
        notesOff(rt, 0);
        m.keyShift = 0; m.keyHeld = false;
    }
    cin.origin = m.origin;
    cin.playing = playing && m.haveTune;
    m.prevPlaying = playing;
    // a tune that arrives while nothing plays (or before there was one) takes over at once
    if (m.haveIncoming && (!m.haveTune || !playing)) {
        m.tune = m.incoming; m.haveIncoming = false; m.incomingNow = false; m.haveTune = m.tune.valid;
        tuneInfo(m.tune, m.info);
        m.seq.load(m.tune);
        cin.playing = playing && m.haveTune;
    }
    // parameter events: they are applied on the next line of 32 samples, counted from the start of play
    for (int i = 0; i < b.npev; ++i) if (m.pq.size() < m.pq.capacity()) m.pq.push_back(QueuedParam{m.gpos + b.pev[i].sample, b.pev[i].index, b.pev[i].norm});
    m.clock.begin(cin);
    m.haveEv = m.clock.next(m.ev);
    // the pending ends of notes: dropped when the clock jumps (the Jump event does it)
    int ki = 0;
    int c = 0;
    const int nk = b.nkeys;
    while (c < frames) {
        // 1. the line: parameters in force, the filters' envelopes
        if (((m.gpos + c) & (kLine - 1)) == 0) {
            bool ch = m.dirty;
            for (std::size_t i = 0; i < m.act.size(); ++i) if (m.act[i] != staged_[i]) { m.act[i] = staged_[i]; ch = true; }
            std::size_t keep = 0;
            for (std::size_t q = 0; q < m.pq.size(); ++q) {
                if (m.pq[q].abs <= m.gpos + c) {
                    if (m.pq[q].index < m.act.size()) { m.act[m.pq[q].index] = params()[m.pq[q].index].toPlain(m.pq[q].norm); staged_[m.pq[q].index] = m.act[m.pq[q].index]; ch = true; }
                } else m.pq[keep++] = m.pq[q];
            }
            m.pq.resize(keep);
            if (ch) {
                const bool wasMidi = m.midiOn;
                refresh(m, sr_);
                if (wasMidi && !m.midiOn) { m.midiOn = true; notesOff(rt, c); m.midiOn = false; }   // MIDI Out switched off: the notes still sounding end first
            }
            for (int p = 0; p < kParts; ++p) m.part[p].envLevel *= m.part[p].envDecayK;
            const bool ex = m.exact;
            exactNow_.store(ex, std::memory_order_relaxed);
        }
        // 2. keys
        while (ki < nk && b.keys[ki].sample <= c) {
            const KeyEvent& k = b.keys[ki++];
            if (k.on) {
                if (m.keysMode == kKeysKey && m.haveTune) { int s = ((k.pitch % 12) - m.info.key + 12) % 12; if (s > 5) s -= 12; m.keyShift = s; m.keyHeld = true; }
                else if (m.keysMode == kKeysTranspose) { m.keyShift = clampi(k.pitch - 60, -24, 24); m.keyHeld = true; }
            }
        }
        // 3. clock events due
        while (m.haveEv && m.ev.sample <= c) {
            const ClockEvent& e = m.ev;
            if (e.kind == ClockEvent::Jump) {
                notesOff(rt, c);
                m.ex.clear();
                for (int p = 0; p < kParts; ++p) m.part[p].port.clear();
                m.seq.seek(e.step);
                stepNow_.store(e.step, std::memory_order_relaxed);
            } else if (e.kind == ClockEvent::Step) {
                refresh(m, sr_);
                // a new tune takes over where the Change parameter says
                if (m.haveIncoming) {
                    bool take = m.incomingNow || m.changeMode == kChangeAtOnce;
                    if (!take) {
                        if (m.changeMode == kChangeNextBar) take = (e.step % 16) == 0;
                        else take = (e.step % passSteps(m.info)) == 0;
                    }
                    if (take) {
                        m.tune = m.incoming; m.haveIncoming = false; m.incomingNow = false; m.haveTune = m.tune.valid;
                        tuneInfo(m.tune, m.info);
                        m.seq.load(m.tune);
                        m.seq.seek(e.step);
                    }
                }
                applyToSeq(m);
                Rec recs[16];
                const int n = m.seq.step(recs);
                m.clock.setTicks(m.seq.ticks());
                stepNow_.store(e.step, std::memory_order_relaxed);
                sectionNow_.store(m.seq.section(), std::memory_order_relaxed);
                stepInSecNow_.store(m.seq.stepInSection(), std::memory_order_relaxed);
                for (int i = 0; i < n; ++i) { emit(rt, recs[i], c, double(e.step), m.seq.ticks(), m.seq.arpTicks()); notes_[recs[i].part % kParts].fetch_add(1, std::memory_order_relaxed); }
            } else {
                Rec rec[2];
                const int n = m.seq.tick(rec);
                for (int i = 0; i < n; ++i) { emit(rt, rec[i], c, double(e.step) + double(e.tick) / double(std::max(1, m.seq.ticks())), m.seq.ticks(), m.seq.arpTicks()); notes_[rec[i].part % kParts].fetch_add(1, std::memory_order_relaxed); }
            }
            m.haveEv = m.clock.next(m.ev);
        }
        // 4. notes that end
        {
            std::size_t keep = 0;
            for (std::size_t q = 0; q < m.offs.size(); ++q) {
                const int s = m.clock.sampleOfPos(m.offs[q].endPos);
                if (s <= c) midiPush(rt, c, false, m.offs[q].chan, m.offs[q].pitch, 0);
                else m.offs[keep++] = m.offs[q];
            }
            m.offs.resize(keep);
        }
        // 5. how far to render
        int nb = std::min(frames, c + kSpan);
        nb = std::min(nb, c + kLine - int((m.gpos + c) & (kLine - 1)));
        if (m.haveEv) nb = std::min(nb, std::max(m.ev.sample, c + 1));
        if (ki < nk) nb = std::min(nb, std::max(b.keys[ki].sample, c + 1));
        for (const Pending& n : m.offs) { const int s = m.clock.sampleOfPos(n.endPos); if (s > c && s < nb) nb = s; }
        const int n = nb - c;

        // ---- render [c, nb): the voices, the filters, the mix, the compressor, the safety stage
        const bool exact = m.exact;
        for (int bus = 0; bus < kBuses; ++bus) { std::memset(m.busL[bus], 0, sizeof(float) * std::size_t(n)); std::memset(m.busR[bus], 0, sizeof(float) * std::size_t(n)); }
        if (exact) {
            m.ex.render(m.scr, n);
            delayThrough(m.exPad, m.exPadLen, m.scr, m.scr, n);
            std::memcpy(m.busL[0], m.scr, sizeof(float) * std::size_t(n));
            std::memcpy(m.busR[0], m.scr, sizeof(float) * std::size_t(n));
            for (int p = 0; p < kParts; ++p) m.part[p].port.render(m.pb[p], n);     // leftovers of a path just left end quietly (no output)
        } else {
            for (int p = 0; p < kParts; ++p) {
                PartState& P = m.part[p];
                P.port.render(m.pb[p], n);
                filterPart(m, p, m.pb[p], m.pf[p], n, sr_, traps_);
                const int bus = (m.separate && b.out[1 + p][0]) ? 1 + p : 0;
                float* L = m.busL[bus]; float* R = m.busR[bus];
                for (int i = 0; i < n; ++i) {
                    const double gl = P.gL.step(m.smoothA), gr = P.gR.step(m.smoothA);
                    L[i] += float(m.pf[p][i] * gl);
                    R[i] += float(m.pf[p][i] * gr);
                }
            }
            for (int bus = 0; bus < kBuses; ++bus) {
                if (!(bus == 0 || (m.separate && b.out[bus][0]))) continue;
                for (int ch = 0; ch < 2; ++ch) {
                    float* x = ch == 0 ? m.busL[bus] : m.busR[bus];
                    if (!m.studio) for (int i = 0; i < n; ++i) x[i] = m.comp[bus][ch].process(x[i]);
                    else for (int i = 0; i < n; ++i) x[i] = preStep(m.pre[bus][ch], m.compPre, x[i]);
                }
            }
        }
        // output gain and the safety stage of every bus in use
        for (int i = 0; i < n; ++i) m.go[i] = m.gOut.step(m.smoothA);
        for (int bus = 0; bus < kBuses; ++bus) {
            if (!b.out[bus][0] || !b.out[bus][1]) continue;
            const bool used = bus == 0 ? true : m.separate;
            for (int i = 0; i < n; ++i) {
                const double go = m.go[i];
                double fr[2] = {used ? double(m.busL[bus][i]) : 0.0, used ? double(m.busR[bus][i]) : 0.0};
                if (go != 1.0) { fr[0] *= go; fr[1] *= go; }
                if (m.bypass) { fr[0] = fr[1] = 0.0; }
                double fo[2];
                m.safety[bus].frame<double>(fr, fo);
                b.out[bus][0][c + i] = float(fo[0]);
                b.out[bus][1][c + i] = float(fo[1]);
            }
        }
        c = nb;
    }
    m.clock.end();
    m.gpos += frames;
    // a level for the flame
    double pk = 0;
    for (int bus = 0; bus < kBuses; ++bus) {
        double bp = 0;
        if (b.out[bus][0]) for (int i = 0; i < frames; ++i) bp = std::max(bp, double(std::fabs(b.out[bus][0][i])));
        peaks_[bus] = bp; pk = std::max(pk, bp);
    }
    meter_.store(pk, std::memory_order_relaxed);
}

} // namespace hb
