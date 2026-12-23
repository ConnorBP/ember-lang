#include "filter_curve.hpp"

#include "context.hpp"
#include "ext_audio.hpp"
#include "filter_params.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

namespace fp {

bool measureResponse(const BlockRunner& run, double rate, CurveData& out) {
    out = CurveData();
    constexpr int N = 8192, kBlock = 512;
    constexpr float A = 0.001f;
    std::vector<float> in(N, 0.0f), y(N, 0.0f);
    in[0] = A;
    for (int pos = 0; pos < N; pos += kBlock)
        if (!run(in.data() + pos, y.data() + pos, std::min(kBlock, N - pos))) return false;
    // a window that is flat for the first half and falls to zero over the second, so a filter that rings for longer than the
    // measurement does not leave a ripple on the curve
    std::vector<double> w(N);
    for (int n = 0; n < N; ++n) {
        double g = 1.0;
        if (n >= N / 2) { const double u = double(n - N / 2) / double(N / 2); g = 0.5 + 0.5 * std::cos(3.14159265358979 * u); }
        w[std::size_t(n)] = double(y[std::size_t(n)]) * g;
    }
    double peak = -200.0;
    const double nyq = rate * 0.5;
    for (int i = 0; i < CurveData::kPoints; ++i) {
        double f = CurveData::freqAt(i);
        if (f > nyq * 0.98) f = nyq * 0.98;
        const double om = 2.0 * 3.14159265358979 * f / rate;
        const std::complex<double> step(std::cos(om), -std::sin(om));
        std::complex<double> ph(1.0, 0.0), sum(0.0, 0.0);
        for (int n = 0; n < N; ++n) { sum += w[std::size_t(n)] * ph; ph *= step; if ((n & 255) == 255) ph /= std::abs(ph); }
        const double mag = std::abs(sum) / double(A);
        const double db = 20.0 * std::log10(std::max(mag, 1e-9));
        if (!std::isfinite(db)) return false;
        out.db[i] = float(db);
        peak = std::max(peak, db);
    }
    out.peakDb = float(peak);
    out.valid = true;
    return true;
}

CurveProbe::CurveProbe() = default;
CurveProbe::~CurveProbe() = default;

bool CurveProbe::measureBuiltin(int pos, const double* slotPlain, bool eco, double sampleRate, CurveData& out) {
    out = CurveData();
    const aot::FilterInfo* info = filterInfo(pos);
    if (!info) return false;
    auto& slot = inst_[pos];
    if (!slot) slot = std::make_unique<aot::Instance>(*info);
    if (!slot->ok()) return false;
    slot->reset();
    float pv[32] = {};
    scriptValues(*info, pos, slotPlain, eco, pv);
    const double rate = std::min(sampleRate, 48000.0);
    aot::Instance& inst = *slot;
    BlockRunner run = [&](const float* in, float* o, int frames) {
        const float* ip[1] = {in};
        float* op[1] = {o};
        ember::ext_audio::AudioContext c;
        c.sample_rate = std::int64_t(rate); c.block_size = frames; c.num_input_channels = 1; c.num_output_channels = 1;
        c.input_buffer_ptr = reinterpret_cast<std::int64_t>(ip); c.output_buffer_ptr = reinterpret_cast<std::int64_t>(op);
        c.sample_precision = 32;
        c.parameter_count = std::int64_t(info->param_count); c.parameter_values_ptr = reinterpret_cast<std::int64_t>(pv);
        return inst.process32(c, frames, 1LL << 40);
    };
    return measureResponse(run, rate, out);
}

} // namespace fp
