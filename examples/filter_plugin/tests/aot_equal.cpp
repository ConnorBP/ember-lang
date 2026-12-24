// fp_aot_equal: the filters' ahead-of-time code against the JIT, bit for bit.
//   - four filters, both qualities, 32-bit and 64-bit audio, mixed block sizes, moving cutoff and bypass changes
//   - two instances used in turn do not disturb each other
//   - a runaway budget traps back to the caller
//   - control: a script copy with one changed constant must NOT match (a test that cannot fail proves nothing)
// Prints one hash per filter and mode: these are compared between processor types (the report asks for it).
#include "aot_info.hpp"
#include "audio_pipeline.hpp"
#include "denormal_guard.hpp"
#include "ext_audio.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

using namespace EmberVst3;
using fp::aot::FilterInfo;
using ember::ext_audio::AudioContext;
using ember::ext_audio::ParameterChange;

static std::uint64_t fnv(const void* p, std::size_t n, std::uint64_t h = 1469598103934665603ULL) {
    auto* b = static_cast<const unsigned char*>(p);
    for (std::size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ULL; }
    return h;
}

template <class T, class Call>
static void render(Call call, const std::vector<T>& in, std::vector<T>& out, std::int64_t frames, std::vector<float> pv, int quality) {
    const std::int64_t blocks[] = {512, 1, 64, 37, 480, 128, 7, 2048};
    std::int64_t off = 0; int bi = 0;
    out.assign(in.size(), 0);
    pv[5] = float(quality);
    while (off < frames) {
        std::int64_t n = std::min(blocks[bi % 8], frames - off); ++bi;
        const T* ip[2] = {in.data() + off, in.data() + frames + off};
        T* op[2] = {out.data() + off, out.data() + frames + off};
        ParameterChange ch[3]; int nc = 0;
        if (bi % 3 == 0) ch[nc++] = {0, n / 3, float(150 + ((bi * 977) % 9000))};
        if (bi % 11 == 0) ch[nc++] = {1, n / 2, float((bi % 7) * 0.15)};
        if (bi % 53 == 0) ch[nc++] = {8, n / 2, float((bi / 53) % 2)};
        AudioContext c;
        c.sample_rate = 48000; c.block_size = n; c.num_input_channels = 2; c.num_output_channels = 2;
        c.input_buffer_ptr = reinterpret_cast<std::int64_t>(ip); c.output_buffer_ptr = reinterpret_cast<std::int64_t>(op);
        c.sample_precision = sizeof(T) * 8; c.parameter_count = std::int64_t(pv.size());
        c.parameter_values_ptr = reinterpret_cast<std::int64_t>(pv.data());
        c.parameter_change_count = nc; c.parameter_changes_ptr = nc ? reinterpret_cast<std::int64_t>(ch) : 0;
        if (!call(c, n)) { std::printf("  trap\n"); return; }
        for (int i = 0; i < nc; ++i) pv[std::size_t(ch[i].param_id)] = ch[i].value;
        off += n;
    }
}

static std::string slurp(const std::string& p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: fp_aot_equal <examples/filters dir> [frames]\n"); return 2; }
    const std::string dir = argv[1];
    const std::int64_t N = argc > 2 ? std::atoll(argv[2]) : 60000;
    ScopedDenormalDisabler dn;
    std::size_t nf = 0;
    const FilterInfo* const* all = fp::aot::builtinFilters(&nf);
    int failures = 0;
    std::uint64_t all_hash = 1469598103934665603ULL;
    for (std::size_t fi = 0; fi < nf; ++fi) {
        const FilterInfo& info = *all[fi];
        std::string path = dir + "/" + info.name + "_vst.ember";
        { std::ifstream chk(path, std::ios::binary); if (!chk) path = dir + "/" + info.name + ".ember"; }
        std::string err; EmberModule jit0;
        if (!jit0.compileFile(path, err)) { std::printf("FAIL %s: JIT compile: %s\n", info.name, err.c_str()); ++failures; continue; }
        std::vector<float> pv;
        for (auto& p : jit0.declared_params) pv.push_back(p.default_value);
        if (pv.size() != info.param_count) { std::printf("FAIL %s: param count %zu vs %zu\n", info.name, pv.size(), info.param_count); ++failures; continue; }
        for (std::size_t i = 0; i < pv.size(); ++i)
            if (std::strcmp(jit0.declared_params[i].title.c_str(), info.params[i].name) != 0) { std::printf("FAIL %s: param %zu name\n", info.name, i); ++failures; }
        pv[1] = 0.9f; pv[2] = 0.6f;
        std::vector<float> in(std::size_t(2 * N)), a, b, b2;
        std::uint32_t r = 1;
        for (auto& x : in) { r = r * 1664525u + 1013904223u; x = float(std::int32_t(r) / 2147483648.0f) * 0.5f; }
        std::vector<double> ind(in.begin(), in.end()), da, db;
        for (int q = 0; q < 2; ++q) {
            fp::aot::Instance A(info), B(info), C(info);
            if (!A.ok() || !B.ok() || !C.ok()) { std::printf("FAIL %s: instance\n", info.name); ++failures; continue; }
            EmberModule jit, j2; jit.compileFile(path, err); j2.compileFile(path, err);   // fresh state for every run
            render<float>([&](AudioContext& c, std::int64_t n) { return jit.callProcess(jit.process_f32, reinterpret_cast<std::int64_t>(&c), n); }, in, a, N, pv, q);
            render<float>([&](AudioContext& c, std::int64_t n) { return A.process32(c, n, 1LL << 40); }, in, b, N, pv, q);
            // C runs the same input as A while B processes unrelated audio between C's blocks
            std::vector<float> junk(2 * 512, 0.25f), jo(2 * 512);
            render<float>([&](AudioContext& c, std::int64_t n) {
                const float* ip[2] = {junk.data(), junk.data() + 512}; float* op[2] = {jo.data(), jo.data() + 512};
                AudioContext q2 = c; q2.input_buffer_ptr = reinterpret_cast<std::int64_t>(ip); q2.output_buffer_ptr = reinterpret_cast<std::int64_t>(op);
                q2.parameter_change_count = 0; q2.block_size = std::min<std::int64_t>(n, 512);
                B.process32(q2, q2.block_size, 1LL << 40);
                return C.process32(c, n, 1LL << 40); }, in, b2, N, pv, q);
            fp::aot::Instance D(info);
            render<double>([&](AudioContext& c, std::int64_t n) { return j2.callProcess(j2.process_f64, reinterpret_cast<std::int64_t>(&c), n); }, ind, da, N, pv, q);
            render<double>([&](AudioContext& c, std::int64_t n) { return D.process64(c, n, 1LL << 40); }, ind, db, N, pv, q);
            const bool e32 = std::memcmp(a.data(), b.data(), a.size() * 4) == 0;
            const bool ei = std::memcmp(a.data(), b2.data(), a.size() * 4) == 0;
            const bool e64 = std::memcmp(da.data(), db.data(), da.size() * 8) == 0;
            double e = 0; for (auto x : a) e += double(x) * x;
            const std::uint64_t h = fnv(b.data(), b.size() * 4), h64 = fnv(db.data(), db.size() * 8);
            all_hash = fnv(&h, 8, all_hash); all_hash = fnv(&h64, 8, all_hash);
            std::printf("%-8s quality %d: rms %.4f  f32 aot==jit %s  f64 aot==jit %s  two instances independent %s  out32 %016llx out64 %016llx  code %016llx\n",
                        info.name, q, std::sqrt(e / double(a.size())), e32 ? "yes" : "NO", e64 ? "yes" : "NO", ei ? "yes" : "NO",
                        (unsigned long long)h, (unsigned long long)h64, (unsigned long long)info.code_hash);
            if (!e32 || !e64 || !ei || std::sqrt(e / double(a.size())) < 1e-4) ++failures;
            if (q == 1 && fi == 0) {
                // control: a changed constant in a script copy must differ from the generated code
                std::string src = slurp(path); const std::string needle = "27.0 + x2";
                const auto pos = src.find(needle);
                if (pos == std::string::npos) { std::printf("FAIL control: needle not found\n"); ++failures; }
                else {
                    src.replace(pos, needle.size(), "27.5 + x2");
                    EmberModule mut; if (!mut.compileSource(src, "mut", err)) { std::printf("FAIL control compile: %s\n", err.c_str()); ++failures; }
                    else {
                        std::vector<float> m;
                        render<float>([&](AudioContext& c, std::int64_t n) { return mut.callProcess(mut.process_f32, reinterpret_cast<std::int64_t>(&c), n); }, in, m, N, pv, q);
                        const bool same = std::memcmp(m.data(), b.data(), m.size() * 4) == 0;
                        std::printf("control (one constant changed): outputs %s -> %s\n", same ? "equal" : "differ", same ? "FAIL" : "ok");
                        if (same) ++failures;
                    }
                }
            }
        }
        // a budget that runs out traps back into the caller, through the table
        fp::aot::Instance T(info);
        std::vector<float> junk(2 * 512, 0.25f), jo(2 * 512);
        const float* ip[2] = {junk.data(), junk.data() + 512}; float* op[2] = {jo.data(), jo.data() + 512};
        AudioContext q; q.sample_rate = 48000; q.num_input_channels = 2; q.num_output_channels = 2; q.block_size = 512;
        q.input_buffer_ptr = reinterpret_cast<std::int64_t>(ip); q.output_buffer_ptr = reinterpret_cast<std::int64_t>(op);
        q.parameter_count = std::int64_t(pv.size()); q.parameter_values_ptr = reinterpret_cast<std::int64_t>(pv.data());
        const bool ok = T.process32(q, 512, 5000);
        std::printf("%-8s budget trap contained: %s (reason %d)\n", info.name, ok ? "NO" : "yes", T.lastTrap());
        if (ok) ++failures;
        const bool again = T.process32(q, 512, 1LL << 40);
        std::printf("%-8s instance usable after a trap: %s\n", info.name, again ? "yes" : "NO");
        if (!again) ++failures;
    }
    std::printf("overall output hash %016llx\n", (unsigned long long)all_hash);
    std::printf(failures ? "fp_aot_equal: FAIL (%d)\n" : "fp_aot_equal: PASS\n", failures);
    return failures ? 1 : 0;
}
