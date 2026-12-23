// hb_plugin.cpp - the VST3 component of Hearthbox: one object that is processor and controller (a single-component instrument),
// the factory, and the module entry points. Six stereo outputs (Mix and one for each part), a note input, a MIDI output.
#include "vst3_view_abi.hpp"

#include "hb_control.hpp"
#include "hb_handler2.hpp"
#include "hb_engine.hpp"
#include "hb_fs.hpp"
#include "hb_params.hpp"
#include "hb_project.hpp"
#include "hb_screen.hpp"
#include "hb_state.hpp"
#include "midi_file.hpp"
#include "safety.hpp"
#include "shell_view.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace hb {

static const FUID kClassId(0x4845A27B, 0x1D2E4C69, 0x9B0F3E6A, 0x57C8D1F4);

namespace {
constexpr int kMaxEvents = 2048;
void toU16(String128 dst, const std::string& s) { copyAsciiToString128(dst, s.c_str()); }
std::string fromU16(const tchar* s) { std::string r; while (s && *s && r.size() < 127) r.push_back(char(*s++ & 0x7F)); return r; }
const char* const kBusNames[kBuses] = {"Mix", "Lead", "Bass", "Arp", "Chords", "Drums"};
}

template <class T, class Less>
void insertionSort(T* a, int n, Less less) {   // no allocation on the audio thread (std::stable_sort may allocate); stable
    for (int i = 1; i < n; ++i) { T v = a[i]; int j = i - 1; while (j >= 0 && less(v, a[j])) { a[j + 1] = a[j]; --j; } a[j + 1] = v; }
}

class Plugin final : public IComponent, public IAudioProcessor, public IEditController, public IProcessContextRequirements, public IHearthControl, public Port {
public:
    Plugin() {
        ember::safety::disable_memory_failsafe();   // a host's memory is not ours to judge
        const auto& l = params();
        value_ = std::make_unique<std::atomic<double>[]>(l.size());
        applied_.assign(l.size(), 0.0);
        for (std::size_t i = 0; i < l.size(); ++i) { value_[i].store(l[i].defNorm()); applied_[i] = l[i].defNorm(); engine_.setNormalized(i, l[i].defNorm()); }
        counterIdx_ = paramIndex(kChangeCounter);
        pev_.resize(kMaxEvents); keys_.resize(kMaxEvents);
        for (int b = 0; b < kBuses; ++b) busActive_[b] = b == 0;
    }

    // ---- FUnknown
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        void* r = nullptr;
        if (iidEqual(iid, FUnknown::iid.data) || iidEqual(iid, IPluginBase::iid.data) || iidEqual(iid, IComponent::iid.data)) r = static_cast<IComponent*>(this);
        else if (iidEqual(iid, IAudioProcessor::iid.data)) r = static_cast<IAudioProcessor*>(this);
        else if (iidEqual(iid, IEditController::iid.data)) r = static_cast<IEditController*>(this);
        else if (iidEqual(iid, IProcessContextRequirements::iid.data)) r = static_cast<IProcessContextRequirements*>(this);
        else if (iidEqual(iid, IHearthControl::iid.data)) r = static_cast<IHearthControl*>(this);
        if (!r) { *obj = nullptr; return kNoInterface; }
        addRef();
        *obj = r;
        return kResultOk;
    }
    uint32 PLUGIN_API addRef() override { return ++refs_; }
    uint32 PLUGIN_API release() override { const uint32 r = --refs_; if (r == 0) delete this; return r; }

    // ---- IPluginBase
    tresult PLUGIN_API initialize(FUnknown*) override { return kResultOk; }
    tresult PLUGIN_API terminate() override { engine_.deactivate(); setHandler(nullptr); return kResultOk; }

    // ---- IComponent
    tresult PLUGIN_API getControllerClassId(TUID) override { return kNotImplemented; }
    tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
    int32 PLUGIN_API getBusCount(MediaType t, BusDirection dir) override {
        if (t == kAudio) return dir == kOutput ? kBuses : 0;
        return 1;
    }
    tresult PLUGIN_API getBusInfo(MediaType t, BusDirection dir, int32 index, BusInfo& b) override {
        b = BusInfo();
        if (t == kAudio) {
            if (dir != kOutput || index < 0 || index >= kBuses) return kInvalidArgument;
            b.mediaType = kAudio; b.direction = kOutput; b.channelCount = 2;
            copyAsciiToString128(b.name, kBusNames[index]);
            b.busType = index == 0 ? kMain : kAux; b.flags = index == 0 ? BusInfo::kDefaultActive : 0;
            return kResultOk;
        }
        if (t == kEvent) {
            if (index != 0) return kInvalidArgument;
            b.mediaType = kEvent; b.direction = dir; b.channelCount = 16;
            copyAsciiToString128(b.name, dir == kInput ? "Notes In" : "MIDI Out");
            b.busType = kMain; b.flags = BusInfo::kDefaultActive;
            return kResultOk;
        }
        return kInvalidArgument;
    }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
    tresult PLUGIN_API activateBus(MediaType t, BusDirection dir, int32 index, TBool state) override {
        if (t == kAudio && dir == kOutput && index >= 0 && index < kBuses) busActive_[index].store(state != 0);
        return kResultOk;
    }
    tresult PLUGIN_API setActive(TBool state) override {
        if (state) {
            const auto& l = params();
            for (std::size_t i = 0; i < l.size(); ++i) { applied_[i] = value_[i].load(); engine_.setNormalized(i, applied_[i]); }
            engine_.activate(sampleRate_);
            project_.poll();
            TuneBox box;
            if (project_.copyBox(box)) engine_.setTune(box, true);
            active_.store(true, std::memory_order_release);
        } else {
            active_.store(false, std::memory_order_release);
            engine_.deactivate();
        }
        return kResultOk;
    }
    tresult PLUGIN_API setState(IBStream* s) override { return loadFrom(s); }
    tresult PLUGIN_API getState(IBStream* s) override {
        if (!s) return kInvalidArgument;
        StateData d;
        const auto& l = params();
        for (std::size_t i = 0; i < l.size(); ++i) d.values.push_back({l[i].id, value_[i].load(std::memory_order_relaxed)});
        d.haveTune = true; d.tune = project_.text();
        d.haveRecipe = true; d.recipe = project_.recipe();
        d.page = std::uint32_t(view_.page); d.selected = std::uint32_t(view_.part);
        d.unknown = unknownChunks_;
        const auto bytes = saveState(d);
        int32 written = 0;
        if (s->write(const_cast<std::uint8_t*>(bytes.data()), int32(bytes.size()), &written) != kResultOk || written != int32(bytes.size())) return kInternalError;
        return kResultOk;
    }

    // ---- IAudioProcessor
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* ins, int32 nin, SpeakerArrangement* outs, int32 nout) override {
        (void)ins;
        if (nin != 0 || nout < 1 || nout > kBuses) return kResultFalse;
        for (int32 i = 0; i < nout; ++i) if (outs[i] != SpeakerArr::kStereo) return kResultFalse;
        return kResultTrue;
    }
    tresult PLUGIN_API getBusArrangement(BusDirection dir, int32 index, SpeakerArrangement& a) override {
        if (dir != kOutput || index < 0 || index >= kBuses) return kInvalidArgument;
        a = SpeakerArr::kStereo;
        return kResultOk;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 s) override { return (s == kSample32 || s == kSample64) ? kResultTrue : kResultFalse; }
    uint32 PLUGIN_API getLatencySamples() override { return uint32(Engine::latencyFor(sampleRate_)); }
    tresult PLUGIN_API setupProcessing(ProcessSetup& s) override {
        if (s.sampleRate < 8000.0 || s.sampleRate > 400000.0) return kInvalidArgument;
        const bool was = active_.load();
        sampleRate_ = s.sampleRate;
        maxBlock_ = std::max<int32>(s.maxSamplesPerBlock, 1);
        for (int b = 0; b < kBuses; ++b) for (int c = 0; c < 2; ++c) scratch_[b][c].assign(std::size_t(maxBlock_), 0.0f);
        midiScratch_.reserve(512);
        if (was) { setActive(false); setActive(true); }
        return kResultOk;
    }
    tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }
    uint32 PLUGIN_API getTailSamples() override { return kInfiniteTail; }
    uint32 PLUGIN_API getProcessContextRequirements() override {
        return kNeedProjectTimeMusic | kNeedCycleMusic | kNeedTempo | kNeedTransportState;
    }

    tresult PLUGIN_API process(ProcessData& d) override;

    // ---- IEditController
    tresult PLUGIN_API setComponentState(IBStream* s) override { return loadFrom(s); }
    int32 PLUGIN_API getParameterCount() override { return int32(params().size()); }
    tresult PLUGIN_API getParameterInfo(int32 i, ParameterInfo& info) override {
        if (i < 0 || std::size_t(i) >= params().size()) return kInvalidArgument;
        const auto& p = params()[std::size_t(i)];
        info = ParameterInfo();
        info.id = p.id;
        toU16(info.title, p.name); toU16(info.shortTitle, p.name); toU16(info.units, p.curve == shell::Curve::Linear || p.curve == shell::Curve::Log ? p.units : "");
        info.stepCount = p.curve == shell::Curve::Toggle ? 1 : p.steps;
        info.defaultNormalizedValue = p.defNorm();
        info.unitId = 0;
        info.flags = p.id == kChangeCounter ? (ParameterInfo::kIsHidden | ParameterInfo::kIsReadOnly) : ParameterInfo::kCanAutomate;
        if (p.curve == shell::Curve::List) info.flags |= ParameterInfo::kIsList;
        if (p.bypass) info.flags |= ParameterInfo::kIsBypass;
        return kResultOk;
    }
    tresult PLUGIN_API getParamStringByValue(ParamID id, ParamValue v, String128 s) override {
        const std::size_t i = paramIndex(id);
        if (i >= params().size()) return kInvalidArgument;
        toU16(s, params()[i].toString(params()[i].toPlain(v)));
        return kResultOk;
    }
    tresult PLUGIN_API getParamValueByString(ParamID id, tchar* s, ParamValue& v) override {
        const std::size_t i = paramIndex(id);
        if (i >= params().size()) return kInvalidArgument;
        double plain = 0;
        if (!params()[i].fromString(fromU16(s), plain)) return kResultFalse;
        v = params()[i].toNorm(plain);
        return kResultOk;
    }
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID id, ParamValue v) override { const std::size_t i = paramIndex(id); return i < params().size() ? params()[i].toPlain(v) : 0.0; }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID id, ParamValue p) override { const std::size_t i = paramIndex(id); return i < params().size() ? params()[i].toNorm(p) : 0.0; }
    ParamValue PLUGIN_API getParamNormalized(ParamID id) override { const std::size_t i = paramIndex(id); return i < params().size() ? value_[i].load(std::memory_order_relaxed) : 0.0; }
    tresult PLUGIN_API setParamNormalized(ParamID id, ParamValue v) override {
        const std::size_t i = paramIndex(id);
        if (i >= params().size() || !std::isfinite(v)) return kInvalidArgument;
        value_[i].store(std::min(std::max(v, 0.0), 1.0), std::memory_order_relaxed);
        return kResultOk;
    }
    tresult PLUGIN_API setComponentHandler(IComponentHandler* h) override { setHandler(h); return kResultOk; }
    IPlugView* PLUGIN_API createView(FIDString name) override {
        if (!name || std::strcmp(name, "editor") != 0) return nullptr;
        auto* v = new shell::ShellView(makeScreen(*this));
        v->hold(static_cast<IComponent*>(this));
        return v;
    }

    // ---- Port (the window's way to edit)
    double get(std::size_t i) override { return i < params().size() ? value_[i].load(std::memory_order_relaxed) : 0.0; }
    void begin(std::size_t i) override { if (handler_ && i < params().size()) handler_->beginEdit(params()[i].id); }
    void set(std::size_t i, double v) override {
        if (i >= params().size()) return;
        v = std::min(std::max(v, 0.0), 1.0);
        value_[i].store(v, std::memory_order_relaxed);
        if (handler_) handler_->performEdit(params()[i].id, v);
    }
    void end(std::size_t i) override { if (handler_ && i < params().size()) handler_->endEdit(params()[i].id); }
    Recipe recipe() override { return project_.recipe(); }
    void setRecipe(const Recipe& r) override { project_.setRecipe(r); changed(); }
    void generate(int part) override { if (project_.generate(part)) changed(); }
    void newSeed() override { project_.newSeed(); changed(); }
    std::string folderPath(bool make) {
        std::string dir = hb::documentsDir();
        if (dir.empty()) dir = ".";
        if (make) hb::makeDir(dir);
        dir += "/Hearthbox";
        if (make) hb::makeDir(dir);
        return dir;
    }
    void openFolder() override { hb::openFolder(folderPath(true)); }
    std::string userFolder() override { return folderPath(false); }
    std::string saveMidi() override {
        // the file holds 4 passes when Vary is on (so the variations of later passes are in it), else one; at the host's last tempo
        int bars = 0;
        { TuneBox box; TuneInfo ti; if (project_.copyBox(box) && (tuneInfo(box, ti), project_.recipe().vary)) bars = ti.passBars * 4; }
        const std::vector<std::uint8_t> bytes = midiBytes(lastTempo_.load(std::memory_order_relaxed), bars, 0);
        const std::string dir = folderPath(true);
        const Recipe r = project_.recipe();
        char name[96];
        std::snprintf(name, sizeof name, "%s_%s_%d.mid", r.name, kMoodNames[r.mood & 3], r.seed);
        const std::string f = dir + "/" + name;
        FILE* o = hb::openFile(f, "wb");
        if (!o) return "COULD NOT WRITE " + f;
        const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), o) == bytes.size();
        std::fclose(o);
        return ok ? "SAVED " + f : "COULD NOT WRITE " + f;
    }
    std::string tuneFileName() { return folderPath(false) + "/" + std::string(project_.recipe().name) + ".tune"; }
    std::string saveTuneFile() override {
        const std::string dir = folderPath(true);
        const std::string f = tuneFileName();
        const std::string t = project_.text();
        FILE* o = hb::openFile(f, "wb");
        if (!o) return {};
        const bool ok = std::fwrite(t.data(), 1, t.size(), o) == t.size();
        std::fclose(o);
        (void)dir;
        return ok ? f : std::string();
    }
    std::string loadTuneFile() override {
        const std::string f = tuneFileName();
        FILE* in = hb::openFile(f, "rb");
        if (!in) return "NO FILE " + f;
        std::string t;
        char buf[1024];
        std::size_t got;
        while ((got = std::fread(buf, 1, sizeof buf, in)) > 0 && t.size() < 100000) t.append(buf, got);
        std::fclose(in);
        t.erase(std::remove(t.begin(), t.end(), '\r'), t.end());
        std::string err;
        if (!project_.setText(t, err)) return err.empty() ? "THE TUNE DID NOT READ" : err;
        changed();
        return {};
    }
    std::string tuneText() override { return project_.text(); }
    bool setTuneText(const std::string& text, std::string& error) override {
        if (!project_.setText(text, error)) return false;
        changed();
        return true;
    }
    bool undo() override { if (!project_.undo()) return false; changed(); return true; }
    bool canUndo() override { return project_.canUndo(); }
    std::uint32_t changes() override { return project_.changes(); }
    int playSection() override { return engine_.section(); }
    int playStep() override { return engine_.running() ? engine_.stepInSection() : -1; }
    std::uint32_t partNotes(int p) override { return p >= 0 && p < kParts ? engine_.noteCount(p) : 0; }
    View& view() override { return view_; }
    std::string presetName() override { return presetName_; }
    void setPresetName(const std::string& n) override { presetName_ = n; }
    void replaceTune(const std::string& text, const Recipe& r) override { if (project_.replace(text, r)) changed(); }
    void setListen(bool on) override { listening_ = on; engine_.setListen(on); }
    bool listening() override { return listening_; }
    std::int64_t step() override { return engine_.step(); }
    double meter() override { return engine_.meter(); }
    double reductionDb() override { return engine_.reductionDb(); }
    bool safetyTripped() override { return engine_.safetyTripped(); }
    void safetyReset() override { engine_.safetyReset(); }
    std::string tuneName() override { const TuneInfo t = project_.info(); return t.name; }

    // ---- IHearthControl (the test host)
    int32 PLUGIN_API getText(char* buf, int32 cap) override { const std::string t = project_.text(); if (buf && cap > 0) std::memcpy(buf, t.data(), std::min<std::size_t>(t.size(), std::size_t(cap))); return int32(t.size()); }
    tresult PLUGIN_API setText(const char* text, int32 len) override {
        if (!text || len < 0 || len > 100000) return kInvalidArgument;
        std::string err;
        if (!project_.setText(std::string(text, std::size_t(len)), err)) return kResultFalse;
        changed();
        return kResultOk;
    }
    tresult PLUGIN_API getRecipe(int32* f) override { if (!f) return kInvalidArgument; int v[kRecipeInts]; recipeToInts(project_.recipe(), v); for (int i = 0; i < kRecipeInts; ++i) f[i] = v[i]; return kResultOk; }
    tresult PLUGIN_API setRecipe(const int32* f) override {
        if (!f) return kInvalidArgument;
        Recipe r = project_.recipe();
        int v[kRecipeInts]; for (int i = 0; i < kRecipeInts; ++i) v[i] = f[i];
        recipeFromInts(v, r);
        project_.setRecipe(r);
        changed();
        return kResultOk;
    }
    tresult PLUGIN_API generateTune(int32 part) override { if (part < -1 || part >= kParts) return kInvalidArgument; if (!project_.generate(part)) return kResultFalse; changed(); return kResultOk; }
    int32 PLUGIN_API midiFile(double tempo, int32 bars, int32 startBar, uint8* buf, int32 cap) override {
        const auto b = midiBytes(tempo, bars, startBar);
        if (buf && cap > 0) std::memcpy(buf, b.data(), std::min<std::size_t>(b.size(), std::size_t(cap)));
        return int32(b.size());
    }
    void PLUGIN_API setListen(TBool on) override { setListen(on != 0); }
    int64 PLUGIN_API stepNow() override { return engine_.step(); }
    int32 PLUGIN_API sectionNow() override { return engine_.section(); }
    int32 PLUGIN_API exactPath() override { return engine_.exactPath() ? 1 : 0; }
    int64 PLUGIN_API globalPos() override { return engine_.globalPos(); }
    int64 PLUGIN_API nonFinite() override { return std::int64_t(engine_.nonFiniteCount()); }
    int32 PLUGIN_API latencyNow() override { return engine_.latency(); }
    int32 PLUGIN_API memoryProbe() override { ember::safety::check_memory_limit(); return ember::safety::memory_failsafe_disabled() ? 1 : 0; }

private:
    std::vector<std::uint8_t> midiBytes(double tempo, int bars, int startBar) {
        TuneBox box;
        if (!project_.copyBox(box)) return {};
        MidiOpts o;
        const auto plain = [&](std::uint32_t id) { return engine_.plain(paramIndex(id)); };
        o.tempo = tempo > 0 ? tempo : 120.0;
        o.bars = bars; o.startBar = startBar;
        o.transpose = int(std::lround(plain(kTranspose)));
        const int ms = int(std::lround(plain(kMode)));
        o.modeOverride = ms == 0 ? -1 : ms - 1;
        const int sec = int(std::lround(plain(kSection)));
        o.section = sec == 0 ? -1 : sec - 1;
        for (int l = 0; l < 4; ++l) o.varyOff[l] = plain(partId(l == 3 ? kDrums : l, pVary)) < 0.5;
        TuneInfo ti; tuneInfo(box, ti);
        o.title = ti.name;
        o.partMask = 0;
        {   // the parts that sound: not muted, not left out by a solo (the level does not matter: Chords sit at their floor by default)
            bool anySolo = false;
            for (int q = 0; q < kParts; ++q) anySolo = anySolo || plain(partId(q, pSolo)) >= 0.5;
            for (int q = 0; q < kParts; ++q) {
                bool on = plain(partId(q, pMute)) < 0.5 && (!anySolo || plain(partId(q, pSolo)) >= 0.5);
                if (on) o.partMask |= 1 << q;
            }
        }
        return makeMidiFile(box, o);
    }
    void setHandler(IComponentHandler* h) {
        if (handler2_) { handler2_->release(); handler2_ = nullptr; }
        handler_ = h;
        if (h) { void* p = nullptr; if (h->queryInterface(IComponentHandler2::iid.data, &p) == kResultOk) handler2_ = static_cast<IComponentHandler2*>(p); }
    }
    // the tune changed: the host is told, and the hidden counter moves so a host that ignores setDirty still saves
    void changed() {
        const std::uint32_t n = project_.changes();
        const double v = double(n % 1024) / 1023.0;
        value_[counterIdx_].store(v, std::memory_order_relaxed);
        if (handler_) { handler_->beginEdit(kChangeCounter); handler_->performEdit(kChangeCounter, v); handler_->endEdit(kChangeCounter); }
        if (handler2_) handler2_->setDirty(true);
    }
    tresult loadFrom(IBStream* s) {
        if (!s) return kInvalidArgument;
        std::vector<std::uint8_t> bytes;
        std::uint8_t buf[4096];
        for (;;) {
            int32 got = 0;
            if (s->read(buf, int32(sizeof buf), &got) != kResultOk || got <= 0) break;
            bytes.insert(bytes.end(), buf, buf + got);
            if (bytes.size() > kMaxStateBytes) return kResultFalse;
        }
        StateData d;
        if (!loadState(bytes.data(), bytes.size(), d)) return kResultFalse;
        for (const auto& [id, v] : d.values) {
            const std::size_t i = paramIndex(id);
            if (i < params().size()) value_[i].store(v, std::memory_order_relaxed);
        }
        project_.restore(d.haveTune ? &d.tune : nullptr, d.haveRecipe ? &d.recipe : nullptr);
        unknownChunks_ = d.unknown;
        view_.page = int(std::min<std::uint32_t>(d.page, 4)); view_.part = int(std::min<std::uint32_t>(d.selected, 4));
        if (!active_.load()) { const auto& l = params(); for (std::size_t i = 0; i < l.size(); ++i) engine_.setNormalized(i, value_[i].load()); }
        return kResultOk;
    }

    std::atomic<uint32> refs_ {1};
    IComponentHandler* handler_ {nullptr};
    IComponentHandler2* handler2_ {nullptr};
    Engine engine_;
    Project project_;
    std::atomic<bool> active_ {false};
    std::unique_ptr<std::atomic<double>[]> value_;
    std::vector<double> applied_;
    std::size_t counterIdx_ {0};
    std::vector<std::uint8_t> unknownChunks_;
    double sampleRate_ {48000.0};
    int32 maxBlock_ {4096};
    bool listening_ {false};
    View view_;
    std::string presetName_;
    std::atomic<bool> busActive_[kBuses];
    std::vector<float> scratch_[kBuses][2];
    std::atomic<double> lastTempo_ {120.0};   // the host's last tempo: SAVE MIDI writes it
    std::vector<ParamEvent> pev_;
    std::vector<KeyEvent> keys_;
    std::vector<MidiOut> midiScratch_;
};

tresult Plugin::process(ProcessData& d) {
    const auto& l = params();
    // the control thread's values (a drag in our window, a state load) reach the engine first
    for (std::size_t i = 0; i < l.size(); ++i) {
        const double v = value_[i].load(std::memory_order_relaxed);
        if (v != applied_[i]) { applied_[i] = v; engine_.setNormalized(i, v); }
    }
    if (const TuneBox* t = project_.poll()) engine_.setTune(*t, false);

    // the host's parameter points, as events for the engine's 32-sample lines
    int nPev = 0;
    if (d.inputParameterChanges) {
        const int32 count = d.inputParameterChanges->getParameterCount();
        for (int32 q = 0; q < count; ++q) {
            IParamValueQueue* queue = d.inputParameterChanges->getParameterData(q);
            if (!queue) continue;
            const std::size_t idx = paramIndex(queue->getParameterId());
            if (idx >= l.size()) continue;
            const int32 pc = queue->getPointCount();
            for (int32 k = 0; k < pc; ++k) {
                int32 off = 0; double v = 0;
                if (queue->getPoint(k, off, v) != kResultOk || !std::isfinite(v)) continue;
                v = std::min(std::max(v, 0.0), 1.0);
                if (off < 0) off = 0;
                if (nPev == kMaxEvents) { pev_[kMaxEvents - 1] = {off, std::uint32_t(idx), v}; continue; }
                pev_[std::size_t(nPev++)] = {off, std::uint32_t(idx), v};
            }
            if (pc > 0) { int32 off = 0; double v = 0; if (queue->getPoint(pc - 1, off, v) == kResultOk && std::isfinite(v)) { value_[idx].store(std::min(std::max(v, 0.0), 1.0), std::memory_order_relaxed); applied_[idx] = value_[idx].load(); } }
        }
        insertionSort(pev_.data(), nPev, [](const ParamEvent& a, const ParamEvent& b) { return a.sample < b.sample; });
    }
    int nKeys = 0;
    if (d.inputEvents) {
        const int32 count = d.inputEvents->getEventCount();
        for (int32 i = 0; i < count && nKeys < kMaxEvents; ++i) {
            alignas(Event) unsigned char raw[sizeof(Event)] {};
            Event& e = *reinterpret_cast<Event*>(raw);
            if (d.inputEvents->getEvent(i, e) != kResultOk) continue;
            if (e.type == Event::kNoteOnEvent) keys_[std::size_t(nKeys++)] = {std::max(0, e.sampleOffset), e.noteOn.velocity > 0.0f, e.noteOn.pitch, int(std::lround(e.noteOn.velocity * 127.0f))};
            else if (e.type == Event::kNoteOffEvent) keys_[std::size_t(nKeys++)] = {std::max(0, e.sampleOffset), false, e.noteOff.pitch, 0};
        }
        insertionSort(keys_.data(), nKeys, [](const KeyEvent& a, const KeyEvent& b) { return a.sample < b.sample; });
    }
    const int frames = d.numSamples;
    if (frames <= 0 || !d.outputs || d.numOutputs < 1 || !active_.load(std::memory_order_acquire)) {
        for (int k = 0; k < nPev; ++k) engine_.setNormalized(pev_[std::size_t(k)].index, pev_[std::size_t(k)].norm);
        return kResultOk;
    }
    Transport tr;
    double tempo = 120.0;
    if (const ProcessContext* c = d.processContext) {
        tr.valid = true;
        tr.playing = (c->state & ProcessContext::kPlaying) != 0;
        tr.positionValid = (c->state & ProcessContext::kProjectTimeMusicValid) != 0 && std::isfinite(c->projectTimeMusic) && std::fabs(c->projectTimeMusic) < 1.0e9;
        tr.tempoValid = (c->state & ProcessContext::kTempoValid) != 0 && std::isfinite(c->tempo) && c->tempo > 0.0;
        tr.tempo = tr.tempoValid ? c->tempo : 120.0;
        tr.ppq = tr.positionValid ? c->projectTimeMusic : 0.0;
        tr.cycle = (c->state & ProcessContext::kCycleActive) && (c->state & ProcessContext::kCycleValid) && std::isfinite(c->cycleStartMusic) && std::isfinite(c->cycleEndMusic) && std::fabs(c->cycleStartMusic) < 1.0e9 && std::fabs(c->cycleEndMusic) < 1.0e9 && c->cycleEndMusic > c->cycleStartMusic;
        tr.cycleStart = c->cycleStartMusic; tr.cycleEnd = c->cycleEndMusic;
        tempo = tr.tempo;
        if (tr.tempoValid) lastTempo_.store(tr.tempo, std::memory_order_relaxed);
    }
    const bool f64 = d.symbolicSampleSize == kSample64;
    // which outputs are in use
    float* outp[kBuses][2] {};
    bool use[kBuses] {};
    for (int b = 0; b < kBuses; ++b) {
        use[b] = b < d.numOutputs && busActive_[b].load() && d.outputs[b].numChannels >= 2 && (f64 ? d.outputs[b].channelBuffers64 != nullptr : d.outputs[b].channelBuffers32 != nullptr);
        if (b == 0) use[b] = true;      // the main bus always plays; if the host gave none, into scratch
    }
    int midiCount = 0;
    for (int start = 0; start < frames;) {
        const int n = std::min<int>(frames - start, maxBlock_);
        Block blk;
        blk.frames = n;
        blk.transport = tr;
        if (tr.playing && tr.positionValid && tr.tempoValid) blk.transport.ppq = tr.ppq + double(start) * tempo / (60.0 * sampleRate_);
        // events of this piece
        int p0 = 0; while (p0 < nPev && pev_[std::size_t(p0)].sample < start) ++p0;
        int p1 = p0; while (p1 < nPev && pev_[std::size_t(p1)].sample < start + n) ++p1;
        int k0 = 0; while (k0 < nKeys && keys_[std::size_t(k0)].sample < start) ++k0;
        int k1 = k0; while (k1 < nKeys && keys_[std::size_t(k1)].sample < start + n) ++k1;
        for (int i = p0; i < p1; ++i) pev_[std::size_t(i)].sample -= start;
        for (int i = k0; i < k1; ++i) keys_[std::size_t(i)].sample -= start;
        blk.pev = pev_.data() + p0; blk.npev = p1 - p0;
        blk.keys = keys_.data() + k0; blk.nkeys = k1 - k0;
        for (int b = 0; b < kBuses; ++b) {
            if (!use[b]) continue;
            for (int c = 0; c < 2; ++c) {
                const bool direct = b < d.numOutputs && d.outputs[b].numChannels >= 2 && !f64 && d.outputs[b].channelBuffers32 && d.outputs[b].channelBuffers32[c];
                outp[b][c] = direct ? d.outputs[b].channelBuffers32[c] + start : scratch_[b][c].data();
                blk.out[b][c] = outp[b][c];
            }
        }
        engine_.process(blk);
        if (f64)
            for (int b = 0; b < kBuses; ++b) {
                if (!use[b] || b >= d.numOutputs || d.outputs[b].numChannels < 2 || !d.outputs[b].channelBuffers64) continue;
                for (int c = 0; c < 2; ++c) { double* o = d.outputs[b].channelBuffers64[c] + start; for (int i = 0; i < n; ++i) o[i] = double(outp[b][c][i]); }
            }
        else
            for (int b = 0; b < kBuses; ++b) {
                if (!use[b] || b >= d.numOutputs || d.outputs[b].numChannels < 2) continue;
                for (int c = 0; c < 2; ++c) if (outp[b][c] != d.outputs[b].channelBuffers32[c] + start && d.outputs[b].channelBuffers32[c]) std::memcpy(d.outputs[b].channelBuffers32[c] + start, outp[b][c], sizeof(float) * std::size_t(n));
            }
        int nm = 0;
        const MidiOut* mo = engine_.midi(nm);
        if (d.outputEvents)
            for (int i = 0; i < nm; ++i) {
                alignas(Event) unsigned char raw[sizeof(Event)] {};
                Event& e = *reinterpret_cast<Event*>(raw);
                e.busIndex = 0; e.sampleOffset = start + mo[i].sample; e.ppqPosition = 0.0; e.flags = 0;
                if (mo[i].on) { e.type = Event::kNoteOnEvent; e.noteOn.channel = int16(mo[i].chan); e.noteOn.pitch = int16(mo[i].pitch); e.noteOn.velocity = float(mo[i].vel) / 127.0f; e.noteOn.noteId = -1; }
                else { e.type = Event::kNoteOffEvent; e.noteOff.channel = int16(mo[i].chan); e.noteOff.pitch = int16(mo[i].pitch); e.noteOff.velocity = 0.0f; e.noteOff.noteId = -1; }
                d.outputEvents->addEvent(e);
                ++midiCount;
            }
        start += n;
    }
    for (int b = 0; b < d.numOutputs && b < kBuses; ++b) d.outputs[b].silenceFlags = 0;
    return kResultOk;
}

} // namespace hb

// ---- the factory --------------------------------------------------------------------------------------------------

namespace {
void copyTrunc(char* dst, std::size_t cap, const char* src) {
    std::memset(dst, 0, cap);
    const std::size_t n = std::min(std::strlen(src), cap - 1);
    std::memcpy(dst, src, n);
}
FUnknown* createPlugin(void*) { return static_cast<IComponent*>(new hb::Plugin); }
}

// The engine's memory failsafe aborts the whole process when it has grown by 2 GiB. In a music program that is an ordinary
// sample library, so it is turned off for good before any of our code can run: at module load, in the factory and in the
// constructor of the plugin.
static bool hostSafe() { ember::safety::disable_memory_failsafe(); return true; }

extern "C" {
SMTG_EXPORT_SYMBOL Steinberg::IPluginFactory* PLUGIN_API GetPluginFactory() {
    hostSafe();
    PFactoryInfo info {};
    copyTrunc(info.vendor, sizeof info.vendor, "Ember");
    copyTrunc(info.url, sizeof info.url, "https://github.com/ConnorBP/ember-lang");
    copyTrunc(info.email, sizeof info.email, "");
    info.flags = PFactoryInfo::kUnicode;
    auto* f = new CPluginFactory(info);
    PClassInfo2 c {};
    std::memcpy(c.cid, hb::kClassId.toTUID(), 16);
    c.cardinality = PClassInfo::kManyInstances;
    copyTrunc(c.category, sizeof c.category, kVstAudioEffectClass);
    copyTrunc(c.name, sizeof c.name, "Hearthbox");
    c.classFlags = 0;
    copyTrunc(c.subCategories, sizeof c.subCategories, PlugType::kInstrumentSynth);
    copyTrunc(c.vendor, sizeof c.vendor, "Ember");
    copyTrunc(c.version, sizeof c.version, "0.1.0");
    copyTrunc(c.sdkVersion, sizeof c.sdkVersion, kVstVersionString);
    f->registerClass(c, createPlugin);
    return f;
}
}

#if defined(_WIN32)
SMTG_EXPORT_SYMBOL bool InitDll() { return hostSafe(); }
SMTG_EXPORT_SYMBOL bool ExitDll() { return true; }
#elif defined(__APPLE__)
SMTG_EXPORT_SYMBOL bool bundleEntry(void*) { return hostSafe(); }
SMTG_EXPORT_SYMBOL bool bundleExit() { return true; }
#else
SMTG_EXPORT_SYMBOL bool ModuleEntry(void*) { return hostSafe(); }
SMTG_EXPORT_SYMBOL bool ModuleExit() { return true; }
#endif
