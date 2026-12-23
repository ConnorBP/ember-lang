#include "filter_params.hpp"

#include <iterator>
#include <cstring>

namespace fp {

namespace {

using shell::Curve;
using shell::ParamDef;

ParamDef mk(std::uint32_t id, std::string name, std::string units, Curve c, double lo, double hi, double def, int steps = 0,
            std::vector<std::string> names = {}) {
    ParamDef d;
    d.id = id; d.name = std::move(name); d.units = std::move(units); d.curve = c; d.lo = lo; d.hi = hi; d.def = def;
    d.steps = steps; d.names = std::move(names);
    return d;
}

struct SlotParamSpec { std::uint32_t n; const char* name; const char* units; Curve c; double lo, hi, def; int steps; std::vector<std::string> names; };

const std::vector<SlotParamSpec>& slotSpecs() {
    static const std::vector<SlotParamSpec> v = [] {
        std::vector<std::string> filters(kFilterPositions, "-");
        filters[kFilterEmpty] = "Empty"; filters[kFilterHowl] = "Howl"; filters[kFilterCascade] = "Cascade";
        filters[kFilterPrism] = "Prism"; filters[kFilterSquelch] = "Squelch"; filters[kFilterMyScript] = "My script";
        std::vector<SlotParamSpec> s;
        s.push_back({kFilter, "Filter", "", Curve::List, 0, kFilterPositions - 1, 0, kFilterPositions - 1, filters});
        s.push_back({kCutoff, "Cutoff", "Hz", Curve::Log, 20, 20000, 1000, 0, {}});
        s.push_back({kReso, "Resonance", "%", Curve::Linear, 0, 110, 20, 0, {}});
        s.push_back({kDrive, "Drive", "%", Curve::Linear, 0, 100, 0, 0, {}});
        s.push_back({kLevel, "Level", "dB", Curve::Linear, -24, 12, 0, 0, {}});
        s.push_back({kHowlMode, "Howl Mode", "", Curve::List, 0, 2, 0, 2, {"Low", "High", "Both"}});
        s.push_back({kHowlCharacter, "Howl Character", "", Curve::List, 0, 1, 0, 1, {"Classic", "Late"}});
        s.push_back({kHowlHpCutoff, "Howl HP Cutoff", "Hz", Curve::Log, 20, 20000, 80, 0, {}});
        s.push_back({kHowlHpPeak, "Howl HP Peak", "%", Curve::Linear, 0, 110, 0, 0, {}});
        s.push_back({kCascadeMode, "Cascade Mode", "", Curve::List, 0, 3, 0, 3, {"Low 24", "Low 12", "Band 12", "High 24"}});
        s.push_back({kCascadeComp, "Cascade Comp", "%", Curve::Linear, 0, 100, 0, 0, {}});
        s.push_back({kPrismMode, "Prism Mode", "", Curve::List, 0, 1, 0, 1, {"Morph", "Band"}});
        s.push_back({kPrismMorph, "Prism Morph", "%", Curve::Linear, 0, 100, 0, 0, {}});
        s.push_back({kSquelchComp, "Squelch Comp", "%", Curve::Linear, 0, 100, 50, 0, {}});
        s.push_back({kSquelchThin, "Squelch Thin", "%", Curve::Linear, 0, 100, 0, 0, {}});
        for (std::uint32_t k = 0; k < kKnobCount; ++k)
            s.push_back({kKnob1 + k, nullptr, "%", Curve::Linear, 0, 100, 0, 0, {}});
        return s;
    }();
    return v;
}

shell::ParamList buildList() {
    shell::ParamList l;
    {
        ParamDef b = mk(kBypass, "Bypass", "", Curve::Toggle, 0, 1, 0, 1, {"Off", "On"});
        b.bypass = true;
        l.add(b);
    }
    l.add(mk(kInput, "Input", "dB", Curve::Linear, -24, 24, 0));
    l.add(mk(kOutput, "Output", "dB", Curve::Linear, -24, 12, 0));
    l.add(mk(kMix, "Mix", "%", Curve::Linear, 0, 100, 100));
    l.add(mk(kQuality, "Quality", "", Curve::List, 0, 2, 0, 2, {"Auto", "Eco", "Good"}));
    l.add(mk(kLimOn, "Limiter", "", Curve::Toggle, 0, 1, 1, 1, {"Off", "On"}));
    l.add(mk(kCeiling, "Ceiling", "dB", Curve::Linear, -12, 0, -1));
    l.add(mk(kRelease, "Release", "ms", Curve::Log, 10, 1000, 100));
    for (int slot = 0; slot < kSlots; ++slot) {
        const char* tag = slot == 0 ? "A" : "B";
        for (const auto& sp : slotSpecs()) {
            std::string name = sp.name ? std::string(sp.name) : "Knob " + std::to_string(sp.n - kKnob1 + 1);
            ParamDef d = mk(slotId(slot, sp.n), std::string(tag) + " " + name, sp.units, sp.c, sp.lo, sp.hi,
                            (slot == 1 && sp.n == kFilter) ? 0 : (slot == 0 && sp.n == kFilter ? kFilterHowl : sp.def), sp.steps, sp.names);
            d.group = std::string("Slot ") + tag;
            l.add(std::move(d));
        }
    }
    l.finish();
    return l;
}

const ScriptLink kLinks[] = {
    {0, "Cutoff", kCutoff, ScriptLink::Plain}, {0, "Resonance", kReso, ScriptLink::Percent}, {0, "Drive", kDrive, ScriptLink::Percent}, {0, "Output", kLevel, ScriptLink::Plain},
    {0, "Mode", kHowlMode, ScriptLink::Plain}, {0, "Character", kHowlCharacter, ScriptLink::Plain},
    {0, "HPCutoff", kHowlHpCutoff, ScriptLink::Plain}, {0, "HPPeak", kHowlHpPeak, ScriptLink::Percent},
    {1, "Cutoff", kCutoff, ScriptLink::Plain}, {1, "Resonance", kReso, ScriptLink::Percent}, {1, "Drive", kDrive, ScriptLink::Percent}, {1, "Output", kLevel, ScriptLink::Plain},
    {1, "Mode", kCascadeMode, ScriptLink::Plain}, {1, "Comp", kCascadeComp, ScriptLink::Percent},
    {2, "Cutoff", kCutoff, ScriptLink::Plain}, {2, "Resonance", kReso, ScriptLink::Percent}, {2, "Drive", kDrive, ScriptLink::Percent}, {2, "Output", kLevel, ScriptLink::Plain},
    {2, "Mode", kPrismMode, ScriptLink::Plain}, {2, "Morph", kPrismMorph, ScriptLink::Percent},
    {3, "Cutoff", kCutoff, ScriptLink::Plain}, {3, "Resonance", kReso, ScriptLink::Percent}, {3, "Drive", kDrive, ScriptLink::Percent}, {3, "Output", kLevel, ScriptLink::Plain},
    {3, "Comp", kSquelchComp, ScriptLink::Percent}, {3, "Thin", kSquelchThin, ScriptLink::Percent},
};

// position of a slot parameter n inside the slot's block of params()
std::size_t slotOrdinal(std::uint32_t n) {
    const auto& s = slotSpecs();
    for (std::size_t i = 0; i < s.size(); ++i) if (s[i].n == n) return i;
    return s.size();
}

} // namespace

const shell::ParamList& params() {
    static const shell::ParamList l = buildList();
    return l;
}

std::size_t paramIndex(std::uint32_t id) { return params().find(id); }

const ScriptLink* scriptLinks(std::size_t* count) { *count = sizeof kLinks / sizeof kLinks[0]; return std::begin(kLinks); }

const aot::FilterInfo* filterInfo(int position) {
    if (position < kFilterHowl || position > kFilterSquelch) return nullptr;
    std::size_t n = 0;
    return aot::builtinFilters(&n)[position - 1];
}

void scriptValues(const aot::FilterInfo& info, int filterPosition, const double* slotPlain, bool eco, float* out) {
    for (std::size_t i = 0; i < info.param_count; ++i) out[i] = info.params[i].def;
    for (const auto& l : kLinks) {
        if (l.filter != filterPosition - 1) continue;
        for (std::size_t i = 0; i < info.param_count; ++i) {
            if (std::strcmp(info.params[i].name, l.scriptName) != 0) continue;
            double v = slotPlain[slotOrdinal(l.slotParam)];
            if (l.xform == ScriptLink::Percent) v *= 0.01;
            v = std::min<double>(std::max<double>(v, info.params[i].lo), info.params[i].hi);   // Prism's resonance ends at 1.0
            out[i] = float(v);
        }
    }
    for (std::size_t i = 0; i < info.param_count; ++i)
        if (std::strcmp(info.params[i].name, "Quality") == 0) out[i] = eco ? 0.0f : 1.0f;
}

std::string checkLinks() { return checkLinks(kLinks, sizeof kLinks / sizeof kLinks[0]); }

std::string checkLinks(const ScriptLink* links, std::size_t count) {
    for (std::size_t li = 0; li < count; ++li) {
        const ScriptLink& l = links[li];
        const aot::FilterInfo* info = filterInfo(l.filter + 1);
        if (!info) return "link to a missing filter";
        bool found = false;
        for (std::size_t i = 0; i < info->param_count; ++i) {
            if (std::strcmp(info->params[i].name, l.scriptName) != 0) continue;
            found = true;
            if (slotOrdinal(l.slotParam) >= slotSpecs().size()) return std::string("link ") + l.scriptName + " to an unknown slot parameter";
        }
        if (!found) return std::string("the script ") + info->name + " has no parameter named " + l.scriptName + " (renamed or dropped?)";
    }
    // Quality and Output must exist in every script
    for (int f = kFilterHowl; f <= kFilterSquelch; ++f) {
        const aot::FilterInfo* info = filterInfo(f);
        bool q = false;
        for (std::size_t i = 0; i < info->param_count; ++i) q = q || std::strcmp(info->params[i].name, "Quality") == 0;
        if (!q) return std::string("the script ") + info->name + " has no Quality parameter";
    }
    return {};
}

} // namespace fp
