#include "script_host.hpp"
#include "cpu_clock.hpp"
#include "fp_fs.hpp"

#include "audio_pipeline.hpp"
#include "context.hpp"
#include "engine.hpp"
#include "ext_audio.hpp"
#include "filter_curve.hpp"
#include "filter_params.hpp"
#include "jit_memory.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace fp {

namespace {

constexpr int kOrdCutoff = 1, kOrdReso = 2, kOrdDrive = 3, kOrdLevel = 4, kOrdKnob1 = 15;    // positions in the slot block (filter_params.cpp)
constexpr int kMaxIds = 32;

std::string lowerOf(std::string s) { for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }

int namedKind(const std::string& name) {
    const std::string n = lowerOf(name);
    if (n == "cutoff") return 1;
    if (n == "resonance") return 2;
    if (n == "drive") return 3;
    if (n == "output") return 4;
    if (n == "quality") return 5;
    if (n == "bypass") return 6;
    return 0;
}

const char* trapText(int reason) {
    switch (static_cast<ember::TrapReason>(reason)) {
    case ember::TrapReason::BoundsCheck: return "INDEX OUT OF RANGE";
    case ember::TrapReason::BudgetExceeded: return "RAN TOO LONG: A LOOP THAT NEVER ENDS?";
    case ember::TrapReason::StackOverflow: return "CALLS NEST TOO DEEP";
    case ember::TrapReason::DivByZero: return "DIVIDED BY ZERO";
    case ember::TrapReason::BadCallTarget: return "BAD CALL TARGET";
    case ember::TrapReason::UnhandledThrow: return "UNHANDLED THROW";
    case ember::TrapReason::NullDeref: return "NULL REFERENCE";
    default: return "THE SCRIPT STOPPED";
    }
}

// first "line:col" in an error text -> line; the message without the position
int errorLineOf(const std::string& e) {
    {
        const std::size_t at = e.find("line ");
        if (at != std::string::npos && at + 5 < e.size() && std::isdigit(static_cast<unsigned char>(e[at + 5]))) return std::atoi(e.c_str() + at + 5);
    }
    for (std::size_t i = 0; i < e.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(e[i])) || (i > 0 && std::isdigit(static_cast<unsigned char>(e[i - 1])))) continue;
        std::size_t j = i;
        while (j < e.size() && std::isdigit(static_cast<unsigned char>(e[j]))) ++j;
        if (j < e.size() && e[j] == ':' && j + 1 < e.size() && std::isdigit(static_cast<unsigned char>(e[j + 1]))) return std::atoi(e.c_str() + i);
    }
    return 0;
}
std::string plainMessage(const std::string& e) {
    std::string m = e;
    const std::string sem = "semantic validation failed";
    if (m.rfind(sem, 0) == 0) { const std::size_t nl = m.find('\n'); m = nl == std::string::npos ? m : m.substr(nl + 1); }
    for (const char* pre : {"lex error: ", "parse error: "}) if (m.rfind(pre, 0) == 0) m = m.substr(std::strlen(pre));
    { const std::size_t at = m.rfind(" @ line "); if (at != std::string::npos) m = m.substr(0, at); }
    const std::size_t nl = m.find('\n');
    if (nl != std::string::npos) m = m.substr(0, nl);
    // drop a leading "  12:5: " or "path:12:5: "
    std::size_t p = 0;
    while (p < m.size() && m[p] == ' ') ++p;
    std::size_t q = p;
    int colons = 0;
    while (q < m.size() && (std::isalnum(static_cast<unsigned char>(m[q])) || m[q] == ':' || m[q] == '_' || m[q] == '.' || m[q] == '/' || m[q] == '\\' || m[q] == '-') && colons < 3) { if (m[q] == ':') ++colons; ++q; }
    if (colons >= 2 && q < m.size() && m[q] == ' ') m = m.substr(q + 1);
    else m = m.substr(p);
    return m.size() > 90 ? m.substr(0, 90) : m;
}

// Reads at most `limit` + 1 bytes: a file that is longer reads as longer than the limit, however long it really is.
std::string slurp(const std::string& path, bool& ok, std::size_t limit = 256 * 1024) {
    std::ifstream f(pathOf(path), std::ios::binary);
    ok = bool(f);
    if (!ok) return {};
    std::string out;
    char buf[8192];
    while (out.size() <= limit && f) {
        const std::size_t want = std::min(sizeof buf, limit + 1 - out.size());
        f.read(buf, std::streamsize(want));
        const std::streamsize got = f.gcount();
        if (got <= 0) break;
        out.append(buf, std::size_t(got));
    }
    return out;
}

// What a path from a saved project may be: a plain file called *.ember on a local disk. No network (UNC) names, no devices,
// no streams, no folders, no program files.
enum class PathKind { Ok, Missing, Refused };

bool nameAllowed(const std::string& path) {
    if (path.empty() || path.find('\0') != std::string::npos) return false;
    auto sep = [](char c) { return c == '/' || c == '\\'; };
    if (path.size() >= 2 && sep(path[0]) && sep(path[1])) return false;           // a network (UNC) or device name
    const std::size_t dot = path.rfind('.');
    const std::size_t slash = path.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash) || lowerOf(path.substr(dot)) != ".ember") return false;
    std::string stem = lowerOf(path.substr(slash == std::string::npos ? 0 : slash + 1));
    stem = stem.substr(0, stem.size() - 6);
    for (const char* r : {"con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
                          "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"})
        if (stem == r) return false;
#if defined(_WIN32)
    if (path.find(':', 2) != std::string::npos || path.find('"') != std::string::npos) return false;    // alternate data streams
#endif
    return true;
}

PathKind checkPath(const std::string& path) {
    if (!nameAllowed(path)) return PathKind::Refused;
    std::error_code ec;
    const auto st = std::filesystem::status(pathOf(path), ec);
    if (ec || st.type() == std::filesystem::file_type::not_found) return PathKind::Missing;
    return st.type() == std::filesystem::file_type::regular ? PathKind::Ok : PathKind::Refused;
}

} // namespace

// ---- the compiled script ----------------------------------------------------------------------------------------------

struct ScriptRunner::Impl {
    EmberVst3::EmberModule mod;
    std::vector<std::uint8_t> initial;
    int trap {0};
    bool call(ember::context_t& ctx, void* entry, bool two, std::int64_t a, std::int64_t b, std::int64_t budget, std::int64_t* result, std::int64_t& used) noexcept {
        if (!entry) return false;
        // natives that take the audio context refuse any pointer but the one passed in for this call (a script that passes
        // `i + 1` must stop with a plain error, not take the host down)
        ember::ext_audio::ScopedContextGuard guard(two ? reinterpret_cast<const ember::ext_audio::AudioContext*>(a) : nullptr);
        ctx.budget_remaining = budget;
        ctx.call_depth = 0;
        ctx.catch_depth = 0;
        ctx.last_trap = ember::TrapReason::None;
        ctx.has_checkpoint = true;
        if (EMBER_SETJMP(ctx.checkpoint)) {
            ctx.has_checkpoint = false;
            ctx.call_depth = 0; ctx.catch_depth = 0;
            used = budget - ctx.budget_remaining;
            trap = int(ctx.last_trap);
            return false;
        }
        const std::int64_t v = two ? ember::ember_call_i64_i64(entry, &ctx, a, b) : ember::ember_call_void(entry, &ctx);
        ctx.has_checkpoint = false;
        used = budget - ctx.budget_remaining;
        if (result) *result = v;
        return true;
    }
};

ScriptRunner::ScriptRunner() : m_(new Impl) {}
ScriptRunner::~ScriptRunner() = default;

// The compiler keeps a few lazily made global tables (src/types.cpp) that are not safe to start from two threads at once. Two
// plugin instances in one music program each have a worker, so every compile in this module goes through one lock. (Running
// compiled code needs none of it.)
static std::mutex& compileLock() { static std::mutex m; return m; }

std::unique_ptr<ScriptRunner> ScriptRunner::compile(const std::string& source, const std::string& path, std::string& error, int& errorLine, bool* blocked) {
    std::lock_guard<std::mutex> compileGuard(compileLock());
    errorLine = 0;
    if (blocked) *blocked = false;
    if (source.empty()) { error = "THE FILE IS EMPTY"; return nullptr; }
    if (source.size() > kMaxScriptBytes_()) { error = "THE FILE IS TOO BIG"; return nullptr; }
    // Does this host give out executable memory at all? Asked of the memory call itself (one small page, freed at once), so a
    // refusal is told apart from a script whose error text happens to contain a word.
    {
        void* page = ember::alloc_executable(std::vector<std::uint8_t>(16, 0));
        if (!page) { if (blocked) *blocked = true; error = "THIS HOST DOES NOT ALLOW NEW CODE"; return nullptr; }
        ember::free_executable(page);
    }
    std::unique_ptr<ScriptRunner> r(new ScriptRunner);
    std::string e;
    bool ok = false;
    r->m_->mod.untrusted = true;
    try { ok = r->m_->mod.compileSource(source, path, e); }
    catch (const std::exception& x) { e = std::string("compiler error: ") + x.what(); }
    catch (...) { e = "compiler error"; }
    if (!ok) { errorLine = errorLineOf(e); error = plainMessage(e); if (error.empty()) error = "DOES NOT COMPILE"; return nullptr; }
    EmberVst3::EmberModule& m = r->m_->mod;
    if (!m.process_f32) { error = "NO process_f32 FUNCTION"; return nullptr; }
    r->m_->initial = m.globalStorage;
    int named = 0;
    int knob = 0;
    for (const auto& ps : m.declared_params) {
        if (ps.id >= kMaxIds) continue;
        Param p; p.name = ps.title; p.units = ps.units; p.lo = ps.min_value; p.hi = ps.max_value; p.def = ps.default_value;
        p.named = namedKind(ps.title);
        if (p.named == 0) p.knob = knob < int(kKnobCount) ? knob++ : -1;
        (void)named;
        r->params_.resize(std::max<std::size_t>(r->params_.size(), std::size_t(ps.id) + 1));
        r->params_[ps.id] = p;
    }
    // gaps (ids not declared) stay default-constructed
    return r;
}

bool ScriptRunner::hasF64() const noexcept { return m_->mod.process_f64 != nullptr; }
int ScriptRunner::lastTrap() const noexcept { return m_->trap; }
const char* ScriptRunner::lastTrapText() const noexcept { return trapText(m_->trap); }

bool ScriptRunner::process32(ember::ext_audio::AudioContext& c, std::int64_t frames) noexcept {
    return m_->call(m_->mod.process_context, reinterpret_cast<void*>(m_->mod.process_f32), true, reinterpret_cast<std::int64_t>(&c), frames,
                    frames * kBudgetPerSample + kBudgetBase, nullptr, used_);
}
bool ScriptRunner::process64(ember::ext_audio::AudioContext& c, std::int64_t frames) noexcept {
    return m_->call(m_->mod.process_context, reinterpret_cast<void*>(m_->mod.process_f64), true, reinterpret_cast<std::int64_t>(&c), frames,
                    frames * kBudgetPerSample + kBudgetBase, nullptr, used_);
}
int ScriptRunner::latency() noexcept {
    if (!m_->mod.get_latency) return 0;
    std::int64_t r = 0, used = 0;
    if (!m_->call(m_->mod.report_context, reinterpret_cast<void*>(m_->mod.get_latency), false, 0, 0, 200000, &r, used)) return 0;
    return r < 0 ? 0 : r > 1000000 ? 1000000 : int(r);
}
void ScriptRunner::reset() noexcept {
    if (!m_->initial.empty() && m_->initial.size() == m_->mod.globalStorage.size()) std::memcpy(m_->mod.globalStorage.data(), m_->initial.data(), m_->initial.size());
}

void ScriptRunner::values(const double* sp, bool eco, float* out) const noexcept {
    for (std::size_t i = 0; i < params_.size() && i < std::size_t(kMaxIds); ++i) {
        const Param& p = params_[i];
        double v = p.def;
        const double lo = p.lo, hi = p.hi;
        switch (p.named) {
        case 1: v = sp[kOrdCutoff]; break;
        case 2: v = sp[kOrdReso] * 0.01; break;
        case 3: v = sp[kOrdDrive] * 0.01; break;
        case 4: v = sp[kOrdLevel]; break;
        case 5: v = eco ? 0.0 : 1.0; break;
        case 6: v = 0.0; break;
        default:
            if (p.knob >= 0) {
                const double t = std::min(1.0, std::max(0.0, sp[kOrdKnob1 + p.knob] * 0.01));
                v = (p.units == "Hz" && lo > 0) ? lo * std::pow(hi / lo, t) : lo + t * (hi - lo);
            }
            break;
        }
        out[i] = float(std::min<double>(std::max<double>(v, lo), hi));
    }
}

bool ScriptRunner::trial(double rate, std::string& why, double& unitsPerSample, double& loadOut) {
    using ember::ext_audio::AudioContext;
    constexpr int kBlock = 480;
    std::vector<float> in(2 * kBlock), out(2 * kBlock);
    float* ip[2] = {in.data(), in.data() + kBlock};
    float* op[2] = {out.data(), out.data() + kBlock};
    float pv[kMaxIds] = {};
    double worst = 0, worstLoad = 0;
    std::uint32_t rng = 12345;
    const double blockSeconds = double(kBlock) / rate;
    auto fill = [&](int kind) {
        for (int i = 0; i < 2 * kBlock; ++i) {
            rng = rng * 1664525u + 1013904223u;
            const float noise = float(std::int32_t(rng) / 2147483648.0f);
            in[std::size_t(i)] = kind == 0 ? noise * 0.5f : kind == 1 ? 0.0f : ((i % kBlock) / 24 % 2 ? 0.99f : -0.99f);
        }
    };
    // countLoad: the time of this run counts toward the trial's load. The trial judges a script at its CHEAPEST quality (a script with a quality
    // knob must at least keep up at the low end: a filter that is twice as dear at its high quality is held to time only while it plays at it).
    auto runBlocks = [&](int kind, int blocks, const char* what, bool countLoad = true) -> bool {
        double best = 1e9;                      // the best block of this run: a busy machine makes blocks slower, never faster
        for (int b = 0; b < blocks; ++b) {
            fill(kind);
            AudioContext c;
            c.sample_rate = std::int64_t(rate); c.block_size = kBlock; c.num_input_channels = 2; c.num_output_channels = 2;
            c.input_buffer_ptr = reinterpret_cast<std::int64_t>(ip); c.output_buffer_ptr = reinterpret_cast<std::int64_t>(op);
            c.sample_precision = 32; c.parameter_count = std::int64_t(params_.size()); c.parameter_values_ptr = reinterpret_cast<std::int64_t>(pv);
            const double tb0 = workSeconds();
            const bool okb = process32(c, kBlock);
            best = std::min(best, (workSeconds() - tb0) / blockSeconds);
            if (!okb) { why = std::string(lastTrapText()) + " (" + what + ")"; return false; }
            worst = std::max(worst, double(used_) / kBlock);
            for (int i = 0; i < 2 * kBlock; ++i) {
                const float y = out[std::size_t(i)];
                if (!std::isfinite(y) || std::fabs(y) > 1000.0f) { why = std::string("THE OUTPUT BLEW UP (") + what + ")"; return false; }
            }
        }
        if (countLoad) worstLoad = std::max(worstLoad, best);
        return true;
    };
    const int lat = latency();
    if (lat > kMaxScriptLatency) { why = "REPORTS " + std::to_string(lat) + " SAMPLES OF LATENCY: A SLOT HAS " + std::to_string(kMaxScriptLatency); return false; }
    // one parameter set from the slot's neutral values, then each declared parameter at its two ends, then everything high
    double sp[kSlotParamCount] = {};
    sp[kOrdCutoff] = 1000; sp[kOrdReso] = 20; sp[kOrdLevel] = 0;
    for (int k = 0; k < int(kKnobCount); ++k) sp[kOrdKnob1 + k] = 30;
    values(sp, true, pv);
    reset();
    if (!runBlocks(0, 6, "noise")) return false;
    if (!runBlocks(1, 3, "silence")) return false;
    for (std::size_t i = 0; i < params_.size() && i < std::size_t(kMaxIds); ++i) {
        const float save = pv[i];
        for (int end = 0; end < 2; ++end) {
            pv[i] = end ? params_[i].hi : params_[i].lo;
            if (!runBlocks(0, 2, "a knob at its end", !(end && params_[i].named == 5))) return false;
        }
        pv[i] = save;
    }
    for (std::size_t i = 0; i < params_.size() && i < std::size_t(kMaxIds); ++i) pv[i] = params_[i].named == 5 ? params_[i].lo : params_[i].hi;
    if (!runBlocks(2, 6, "a loud square at full settings")) return false;
    for (std::size_t i = 0; i < params_.size() && i < std::size_t(kMaxIds); ++i) pv[i] = params_[i].hi;
    if (!runBlocks(2, 3, "a loud square at full settings and the high quality", false)) return false;
    unitsPerSample = worst;
    loadOut = worstLoad;
    if (worst > kMaxUnitsPerSample) { why = "TOO SLOW: " + std::to_string(int(worst)) + " UNITS A SAMPLE, THE LIMIT IS " + std::to_string(int(kMaxUnitsPerSample)); return false; }
    if (worstLoad > kTrialMaxLoad) {
        why = "TOO SLOW: A BLOCK TAKES " + std::to_string(int(worstLoad * 100 + 0.5)) + " PERCENT OF THE TIME IT LASTS AT " + std::to_string(int(rate)) + " HZ, THE LIMIT IS " + std::to_string(int(kTrialMaxLoad * 100)) + " PERCENT";
        return false;
    }
    reset();
    return true;
}

// ---- the host ------------------------------------------------------------------------------------------------------------

ScriptHost::ScriptHost() {}

void ScriptHost::shutdown() {
    quit_.store(true);
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

ScriptHost::~ScriptHost() {
    shutdown();
    for (auto& s : slots_) {
        delete s.pending.exchange(nullptr);
        for (auto& r : s.ring) delete r.exchange(nullptr);
    }
}

void ScriptHost::start() {
    if (started_) return;
    started_ = true;
    worker_ = std::thread([this] { workerMain(); });
}

void ScriptHost::wake() { { std::lock_guard<std::mutex> g(mu_); kick_.store(true); } cv_.notify_all(); }

void ScriptHost::workerMain() {
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait_for(lk, std::chrono::milliseconds(std::max(1, pollMs_.load())), [&] { return quit_.load() || kick_.load(); });
            kick_.store(false);
        }
        if (quit_.load()) break;
        // nothing a file, a path or a low memory can throw may end the host program: the pass is skipped, the next one tries again
        try { pass(); } catch (...) {}
        passes_.fetch_add(1);
    }
}

void ScriptHost::pass() {
    for (int s = 0; s < kSlots; ++s) { drainRing(slots_[std::size_t(s)]); passSlot(s); }
}

void ScriptHost::drainRing(Slot& s) {
    for (;;) {
        const unsigned t = s.ringTail.load(std::memory_order_relaxed);
        if (t == s.ringHead.load(std::memory_order_acquire)) break;
        ScriptRunner* r = s.ring[t % s.ring.size()].exchange(nullptr);
        s.ringTail.store(t + 1, std::memory_order_release);
        delete r;
        std::lock_guard<std::mutex> g(mu_);
        ++counters_.retired;
    }
}

void ScriptHost::giveBack(int slot, ScriptRunner* r) noexcept {
    if (!r) return;
    Slot& s = slots_[std::size_t(slot)];
    const unsigned h = s.ringHead.load(std::memory_order_relaxed);
    if (h - s.ringTail.load(std::memory_order_acquire) >= s.ring.size()) return;     // full: the runner is kept alive by being leaked, never freed here
    s.ring[h % s.ring.size()].store(r, std::memory_order_release);
    s.ringHead.store(h + 1, std::memory_order_release);
}

ScriptRunner* ScriptHost::take(int slot) noexcept {
    if (slot < 0 || slot >= kSlots) return nullptr;
    return slots_[std::size_t(slot)].pending.exchange(nullptr, std::memory_order_acq_rel);
}

void ScriptHost::reportStopped(int slot, const char* why) noexcept {
    if (slot < 0 || slot >= kSlots) return;
    Slot& s = slots_[std::size_t(slot)];
    stopWhy_[std::size_t(slot)].store(why, std::memory_order_release);
    s.stoppedFlag.store(true, std::memory_order_release);
    bump(s);
}

void ScriptHost::setState(Slot& s, ScriptInfo::State st, const std::string& msg, int line) {
    s.state = st; s.message = msg; s.errorLine = line;
    bump(s);
}

bool ScriptHost::compileAndPublish(int slot, const std::string& source, bool fromFile) {
    Slot& s = slots_[std::size_t(slot)];
    std::string path;
    { std::lock_guard<std::mutex> g(mu_); path = s.path; }
    const auto t0 = std::chrono::steady_clock::now();
    std::string err; int line = 0;
    bool blocked = false;
    auto r1 = ScriptRunner::compile(source, path, err, line, &blocked);
    { std::lock_guard<std::mutex> g(mu_); ++counters_.compiles; }
    auto reject = [&](const std::string& msg, int ln) {
            std::lock_guard<std::mutex> g(mu_);
        ++counters_.rejected;
        s.rejected = source;
        s.errorSource = fromFile ? source : std::string();
        setState(s, ScriptInfo::Error, msg, ln);
    };
    if (!r1) {
        // a refusal by the system to give executable memory reads as such (told by the memory call, not by the error text)
        if (blocked) { std::lock_guard<std::mutex> g(mu_); s.rejected = source; setState(s, ScriptInfo::Blocked, "THIS HOST DOES NOT ALLOW NEW CODE"); return false; }
        reject(err, line);
        return false;
    }
    double units = 0, load = 0;
    std::string why;
    { std::lock_guard<std::mutex> g(mu_); ++counters_.trialsRun; }
    if (!r1->trial(rate_.load(), why, units, load)) { reject(why, 0); return false; }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::string err2; int line2 = 0;
    auto r2 = ScriptRunner::compile(source, path, err2, line2);       // the copy the audio thread gets
    if (!r2) { reject(err2, line2); return false; }
    std::vector<ScriptParamInfo> pinfo;
    for (const auto& p : r1->params()) {
        ScriptParamInfo q; q.name = p.name; q.units = p.units; q.lo = p.lo; q.hi = p.hi; q.def = p.def; q.knob = p.knob;
        if (!p.name.empty()) pinfo.push_back(q);
    }
    r1->reset();
    r2->lat = r1->latency();
    r2->ver = s.verSeq + 1;
    r2->conv.assign(std::size_t(2) * 4096, 0.0f);
    ScriptRunner* old = s.pending.exchange(r2.release(), std::memory_order_acq_rel);
    delete old;                                                      // never taken: nobody else has seen it
    {
        std::lock_guard<std::mutex> g(mu_);
        s.probe = std::move(r1);
        s.live = source;
        s.rejected.clear(); s.errorSource.clear();
        s.savedAt = long(std::time(nullptr));
        s.compileMs = ms; s.cost = units; s.load = load; s.params = pinfo;
        ++s.verSeq;
        ++counters_.published;
        s.stoppedFlag.store(false); stopWhy_[std::size_t(slot)].store(nullptr);
        if (s.freshAttach && fromFile) { s.defaultsDue = true; s.freshAttach = false; }
        setState(s, ScriptInfo::Live, "");
        // Still inside the lock: once the page can read the new number, the sound can take the new version too. Stored after the lock, a
        // worker paused in between left the old script playing under the new one's name.
        s.version.store(s.verSeq, std::memory_order_release);
    }
    return true;
}

void ScriptHost::passSlot(int slot) {
    Slot& s = slots_[std::size_t(slot)];
    std::string path, projectSrc;
    bool attached;
    bool askRepublish = s.republish.exchange(false);
    {
        std::lock_guard<std::mutex> g(mu_);
        attached = s.attached; path = s.path;
        projectSrc.swap(s.projectPending);
    }
    if (!attached) return;
    if (!projectSrc.empty()) {
        if (compileAndPublish(slot, projectSrc, false)) {
            std::lock_guard<std::mutex> g(mu_);
            s.projectLoaded = true; s.fileSeen = false;
        } else { std::lock_guard<std::mutex> g(mu_); s.projectLoaded = true; }
    } else if (askRepublish) {
        std::string live;
        { std::lock_guard<std::mutex> g(mu_); live = s.live; }
        if (!live.empty()) compileAndPublish(slot, live, false);
    }
    if (path.empty()) return;
    const PathKind pk = checkPath(path);
    if (pk == PathKind::Refused) {
        std::lock_guard<std::mutex> g(mu_);
        const char* msg = "ONLY A .EMBER FILE CAN BE A SCRIPT";
        if (s.state != ScriptInfo::Error || s.message != msg || s.errorLine != 0) setState(s, ScriptInfo::Error, msg);
        return;
    }
    bool ok = pk == PathKind::Ok;
    std::string content = ok ? slurp(path, ok, kMaxScriptBytes_()) : std::string();
    if (!ok) {
        std::lock_guard<std::mutex> g(mu_);
        if (!s.live.empty() && s.state != ScriptInfo::Missing && s.state != ScriptInfo::Blocked) setState(s, ScriptInfo::Missing, "FILE NOT FOUND: THE PROJECT'S COPY IS PLAYING");
        else if (s.live.empty() && s.state != ScriptInfo::Missing) setState(s, ScriptInfo::Missing, "FILE NOT FOUND");
        return;
    }
    if (content.size() > kMaxScriptBytes_()) {
        std::lock_guard<std::mutex> g(mu_);
        if (s.state != ScriptInfo::Error || s.message != "THE FILE IS TOO BIG") setState(s, ScriptInfo::Error, "THE FILE IS TOO BIG");
        return;
    }
    std::string live, rejected, lastRead;
    bool awaiting, firstCheck;
    {
        std::lock_guard<std::mutex> g(mu_);
        live = s.live; rejected = s.rejected; lastRead = s.lastRead; awaiting = s.awaitingChoice;
        firstCheck = s.projectLoaded && !s.fileSeen;
        s.fileSeen = true;
    }
    if (firstCheck && !live.empty() && content != live) {
        std::lock_guard<std::mutex> g(mu_);
        s.awaitingChoice = true; s.lastRead = content;
        setState(s, ScriptInfo::Changed, "THE FILE CHANGED SINCE THE PROJECT WAS SAVED");
        return;
    }
    if (awaiting) {
        if (content == live) { std::lock_guard<std::mutex> g(mu_); s.awaitingChoice = false; setState(s, ScriptInfo::Live, ""); }
        return;
    }
    if (content == live) {
        std::lock_guard<std::mutex> g(mu_);
        s.lastRead = content;
        if (s.state == ScriptInfo::Missing || s.state == ScriptInfo::Error) setState(s, ScriptInfo::Live, "");
        return;
    }
    if (content != lastRead) { std::lock_guard<std::mutex> g(mu_); s.lastRead = content; return; }     // wait for a second read that agrees
    if (content == rejected) return;                                                                    // tried, failed, not changed since
    compileAndPublish(slot, content, true);
}

void ScriptHost::attach(int slot, const std::string& path, const std::string& projectSource, bool chosenByPlayer) {
    if (slot < 0 || slot >= kSlots) return;
    {
        std::lock_guard<std::mutex> g(mu_);
        Slot& s = slots_[std::size_t(slot)];
        s.path = path; s.attached = true; s.pathChosen = chosenByPlayer;
        s.lastRead.clear(); s.rejected.clear(); s.errorSource.clear(); s.awaitingChoice = false; s.fileSeen = false; s.projectLoaded = false;
        s.projectPending = projectSource;
        s.freshAttach = projectSource.empty(); s.defaultsDue = false;
        if (projectSource.empty()) { s.live.clear(); s.state = ScriptInfo::None; s.message.clear(); }
        bump(s);
    }
    start();
    wake();
}

void ScriptHost::detach(int slot) {
    if (slot < 0 || slot >= kSlots) return;
    std::lock_guard<std::mutex> g(mu_);
    Slot& s = slots_[std::size_t(slot)];
    s.attached = false; s.path.clear();
    bump(s);
}

std::string ScriptHost::path(int slot) const { std::lock_guard<std::mutex> g(mu_); return slots_[std::size_t(slot)].path; }
std::string ScriptHost::projectSource(int slot) const { std::lock_guard<std::mutex> g(mu_); return slots_[std::size_t(slot)].live; }

ScriptInfo ScriptHost::info(int slot) const {
    ScriptInfo i;
    if (slot < 0 || slot >= kSlots) return i;
    std::lock_guard<std::mutex> g(mu_);
    const Slot& s = slots_[std::size_t(slot)];
    i.state = s.state; i.path = s.path; i.source = s.live; i.message = s.message; i.errorLine = s.errorLine; i.errorSource = s.errorSource;
    const std::size_t sl = s.path.find_last_of("/\\");
    i.name = s.path.empty() ? std::string() : s.path.substr(sl == std::string::npos ? 0 : sl + 1);
    i.savedAt = s.savedAt; i.compileMs = s.compileMs; i.costUnits = s.cost; i.load = s.load; i.version = s.verSeq; i.params = s.params;
    if (s.stoppedFlag.load(std::memory_order_acquire)) {
        const char* why = stopWhy_[std::size_t(slot)].load(std::memory_order_acquire);
        i.state = ScriptInfo::Stopped; i.message = why ? why : "THE SCRIPT STOPPED";
    }
    return i;
}

bool ScriptHost::takeDefaultsDue(int slot) {
    if (slot < 0 || slot >= kSlots) return false;
    std::lock_guard<std::mutex> g(mu_);
    const bool d = slots_[std::size_t(slot)].defaultsDue;
    slots_[std::size_t(slot)].defaultsDue = false;
    return d;
}

ScriptCounters ScriptHost::counters() const { std::lock_guard<std::mutex> g(mu_); return counters_; }

bool ScriptHost::pokeNow() {
    const std::uint64_t p0 = passes_.load();
    start();
    for (int k = 0; k < 2000; ++k) {
        wake();
        if (passes_.load() >= p0 + 2) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

bool ScriptHost::waitIdle(int timeoutMs) {
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < timeoutMs) {
        const std::uint64_t p0 = passes_.load();
        while (passes_.load() < p0 + 2) { wake(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() > timeoutMs) return false; }
        return true;
    }
    return false;
}

bool ScriptHost::measure(int slot, const double* slotPlain, bool eco, double rate, CurveData& out) {
    out = CurveData();
    if (slot < 0 || slot >= kSlots) return false;
    std::lock_guard<std::mutex> g(mu_);
    Slot& s = slots_[std::size_t(slot)];
    if (!s.probe) return false;
    ScriptRunner& r = *s.probe;
    r.reset();
    float pv[kMaxIds] = {};
    r.values(slotPlain, eco, pv);
    const double rt = std::min(rate, 48000.0);
    const std::size_t np = r.params().size();
    BlockRunner run = [&](const float* in, float* o, int frames) {
        const float* ip[1] = {in};
        float* op[1] = {o};
        ember::ext_audio::AudioContext c;
        c.sample_rate = std::int64_t(rt); c.block_size = frames; c.num_input_channels = 1; c.num_output_channels = 1;
        c.input_buffer_ptr = reinterpret_cast<std::int64_t>(ip); c.output_buffer_ptr = reinterpret_cast<std::int64_t>(op);
        c.sample_precision = 32; c.parameter_count = std::int64_t(np); c.parameter_values_ptr = reinterpret_cast<std::int64_t>(pv);
        return r.process32(c, frames);
    };
    const bool ok = measureResponse(run, rt, out);
    r.reset();
    return ok;
}

// ---- files and the editor -------------------------------------------------------------------------------------------------

std::string ScriptHost::templateSource() {
    return
        "// My filter: a small low pass to start from. Change it, save the file, and hear it\n"
        "// within a quarter of a second. If it has a mistake the last good version keeps\n"
        "// playing and the CODE page shows the line.\n"
        "//\n"
        "// Every @param line is a knob. Cutoff, Resonance, Drive and Output are tied to the\n"
        "// plugin's own knobs; any other name goes to KNOB 1 to 8, in the order written here.\n"
        "// Renaming or reordering @param lines moves automation, as in any program.\n"
        "\n"
        "global lp_z: f64[8] = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0];\n"
        "\n"
        "@param(0, \"Cutoff\", 20.0, 20000.0, 1000.0, \"Hz\")\n"
        "@param(1, \"Output\", -24.0, 12.0, 0.0, \"dB\")\n"
        "@param(2, \"Edge\", 0.0, 1.0, 0.0, \"\")\n"
        "@realtime\n"
        "fn process_f32(ctx: i64, frames: i64) -> void { lp_run(ctx, frames, 0); }\n"
        "\n"
        "@realtime\n"
        "fn process_f64(ctx: i64, frames: i64) -> void { lp_run(ctx, frames, 1); }\n"
        "\n"
        "fn get_latency() -> i64 { return 0; }\n"
        "fn get_tail() -> i64 { return 0; }\n"
        "\n"
        "// one-pole low pass; Edge adds a little of the sound that the filter took away\n"
        "@realtime\n"
        "fn lp_run(ctx: i64, frames: i64, wide: i64) -> void {\n"
        "    let rate: f64 = audio_get_sample_rate(ctx) as f64;\n"
        "    let cutoff: f64 = audio_get_parameter(ctx, 0) as f64;\n"
        "    let gain_db: f64 = audio_get_parameter(ctx, 1) as f64;\n"
        "    let edge: f64 = audio_get_parameter(ctx, 2) as f64;\n"
        "    let channels: i64 = audio_get_num_input_channels(ctx);\n"
        "    let a: f64 = 6.283185307179586 * cutoff / rate;\n"
        "    let mut k: f64 = a / (1.0 + a);\n"
        "    if (k > 0.99) { k = 0.99; }\n"
        "    let gain: f64 = 1.0 + gain_db * 0.115;\n"
        "    let mut i: i64 = 0;\n"
        "    while (i < frames) {\n"
        "        let mut ch: i64 = 0;\n"
        "        while (ch < channels && ch < 8) {\n"
        "            let mut x: f64 = 0.0;\n"
        "            if (wide == 1) { x = audio_load_sample_f64(ctx, ch, i); } else { x = audio_load_sample(ctx, ch, i) as f64; }\n"
        "            lp_z[ch] = lp_z[ch] + (x - lp_z[ch]) * k;\n"
        "            let y: f64 = (lp_z[ch] + edge * (x - lp_z[ch])) * gain;\n"
        "            if (wide == 1) { audio_store_sample_f64(ctx, ch, i, y); } else { audio_store_sample(ctx, ch, i, y as f32); }\n"
        "            ch = ch + 1;\n"
        "        }\n"
        "        i = i + 1;\n"
        "    }\n"
        "}\n";
}

namespace {
std::string uniquePath(const std::string& folder, const std::string& stem) {
    namespace fs = std::filesystem;
    for (int n = 1; n < 1000; ++n) {
        const std::string name = n == 1 ? stem + ".ember" : stem + "_" + std::to_string(n) + ".ember";
        if (!fs::exists(pathOf(folder) / name)) return utf8Of(pathOf(folder) / name);
    }
    return {};
}
}

void ScriptHost::launch(const std::string& path, const std::string& logFile) {
    // Only a plain *.ember file is ever handed to an editor, and always to a text editor: never "open" on a path, which on
    // Windows would run an .exe or .bat that a saved project had named.
    if (checkPath(path) != PathKind::Ok) return;
    if (!logFile.empty()) { std::ofstream f(pathOf(logFile), std::ios::app); f << path << "\n"; return; }
#if defined(_WIN32)
    // Notepad by its full path from the Windows folder (never found by a search that could include the host's own folder), and the wide
    // call, so a user name with letters outside the ANSI page still opens.
    auto wide = [](const std::string& u) { std::wstring w(u.size() + 1, L'\0'); const int n = MultiByteToWideChar(CP_UTF8, 0, u.c_str(), -1, &w[0], int(w.size())); w.resize(n > 0 ? std::size_t(n - 1) : 0); return w; };
    wchar_t winDir[MAX_PATH] = {};
    const UINT wl = GetWindowsDirectoryW(winDir, MAX_PATH);
    if (wl == 0 || wl >= MAX_PATH) return;
    const std::wstring notepad = std::wstring(winDir) + L"\\notepad.exe";
    const std::wstring arg = L"\"" + wide(path) + L"\"";
    ShellExecuteW(nullptr, L"open", notepad.c_str(), arg.c_str(), nullptr, SW_SHOWNORMAL);
#else
    std::string q = "'";
    for (char c : path) { if (c == '\'') q += "'\\''"; else q += c; }
    q += "'";
#if defined(__APPLE__)
    const std::string cmd = "open -t " + q + " >/dev/null 2>&1 &";     // -t: the default text editor
#else
    const std::string cmd = "xdg-open " + q + " >/dev/null 2>&1 &";
#endif
    (void)!std::system(cmd.c_str());
#endif
}

std::string ScriptHost::editCopy(int slot, const std::string& folder, const std::string& baseName, const std::string& source) {
    if (slot < 0 || slot >= kSlots) return {};
    std::string log;
    { std::lock_guard<std::mutex> g(mu_); log = launcherLog_; }
    std::error_code ec;
    // a script whose file went missing: put its project copy back where it was
    {
        std::string p, live; ScriptInfo::State st; bool chosen;
        { std::lock_guard<std::mutex> g(mu_); p = slots_[std::size_t(slot)].path; live = slots_[std::size_t(slot)].live; st = slots_[std::size_t(slot)].state; chosen = slots_[std::size_t(slot)].pathChosen; }
        // only a path the player made or picked in this session is written to; one that came out of a saved project is not
        if (st == ScriptInfo::Missing && chosen && nameAllowed(p) && !live.empty()) {
            std::filesystem::create_directories(pathOf(p).parent_path(), ec);
            std::ofstream(pathOf(p), std::ios::binary | std::ios::trunc) << live;
            launch(p, log);
            wake();
            return p;
        }
    }
    if (folder.empty()) return {};
    std::filesystem::create_directories(pathOf(folder), ec);
    if (ec) return {};
    const std::string p = uniquePath(folder, "my_" + lowerOf(baseName));
    if (p.empty()) return {};
    { std::ofstream f(pathOf(p), std::ios::binary | std::ios::trunc); f << source; if (!f) return {}; }
    attach(slot, p, "", true);
    launch(p, log);
    return p;
}

std::string ScriptHost::newFromTemplate(int slot, const std::string& folder) {
    if (slot < 0 || slot >= kSlots || folder.empty()) return {};
    std::string log;
    { std::lock_guard<std::mutex> g(mu_); log = launcherLog_; }
    std::error_code ec;
    std::filesystem::create_directories(pathOf(folder), ec);
    if (ec) return {};
    const std::string p = uniquePath(folder, "my_script");
    if (p.empty()) return {};
    { std::ofstream f(pathOf(p), std::ios::binary | std::ios::trunc); f << templateSource(); if (!f) return {}; }
    attach(slot, p, "", true);
    launch(p, log);
    return p;
}

void ScriptHost::useFile(int slot) {
    if (slot < 0 || slot >= kSlots) return;
    { std::lock_guard<std::mutex> g(mu_); Slot& s = slots_[std::size_t(slot)]; s.awaitingChoice = false; s.rejected.clear(); s.lastRead.clear(); bump(s); }
    wake();
}

void ScriptHost::keepThis(int slot) {
    if (slot < 0 || slot >= kSlots) return;
    std::string p;
    { std::lock_guard<std::mutex> g(mu_); p = slots_[std::size_t(slot)].path; }
    bool ok = checkPath(p) == PathKind::Ok;
    const std::string content = ok ? slurp(p, ok, kMaxScriptBytes_()) : std::string();
    std::lock_guard<std::mutex> g(mu_);
    Slot& s = slots_[std::size_t(slot)];
    s.awaitingChoice = false; s.rejected = ok ? content : std::string();
    setState(s, ScriptInfo::Live, "");
}

void ScriptHost::openInEditor(int slot) {
    if (slot < 0 || slot >= kSlots) return;
    std::string p, log;
    { std::lock_guard<std::mutex> g(mu_); p = slots_[std::size_t(slot)].path; log = launcherLog_; }
    if (!p.empty()) launch(p, log);
}

} // namespace fp
