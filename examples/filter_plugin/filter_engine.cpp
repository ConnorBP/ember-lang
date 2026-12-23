#include "filter_engine.hpp"
#include "cpu_clock.hpp"

#include "denormal_guard.hpp"
#include "ext_audio.hpp"
#include "script_host.hpp"

#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace fp {

namespace {

constexpr int kPadRing = 64;       // >= kSlotLatency
constexpr int kDryRing = 128;      // >= kFilterLatency
constexpr std::int64_t kBudget = 1LL << 44;   // built-in filters are trusted: the budget only stops a bug

template <class T> struct Ring {
    T v[2][kDryRing] {};
    int w {0};
};

template <class T> struct Scratch {
    std::vector<T> store;
    T* p[8][2] {};
    void alloc(int n) {
        store.assign(std::size_t(8) * 2 * std::size_t(n), T(0));
        for (int b = 0; b < 8; ++b) for (int c = 0; c < 2; ++c) p[b][c] = store.data() + (std::size_t(b) * 2 + std::size_t(c)) * std::size_t(n);
    }
};

struct Smooth {
    double cur {0}, tgt {0};
    void set(double t) { tgt = t; }
    void snap(double v) { cur = tgt = v; }
    double step(double a) { cur += (tgt - cur) * a; if (std::fabs(tgt - cur) < 1e-10) cur = tgt; return cur; }
    bool settled() const { return cur == tgt; }
};

double dbToLin(double db) { return std::pow(10.0, db / 20.0); }

} // namespace

struct Engine::Impl {
    struct Bank {
        std::unique_ptr<aot::Instance> inst;
        ScriptRunner* runner {nullptr};      // bank 5 only: the player's script, owned here, given back to the host when replaced
        std::array<float, 32> pv {};
        int type {0};
        bool eco {false};
        bool broken {false};
        int slow {0};                        // windows of sound in a row that cost more than a slot may spend
        double debt {0};                     // seconds the script has run beyond the length of its sound (leaky bucket, never below 0)
        double accDur {0}, accUnits {0};     // the units window being added up: seconds of sound, units
        std::uint64_t stoppedVer {0};        // the script version that was stopped: it stays stopped when the slot is switched back to
        std::uint64_t runnerVer {0};
        int pad {kSlotLatency};
        Ring<float> ring32;
        Ring<double> ring64;
        void clearRings() { ring32 = Ring<float>(); ring64 = Ring<double>(); }
    };
    enum class Phase { Steady, Warm, Fade };
    struct Slot {
        Bank banks[6][2];
        int curType {0}, curBank {0};
        bool curEco {false};
        Phase phase {Phase::Steady};
        int nextType {0}, nextBank {0};
        bool nextEco {false};
        int counter {0}, fadePos {0};
        std::array<double, kSlotParamCount> plain {};
    };
    Slot slot[kSlots];
    Ring<float> dry32;
    Ring<double> dry64;
    Scratch<float> s32;
    Scratch<double> s64;
    Smooth gIn, gOut, mix, byp;
    double smoothA {0.01};
    int warmN {240}, fadeN {960};
    int quiet {0};
    double lastPeak {0};
    int desiredType[kSlots] {};
    bool desiredEco[kSlots] {};
    double lastSlotPlainDirty {0};
};

Engine::Engine() : impl_(new Impl) {
    for (auto& a : shownType_) a.store(0);
    for (std::size_t i = 0; i < params().size(); ++i) plain_[i] = params()[i].def;
}
Engine::~Engine() = default;

bool Engine::activate(double sampleRate, int channels) {
    deactivate();
    if (channels < 1 || channels > 2 || sampleRate < 100.0 || sampleRate > 1.0e8) return false;
    sr_ = sampleRate; channels_ = channels;
    Impl& m = *impl_;
    m.s32.alloc(kChunk); m.s64.alloc(kChunk);
    m.dry32 = Ring<float>(); m.dry64 = Ring<double>();
    m.smoothA = 1.0 - std::exp(-1.0 / (0.005 * sr_));
    m.warmN = std::max(1, int(0.005 * sr_));
    m.fadeN = std::max(1, int(0.020 * sr_));
    m.quiet = 0; m.lastPeak = 0;
    safety_.prepare(sr_, channels_);
    for (int s = 0; s < kSlots; ++s) {
        Impl::Slot& sl = m.slot[s];
        sl.phase = Impl::Phase::Steady;
        for (int t = 0; t < 6; ++t)
            for (int b = 0; b < 2; ++b) {
                Impl::Bank& bk = sl.banks[t][b];
                bk.type = t; bk.broken = false; bk.pad = kSlotLatency; bk.clearRings();
                if (t > 0 && t < 5) {
                    bk.inst = std::make_unique<aot::Instance>(*filterInfo(t));
                    if (!bk.inst->ok()) { deactivate(); return false; }
                }
            }
    }
    // the first filter of each slot is in place from the start (no fade): its parameters come from plain_
    for (std::size_t i = 0; i < params().size(); ++i) setNormalized(i, params()[i].toNorm(plain_[i]));
    for (int s = 0; s < kSlots; ++s) {
        Impl::Slot& sl = m.slot[s];
        sl.curType = m.desiredType[s]; sl.curEco = m.desiredEco[s]; sl.curBank = 0;
        Impl::Bank& bk = sl.banks[sl.curType][0];
        bk.eco = sl.curEco; bk.pad = sl.curType == 0 ? kSlotLatency : (sl.curEco ? kSlotLatency : 0);
        shownType_[s].store(sl.curType, std::memory_order_relaxed);
    }
    m.gIn.snap(m.gIn.tgt); m.gOut.snap(m.gOut.tgt); m.mix.snap(m.mix.tgt); m.byp.snap(m.byp.tgt);
    active_ = true;
    return true;
}

void Engine::deactivate() {
    active_ = false;
    Impl& m = *impl_;
    for (int s = 0; s < kSlots; ++s)
        for (int t = 0; t < 6; ++t) for (int b = 0; b < 2; ++b) {
            Impl::Bank& bk = m.slot[s].banks[t][b];
            bk.inst.reset();
            if (bk.runner) { if (host_) host_->giveBack(s, bk.runner); bk.runner = nullptr; }
        }
    asleep_.store(false);
}

void Engine::setNormalized(std::size_t index, double norm) noexcept {
    const auto& l = params();
    if (index >= l.size()) return;
    const double p = l[index].toPlain(norm);
    plain_[index] = p;
    Impl& m = *impl_;
    switch (l[index].id) {
    case kBypass: m.byp.set(p >= 0.5 ? 1.0 : 0.0); return;
    case kInput: m.gIn.set(dbToLin(p)); return;
    case kOutput: m.gOut.set(dbToLin(p)); return;
    case kMix: m.mix.set(p * 0.01); return;
    case kLimOn: case kCeiling: case kRelease: return;       // read by the safety stage each chunk
    default: break;
    }
    // quality or a slot parameter
    const bool autoGood = sr_ < 80000.0;
    const int q = int(plain_[paramIndex(kQuality)]);
    const bool eco = q == kQualityEco || (q == kQualityAuto && !autoGood);
    for (int s = 0; s < kSlots; ++s) {
        const std::size_t base = paramIndex(slotId(s, 0));
        for (std::size_t k = 0; k < kSlotParamCount; ++k) m.slot[s].plain[k] = plain_[base + k];
        int t = int(m.slot[s].plain[0]);
        if (t == kFilterMyScript) t = 5;                  // the player's script (bank 5)
        else if (t < 0 || t > kFilterSquelch) t = 0;      // the reserved positions: nothing
        m.desiredType[s] = t;
        m.desiredEco[s] = eco;
    }
}

// ---- the audio path --------------------------------------------------------------------------------------------

namespace {
template <class T> Ring<T>& bankRing(Engine::Impl::Bank& b);
template <> Ring<float>& bankRing<float>(Engine::Impl::Bank& b) { return b.ring32; }
template <> Ring<double>& bankRing<double>(Engine::Impl::Bank& b) { return b.ring64; }
template <class T> Ring<T>& dryRing(Engine::Impl& m);
template <> Ring<float>& dryRing<float>(Engine::Impl& m) { return m.dry32; }
template <> Ring<double>& dryRing<double>(Engine::Impl& m) { return m.dry64; }
template <class T> Scratch<T>& scratch(Engine::Impl& m);
template <> Scratch<float>& scratch<float>(Engine::Impl& m) { return m.s32; }
template <> Scratch<double>& scratch<double>(Engine::Impl& m) { return m.s64; }

template <class T> bool callFilter(aot::Instance& i, ember::ext_audio::AudioContext& c, int n);
template <> bool callFilter<float>(aot::Instance& i, ember::ext_audio::AudioContext& c, int n) { return i.process32(c, n, kBudget); }
template <> bool callFilter<double>(aot::Instance& i, ember::ext_audio::AudioContext& c, int n) { return i.process64(c, n, kBudget); }
} // namespace

// One call of the player's script: a copy of the input in its own buffers (the script works in place), the call under its
// budget, then a check of what came out. A number that is not finite, or beyond +-4, stops the script.
template <class T>
static bool runScript(ScriptRunner& r, const double*, const T* const* ip, T* const* fo, int n, int nch, std::int64_t rate, float* pv) {
    static_assert(sizeof(T) == 4 || sizeof(T) == 8, "");
    ember::ext_audio::AudioContext c;
    c.sample_rate = rate; c.block_size = n; c.num_input_channels = nch; c.num_output_channels = nch;
    c.parameter_count = std::int64_t(r.params().size()); c.parameter_values_ptr = reinterpret_cast<std::int64_t>(pv);
    c.sample_precision = 32;
    const bool wide = sizeof(T) == 8 && r.hasF64();
    float* fp[2] = {nullptr, nullptr};
    const void* inp[2];
    void* outp[2];
    if (sizeof(T) == 8 && !wide) {
        if (r.conv.size() < std::size_t(2) * std::size_t(n)) return false;   // never allocates here: sized for kChunk
        for (int ch = 0; ch < nch; ++ch) {
            fp[ch] = r.conv.data() + std::size_t(ch) * std::size_t(n);
            for (int i = 0; i < n; ++i) fp[ch][i] = float(ip[ch][i]);
        }
        inp[0] = fp[0]; inp[1] = fp[1]; outp[0] = fp[0]; outp[1] = fp[1];
    } else {
        for (int ch = 0; ch < nch; ++ch) { for (int i = 0; i < n; ++i) fo[ch][i] = ip[ch][i]; inp[ch] = fo[ch]; outp[ch] = fo[ch]; }
        if (nch == 1) { inp[1] = inp[0]; outp[1] = outp[0]; }
    }
    if (nch == 1) { inp[1] = inp[0]; outp[1] = outp[0]; }
    c.input_buffer_ptr = reinterpret_cast<std::int64_t>(inp); c.output_buffer_ptr = reinterpret_cast<std::int64_t>(outp);
    c.sample_precision = wide ? 64 : 32;
    const bool ok = wide ? r.process64(c, n) : r.process32(c, n);
    if (!ok) return false;
    for (int ch = 0; ch < nch; ++ch) {
        for (int i = 0; i < n; ++i) {
            double y = (sizeof(T) == 8 && !wide) ? double(fp[ch][i]) : double(fo[ch][i]);
            if (!(y == y) || std::fabs(y) > 1.0e6) return false;
            if (y > 4.0) y = 4.0; else if (y < -4.0) y = -4.0;
            fo[ch][i] = T(y);
        }
    }
    return true;
}

// Delay `in` by `d` samples through the ring (d may be 0); in and out may be the same buffer.
template <class T>
static void delayThrough(Ring<T>& r, int ringLen, int d, int nch, const T* const* in, T* const* out, int n) {
    for (int i = 0; i < n; ++i) {
        const int w = r.w;
        const int rd = (w - d + ringLen * 4) % ringLen;
        for (int c = 0; c < nch; ++c) {
            const T x = in[c][i];
            r.v[c][w] = x;
            out[c][i] = d == 0 ? x : r.v[c][rd];
        }
        r.w = (w + 1) % ringLen;
    }
}

template <class T>
void Engine::runChunk(const T* const* in, T* const* out, int n) noexcept {
    Impl& m = *impl_;
    Scratch<T>& sc = scratch<T>(m);
    const int nch = channels_;
    T* x[2] = {sc.p[0][0], sc.p[0][1]};     // after the input gain
    T* y[2] = {sc.p[1][0], sc.p[1][1]};     // after slot A
    T* z[2] = {sc.p[2][0], sc.p[2][1]};     // after slot B
    T* d70[2] = {sc.p[3][0], sc.p[3][1]};   // the dry signal, delayed to line up
    T* ta[2] = {sc.p[4][0], sc.p[4][1]};
    T* tb[2] = {sc.p[5][0], sc.p[5][1]};
    T* tc[2] = {sc.p[6][0], sc.p[6][1]};

    // the dry path: a ring of kTotalLatency samples
    {
        Ring<T>& dr = dryRing<T>(m);
        const T* ip[2] = {in[0], nch > 1 ? in[1] : in[0]};
        delayThrough<T>(dr, kDryRing, kFilterLatency, nch, ip, d70, n);
    }
    // input gain (smoothed per sample; exactly 1.0 stays exact)
    bool silentIn = true;
    for (int i = 0; i < n; ++i) {
        const double g = m.gIn.step(m.smoothA);
        for (int c = 0; c < nch; ++c) {
            const T v = in[c][i];
            if (v != T(0)) silentIn = false;
            x[c][i] = g == 1.0 ? v : T(double(v) * g);
        }
    }

    // sleep: nothing to say when the input is silent and the output has been quiet for 100 ms
    const bool steady = m.slot[0].phase == Impl::Phase::Steady && m.slot[1].phase == Impl::Phase::Steady;
    if (silentIn && steady && m.lastPeak < 1e-7) m.quiet += n; else m.quiet = 0;
    const bool sleeping = m.quiet >= int(0.1 * sr_);
    asleep_.store(sleeping, std::memory_order_relaxed);

    const T* cur[2] = {x[0], x[1]};
    T* slotOut[kSlots][2] = {{y[0], y[1]}, {z[0], z[1]}};
    if (sleeping) {
        for (int c = 0; c < nch; ++c) { std::memset(z[c], 0, sizeof(T) * std::size_t(n)); }
    } else {
        for (int s = 0; s < kSlots; ++s) {
            Impl::Slot& sl = m.slot[s];
            T* so[2] = {slotOut[s][0], slotOut[s][1]};
            // a new choice starts only when no fade is running
            if (sl.phase == Impl::Phase::Steady) {
                const int nt = m.desiredType[s];
                const bool scriptNow = nt == 5 && host_ && host_->ready(s);
                // A script has one runner, so a change of quality cannot fade between two copies of it: the new quality is
                // handed to the running script in place (it sees the Quality parameter change at once).
                if (nt == 5 && sl.curType == 5 && m.desiredEco[s] != sl.curEco) { sl.banks[5][sl.curBank].eco = m.desiredEco[s]; sl.curEco = m.desiredEco[s]; }
                const bool newScript = scriptNow && (sl.curType != 5 || host_->version(s) != sl.banks[5][sl.curBank].runnerVer);
                if (nt != sl.curType || (sl.curType != 0 && sl.curType != 5 && m.desiredEco[s] != sl.curEco) || newScript) {
                    int nb = 0;
                    if (nt == sl.curType) nb = 1 - sl.curBank;
                    else if (nt == 5 && host_) {
                        // coming back to a script: the bank that still holds the version the page shows (if any)
                        for (int b = 0; b < 2; ++b) { const Impl::Bank& cand = sl.banks[5][b]; if (cand.runner && cand.runnerVer == host_->version(s)) nb = b; }
                    }
                    Impl::Bank& bk = sl.banks[nt][nb];
                    bool go = true;
                    if (nt == 5) {
                        if (ScriptRunner* r = scriptNow ? host_->take(s) : nullptr) {
                            if (bk.runner) host_->giveBack(s, bk.runner);
                            bk.runner = r; bk.runnerVer = r->ver;
                        } else if (nt == sl.curType) go = false;     // nothing new to swap in
                        else if (bk.runner && (!host_ || bk.runnerVer != host_->version(s))) {
                            // an old version: never play it. Hand it back and ask the worker to publish the current one again.
                            if (host_) { host_->giveBack(s, bk.runner); host_->republish(s); }
                            bk.runner = nullptr; bk.runnerVer = 0;
                        }
                        if (go && bk.runner) {
                            bk.pad = std::max(0, kSlotLatency - std::min(bk.runner->lat, kMaxScriptLatency));
                            scriptLat_[s].store(std::min(bk.runner->lat, kMaxScriptLatency), std::memory_order_relaxed);
                        }
                    }
                    if (go) {
                        bk.broken = nt == 5 && bk.runner && bk.stoppedVer != 0 && bk.runnerVer == bk.stoppedVer;   // a stopped script stays stopped
                        bk.slow = 0; bk.debt = bk.accDur = bk.accUnits = 0; bk.clearRings(); bk.eco = m.desiredEco[s];
                        if (nt != 5) bk.pad = nt == 0 ? kSlotLatency : (bk.eco ? kSlotLatency : 0);
                        else if (!bk.runner) bk.pad = kSlotLatency;
                        if (bk.inst) bk.inst->reset();
                        if (bk.runner) bk.runner->reset();
                        sl.nextType = nt; sl.nextBank = nb; sl.nextEco = m.desiredEco[s];
                        sl.phase = Impl::Phase::Warm; sl.counter = m.warmN; sl.fadePos = 0;
                    }
                }
            }
            // run one bank over [off, off+len): the filter, then its padding delay
            auto runBank = [&](Impl::Bank& bk, const T* const* bin, T* const* bout, int off, int len) {
                const T* ip[2] = {bin[0] + off, bin[nch > 1 ? 1 : 0] + off};
                T* op[2] = {bout[0] + off, bout[nch > 1 ? 1 : 0] + off};
                if (bk.type == 5) {
                    if (!bk.runner || bk.broken) {
                        delayThrough<T>(bankRing<T>(bk), kPadRing, bk.runner ? kSlotLatency : kSlotLatency, nch, ip, op, len);
                        return;
                    }
                    ScriptRunner& r = *bk.runner;
                    r.values(sl.plain.data(), bk.eco, bk.pv.data());
                    T* fo[2] = {tc[0], tc[1]};
                    const double tc0 = workSeconds();
                    const bool ran = runScript<T>(r, sl.plain.data(), ip, fo, len, nch, std::int64_t(sr_), bk.pv.data());
                    const double spent = workSeconds() - tc0;
                    if (!ran) {
                        bk.broken = true; bk.stoppedVer = bk.runnerVer; traps_.fetch_add(1, std::memory_order_relaxed);
                        if (host_) host_->reportStopped(s, r.lastTrapText());
                        delayThrough<T>(bankRing<T>(bk), kPadRing, kSlotLatency, nch, ip, op, len);
                        return;
                    }
                    // What the script really costs. TIME is a leaky bucket, like the host's own buffer: each call adds the time it took beyond the
                    // length of its sound and gives back what it saved, never below zero. When the bucket holds more than a few blocks of sound
                    // (at least kMaxOverrunSeconds), the host would have run dry: the script is stopped. So the audio thread overruns for a few
                    // blocks at most, at any block size, however dear the script has become; a steady load under real time never fills it.
                    // UNITS are judged over windows of kLoadWindowSeconds, kSlowBlocksToStop windows in a row.
                    const double dur = double(len) / sr_;
                    bk.debt = std::max(0.0, bk.debt + (spent - dur));
                    bk.accDur += dur; bk.accUnits += double(r.lastUnits());
                    bool tooSlow = bk.debt > std::max(kMaxOverrunSeconds, kOverrunBlocks * dur);
                    if (bk.accDur >= kLoadWindowSeconds) {
                        const bool over = bk.accUnits > kMaxUnitsPerSample * bk.accDur * sr_;
                        bk.accDur = bk.accUnits = 0;
                        if (over) { if (++bk.slow >= kSlowBlocksToStop) tooSlow = true; } else bk.slow = 0;
                    }
                    if (tooSlow) {
                        bk.broken = true; bk.stoppedVer = bk.runnerVer; traps_.fetch_add(1, std::memory_order_relaxed);
                        if (host_) host_->reportStopped(s, "TOO SLOW: IT TAKES LONGER THAN THE SOUND IT MAKES");
                    }
                    const T* fo2[2] = {fo[0], fo[1]};
                    delayThrough<T>(bankRing<T>(bk), kPadRing, bk.pad, nch, fo2, op, len);
                    return;
                }
                if (bk.type == 0 || bk.broken || !bk.inst) {
                    delayThrough<T>(bankRing<T>(bk), kPadRing, bk.type == 0 ? kSlotLatency : bk.pad, nch, ip, op, len);
                    return;
                }
                // the filter's own parameters from this slot's plain values
                const aot::FilterInfo& info = bk.inst->info();
                scriptValues(info, bk.type, sl.plain.data(), bk.eco, bk.pv.data());
                T* fo[2] = {tc[0], tc[1]};
                const T* fi[2] = {ip[0], ip[1]};
                T* fop[2] = {fo[0], fo[1]};
                ember::ext_audio::AudioContext c;
                c.sample_rate = std::int64_t(sr_); c.block_size = len; c.num_input_channels = nch; c.num_output_channels = nch;
                c.input_buffer_ptr = reinterpret_cast<std::int64_t>(fi); c.output_buffer_ptr = reinterpret_cast<std::int64_t>(fop);
                c.sample_precision = std::int64_t(sizeof(T) * 8);
                c.parameter_count = std::int64_t(info.param_count); c.parameter_values_ptr = reinterpret_cast<std::int64_t>(bk.pv.data());
                if (!callFilter<T>(*bk.inst, c, len)) {
                    bk.broken = true; traps_.fetch_add(1, std::memory_order_relaxed);
                    delayThrough<T>(bankRing<T>(bk), kPadRing, kSlotLatency, nch, ip, op, len);
                    return;
                }
                const T* fo2[2] = {fo[0], fo[1]};
                delayThrough<T>(bankRing<T>(bk), kPadRing, bk.pad, nch, fo2, op, len);
            };
            int pos = 0;
            while (pos < n) {
                int len = n - pos;
                if (sl.phase == Impl::Phase::Steady) {
                    runBank(sl.banks[sl.curType][sl.curBank], cur, so, pos, len);
                } else if (sl.phase == Impl::Phase::Warm) {
                    len = std::min(len, sl.counter);
                    runBank(sl.banks[sl.curType][sl.curBank], cur, so, pos, len);
                    T* wo[2] = {ta[0], ta[1]};
                    runBank(sl.banks[sl.nextType][sl.nextBank], cur, wo, pos, len);   // heard by nobody
                    sl.counter -= len;
                    if (sl.counter == 0) { sl.phase = Impl::Phase::Fade; sl.fadePos = 0; }
                } else {
                    len = std::min(len, m.fadeN - sl.fadePos);
                    T* oa[2] = {ta[0], ta[1]};
                    T* ob[2] = {tb[0], tb[1]};
                    runBank(sl.banks[sl.curType][sl.curBank], cur, oa, pos, len);
                    runBank(sl.banks[sl.nextType][sl.nextBank], cur, ob, pos, len);
                    for (int i = 0; i < len; ++i) {
                        const double w = double(sl.fadePos + i + 1) / double(m.fadeN);
                        for (int c = 0; c < nch; ++c) so[c][pos + i] = T((1.0 - w) * double(oa[c][pos + i]) + w * double(ob[c][pos + i]));
                    }
                    sl.fadePos += len;
                    if (sl.fadePos >= m.fadeN) {
                        sl.curType = sl.nextType; sl.curBank = sl.nextBank; sl.curEco = sl.nextEco;
                        sl.phase = Impl::Phase::Steady;
                        shownType_[s].store(sl.curType, std::memory_order_relaxed);
                    }
                }
                pos += len;
            }
            cur[0] = so[0]; cur[1] = so[nch > 1 ? 1 : 0];
        }
    }

    // output gain, mix, bypass, then the safety stage (its settings come from the parameters; in bypass the limiter and
    // the DC servo rest so the plugin is transparent, the non-finite guard stays on)
    safety_.set(plain_[paramIndex(kLimOn)] >= 0.5 && m.byp.tgt < 0.5, plain_[paramIndex(kCeiling)], plain_[paramIndex(kRelease)]);
    double peak = 0;
    for (int i = 0; i < n; ++i) {
        const double go = m.gOut.step(m.smoothA), mx = m.mix.step(m.smoothA), by = m.byp.step(m.smoothA);
        const bool exact = go == 1.0 && mx == 1.0 && by == 0.0;
        T fr[2] = {T(0), T(0)}, fo[2] = {T(0), T(0)};
        for (int c = 0; c < nch; ++c) {
            T wet = sleeping ? T(0) : cur[c][i];
            if (exact) { fr[c] = wet; }
            else {
                const double w = double(wet) * go;
                const double mixed = w * mx + double(d70[c][i]) * (1.0 - mx);
                fr[c] = T(mixed * (1.0 - by) + double(d70[c][i]) * by);
            }
        }
        safety_.frame<T>(fr, fo);
        for (int c = 0; c < nch; ++c) {
            out[c][i] = fo[c];
            peak = std::max(peak, std::fabs(double(fo[c])));
        }
    }
    m.lastPeak = peak;
}

template <class T>
bool Engine::run(const T* const* in, T* const* out, int frames) noexcept {
    if (!active_ || frames <= 0) return frames <= 0;
    EmberVst3::ScopedDenormalDisabler dn;
    bool allZero = true;
    int pos = 0;
    while (pos < frames) {
        const int n = std::min(kChunk, frames - pos);
        const T* ip[2] = {in[0] + pos, in[channels_ > 1 ? 1 : 0] + pos};
        T* op[2] = {out[0] + pos, out[channels_ > 1 ? 1 : 0] + pos};
        runChunk<T>(ip, op, n);
        for (int c = 0; c < channels_ && allZero; ++c)
            for (int i = 0; i < n; ++i) if (op[c][i] != T(0)) { allZero = false; break; }
        pos += n;
    }
    return allZero;
}

bool Engine::process(const float* const* in, float* const* out, int frames) noexcept { return run<float>(in, out, frames); }
bool Engine::process(const double* const* in, double* const* out, int frames) noexcept { return run<double>(in, out, frames); }

} // namespace fp
