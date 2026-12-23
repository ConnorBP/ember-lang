// fp_unit: the plugin's own tables and state code, without a host.
//   - every link from a plugin parameter to a script parameter resolves by name (a renamed or dropped @param stops
//     the build here, with a message that names it); control: a bogus name must be reported
//   - the parameter list: 54 entries, unique ids, ids formed as documented, no id above the slot blocks
//   - Prism's resonance stops at its own maximum; Howl's goes to 1.1
//   - state: save, load, save is stable; unknown chunks survive; 20,000 damaged states neither crash nor loop
#include "filter_params.hpp"
#include "filter_state.hpp"
#include "safety_limiter.hpp"

#include <cmath>
#include <algorithm>
#include <cstdio>
#include <random>
#include <set>

static int g_fail = 0;
static void check(bool ok, const char* name) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", name); if (!ok) ++g_fail; }

int main() {
    using namespace fp;
    {
        const std::string e = checkLinks();
        if (!e.empty()) std::printf("  %s\n", e.c_str());
        check(e.empty(), "links: every slot parameter finds its script parameter by name");
        const ScriptLink bad[] = {{1, "NoSuchParameter", kCutoff, ScriptLink::Plain}};
        const std::string e2 = checkLinks(bad, 1);
        std::printf("  control message: %s\n", e2.c_str());
        check(!e2.empty(), "links: control - a link to a name the script does not have is reported");
    }
    {
        const auto& l = params();
        check(l.size() == 54, "params: 54 parameters");
        std::set<std::uint32_t> ids; bool unique = true;
        for (std::size_t i = 0; i < l.size(); ++i) unique = unique && ids.insert(l[i].id).second;
        check(unique, "params: ids are unique");
        check(l[0].id == kBypass && l[0].bypass, "params: Bypass first and flagged as the host's bypass");
        check(l[paramIndex(slotId(0, kCutoff))].id == 1001 && l[paramIndex(slotId(1, kCutoff))].id == 2001, "params: slot A is 1000 + n and slot B is 2000 + n");
        check(l[paramIndex(slotId(1, kKnob1 + 7))].id == 2907, "params: Knob 8 of slot B is 2907");
        const auto& f = l[paramIndex(slotId(0, kFilter))];
        check(f.steps == 63 && f.names[kFilterHowl] == "Howl" && f.names[kFilterMyScript] == "My script" && f.names[10] == "-", "params: the filter selector has 64 fixed positions");
        const auto& c = l[paramIndex(slotId(0, kCutoff))];
        check(std::fabs(c.toPlain(c.toNorm(1234.0)) - 1234.0) < 1e-6 && std::fabs(c.toPlain(0.5) - 632.4555) < 1e-3, "params: cutoff is logarithmic (the middle is the geometric mean)");
    }
    {
        double plain[kSlotParamCount];
        for (std::size_t i = 0; i < kSlotParamCount; ++i) plain[i] = 0;
        plain[2] = 110;   // Resonance 110 percent
        float v[16];
        scriptValues(*filterInfo(kFilterPrism), kFilterPrism, plain, false, v);
        std::size_t ri = 0; for (std::size_t i = 0; i < filterInfo(kFilterPrism)->param_count; ++i) if (std::string(filterInfo(kFilterPrism)->params[i].name) == "Resonance") ri = i;
        check(v[ri] == 1.0f, "scriptValues: Prism's resonance stops at its own maximum, 1.0");
        scriptValues(*filterInfo(kFilterHowl), kFilterHowl, plain, true, v);
        for (std::size_t i = 0; i < filterInfo(kFilterHowl)->param_count; ++i) if (std::string(filterInfo(kFilterHowl)->params[i].name) == "Resonance") ri = i;
        check(std::fabs(v[ri] - 1.1f) < 1e-6f, "scriptValues: Howl's resonance goes to 1.1");
        for (std::size_t i = 0; i < filterInfo(kFilterHowl)->param_count; ++i) if (std::string(filterInfo(kFilterHowl)->params[i].name) == "Quality") ri = i;
        check(v[ri] == 0.0f, "scriptValues: Eco is Quality 0");
    }
    {
        StateData s;
        for (const auto& d : params().all()) s.values.push_back({d.id, d.defNorm()});
        const char extra[] = {'Q', 'Q', 'Q', 'Q', 2, 0, 0, 0, 7, 8};
        s.unknown.assign(extra, extra + sizeof extra);
        const auto bytes = saveState(s);
        StateData t;
        check(loadState(bytes.data(), bytes.size(), t) && t.values.size() == s.values.size() && t.unknown == s.unknown, "state: save and load keep every value and the unknown chunk");
        check(saveState(t) == bytes, "state: save, load, save gives the same bytes");
        std::mt19937 g(5); bool ok = true;
        for (int i = 0; i < 20000; ++i) {
            std::vector<std::uint8_t> v = bytes;
            switch (i % 4) {
            case 0: v.resize(g() % (v.size() + 1)); break;
            case 1: for (int k = 0; k < 6; ++k) v[g() % v.size()] ^= std::uint8_t(1u << (g() % 8)); break;
            case 2: for (auto& x : v) if (g() % 4 == 0) x = std::uint8_t(g()); break;
            default: { v[8 + 4 + 0] = 0xFF; v[8 + 4 + 1] = 0xFF; v[8 + 4 + 2] = 0xFF; v[8 + 4 + 3] = 0x7F; } break;   // a huge count
            }
            StateData d;
            if (loadState(v.data(), v.size(), d)) for (auto& [id, x] : d.values) if (!(x >= 0.0 && x <= 1.0)) ok = false;
        }
        check(ok, "state: 20000 damaged states are survived and every value stays in 0..1");
        check(!loadState(nullptr, 0, t) && !loadState(bytes.data(), 3, t), "state: empty and tiny inputs are refused");
    }
    {   // the safety stage on its own
        shell::SafetyLimiter L; L.prepare(48000, 2); L.set(true, -3.0, 50.0);
        const double ceil = std::pow(10.0, -3.0 / 20.0);
        std::mt19937 g(9); std::uniform_real_distribution<double> u(-1, 1);
        double pk = 0; bool fin = true; double in2[2], out2[2];
        for (int i = 0; i < 400000; ++i) {
            const double amp = (i / 20000) % 3 == 0 ? 0.1 : ((i / 20000) % 3 == 1 ? 3.0 : 400.0);
            in2[0] = amp * u(g); in2[1] = amp * u(g);
            if (i % 997 == 0) in2[0] = std::nan("");
            if (i % 1999 == 0) in2[1] = INFINITY;
            L.frame<double>(in2, out2);
            for (double v : out2) { fin = fin && std::isfinite(v); pk = std::max(pk, std::fabs(v)); }
        }
        check(fin && pk <= ceil * (1 + 1e-9), "safety: random loud, quiet and non-finite input never passes the ceiling");
        check(L.nonFiniteCount() > 0, "safety: the guard counts what it blocked");
        // control: a stage that is off lets the same input through over the ceiling
        shell::SafetyLimiter O; O.prepare(48000, 2); O.set(false, -3.0, 50.0);
        double pk2 = 0; for (int i = 0; i < 2000; ++i) { in2[0] = in2[1] = 3.0 * u(g); O.frame<double>(in2, out2); pk2 = std::max(pk2, std::fabs(out2[0])); }
        check(pk2 > 2.0, "safety: control - the stage switched off passes 3.0");
        // reset
        shell::SafetyLimiter R; R.prepare(48000, 1); R.set(true, -1.0, 100.0);
        double a = 50.0, o = 0; for (int i = 0; i < 48000; ++i) { in2[0] = a * u(g); R.frame<double>(in2, out2); o = out2[0]; }
        const bool wasTripped = R.tripped();
        R.requestReset(); in2[0] = 0.1; R.frame<double>(in2, out2); (void)o;
        check(wasTripped, "safety: a second of 50.0 trips the runaway guard");
        double a2 = 0; bool tripAgain = false;
        for (int i = 0; i < 4800; ++i) { in2[0] = 0.2 * u(g); R.frame<double>(in2, out2); a2 = std::max(a2, std::fabs(out2[0])); }
        tripAgain = a2 == 0.0;
        check(!tripAgain, "safety: a click on SAFETY lets the sound back at once (the fade runs 100 ms)");
    }
    std::printf(g_fail ? "fp_unit: FAIL (%d)\n" : "fp_unit: PASS\n", g_fail);
    return g_fail ? 1 : 0;
}
