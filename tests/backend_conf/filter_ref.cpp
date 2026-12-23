// filter_ref - the native reference for the wasm filter comparison (docs/planning/plan_WASM_BACKEND.md section 8.2).
//
// Runs one filter through the wrapper's own compile path (the x64 or aarch64 JIT with the audio recipe) over a fixed scene and
// writes everything the node harness needs to replay the same run in WebAssembly:
//   <prefix>.in      the f32 input
//   <prefix>.params  per block: the parameter vector as f32 (blocks x count)
//   <prefix>.out     the f32 output
//   <prefix>.libm    every call of tan/exp/log the script made: u32 function id (0 tan, 1 exp, 2 log), u32 0, u64 argument bits, u64 result bits
//   <prefix>.json    frames, block, params, flush setting, the FNV-1a hash of the output
// The libm calls are recorded by wrapping the three bundled musl functions the natives call (ember_musl_tan, _exp, _log).
//
//   filter_ref --script F --quality Q --frames N --block B --scene S --ftz 0|1 --prefix P
#include "audio_pipeline.hpp"
#include "denormal_guard.hpp"
#include "thin_interp.hpp"
#include "store_context.hpp"
#include "wasm_build.hpp"
#include <chrono>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <vector>

namespace {
struct LibmRec { std::uint32_t fn, pad; std::uint64_t arg, res; };
std::vector<LibmRec> g_rec;
bool g_recording = false;

std::uint64_t bits(double d) { std::uint64_t u; std::memcpy(&u, &d, 8); return u; }

void record(int id, double x, double r) {
    if (g_recording) g_rec.push_back({std::uint32_t(id), 0, bits(x), bits(r)});
}
}  // namespace

// The natives of Math call the bundled musl functions (GA-POCKET-08), which are renamed ember_musl_*; the link of this
// executable wraps them (-Wl,--wrap, see CMakeLists.txt), so every call lands here and then goes on to the real function.
extern "C" {
double __real_ember_musl_tan(double);
double __real_ember_musl_exp(double);
double __real_ember_musl_log(double);
double __wrap_ember_musl_tan(double x) { const double r = __real_ember_musl_tan(x); record(0, x, r); return r; }
double __wrap_ember_musl_exp(double x) { const double r = __real_ember_musl_exp(x); record(1, x, r); return r; }
double __wrap_ember_musl_log(double x) { const double r = __real_ember_musl_log(x); record(2, x, r); return r; }
}

namespace {
std::uint64_t fnv(std::uint64_t h, const void* p, std::size_t n) {
    const unsigned char* b = static_cast<const unsigned char*>(p);
    for (std::size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}

// the same signal as tools/filter_bench: a saw bass line plus a little noise
std::vector<float> make_signal(std::int64_t n, std::int64_t rate) {
    std::vector<float> s;
    s.resize(std::size_t(n));
    std::uint32_t rng = 12345u;
    double ph = 0.0;
    const double pat[8] = {55.0, 55.0, 110.0, 82.41, 98.0, 55.0, 73.42, 65.41};
    const std::int64_t step = rate / 8;
    for (std::int64_t i = 0; i < n; ++i) {
        const double f0 = pat[(i / step) % 8];
        ph += f0 / double(rate);
        ph -= std::floor(ph);
        rng = rng * 1664525u + 1013904223u;
        const double noise = (double(rng >> 8) / 8388608.0 - 1.0) * 0.02;
        s[std::size_t(i)] = float(0.4 * (2.0 * ph - 1.0) + noise);
    }
    return s;
}

// Scene 1: the cutoff jumps every block (a moving cutoff), with the other knobs moving more slowly, and Quality flipping for a tenth of the run.
void automate(const EmberVst3::ProcessPlan& plan, std::vector<float>& params, float base_q, std::int64_t bi, std::int64_t blocks) {
    static const float cut[8] = {200.f, 350.f, 900.f, 2500.f, 6000.f, 1500.f, 400.f, 12000.f};
    for (const auto& p : plan.params) {
        float& v = params[std::size_t(p.id)];
        const std::string t = p.title;
        if (t == "Cutoff") v = cut[bi % 8];
        else if (t == "Resonance") v = float(0.2 + 0.8 * double((bi / 3) % 5) / 4.0) * p.max_value;
        else if (t == "Drive") v = float(((bi / 7) % 4)) / 3.0f;
        else if (t == "Mode") { const float m = float((bi * 4 / std::max<std::int64_t>(blocks, 1)) % 4); v = m > p.max_value ? p.max_value : m; }
        else if (t == "Character" || t == "Comp" || t == "Morph" || t == "Thin") v = float(((bi / 5) % 3)) / 2.0f;
        else if (t == "Output") v = -6.0f * float((bi / 11) % 3);
        else if (t == "Quality") v = (bi * 10 / std::max<std::int64_t>(blocks, 1) == 5) ? 1.0f - base_q : base_q;
    }
}

void write_file(const std::string& path, const void* p, std::size_t n) {
    if (std::FILE* f = std::fopen(path.c_str(), "wb")) { std::fwrite(p, 1, n, f); std::fclose(f); }
    else { std::fprintf(stderr, "filter_ref: cannot write %s\n", path.c_str()); std::exit(3); }
}
bool run_block(EmberVst3::ProcessPlan& plan, std::vector<float>& in, std::vector<float>& out, std::vector<double>& in64, std::vector<double>& out64,
               std::int64_t off, std::int64_t n, std::int64_t rate, bool f64, const std::vector<float>& params) {
    float* inp[1] = {in.data() + off};
    float* outp[1] = {out.data() + off};
    double* inp64[1] = {in64.data() + off};
    double* outp64[1] = {out64.data() + off};
    ember::ext_audio::AudioContext ctx;
    ctx.sample_rate = rate;
    ctx.block_size = n;
    ctx.num_input_channels = 1;
    ctx.num_output_channels = 1;
    ctx.input_buffer_ptr = f64 ? reinterpret_cast<std::int64_t>(inp64) : reinterpret_cast<std::int64_t>(inp);
    ctx.output_buffer_ptr = f64 ? reinterpret_cast<std::int64_t>(outp64) : reinterpret_cast<std::int64_t>(outp);
    ctx.sample_precision = f64 ? 64 : 32;
    ctx.parameter_count = std::int64_t(params.size());
    ctx.parameter_values_ptr = reinterpret_cast<std::int64_t>(params.data());
    return f64 ? plan.processF64(ctx, n, params.data(), params.size()) : plan.processF32(ctx, n, params.data(), params.size());
}
}  // namespace

int main(int argc, char** argv) {
    std::string script, prefix = "ref", opts;
    std::int64_t interp_frames = 0, cont = 0;
    bool f64 = false;
    int quality = 1, scene = 1, ftz = 0;
    std::int64_t frames = 48000, block = 128, rate = 48000;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--script") script = next();
        else if (a == "--quality") quality = std::atoi(next());
        else if (a == "--frames") frames = std::atoll(next());
        else if (a == "--block") block = std::atoll(next());
        else if (a == "--scene") scene = std::atoi(next());
        else if (a == "--ftz") ftz = std::atoi(next());
        else if (a == "--prefix") prefix = next();
        else if (a == "--opts") opts = next();
        else if (a == "--interp") interp_frames = std::atoll(next());
        else if (a == "--cont") cont = std::atoll(next());   // frames to continue after saving the state
        else if (a == "--f64") f64 = true;                 // run process_f64 on double buffers
        else { std::fprintf(stderr, "filter_ref: unknown argument %s\n", a.c_str()); return 2; }
    }
    if (script.empty()) { std::fprintf(stderr, "usage: filter_ref --script F [--quality Q] [--frames N] [--block B] [--scene 0|1] [--ftz 0|1] --prefix P\n"); return 2; }
    if (!opts.empty()) {
        std::string err;
        if (!EmberVst3::parse_audio_jit_options(opts, EmberVst3::audio_jit_options(), err)) { std::fprintf(stderr, "filter_ref: %s\n", err.c_str()); return 2; }
    }
    const std::string src = EmberVst3::readTextFile(script);
    if (src.empty()) { std::fprintf(stderr, "filter_ref: cannot read %s\n", script.c_str()); return 2; }
    std::string err;
    auto plan = EmberVst3::ProcessPlan::compileSingleScript(src, script, 8192, 2, err);
    if (!plan) { std::fprintf(stderr, "filter_ref: %s\n", err.c_str()); return 3; }

    int maxid = -1;
    for (const auto& p : plan->params) maxid = std::max<int>(maxid, int(p.id));
    std::vector<float> params(std::size_t(maxid + 1), 0.0f);
    float base_q = float(quality);
    for (const auto& p : plan->params) {
        float v = p.default_value;
        const std::string t = p.title;
        if (t == "Cutoff") v = 1200.0f;
        else if (t == "Resonance") v = 0.5f;
        else if (t == "Drive") v = 0.3f;
        else if (t == "Quality") v = base_q;
        params[std::size_t(p.id)] = v;
    }
    const std::int64_t total = frames + cont;
    std::vector<float> in = make_signal(total, rate), out(std::size_t(total), 0.0f);
    std::vector<double> in64(in.begin(), in.end()), out64(std::size_t(total), 0.0);
    std::vector<float> all_params;
    const std::int64_t blocks = (frames + block - 1) / block;
    std::vector<float> state_bytes;   // the saved state, as raw bytes in a float vector (written to <prefix>.state)
    {
        std::unique_ptr<EmberVst3::ScopedDenormalDisabler> guard;
        if (ftz) guard.reset(new EmberVst3::ScopedDenormalDisabler());
        g_recording = true;
        for (std::int64_t off = 0; off < frames; off += block) {
            const std::int64_t n = std::min(block, frames - off);
            if (scene == 1) automate(*plan, params, base_q, off / block, blocks);
            all_params.insert(all_params.end(), params.begin(), params.end());
            if (!run_block(*plan, in, out, in64, out64, off, n, rate, f64, params)) { std::fprintf(stderr, "filter_ref: trap in %s\n", script.c_str()); return 3; }
        }
        g_recording = false;
    }
    // State: save_state of the plan that just ran, then a fresh plan loads those bytes (load_state) and both go on for `cont` frames.
    // The continuation of the fresh plan is the reference for ember_save / ember_load under wasm (with its own libm record).
    std::vector<std::uint8_t> state;
    std::vector<float> cparams;
    std::vector<LibmRec> main_rec;
    if (cont > 0) {
        main_rec = g_rec;
        {
            std::vector<std::uint8_t> scratch(1u << 20);
            ember::ext_audio::ScopedStateScratch sc(scratch.data(), scratch.size());
            std::int64_t descAddr = 0;
            auto& m = *plan->nodes[0].module;
            if (!m.save_state || !m.callSaveState(m.state_context, descAddr) || !descAddr) { std::fprintf(stderr, "filter_ref: save_state failed\n"); return 3; }
            const auto* d = reinterpret_cast<const ember::ext_audio::StateBufferDescriptor*>(descAddr);
            if (!d->data || d->size <= 0) { std::fprintf(stderr, "filter_ref: save_state wrote nothing\n"); return 3; }
            state.assign(reinterpret_cast<const std::uint8_t*>(d->data), reinterpret_cast<const std::uint8_t*>(d->data) + d->size);
        }
        std::string err2;
        auto plan2 = EmberVst3::ProcessPlan::compileSingleScript(src, script, 8192, 2, err2);
        if (!plan2) { std::fprintf(stderr, "filter_ref: %s\n", err2.c_str()); return 3; }
        auto& m2 = *plan2->nodes[0].module;
        if (!m2.callLoadState(m2.audio_context, reinterpret_cast<std::int64_t>(state.data()), std::int64_t(state.size()))) { std::fprintf(stderr, "filter_ref: load_state trapped\n"); return 3; }
        g_rec.clear();
        std::unique_ptr<EmberVst3::ScopedDenormalDisabler> guard;
        if (ftz) guard.reset(new EmberVst3::ScopedDenormalDisabler());
        g_recording = true;
        std::vector<float> p2 = params;
        for (std::int64_t off = frames, k = 0; off < frames + cont; off += block, ++k) {
            const std::int64_t n = std::min(block, frames + cont - off);
            if (scene == 1) automate(*plan2, p2, base_q, blocks + k, blocks);
            cparams.insert(cparams.end(), p2.begin(), p2.end());
            if (!run_block(*plan2, in, out, in64, out64, off, n, rate, false, p2)) { std::fprintf(stderr, "filter_ref: trap in the continuation\n"); return 3; }
        }
        g_recording = false;
    }
    // The ThinIR interpreter on the same scene: speed, and the same output as the JIT (the interpreter is the semantic reference).
    if (interp_frames > 0) {
        ember::WasmBuildInput bi;
        bi.source = src; bi.path = script;
        bi.profile = ember::WasmEmitOptions::Profile::Audio;
        ember::WasmBuildOutput bo;
        ember::build_wasm_module(bi, bo);
        if (!bo.error.empty()) { std::fprintf(stderr, "filter_ref: interp build: %s\n", bo.error.c_str()); return 3; }
        auto& st = *bo.state;
        ember::InterpDispatch dispatch(st.program.funcs.size(), nullptr);
        for (auto& t : bo.thfs) if (t.slot >= 0 && size_t(t.slot) < dispatch.size()) dispatch[size_t(t.slot)] = &t;
        const ember::ThinFunction* proc = nullptr;
        for (auto& t : bo.thfs) if (t.name == "process_f32") proc = &t;
        if (!proc) { std::fprintf(stderr, "filter_ref: no process_f32\n"); return 3; }
        std::vector<float> iout(std::size_t(interp_frames), 0.0f);
        auto ectx = std::make_unique<ember::context_t>();
        ectx->max_call_depth = st.ctx.max_call_depth;
        ember::StoreContextScope scope(ectx.get());
        ember::CodeGenCtx cg = st.ctx;
        double total_ns = 0; std::int64_t timed = 0;
        for (std::int64_t off = 0, bi2 = 0; off < interp_frames; off += block, ++bi2) {
            const std::int64_t n = std::min(block, interp_frames - off);
            const float* prm = all_params.data() + std::size_t(bi2) * params.size();
            float* inp[1] = {in.data() + off};
            float* outp[1] = {iout.data() + off};
            ember::ext_audio::AudioContext ctx;
            ctx.sample_rate = rate; ctx.block_size = n; ctx.num_input_channels = 1; ctx.num_output_channels = 1;
            ctx.input_buffer_ptr = reinterpret_cast<std::int64_t>(inp);
            ctx.output_buffer_ptr = reinterpret_cast<std::int64_t>(outp);
            ctx.sample_precision = 32;
            ctx.parameter_count = std::int64_t(params.size());
            ctx.parameter_values_ptr = reinterpret_cast<std::int64_t>(prm);
            ectx->budget_remaining = 10000000000LL;
            int64_t a[2] = {reinterpret_cast<std::int64_t>(&ctx), n};
            bool trapped = false;
            const auto t0 = std::chrono::steady_clock::now();
            ember::interpret_thin_i64_safe(*proc, dispatch, cg, ectx.get(), a, 2, &trapped);
            const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
            if (trapped) { std::fprintf(stderr, "filter_ref: interpreter trap: %s\n", ectx->last_error.c_str()); return 3; }
            if (bi2 > 0) { total_ns += ns; timed += n; }
        }
        std::int64_t diff = 0;
        for (std::int64_t i = 0; i < interp_frames; ++i) if (std::memcmp(&iout[std::size_t(i)], &out[std::size_t(i)], 4) != 0) ++diff;
        std::printf("interp: %lld frames, %lld samples differ from the JIT, %.1f ns/sample (blocks after the first)\n", (long long)interp_frames, (long long)diff,
                    timed ? total_ns / double(timed) : 0.0);
    }
    write_file(prefix + ".in", in.data(), std::size_t(frames) * 4);
    write_file(prefix + ".params", all_params.data(), all_params.size() * 4);
    if (f64) write_file(prefix + ".out64", out64.data(), std::size_t(frames) * 8);
    write_file(prefix + ".out", out.data(), std::size_t(frames) * 4);
    const std::vector<LibmRec>& mainrec = cont > 0 ? main_rec : g_rec;
    write_file(prefix + ".libm", mainrec.data(), mainrec.size() * sizeof(LibmRec));
    if (cont > 0) {
        write_file(prefix + ".state", state.data(), state.size());
        write_file(prefix + ".cin", in.data() + frames, std::size_t(cont) * 4);
        write_file(prefix + ".cparams", cparams.data(), cparams.size() * 4);
        write_file(prefix + ".cout", out.data() + frames, std::size_t(cont) * 4);
        write_file(prefix + ".clibm", g_rec.data(), g_rec.size() * sizeof(LibmRec));
    }
    const std::uint64_t h = f64 ? fnv(1469598103934665603ull, out64.data(), std::size_t(frames) * 8) : fnv(1469598103934665603ull, out.data(), std::size_t(frames) * 4);
    char js[500];
    std::snprintf(js, sizeof js, "{\"frames\":%lld,\"block\":%lld,\"rate\":%lld,\"params\":%zu,\"ftz\":%d,\"quality\":%d,\"scene\":%d,\"libm_calls\":%zu,\"f64\":%d,\"cont\":%lld,\"state_bytes\":%zu,\"hash\":\"%016llx\"}\n",
                  (long long)frames, (long long)block, (long long)rate, params.size(), ftz, quality, scene, mainrec.size(), f64 ? 1 : 0, (long long)cont, state.size(), (unsigned long long)h);
    write_file(prefix + ".json", js, std::strlen(js));
    std::printf("%s", js);
    return 0;
}
