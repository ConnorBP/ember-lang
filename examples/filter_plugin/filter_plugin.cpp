// filter_plugin.cpp - the VST3 component: one object that is processor and controller (a single-component effect),
// the factory, and the module entry points.
#include "vst3_view_abi.hpp"

#include "filter_curve.hpp"
#include "filter_test_iface.hpp"
#include "script_host.hpp"
#include "safety.hpp"
#include "fp_fs.hpp"
#include "filter_engine.hpp"
#include "filter_params.hpp"
#include "filter_screen.hpp"
#include "filter_state.hpp"
#include "shell_view.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace fp {

// class id; made once and never changed
static const FUID kClassId(0x7E702BD3, 0xEAF87963, 0x309021AD, 0x174D1EED);

namespace {
constexpr int kSegment = 32;          // automation is applied on a 32-sample grid, as straight lines between points
constexpr int kMaxPoints = 64;

char16 u16(char c) { return static_cast<char16>(static_cast<unsigned char>(c)); }
void toU16(String128 dst, const std::string& s) { copyAsciiToString128(dst, s.c_str()); }
std::string fromU16(const tchar* s) { std::string r; while (s && *s && r.size() < 127) r.push_back(char(*s++ & 0x7F)); return r; }
}

class Plugin final : public IComponent, public IAudioProcessor, public IEditController, public IProcessContextRequirements, public ParamPort, public ICinderTest {
public:
    Plugin() {
        ember::safety::disable_memory_failsafe();
        engine_.setScriptHost(&scripts_);
        const auto& l = params();
        for (std::size_t i = 0; i < l.size(); ++i) { value_[i].store(l[i].defNorm()); applied_[i] = l[i].defNorm(); engine_.setNormalized(i, l[i].defNorm()); }
    }

    // ---- FUnknown (every interface answers for the same object)
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        void* r = nullptr;
        if (iidEqual(iid, FUnknown::iid.data) || iidEqual(iid, IPluginBase::iid.data) || iidEqual(iid, IComponent::iid.data)) r = static_cast<IComponent*>(this);
        else if (iidEqual(iid, IAudioProcessor::iid.data)) r = static_cast<IAudioProcessor*>(this);
        else if (iidEqual(iid, IEditController::iid.data)) r = static_cast<IEditController*>(this);
        else if (iidEqual(iid, IProcessContextRequirements::iid.data)) r = static_cast<IProcessContextRequirements*>(this);
        else if (iidEqual(iid, ICinderTest::iid.data)) r = static_cast<ICinderTest*>(this);
        if (!r) { *obj = nullptr; return kNoInterface; }
        addRef();
        *obj = r;
        return kResultOk;
    }
    uint32 PLUGIN_API addRef() override { return ++refs_; }
    uint32 PLUGIN_API release() override { const uint32 r = --refs_; if (r == 0) delete this; return r; }

    // ---- IPluginBase
    tresult PLUGIN_API initialize(FUnknown*) override { return kResultOk; }
    tresult PLUGIN_API terminate() override { engine_.deactivate(); scripts_.shutdown(); handler_ = nullptr; return kResultOk; }

    // ---- IComponent
    tresult PLUGIN_API getControllerClassId(TUID) override { return kNotImplemented; }
    tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
    int32 PLUGIN_API getBusCount(MediaType t, BusDirection) override { return t == kAudio ? 1 : 0; }
    tresult PLUGIN_API getBusInfo(MediaType t, BusDirection dir, int32 index, BusInfo& b) override {
        if (t != kAudio || index != 0) return kInvalidArgument;
        b = BusInfo();
        b.mediaType = kAudio; b.direction = dir; b.channelCount = channels_;
        copyAsciiToString128(b.name, dir == kInput ? "Input" : "Output");
        b.busType = kMain; b.flags = BusInfo::kDefaultActive;
        return kResultOk;
    }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
    tresult PLUGIN_API activateBus(MediaType, BusDirection, int32, TBool) override { return kResultOk; }
    tresult PLUGIN_API setActive(TBool state) override {
        if (state) {
            const auto& l = params();
            for (std::size_t i = 0; i < l.size(); ++i) { applied_[i] = value_[i].load(); engine_.setNormalized(i, applied_[i]); }
            scripts_.setRate(sampleRate_);
            engine_.activate(sampleRate_, channels_);
            for (int sl = 0; sl < kSlots; ++sl) if (scripts_.ready(sl)) scripts_.republish(sl);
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
        d.unknown = unknownChunks_;
        { std::lock_guard<std::mutex> g(uiMutex_); d.presetName = presetName_; }
        for (int sl = 0; sl < kSlots; ++sl) {
            StateData::Script sc; sc.path = scripts_.path(sl); sc.source = scripts_.projectSource(sl);
            d.scripts.push_back(std::move(sc));
        }
        d.haveWindow = true; d.page = std::uint8_t(ui_.page); d.slot = std::uint8_t(ui_.slot); d.bootOff = ui_.bootOff ? 1 : 0;
        const auto bytes = saveState(d);
        int32 written = 0;
        if (s->write(const_cast<std::uint8_t*>(bytes.data()), int32(bytes.size()), &written) != kResultOk || written != int32(bytes.size())) return kInternalError;
        return kResultOk;
    }

    // ---- IAudioProcessor
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* ins, int32 nin, SpeakerArrangement* outs, int32 nout) override {
        if (nin != 1 || nout != 1 || ins[0] != outs[0]) return kResultFalse;
        if (ins[0] == SpeakerArr::kStereo) channels_ = 2;
        else if (ins[0] == SpeakerArr::kMono) channels_ = 1;
        else return kResultFalse;
        return kResultTrue;
    }
    tresult PLUGIN_API getBusArrangement(BusDirection, int32 index, SpeakerArrangement& a) override {
        if (index != 0) return kInvalidArgument;
        a = channels_ == 1 ? SpeakerArr::kMono : SpeakerArr::kStereo;
        return kResultOk;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 s) override { return (s == kSample32 || s == kSample64) ? kResultTrue : kResultFalse; }
    uint32 PLUGIN_API getLatencySamples() override { return uint32(kTotalLatency); }
    tresult PLUGIN_API setupProcessing(ProcessSetup& s) override {
        if (s.sampleRate < 100.0 || s.sampleRate > 1.0e8) return kInvalidArgument;
        const bool was = active_.load();
        sampleRate_ = s.sampleRate;
        maxBlock_ = std::max<int32>(s.maxSamplesPerBlock, 1);
        zeros32_.assign(std::size_t(maxBlock_), 0.0f);
        zeros64_.assign(std::size_t(maxBlock_), 0.0);
        if (was) { setActive(false); setActive(true); }       // a new rate or size outside the host's rules: start clean
        return kResultOk;
    }
    tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }
    uint32 PLUGIN_API getTailSamples() override { return kInfiniteTail; }
    uint32 PLUGIN_API getProcessContextRequirements() override { return 0; }     // an effect that reads no time, tempo or position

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
        info.flags = ParameterInfo::kCanAutomate;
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
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID id, ParamValue v) override {
        const std::size_t i = paramIndex(id);
        return i < params().size() ? params()[i].toPlain(v) : 0.0;
    }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID id, ParamValue p) override {
        const std::size_t i = paramIndex(id);
        return i < params().size() ? params()[i].toNorm(p) : 0.0;
    }
    ParamValue PLUGIN_API getParamNormalized(ParamID id) override {
        const std::size_t i = paramIndex(id);
        return i < params().size() ? value_[i].load(std::memory_order_relaxed) : 0.0;
    }
    tresult PLUGIN_API setParamNormalized(ParamID id, ParamValue v) override {
        const std::size_t i = paramIndex(id);
        if (i >= params().size() || !std::isfinite(v)) return kInvalidArgument;
        const double nv = std::min(std::max(v, 0.0), 1.0);
        // a change the host made (automation, a host's own slider) is marked in the window; an echo of our own edit is not
        if (!editing_[i].load(std::memory_order_relaxed) && std::fabs(value_[i].load(std::memory_order_relaxed) - nv) > 1e-9) stampHost(i);
        value_[i].store(nv, std::memory_order_relaxed);
        return kResultOk;
    }
    tresult PLUGIN_API setComponentHandler(IComponentHandler* h) override { handler_ = h; return kResultOk; }
    IPlugView* PLUGIN_API createView(FIDString name) override {
        if (!name || std::strcmp(name, "editor") != 0) return nullptr;
        auto* v = new shell::ShellView(makeFilterScreen(*this));     // starts with one reference, which is the host's
        v->hold(static_cast<IComponent*>(this));                      // the view keeps the plugin alive: a host may release the plugin first
        return v;
    }

    // ---- ParamPort (the editor's way to edit parameters)
    double get(std::size_t i) override { return i < params().size() ? value_[i].load(std::memory_order_relaxed) : 0.0; }
    void begin(std::size_t i) override { if (i < params().size()) editing_[i].store(true, std::memory_order_relaxed); if (handler_ && i < params().size()) handler_->beginEdit(params()[i].id); }
    void set(std::size_t i, double v) override {
        if (i >= params().size()) return;
        v = std::min(std::max(v, 0.0), 1.0);
        value_[i].store(v, std::memory_order_relaxed);
        if (handler_) handler_->performEdit(params()[i].id, v);
    }
    void end(std::size_t i) override { if (handler_ && i < params().size()) handler_->endEdit(params()[i].id); if (i < params().size()) editing_[i].store(false, std::memory_order_relaxed); }
    double meter() override { return level_.load(std::memory_order_relaxed); }
    double meterIn() override { return inLevel_.load(std::memory_order_relaxed); }
    int movedByHostMs(std::size_t i) override {
        if (i >= 64) return 1 << 30;
        const long long t = hostStamp_[i].load(std::memory_order_relaxed);
        if (t == 0) return 1 << 30;
        return int(std::min<long long>(nowMs() - t, 1 << 29));
    }
    double sampleRate() override { return sampleRate_; }
    bool curve(int slot, CurveData& out) override {
        out = CurveData();
        if (slot < 0 || slot >= kSlots) return false;
        const std::size_t base = paramIndex(slotId(slot, 0));
        double sp[kSlotParamCount];
        for (std::size_t k = 0; k < kSlotParamCount; ++k) sp[k] = params()[base + k].toPlain(value_[base + k].load(std::memory_order_relaxed));
        const int pos = int(std::lround(sp[0]));
        const int q = int(std::lround(params()[paramIndex(kQuality)].toPlain(value_[paramIndex(kQuality)].load(std::memory_order_relaxed))));
        const bool eco = q == kQualityEco || (q == kQualityAuto && sampleRate_ >= 80000.0);
        if (pos >= kFilterHowl && pos <= kFilterSquelch) return probe_.measureBuiltin(pos, sp, eco, sampleRate_, out);
        if (pos == kFilterMyScript) return scripts_.measure(slot, sp, eco, sampleRate_, out);
        return false;
    }
    // A script that has just gone live from a file starts with its own default knob positions (not zero).
    void pollScripts() {
        for (int sl = 0; sl < kSlots; ++sl) {
            if (!scripts_.takeDefaultsDue(sl)) continue;
            for (const auto& p : scripts_.info(sl).params) {
                if (p.knob < 0 || p.knob >= int(kKnobCount)) continue;
                const double lo = p.lo, hi = p.hi, def = std::min(std::max(p.def, lo), hi);
                const double t = (p.units == "Hz" && lo > 0) ? std::log(def / lo) / std::log(hi / lo) : (hi > lo ? (def - lo) / (hi - lo) : 0.0);
                const std::size_t i = paramIndex(slotId(sl, kKnob1 + std::uint32_t(p.knob)));
                if (i >= params().size()) continue;
                begin(i); set(i, std::min(std::max(t, 0.0), 1.0)); end(i);
            }
        }
    }
    ScriptInfo scriptInfo(int slot) override { pollScripts(); return scripts_.info(slot); }
    std::uint64_t scriptStamp(int slot) override { return scripts_.stamp(slot); }
    void scriptAction(ScriptAction a, int slot) override {
        const int pos = int(std::lround(params()[paramIndex(slotId(slot, 0))].toPlain(value_[paramIndex(slotId(slot, 0))].load())));
        const std::string name = pos >= kFilterHowl && pos <= kFilterSquelch && filterInfo(pos) ? std::string(filterInfo(pos)->name) : std::string("script");
        switch (a) {
        case ScriptAction::EditCopy: {
            std::string src = pos == kFilterMyScript ? scripts_.projectSource(slot) : (filterInfo(pos) && filterInfo(pos)->source ? std::string(filterInfo(pos)->source, filterInfo(pos)->source_size) : std::string());
            const std::string p = scripts_.editCopy(slot, folder(), name, src);
            if (!p.empty()) pickScript(slot);
            break;
        }
        case ScriptAction::NewFromTemplate: if (!scripts_.newFromTemplate(slot, folder()).empty()) pickScript(slot); break;
        case ScriptAction::OpenInEditor: scripts_.openInEditor(slot); break;
        case ScriptAction::UseFile: scripts_.useFile(slot); break;
        case ScriptAction::KeepThis: scripts_.keepThis(slot); break;
        }
    }
    // the filter chooser of a slot goes to MY SCRIPT (an edit by the player: host gets begin/perform/end)
    void pickScript(int slot) {
        const std::size_t i = paramIndex(slotId(slot, 0));
        begin(i); set(i, params()[i].toNorm(kFilterMyScript)); end(i);
    }

    // ---- ICinderTest
    tresult PLUGIN_API setFolder(const char* f) override { std::lock_guard<std::mutex> g(uiMutex_); folderOverride_ = f ? f : ""; return kResultOk; }
    tresult PLUGIN_API setLauncherLog(const char* f) override { scripts_.setLauncherLog(f ? f : ""); return kResultOk; }
    tresult PLUGIN_API setPollMs(int32 ms) override { scripts_.setPollMs(ms); return kResultOk; }
    tresult PLUGIN_API attachScript(int32 slot, const char* path) override { scripts_.attach(slot, path ? path : "", "", true); pickScript(slot); return kResultOk; }
    tresult PLUGIN_API doAction(int32 a, int32 slot) override { scriptAction(static_cast<ScriptAction>(a), slot); return kResultOk; }
    tresult PLUGIN_API waitScripts(int32 ms) override { return scripts_.waitIdle(ms) ? kResultOk : kResultFalse; }
    int32 PLUGIN_API scriptState(int32 slot) override { pollScripts(); return int32(scripts_.info(slot).state); }
    int64 PLUGIN_API scriptVersion(int32 slot) override { return int64(scripts_.info(slot).version); }
    int32 PLUGIN_API scriptErrorLine(int32 slot) override { return scripts_.info(slot).errorLine; }
    tresult PLUGIN_API scriptMessage(int32 slot, char* out, int32 cap) override { return copyOut(scripts_.info(slot).message, out, cap); }
    tresult PLUGIN_API scriptPath(int32 slot, char* out, int32 cap) override { return copyOut(scripts_.path(slot), out, cap); }
    double PLUGIN_API scriptCost(int32 slot) override { return scripts_.info(slot).costUnits; }
    double PLUGIN_API scriptLoad(int32 slot) override { return scripts_.info(slot).load; }
    int32 PLUGIN_API scriptLatency(int32 slot) override { return slot >= 0 && slot < kSlots ? engine_.scriptLatency(slot) : 0; }
    int64 PLUGIN_API scriptCompiles() override { return int64(scripts_.counters().compiles); }
    int64 PLUGIN_API scriptRetired() override { return int64(scripts_.counters().retired); }
    int64 PLUGIN_API scriptRejected() override { return int64(scripts_.counters().rejected); }
    int64 PLUGIN_API engineTraps() override { return int64(engine_.trapCount()); }
    tresult PLUGIN_API scriptSource(int32 slot, char* out, int32 cap) override { return copyOut(scripts_.projectSource(slot), out, cap); }
    int32 PLUGIN_API ownScriptWorkerRunning() override { return scripts_.workerRunning() ? 1 : 0; }
    static tresult copyOut(const std::string& s, char* out, int32 cap) {
        if (!out || cap <= 0) return kInvalidArgument;
        const std::size_t n = std::min<std::size_t>(s.size(), std::size_t(cap - 1));
        std::memcpy(out, s.data(), n); out[n] = 0;
        return s.size() > n ? kResultFalse : kResultOk;
    }
    std::string presetName() override { std::lock_guard<std::mutex> g(uiMutex_); return presetName_; }
    void setPresetName(const std::string& n) override { std::lock_guard<std::mutex> g(uiMutex_); presetName_ = n; }
    std::string userFolder() override { return folder(); }
    bool openUserFolder() override { const std::string f = folder(); return !f.empty() && fp::openFolder(f); }
    UiSettings& ui() override { return ui_; }
    double reductionDb() override { return engine_.gainReductionDb(); }
    bool safetyTripped() override { return engine_.safetyTripped(); }
    void safetyReset() override { engine_.safetyReset(); }

    // where the player's presets and scripts live: Documents\Cinderbox on Windows, ~/Music/Cinderbox elsewhere. Nothing is
    // created until something is saved.
    std::string folder() {
        { std::lock_guard<std::mutex> g(uiMutex_); if (!folderOverride_.empty()) return folderOverride_; }
        if (const char* e = std::getenv("CINDERBOX_FOLDER")) if (*e) return e;
#if defined(_WIN32)
        // the Documents folder as the system says (OneDrive may have moved it); HOME and USERPROFILE are not trusted: a programmer's machine sets HOME elsewhere
        const std::string docs = fp::documentsDir();
        return docs.empty() ? std::string() : docs + "\\Cinderbox";
#else
        const char* h = std::getenv("HOME");
        return h && *h ? std::string(h) + "/Music/Cinderbox" : std::string();
#endif
    }
    static long long nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() + 1; }
    void stampHost(std::size_t i) { if (i < 64) hostStamp_[i].store(nowMs(), std::memory_order_relaxed); }

private:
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
        unknownChunks_ = d.unknown;
        { std::lock_guard<std::mutex> g(uiMutex_); presetName_ = d.presetName; }
        for (int sl = 0; sl < kSlots && sl < int(d.scripts.size()); ++sl)
            if (!d.scripts[std::size_t(sl)].path.empty() || !d.scripts[std::size_t(sl)].source.empty())
                scripts_.attach(sl, d.scripts[std::size_t(sl)].path, d.scripts[std::size_t(sl)].source);
        if (d.haveWindow) { ui_.page = d.page; ui_.slot = d.slot; ui_.bootOff = d.bootOff != 0; }
        return kResultOk;
    }

    std::atomic<uint32> refs_ {1};
    IComponentHandler* handler_ {nullptr};
    Engine engine_;
    std::atomic<bool> active_ {false};
    std::atomic<double> value_[64];
    double applied_[64] {};
    std::vector<std::uint8_t> unknownChunks_;
    std::atomic<double> level_ {0.0};
    std::atomic<double> inLevel_ {0.0};
    std::atomic<long long> hostStamp_[64] {};
    std::atomic<bool> editing_[64] {};
    CurveProbe probe_;
    std::mutex uiMutex_;
    std::string presetName_, folderOverride_;
    ScriptHost scripts_;
    UiSettings ui_;
    double sampleRate_ {48000.0};
    int32 maxBlock_ {4096};
    int channels_ {2};
    std::vector<float> zeros32_;
    std::vector<double> zeros64_;
    struct Pt { int offset; double v; };
    struct Auto { std::size_t idx; int n; Pt pts[kMaxPoints]; };
    Auto auto_[64];
};

// Apply what the host sent for this block, then run the engine in pieces: one piece when nothing moves, otherwise
// 32-sample segments with every automated parameter on its straight line between the host's points.
tresult Plugin::process(ProcessData& d) {
    // the control thread's values (a drag in our own window, a state load) reach the engine first
    const auto& l = params();
    for (std::size_t i = 0; i < l.size(); ++i) {
        const double v = value_[i].load(std::memory_order_relaxed);
        if (v != applied_[i]) { applied_[i] = v; engine_.setNormalized(i, v); }
    }
    int nAuto = 0;
    if (d.inputParameterChanges) {
        const int32 count = d.inputParameterChanges->getParameterCount();
        for (int32 q = 0; q < count && nAuto < 64; ++q) {
            IParamValueQueue* queue = d.inputParameterChanges->getParameterData(q);
            if (!queue) continue;
            const std::size_t idx = paramIndex(queue->getParameterId());
            if (idx >= l.size()) continue;
            const int32 pc = queue->getPointCount();
            if (pc <= 0) continue;
            Auto& a = auto_[nAuto];
            a.idx = idx; a.n = 0;
            for (int32 k = 0; k < pc; ++k) {
                int32 off = 0; double v = 0;
                if (queue->getPoint(k, off, v) != kResultOk || !std::isfinite(v)) continue;
                v = std::min(std::max(v, 0.0), 1.0);
                if (a.n == kMaxPoints) a.pts[kMaxPoints - 1] = {off, v};      // too many: keep the last one
                else a.pts[a.n++] = {off, v};
            }
            if (a.n > 0) ++nAuto;
        }
    }
    const int frames = d.numSamples;
    const int nch = channels_;
    if (frames <= 0 || d.numOutputs < 1 || !d.outputs) {
        for (int k = 0; k < nAuto; ++k) { const Auto& a = auto_[k]; value_[a.idx].store(a.pts[a.n - 1].v); applied_[a.idx] = a.pts[a.n - 1].v; engine_.setNormalized(a.idx, a.pts[a.n - 1].v); }
        return kResultOk;
    }
    AudioBusBuffers noInput {};       // a host with no input bus at all: the same as an input of silence
    AudioBusBuffers& bi = (d.numInputs >= 1 && d.inputs) ? d.inputs[0] : noInput;
    AudioBusBuffers& bo = d.outputs[0];
    const bool f64 = d.symbolicSampleSize == kSample64;
    // A host may hand over an input bus with fewer channels than the output, or with no buffers at all: a missing input is silence.
    // The output bus must be whole, or nothing can be written.
    auto busOk = [&](const AudioBusBuffers& b, int want) {
        if (b.numChannels < want || !b.channelBuffers32) return false;
        for (int c = 0; c < want; ++c) if (f64 ? !b.channelBuffers64[c] : !b.channelBuffers32[c]) return false;
        return true;
    };
    const bool outOk = busOk(bo, nch);
    if (!active_.load(std::memory_order_acquire) || !outOk) {
        // not set up: the sound passes through unchanged rather than garbage
        if (bo.channelBuffers32)
            for (int c = 0; c < bo.numChannels; ++c) {
                const bool haveOut = f64 ? bo.channelBuffers64[c] != nullptr : bo.channelBuffers32[c] != nullptr;
                if (!haveOut) continue;
                const bool haveIn = bi.channelBuffers32 && c < bi.numChannels && (f64 ? bi.channelBuffers64[c] != nullptr : bi.channelBuffers32[c] != nullptr);
                if (f64) { if (haveIn) std::memcpy(bo.channelBuffers64[c], bi.channelBuffers64[c], sizeof(double) * std::size_t(frames)); else std::memset(bo.channelBuffers64[c], 0, sizeof(double) * std::size_t(frames)); }
                else { if (haveIn) std::memcpy(bo.channelBuffers32[c], bi.channelBuffers32[c], sizeof(float) * std::size_t(frames)); else std::memset(bo.channelBuffers32[c], 0, sizeof(float) * std::size_t(frames)); }
            }
        return kResultOk;
    }
    // input flagged silent may hold anything: read zeros instead
    const bool inOk = busOk(bi, nch);
    const bool silentIn = !inOk || (bi.silenceFlags & ((1ull << nch) - 1)) == ((1ull << nch) - 1);

    auto runSpan = [&](int start, int count) -> bool {
        bool allZero = true;
        if (f64) {
            const double* ip[2]; double* op[2];
            for (int c = 0; c < nch; ++c) { ip[c] = inOk ? bi.channelBuffers64[c] + start : nullptr; op[c] = bo.channelBuffers64[c] + start; }
            for (int done = 0; done < count;) {
                const int n = std::min(count - done, int(maxBlock_));
                const double* in2[2]; double* out2[2];
                for (int c = 0; c < nch; ++c) { in2[c] = silentIn ? zeros64_.data() : ip[c] + done; out2[c] = op[c] + done; }
                allZero = engine_.process(in2, out2, n) && allZero;
                done += n;
            }
        } else {
            const float* ip[2]; float* op[2];
            for (int c = 0; c < nch; ++c) { ip[c] = inOk ? bi.channelBuffers32[c] + start : nullptr; op[c] = bo.channelBuffers32[c] + start; }
            for (int done = 0; done < count;) {
                const int n = std::min(count - done, int(maxBlock_));
                const float* in2[2]; float* out2[2];
                for (int c = 0; c < nch; ++c) { in2[c] = silentIn ? zeros32_.data() : ip[c] + done; out2[c] = op[c] + done; }
                allZero = engine_.process(in2, out2, n) && allZero;
                done += n;
            }
        }
        return allZero;
    };

    bool allZero = true;
    if (nAuto == 0) {
        allZero = runSpan(0, frames);
    } else {
        for (int s = 0; s < frames; s += kSegment) {
            const int e = std::min(frames, s + kSegment);
            for (int k = 0; k < nAuto; ++k) {
                const Auto& a = auto_[k];
                double v = a.pts[a.n - 1].v;
                if (s <= a.pts[0].offset) v = a.pts[0].v;
                else for (int j = 0; j + 1 < a.n; ++j)
                    if (s >= a.pts[j].offset && s < a.pts[j + 1].offset) {
                        const double span = double(a.pts[j + 1].offset - a.pts[j].offset);
                        v = a.pts[j].v + (a.pts[j + 1].v - a.pts[j].v) * (double(s - a.pts[j].offset) / (span > 0 ? span : 1.0));
                        break;
                    }
                if (v != applied_[a.idx]) { applied_[a.idx] = v; engine_.setNormalized(a.idx, v); if (!editing_[a.idx].load(std::memory_order_relaxed)) stampHost(a.idx); }
            }
            allZero = runSpan(s, e - s) && allZero;
        }
        for (int k = 0; k < nAuto; ++k) value_[auto_[k].idx].store(applied_[auto_[k].idx], std::memory_order_relaxed);   // for the window and the state
    }
    bo.silenceFlags = allZero ? ((1ull << nch) - 1) : 0;       // flagged silent only when it really is
    // a level for the flame
    {
        double pk = 0;
        const int n = std::min(frames, 256);
        for (int c = 0; c < nch; ++c)
            for (int i = 0; i < n; ++i) pk = std::max(pk, std::fabs(f64 ? bo.channelBuffers64[c][frames - 1 - i] : double(bo.channelBuffers32[c][frames - 1 - i])));
        level_.store(std::max(pk, level_.load(std::memory_order_relaxed) * 0.93), std::memory_order_relaxed);
        double pi2 = 0;
        for (int c = 0; c < nch && inOk; ++c)
            for (int i = 0; i < n; ++i) pi2 = std::max(pi2, std::fabs(f64 ? bi.channelBuffers64[c][frames - 1 - i] : double(bi.channelBuffers32[c][frames - 1 - i])));
        inLevel_.store(std::max(pi2, inLevel_.load(std::memory_order_relaxed) * 0.93), std::memory_order_relaxed);
    }
    return kResultOk;
}

} // namespace fp

// ---- the factory ----------------------------------------------------------------------------------------------

namespace {
void copyTrunc(char* dst, std::size_t cap, const char* src) {
    std::memset(dst, 0, cap);
    const std::size_t n = std::min(std::strlen(src), cap - 1);
    std::memcpy(dst, src, n);
}
FUnknown* createPlugin(void*) { return static_cast<IComponent*>(new fp::Plugin); }
}

// The engine's memory failsafe aborts the whole process when it has grown by 2 GiB. In a music program that is an ordinary
// sample library, so it is turned off for good before any of our code can run: at module load, at the factory and in the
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
    std::memcpy(c.cid, fp::kClassId.toTUID(), 16);
    c.cardinality = PClassInfo::kManyInstances;
    copyTrunc(c.category, sizeof c.category, kVstAudioEffectClass);
    copyTrunc(c.name, sizeof c.name, "Cinderbox");
    c.classFlags = 0;
    copyTrunc(c.subCategories, sizeof c.subCategories, "Fx|Filter");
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
