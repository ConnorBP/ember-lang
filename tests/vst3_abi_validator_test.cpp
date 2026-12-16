// vst3_abi_validator_test.cpp — Dynamic-loader VST3 COM ABI validation suite.
//
// Dynamically loads the built .vst3 shared library via dlopen (Linux/macOS) or
// LoadLibraryA (Windows) and exercises the full Steinberg VST3 COM ABI surface:
//   - ModuleEntry / InitDll / bundleEntry + GetPluginFactory
//   - IPluginFactory / IPluginFactory2 metadata + createInstance
//   - IComponent / IAudioProcessor / IEditController queryInterface & lifecycle
//   - Bus arrangements, activateBus, setupProcessing, canProcessSampleSize (f32/f64)
//   - f32 & f64 audio processing, sample-accurate IParameterChanges automation
//   - MIDI IEventList processing (synth_vst.ember)
//   - Multi-node AudioPipeline loading (channel_strip.audiopipe)
//   - State round-trip (kStateVersion = 2 + backward-compatible v1 stream)
//   - NaN/Inf/runaway-gain sanitization and JIT trap bypass safety
#include "vst3_abi.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

using namespace Steinberg;
using namespace Steinberg::Vst;

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* what) {
    if (cond) {
        std::printf("[PASS] %s\n", what);
        ++g_pass;
    } else {
        std::fprintf(stderr, "[FAIL] %s\n", what);
        ++g_fail;
    }
}

void setEnvVar(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value ? value : "");
#else
    if (value && *value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

struct DynLib {
#if defined(_WIN32)
    HMODULE handle {nullptr};
    bool open(const std::string& path) {
        handle = LoadLibraryA(path.c_str());
        return handle != nullptr;
    }
    void* sym(const char* name) const {
        return handle ? reinterpret_cast<void*>(GetProcAddress(handle, name)) : nullptr;
    }
    void close() {
        if (handle) { FreeLibrary(handle); handle = nullptr; }
    }
#else
    void* handle {nullptr};
    bool open(const std::string& path) {
        handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!handle) std::fprintf(stderr, "dlopen(%s) failed: %s\n", path.c_str(), dlerror());
        return handle != nullptr;
    }
    void* sym(const char* name) const {
        return handle ? dlsym(handle, name) : nullptr;
    }
    void close() {
        if (handle) { dlclose(handle); handle = nullptr; }
    }
#endif
    ~DynLib() { close(); }
};

using GetPluginFactoryFn = IPluginFactory* (PLUGIN_API*)();
#if defined(_WIN32)
using ModuleEntryFn = bool (*)();
using ModuleExitFn = bool (*)();
#else
using ModuleEntryFn = bool (*)(void*);
using ModuleExitFn = bool (*)();
#endif

struct PluginSession {
    IComponent* comp {nullptr};
    IAudioProcessor* proc {nullptr};
    IEditController* ctrl {nullptr};
    HostApplication host;

    bool create(IPluginFactory* factory, const TUID cid) {
        if (factory->createInstance(cid, IComponent::iid.toTUID(),
                                    reinterpret_cast<void**>(&comp)) != kResultOk || !comp)
            return false;
        if (comp->queryInterface(IAudioProcessor::iid.toTUID(),
                                 reinterpret_cast<void**>(&proc)) != kResultOk || !proc)
            return false;
        if (comp->queryInterface(IEditController::iid.toTUID(),
                                 reinterpret_cast<void**>(&ctrl)) != kResultOk || !ctrl)
            return false;
        if (comp->initialize(&host) != kResultOk) return false;
        return true;
    }

    ~PluginSession() {
        if (comp) {
            if (proc) proc->setProcessing(0);
            comp->setActive(0);
            comp->terminate();
        }
        if (ctrl) ctrl->release();
        if (proc) proc->release();
        if (comp) comp->release();
    }
};

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: vst3_abi_validator_test <plugin_module_path> <vst3_wrapper_dir>\n");
        return 2;
    }
    const std::string modulePath = argv[1];
    const std::filesystem::path vstDir = argv[2];
    setEnvVar("EMBER_VST3_QUIET_RELOAD", "1");

    DynLib lib;
    check(lib.open(modulePath), "dlopen/LoadLibrary built .vst3 module");
    if (!lib.handle) return 1;

    // Platform module entry/exit symbols
#if defined(_WIN32)
    auto entryFn = reinterpret_cast<ModuleEntryFn>(lib.sym("InitDll"));
    auto exitFn = reinterpret_cast<ModuleExitFn>(lib.sym("ExitDll"));
    check(entryFn && entryFn(), "InitDll()");
#elif defined(__APPLE__)
    auto entryFn = reinterpret_cast<ModuleEntryFn>(lib.sym("bundleEntry"));
    auto exitFn = reinterpret_cast<ModuleExitFn>(lib.sym("bundleExit"));
    check(entryFn && entryFn(nullptr), "bundleEntry()");
#else
    auto entryFn = reinterpret_cast<ModuleEntryFn>(lib.sym("ModuleEntry"));
    auto exitFn = reinterpret_cast<ModuleExitFn>(lib.sym("ModuleExit"));
    check(entryFn && entryFn(nullptr), "ModuleEntry()");
#endif

    auto getFactory = reinterpret_cast<GetPluginFactoryFn>(lib.sym("GetPluginFactory"));
    check(getFactory != nullptr, "resolve GetPluginFactory symbol");
    if (!getFactory) return 1;

    IPluginFactory* factory = getFactory();
    check(factory != nullptr, "GetPluginFactory() non-null");
    if (!factory) return 1;

    PFactoryInfo fInfo {};
    check(factory->getFactoryInfo(&fInfo) == kResultOk && std::strcmp(fInfo.vendor, "Ember") == 0,
          "IPluginFactory::getFactoryInfo");
    check(factory->countClasses() >= 1, "IPluginFactory::countClasses >= 1");

    PClassInfo cInfo {};
    check(factory->getClassInfo(0, &cInfo) == kResultOk &&
              std::strcmp(cInfo.category, kVstAudioEffectClass) == 0,
          "IPluginFactory::getClassInfo");

    IPluginFactory2* factory2 = nullptr;
    check(factory->queryInterface(IPluginFactory2::iid.toTUID(),
                                  reinterpret_cast<void**>(&factory2)) == kResultOk && factory2,
          "queryInterface(IPluginFactory2)");
    if (factory2) {
        PClassInfo2 cInfo2 {};
        check(factory2->getClassInfo2(0, &cInfo2) == kResultOk &&
                  std::strcmp(cInfo2.vendor, "Ember") == 0,
              "IPluginFactory2::getClassInfo2");
        factory2->release();
    }

    // ---- Test 1: gain_vst.ember (bus config, f32 + f64, automation, v2 & v1 state) ----
    setEnvVar("EMBER_VST3_SCRIPT", (vstDir / "gain_vst.ember").string().c_str());
    {
        PluginSession s;
        check(s.create(factory, cInfo.cid), "instantiate & initialize gain_vst.ember");
        check(s.comp->getBusCount(kAudio, kInput) == 1 &&
                  s.comp->getBusCount(kAudio, kOutput) == 1 &&
                  s.comp->getBusCount(kEvent, kInput) == 1,
              "bus counts (audio in/out + event in)");

        BusInfo busInfo {};
        check(s.comp->getBusInfo(kAudio, kOutput, 0, busInfo) == kResultOk &&
                  busInfo.channelCount == 2,
              "getBusInfo stereo audio output");

        SpeakerArrangement stereo = SpeakerArr::kStereo;
        SpeakerArrangement mono = SpeakerArr::kMono;
        check(s.proc->setBusArrangements(&stereo, 1, &stereo, 1) == kResultOk,
              "setBusArrangements stereo accepted");
        check(s.proc->setBusArrangements(&mono, 1, &stereo, 1) == kResultFalse,
              "setBusArrangements mismatched rejected");
        check(s.comp->activateBus(kAudio, kInput, 0, 1) == kResultOk &&
                  s.comp->activateBus(kAudio, kOutput, 0, 1) == kResultOk,
              "activateBus");

        check(s.proc->canProcessSampleSize(kSample32) == kResultTrue, "canProcessSampleSize(f32)");
        check(s.proc->canProcessSampleSize(kSample64) == kResultTrue, "canProcessSampleSize(f64)");

        ProcessSetup setup {};
        setup.processMode = kRealtime;
        setup.symbolicSampleSize = kSample32;
        setup.maxSamplesPerBlock = 256;
        setup.sampleRate = 48000.0;
        check(s.proc->setupProcessing(setup) == kResultOk, "setupProcessing");
        check(s.comp->setActive(1) == kResultOk, "setActive(true)");
        check(s.proc->setProcessing(1) == kResultOk, "setProcessing(true)");

        // f32 with sample-accurate automation (gain 0.5 at frame 0, 1.5 at frame 32)
        std::vector<float> inL(64, 0.5f), inR(64, -0.5f), outL(64, 0.0f), outR(64, 0.0f);
        float* inPtrs[2] = {inL.data(), inR.data()};
        float* outPtrs[2] = {outL.data(), outR.data()};
        AudioBusBuffers inBus {}, outBus {};
        inBus.numChannels = 2; inBus.channelBuffers32 = inPtrs;
        outBus.numChannels = 2; outBus.channelBuffers32 = outPtrs;

        ParameterChanges changes(2);
        int32 qi = 0, pi = 0;
        auto* q = changes.addParameterData(0, qi);
        q->addPoint(0, 0.25, pi);   // normalized 0.25 * 2.0 = 0.5 gain
        q->addPoint(32, 0.75, pi);  // normalized 0.75 * 2.0 = 1.5 gain

        ProcessData data {};
        data.symbolicSampleSize = kSample32;
        data.numSamples = 64;
        data.numInputs = 1; data.inputs = &inBus;
        data.numOutputs = 1; data.outputs = &outBus;
        data.inputParameterChanges = &changes;
        check(s.proc->process(data) == kResultOk &&
                  std::fabs(outL[0] - 0.25f) < 1e-6f &&
                  std::fabs(outL[31] - 0.25f) < 1e-6f &&
                  std::fabs(outL[32] - 0.75f) < 1e-6f &&
                  std::fabs(outR[63] + 0.75f) < 1e-6f,
              "f32 processing + sample-accurate automation");

        // f64 processing (gain persists at 1.5 from last automation point)
        std::vector<double> inL64(32, 0.4), inR64(32, -0.4), outL64(32, 0.0), outR64(32, 0.0);
        double* inPtrs64[2] = {inL64.data(), inR64.data()};
        double* outPtrs64[2] = {outL64.data(), outR64.data()};
        AudioBusBuffers inBus64 {}, outBus64 {};
        inBus64.numChannels = 2; inBus64.channelBuffers64 = inPtrs64;
        outBus64.numChannels = 2; outBus64.channelBuffers64 = outPtrs64;
        ProcessData data64 {};
        data64.symbolicSampleSize = kSample64;
        data64.numSamples = 32;
        data64.numInputs = 1; data64.inputs = &inBus64;
        data64.numOutputs = 1; data64.outputs = &outBus64;
        check(s.proc->process(data64) == kResultOk &&
                  std::fabs(outL64[0] - 0.6) < 1e-12 &&
                  std::fabs(outR64[31] + 0.6) < 1e-12,
              "f64 processing");

        // v2 state round-trip
        auto* stream = new MemoryStream();
        check(s.comp->getState(stream) == kResultOk && stream->data().size() >= 16,
              "getState(v2)");
        stream->rewind();
        check(s.comp->setState(stream) == kResultOk &&
                  std::fabs(s.ctrl->getParamNormalized(0) - 0.75) < 1e-5,
              "setState(v2) restores gain parameter");
        stream->release();

        // v1 backward-compatibility state load
        auto* v1 = new MemoryStream();
        IBStreamer w1(v1, kLittleEndian);
        w1.writeInt32u(0x36564245u);
        w1.writeInt32(1);
        w1.writeFloat(0.5f);
        w1.writeInt64(0);
        v1->rewind();
        check(s.comp->setState(v1) == kResultOk &&
                  std::fabs(s.ctrl->getParamNormalized(0) - 0.25) < 1e-5,
              "setState(v1 backward compatibility)");
        v1->release();
    }

    // ---- Test 2: filter_vst.ember (2 params + real z1/z2 state round-trip) ----
    setEnvVar("EMBER_VST3_SCRIPT", (vstDir / "filter_vst.ember").string().c_str());
    {
        PluginSession s1, s2;
        const bool bothOk = s1.create(factory, cInfo.cid) && s2.create(factory, cInfo.cid);
        check(bothOk, "instantiate two filter_vst.ember instances");
        if (bothOk) {
        check(s1.ctrl->getParameterCount() == 2, "filter_vst IEditController param count == 2");

        ProcessSetup setup {};
        setup.symbolicSampleSize = kSample32;
        setup.maxSamplesPerBlock = 64;
        setup.sampleRate = 48000.0;
        s1.proc->setupProcessing(setup); s1.comp->setActive(1); s1.proc->setProcessing(1);
        s2.proc->setupProcessing(setup); s2.comp->setActive(1); s2.proc->setProcessing(1);

        // Warm up s1 with an impulse so z1/z2 are non-zero.
        std::vector<float> inL(64, 0.0f), inR(64, 0.0f), out1L(64), out1R(64), out2L(64), out2R(64);
        inL[0] = 1.0f; inR[0] = -1.0f;
        float* inP[2] = {inL.data(), inR.data()};
        float* o1P[2] = {out1L.data(), out1R.data()};
        float* o2P[2] = {out2L.data(), out2R.data()};
        AudioBusBuffers inB {}, o1B {}, o2B {};
        inB.numChannels = 2; inB.channelBuffers32 = inP;
        o1B.numChannels = 2; o1B.channelBuffers32 = o1P;
        o2B.numChannels = 2; o2B.channelBuffers32 = o2P;
        ProcessData d1 {};
        d1.symbolicSampleSize = kSample32; d1.numSamples = 64;
        d1.numInputs = 1; d1.inputs = &inB; d1.numOutputs = 1; d1.outputs = &o1B;
        s1.proc->process(d1);

        // Save s1 state -> restore into s2 -> process zero input on both -> outputs must match!
        auto* st = new MemoryStream();
        check(s1.comp->getState(st) == kResultOk, "filter_vst getState");
        st->rewind();
        check(s2.comp->setState(st) == kResultOk, "filter_vst setState into fresh instance");
        st->release();

        std::fill(inL.begin(), inL.end(), 0.0f);
        std::fill(inR.begin(), inR.end(), 0.0f);
        ProcessData d2 = d1; d2.outputs = &o2B;
        s1.proc->process(d1);
        s2.proc->process(d2);
        float maxDiff = 0.0f;
        for (size_t i = 0; i < 64; ++i)
            maxDiff = std::max(maxDiff, std::fabs(out1L[i] - out2L[i]));
        check(maxDiff < 1e-6f && std::fabs(out1L[0]) > 1e-6f,
              "filter_vst state round-trip preserves biquad ring-out");
        }
    }

    // ---- Test 3: synth_vst.ember (MIDI NoteOn/NoteOff + tail reporting) ----
    setEnvVar("EMBER_VST3_SCRIPT", (vstDir / "synth_vst.ember").string().c_str());
    {
        PluginSession s;
        check(s.create(factory, cInfo.cid), "instantiate synth_vst.ember");
        check(s.proc->getTailSamples() == 12000, "synth_vst getTailSamples() == 12000");

        ProcessSetup setup {};
        setup.symbolicSampleSize = kSample32;
        setup.maxSamplesPerBlock = 256;
        setup.sampleRate = 48000.0;
        s.proc->setupProcessing(setup); s.comp->setActive(1); s.proc->setProcessing(1);

        std::vector<float> outL(256, 0.0f), outR(256, 0.0f);
        float* outP[2] = {outL.data(), outR.data()};
        AudioBusBuffers outB {};
        outB.numChannels = 2; outB.channelBuffers32 = outP;

        EventList evs(4);
        Event noteOn {};
        noteOn.type = Event::kNoteOnEvent;
        noteOn.sampleOffset = 0;
        noteOn.noteOn.channel = 0;
        noteOn.noteOn.pitch = 69;
        noteOn.noteOn.velocity = 1.0f;
        evs.addEvent(noteOn);

        ProcessData d {};
        d.symbolicSampleSize = kSample32;
        d.numSamples = 256;
        d.numInputs = 0;
        d.numOutputs = 1; d.outputs = &outB;
        d.inputEvents = &evs;
        check(s.proc->process(d) == kResultOk, "synth_vst process with MIDI NoteOn");
        float peak = 0.0f;
        for (float v : outL) peak = std::max(peak, std::fabs(v));
        check(peak > 0.05f, "synth_vst MIDI NoteOn produces audible output");
    }

    // ---- Test 4: channel_strip.audiopipe loaded directly in .vst3 ----
    setEnvVar("EMBER_VST3_SCRIPT", (vstDir / "channel_strip.audiopipe").string().c_str());
    {
        PluginSession s;
        check(s.create(factory, cInfo.cid), "instantiate channel_strip.audiopipe inside .vst3");
        check(s.ctrl->getParameterCount() == 6, "channel_strip.audiopipe exposes 6 parameters");
        ProcessSetup setup {};
        setup.symbolicSampleSize = kSample32;
        setup.maxSamplesPerBlock = 128;
        setup.sampleRate = 48000.0;
        s.proc->setupProcessing(setup); s.comp->setActive(1); s.proc->setProcessing(1);

        std::vector<float> inL(128, 0.5f), inR(128, -0.5f), outL(128, 0.0f), outR(128, 0.0f);
        float* inP[2] = {inL.data(), inR.data()};
        float* outP[2] = {outL.data(), outR.data()};
        AudioBusBuffers inB {}, outB {};
        inB.numChannels = 2; inB.channelBuffers32 = inP;
        outB.numChannels = 2; outB.channelBuffers32 = outP;
        ProcessData d {};
        d.symbolicSampleSize = kSample32; d.numSamples = 128;
        d.numInputs = 1; d.inputs = &inB; d.numOutputs = 1; d.outputs = &outB;
        check(s.proc->process(d) == kResultOk && std::isfinite(outL[127]) &&
                  std::fabs(outL[127]) > 0.01f,
              "channel_strip.audiopipe processes stereo audio cleanly");
    }

    // ---- Test 5: NaN/Inf/runaway-gain sanitization + JIT trap bypass ----
    {
        const auto badScript = std::filesystem::temp_directory_path() / "ember_vst3_abi_safety.ember";
        {
            std::ofstream f(badScript, std::ios::binary);
            f << "@realtime\n"
                 "fn process_f32(ctx: i64, frames: i64) -> void {\n"
                 "    let g: f32 = audio_get_parameter(ctx, 0);\n"
                 "    if (g > 1.5) {\n"
                 "        let z: i64 = 0;\n"
                 "        let boom: i64 = 1 / z;\n" // deterministic divide-by-zero trap
                 "        if (boom == 0) { return; }\n"
                 "    }\n"
                 "    let mut i: i64 = 0;\n"
                 "    while (i < frames) {\n"
                 "        let x: f32 = audio_load_sample(ctx, 0, i);\n"
                 "        audio_store_sample(ctx, 0, i, x * 1000.0);\n" // runaway gain
                 "        audio_store_sample(ctx, 1, i, 0.0f / 0.0f);\n"  // NaN
                 "        i = i + 1;\n"
                 "    }\n"
                 "}\n";
        }
        setEnvVar("EMBER_VST3_SCRIPT", badScript.string().c_str());
        {
            PluginSession s;
            check(s.create(factory, cInfo.cid), "instantiate safety-test script");
            ProcessSetup setup {};
            setup.symbolicSampleSize = kSample32;
            setup.maxSamplesPerBlock = 32;
            setup.sampleRate = 48000.0;
            s.proc->setupProcessing(setup); s.comp->setActive(1); s.proc->setProcessing(1);

            std::vector<float> inL(32, 0.25f), inR(32, 0.5f), outL(32, 0.0f), outR(32, 0.0f);
            float* inP[2] = {inL.data(), inR.data()};
            float* outP[2] = {outL.data(), outR.data()};
            AudioBusBuffers inB {}, outB {};
            inB.numChannels = 2; inB.channelBuffers32 = inP;
            outB.numChannels = 2; outB.channelBuffers32 = outP;
            ProcessData d {};
            d.symbolicSampleSize = kSample32; d.numSamples = 32;
            d.numInputs = 1; d.inputs = &inB; d.numOutputs = 1; d.outputs = &outB;

            // Normal gain = 1.0 -> triggers runaway clamp (+16.0) on L and NaN->0.0 on R
            check(s.proc->process(d) == kResultOk &&
                      outL[0] == 16.0f && outR[0] == 0.0f,
                  "NaN sanitized to 0.0 and runaway gain clamped to +/-16.0");

            // Gain = 2.0 (normalized 1.0) -> triggers divide-by-zero JIT trap -> bypasses input!
            ParameterChanges trapChanges(1);
            int32 qi = 0, pi = 0;
            auto* q = trapChanges.addParameterData(0, qi);
            q->addPoint(0, 1.0, pi);
            ProcessData flush = d; flush.numSamples = 0; flush.inputParameterChanges = &trapChanges;
            s.proc->process(flush);
            check(s.proc->process(d) == kResultOk &&
                      outL[0] == 0.25f && outR[0] == 0.5f,
                  "JIT trap safely recovered via EMBER_SETJMP -> clean bypass");
        }
        std::error_code ec;
        std::filesystem::remove(badScript, ec);
    }

    // ---- Test 6: compressor_vst.ember (Sidechain aux bus f32+f64, factory presets, state v3) ----
    setEnvVar("EMBER_VST3_SCRIPT", (vstDir / "compressor_vst.ember").string().c_str());
    setEnvVar("EMBER_VST3_PRESET", "Sidechain Pump");
    {
        PluginSession s;
        check(s.create(factory, cInfo.cid), "instantiate compressor_vst.ember with Sidechain Pump preset");
        check(s.comp->getBusCount(kAudio, kInput) == 2 &&
                  s.comp->getBusCount(kAudio, kOutput) == 1,
              "compressor_vst exposes 2 audio input buses (main + sidechain)");
        BusInfo scInfo {};
        check(s.comp->getBusInfo(kAudio, kInput, 1, scInfo) == kResultOk &&
                  scInfo.busType == kAux && scInfo.channelCount == 2 &&
                  (scInfo.flags & BusInfo::kDefaultActive) == 0,
              "bus 1 is auxiliary stereo Sidechain In (default inactive)");
        check(s.ctrl->getParameterCount() == 3, "compressor_vst exposes 3 parameters");
        // Verify "Sidechain Pump" preset (-32 dB, 14:1, 1.0 mix) was applied:
        // normalized Threshold = (-32 - (-60)) / 60 = 28/60 ~= 0.46667
        check(std::fabs(s.ctrl->getParamNormalized(0) - (28.0 / 60.0)) < 1e-4 &&
                  std::fabs(s.ctrl->getParamNormalized(2) - 1.0) < 1e-4,
              "Sidechain Pump factory preset applied to parameters");

        SpeakerArrangement stereo2[2] = {SpeakerArr::kStereo, SpeakerArr::kStereo};
        SpeakerArrangement stereoOut = SpeakerArr::kStereo;
        check(s.proc->setBusArrangements(stereo2, 2, &stereoOut, 1) == kResultOk,
              "setBusArrangements accepts stereo main + stereo sidechain");
        check(s.comp->activateBus(kAudio, kInput, 0, 1) == kResultOk &&
                  s.comp->activateBus(kAudio, kInput, 1, 1) == kResultOk &&
                  s.comp->activateBus(kAudio, kOutput, 0, 1) == kResultOk,
              "activateBus enables sidechain input bus");
        check(s.proc->canProcessSampleSize(kSample64) == kResultTrue,
              "compressor_vst supports f64 processing");

        ProcessSetup setup {};
        setup.symbolicSampleSize = kSample32;
        setup.maxSamplesPerBlock = 256;
        setup.sampleRate = 48000.0;
        s.proc->setupProcessing(setup);
        s.comp->setActive(1);
        s.proc->setProcessing(1);

        // Silent sidechain key -> quiet main signal passes nearly unattenuated.
        std::vector<float> inL(256, 0.25f), inR(256, 0.25f);
        std::vector<float> scQuietL(256, 0.0f), scQuietR(256, 0.0f);
        std::vector<float> outQuietL(256, 0.0f), outQuietR(256, 0.0f);
        float* inP[2] = {inL.data(), inR.data()};
        float* scQP[2] = {scQuietL.data(), scQuietR.data()};
        float* outQP[2] = {outQuietL.data(), outQuietR.data()};
        AudioBusBuffers inBuses[2] {}, outBus {};
        inBuses[0].numChannels = 2; inBuses[0].channelBuffers32 = inP;
        inBuses[1].numChannels = 2; inBuses[1].channelBuffers32 = scQP;
        outBus.numChannels = 2; outBus.channelBuffers32 = outQP;
        ProcessData d {};
        d.symbolicSampleSize = kSample32;
        d.numSamples = 256;
        d.numInputs = 2; d.inputs = inBuses;
        d.numOutputs = 1; d.outputs = &outBus;
        check(s.proc->process(d) == kResultOk && std::fabs(outQuietL[255] - 0.25f) < 1e-4f,
              "f32 silent sidechain leaves main signal unattenuated");

        // Loud sidechain key (0 dBFS) -> ducks main signal strongly.
        std::vector<float> scLoudL(256, 1.0f), scLoudR(256, 1.0f);
        std::vector<float> outDuckL(256, 0.0f), outDuckR(256, 0.0f);
        float* scLP[2] = {scLoudL.data(), scLoudR.data()};
        float* outDP[2] = {outDuckL.data(), outDuckR.data()};
        inBuses[1].channelBuffers32 = scLP;
        outBus.channelBuffers32 = outDP;
        for (int b = 0; b < 4; ++b) s.proc->process(d);
        check(outDuckL[255] > 0.0f && outDuckL[255] < 0.08f,
              "f32 loud sidechain key ducks main signal cleanly");

        // f64 sidechain key ducking.
        std::vector<double> inL64(256, 0.25), inR64(256, 0.25);
        std::vector<double> scL64(256, 1.0), scR64(256, 1.0);
        std::vector<double> outL64(256, 0.0), outR64(256, 0.0);
        double* inP64[2] = {inL64.data(), inR64.data()};
        double* scP64[2] = {scL64.data(), scR64.data()};
        double* outP64[2] = {outL64.data(), outR64.data()};
        AudioBusBuffers inB64[2] {}, outB64 {};
        inB64[0].numChannels = 2; inB64[0].channelBuffers64 = inP64;
        inB64[1].numChannels = 2; inB64[1].channelBuffers64 = scP64;
        outB64.numChannels = 2; outB64.channelBuffers64 = outP64;
        ProcessData d64 {};
        d64.symbolicSampleSize = kSample64;
        d64.numSamples = 256;
        d64.numInputs = 2; d64.inputs = inB64;
        d64.numOutputs = 1; d64.outputs = &outB64;
        for (int b = 0; b < 4; ++b) s.proc->process(d64);
        check(outL64[255] > 0.0 && outL64[255] < 0.08,
              "f64 loud sidechain key ducks main signal cleanly");

        // v3 state roundtrip preserves preset & gain-reduction envelope.
        auto* st = new MemoryStream();
        check(s.comp->getState(st) == kResultOk, "compressor_vst getState(v3)");
        st->rewind();
        check(s.comp->setState(st) == kResultOk &&
                  std::fabs(s.ctrl->getParamNormalized(0) - (28.0 / 60.0)) < 1e-4,
              "compressor_vst setState(v3) restores parameters and state");
        st->release();
    }
    setEnvVar("EMBER_VST3_PRESET", nullptr);

    setEnvVar("EMBER_VST3_SCRIPT", nullptr);
    factory->release();
    check(exitFn && exitFn(), "ModuleExit/ExitDll/bundleExit");

    std::printf("\nvst3_abi_validator_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
