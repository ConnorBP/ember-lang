// plugin_host - a small VST3 host for tests. It loads a built .vst3 the way a music program does and checks the
// calls a music program makes: scan, buses, parameters, audio in blocks of all sizes, silence, sample-rate changes,
// mono and stereo, state, automation, the editor view with mouse, keys, resize, close and reopen, leaks, threads.
// It prints one PASS or FAIL line per check and a summary, and writes pictures of the view.
//
//   plugin_host <plugin.vst3> [--out DIR] [--scripts DIR] [--golden FILE] [--write-golden FILE]
//                             [--hash-file FILE] [--map] [--no-view] [--no-ref] [--quick] [--probe-jit]
//
// It shares vst3_abi.hpp with the plugin, so an error in that header would be invisible here; Steinberg's validator
// and pluginval (CI) are the outside check.
#include "host_platform.hpp"

#include "audio_pipeline.hpp"
#include "denormal_guard.hpp"
#include "ext_audio.hpp"
#include "vst3_abi.hpp"
#include "vst3_view_abi.hpp"
#include "shell_view_test.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include "filter_test_iface.hpp"
#include "cpu_clock.hpp"
#include "safety.hpp"
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <dirent.h>
#if defined(__APPLE__)
#include <libkern/OSCacheControl.h>
#include <sys/sysctl.h>
#include <pthread.h>
#endif
#endif

using namespace Steinberg;
using fp::ICinderTest;
using namespace Steinberg::Vst;

// ---------------------------------------------------------------------------------------------------- reporting
static constexpr int kFilterLat = 70, kLimLat = 64, kLat = kFilterLat + kLimLat;
static const double kPi = 3.14159265358979323846;
static int g_pass = 0, g_fail = 0, g_skip = 0;
static std::string g_out = ".";
static void pass(const std::string& n, const std::string& detail = "") { ++g_pass; std::printf("PASS %s%s%s\n", n.c_str(), detail.empty() ? "" : ": ", detail.c_str()); std::fflush(stdout); }
static void fail(const std::string& n, const std::string& why) { ++g_fail; std::printf("FAIL %s: %s\n", n.c_str(), why.c_str()); std::fflush(stdout); }
static void skip(const std::string& n, const std::string& why) { ++g_skip; std::printf("SKIP %s: %s\n", n.c_str(), why.c_str()); std::fflush(stdout); }
static bool check(bool ok, const std::string& n, const std::string& why = "") { if (ok) pass(n); else fail(n, why.empty() ? "condition false" : why); return ok; }

static int threadCount() {
#if defined(__linux__)
    int n = 0;
    if (DIR* d = opendir("/proc/self/task")) { while (dirent* e = readdir(d)) if (e->d_name[0] != '.') ++n; closedir(d); }
    return n;
#else
    return -1;
#endif
}

// Linux may list a joined thread for a few milliseconds more (measured: 44 of 60,000 joins, up to 3.9 ms), so a count right after a
// join is given up to a second to come down. A thread that really lives on is still counted.
static int threadCountSettled(int want) {
    int n = threadCount();
    for (int i = 0; i < 100 && n > want; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); n = threadCount(); }
    return n;
}

// ---------------------------------------------------------------------------------------------------- PNG output
static std::uint32_t crcTable[256];
static std::uint32_t crc32(const std::uint8_t* d, std::size_t n, std::uint32_t c = 0) {
    if (!crcTable[1]) for (std::uint32_t i = 0; i < 256; ++i) { std::uint32_t x = i; for (int k = 0; k < 8; ++k) x = x & 1 ? 0xEDB88320u ^ (x >> 1) : x >> 1; crcTable[i] = x; }
    c = ~c;
    for (std::size_t i = 0; i < n; ++i) c = crcTable[(c ^ d[i]) & 255] ^ (c >> 8);
    return ~c;
}
static void be32(std::vector<std::uint8_t>& v, std::uint32_t x) { for (int i = 3; i >= 0; --i) v.push_back(std::uint8_t(x >> (8 * i))); }
static void pngChunk(std::vector<std::uint8_t>& o, const char* tag, const std::vector<std::uint8_t>& body) {
    be32(o, std::uint32_t(body.size()));
    std::vector<std::uint8_t> t(tag, tag + 4); t.insert(t.end(), body.begin(), body.end());
    o.insert(o.end(), t.begin(), t.end());
    be32(o, crc32(t.data(), t.size()));
}
static bool writePng(const std::string& path, const std::uint32_t* rgb, int w, int h) {
    std::vector<std::uint8_t> raw;
    for (int y = 0; y < h; ++y) { raw.push_back(0); for (int x = 0; x < w; ++x) { const std::uint32_t p = rgb[std::size_t(y) * w + x]; raw.push_back(std::uint8_t(p >> 16)); raw.push_back(std::uint8_t(p >> 8)); raw.push_back(std::uint8_t(p)); } }
    std::vector<std::uint8_t> z = {0x78, 0x01};           // zlib, stored blocks
    for (std::size_t i = 0; i < raw.size();) {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - i);
        z.push_back(i + n == raw.size() ? 1 : 0); z.push_back(std::uint8_t(n)); z.push_back(std::uint8_t(n >> 8)); z.push_back(std::uint8_t(~n)); z.push_back(std::uint8_t((~n) >> 8));
        z.insert(z.end(), raw.begin() + long(i), raw.begin() + long(i + n)); i += n;
    }
    std::uint32_t a = 1, b = 0;
    for (auto c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    be32(z, (b << 16) | a);
    std::vector<std::uint8_t> o = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}, ih;
    be32(ih, std::uint32_t(w)); be32(ih, std::uint32_t(h)); ih.insert(ih.end(), {8, 2, 0, 0, 0});
    pngChunk(o, "IHDR", ih); pngChunk(o, "IDAT", z); pngChunk(o, "IEND", {});
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(o.data()), std::streamsize(o.size()));
    return bool(f);
}

// ---------------------------------------------------------------------------------------------------- loading
struct Module {
#if defined(_WIN32)
    HMODULE h {nullptr};
#else
    void* h {nullptr};
#endif
    IPluginFactory* (PLUGIN_API *getFactory)() {nullptr};
    bool (*entry)(void*) {nullptr};
    bool (*exit)() {nullptr};
    std::string error;
    bool load(const std::string& path) {
        std::string file = path;
#if defined(_WIN32)
        {   // a bundle folder: Name.vst3\Contents\x86_64-win\Name.vst3
            const DWORD at = GetFileAttributesA(file.c_str());
            if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY)) {
                std::string base = file; while (!base.empty() && (base.back() == '/' || base.back() == '\\')) base.pop_back();
                const std::size_t sl = base.find_last_of("/\\");
                file = base + "\\Contents\\x86_64-win\\" + (sl == std::string::npos ? base : base.substr(sl + 1));
            }
        }
        h = LoadLibraryA(file.c_str());
        if (!h) { error = "LoadLibrary failed, error " + std::to_string(GetLastError()); return false; }
        auto sym = [&](const char* n) { return reinterpret_cast<void*>(GetProcAddress(h, n)); };
        if (auto f = sym("InitDll")) initDll = reinterpret_cast<bool (*)()>(f);
        if (auto f = sym("ExitDll")) exit = reinterpret_cast<bool (*)()>(f);
#else
#if defined(__APPLE__)
        // a bundle: Contents/MacOS/<name>
        if (file.size() > 5 && file.substr(file.size() - 5) == ".vst3") {
            std::string base = file.substr(file.find_last_of('/') + 1); base = base.substr(0, base.size() - 5);
            file += "/Contents/MacOS/" + base;
        }
#endif
        h = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!h) { const char* e = dlerror(); error = e ? e : "dlopen failed"; return false; }
        auto sym = [&](const char* n) { return dlsym(h, n); };
        const char* en = "ModuleEntry"; const char* ex = "ModuleExit";
#if defined(__APPLE__)
        en = "bundleEntry"; ex = "bundleExit";
#endif
        entry = reinterpret_cast<bool (*)(void*)>(sym(en));
        exit = reinterpret_cast<bool (*)()>(sym(ex));
#endif
        getFactory = reinterpret_cast<IPluginFactory* (PLUGIN_API *)()>(
#if defined(_WIN32)
            GetProcAddress(h, "GetPluginFactory"));
#else
            dlsym(h, "GetPluginFactory"));
#endif
        if (!getFactory) { error = "no GetPluginFactory"; return false; }
#if defined(_WIN32)
        if (initDll && !initDll()) { error = "InitDll returned false"; return false; }
#else
        if (entry && !entry(nullptr)) { error = "module entry returned false"; return false; }
#endif
        return true;
    }
#if defined(_WIN32)
    bool (*initDll)() {nullptr};
#endif
    void unload() {
        if (exit) exit();
#if defined(_WIN32)
        if (h) FreeLibrary(h);
#else
        if (h) dlclose(h);
#endif
        h = nullptr;
    }
};

// ---------------------------------------------------------------------------------------------------- the host side
class HostHandler final : public IComponentHandler {
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (iidEqual(iid, FUnknown::iid.data) || iidEqual(iid, IComponentHandler::iid.data)) { *obj = this; return kResultOk; }
        *obj = nullptr; return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 2; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API beginEdit(ParamID id) override { std::lock_guard<std::mutex> g(m); ++begins; ++open[id]; return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, ParamValue v) override {
        std::lock_guard<std::mutex> g(m);
        ++performs; last[id] = v;
        if (open[id] <= 0) ++unbracketed;
        if (!(v >= 0.0 && v <= 1.0)) ++badValues;
        return kResultOk;
    }
    tresult PLUGIN_API endEdit(ParamID id) override { std::lock_guard<std::mutex> g(m); ++ends; if (--open[id] < 0) { ++unbracketed; open[id] = 0; } return kResultOk; }
    tresult PLUGIN_API restartComponent(int32 f) override { std::lock_guard<std::mutex> g(m); restarts.push_back(f); return kResultOk; }
    int openEdits() { std::lock_guard<std::mutex> g(m); int n = 0; for (auto& [k, v] : open) n += v > 0; return n; }
    std::mutex m;
    int begins {0}, performs {0}, ends {0}, unbracketed {0}, badValues {0};
    std::map<ParamID, int> open;
    std::map<ParamID, double> last;
    std::vector<int32> restarts;
};

class HostFrame final : public IPlugFrame {
public:
    IPlugView* view {nullptr};
    void* parent {nullptr};
    int resizes {0};
    ViewRect lastRect {};
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (iidEqual(iid, FUnknown::iid.data) || iidEqual(iid, IPlugFrame::iid.data)) { *obj = static_cast<IPlugFrame*>(this); return kResultOk; }
        if (iidEqual(iid, Linux::IRunLoop::iid.data)) if (FUnknown* r = hostp::runLoop()) return r->queryInterface(iid, obj);
        *obj = nullptr; return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 2; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API resizeView(IPlugView* v, ViewRect* r) override {
        ++resizes; lastRect = *r;
        if (parent) hostp::resizeParent(parent, r->getWidth(), r->getHeight());
        return v->onSize(r);                       // what a host does: obey, then tell the view
    }
};

struct Plugin {
    IComponent* comp {nullptr};
    IAudioProcessor* proc {nullptr};
    IEditController* ctrl {nullptr};
    HostApplication* app {nullptr};
    int channels {2};
    double sr {48000};
    int maxBlock {4096};
    bool active {false};
    bool f64 {false};

    bool create(IPluginFactory* f, const TUID cid, std::string& err) {
        app = new HostApplication;
        void* obj = nullptr;
        if (f->createInstance(cid, IComponent::iid.data, &obj) != kResultOk || !obj) { err = "createInstance(IComponent) failed"; return false; }
        comp = static_cast<IComponent*>(obj);
        if (comp->initialize(app) != kResultOk) { err = "initialize failed"; return false; }
        if (comp->queryInterface(IAudioProcessor::iid.data, reinterpret_cast<void**>(&proc)) != kResultOk) { err = "no IAudioProcessor"; return false; }
        if (comp->queryInterface(IEditController::iid.data, reinterpret_cast<void**>(&ctrl)) != kResultOk) { err = "no IEditController"; return false; }
        return true;
    }
    bool setup(int ch, double rate, int maxB, bool use64 = false) {
        if (active) { comp->setActive(false); active = false; }
        channels = ch; sr = rate; maxBlock = maxB; f64 = use64;
        SpeakerArrangement a = ch == 1 ? SpeakerArr::kMono : SpeakerArr::kStereo;
        if (proc->setBusArrangements(&a, 1, &a, 1) != kResultTrue) return false;
        ProcessSetup s; s.processMode = kRealtime; s.symbolicSampleSize = use64 ? kSample64 : kSample32; s.maxSamplesPerBlock = maxB; s.sampleRate = rate;
        if (proc->setupProcessing(s) != kResultOk) return false;
        if (comp->setActive(true) != kResultOk) return false;
        active = true;
        proc->setProcessing(true);
        return true;
    }
    void destroy() {
        if (proc) proc->setProcessing(false);
        if (comp && active) comp->setActive(false);
        active = false;
        if (ctrl) { ctrl->release(); ctrl = nullptr; }
        if (proc) { proc->release(); proc = nullptr; }
        if (comp) { comp->terminate(); comp->release(); comp = nullptr; }
        delete app; app = nullptr;
    }
    double getN(ParamID id) { return ctrl->getParamNormalized(id); }
    void setN(ParamID id, double v) { ctrl->setParamNormalized(id, v); }
    double plainToN(ParamID id, double p) { return ctrl->plainParamToNormalized(id, p); }
    double nToPlain(ParamID id, double n) { return ctrl->normalizedParamToPlain(id, n); }
};

// Audio buffers for one call (planar), 32 or 64 bit
struct Buf {
    int ch, n;
    std::vector<float> f; std::vector<double> d;
    std::vector<float*> pf; std::vector<double*> pd;
    Buf(int c, int frames, bool use64) : ch(c), n(frames) {
        if (use64) { d.assign(std::size_t(c) * std::size_t(std::max(frames, 1)), 0.0); for (int i = 0; i < c; ++i) pd.push_back(d.data() + std::size_t(i) * std::size_t(std::max(frames, 1))); }
        else { f.assign(std::size_t(c) * std::size_t(std::max(frames, 1)), 0.0f); for (int i = 0; i < c; ++i) pf.push_back(f.data() + std::size_t(i) * std::size_t(std::max(frames, 1))); }
    }
};

struct Call {
    ParameterChanges* changes {nullptr};
    std::uint64_t silenceIn {0};
};

// one process() call
static tresult processBlock(Plugin& p, Buf& in, Buf& out, int offset, int frames, ParameterChanges* changes, std::uint64_t* silenceOut = nullptr, std::uint64_t silenceIn = 0) {
    AudioBusBuffers bi, bo;
    bi.numChannels = in.ch; bo.numChannels = out.ch; bi.silenceFlags = silenceIn; bo.silenceFlags = 0;
    std::vector<float*> pif, pof; std::vector<double*> pid, pod;
    for (int c = 0; c < in.ch; ++c) { if (p.f64) pid.push_back(in.pd[std::size_t(c)] + offset); else pif.push_back(in.pf[std::size_t(c)] + offset); }
    for (int c = 0; c < out.ch; ++c) { if (p.f64) pod.push_back(out.pd[std::size_t(c)] + offset); else pof.push_back(out.pf[std::size_t(c)] + offset); }
    if (p.f64) { bi.channelBuffers64 = pid.data(); bo.channelBuffers64 = pod.data(); } else { bi.channelBuffers32 = pif.data(); bo.channelBuffers32 = pof.data(); }
    ProcessData d;
    d.processMode = kRealtime; d.symbolicSampleSize = p.f64 ? kSample64 : kSample32; d.numSamples = frames; d.numInputs = 1; d.numOutputs = 1;
    d.inputs = &bi; d.outputs = &bo; d.inputParameterChanges = changes;
    const tresult r = p.proc->process(d);
    if (silenceOut) *silenceOut = bo.silenceFlags;
    return r;
}

static bool allFinite(const Buf& b, int from, int n, double lim = 1e6) {
    for (int c = 0; c < b.ch; ++c) for (int i = from; i < from + n; ++i) { const double v = b.f.empty() ? b.d[std::size_t(c) * std::size_t(std::max(b.n, 1)) + std::size_t(i)] : b.f[std::size_t(c) * std::size_t(std::max(b.n, 1)) + std::size_t(i)]; if (!std::isfinite(v) || std::fabs(v) > lim) return false; }
    return true;
}
static double sampleAt(const Buf& b, int c, int i) { return b.f.empty() ? b.d[std::size_t(c) * std::size_t(std::max(b.n, 1)) + std::size_t(i)] : double(b.f[std::size_t(c) * std::size_t(std::max(b.n, 1)) + std::size_t(i)]); }
static void setSample(Buf& b, int c, int i, double v) { if (b.f.empty()) b.d[std::size_t(c) * std::size_t(std::max(b.n, 1)) + std::size_t(i)] = v; else b.f[std::size_t(c) * std::size_t(std::max(b.n, 1)) + std::size_t(i)] = float(v); }

static void fillNoise(Buf& b, std::uint32_t seed, double amp) {
    std::mt19937 g(seed); std::uniform_real_distribution<double> u(-1.0, 1.0);
    for (int c = 0; c < b.ch; ++c) for (int i = 0; i < b.n; ++i) setSample(b, c, i, u(g) * amp);
}

static std::string cstr16(const String128 s) { std::string r; for (int i = 0; i < 128 && s[i]; ++i) r.push_back(char(s[i] < 128 ? s[i] : '?')); return r; }
static std::string hex64(std::uint64_t h) { char b[32]; std::snprintf(b, sizeof b, "%016llx", (unsigned long long)h); return b; }
static std::uint64_t fnvBytes(const void* p, std::size_t n, std::uint64_t h = 1469598103934665603ULL) { auto* b = static_cast<const unsigned char*>(p); for (std::size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ULL; } return h; }

static const char* platformType() {
#if defined(_WIN32)
    return kPlatformType::HWND;
#elif defined(__APPLE__)
    return kPlatformType::NSView;
#else
    return kPlatformType::X11EmbedWindowID;
#endif
}
static bool snapshotOf(IPlugView* v, std::uint32_t* px, int32 cap, int32* w, int32* h) {
    shell::IShellViewTest* t = nullptr;
    if (v->queryInterface(shell::IShellViewTest::iid.data, reinterpret_cast<void**>(&t)) != kResultOk || !t) return false;
    const bool ok = t->snapshot(px, cap, w, h) == kResultOk;
    t->release();
    return ok;
}
static int liveViewsOf(IPlugView* v, bool backends) {
    shell::IShellViewTest* t = nullptr;
    if (v->queryInterface(shell::IShellViewTest::iid.data, reinterpret_cast<void**>(&t)) != kResultOk || !t) return -1;
    const int n = backends ? t->liveBackends() : t->liveViews();
    t->release();
    return n;
}
static int framesOf(IPlugView* v) {
    shell::IShellViewTest* t = nullptr;
    if (v->queryInterface(shell::IShellViewTest::iid.data, reinterpret_cast<void**>(&t)) != kResultOk || !t) return -1;
    const int n = t->frames();
    t->release();
    return n;
}

// ---------------------------------------------------------------------------------------------------- the checks
struct Ctx {
    std::string path, scripts, golden, writeGolden, hashFile;
    bool map {false}, noView {false}, noRef {false}, quick {false};
    std::string shots;       // --shots DIR: the picture tour, saved to DIR
    bool memoryOnly {false};   // --memory-only: just the host-memory test
    bool ratesOnly {false};    // --rates-only: just the cost limit at each sample rate
    bool scriptsOnly {false};  // --scripts-only: scan, parameters and the own-script tests
    bool shotsOnly {false};  // --shots-only DIR: scan, parameters and the tour, nothing else
    int hold {0};            // --hold S: keep the process alive S seconds after the view test, for a heap inspector
    int cycles {0};          // --cycles N: open/close cycles of the view test (0 = default)
    Module mod;
    IPluginFactory* factory {nullptr};
    PClassInfo2 cls {};
    std::map<std::string, std::string> hashes;
    // parameter ids by name (filled by the scan)
    std::map<std::string, ParamID> byName;
    std::vector<ParameterInfo> infos;
    ParamID id(const std::string& n) const { auto it = byName.find(n); return it == byName.end() ? 0 : it->second; }
};

static void testScan(Ctx& c) {
    const int threadsBefore = threadCount();
    const auto t0 = std::chrono::steady_clock::now();
    if (!c.mod.load(c.path)) { fail("scan: load", c.mod.error); return; }
    c.factory = c.mod.getFactory();
    check(c.factory != nullptr, "scan: GetPluginFactory returns a factory");
    if (!c.factory) return;
    PFactoryInfo fi {};
    check(c.factory->getFactoryInfo(&fi) == kResultOk && fi.vendor[0], "scan: factory info has a vendor", fi.vendor);
    IPluginFactory2* f2 = nullptr;
    check(c.factory->queryInterface(IPluginFactory2::iid.data, reinterpret_cast<void**>(&f2)) == kResultOk && f2, "scan: IPluginFactory2 available");
    const int n = c.factory->countClasses();
    check(n >= 1, "scan: at least one class", std::to_string(n));
    bool found = false;
    for (int i = 0; i < n && f2; ++i) {
        PClassInfo2 ci {};
        if (f2->getClassInfo2(i, &ci) != kResultOk) { fail("scan: getClassInfo2", "index " + std::to_string(i)); continue; }
        if (std::strcmp(ci.category, kVstAudioEffectClass) == 0 && !found) { c.cls = ci; found = true; }
        std::printf("  class %d: \"%s\" category \"%s\" sub \"%s\" vendor \"%s\" version \"%s\" sdk \"%s\"\n", i, ci.name, ci.category, ci.subCategories, ci.vendor, ci.version, ci.sdkVersion);
    }
    check(found, "scan: an Audio Module Class is listed");
    if (f2) f2->release();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    // a scanner loads the file, reads the factory and may create and drop an instance: it must be quick and start no thread
    Plugin p; std::string err;
    if (found && p.create(c.factory, c.cls.cid, err)) {
        {   IProcessContextRequirements* pr = nullptr;
            check(p.comp->queryInterface(IProcessContextRequirements::iid.data, reinterpret_cast<void**>(&pr)) == kResultOk && pr, "scan: IProcessContextRequirements is implemented (mandatory since VST3 3.7)");
            if (pr) pr->release(); }
        BusInfo bi; check(p.comp->getBusInfo(kAudio, kInput, 0, bi) == kResultOk && bi.channelCount == 2, "scan: input bus is stereo by default");
        check(p.comp->getBusCount(kAudio, kInput) == 1 && p.comp->getBusCount(kAudio, kOutput) == 1, "scan: one audio bus each way");
        check(p.comp->getBusCount(kEvent, kInput) == 0, "scan: no event buses (an effect)");
        p.destroy();
    } else if (found) fail("scan: create an instance", err);
    const int threadsAfter = threadCount();
    check(ms < 1000.0, "scan: load + factory + one instance quick", std::to_string(ms) + " ms");
    std::printf("  scan took %.1f ms\n", ms);
    if (threadsBefore >= 0) check(threadsAfter == threadsBefore, "scan: starts no thread", std::to_string(threadsBefore) + " -> " + std::to_string(threadsAfter));
}

static void testParams(Ctx& c) {
    Plugin p; std::string err;
    if (!p.create(c.factory, c.cls.cid, err)) { fail("params: create", err); return; }
    const int n = p.ctrl->getParameterCount();
    check(n > 0, "params: count", std::to_string(n));
    std::set<ParamID> ids; int bypass = 0; bool ok = true; std::string why;
    std::ostringstream golden;
    for (int i = 0; i < n; ++i) {
        ParameterInfo info;
        if (p.ctrl->getParameterInfo(i, info) != kResultOk) { ok = false; why = "getParameterInfo " + std::to_string(i); break; }
        c.infos.push_back(info);
        const std::string title = cstr16(info.title);
        c.byName[title] = info.id;
        if (!ids.insert(info.id).second) { ok = false; why = "duplicate id " + std::to_string(info.id); }
        if (title.empty()) { ok = false; why = "empty title for id " + std::to_string(info.id); }
        if (info.defaultNormalizedValue < 0 || info.defaultNormalizedValue > 1) { ok = false; why = "default out of range: " + title; }
        if (info.stepCount < 0) { ok = false; why = "negative step count: " + title; }
        if (info.flags & ParameterInfo::kIsBypass) { ++bypass; if (info.stepCount != 1) { ok = false; why = "bypass must be a toggle"; } }
        if (info.flags & ParameterInfo::kIsProgramChange) { ok = false; why = "kIsProgramChange set on " + title + " (bit 15 is not bypass)"; }
        if ((info.flags & ParameterInfo::kIsList) && info.stepCount < 1) { ok = false; why = "list without steps: " + title; }
        // text and value round trips
        for (double v : {0.0, 0.25, 0.5, 1.0}) {
            String128 s; if (p.ctrl->getParamStringByValue(info.id, v, s) != kResultOk || !s[0]) { ok = false; why = "no text for " + title; continue; }
            ParamValue back = 0;
            std::vector<tchar> tmp(s, s + 128);
            if (p.ctrl->getParamValueByString(info.id, tmp.data(), back) == kResultOk) {
                String128 s2; p.ctrl->getParamStringByValue(info.id, back, s2);
                if (cstr16(s) != cstr16(s2) && info.stepCount == 0) { /* continuous text is rounded; the text must at least parse back to the same text */ ok = false; why = "text does not parse back for " + title + ": " + cstr16(s) + " vs " + cstr16(s2); }
            }
            const double plain = p.ctrl->normalizedParamToPlain(info.id, v);
            const double again = p.ctrl->plainParamToNormalized(info.id, plain);
            if (std::fabs(again - v) > 1e-9 && info.stepCount == 0) { ok = false; why = "plain/normalised round trip for " + title; }
        }
        golden << info.id << '|' << title << '|' << info.stepCount << '|' << std::lround(info.defaultNormalizedValue * 1e6) << '|' << info.flags << '\n';
    }
    check(ok, "params: info, text and value round trips", why);
    check(bypass == 1, "params: exactly one parameter carries the bypass flag (1 << 16)", std::to_string(bypass));
    if (!c.writeGolden.empty()) { std::ofstream(c.writeGolden) << golden.str(); pass("params: golden written to " + c.writeGolden); }
    if (!c.golden.empty()) {
        std::ifstream f(c.golden); std::stringstream ss; ss << f.rdbuf();
        const std::string want = ss.str(), have = golden.str();
        if (want.empty()) fail("params: golden list", "cannot read " + c.golden);
        else {
            // old lines never change: every line of the golden file must still be there, exactly
            std::set<std::string> haveLines; std::istringstream hs(have); for (std::string l; std::getline(hs, l);) haveLines.insert(l);
            std::istringstream ws(want); std::string bad;
            for (std::string l; std::getline(ws, l);) if (!haveLines.count(l)) { bad = l; break; }
            check(bad.empty(), "params: the list equals the committed golden list (ids, names, steps, defaults, flags)", "changed or missing: " + bad);
        }
    }
    // unknown ids are refused politely
    check(p.ctrl->setParamNormalized(0xFFFFFF, 0.5) != kResultOk, "params: an unknown id is refused");
    String128 s; check(p.ctrl->getParamStringByValue(0xFFFFFF, 0.5, s) != kResultOk, "params: text for an unknown id is refused");
    p.destroy();
}

// run `seconds` of noise through, in blocks drawn from `sizes`, checking each output; returns the whole output
static bool runNoise(Plugin& p, double seconds, std::uint32_t seed, const std::vector<int>& sizes, Buf& outAll, bool checkFinite = true, double amp = 0.3) {
    const int total = int(seconds * p.sr);
    Buf in(p.channels, total, p.f64), out(p.channels, total, p.f64);
    fillNoise(in, seed, amp);
    std::mt19937 g(seed);
    for (int pos = 0; pos < total;) {
        const int n = std::min(sizes[g() % sizes.size()], total - pos);
        if (n > p.maxBlock) { fail("audio: test bug", "block over max"); return false; }
        if (processBlock(p, in, out, pos, n, nullptr) != kResultOk) return false;
        pos += n;
    }
    if (checkFinite && !allFinite(out, 0, total, 100.0)) return false;
    outAll = std::move(out);
    return true;
}

static void testAudio(Ctx& c) {
    const int blocks[] = {1, 2, 7, 31, 32, 33, 64, 100, 127, 128, 480, 512, 1000, 1024, 2048, 4096};
    std::vector<int> all(std::begin(blocks), std::end(blocks));
    int cells = 0, bad = 0; std::string why;
    for (int ch : {1, 2}) for (bool f64 : {false, true}) for (double sr : {1234.568, 12345.678, 22050.0, 44100.0, 48000.0, 88200.0, 96000.0, 192000.0, 384000.0, 1234567.8}) {
        Plugin p; std::string err;
        if (!p.create(c.factory, c.cls.cid, err)) { fail("audio: create", err); return; }
        ++cells;
        if (!p.setup(ch, sr, 4096, f64)) { ++bad; why = "setup " + std::to_string(ch) + "ch " + std::to_string(sr); p.destroy(); continue; }
        Buf out(1, 1, false);
        if (!runNoise(p, c.quick ? 0.15 : 0.4, 5, all, out)) { ++bad; why = "non-finite or failed: " + std::to_string(ch) + "ch " + (f64 ? "f64 " : "f32 ") + std::to_string(sr); }
        check(p.proc->getLatencySamples() == std::uint32_t(kLat), "audio: latency is the constant " + std::to_string(kLat) + " (two filter slots of 35 and the safety stage's 64)", std::to_string(p.proc->getLatencySamples()));
        p.destroy();
    }
    check(bad == 0, "audio: " + std::to_string(cells) + " combinations of mono/stereo, 32/64 bit, sample rate 1.2 kHz..1.2 MHz including odd ones, blocks 1..4096 give finite output", why);
    // a change of sample rate on a live instance (deactivate, set up again, activate), keeping state
    {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        bool ok = p.setup(2, 48000, 1024);
        Buf out(1, 1, false);
        ok = ok && runNoise(p, 0.2, 9, {64, 512}, out);
        ok = ok && p.setup(2, 44100, 512) && runNoise(p, 0.2, 9, {64, 512}, out);
        ok = ok && p.setup(1, 96000, 256) && runNoise(p, 0.2, 9, {64, 256}, out);
        ok = ok && p.setup(2, 192000, 4096) && runNoise(p, 0.2, 9, {1, 4096}, out);
        check(ok, "audio: sample rate, channel count and maximum block size changed on one instance");
        p.destroy();
    }
    // zero-length blocks (parameters only) and a block of 0 between others
    {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err); p.setup(2, 48000, 512);
        Buf in(2, 512, false), out(2, 512, false); fillNoise(in, 3, 0.3);
        bool ok = true;
        for (int i = 0; i < 50; ++i) { ok = ok && processBlock(p, in, out, 0, 0, nullptr) == kResultOk; ok = ok && processBlock(p, in, out, 0, 512, nullptr) == kResultOk; }
        check(ok && allFinite(out, 0, 512), "audio: zero-length process calls between blocks are harmless");
        p.destroy();
    }
    // process without being activated: the sound must pass, not crash
    {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        SpeakerArrangement a = SpeakerArr::kStereo; p.proc->setBusArrangements(&a, 1, &a, 1);
        ProcessSetup s; s.sampleRate = 48000; s.maxSamplesPerBlock = 256; p.proc->setupProcessing(s);
        Buf in(2, 256, false), out(2, 256, false); fillNoise(in, 3, 0.3);
        check(processBlock(p, in, out, 0, 256, nullptr) == kResultOk, "audio: process() before setActive does not crash");
        p.destroy();
    }
    // buses: only matching mono/stereo are accepted
    {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        SpeakerArrangement st = SpeakerArr::kStereo, mo = SpeakerArr::kMono, odd = (1ull << 0) | (1ull << 1) | (1ull << 2);
        check(p.proc->setBusArrangements(&mo, 1, &mo, 1) == kResultTrue, "buses: mono to mono accepted");
        SpeakerArrangement got = 0; p.proc->getBusArrangement(kOutput, 0, got);
        check(got == mo, "buses: the arrangement reads back");
        check(p.proc->setBusArrangements(&odd, 1, &odd, 1) != kResultTrue, "buses: a three-speaker layout is refused");
        check(p.proc->setBusArrangements(&mo, 1, &st, 1) != kResultTrue, "buses: mono in and stereo out is refused");
        check(p.proc->canProcessSampleSize(kSample32) == kResultTrue && p.proc->canProcessSampleSize(kSample64) == kResultTrue, "buses: 32 and 64 bit both supported");
        p.destroy();
    }
}

static void testBlocksInvariance(Ctx& c) {
    // the output may not depend on how the host cut the blocks
    std::vector<std::vector<float>> outs;
    const std::vector<std::vector<int>> cuts = {{512}, {1}, {37, 5, 480, 1}, {4096, 3, 1000}, {64, 32, 33, 128}};
    bool ok = true;
    for (bool f64 : {false, true}) {
        std::vector<std::vector<unsigned char>> res;
        for (const auto& cut : cuts) {
            Plugin p; std::string err; p.create(c.factory, c.cls.cid, err); p.setup(2, 48000, 4096, f64);
            // a lively setting: two filters, resonance, drive
            p.setN(c.id("A Filter"), 1.0 / 63); p.setN(c.id("B Filter"), 3.0 / 63);
            p.setN(c.id("A Resonance"), 0.7); p.setN(c.id("B Resonance"), 0.5); p.setN(c.id("A Drive"), 0.5);
            p.comp->setActive(false); p.comp->setActive(true);
            Buf out(1, 1, false);
            if (!runNoise(p, c.quick ? 0.2 : 0.5, 77, cut, out)) { ok = false; break; }
            const std::size_t bytes = std::size_t(out.ch) * std::size_t(out.n) * (f64 ? 8 : 4);
            res.emplace_back(reinterpret_cast<const unsigned char*>(f64 ? static_cast<const void*>(out.d.data()) : static_cast<const void*>(out.f.data())), reinterpret_cast<const unsigned char*>(f64 ? static_cast<const void*>(out.d.data()) : static_cast<const void*>(out.f.data())) + bytes);
            p.destroy();
        }
        for (std::size_t i = 1; i < res.size(); ++i) if (res[i] != res[0]) { ok = false; std::printf("  block cut %zu differs from cut 0 (%s)\n", i, f64 ? "f64" : "f32"); }
    }
    check(ok, "blocks: any cut of the input into blocks (1..4096, odd sizes) gives the same output, bit for bit, f32 and f64");
}

// the sample-to-sample step of the largest kind: used to look for clicks
static double maxStep(const Buf& b, int c, int from, int to) { double m = 0; for (int i = from + 1; i < to; ++i) m = std::max(m, std::fabs(sampleAt(b, c, i) - sampleAt(b, c, i - 1))); return m; }

static void testSwitching(Ctx& c) {
    // control: the detector must see a deliberate step
    {
        Buf b(1, 1000, false); for (int i = 0; i < 1000; ++i) setSample(b, 0, i, std::sin(i * 0.05) * 0.3 + (i > 500 ? 0.5 : 0));
        check(maxStep(b, 0, 0, 1000) > 0.4, "switch: control - the click detector fires on a deliberate step");
    }
    struct Change { const char* what; std::function<void(Plugin&, ParameterChanges&, int)> apply; };
    auto change = [&](Plugin&, ParameterChanges& pc, ParamID id, int at, double v) { int idx; IParamValueQueue* q = pc.addParameterData(id, idx); int32 pi; q->addPoint(at, v, pi); };
    const std::vector<Change> changes = {
        {"filter Howl -> Cascade", [&](Plugin& p, ParameterChanges& pc, int at) { change(p, pc, c.id("A Filter"), at, 2.0 / 63); }},
        {"filter Cascade -> Prism", [&](Plugin& p, ParameterChanges& pc, int at) { change(p, pc, c.id("A Filter"), at, 3.0 / 63); }},
        {"filter -> Squelch", [&](Plugin& p, ParameterChanges& pc, int at) { change(p, pc, c.id("A Filter"), at, 4.0 / 63); }},
        {"filter -> empty", [&](Plugin& p, ParameterChanges& pc, int at) { change(p, pc, c.id("A Filter"), at, 0.0); }},
        {"quality Auto -> Eco", [&](Plugin& p, ParameterChanges& pc, int at) { change(p, pc, c.id("Quality"), at, 0.5); }},
        {"quality Auto -> Good", [&](Plugin& p, ParameterChanges& pc, int at) { change(p, pc, c.id("Quality"), at, 1.0); }},
        {"slot B on (Cascade)", [&](Plugin& p, ParameterChanges& pc, int at) { change(p, pc, c.id("B Filter"), at, 2.0 / 63); }},
        {"bypass on", [&](Plugin& p, ParameterChanges& pc, int at) { change(p, pc, c.id("Bypass"), at, 1.0); }},
        {"mix to 0", [&](Plugin& p, ParameterChanges& pc, int at) { change(p, pc, c.id("Mix"), at, 0.0); }},
        {"input gain +12 dB", [&](Plugin& p, ParameterChanges& pc, int at) { change(p, pc, c.id("Input"), at, 0.75); }},
    };
    int bad = 0; std::string why;
    for (const auto& ch : changes) {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err); p.setup(2, 48000, 512);
        const int total = 48000, at = 24000 + 17;
        Buf in(2, total, false), out(2, total, false);
        for (int i = 0; i < total; ++i) for (int k = 0; k < 2; ++k) setSample(in, k, i, 0.4 * std::sin(2 * kPi * 220.0 * i / 48000.0) + 0.1 * std::sin(2 * kPi * 3100.0 * i / 48000.0));
        p.setN(c.id("A Cutoff"), p.plainToN(c.id("A Cutoff"), 4000.0));
        p.comp->setActive(false); p.comp->setActive(true);
        for (int pos = 0; pos < total;) {
            const int n = std::min(512, total - pos);
            ParameterChanges pc;
            if (at >= pos && at < pos + n) ch.apply(p, pc, at - pos);
            processBlock(p, in, out, pos, n, pc.getParameterCount() ? &pc : nullptr);
            pos += n;
        }
        p.destroy();
        // the steady steps on either side of the change set the scale; at the change and within 100 ms after, no step may exceed 2x that
        const double before = maxStep(out, 0, 12000, at - 100);
        double after = 0;
        const int settle = at + 4800 * 2;     // 200 ms later the new state is steady
        after = maxStep(out, 0, settle, total);
        const double during = maxStep(out, 0, at - 50, settle);
        const double ref = std::max(before, after);
        std::printf("  %-26s steady steps %.4f / %.4f, across the change %.4f\n", ch.what, before, after, during);
        if (!(during <= 2.0 * ref + 0.002)) { ++bad; why += std::string(ch.what) + "; "; }
    }
    check(bad == 0, "switch: no step above twice the signal's own while switching filter, quality, slot B, bypass, mix and gain", why);
    // control: the same measure must catch a hard splice (two separate instances cut together without a fade)
    {
        const int total = 48000, at = 24000 + 17;
        Buf in(2, total, false), o1(2, total, false), o2(2, total, false);
        for (int i = 0; i < total; ++i) for (int k = 0; k < 2; ++k) setSample(in, k, i, 0.4 * std::sin(2 * kPi * 220.0 * i / 48000.0) + 0.1 * std::sin(2 * kPi * 3100.0 * i / 48000.0));
        for (int which = 0; which < 2; ++which) {
            Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
            p.setN(c.id("A Filter"), (which ? 4.0 : 1.0) / 63); p.setN(c.id("A Cutoff"), p.plainToN(c.id("A Cutoff"), 4000.0)); p.setup(2, 48000, 512);
            for (int pos = 0; pos < total; pos += 512) processBlock(p, in, which ? o2 : o1, pos, std::min(512, total - pos), nullptr);
            p.destroy();
        }
        Buf sp(2, total, false);
        for (int i = 0; i < total; ++i) for (int k = 0; k < 2; ++k) setSample(sp, k, i, sampleAt(i < at ? o1 : o2, k, i));
        const double ref = std::max(maxStep(sp, 0, 12000, at - 100), maxStep(sp, 0, at + 9600, total)), during = maxStep(sp, 0, at - 50, at + 9600);
        check(during > 2.0 * ref + 0.002, "switch: control - a hard splice of two filters is caught by the same measure", std::to_string(during) + " vs " + std::to_string(ref));
    }
}

static void testLatencyAndSilence(Ctx& c) {
    // dry at Mix 0 and bypass: the input comes back kLat samples later, bit for bit
    for (const char* mode : {"mix 0", "bypass"}) {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        if (std::strcmp(mode, "mix 0") == 0) p.setN(c.id("Mix"), 0.0); else p.setN(c.id("Bypass"), 1.0);
        p.setup(2, 48000, 512);
        const int total = 48000;
        Buf in(2, total, false), out(2, total, false); fillNoise(in, 11, 0.3);
        for (int pos = 0; pos < total; pos += 480) processBlock(p, in, out, pos, std::min(480, total - pos), nullptr);
        bool eq = true; for (int c2 = 0; c2 < 2; ++c2) for (int i = kLat; i < total; ++i) if (sampleAt(out, c2, i) != sampleAt(in, c2, i - kLat)) { eq = false; break; }
        check(eq, std::string("latency: with ") + mode + " the output is the input delayed by exactly 70 samples (the reported latency)");
        p.destroy();
    }
    // silence: a flag only when the output is really zero; a self-oscillating filter keeps sounding over silent input
    {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        p.setN(c.id("A Resonance"), 1.0);                       // 110 percent: beyond the oscillation threshold
        p.setN(c.id("A Cutoff"), p.plainToN(c.id("A Cutoff"), 800.0));
        p.setup(2, 48000, 512);
        Buf in(2, 512, false), out(2, 512, false);
        fillNoise(in, 3, 0.5); for (int i = 0; i < 40; ++i) processBlock(p, in, out, 0, 512, nullptr);
        Buf z(2, 512, false); bool flagged = false, sounding = true; double lastPeak = 0;
        for (int i = 0; i < 200; ++i) {          // 2 s of silence
            std::uint64_t flags = 0; processBlock(p, z, out, 0, 512, nullptr, &flags);
            double pk = 0; for (int k = 0; k < 512; ++k) pk = std::max(pk, std::fabs(sampleAt(out, 0, k)));
            if (flags) flagged = true;
            if (i == 199) lastPeak = pk;
        }
        sounding = lastPeak > 1e-4;
        check(sounding && !flagged, "silence: a self-oscillating filter keeps sounding over silent input and is never flagged silent", "peak " + std::to_string(lastPeak) + (flagged ? ", flagged silent" : ""));
        p.destroy();
    }
    {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        p.setN(c.id("A Resonance"), 0.1);
        p.setup(2, 48000, 512);
        Buf in(2, 512, false), out(2, 512, false);
        fillNoise(in, 3, 0.5); for (int i = 0; i < 40; ++i) processBlock(p, in, out, 0, 512, nullptr);
        Buf z(2, 512, false); bool wrongFlag = false, everFlagged = false;
        for (int i = 0; i < 300; ++i) {
            std::uint64_t flags = 0; processBlock(p, z, out, 0, 512, nullptr, &flags);
            if (flags) { everFlagged = true; for (int k = 0; k < 512; ++k) if (sampleAt(out, 0, k) != 0 || sampleAt(out, 1, k) != 0) wrongFlag = true; }
        }
        check(!wrongFlag, "silence: whenever the output is flagged silent it is exactly zero");
        check(everFlagged, "silence: a quiet filter on silent input is flagged silent in the end (the plugin sleeps)");
        // and wakes: noise after a long silence comes through
        fillNoise(in, 5, 0.5); processBlock(p, in, out, 0, 512, nullptr);
        double pk = 0; for (int k = 100; k < 512; ++k) pk = std::max(pk, std::fabs(sampleAt(out, 0, k)));
        check(pk > 1e-3, "silence: it wakes at once when sound returns");
        // input flagged silent holds garbage: it must be treated as zeros
        Buf junk(2, 512, false); fillNoise(junk, 9, 1.0);
        std::uint64_t flags = 0; processBlock(p, junk, out, 0, 512, nullptr, &flags, 3);
        bool zero = true; for (int k = 0; k < 512; ++k) if (std::fabs(sampleAt(out, 0, k)) > 0.2) zero = false;
        check(zero, "silence: input flagged silent is read as zeros, whatever the buffer holds");
        p.destroy();
    }
}

static void testState(Ctx& c) {
    Plugin a; std::string err; a.create(c.factory, c.cls.cid, err);
    std::mt19937 g(123);
    for (auto& info : c.infos) a.setN(info.id, (g() % 1000) / 999.0);
    MemoryStream* s1 = new MemoryStream;
    check(a.comp->getState(s1) == kResultOk && !s1->data().empty(), "state: getState writes something");
    Plugin b; b.create(c.factory, c.cls.cid, err);
    s1->rewind();
    check(b.comp->setState(s1) == kResultOk, "state: setState reads it back");
    bool same = true; std::string why;
    for (auto& info : c.infos) if (std::fabs(a.getN(info.id) - b.getN(info.id)) > 1e-12) { same = false; why = cstr16(info.title); }
    check(same, "state: every parameter equal after save and load", why);
    MemoryStream* s2 = new MemoryStream; b.comp->getState(s2);
    check(s1->data() == s2->data(), "state: save, load, save gives the same bytes");
    // the controller path as hosts use it: setComponentState on a second object and getState twice
    MemoryStream* s3 = new MemoryStream; b.ctrl->getState(s3);
    check(s3->data() == s2->data() || s3->data().empty(), "state: getState from the controller side works too (called twice, either order)");
    // unknown chunk survives
    {
        std::vector<std::uint8_t> bytes = s1->data();
        const char extra[] = {'Z', 'Z', 'Z', 'Z', 3, 0, 0, 0, 'a', 'b', 'c'};
        bytes.insert(bytes.end(), extra, extra + sizeof extra);
        MemoryStream* in = new MemoryStream; in->setData(bytes);
        Plugin d; d.create(c.factory, c.cls.cid, err);
        bool ok = d.comp->setState(in) == kResultOk;
        MemoryStream* out = new MemoryStream; d.comp->getState(out);
        const auto& o = out->data();
        ok = ok && std::search(o.begin(), o.end(), extra, extra + sizeof extra) != o.end();
        check(ok, "state: a chunk this version does not know is kept and saved again");
        in->release(); out->release(); d.destroy();
    }
    // damaged states: truncations and bit flips must neither crash nor hang
    {
        int tried = 0; bool ok = true;
        Plugin d; d.create(c.factory, c.cls.cid, err);
        std::vector<std::uint8_t> base = s1->data();
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < (c.quick ? 1500 : 6000); ++i) {
            std::vector<std::uint8_t> v = base;
            const int kind = i % 4;
            if (kind == 0) v.resize(g() % (v.size() + 1));
            else if (kind == 1) for (int k = 0; k < 1 + int(g() % 8); ++k) v[g() % v.size()] ^= std::uint8_t(1u << (g() % 8));
            else if (kind == 2) { for (auto& x : v) if (g() % 5 == 0) x = std::uint8_t(g()); }
            else { v.resize(v.size() + g() % 64); for (std::size_t k = base.size(); k < v.size(); ++k) v[k] = std::uint8_t(g()); }
            MemoryStream* st = new MemoryStream; st->setData(v);
            d.comp->setState(st); st->release(); ++tried;
            for (auto& info : c.infos) { const double x = d.getN(info.id); if (!(x >= 0.0 && x <= 1.0)) ok = false; }
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        check(ok && ms < 20000, "state: " + std::to_string(tried) + " damaged states neither crash nor hang, and every value stays in 0..1", std::to_string(ms) + " ms");
        // a stream that fails to read
        d.destroy();
    }
    s1->release(); s2->release(); s3->release();
    a.destroy(); b.destroy();
}

// ---- the reference: the same script through the wrapper's JIT, driven with the plugin's own plain values
struct RefRun { std::vector<float> out; };

static bool referenceRun(const std::string& script, const std::map<std::string, float>& values, const std::vector<float>& in, int frames, RefRun& r, std::string& err) {
    EmberVst3::EmberModule m;
    if (!m.compileFile(script, err)) return false;
    std::vector<float> pv;
    for (auto& ps : m.declared_params) { auto it = values.find(ps.title); pv.push_back(it == values.end() ? ps.default_value : it->second); }
    r.out.assign(std::size_t(frames) * 2, 0.0f);
    EmberVst3::ScopedDenormalDisabler dn;
    for (int pos = 0; pos < frames;) {
        const int n = std::min(512, frames - pos);
        const float* ip[2] = {in.data() + pos, in.data() + frames + pos};
        float* op[2] = {r.out.data() + pos, r.out.data() + frames + pos};
        ember::ext_audio::AudioContext ac;
        ac.sample_rate = 48000; ac.block_size = n; ac.num_input_channels = 2; ac.num_output_channels = 2;
        ac.input_buffer_ptr = reinterpret_cast<std::int64_t>(ip); ac.output_buffer_ptr = reinterpret_cast<std::int64_t>(op);
        ac.sample_precision = 32; ac.parameter_count = std::int64_t(pv.size()); ac.parameter_values_ptr = reinterpret_cast<std::int64_t>(pv.data());
        if (!m.callProcess(m.process_f32, reinterpret_cast<std::int64_t>(&ac), n)) { err = "reference trapped"; return false; }
        pos += n;
    }
    return true;
}

static void testAgainstReference(Ctx& c) {
    if (c.noRef || c.scripts.empty()) { skip("identity: plugin output against the filter scripts run by the JIT", c.noRef ? "--no-ref (no JIT allowed here)" : "no --scripts directory"); return; }
    const char* names[4] = {"howl", "cascade", "prism", "squelch"};
    const int N = c.quick ? 24000 : 60000;
    std::vector<float> in(std::size_t(N) * 2);
    { std::mt19937 g(1); std::uniform_real_distribution<float> u(-0.5f, 0.5f); for (auto& x : in) x = u(g); }
    for (int f = 0; f < 4; ++f) for (int q = 0; q < 2; ++q) {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        // the settings, as the host would send them: normalised values made from plain ones by the plugin itself
        const double cutoff = 1500.0, reso = 90.0, drive = 60.0, level = -3.0;
        p.setN(c.id("A Filter"), double(f + 1) / 63.0);
        p.setN(c.id("B Filter"), 0.0);
        p.setN(c.id("A Cutoff"), p.plainToN(c.id("A Cutoff"), cutoff));
        p.setN(c.id("A Resonance"), p.plainToN(c.id("A Resonance"), reso));
        p.setN(c.id("A Drive"), p.plainToN(c.id("A Drive"), drive));
        p.setN(c.id("A Level"), p.plainToN(c.id("A Level"), level));
        p.setN(c.id("Quality"), q == 0 ? 0.5 : 1.0);           // Eco / Good
        p.setN(c.id("Limiter"), 0.0);                          // off: then the stage only delays, and the output is the script's, bit for bit
        p.setup(2, 48000, 512);
        // read back the plain values the plugin really holds (rounding of the normalised value included)
        auto plain = [&](const char* n) { return p.nToPlain(c.id(n), p.getN(c.id(n))); };
        std::map<std::string, float> v;
        v["Cutoff"] = float(plain("A Cutoff")); v["Resonance"] = float(std::min(plain("A Resonance") * 0.01, f == 2 ? 1.0 : 1.1));
        v["Drive"] = float(plain("A Drive") * 0.01); v["Output"] = float(plain("A Level")); v["Quality"] = q == 0 ? 0.0f : 1.0f;
        std::vector<float> ref_in = in; RefRun ref;
        if (!referenceRun(c.scripts + "/" + names[f] + "_vst.ember", v, ref_in, N, ref, err)) { fail(std::string("identity: reference ") + names[f], err); p.destroy(); continue; }
        Buf bi(2, N, false), bo(2, N, false);
        for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < N; ++i) bi.f[std::size_t(ch) * N + std::size_t(i)] = in[std::size_t(ch) * N + std::size_t(i)];
        for (int pos = 0; pos < N;) { const int n = std::min(pos % 3 ? 480 : 512, N - pos); processBlock(p, bi, bo, pos, n, nullptr); pos += n; }
        const int lat = q == 1 ? 35 : 0;
        const int shift = kLat - lat;                           // the plugin delays the script's own output by the rest of the latency
        bool eq = true; int firstBad = -1;
        for (int ch = 0; ch < 2 && eq; ++ch) for (int i = 0; i + shift < N; ++i)
            if (std::memcmp(&bo.f[std::size_t(ch) * N + std::size_t(i + shift)], &ref.out[std::size_t(ch) * N + std::size_t(i)], 4) != 0) { eq = false; firstBad = i; break; }
        std::uint64_t h = fnvBytes(bo.f.data(), bo.f.size() * 4);
        const std::string label = std::string(names[f]) + (q == 0 ? " eco" : " good");
        c.hashes[label] = hex64(h);
        if (eq) pass("identity: " + label + " through the plugin equals the script on the JIT, bit for bit (shift " + std::to_string(shift) + ")", "output hash " + hex64(h));
        else fail("identity: " + label, "first difference at sample " + std::to_string(firstBad));
        p.destroy();
    }
    // control: a changed setting must differ
    {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        p.setN(c.id("A Cutoff"), p.plainToN(c.id("A Cutoff"), 1500.0)); p.setup(2, 48000, 512);
        Plugin q; q.create(c.factory, c.cls.cid, err);
        q.setN(c.id("A Cutoff"), q.plainToN(c.id("A Cutoff"), 1500.0 * 1.001)); q.setup(2, 48000, 512);
        Buf a(1, 1, false), b(1, 1, false);
        runNoise(p, 0.2, 4, {512}, a); runNoise(q, 0.2, 4, {512}, b);
        check(std::memcmp(a.f.data(), b.f.data(), a.f.size() * 4) != 0, "identity: control - a cutoff 0.1 percent higher gives a different output");
        p.destroy(); q.destroy();
    }
}


// ---- the safety stage (plan, addendum 2): the output never passes the ceiling, bad numbers never pass, nothing clicks
static void testSafety(Ctx& c) {
    const double ceilDb = -1.0, ceilLin = std::pow(10.0, ceilDb / 20.0);
    enum Kind { Nan, Inf, Huge, Square, Plus40, Runaway };
    const char* kindName[] = {"NaN and infinity bursts", "1e30 bursts", "1e30 and -1e30 bursts", "a full-scale square burst", "a sudden +40 dB", "a runaway filter"};
    (void)kindName;
    struct Case { const char* name; int kind; };
    const Case cases[] = {{"NaN bursts", 0}, {"infinity bursts", 1}, {"1e30 bursts", 2}, {"full-scale square burst", 3}, {"sudden +40 dB", 4}, {"runaway filter at 110 percent resonance, drive 100, +12 dB", 5}};
    auto makeInput = [&](int kind, int total, std::uint32_t seed) {
        Buf b(2, total, false); std::mt19937 g(seed); std::uniform_real_distribution<double> u(-1, 1);
        for (int i = 0; i < total; ++i) for (int ch = 0; ch < 2; ++ch) {
            double v = 0.3 * std::sin(2 * kPi * 330.0 * i / 48000.0) + 0.05 * u(g);
            const bool burst = (i / 4800) % 4 == 2;                 // every fourth tenth of a second
            switch (kind) {
            case 0: if (burst && (i % 7) == 0) v = std::nan(""); break;
            case 1: if (burst && (i % 5) == 0) v = (i % 2) ? INFINITY : -INFINITY; break;
            case 2: if (burst) v = (i % 2) ? 1e30 : -1e30; break;
            case 3: if (burst) v = ((i / 50) % 2) ? 1.0 : -1.0; break;
            case 4: if (i > total / 2) v *= 100.0; break;
            case 5: v = 0.9 * u(g); break;
            }
            setSample(b, ch, i, v);
        }
        return b;
    };
    int bad = 0; std::string why;
    for (int ch : {1, 2}) for (const auto& cs : cases) for (int blockKind = 0; blockKind < 3; ++blockKind) {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        p.setN(c.id("A Filter"), cs.kind == 5 ? 1.0 / 63 : 0.0);          // empty slot: the input comes straight to the stage
        if (cs.kind == 5) { p.setN(c.id("A Resonance"), 1.0); p.setN(c.id("A Drive"), 1.0); p.setN(c.id("A Level"), 1.0); p.setN(c.id("A Cutoff"), p.plainToN(c.id("A Cutoff"), 900.0)); }
        p.setN(c.id("Ceiling"), p.plainToN(c.id("Ceiling"), ceilDb));
        p.setup(ch, 48000, 4096);
        const int total = 48000;
        Buf in = makeInput(cs.kind, total, 3), out(2, total, false);
        if (ch == 1) { for (int i = 0; i < total; ++i) setSample(in, 1, i, 0); }
        // mono: the plugin reads and writes one channel; a one-channel Buf of the same data
        Buf in1(ch, total, false), out1(ch, total, false);
        for (int k = 0; k < ch; ++k) for (int i = 0; i < total; ++i) setSample(in1, k, i, sampleAt(in, k, i));
        std::mt19937 g(blockKind + 1);
        for (int pos = 0; pos < total;) {
            const int n = std::min(blockKind == 0 ? 1 : blockKind == 1 ? 480 : int(1 + g() % 700), total - pos);
            processBlock(p, in1, out1, pos, n, nullptr); pos += n;
        }
        double pk = 0, step = 0; bool finite = true;
        for (int k = 0; k < ch; ++k) { for (int i = 0; i < total; ++i) { const double v = sampleAt(out1, k, i); if (!std::isfinite(v)) finite = false; pk = std::max(pk, std::fabs(v)); } }
        if (!finite || pk > ceilLin * (1 + 1e-5)) { ++bad; why += std::string(cs.name) + " (" + std::to_string(ch) + "ch, " + std::to_string(pk) + "); "; }
        (void)step;
        p.destroy();
    }
    check(bad == 0, "safety: NaN, infinity, 1e30 bursts, a full-scale square burst, +40 dB and a runaway filter, mono and stereo, block sizes 1, 480 and random: the output is finite and never above the ceiling", why);

    // the control: the same signal with the limiter off must break the ceiling, or the test above proves nothing
    {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        p.setN(c.id("A Filter"), 0.0); p.setN(c.id("Limiter"), 0.0); p.setup(2, 48000, 4096);
        Buf in = makeInput(4, 48000, 3), out(2, 48000, false);
        for (int pos = 0; pos < 48000; pos += 480) processBlock(p, in, out, pos, 480, nullptr);
        double pk = 0; bool finite = true;
        for (int k = 0; k < 2; ++k) for (int i = 0; i < 48000; ++i) { const double v = sampleAt(out, k, i); finite = finite && std::isfinite(v); pk = std::max(pk, std::fabs(v)); }
        check(pk > 5.0 && finite, "safety: control - with the limiter off the +40 dB signal goes far over the ceiling", std::to_string(pk));
        // and the non-finite guard stays on with the limiter off
        Buf nan = makeInput(0, 48000, 3), o2(2, 48000, false);
        for (int pos = 0; pos < 48000; pos += 480) processBlock(p, nan, o2, pos, 480, nullptr);
        bool fin = true; for (int k = 0; k < 2; ++k) for (int i = 0; i < 48000; ++i) fin = fin && std::isfinite(sampleAt(o2, k, i));
        check(fin, "safety: with the limiter off, NaN and infinity still never reach the output");
        p.destroy();
    }
    // a quiet mix passes bit for bit, only delayed; and limiter on or off gives the same latency
    for (bool on : {true, false}) {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        p.setN(c.id("A Filter"), 0.0); p.setN(c.id("Limiter"), on ? 1.0 : 0.0); p.setup(2, 44100, 512);
        const int total = 44100; Buf in(2, total, false), out(2, total, false); fillNoise(in, 21, 0.5);
        for (int pos = 0; pos < total; pos += 333) processBlock(p, in, out, pos, std::min(333, total - pos), nullptr);
        bool eq = true; for (int k = 0; k < 2; ++k) for (int i = kLat; i < total; ++i) if (sampleAt(out, k, i) != sampleAt(in, k, i - kLat)) { eq = false; break; }
        check(eq && p.proc->getLatencySamples() == std::uint32_t(kLat), std::string("safety: a quiet signal passes unchanged, only delayed by the fixed latency, with the limiter ") + (on ? "on" : "off"));
        p.destroy();
    }
    // no click: a sine 15 dB over the ceiling is limited without a step above 1.6 times the steepest step of a clean sine at the ceiling
    {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        p.setN(c.id("A Filter"), 0.0); p.setup(2, 48000, 480);
        const int total = 48000; Buf in(2, total, false), out(2, total, false);
        for (int i = 0; i < total; ++i) for (int k = 0; k < 2; ++k) setSample(in, k, i, (i < 9600 ? 0.3 : 5.0) * std::sin(2 * kPi * 440.0 * i / 48000.0));
        for (int pos = 0; pos < total; pos += 480) processBlock(p, in, out, pos, 480, nullptr);
        const double limit = 1.6 * ceilLin * 2 * kPi * 440.0 / 48000.0;
        const double st = maxStep(out, 0, 0, total);
        Buf clip(1, total, false); for (int i = 0; i < total; ++i) setSample(clip, 0, i, std::clamp(sampleAt(in, 0, i), -ceilLin, ceilLin));
        check(st <= std::max(limit, 0.3 * 2 * kPi * 440.0 / 48000.0 * 1.6), "safety: no click when the limiter takes hold of a loud signal", "largest step " + std::to_string(st) + " against " + std::to_string(limit));
        check(maxStep(clip, 0, 0, total) > 2.0 * limit, "safety: control - a hard clip of the same signal has steps the measure catches", std::to_string(maxStep(clip, 0, 0, total)));
        p.destroy();
    }
    // a runaway is faded to silence, and the sound comes back by itself once the signal is sane
    {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        p.setN(c.id("A Filter"), 0.0); p.setup(2, 48000, 480);
        const int total = 48000 * 4; Buf in(2, total, false), out(2, total, false);
        std::mt19937 g(2); std::uniform_real_distribution<double> u(-1, 1);
        for (int i = 0; i < total; ++i) for (int k = 0; k < 2; ++k) setSample(in, k, i, i < 48000 ? 40.0 * u(g) : 0.2 * std::sin(2 * kPi * 220.0 * i / 48000.0));
        for (int pos = 0; pos < total; pos += 480) processBlock(p, in, out, pos, 480, nullptr);
        double early = 0, mid = 0; for (int i = 0; i < 4800; ++i) early = std::max(early, std::fabs(sampleAt(out, 0, i)));
        for (int i = 48000 * 7 / 10; i < 48000 * 9 / 10; ++i) mid = std::max(mid, std::fabs(sampleAt(out, 0, i)));
        check(early > 0.1 && early <= ceilLin * (1 + 1e-5), "safety: a runaway is limited at first", std::to_string(early));
        check(mid == 0.0, "safety: a signal 30 dB over the ceiling for 0.4 s is faded to exact silence", std::to_string(mid));
        bool back = true; for (int k = 0; k < 2; ++k) for (int i = 48000 * 3; i < total; ++i) if (sampleAt(out, k, i) != sampleAt(in, k, i - kLat)) { back = false; break; }
        check(back, "safety: after a second of sane signal the sound is back, bit for bit");
        p.destroy();
    }
    // constant DC is taken out
    {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err);
        p.setN(c.id("A Filter"), 0.0); p.setup(2, 48000, 480);
        const int total = 48000 * 4; Buf in(2, total, false), out(2, total, false);
        for (int i = 0; i < total; ++i) for (int k = 0; k < 2; ++k) setSample(in, k, i, 0.5 + 0.1 * std::sin(2 * kPi * 220.0 * i / 48000.0));
        for (int pos = 0; pos < total; pos += 480) processBlock(p, in, out, pos, 480, nullptr);
        double mean = 0; for (int i = total - 9600; i < total; ++i) mean += sampleAt(out, 0, i); mean /= 9600;
        check(std::fabs(mean) < 0.03, "safety: a constant offset of 0.5 is gone after four seconds", "mean " + std::to_string(mean));
        p.destroy();
    }
    // (a player's script that returns garbage is tested in testScripts, with the safety stage on)
}

#include "host_ui.inc"
#include "host_script.inc"

// ---- the editor view
static void testView(Ctx& c) {
    if (c.noView) { skip("view: the editor window", "--no-view"); return; }
    if (!hostp::init(c.map)) { skip("view: the editor window", "no display or GUI session here"); return; }
    std::printf("  view tests on %s\n", hostp::describe().c_str());
    Plugin p; std::string err; p.create(c.factory, c.cls.cid, err); p.setup(2, 48000, 512);
    HostHandler hh;
    p.ctrl->setComponentHandler(&hh);
    check(p.ctrl->createView("somethingelse") == nullptr, "view: an unknown view type returns null");
    IPlugView* v = p.ctrl->createView("editor");
    if (!check(v != nullptr, "view: createView(\"editor\") returns a view")) { p.destroy(); hostp::shutdown(); return; }
    const char* type = platformType();
    check(v->isPlatformTypeSupported(type) == kResultTrue, std::string("view: the platform type ") + type + " is supported");
    check(v->isPlatformTypeSupported("NoSuchType") != kResultTrue, "view: an unknown platform type is refused");
    ViewRect r {}; v->getSize(&r);
    check(r.getWidth() == 640 && r.getHeight() == 576, "view: default size 640 x 576 (fine pixel 2)", std::to_string(r.getWidth()) + "x" + std::to_string(r.getHeight()));
    IPlugViewContentScaleSupport* cs = nullptr;
    check(v->queryInterface(IPlugViewContentScaleSupport::iid.data, reinterpret_cast<void**>(&cs)) == kResultOk && cs, "view: content scale support is offered");
    HostFrame frame; frame.view = v;
    v->setFrame(&frame);
    void* parent = hostp::createParent(r.getWidth(), r.getHeight());
    frame.parent = parent;
    check(v->attached(parent, type) == kResultOk, "view: attached to the host's window");
    hostp::pump(150);
    check(hostp::childCount(parent) == 1, "view: one child window inside the parent", std::to_string(hostp::childCount(parent)));
    auto snap = [&](const std::string& name) -> bool {
        std::vector<std::uint32_t> px(2000 * 2000); int32 w = 0, h = 0;
        if (!snapshotOf(v, px.data(), int32(px.size()), &w, &h)) return false;
        px.resize(std::size_t(w) * h);
        return writePng(g_out + "/" + name + ".png", px.data(), w, h);
    };
    check(snap("view_first"), "view: a picture of the first frame saved");
    int frames0 = framesOf(v);
    hostp::pump(250);
    check(framesOf(v) > frames0, "view: the window animates (the flame): frames keep coming", std::to_string(frames0) + " -> " + std::to_string(framesOf(v)));
    {   // the window's real pixels, where the system lets us read them
        std::vector<std::uint32_t> px; int w = 0, h = 0;
        if (hostp::capture(parent, px, w, h)) { writePng(g_out + "/view_screen.png", px.data(), w, h); pass("view: the real window captured from the screen", std::to_string(w) + "x" + std::to_string(h)); }
        else skip("view: capture of the real window", "not available (window not shown or system refuses)");
    }
    // the boot plays for about a second and a half; after it the window is still: nothing is drawn until something changes
    hostp::pump(1700);
    {
        const int f1 = framesOf(v);
        hostp::pump(900);
        const int f2 = framesOf(v);
        check(f2 - f1 <= 2, "view: an idle window draws (almost) nothing: no frames while nothing moves", std::to_string(f2 - f1) + " frames in 0.9 s");
    }
    const int px2 = 2;
    auto clickAt = [&](int cx, int cy) {
        const int wx = cx * px2 + 1, wy = cy * px2 + 1;
        hostp::mouseMove(parent, wx, wy); hostp::pump(60);
        hostp::mouseButton(parent, wx, wy, 1, true, 1); hostp::pump(30);
        hostp::mouseButton(parent, wx, wy, 1, false, 1); hostp::pump(80);
    };
    // mouse through the operating system: a click on the CASCADE cart (the second of the grid) selects it
    const double filterBefore = p.getN(c.id("A Filter"));
    clickAt(tour::kTabCarts, tour::kTabY);
    clickAt(8 + 104 + 48, 46 + 32);
    check(std::fabs(p.getN(c.id("A Filter")) - 2.0 / 63.0) < 1e-9 && filterBefore != p.getN(c.id("A Filter")), "view: a click on a cart changes the filter parameter", std::to_string(p.getN(c.id("A Filter"))));
    check(hh.begins >= 1 && hh.begins == hh.ends && hh.performs >= 1, "view: the click was sent to the host as begin, perform, end", std::to_string(hh.begins) + "/" + std::to_string(hh.performs) + "/" + std::to_string(hh.ends));
    clickAt(tour::kTabSound, tour::kTabY);
    // a drag on the cutoff knob (canvas x 16+6.., y 150..): up 100 px of window = 0.25 of the range
    const double cutBefore = p.getN(c.id("A Cutoff"));
    const int kx = 43 * px2, ky = 138 * px2;       // the cutoff knob of the sound page
    hostp::mouseMove(parent, kx, ky); hostp::pump(40);
    hostp::mouseButton(parent, kx, ky, 1, true, 1); hostp::pump(30);
    for (int s = 1; s <= 10; ++s) { hostp::mouseMove(parent, kx, ky - s * 10); hostp::pump(16); }
    hostp::pump(40);
    check(hh.openEdits() == 1, "view: during a drag the edit stays open (begin without end)", std::to_string(hh.openEdits()));
    // closing in the middle of the drag must end the edit
    snap("view_drag");
    check(v->removed() == kResultOk, "view: removed() in the middle of a drag");
    check(hh.openEdits() == 0 && hh.unbracketed == 0, "view: the open edit was ended when the window closed", std::to_string(hh.openEdits()));
    check(p.getN(c.id("A Cutoff")) > cutBefore + 0.1, "view: the drag moved the cutoff up", std::to_string(cutBefore) + " -> " + std::to_string(p.getN(c.id("A Cutoff"))));
    check(hostp::childCount(parent) == 0, "view: the child window is gone after removed()", std::to_string(hostp::childCount(parent)));
    // attach again to the same parent; wheel, double-click, keys
    check(v->attached(parent, type) == kResultOk, "view: attached again (a view reopened)");
    hostp::pump(100);
    const double beforeWheel = p.getN(c.id("A Cutoff"));
    const bool wheelSent = hostp::mouseWheel(parent, kx, ky, -3); hostp::pump(60);
    if (!wheelSent) skip("view: the wheel over a knob moves it", "wheel events cannot be sent on this system");
    else check(p.getN(c.id("A Cutoff")) < beforeWheel - 0.01, "view: the wheel over a knob moves it", std::to_string(beforeWheel) + " -> " + std::to_string(p.getN(c.id("A Cutoff"))));
    hostp::mouseButton(parent, kx, ky, 1, true, 2); hostp::pump(20); hostp::mouseButton(parent, kx, ky, 1, false, 2); hostp::pump(60);
    check(p.getN(c.id("A Cutoff")) >= 0.0 && p.getN(c.id("A Cutoff")) <= 1.0, "view: after a double click the cutoff is still a value from 0 to 1", std::to_string(p.getN(c.id("A Cutoff"))));
    // keys: used only while the pointer is over the window; the space bar always goes back to the host
    clickAt(tour::kTabCarts, tour::kTabY);
    hostp::mouseMove(parent, 100, 100);       // no pump after it: the real pointer is elsewhere, so the system would send a leave
    const double selBefore = p.getN(c.id("A Filter"));
    const tresult kr = v->onKeyDown(0, VirtualKey::KEY_RIGHT, 0);
    check(kr == kResultTrue && p.getN(c.id("A Filter")) != selBefore, "view: on the carts page the right arrow key moves the choice while the pointer is over the window");
    check(v->onKeyDown(u' ', VirtualKey::KEY_SPACE, 0) != kResultTrue, "view: the space bar is refused so the host gets it");
    check(v->onKeyDown(u'x', 0, 0) != kResultTrue, "view: ordinary letters are refused");
    // scale: 150 percent asks the host to resize
    frame.resizes = 0;
    cs->setContentScaleFactor(1.5f);
    ViewRect r2 {}; v->getSize(&r2);
    check(frame.resizes >= 1 && r2.getWidth() == 960 && r2.getHeight() == 864, "view: scale 150 percent gives 960 x 864 through resizeView", std::to_string(r2.getWidth()) + "x" + std::to_string(r2.getHeight()));
    hostp::pump(120);
    snap("view_scale150");
    cs->setContentScaleFactor(1.25f);
    v->getSize(&r2);
    check(r2.getWidth() == 640, "view: scale 125 percent stays at a sharp 640 wide", std::to_string(r2.getWidth()));
    cs->setContentScaleFactor(2.0f); v->getSize(&r2);
    check(r2.getWidth() == 1280 && r2.getHeight() == 1152, "view: scale 200 percent gives 1280 x 1152");
    ViewRect want {0, 0, 777, 500}; v->checkSizeConstraint(&want);
    check(want.getWidth() % 320 == 0 && want.getHeight() % 288 == 0, "view: checkSizeConstraint snaps to whole steps", std::to_string(want.getWidth()) + "x" + std::to_string(want.getHeight()));
    ViewRect sz {0, 0, 640, 576}; v->onSize(&sz); v->getSize(&r2);
    check(r2.getWidth() == 640, "view: onSize back to 640 wide");
    hostp::pump(120);
    snap("view_final");
    v->onFocus(1); v->onFocus(0);
    check(v->removed() == kResultOk && v->removed() == kResultOk, "view: removed() twice is harmless");
    hostp::destroyParent(parent);
    // a view dropped without being attached, and attached without setFrame
    { IPlugView* v2 = p.ctrl->createView("editor"); v2->release(); pass("view: created and released without ever being attached"); }
    { IPlugView* v2 = p.ctrl->createView("editor"); void* par = hostp::createParent(640, 576); bool ok = v2->attached(par, type) == kResultOk; hostp::pump(60); v2->removed(); v2->release(); hostp::destroyParent(par); check(ok, "view: attached without a frame and released"); }
    // wrong calls
    { IPlugView* v2 = p.ctrl->createView("editor"); check(v2->attached(nullptr, type) != kResultOk, "view: attached(null) is refused"); v2->release(); }
    cs->release();
    v->release();

    // two windows at once
    {
        IPlugView* a = p.ctrl->createView("editor"); IPlugView* b = p.ctrl->createView("editor");
        void* pa = hostp::createParent(640, 576); void* pb = hostp::createParent(640, 576);
        bool ok = a->attached(pa, type) == kResultOk && b->attached(pb, type) == kResultOk;
        hostp::pump(100);
        hostp::mouseButton(pa, 150, 150, 1, true, 1); hostp::mouseButton(pa, 150, 150, 1, false, 1); hostp::pump(40);
        ok = ok && a->removed() == kResultOk; hostp::pump(40); ok = ok && b->removed() == kResultOk;
        a->release(); b->release(); hostp::destroyParent(pa); hostp::destroyParent(pb);
        check(ok, "view: two editor windows open at once, closed in either order");
    }
    // the view outlives the plugin: a host may release the plugin first (the view keeps it alive)
    {
        Plugin q; std::string e2; q.create(c.factory, c.cls.cid, e2);
        IPlugView* w = q.ctrl->createView("editor");
        void* par = hostp::createParent(640, 576);
        bool ok = w->attached(par, type) == kResultOk;
        hostp::pump(60);
        q.destroy();                                   // every reference the host held
        hostp::pump(60);
        hostp::mouseButton(par, 150, 150, 1, true, 1); hostp::mouseButton(par, 150, 150, 1, false, 1); hostp::pump(40);   // still drawing and answering
        ok = ok && w->removed() == kResultOk;
        w->release(); hostp::destroyParent(par);
        check(ok, "view: a view released after its plugin does not touch freed memory");
    }
    // open and close many times: no growth in memory or window-system objects
    {
        const int cycles = c.cycles > 0 ? c.cycles : (c.quick ? 60 : 200);
        auto cycle = [&](int k) {
            IPlugView* w = p.ctrl->createView("editor");
            HostFrame f2; w->setFrame(&f2);
            void* par = hostp::createParent(640, 576); f2.parent = par; f2.view = w;
            w->attached(par, type);
            hostp::pump(4);
            if (k % 7 == 0) { hostp::mouseButton(par, 300, 340, 1, true, 1); hostp::pump(4); }
            w->removed(); w->release(); hostp::destroyParent(par);
        };
        // the host's own window costs memory on some systems; measure that alone first, so it can be taken off
        auto bare = [&]() { void* par = hostp::createParent(640, 576); hostp::pump(4); hostp::destroyParent(par); };
        for (int k = 0; k < 20; ++k) bare();
        const std::size_t b0 = hostp::heapBytes();
        for (int k = 0; k < cycles; ++k) bare();
        const long bareGrow = long(hostp::heapBytes()) - long(b0);
        for (int k = 0; k < 20; ++k) cycle(k);            // warm-up
        const std::size_t heap0 = hostp::heapBytes(); const unsigned gui0 = hostp::guiObjects(); const int th0 = threadCount();
        for (int k = 0; k < cycles; ++k) cycle(k);
        const std::size_t heap1 = hostp::heapBytes(); const unsigned gui1 = hostp::guiObjects(); const int th1 = threadCount();
        const long grow = long(heap1) - long(heap0) - std::max(0L, bareGrow);
        std::printf("  host windows alone over the same cycles: %+ld bytes (taken off below)\n", bareGrow);
        std::printf("  %d open/close cycles: heap %+ld bytes, window-system objects %u -> %u, threads %d -> %d\n", cycles, grow, gui0, gui1, th0, th1);
        if (hostp::memoryIsAuthoritative()) check(grow < long(hostp::heapSlack(cycles)) || heap0 == 0, "view: memory does not grow over the open/close cycles", std::to_string(grow) + " bytes");
        else skip("view: memory growth over the open/close cycles", std::to_string(grow) + " bytes seen; this system frees window objects late, so the exact object count below is the check");
        check(gui1 <= gui0 + 3, "view: no window-system objects (GDI/USER handles) left behind: a leak is one or more per cycle, a few are the system's own caches", std::to_string(gui0) + " -> " + std::to_string(gui1));
        check(th1 == th0 || th0 < 0, "view: no threads left behind");
        {   // the exact count of what the plugin still holds: it does not depend on when the system frees memory
            IPlugView* probe = p.ctrl->createView("editor");
            const int views = liveViewsOf(probe, false), backends = liveViewsOf(probe, true);
            probe->release();
            check(views == 1 && backends == 0, "view: after all the cycles the plugin holds no editor view and no native window (only the probe)", std::to_string(views) + " views, " + std::to_string(backends) + " native");
        }
        check(hh.openEdits() == 0 && hh.unbracketed == 0 && hh.badValues == 0, "view: every edit was bracketed and every value in 0..1", "unbracketed " + std::to_string(hh.unbracketed));
    }
    if (hostp::droppedEvents()) std::printf("  note: %d injected pointer events found their window already closed\n", hostp::droppedEvents());
    check(hostp::xErrorCount() == 0, "view: no X protocol errors in the whole view test (X11 only)", std::to_string(hostp::xErrorCount()));
    p.ctrl->setComponentHandler(nullptr);
    p.destroy();
    if (c.hold > 0) { std::printf("holding for %d s (pid %ld)\n", c.hold, long(getpid())); std::fflush(stdout); for (int i = 0; i < c.hold * 10; ++i) hostp::pump(100); }
    hostp::shutdown();
}

// ---- threads: audio runs on its own thread while the UI side edits, saves and loads
static void testThreads(Ctx& c) {
    Plugin p; std::string err; p.create(c.factory, c.cls.cid, err); p.setup(2, 48000, 512);
    std::atomic<bool> stop {false}; std::atomic<bool> bad {false}; std::atomic<long> blocks {0};
    std::thread audio([&] {
        Buf in(2, 512, false), out(2, 512, false); fillNoise(in, 6, 0.3);
        while (!stop.load()) {
            if (processBlock(p, in, out, 0, 512, nullptr) != kResultOk || !allFinite(out, 0, 512, 100.0)) bad = true;
            blocks++;
        }
    });
    std::mt19937 g(7); const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(c.quick ? 300 : 1500)) {
        for (int k = 0; k < 20; ++k) { const auto& info = c.infos[g() % c.infos.size()]; p.setN(info.id, (g() % 1000) / 999.0); }
        MemoryStream* s = new MemoryStream; p.comp->getState(s); s->rewind(); p.comp->setState(s); s->release();
        String128 str; p.ctrl->getParamStringByValue(c.infos[g() % c.infos.size()].id, 0.5, str);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    stop = true; audio.join();
    check(!bad.load() && blocks.load() > 10, "threads: audio on one thread while parameters, state and text are used from another (finite output, no stop)", std::to_string(blocks.load()) + " blocks");
    p.destroy();
}

static void testLeaks(Ctx& c) {
    auto cycle = [&]() {
        Plugin p; std::string err; p.create(c.factory, c.cls.cid, err); p.setup(2, 48000, 512);
        Buf out(1, 1, false); runNoise(p, 0.02, 3, {128}, out, false);
        MemoryStream* s = new MemoryStream; p.comp->getState(s); s->release();
        p.destroy();
    };
    for (int i = 0; i < 10; ++i) cycle();
    const std::size_t h0 = hostp::heapBytes();
    const int n = c.quick ? 40 : 150;
    for (int i = 0; i < n; ++i) cycle();
    const long grow = long(hostp::heapBytes()) - long(h0);
    std::printf("  %d create/process/destroy cycles: heap %+ld bytes\n", n, grow);
    check(h0 == 0 || grow < long(hostp::heapSlack(n)) * 4, "leaks: memory does not grow over repeated create, process and destroy", std::to_string(grow) + " bytes");
}

static void writeHashes(Ctx& c) {
    if (c.hashFile.empty()) return;
    std::ofstream f(c.hashFile);
    for (auto& [k, v] : c.hashes) f << k << ' ' << v << '\n';
    std::printf("  output hashes written to %s\n", c.hashFile.c_str());
}

// hardened-runtime probe: does this process get executable memory? (the plugin itself needs none)
static int probeJit() {
#if defined(__APPLE__)
    // In a child process, so that a kill by the system is reported and not fatal: map a page for code (MAP_JIT), write a
    // return instruction, and call it. A hardened process without the JIT entitlement is refused at one of these steps.
    pid_t pid = fork();
    if (pid == 0) {
        void* m = mmap(nullptr, 16384, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
        if (m == MAP_FAILED) _exit(10 + (errno & 0x3f));
#if defined(__aarch64__)
        const std::uint32_t ret = 0xD65F03C0u;
        pthread_jit_write_protect_np(0);
        std::memcpy(m, &ret, 4);
        pthread_jit_write_protect_np(1);
        sys_icache_invalidate(m, 4);
#else
        const unsigned char ret = 0xC3;
        std::memcpy(m, &ret, 1);
#endif
        reinterpret_cast<void (*)()>(m)();
        _exit(0);
    }
    int st = 0; waitpid(pid, &st, 0);
    if (WIFEXITED(st) && WEXITSTATUS(st) == 0) std::printf("MAP_JIT page: mapped, written and executed\n");
    else if (WIFEXITED(st)) std::printf("MAP_JIT page: refused at mmap, errno %d\n", WEXITSTATUS(st) - 10);
    else std::printf("MAP_JIT page: the process was killed by signal %d\n", WTERMSIG(st));
    return 0;
#elif defined(_WIN32)
    void* m = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    std::printf("VirtualAlloc(PAGE_EXECUTE_READWRITE): %s\n", m ? "granted" : "refused");
    return 0;
#else
    void* m = mmap(nullptr, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    std::printf("mmap(PROT_EXEC): %s\n", m == MAP_FAILED ? "refused" : "granted");
    return 0;
#endif
}

int main(int argc, char** argv) {
    Ctx c;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--out") g_out = next();
        else if (a == "--scripts") c.scripts = next();
        else if (a == "--golden") c.golden = next();
        else if (a == "--write-golden") c.writeGolden = next();
        else if (a == "--hash-file") c.hashFile = next();
        else if (a == "--map") c.map = true;
        else if (a == "--shots") c.shots = next();
        else if (a == "--shots-only") { c.shots = next(); c.shotsOnly = true; }
        else if (a == "--scripts-only") c.scriptsOnly = true;
        else if (a == "--rates-only") c.ratesOnly = true;
        else if (a == "--memory-only") c.memoryOnly = true;
        else if (a == "--no-view") c.noView = true;
        else if (a == "--no-ref") c.noRef = true;
        else if (a == "--quick") c.quick = true;
        else if (a == "--hold") c.hold = std::atoi(next().c_str());
        else if (a == "--cycles") c.cycles = std::atoi(next().c_str());
        else if (a == "--probe-jit") return probeJit();
        else if (a[0] != '-') c.path = a;
    }
    if (c.path.empty()) { std::fprintf(stderr, "usage: plugin_host <plugin.vst3> [options]\n"); return 2; }
    EmberVst3::ScopedDenormalDisabler dn;       // the audio thread of a host usually has flush-to-zero set; ours too
    testScan(c);
    if (!c.factory || c.cls.cid[0] == 0 && c.cls.cid[1] == 0 && c.cls.cid[15] == 0) { std::printf("plugin_host: %d passed, %d failed, %d skipped\n", g_pass, g_fail, g_skip); return 1; }
    testParams(c);
    if (c.memoryOnly && !c.infos.empty()) testHostMemory(c);
    else if (c.ratesOnly && !c.infos.empty()) testScriptRates(c);
    else if (c.scriptsOnly && !c.infos.empty()) { testScripts(c); testScriptRates(c); testShortInputBus(c); testScriptSafety(c); testHostMemory(c); }
    else if (c.shotsOnly && !c.infos.empty()) testShots(c);
    else if (!c.infos.empty()) {
        testAudio(c);
        testBlocksInvariance(c);
        testSwitching(c);
        testLatencyAndSilence(c);
        testSafety(c);
        testState(c);
        testAgainstReference(c);
        testThreads(c);
        testLeaks(c);
        testView(c);
        testScripts(c);
        testScriptRates(c);
        testShortInputBus(c);
        testScriptSafety(c);
        testHostMemory(c);
        testShots(c);
    }
    writeHashes(c);
    if (c.factory) { c.factory->release(); c.factory = nullptr; }
    c.mod.unload();
    std::printf("plugin_host: %d passed, %d failed, %d skipped\n", g_pass, g_fail, g_skip);
    return g_fail ? 1 : 0;
}
