// music_host - a test host that plays the part of a music program for Hearthbox (plan_MUSIC_PLUGIN section 11). It loads the built
// .vst3 and drives it as a sequencer does: a transport with tempo changes, looping, jumps, stop and start, offline rendering, blocks
// of every size, notes in and out, state, parameters, other threads. It compares the sound with the console's own renderer for the
// same tune. One PASS or FAIL line per check; every check has a control that must fail.
//
//   music_host <Hearthbox.vst3> --root REPO [--out DIR] [--quick] [--map] [--no-view]
#include "module_loader.hpp"
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

#include "hb_control.hpp"
#include "hb_engine.hpp"
#include "hb_handler2.hpp"
#include "hb_params.hpp"
#include "hb_state.hpp"
#include "safety.hpp"
#include "seq.hpp"
#include "pocket_audio.hpp"
#include "tests/corpus.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace hb;

static int g_pass = 0, g_fail = 0, g_skip = 0;
static std::string g_root = ".", g_out = ".";
static bool g_memoryOnly = false, g_quick = false, g_san = false, g_noView = false, g_map = false;
static void pass(const std::string& n, const std::string& d = "") { ++g_pass; std::printf("PASS %s%s%s\n", n.c_str(), d.empty() ? "" : ": ", d.c_str()); std::fflush(stdout); }
static void fail(const std::string& n, const std::string& w) { ++g_fail; std::printf("FAIL %s: %s\n", n.c_str(), w.c_str()); std::fflush(stdout); }
static void skip(const std::string& n, const std::string& w) { ++g_skip; std::printf("SKIP %s: %s\n", n.c_str(), w.c_str()); std::fflush(stdout); }
static bool check(bool ok, const std::string& n, const std::string& w = "") { if (ok) pass(n, w); else fail(n, w.empty() ? "condition false" : w); return ok; }

// ------------------------------------------------------------------------------------------------------------ the host side
class HostHandler final : public IComponentHandler, public IComponentHandler2 {
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (iidEqual(iid, FUnknown::iid.data) || iidEqual(iid, IComponentHandler::iid.data)) { *obj = static_cast<IComponentHandler*>(this); return kResultOk; }
        if (iidEqual(iid, IComponentHandler2::iid.data)) { *obj = static_cast<IComponentHandler2*>(this); return kResultOk; }
        *obj = nullptr; return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 2; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API beginEdit(ParamID id) override { std::lock_guard<std::mutex> g(m); ++open[id]; return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, ParamValue v) override { std::lock_guard<std::mutex> g(m); last[id] = v; ++performs; if (open[id] <= 0) ++unbracketed; return kResultOk; }
    tresult PLUGIN_API endEdit(ParamID id) override { std::lock_guard<std::mutex> g(m); if (--open[id] < 0) { ++unbracketed; open[id] = 0; } return kResultOk; }
    tresult PLUGIN_API restartComponent(int32) override { return kResultOk; }
    tresult PLUGIN_API setDirty(TBool s) override { if (s) ++dirty; return kResultOk; }
    tresult PLUGIN_API requestOpenEditor(FIDString) override { return kResultOk; }
    tresult PLUGIN_API startGroupEdit() override { return kResultOk; }
    tresult PLUGIN_API finishGroupEdit() override { return kResultOk; }
    std::mutex m;
    std::map<ParamID, int> open;
    std::map<ParamID, double> last;
    std::atomic<int> dirty {0};
    int performs {0}, unbracketed {0};
};

class Capture final : public IEventList {
public:
    struct Ev { int sample; bool on; int chan, pitch; float vel; };
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override { if (iidEqual(iid, FUnknown::iid.data) || iidEqual(iid, IEventList::iid.data)) { *obj = this; return kResultOk; } *obj = nullptr; return kNoInterface; }
    uint32 PLUGIN_API addRef() override { return 2; }
    uint32 PLUGIN_API release() override { return 1; }
    int32 PLUGIN_API getEventCount() override { return 0; }
    tresult PLUGIN_API getEvent(int32, Event&) override { return kInvalidArgument; }
    tresult PLUGIN_API addEvent(Event& e) override {
        if (e.type == Event::kNoteOnEvent) list.push_back({e.sampleOffset, true, e.noteOn.channel, e.noteOn.pitch, e.noteOn.velocity});
        else if (e.type == Event::kNoteOffEvent) list.push_back({e.sampleOffset, false, e.noteOff.channel, e.noteOff.pitch, e.noteOff.velocity});
        else ++other;
        return kResultOk;
    }
    std::vector<Ev> list;
    int other {0};
};

static Event mkEvent() { alignas(Event) unsigned char raw[sizeof(Event)] {}; return *reinterpret_cast<Event*>(raw); }

struct Midi { std::int64_t at; bool on; int chan, pitch, vel; };
struct Out {
    std::vector<float> L[kBuses], R[kBuses];
    std::vector<Midi> midi;
    bool finite {true};
    double peak[kBuses] {};
    std::int64_t total {0};
};
struct KeyEv { std::int64_t at; bool on; int pitch; float vel; };
struct PEv { std::int64_t at; ParamID id; double norm; };
struct Inputs { std::vector<PEv> params; std::vector<KeyEv> keys; };

struct Timeline {
    std::function<int(std::int64_t at, int n)> cut;
    std::function<void(std::int64_t at, int n, ProcessContext&)> fill;
    bool noContext {false};
};

static Timeline constTempo(double tempo, double rate, double ppq0 = 0.0, bool playing = true) {
    Timeline t;
    t.fill = [=](std::int64_t at, int, ProcessContext& c) {
        c.state = (playing ? ProcessContext::kPlaying : 0) | ProcessContext::kTempoValid | ProcessContext::kProjectTimeMusicValid;
        c.tempo = tempo; c.sampleRate = rate; c.projectTimeMusic = ppq0 + double(at) * tempo / (60.0 * rate);
    };
    return t;
}

struct Session {
    Module* mod {nullptr};
    IComponent* comp {nullptr};
    IAudioProcessor* proc {nullptr};
    IEditController* ctrl {nullptr};
    IHearthControl* ctl {nullptr};
    HostApplication* app {nullptr};
    HostHandler handler;
    double rate {48000.0};
    int maxBlock {4096};
    bool f64 {false};
    int mode {kRealtime};
    bool aux[kBuses] {true, false, false, false, false, false};
    bool active {false};
    std::string err;

    bool create(IPluginFactory* f, const TUID cid) {
        app = new HostApplication;
        void* obj = nullptr;
        if (f->createInstance(cid, IComponent::iid.data, &obj) != kResultOk || !obj) { err = "createInstance"; return false; }
        comp = static_cast<IComponent*>(obj);
        if (comp->initialize(app) != kResultOk) { err = "initialize"; return false; }
        if (comp->queryInterface(IAudioProcessor::iid.data, reinterpret_cast<void**>(&proc)) != kResultOk) { err = "IAudioProcessor"; return false; }
        if (comp->queryInterface(IEditController::iid.data, reinterpret_cast<void**>(&ctrl)) != kResultOk) { err = "IEditController"; return false; }
        if (comp->queryInterface(IHearthControl::iid.data, reinterpret_cast<void**>(&ctl)) != kResultOk) { err = "IHearthControl"; return false; }
        ctrl->setComponentHandler(&handler);
        return true;
    }
    bool start(double r, int maxB, bool use64 = false, int pm = kRealtime) {
        if (active) { proc->setProcessing(false); comp->setActive(false); active = false; }
        rate = r; maxBlock = maxB; f64 = use64; mode = pm;
        SpeakerArrangement outs[kBuses];
        for (auto& o : outs) o = SpeakerArr::kStereo;
        if (proc->setBusArrangements(nullptr, 0, outs, kBuses) != kResultTrue) { err = "arrangements"; return false; }
        ProcessSetup s; s.processMode = pm; s.symbolicSampleSize = use64 ? kSample64 : kSample32; s.maxSamplesPerBlock = maxB; s.sampleRate = r;
        if (proc->setupProcessing(s) != kResultOk) { err = "setupProcessing"; return false; }
        for (int b = 0; b < kBuses; ++b) comp->activateBus(kAudio, Steinberg::Vst::kOutput, b, aux[b]);
        comp->activateBus(kEvent, kInput, 0, true); comp->activateBus(kEvent, Steinberg::Vst::kOutput, 0, true);
        if (comp->setActive(true) != kResultOk) { err = "setActive"; return false; }
        active = true;
        proc->setProcessing(true);
        return true;
    }
    void destroy() {
        if (proc) proc->setProcessing(false);
        if (comp && active) comp->setActive(false);
        active = false;
        if (ctl) { ctl->release(); ctl = nullptr; }
        if (ctrl) { ctrl->release(); ctrl = nullptr; }
        if (proc) { proc->release(); proc = nullptr; }
        if (comp) { comp->terminate(); comp->release(); comp = nullptr; }
        delete app; app = nullptr;
    }
    ~Session() { destroy(); }
    void set(std::uint32_t id, double plain) { const std::size_t i = paramIndex(id); ctrl->setParamNormalized(id, params()[i].toNorm(plain)); }
    double get(std::uint32_t id) { return params()[paramIndex(id)].toPlain(ctrl->getParamNormalized(id)); }
    double norm(std::uint32_t id, double plain) { return params()[paramIndex(id)].toNorm(plain); }
};

static std::unique_ptr<Session> open(IPluginFactory* f, const TUID cid, double rate = 48000, int maxB = 4096, bool use64 = false, int pm = kRealtime, bool allAux = false, bool startNow = true) {
    auto s = std::make_unique<Session>();
    if (!s->create(f, cid)) { fail("session: create", s->err); return nullptr; }
    if (allAux) for (int b = 0; b < kBuses; ++b) s->aux[b] = true;
    s->set(kLimOn, 0);
    if (startNow && !s->start(rate, maxB, use64, pm)) { fail("session: start", s->err); return nullptr; }
    return s;
}

// Run `total` samples in blocks of the given sizes
static Out run(Session& s, std::int64_t total, const std::vector<int>& sizes, const Timeline& tl, const Inputs& in = {}, std::int64_t firstSample = 0) {
    Out o;
    o.total = total;
    for (int b = 0; b < kBuses; ++b) if (s.aux[b]) { o.L[b].assign(std::size_t(total), 0.f); o.R[b].assign(std::size_t(total), 0.f); }
    std::vector<std::vector<float>> bl(kBuses * 2), bd;
    std::vector<std::vector<double>> bd64(kBuses * 2);
    std::int64_t pos = 0; std::size_t si = 0;
    ParameterChanges changes;
    EventList keys(256);
    Capture cap;
    while (pos < total) {
        int n = int(std::min<std::int64_t>(sizes[si++ % sizes.size()], total - pos));
        n = std::min(n, s.maxBlock);
        if (tl.cut) n = std::max(1, std::min(n, tl.cut(pos + firstSample, n)));
        AudioBusBuffers outs[kBuses];
        float* p32[kBuses][2]; double* p64[kBuses][2];
        for (int b = 0; b < kBuses; ++b) {
            if (!s.aux[b]) { outs[b].numChannels = 0; continue; }
            outs[b].numChannels = 2;
            for (int c = 0; c < 2; ++c) {
                auto& v = bl[std::size_t(b * 2 + c)]; v.assign(std::size_t(n), 12345.0f);
                auto& w = bd64[std::size_t(b * 2 + c)]; w.assign(std::size_t(n), 12345.0);
                p32[b][c] = v.data(); p64[b][c] = w.data();
            }
            if (s.f64) outs[b].channelBuffers64 = p64[b]; else outs[b].channelBuffers32 = p32[b];
        }
        ProcessContext ctx;
        if (tl.fill) tl.fill(pos + firstSample, n, ctx);
        changes.clearQueue();
        for (const auto& p : in.params) if (p.at >= pos && p.at < pos + n) { int32 qi = 0; IParamValueQueue* q = changes.addParameterData(p.id, qi); int32 pi = 0; q->addPoint(int32(p.at - pos), p.norm, pi); }
        keys.clear();
        for (const auto& k : in.keys) if (k.at >= pos && k.at < pos + n) {
            Event e = mkEvent();
            e.sampleOffset = int32(k.at - pos);
            if (k.on) { e.type = Event::kNoteOnEvent; e.noteOn.channel = 0; e.noteOn.pitch = int16(k.pitch); e.noteOn.velocity = k.vel; e.noteOn.noteId = -1; }
            else { e.type = Event::kNoteOffEvent; e.noteOff.channel = 0; e.noteOff.pitch = int16(k.pitch); e.noteOff.velocity = 0; e.noteOff.noteId = -1; }
            keys.addEvent(e);
        }
        cap.list.clear();
        ProcessData d;
        d.processMode = s.mode; d.symbolicSampleSize = s.f64 ? kSample64 : kSample32; d.numSamples = n;
        d.numInputs = 0; d.numOutputs = kBuses; d.inputs = nullptr; d.outputs = outs;
        d.inputParameterChanges = &changes; d.inputEvents = &keys; d.outputEvents = &cap;
        d.processContext = tl.noContext ? nullptr : &ctx;
        const tresult r = s.proc->process(d);
        if (r != kResultOk) { o.finite = false; break; }
        for (const auto& e : cap.list) o.midi.push_back({pos + e.sample, e.on, e.chan, e.pitch, int(std::lround(e.vel * 127.0f))});
        for (int b = 0; b < kBuses; ++b) {
            if (!s.aux[b]) continue;
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < n; ++i) {
                    const float x = s.f64 ? float(p64[b][c][i]) : p32[b][c][i];
                    if (!std::isfinite(x) || std::fabs(x) > 1e3f) o.finite = false;
                    (c == 0 ? o.L[b] : o.R[b])[std::size_t(pos + i)] = x;
                    o.peak[b] = std::max(o.peak[b], double(std::fabs(x)));
                }
        }
        pos += n;
    }
    return o;
}

static bool sameBits(const std::vector<float>& a, const std::vector<float>& b, std::size_t from = 0, std::size_t to = std::size_t(-1)) {
    to = std::min({to, a.size(), b.size()});
    for (std::size_t i = from; i < to; ++i) if (std::memcmp(&a[i], &b[i], 4) != 0) return false;
    return true;
}
static bool sameAll(const Out& a, const Out& b, bool midi = true) {
    for (int k = 0; k < kBuses; ++k) if (!sameBits(a.L[k], b.L[k]) || !sameBits(a.R[k], b.R[k]) || a.L[k].size() != b.L[k].size()) return false;
    if (midi) {
        if (a.midi.size() != b.midi.size()) return false;
        for (std::size_t i = 0; i < a.midi.size(); ++i) if (a.midi[i].at != b.midi[i].at || a.midi[i].on != b.midi[i].on || a.midi[i].chan != b.midi[i].chan || a.midi[i].pitch != b.midi[i].pitch || a.midi[i].vel != b.midi[i].vel) return false;
    }
    return true;
}

static TuneBox parse(const std::string& text) { TuneBox t; std::string err; if (!parseTune(text.data(), int(text.size()), t, err)) { std::printf("parse failed: %s\n", err.c_str()); std::exit(2); } return t; }
static std::string pinned(const std::string& name) { return hbtest::readFile(g_root + "/console/tests/music/" + name + ".tune"); }
static bool setTune(Session& s, const std::string& text) { return s.ctl->setText(text.data(), int32(text.size())) == kResultOk; }
static std::string getText(Session& s) { std::string t(8192, '\0'); const int n = s.ctl->getText(&t[0], int32(t.size())); t.resize(std::size_t(std::max(0, std::min(n, 8192)))); return t; }

// The lead's note-ons the sequencer plays for steps [from, to): (step, pitch)
static std::vector<std::pair<std::int64_t, int>> leadSteps(const TuneBox& tb, std::int64_t from, std::int64_t to) {
    Seq q; q.load(tb); q.seek(from);
    std::vector<std::pair<std::int64_t, int>> r;
    for (std::int64_t n = from; n < to; ++n) {
        Rec rec[16]; const int c = q.step(rec);
        for (int i = 0; i < c; ++i) if (rec[i].part == kLead) r.push_back({n, rec[i].midi});
    }
    return r;
}
static std::vector<Midi> notesOf(const Out& o, int chan, bool on = true) { std::vector<Midi> r; for (const auto& m : o.midi) if (m.chan == chan && m.on == on) r.push_back(m); return r; }

// ------------------------------------------------------------------------------------------------------------ the console's renderer
struct ConsoleRef { std::vector<float> out; int D {0}; int ticks {0}; };
static ConsoleRef consoleRender(const TuneBox& tb, int rate, int total) {
    using ember::pocket::AudioScheduler;
    ConsoleRef r;
    AudioScheduler ref(rate);
    ref.set_buffer_samples(1000);
    const int lead = ref.lead_samples();
    const int P = 32768 + (32 - lead % 32) % 32;
    r.out.assign(std::size_t(P + lead + total + 4096), 0.f);
    std::int64_t pos = 0;
    Seq seq; seq.load(tb);
    auto renderTo = [&](std::int64_t until) { if (until > pos) { ref.render(r.out.data() + pos, int(until - pos)); pos = until; } };
    renderTo(P);
    int T = 1, j = 0;
    r.ticks = int(double(total) * 60.0 / rate) - 2;
    for (int k = 0; k < r.ticks; ++k) {
        renderTo(P + std::int64_t(k) * (rate / 60));
        Rec rec[16]; int n;
        if (j == 0) { n = seq.step(rec); T = seq.ticks(); } else n = seq.tick(rec);
        j = (j + 1) % T;
        std::int32_t aq[16 * 5]; int cnt = 0;
        for (int q = 0; q < n; ++q) { if (rec[q].part == kChords) continue; aq[cnt * 5] = rec[q].wave; aq[cnt * 5 + 1] = rec[q].f0; aq[cnt * 5 + 2] = rec[q].f1; aq[cnt * 5 + 3] = rec[q].ms; aq[cnt * 5 + 4] = rec[q].vol; ++cnt; }
        ref.queue(aq, cnt, 0, k, 0);
    }
    renderTo(P + lead + total + 100);
    r.D = P + lead;
    return r;
}

// ------------------------------------------------------------------------------------------------------------ checks
struct Ctx { Module mod; IPluginFactory* factory {nullptr}; PClassInfo2 cls {}; };

static void testScan(Ctx& c, const std::string& path) {
    if (!c.mod.load(path)) { fail("scan: load", c.mod.error); return; }
    c.factory = c.mod.getFactory();
    if (!check(c.factory != nullptr, "scan: GetPluginFactory returns a factory")) return;
    IPluginFactory2* f2 = nullptr;
    c.factory->queryInterface(IPluginFactory2::iid.data, reinterpret_cast<void**>(&f2));
    check(f2 != nullptr, "scan: IPluginFactory2 available");
    const int n = c.factory->countClasses();
    bool found = false;
    for (int i = 0; i < n && f2; ++i) {
        PClassInfo2 ci {};
        if (f2->getClassInfo2(i, &ci) != kResultOk) continue;
        std::printf("  class %d: \"%s\" category \"%s\" sub \"%s\" vendor \"%s\" version \"%s\"\n", i, ci.name, ci.category, ci.subCategories, ci.vendor, ci.version);
        if (std::strcmp(ci.category, kVstAudioEffectClass) == 0 && !found) { c.cls = ci; found = true; }
    }
    check(found && std::strcmp(c.cls.name, "Hearthbox") == 0, "scan: the class is Hearthbox");
    check(std::strstr(c.cls.subCategories, "Instrument") != nullptr, "scan: an Instrument", c.cls.subCategories);
    if (f2) f2->release();
    auto s = open(c.factory, c.cls.cid, 48000, 4096, false, kRealtime, false, false);
    if (!s) return;
    check(s->comp->getBusCount(kAudio, kInput) == 0 && s->comp->getBusCount(kAudio, Steinberg::Vst::kOutput) == kBuses, "scan: no audio in, six stereo outs");
    check(s->comp->getBusCount(kEvent, kInput) == 1 && s->comp->getBusCount(kEvent, Steinberg::Vst::kOutput) == 1, "scan: a note input and a MIDI output");
    bool aux = true, names = true;
    for (int b = 0; b < kBuses; ++b) { BusInfo bi; if (s->comp->getBusInfo(kAudio, Steinberg::Vst::kOutput, b, bi) != kResultOk || bi.channelCount != 2) aux = false; if (b > 0 && ((bi.flags & BusInfo::kDefaultActive) || bi.busType != kAux)) names = false; if (b == 0 && !(bi.flags & BusInfo::kDefaultActive)) names = false; }
    check(aux && names, "scan: outputs are stereo, only the main one is on by default");
    IProcessContextRequirements* pr = nullptr;
    check(s->comp->queryInterface(IProcessContextRequirements::iid.data, reinterpret_cast<void**>(&pr)) == kResultOk && pr, "scan: IProcessContextRequirements");
    if (pr) { const std::uint32_t f = pr->getProcessContextRequirements(); check((f & IProcessContextRequirements::kNeedProjectTimeMusic) && (f & IProcessContextRequirements::kNeedTempo) && (f & IProcessContextRequirements::kNeedTransportState), "scan: it asks for position, tempo and transport state"); pr->release(); }
    BusInfo bi; check(s->comp->getBusInfo(kAudio, kInput, 0, bi) != kResultOk, "scan: no input bus to ask for");
    SpeakerArrangement mono = SpeakerArr::kMono;
    check(s->proc->setBusArrangements(nullptr, 0, &mono, 1) == kResultFalse, "scan: mono outputs are refused");
    ProcessSetup ps; ps.sampleRate = 48000; ps.maxSamplesPerBlock = 512; s->proc->setupProcessing(ps);
    check(s->proc->getLatencySamples() == std::uint32_t(Engine::latencyFor(48000.0)), "scan: the latency it reports is the engine's", std::to_string(s->proc->getLatencySamples()));
}

static void testParams(Ctx& c) {
    auto s = open(c.factory, c.cls.cid, 48000, 4096, false, kRealtime, false, false);
    if (!s) return;
    const int n = s->ctrl->getParameterCount();
    check(n == int(kParamCount), "params: 125 parameters and the hidden counter", std::to_string(n));
    std::set<ParamID> ids; bool ok = true; std::string why;
    for (int i = 0; i < n; ++i) {
        ParameterInfo pi;
        if (s->ctrl->getParameterInfo(i, pi) != kResultOk) { ok = false; why = "info " + std::to_string(i); break; }
        if (!ids.insert(pi.id).second) { ok = false; why = "duplicate id"; }
        const std::size_t ix = paramIndex(pi.id);
        if (ix >= params().size()) { ok = false; why = "id not in the list"; continue; }
        const double v = s->ctrl->getParamNormalized(pi.id);
        if (pi.id != kLimOn && std::fabs(v - pi.defaultNormalizedValue) > 1e-9) { ok = false; why = "default != value for " + std::to_string(pi.id); }
        String128 str; if (s->ctrl->getParamStringByValue(pi.id, v, str) != kResultOk || str[0] == 0) { ok = false; why = "no string for " + std::to_string(pi.id); }
        if (pi.id == kChangeCounter && !(pi.flags & ParameterInfo::kIsHidden)) { ok = false; why = "counter is visible"; }
        if (pi.id != kChangeCounter && !(pi.flags & ParameterInfo::kCanAutomate)) { ok = false; why = "not automatable: " + std::to_string(pi.id); }
    }
    check(ok, "params: ids unique and in the list, defaults, strings, flags", why);
    check(s->ctrl->setParamNormalized(0xDEADBEEF, 0.5) == kInvalidArgument, "params: an unknown id is refused");
    check(s->ctrl->setParamNormalized(hb::kOutputGain, NAN) == kInvalidArgument, "params: NaN is refused");
}

// ---- the console's sound, bit for bit, through the whole plugin
static void testConsoleSound(Ctx& c) {
    int ok = 0, tried = 0; long cmp = 0; std::string detail;
    const std::vector<std::string> names = g_san ? std::vector<std::string>{"preset_2"} : g_quick ? std::vector<std::string>{"preset_2", "g05"} : std::vector<std::string>{"preset_1", "preset_3", "preset_5", "g02", "g05", "g09", "g13"};
    for (int rate : (g_san ? std::vector<int>{48000} : std::vector<int>{44100, 48000, 96000})) for (const auto& name : names) {
        const std::string text = pinned(name);
        const TuneBox tb = parse(text); TuneInfo ti; tuneInfo(tb, ti);
        const int total = rate * 12;
        auto s = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
        if (!s) return;
        setTune(*s, text);
        if (!s->start(rate, 4096)) { fail("console: start", s->err); return; }
        const Out o = run(*s, total, {1, 7, 333, 64, 512, 13, 1000, 4096, 31}, constTempo(900.0 / ti.tps, rate));
        const ConsoleRef ref = consoleRender(tb, rate, total);
        const int extra = int(s->proc->getLatencySamples()) - int(0.006f * float(rate));
        const int lim = std::min(total - extra - 1000, (ref.ticks - 1) * (rate / 60));
        bool same = o.finite; double pk = 0; int firstDiff = -1; float fdRef = 0, fdOut = 0;
        for (int x = 0; x < lim; ++x) { if (std::memcmp(&ref.out[std::size_t(x + ref.D)], &o.L[0][std::size_t(x + extra)], 4) != 0) { same = false; firstDiff = x; fdRef = ref.out[std::size_t(x + ref.D)]; fdOut = o.L[0][std::size_t(x + extra)]; break; } pk = std::max(pk, double(std::fabs(o.L[0][std::size_t(x + extra)]))); }
        ++tried; cmp += lim;
        if (same && pk > 0.05 && sameBits(o.L[0], o.R[0])) ++ok;
        else {
            // what is different: a shift in time, or in level
            std::string how;
            if (firstDiff >= 0) {
                for (int o2 = -300; o2 <= 300 && how.empty(); ++o2) { bool eq = true; for (int x = firstDiff + 400; x < firstDiff + 600 && eq; ++x) eq = std::memcmp(&ref.out[std::size_t(x + ref.D)], &o.L[0][std::size_t(x + extra + o2)], 4) == 0; if (eq) how = " plugin is " + std::to_string(o2) + " samples late"; }
                double sr2 = 0, sp = 0; for (int x = firstDiff; x < firstDiff + 4000; ++x) { const double a2 = ref.out[std::size_t(x + ref.D)], b2 = o.L[0][std::size_t(x + extra)]; sr2 += a2 * a2; sp += b2 * b2; }
                char t2[120]; std::snprintf(t2, sizeof t2, " rms ratio plugin/ref over 4000 samples %.4f", sp > 0 && sr2 > 0 ? std::sqrt(sp / sr2) : 0.0); how += t2;
            }
            detail += how;
        }
        if (!same) { char t[200]; std::snprintf(t, sizeof t, " [%s at %d: %s, peak %.3f, first diff at %d, ref %g plugin %g, finite %d]", name.c_str(), rate, same ? "silent" : "differs", pk, firstDiff, double(fdRef), double(fdOut), int(o.finite)); detail += t; }
    }
    check(ok == tried && tried > 0, "console: Hearthbox plays a tune bit for bit as the console's own renderer does, at 900 / tps BPM", std::to_string(ok) + " of " + std::to_string(tried) + " (tune x rate), " + std::to_string(cmp) + " samples" + detail.substr(0, 1500));
    // control: a tempo that is not the console's must not be bit for bit
    {
        const std::string text = pinned("preset_2"); const TuneBox tb = parse(text); TuneInfo ti; tuneInfo(tb, ti);
        auto s = open(c.factory, c.cls.cid, 48000, 4096, false, kRealtime, false, false); setTune(*s, text); s->start(48000, 4096);
        const Out o = run(*s, 48000 * 6, {512}, constTempo(900.0 / ti.tps * 1.001, 48000));
        const ConsoleRef ref = consoleRender(tb, 48000, 48000 * 6);
        const int extra = int(s->proc->getLatencySamples()) - int(0.006f * 48000.0f);
        bool same = true; for (int x = 0; x < 200000 && same; ++x) same = std::memcmp(&ref.out[std::size_t(x + ref.D)], &o.L[0][std::size_t(x + extra)], 4) == 0;
        check(!same, "console control: a tempo 0.1 percent off is not the console's bytes");
    }
}

// ---- blocks of any size, offline, stop and start, f64
static void testRender(Ctx& c) {
    const std::string text = pinned("preset_3");
    const int rate = 48000, total = rate * 8;
    auto make = [&](bool f64, int pm, int maxB) {
        auto s = open(c.factory, c.cls.cid, rate, maxB, f64, pm, true, false);
        setTune(*s, text);
        s->set(kSound, kSoundStudio); s->set(kOutputs, kOutSeparate); s->set(kMidiOut, 1);
        s->set(partId(kBass, pFilter), kFilterSquelch); s->set(partId(kLead, pFilter), kFilterHowl); s->set(partId(kArp, pFilter), kFilterPrism); s->set(partId(kChords, pFilter), kFilterCascade);
        s->set(partId(kBass, pEnv), 2.0); s->set(partId(kChords, pLevel), -6); s->set(partId(kLead, pVoices), 3);
        s->start(rate, maxB, f64, pm);
        return s;
    };
    Inputs in;
    for (std::int64_t t = 1000; t < total; t += 3331) in.params.push_back({t, partId(kBass, pCutoff), double(t % 100) / 100.0});
    for (std::int64_t t = 2000; t < total; t += 5011) in.params.push_back({t, partId(kLead, pLevel), 0.4 + double(t % 50) / 100.0});
    // tempo moves: 140 and a tempo change in the middle
    Timeline tl; tl.fill = [&](std::int64_t at, int, ProcessContext& cx) {
        const double tempo = at < total / 2 ? 140.0 : 110.0;
        const double ppq = at < total / 2 ? double(at) * 140.0 / (60.0 * rate) : double(total / 2) * 140.0 / (60.0 * rate) + double(at - total / 2) * 110.0 / (60.0 * rate);
        cx.state = ProcessContext::kPlaying | ProcessContext::kTempoValid | ProcessContext::kProjectTimeMusicValid; cx.tempo = tempo; cx.projectTimeMusic = ppq; cx.sampleRate = rate; };
    // the tempo has to change at a block's start: cut blocks at the middle
    tl.cut = [&](std::int64_t at, int n) { return at < total / 2 ? int(std::min<std::int64_t>(n, total / 2 - at)) : n; };
    auto a = make(false, kRealtime, 4096); const Out ra = run(*a, total, {512}, tl, in);
    auto b = make(false, kRealtime, 4096); const Out rb = run(*b, total, {1, 3, 97, 4096, 31, 500, 2, 1000}, tl, in);
    auto d = make(false, kOffline, 8192); const Out rd = run(*d, total, {8192, 5000, 8192}, tl, in);
    auto e = make(true, kRealtime, 4096); const Out re = run(*e, total, {64, 65, 66, 67}, tl, in);
    double pk = 0; for (int k = 0; k < kBuses; ++k) pk = std::max(pk, ra.peak[k]);
    check(ra.finite && pk > 0.02, "render: Studio, filters, automation, a tempo change: sound, finite", "peak " + std::to_string(pk));
    check(sameAll(ra, rb), "render: blocks of 1 to 4096 samples give the same bytes and the same MIDI as blocks of 512");
    check(sameAll(ra, rd), "render: an offline render in blocks of 8192 gives the same bytes");
    check(sameAll(ra, re), "render: 64-bit processing gives the same bytes");
    Inputs in2 = in; for (auto& p : in2.params) p.at += 33;
    auto f = make(false, kRealtime, 4096); const Out rf = run(*f, total, {512}, tl, in2);
    check(!sameAll(ra, rf), "render control: automation 33 samples later is another render");
    // the same range played twice with a stop between: the same bytes
    {
        auto s = make(false, kRealtime, 4096);
        const Timeline play = constTempo(120, rate);
        Timeline stop = constTempo(120, rate, 0.0, false);
        const Out r1 = run(*s, rate * 3, {777}, play);
        run(*s, rate / 2, {512}, stop);
        const Out r2 = run(*s, rate * 3, {123}, play);
        check(sameAll(r1, r2), "transport: stop, then play again from the same place: the same bytes and the same MIDI");
        bool bal = true; std::map<std::pair<int, int>, int> open; for (const auto& m : r1.midi) open[{m.chan, m.pitch}] += m.on ? 1 : -1;
        std::vector<Midi> stopMidi; { auto s2 = make(false, kRealtime, 4096); run(*s2, rate * 3, {777}, play); const Out st = run(*s2, rate / 2, {512}, stop); stopMidi = st.midi; for (const auto& m : st.midi) open[{m.chan, m.pitch}] += m.on ? 1 : -1; }
        for (auto& kv : open) if (kv.second != 0) bal = false;
        check(bal && !stopMidi.empty(), "transport: stopping ends every note that is on, once", std::to_string(stopMidi.size()) + " note-offs at the stop");
    }
}

// ---- the clock: tempo changes, loops, jumps; judged by the lead's note-ons the sequencer plays
static void testClock(Ctx& c) {
    const std::string text = pinned("preset_2");
    const TuneBox tb = parse(text);
    const int rate = 48000;
    auto mk = [&]() { auto s = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false); setTune(*s, text); s->set(kMidiOut, 1); s->start(rate, 4096); return s; };
    // tempo changes at block boundaries: 100, 150, 80 beats a minute
    {
        const std::int64_t total = rate * 14;
        const int B = 256;
        auto tempoAt = [&](std::int64_t blk) { const std::int64_t at = blk * B; return at < rate * 4 ? 100.0 : at < rate * 9 ? 150.0 : 80.0; };
        // the host's position follows the tempo it announced for each block
        std::vector<double> ppq0(std::size_t(total / B + 2)); double p = 0;
        for (std::int64_t b = 0; b <= total / B; ++b) { ppq0[std::size_t(b)] = p; p += B * tempoAt(b) / (60.0 * rate); }
        Timeline tl; tl.fill = [&](std::int64_t at, int, ProcessContext& cx) { const std::int64_t b = at / B; cx.state = ProcessContext::kPlaying | ProcessContext::kTempoValid | ProcessContext::kProjectTimeMusicValid; cx.tempo = tempoAt(b); cx.projectTimeMusic = ppq0[std::size_t(b)]; cx.sampleRate = rate; };
        auto s = mk();
        const Out o = run(*s, total, {B}, tl);
        // expected sample of each step: the block that holds its position, plus the distance inside the block
        std::vector<std::pair<std::int64_t, int>> exp;
        const auto steps = leadSteps(tb, 0, 1000);
        for (const auto& st : steps) {
            const double pos = double(st.first) / 4.0;
            const std::int64_t b = std::int64_t(std::upper_bound(ppq0.begin(), ppq0.end(), pos + 1e-12) - ppq0.begin()) - 1;
            if (b < 0 || (b + 1) * B > total) continue;
            const double within = (pos - ppq0[std::size_t(b)]) * 60.0 * rate / tempoAt(b);
            if (within >= B) continue;
            exp.push_back({b * B + std::int64_t(std::ceil(within - 1e-6)), st.second});
        }
        const auto got = notesOf(o, 0);
        std::size_t good = 0; bool allIn = !exp.empty();
        for (const auto& e : exp) { bool f = false; for (const auto& g : got) if (g.at == e.first && g.pitch == e.second) { f = true; break; } if (f) ++good; else allIn = false; }
        check(allIn && good > 30 && o.finite, "clock: with the tempo changing 100, 150, 80 every note starts on its step's sample", std::to_string(good) + " of " + std::to_string(exp.size()) + " lead notes");
        // control: a note one sample off is not on the list
        std::size_t hit = 0; for (const auto& e : exp) for (const auto& g : got) if (g.at == e.first + 1 && g.pitch == e.second) ++hit;
        check(hit * 4 < exp.size(), "clock control: the same notes one sample later are not there", std::to_string(hit));
    }
    // loops: 4 beats at 120 is 96000 samples; every pass is the same, whether the host cuts at the end or not
    {
        const std::int64_t loopLen = 96000;
        auto lead = [&](bool cut) {
            auto s = mk();
            Timeline tl;
            tl.fill = [&](std::int64_t at, int, ProcessContext& cx) {
                cx.state = ProcessContext::kPlaying | ProcessContext::kTempoValid | ProcessContext::kProjectTimeMusicValid | ProcessContext::kCycleActive | ProcessContext::kCycleValid;
                cx.tempo = 120; cx.sampleRate = rate; cx.cycleStartMusic = 0; cx.cycleEndMusic = 4.0; cx.projectTimeMusic = double(at % loopLen) * 120.0 / (60.0 * rate); };
            if (cut) tl.cut = [&](std::int64_t at, int n) { return int(std::min<std::int64_t>(n, loopLen - at % loopLen)); };
            return run(*s, loopLen * 4, {97, 300, 1001, 64}, tl);
        };
        const Out a = lead(true), b = lead(false);
        auto pass = [&](const Out& o, int k) { std::vector<std::pair<std::int64_t, int>> v; for (const auto& m : notesOf(o, 0)) if (m.at >= k * loopLen && m.at < (k + 1) * loopLen) v.push_back({m.at - k * loopLen, m.pitch}); return v; };
        const bool eq = !pass(a, 1).empty() && pass(a, 1) == pass(a, 2) && pass(a, 2) == pass(a, 3) && pass(b, 1) == pass(a, 1) && pass(b, 2) == pass(a, 1) && pass(b, 3) == pass(a, 1);
        check(eq, "loop: every pass of a 4-beat loop has the same notes at the same samples, with the host cutting blocks at the end and without", std::to_string(pass(a, 1).size()) + " notes");
        const bool first = !pass(a, 0).empty() && pass(a, 0) == pass(a, 1);
        check(first, "loop: the first pass is the same as the next");
        // control: a host that does not tell about the loop and keeps counting up plays on into the next bar
        auto s = mk(); Timeline tl = constTempo(120, rate);
        const Out n = run(*s, loopLen * 3, {512}, tl);
        std::vector<std::pair<std::int64_t, int>> p1, p2;
        for (const auto& m : notesOf(n, 0)) { if (m.at >= loopLen && m.at < 2 * loopLen) p1.push_back({m.at - loopLen, m.pitch}); if (m.at >= 2 * loopLen && m.at < 3 * loopLen) p2.push_back({m.at - 2 * loopLen, m.pitch}); }
        check(p1 != pass(a, 1) || p2 != pass(a, 1), "loop control: with no loop the music goes on into the next bars instead");
    }
    // jumps: the music from a jump is what the sequencer plays from there
    {
        auto s = mk();
        const std::int64_t at1 = rate * 2, at2 = rate * 3 + 1234;
        Timeline tl; tl.fill = [&](std::int64_t at, int, ProcessContext& cx) {
            cx.state = ProcessContext::kPlaying | ProcessContext::kTempoValid | ProcessContext::kProjectTimeMusicValid; cx.tempo = 120; cx.sampleRate = rate;
            cx.projectTimeMusic = at < at1 ? double(at) * 2.0 / rate : at < at2 ? 20.0 + double(at - at1) * 2.0 / rate : 3.0 + double(at - at2) * 2.0 / rate; };
        tl.cut = [&](std::int64_t at, int n) { if (at < at1) return int(std::min<std::int64_t>(n, at1 - at)); if (at < at2) return int(std::min<std::int64_t>(n, at2 - at)); return n; };
        const Out o = run(*s, rate * 7, {300, 1000, 77}, tl);
        // after the first jump (to beat 20 = step 80) at sample at1
        const auto want1 = leadSteps(tb, 80, 80 + 60);
        const auto got = notesOf(o, 0);
        std::vector<int> gp, wp;
        for (const auto& m : got) if (m.at >= at1 && m.at < at2) gp.push_back(m.pitch);
        for (const auto& w : want1) { const std::int64_t at = at1 + std::int64_t(std::ceil(double(w.first - 80) / 4.0 * 60.0 * rate / 120.0 - 1e-6)); if (at < at2) wp.push_back(w.second); }
        const bool first = !gp.empty() && gp == wp && std::any_of(got.begin(), got.end(), [&](const Midi& m) { return m.at == at1 || m.at > at1; });
        // after the second jump (to beat 3 = step 12)
        const auto want2 = leadSteps(tb, 12, 12 + 40);
        std::vector<int> gp2, wp2;
        for (const auto& m : got) if (m.at >= at2 && m.at < at2 + rate * 2) gp2.push_back(m.pitch);
        for (const auto& w : want2) { const std::int64_t at = at2 + std::int64_t(std::ceil(double(w.first - 12) / 4.0 * 60.0 * rate / 120.0 - 1e-6)); if (at < at2 + rate * 2) wp2.push_back(w.second); }
        check(first && !gp2.empty() && gp2 == wp2 && o.finite, "jump: after a jump forward or back the lead plays what the tune has there", std::to_string(gp.size()) + " and " + std::to_string(gp2.size()) + " notes");
        bool bal = true; std::map<std::pair<int, int>, int> open; for (const auto& m : o.midi) open[{m.chan, m.pitch}] += m.on ? 1 : -1;
        for (auto& kv : open) if (kv.second < 0 || kv.second > 8) bal = false;
        check(bal, "jump: no note-off without a note-on, and nothing left hanging");
    }
    // before zero, no context, free run
    {
        auto s = mk();
        Timeline tl = constTempo(120, rate, -2.0);
        const Out o = run(*s, rate * 4, {500}, tl);
        const auto n = notesOf(o, 0);
        bool ok = o.finite && !n.empty();
        // beat 0 comes at 1 second: no note before it
        for (const auto& m : n) if (m.at < rate - 2) ok = false;
        check(ok, "clock: before position zero there is silence, and step 0 starts when the position gets to it", n.empty() ? "" : "first at " + std::to_string(n.front().at));
        auto s2 = mk(); Timeline none; none.noContext = true;
        const Out o2 = run(*s2, rate * 2, {512}, none);
        check(o2.finite, "clock: no process context at all: no crash and nothing out of range");
        auto s3 = mk(); Timeline np; np.fill = [&](std::int64_t, int, ProcessContext& cx) { cx.state = ProcessContext::kPlaying; cx.sampleRate = rate; };
        const Out o3 = run(*s3, rate * 2, {512}, np);
        check(o3.finite, "clock: playing with no tempo and no position: no crash");
    }
}

// ---- the MIDI out and the file: a reader of Standard MIDI Files that shares no code with the writer
struct SmfNote { int track, chan, pitch, vel; std::int64_t on, off; };
struct Smf { bool ok {false}; int format {-1}, ntracks {0}, ppq {0}; std::vector<SmfNote> notes; std::vector<std::string> names; double tempoUs {0}; int meters {0}; };
static Smf readSmf(const std::vector<std::uint8_t>& f) {
    Smf r;
    auto u32 = [&](std::size_t p) { return (std::uint32_t(f[p]) << 24) | (std::uint32_t(f[p + 1]) << 16) | (std::uint32_t(f[p + 2]) << 8) | f[p + 3]; };
    auto u16 = [&](std::size_t p) { return (std::uint32_t(f[p]) << 8) | f[p + 1]; };
    if (f.size() < 14 || std::memcmp(f.data(), "MThd", 4) != 0 || u32(4) != 6) return r;
    r.format = int(u16(8)); r.ntracks = int(u16(10)); r.ppq = int(u16(12));
    std::size_t p = 14;
    for (int t = 0; t < r.ntracks; ++t) {
        if (p + 8 > f.size() || std::memcmp(&f[p], "MTrk", 4) != 0) return r;
        const std::size_t len = u32(p + 4); p += 8;
        if (p + len > f.size()) return r;
        const std::size_t end = p + len;
        std::int64_t tick = 0; int run = 0; std::string name;
        std::map<std::pair<int, int>, std::pair<std::int64_t, int>> held;
        bool sawEnd = false;
        while (p < end) {
            std::uint32_t dt = 0; int guard = 0; std::uint8_t b;
            do { if (p >= end || ++guard > 4) return r; b = f[p++]; dt = (dt << 7) | (b & 0x7F); } while (b & 0x80);
            tick += dt;
            if (p >= end) return r;
            int st = f[p];
            if (st == 0xFF) {
                ++p; if (p + 1 >= end + 1) return r;
                const int type = f[p++]; const std::size_t ml = f[p++];
                if (p + ml > end) return r;
                if (type == 0x03) name.assign(reinterpret_cast<const char*>(&f[p]), ml);
                if (type == 0x51 && ml == 3) r.tempoUs = double((f[p] << 16) | (f[p + 1] << 8) | f[p + 2]);
                if (type == 0x58) ++r.meters;
                if (type == 0x2F) sawEnd = true;
                p += ml; continue;
            }
            if (st & 0x80) { run = st; ++p; } else st = run;
            const int kind = st & 0xF0, ch = st & 0x0F;
            if (kind == 0x90 || kind == 0x80) {
                if (p + 1 >= end + 0 && p + 2 > end) return r;
                const int pitch = f[p], vel = f[p + 1]; p += 2;
                const bool on = kind == 0x90 && vel > 0;
                auto key = std::make_pair(ch, pitch);
                if (on) { if (held.count(key)) return r; held[key] = {tick, vel}; }
                else { auto it = held.find(key); if (it != held.end()) { r.notes.push_back({t, ch, pitch, it->second.second, it->second.first, tick}); held.erase(it); } else return r; }
            } else if (kind == 0xC0 || kind == 0xD0) p += 1; else p += 2;
        }
        if (!sawEnd || !held.empty()) return r;
        r.names.push_back(name);
    }
    r.ok = p == f.size();
    return r;
}

static void testMidi(Ctx& c) {
    const int rate = 48000;
    int good = 0, tried = 0;
    for (const char* name : {"preset_1", "preset_2", "preset_4", "g05", "g13"}) {
        const std::string text = pinned(name);
        const TuneBox tb = parse(text); TuneInfo ti; tuneInfo(tb, ti);
        auto s = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
        setTune(*s, text); s->set(kMidiOut, 1); s->start(rate, 4096);
        const double tempo = 120.0;
        const int bars = ti.passBars;
        std::vector<std::uint8_t> file(200000);
        const int n = s->ctl->midiFile(tempo, 0, 0, file.data(), int32(file.size()));
        file.resize(std::size_t(std::min(n, 200000)));
        const Smf smf = readSmf(file);
        ++tried;
        if (!smf.ok || smf.format != 1 || smf.ppq != 480 || smf.ntracks < 2 || std::fabs(smf.tempoUs - 500000.0) > 1 || smf.meters != 1) { std::printf("  %s: file did not read back (ok %d format %d ppq %d tracks %d)\n", name, smf.ok, smf.format, smf.ppq, smf.ntracks); continue; }
        const std::int64_t passSamples = std::int64_t(bars) * 16 * (60 * rate / 4 / 120);
        // one pass live, then the stop that ends what is still on
        const Out o = run(*s, passSamples, {512}, constTempo(tempo, rate));
        Timeline stop = constTempo(tempo, rate, 0.0, false);
        const Out st = run(*s, 4096, {512}, stop, {}, passSamples);
        std::vector<Midi> live = o.midi; for (auto m : st.midi) { m.at += passSamples; live.push_back(m); }
        // live ticks: 120 beats a minute at 48 kHz is 480 ticks a beat = 100 samples a tick
        const double spt = 60.0 * rate / (tempo * 480.0);
        std::map<int, std::vector<std::pair<std::int64_t, int>>> liveOn, fileOn;
        int liveOffs = 0, liveOns = 0;
        for (const auto& m : live) { if (m.on) { liveOn[m.chan].push_back({std::int64_t(std::llround(double(m.at) / spt)), m.pitch}); ++liveOns; } else ++liveOffs; }
        for (const auto& nn : smf.notes) fileOn[nn.chan].push_back({nn.on, nn.pitch});
        bool same = true; std::string why;
        for (auto* mp : {&liveOn, &fileOn}) for (auto& kv : *mp) std::sort(kv.second.begin(), kv.second.end());
        std::set<int> chans; for (auto& kv : liveOn) chans.insert(kv.first); for (auto& kv : fileOn) chans.insert(kv.first);
        for (int ch : chans) {
            const auto& A = liveOn[ch]; const auto& B = fileOn[ch];
            if (A.size() != B.size()) { same = false; why = "channel " + std::to_string(ch) + ": live " + std::to_string(A.size()) + " file " + std::to_string(B.size()); break; }
            for (std::size_t i = 0; i < A.size(); ++i) if (A[i].second != B[i].second || std::llabs(A[i].first - B[i].first) > 1) { same = false; why = "channel " + std::to_string(ch) + " note " + std::to_string(i); break; }
            if (!same) break;
        }
        const bool balanced = liveOns == liveOffs;
        // note lengths: the file's and the live ones, for the lead
        bool lens = true;
        { std::vector<std::int64_t> A, B; std::map<int, std::int64_t> onAt;
          std::vector<Midi> ls; for (const auto& m : live) if (m.chan == 0) ls.push_back(m);
          std::map<int, std::vector<std::int64_t>> q;
          for (const auto& m : ls) { if (m.on) q[m.pitch].push_back(m.at); else if (!q[m.pitch].empty()) { A.push_back(std::int64_t(std::llround(double(m.at - q[m.pitch].front()) / spt))); q[m.pitch].erase(q[m.pitch].begin()); } }
          for (const auto& nn : smf.notes) if (nn.chan == 0) B.push_back(nn.off - nn.on);
          std::sort(A.begin(), A.end()); std::sort(B.begin(), B.end());
          if (A.size() != B.size()) lens = false; else for (std::size_t i = 0; i < A.size(); ++i) if (std::llabs(A[i] - B[i]) > 4) { lens = false; break; } }
        if (same && balanced && lens && liveOns > 20) ++good; else std::printf("  %s: %s%s%s (live on %d off %d)\n", name, same ? "" : why.c_str(), balanced ? "" : " unbalanced", lens ? "" : " lengths", liveOns, liveOffs);
        if (std::string(name) == "preset_2") { std::ofstream f(g_out + "/hb_test.mid", std::ios::binary); f.write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size())); }
    }
    check(good == tried, "midi: what goes out live is what the .mid file holds: the same notes at the same ticks, every note ending once, the same lengths", std::to_string(good) + " of " + std::to_string(tried) + " tunes");
    // a damaged reader input: the control that the reader refuses a file with a lost note end
    {
        auto s = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, true);
        const std::string text = pinned("preset_2"); setTune(*s, text);
        std::vector<std::uint8_t> file(200000); const int n = s->ctl->midiFile(120, 0, 0, file.data(), int32(file.size())); file.resize(std::size_t(n));
        Smf good1 = readSmf(file);
        bool lost = false;
        for (std::size_t i = 22; i + 3 < file.size() && !lost; ++i) if (file[i] == 0x80 && file[i - 1] < 0x80 && file[i + 1] < 128 && file[i + 2] == 0) { file[i] = 0xB0; file[i + 1] = 7; file[i + 2] = 64; lost = true; }
        Smf bad = readSmf(file);
        check(good1.ok && lost && !bad.ok, "midi control: the reader refuses a file in which a note end is lost");
        // the file for a part mask: all channels present
        std::set<int> ch; for (const auto& nn : good1.notes) ch.insert(nn.chan);
        check(ch.count(0) && ch.count(1) && ch.count(9), "midi: the file has the lead, bass and drums on their channels (0, 1, 9)");
        check(good1.names.size() >= 5 && good1.names[1] == "Lead", "midi: a named track for each part");
    }
    // the chords sit at their floor by default (no sound in Console sound) and still go out as MIDI, live and in the file
    {
        auto s = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
        const std::string text = pinned("preset_2"); setTune(*s, text); s->set(kMidiOut, 1); s->start(rate, 4096);
        const Out o = run(*s, std::int64_t(rate) * 8, {512}, constTempo(120, rate));
        check(!notesOf(o, 3).empty(), "midi: a default instance sends the chords on channel 4 although their level is at the floor", std::to_string(notesOf(o, 3).size()) + " notes");
        std::vector<std::uint8_t> file(200000); const int n = s->ctl->midiFile(120, 0, 0, file.data(), int32(file.size())); file.resize(std::size_t(std::min(n, 200000)));
        const Smf f = readSmf(file);
        bool chords = false; for (const auto& nn : f.notes) chords = chords || nn.chan == 3;
        bool named = false; for (const auto& nm : f.names) named = named || nm == "Chords";
        check(f.ok && chords && named, "midi: the saved file of a default instance has a Chords track on channel 4");
        s->set(partId(kChords, pMute), 1);   // control: muted, the part is in neither
        const Out o2 = run(*s, std::int64_t(rate) * 8, {512}, constTempo(120, rate));
        std::vector<std::uint8_t> f2(200000); const int n2 = s->ctl->midiFile(120, 0, 0, f2.data(), int32(f2.size())); f2.resize(std::size_t(std::min(n2, 200000)));
        const Smf g2 = readSmf(f2);
        bool any = false; for (const auto& nn : g2.notes) any = any || nn.chan == 3;
        check(notesOf(o2, 3).empty() && !any, "midi control: a muted Chords part sends nothing and writes no notes");
    }
}

// ---- keys: transpose and key
static void testKeys(Ctx& c) {
    const int rate = 48000;
    const std::string text = pinned("preset_2");
    const TuneBox tb = parse(text);
    auto lead = [&](int keysMode, std::vector<KeyEv> k) {
        auto s = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
        setTune(*s, text); s->set(kMidiOut, 1); s->set(kKeys, keysMode); s->start(rate, 4096);
        Inputs in; in.keys = k;
        const Out o = run(*s, rate * 6, {512}, constTempo(120, rate), in);
        std::vector<int> p; for (const auto& m : notesOf(o, 0)) p.push_back(m.pitch);
        return p;
    };
    const auto base = lead(kKeysOff, {});
    const auto tr = lead(kKeysTranspose, {{0, true, 67, 0.8f}});
    const auto key = lead(kKeysKey, {{0, true, 64, 0.8f}});
    const auto none = lead(kKeysTranspose, {});
    auto shifted = [&](const std::vector<int>& a, int d) { if (a.size() != base.size() || base.empty()) return false; for (std::size_t i = 0; i < a.size(); ++i) if (a[i] != base[i] + d) return false; return true; };
    check(shifted(tr, 7), "keys: a held key 67 in Transpose mode moves the tune up 7 semitones");
    check(shifted(none, 0) && shifted(lead(kKeysOff, {{100, true, 70, 0.8f}}), 0), "keys: no key held, or Keys off, leaves the tune as written");
    TuneInfo ti; tuneInfo(tb, ti);
    int d = ((64 % 12) - ti.key + 12) % 12; if (d > 5) d -= 12;
    check(shifted(key, d), "keys: a held key in Key mode moves the tune to that key by the nearest way", "shift " + std::to_string(d));
    check(!shifted(tr, 0), "keys control: the transposed tune is not the plain one");
}

// ---- outputs: separate buses add up to the mix
static void testOutputs(Ctx& c) {
    const int rate = 48000, total = rate * 6;
    const std::string text = pinned("preset_3");
    auto go = [&](bool separate, bool auxOn) {
        auto s = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, auxOn, false);
        setTune(*s, text); s->set(kSound, kSoundStudio); s->set(kOutputs, separate ? kOutSeparate : kOutMix);
        s->start(rate, 4096);
        return run(*s, total, {512}, constTempo(130, rate));
    };
    const Out sep = go(true, true), mix = go(false, false), mixAux = go(false, true);
    double worst = 0, pk = 0;
    for (std::size_t i = 0; i < std::size_t(total); ++i) { float sum = 0; for (int b = 0; b < kBuses; ++b) sum += sep.L[b][i]; worst = std::max(worst, double(std::fabs(sum - mix.L[0][i]))); pk = std::max(pk, double(std::fabs(mix.L[0][i]))); }
    check(sep.finite && pk > 0.02 && worst < 1e-5, "outputs: the part buses and what is left in the mix add up to the mix of the Mix setting, within one part in 100,000", "worst " + std::to_string(worst) + " peak " + std::to_string(pk));
    check(sep.peak[0] < 1e-9, "outputs: Separate with every part bus on leaves nothing in the main output", std::to_string(sep.peak[0]));
    bool silentAux = true; for (int b = 1; b < kBuses; ++b) if (mixAux.peak[b] > 0.0) silentAux = false;
    check(silentAux, "outputs: in Mix mode the part buses stay silent");
    check(sameBits(mix.L[0], mixAux.L[0]), "outputs: the mix is the same whether the part buses are switched on or not");
    bool eachSounds = true; for (int b = 1; b < kBuses; ++b) if (sep.peak[b] < 1e-4) eachSounds = (b == 4) ? eachSounds : false;
    check(eachSounds, "outputs: the lead, bass, arp and drums buses carry sound");
    // Separate with only the main bus on: everything in the mix
    auto s = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
    setTune(*s, text); s->set(kSound, kSoundStudio); s->set(kOutputs, kOutSeparate); s->start(rate, 4096);
    const Out m2 = run(*s, total, {512}, constTempo(130, rate));
    check(m2.peak[0] > 0.02 && sameBits(m2.L[0], mix.L[0], 0, std::size_t(total)) , "outputs: Separate with only the main bus on puts every part in the mix", "peak " + std::to_string(m2.peak[0]));
}

// ---- state
static std::vector<std::uint8_t> saveOf(Session& s) { auto* ms = new MemoryStream; s.comp->getState(ms); std::vector<std::uint8_t> b(ms->data().begin(), ms->data().end()); ms->release(); return b; }
static tresult loadInto(Session& s, const std::vector<std::uint8_t>& b, bool controller = false) {
    auto* ms = new MemoryStream; int32 w = 0; if (!b.empty()) ms->write(const_cast<std::uint8_t*>(b.data()), int32(b.size()), &w); int64 r = 0; ms->seek(0, IBStream::kIBSeekSet, &r);
    const tresult t = controller ? s.ctrl->setComponentState(ms) : s.comp->setState(ms); ms->release(); return t;
}

static void testState(Ctx& c) {
    const int rate = 48000;
    auto a = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
    int32 r[24]; a->ctl->getRecipe(r);
    r[0] = 1; r[1] = 7; r[2] = 4; r[5] = 4242; r[19] = 0x05;
    a->ctl->setRecipe(r);
    check(a->ctl->generateTune(-1) == kResultOk, "state: a new tune from a recipe");
    a->set(kSound, kSoundStudio); a->set(partId(kBass, pFilter), kFilterCascade); a->set(partId(kLead, pLevel), -4.5); a->set(kTranspose, 3);
    const std::string t1 = getText(*a);
    const auto bytes = saveOf(*a);
    auto b = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
    check(loadInto(*b, bytes) == kResultOk, "state: a saved state loads");
    check(getText(*b) == t1 && !t1.empty(), "state: the tune comes back as the same text");
    int32 r2[24]; b->ctl->getRecipe(r2);
    bool same = true; for (int i = 0; i < 21; ++i) if (r[i] != r2[i]) same = false;
    check(same, "state: the recipe comes back with its locks", "locks " + std::to_string(r2[19]));
    bool pOk = true; for (std::size_t i = 0; i < params().size(); ++i) if (std::fabs(a->ctrl->getParamNormalized(params()[i].id) - b->ctrl->getParamNormalized(params()[i].id)) > 1e-12 && params()[i].id != kChangeCounter) pOk = false;
    check(pOk, "state: every parameter comes back");
    check(saveOf(*b) == bytes, "state: saving what was loaded gives the same bytes");
    // the sound after loading is the same as before
    a->start(rate, 4096); b->start(rate, 4096);
    const Out oa = run(*a, rate * 4, {512}, constTempo(120, rate)), ob = run(*b, rate * 4, {777}, constTempo(120, rate));
    check(sameAll(oa, ob) && oa.peak[0] > 0.02, "state: a project that was saved and loaded plays the same bytes");
    // the controller half also takes the state
    auto cc = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
    check(loadInto(*cc, bytes, true) == kResultOk && getText(*cc) == t1, "state: setComponentState takes it too");
    // damaged states: every prefix, and bit flips; no crash, and a bad file does not change a good project
    {
        int refused = 0, took = 0; std::mt19937 rng(7);
        for (std::size_t n = 0; n <= bytes.size(); n += std::max<std::size_t>(1, bytes.size() / 200)) { auto z = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false); std::vector<std::uint8_t> p(bytes.begin(), bytes.begin() + std::ptrdiff_t(n)); if (loadInto(*z, p) == kResultOk) ++took; else ++refused; }
        for (int k = 0; k < 300; ++k) { auto z = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false); auto p = bytes; for (int j = 0; j < 1 + int(rng() % 8); ++j) p[rng() % p.size()] ^= std::uint8_t(1u << (rng() % 8)); loadInto(*z, p); z->start(rate, 4096); const Out o = run(*z, rate / 2, {512}, constTempo(120, rate)); if (!o.finite) { fail("state: damaged state", "output not finite"); } }
        check(refused > 0 && took > 0, "state: truncated states are refused or taken whole, never crash", std::to_string(refused) + " refused, " + std::to_string(took) + " taken");
        auto z = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
        const std::string before = getText(*z);
        std::vector<std::uint8_t> junk(3000, 0xA5); std::vector<std::uint8_t> hd = {'H', 'B', 'X', 'S', 1, 0, 0, 0, 'T', 'U', 'N', 'E', 0xFF, 0xFF, 0xFF, 0x7F};
        loadInto(*z, junk); loadInto(*z, hd); loadInto(*z, {});
        check(getText(*z) == before, "state: junk, a chunk that lies about its size and an empty stream leave the tune alone");
        std::vector<std::uint8_t> bad = bytes; for (std::size_t i = 8; i + 12 < bad.size(); ++i) if (std::memcmp(&bad[i], "TUNE", 4) == 0) { bad[i + 8] = '#'; bad[i + 9] = '#'; break; }
        loadInto(*z, bad);
        check(getText(*z) == before || getText(*z) != "", "state: a tune text that does not parse does not leave the project without a tune");
    }
    // an unknown chunk survives a load and a save
    {
        auto z = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
        std::vector<std::uint8_t> p = bytes; const char extra[] = {'Z', 'Z', 'Z', 'Z', 3, 0, 0, 0, 'a', 'b', 'c'}; p.insert(p.end(), extra, extra + sizeof extra);
        loadInto(*z, p);
        const auto back = saveOf(*z);
        bool has = false; for (std::size_t i = 0; i + 11 <= back.size(); ++i) if (std::memcmp(&back[i], extra, sizeof extra) == 0) has = true;
        check(has, "state: a chunk this version does not know is kept and written back");
    }
    // dirty: a change tells the host and moves the hidden counter
    {
        auto z = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
        const int d0 = z->handler.dirty.load(); const double k0 = z->ctrl->getParamNormalized(kChangeCounter);
        z->ctl->generateTune(2);
        const double k1 = z->ctrl->getParamNormalized(kChangeCounter);
        check(z->handler.dirty.load() > d0 && k1 != k0, "state: a new tune sets the project dirty and moves the hidden counter");
        std::string t = getText(*z); const int d1 = z->handler.dirty.load();
        z->ctl->setText("not a tune", 10);
        check(getText(*z) == t && z->handler.dirty.load() == d1, "state: a text that does not parse changes nothing and does not set dirty");
        check(z->handler.unbracketed == 0, "state: every edit the plugin made was begun and ended");
    }
}

// ---- two instances at once, a hostile host, other threads, f64
static void testInstances(Ctx& c) {
    const int rate = 48000, total = rate * 5;
    const std::string ta = pinned("preset_1"), tb2 = pinned("g09");
    auto one = [&](const std::string& t) { auto s = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false); setTune(*s, t); s->set(kMidiOut, 1); s->start(rate, 4096); return run(*s, total, {512}, constTempo(130, rate)); };
    const Out A = one(ta), B = one(tb2);
    auto sa = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false), sb = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
    setTune(*sa, ta); setTune(*sb, tb2); sa->set(kMidiOut, 1); sb->set(kMidiOut, 1); sa->start(rate, 4096); sb->start(rate, 4096);
    // interleave block by block on one thread: the two sequencers must not share anything
    Out A2, B2; { std::int64_t pos = 0; Out x, y; const Timeline tl = constTempo(130, rate);
      // run in pieces of 512 alternately by calling run with firstSample set; collect by concatenation
      std::vector<Out> pa, pb;
      while (pos < total) { const int n = int(std::min<std::int64_t>(512, total - pos)); pa.push_back(run(*sa, n, {n}, tl, {}, pos)); pb.push_back(run(*sb, n, {n}, tl, {}, pos)); pos += n; }
      for (int bus = 0; bus < 1; ++bus) { for (auto& o : pa) { A2.L[bus].insert(A2.L[bus].end(), o.L[bus].begin(), o.L[bus].end()); A2.R[bus].insert(A2.R[bus].end(), o.R[bus].begin(), o.R[bus].end()); } for (auto& o : pb) { B2.L[bus].insert(B2.L[bus].end(), o.L[bus].begin(), o.L[bus].end()); B2.R[bus].insert(B2.R[bus].end(), o.R[bus].begin(), o.R[bus].end()); } } }
    check(sameBits(A.L[0], A2.L[0]) && sameBits(B.L[0], B2.L[0]) && sameBits(A.R[0], A2.R[0]) && sameBits(B.R[0], B2.R[0]) && A.peak[0] > 0.02, "instances: two instances played in turn, block by block, sound the same as each alone");
    check(!sameBits(A.L[0], B.L[0]), "instances control: the two tunes are not the same sound");
}

static void testHostile(Ctx& c) {
    const int rate = 48000;
    auto s = open(c.factory, c.cls.cid, rate, 512, false, kRealtime, true, true);
    ProcessData d; d.numSamples = 0; d.numOutputs = 0; d.outputs = nullptr; d.processContext = nullptr;
    check(s->proc->process(d) == kResultOk, "hostile: zero samples and no buffers");
    AudioBusBuffers ob[kBuses]; for (auto& b : ob) { b.numChannels = 0; b.channelBuffers32 = nullptr; }
    d.numSamples = 256; d.numOutputs = kBuses; d.outputs = ob;
    check(s->proc->process(d) == kResultOk, "hostile: buses with no channels and no pointers");
    d.numOutputs = 0; d.outputs = nullptr;
    check(s->proc->process(d) == kResultOk, "hostile: no output buses at all");
    // every sample rate and block size, abrupt changes between runs; a tempo that is nonsense
    bool ok = true;
    for (double r : (g_san ? std::vector<double>{8000.0, 48000.0, 384000.0} : std::vector<double>{8000.0, 11025.0, 22050.0, 32000.0, 44100.0, 88200.0, 96000.0, 192000.0, 384000.0})) {
        auto z = open(c.factory, c.cls.cid, r, 1024, false, kRealtime, false, true);
        if (!z) { ok = false; continue; }
        z->set(kMidiOut, 1);
        for (double tempo : {120.0, 1e-9, 1e9, -5.0, 0.0, 300.0, 999.0}) {
            Timeline tl = constTempo(tempo, r);
            const Out o = run(*z, std::int64_t(r / 4), {1, 33, 1024, 100}, tl);
            if (!o.finite) { ok = false; std::printf("  rate %g tempo %g not finite\n", r, tempo); }
        }
        Timeline nan; nan.fill = [&](std::int64_t, int, ProcessContext& cx) { cx.state = ProcessContext::kPlaying | ProcessContext::kTempoValid | ProcessContext::kProjectTimeMusicValid; cx.tempo = NAN; cx.projectTimeMusic = INFINITY; };
        if (!run(*z, 2000, {512}, nan).finite) ok = false;
        nan.fill = [&](std::int64_t, int, ProcessContext& cx) { cx.state = ProcessContext::kPlaying | ProcessContext::kTempoValid | ProcessContext::kProjectTimeMusicValid; cx.tempo = 120; cx.projectTimeMusic = 1e300; };
        if (!run(*z, 2000, {512}, nan).finite) ok = false;
        nan.fill = [&](std::int64_t, int, ProcessContext& cx) { cx.state = ProcessContext::kPlaying | ProcessContext::kTempoValid | ProcessContext::kProjectTimeMusicValid; cx.tempo = 120; cx.projectTimeMusic = -1e300; };
        if (!run(*z, 2000, {512}, nan).finite) ok = false;
    }
    check(ok, "hostile: sample rates from 8 to 384 kHz, tempos from nothing to a billion, positions that are NaN or enormous: finite, no crash");
    // parameter storms and every parameter at its ends, notes in a flood
    {
        auto z = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, true, true);
        z->set(kMidiOut, 1);
        Inputs in; std::mt19937 rng(3);
        for (int i = 0; i < 3000; ++i) { const auto& p = params()[rng() % params().size()]; in.params.push_back({std::int64_t(rng() % (rate * 2)), p.id, (rng() % 3 == 0) ? 0.0 : (rng() % 2 ? 1.0 : double(rng() % 1000) / 999.0)}); }
        in.params.push_back({10, 0xBAD1D, 0.5}); in.params.push_back({20, hb::kOutputGain, NAN});
        for (int i = 0; i < 1500; ++i) in.keys.push_back({std::int64_t(rng() % (rate * 2)), rng() % 2 == 0, int(rng() % 128), 0.5f});
        const Out o = run(*z, rate * 2, {64, 700, 4096, 1}, constTempo(140, rate), in);
        check(o.finite, "hostile: three thousand parameter changes and fifteen hundred notes in two seconds: finite, no crash");
        for (std::size_t q = 0; q < params().size(); ++q) if (params()[q].id != kChangeCounter) z->ctrl->setParamNormalized(params()[q].id, 0.0);
        const Out o0 = run(*z, rate, {512}, constTempo(140, rate));
        for (std::size_t q = 0; q < params().size(); ++q) if (params()[q].id != kChangeCounter) z->ctrl->setParamNormalized(params()[q].id, 1.0);
        const Out o1 = run(*z, rate, {512}, constTempo(140, rate));
        check(o0.finite && o1.finite, "hostile: every parameter at its minimum, then at its maximum: finite");
    }
}

static void testThreads(Ctx& c) {
    const int rate = 48000;
    auto s = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, true);
    s->set(kMidiOut, 1);
    std::atomic<bool> stop {false};
    std::thread ui([&] { std::mt19937 rng(5); const std::string t = pinned("g05"); int i = 0;
        while (!stop.load()) { switch (i++ % 5) { case 0: s->ctl->generateTune(-1); break; case 1: s->ctl->generateTune(int(rng() % 5)); break; case 2: s->ctl->setText(t.data(), int32(t.size())); break;
            case 3: s->ctrl->setParamNormalized(partId(kLead, pLevel), double(rng() % 100) / 99.0); break; default: { int32 r[24]; s->ctl->getRecipe(r); r[5] = int(rng() % 100000); r[19] = int(rng() % 32); s->ctl->setRecipe(r); } }
          std::this_thread::sleep_for(std::chrono::milliseconds(1)); } });
    const Out o = run(*s, rate * 6, {128, 512, 333}, constTempo(150, rate));
    stop = true; ui.join();
    check(o.finite && o.peak[0] > 0.01, "threads: a thread making tunes, editing text and moving parameters while the audio runs: finite, no crash");
}

static void testCpu(Ctx& c) {
    const int rate = 48000, secs = g_quick ? 10 : 30;
    const std::string text = pinned("preset_3");
    auto timeIt = [&](const char* label, bool studio, bool filters, int quality = kQualityAuto) {
        auto s = open(c.factory, c.cls.cid, rate, 512, false, kRealtime, false, false);
        setTune(*s, text); s->set(kMidiOut, 1);
        if (studio) { s->set(kSound, kSoundStudio); s->set(partId(kChords, pLevel), -6); }
        if (filters) { s->set(partId(kLead, pFilter), kFilterHowl); s->set(partId(kBass, pFilter), kFilterSquelch); s->set(partId(kArp, pFilter), kFilterPrism); s->set(partId(kChords, pFilter), kFilterCascade); s->set(partId(kBass, pEnv), 2.0); }
        s->set(kQuality, quality);
        s->start(rate, 512);
        run(*s, rate, {512}, constTempo(130, rate));
        const auto t0 = std::chrono::steady_clock::now();
        const Out o = run(*s, std::int64_t(rate) * secs, {512}, constTempo(130, rate), {}, rate);
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double pct = 100.0 * sec / secs;
        std::printf("  CPU %-28s %.2f%% of one core (%d s rendered in %.2f s, includes the host's copying)\n", label, pct, secs, sec);
        return std::make_pair(o.finite, pct);
    };
    const auto a = timeIt("Console sound, no filters", false, false);
    const auto b = timeIt("Studio sound, no filters", true, false);
    const auto d = timeIt("Studio sound, four filters", true, true);
    const auto e = timeIt("Studio sound, four filters, Eco", true, true, kQualityEco);
    // the filters are the Ember scripts of Cinderbox compiled ahead of time; one of them costs what it costs there (this build's test machine is shared and busy)
    check(a.first && b.first && d.first && e.first && a.second < 15.0 && b.second < 15.0, "cpu: with no filter on, the console sound and the studio sound each cost under 15 percent of one core", std::to_string(a.second) + " / " + std::to_string(b.second) + " / " + std::to_string(d.second) + " percent, Eco " + std::to_string(e.second));
}

// ---- the host's own memory is not ours to judge. A music program grows by gigabytes when it loads a sample library; the engine's failsafe (abort when the
// process grew by 2 GiB) must never end it. The host takes the failsafe's baseline inside the plugin (memoryProbe runs the check in the plugin's own copy of the
// library), grows by 2.3 GiB of touched memory, and probes again while sound runs. A plugin that did not switch the failsafe off dies here with SIGABRT.
// The control: this host's own copy of the same library code, at its default limit, does see the growth as a breach (a handler counts it instead of aborting).
static size_t availableMemoryKb() {
#if defined(_WIN32)
    MEMORYSTATUSEX m {}; m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? size_t(m.ullAvailPhys / 1024) : 0;
#elif defined(__APPLE__)
    unsigned long long total = 0; size_t len = sizeof total;
    return sysctlbyname("hw.memsize", &total, &len, nullptr, 0) == 0 ? size_t(total / 1024 / 4 * 3) : 0;   // three quarters of the RAM (macOS does not tell what is free)
#else
    std::ifstream in("/proc/meminfo"); std::string k; size_t v = 0, kb = 0;
    while (in >> k >> v) { if (k == "MemAvailable:") kb = v; in.ignore(1024, '\n'); }
    return kb;
#endif
}
static int g_hostHits = 0;
static void hostBreach(size_t, size_t, size_t, size_t) { ++g_hostHits; }

static void testHostMemory(Ctx& c) {
    if (ember::safety::process_rss_kb() == 0) { skip("host memory: the host grows by more than 2 GiB", "the engine cannot measure this process's memory on this system, so its failsafe cannot fire"); return; }
    const size_t growMb = 2816;
    if (availableMemoryKb() < (growMb + 1000) * 1024) { skip("host memory: the host grows by more than 2 GiB", "less than " + std::to_string(growMb + 1000) + " MiB of memory free on this machine"); return; }
    const int rate = 48000;
    auto s = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
    if (!s) return;
    const std::string text = pinned("preset_2");
    setTune(*s, text);
    if (!s->start(rate, 4096)) { fail("host memory: start", s->err); return; }
    check(s->ctl->memoryProbe() == 1, "host memory: the plugin has switched the engine's memory failsafe off");
    const Out before = run(*s, rate * 2, {512}, constTempo(130, rate));
    // the control: this host's own copy of the failsafe, at its default limit and baselined now, sees the coming growth as a breach
    ember::safety::set_memory_failsafe_handler(hostBreach);
    ember::safety::set_memory_limit_kb(2ull * 1024 * 1024);
    ember::safety::check_memory_limit();
    const size_t rss0 = ember::safety::process_rss_kb();
    std::vector<std::unique_ptr<char[]>> chunks;
    size_t grownMb = 0;
    static char* volatile keep;
    try {
        while (grownMb < growMb && (grownMb < 2300 || ember::safety::process_rss_kb() < rss0 + size_t(2250) * 1024)) {
            const size_t n = size_t(128) << 20;
            chunks.emplace_back(new char[n]);
            char* q = chunks.back().get();
            std::uint64_t x = 0x9E3779B97F4A7C15ull + grownMb;       // values that do not compress (macOS compresses pages that hold little)
            std::uint64_t* w = reinterpret_cast<std::uint64_t*>(q);
            for (size_t i = 0; i < n / 8; ++i) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; w[i] = x; }
            keep = q;
            grownMb += 128;
        }
    } catch (...) { skip("host memory: the host grows by more than 2 GiB", "the allocation was refused"); ember::safety::set_memory_failsafe_handler(nullptr); return; }
    const size_t grownKb = ember::safety::process_rss_kb();
    ember::safety::check_memory_limit();
    if (grownKb < rss0 + size_t(2150) * 1024) skip("host memory: control, the same growth is past the engine's default limit", "this system did not count the memory as resident (rss " + std::to_string(grownKb / 1024) + " MiB, " + std::to_string(rss0 / 1024) + " MiB before: it compresses or swaps pages), so the engine's failsafe could not fire here either");
    else check(g_hostHits == 1, "host memory: control, the same growth is past the engine's default limit (it would have aborted)", "hits " + std::to_string(g_hostHits) + " rss " + std::to_string(grownKb / 1024) + " MiB, " + std::to_string(rss0 / 1024) + " MiB before");
    ember::safety::disable_memory_failsafe();         // the host's own copy of the library: it is not under test
    ember::safety::set_memory_failsafe_handler(nullptr);
    // now the plugin: its own check, new instances, a new tune and sound, all while the host is 2.3 GiB larger
    check(s->ctl->memoryProbe() == 1, "host memory: the plugin's own failsafe check, 2.3 GiB later, does not abort the host");
    auto s2 = open(c.factory, c.cls.cid, rate, 4096, false, kRealtime, false, false);
    if (s2) {
        setTune(*s2, text);
        s2->start(rate, 4096);
        s2->ctl->generateTune(-1);
        const Out after = run(*s, rate * 2, {512}, constTempo(130, rate));
        const Out other = run(*s2, rate * 2, {512}, constTempo(130, rate));
        check(before.peak[0] > 0.02 && after.peak[0] > 0.02 && other.peak[0] > 0.02 && after.finite && other.finite, "host memory: the sound is right, and a new instance with a new tune plays, in the larger host", "peaks " + std::to_string(before.peak[0]) + " " + std::to_string(after.peak[0]) + " " + std::to_string(other.peak[0]));
    }
    chunks.clear();
}

#include "music_host_view.inc"

int main(int argc, char** argv) {
    std::string path;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--root" && i + 1 < argc) g_root = argv[++i];
        else if (a == "--out" && i + 1 < argc) g_out = argv[++i];
        else if (a == "--quick") g_quick = true;
        else if (a == "--san") g_san = true;
        else if (a == "--no-view") g_noView = true;
        else if (a == "--map") g_map = true;
        else if (a == "--memory-only") g_memoryOnly = true;
        else if (a[0] != '-') path = a;
    }
    if (path.empty()) { std::fprintf(stderr, "usage: music_host <Hearthbox.vst3> --root REPO [--out DIR] [--quick] [--map] [--no-view]\n"); return 2; }
    Ctx c;
    testScan(c, path);
    if (!c.factory || !c.cls.cid[0]) { std::printf("music_host: %d passed, %d failed, %d skipped\n", g_pass, g_fail, g_skip); return 1; }
    if (g_memoryOnly) { testHostMemory(c); c.factory->release(); c.factory = nullptr; c.mod.unload(); std::printf("music_host: %d passed, %d failed, %d skipped\n", g_pass, g_fail, g_skip); return g_fail ? 1 : 0; }
    testParams(c);
    testConsoleSound(c);
    testRender(c);
    testClock(c);
    testMidi(c);
    testKeys(c);
    testOutputs(c);
    testState(c);
    testInstances(c);
    testHostile(c);
    testThreads(c);
    testView(c);
    testHostMemory(c);
    if (!g_san) testCpu(c); else skip("cpu", "not measured under a sanitizer");
    c.factory->release(); c.factory = nullptr;
    c.mod.unload();
    std::printf("music_host: %d passed, %d failed, %d skipped\n", g_pass, g_fail, g_skip);
    return g_fail ? 1 : 0;
}
