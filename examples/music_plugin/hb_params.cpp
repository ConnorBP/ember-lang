#include "hb_params.hpp"

namespace hb {

namespace {
using shell::Curve;
using shell::ParamDef;

ParamDef mk(std::uint32_t id, std::string name, std::string units, Curve c, double lo, double hi, double def, int steps = 0,
            std::vector<std::string> names = {}, const std::string& group = "") {
    ParamDef d;
    d.id = id; d.name = std::move(name); d.units = std::move(units); d.curve = c; d.lo = lo; d.hi = hi; d.def = def;
    d.steps = steps; d.names = std::move(names); d.group = group;
    return d;
}
ParamDef toggle(std::uint32_t id, const std::string& name, bool def, const std::string& group = "") {
    return mk(id, name, "", Curve::Toggle, 0, 1, def ? 1 : 0, 1, {"Off", "On"}, group);
}
ParamDef list(std::uint32_t id, const std::string& name, std::vector<std::string> names, int def, const std::string& group = "") {
    const int last = int(names.size()) - 1;      // before the names are moved: the order of evaluation of the arguments is not fixed
    return mk(id, name, "", Curve::List, 0, double(last), def, last, std::move(names), group);
}

shell::ParamList buildList() {
    shell::ParamList l;
    {
        ParamDef b = toggle(kBypass, "Bypass", false);
        b.bypass = true;
        l.add(b);
    }
    l.add(mk(kOutputGain, "Output", "dB", Curve::Linear, -24, 12, 0));
    l.add(list(kQuality, "Quality", {"Auto", "Eco", "Good"}, 0));
    l.add(toggle(kLimOn, "Limiter", true));
    l.add(mk(kCeiling, "Ceiling", "dB", Curve::Linear, -12, 0, -1));
    l.add(mk(kRelease, "Release", "ms", Curve::Log, 10, 1000, 100));
    {
        ParamDef c = mk(kChangeCounter, "Tune Changes", "", Curve::Linear, 0, 1, 0);
        c.hidden = true;
        l.add(c);
    }
    l.add(toggle(kRun, "Run", true, "Transport"));
    l.add(list(kSpeed, "Speed", {"Half", "Normal", "Double"}, kSpeedNormal, "Transport"));
    l.add(list(kStart, "Start", {"Project", "From play"}, kStartProject, "Transport"));
    l.add(list(kChange, "Change", {"At once", "Next bar", "Next pass"}, kChangeNextBar, "Transport"));
    l.add(list(kSection, "Section", {"Order", "Main", "B", "C", "D", "E"}, 0, "Transport"));
    l.add(list(kKeys, "Keys", {"Key", "Transpose", "Trigger", "Play lead", "Off"}, kKeysKey, "Input"));
    l.add(mk(kTranspose, "Transpose", "", Curve::Linear, -24, 24, 0, 48, {}, "Input"));
    l.add(list(kMode, "Mode", {"Tune", "Major", "Dorian", "Phrygian", "Lydian", "Mixolydian", "Minor", "Pentatonic", "Minor pent."}, 0, "Input"));
    l.add(list(kSound, "Sound", {"Console", "Studio"}, kSoundConsole, "Mix"));
    l.add(list(kOutputs, "Outputs", {"Mix", "Separate"}, kOutMix, "Mix"));
    l.add(toggle(kMidiOut, "MIDI Out", true, "Mix"));
    l.add(list(kArpGrid, "Arp Grid", {"Console", "Even"}, kGridConsole, "Transport"));

    static const char* const partNames[5] = {"Lead", "Bass", "Arp", "Chords", "Drums"};
    std::vector<std::string> filters(kFilterPositions, "-");
    filters[kFilterNone] = "None"; filters[kFilterHowl] = "Howl"; filters[kFilterCascade] = "Cascade";
    filters[kFilterPrism] = "Prism"; filters[kFilterSquelch] = "Squelch"; filters[kFilterMyScript] = "My script";
    for (int p = 0; p < 5; ++p) {
        const std::string pn = partNames[p];
        const std::string g = pn;
        l.add(mk(partId(p, pLevel), pn + " Level", "dB", Curve::Linear, -60, 12, p == kChords ? -60 : 0, 0, {}, g));
        l.add(mk(partId(p, pPan), pn + " Pan", "%", Curve::Linear, -100, 100, 0, 0, {}, g));
        l.add(toggle(partId(p, pMute), pn + " Mute", false, g));
        l.add(toggle(partId(p, pSolo), pn + " Solo", false, g));
        if (p != kChords) l.add(toggle(partId(p, pVary), pn + " Vary", true, g));
        const std::string fg = pn + " Filter";
        l.add(list(partId(p, pFilter), pn + " Filter", filters, 0, fg));
        l.add(mk(partId(p, pCutoff), pn + " Cutoff", "Hz", Curve::Log, 20, 20000, 1000, 0, {}, fg));
        l.add(mk(partId(p, pReso), pn + " Resonance", "%", Curve::Linear, 0, 110, 20, 0, {}, fg));
        l.add(mk(partId(p, pDrive), pn + " Drive", "%", Curve::Linear, 0, 100, 0, 0, {}, fg));
        l.add(mk(partId(p, pFLevel), pn + " Filter Level", "dB", Curve::Linear, -24, 12, 0, 0, {}, fg));
        l.add(list(partId(p, pFMode), pn + " Filter Mode", {"Mode 1", "Mode 2", "Mode 3", "Mode 4"}, 0, fg));
        l.add(mk(partId(p, pShape), pn + " Shape", "%", Curve::Linear, 0, 100, 0, 0, {}, fg));
        l.add(mk(partId(p, pEnv), pn + " Env", "", Curve::Linear, -4, 4, 0, 0, {}, fg));
        l.add(mk(partId(p, pEnvDecay), pn + " Env Decay", "ms", Curve::Log, 10, 2000, 200, 0, {}, fg));
        if (p != kDrums) {
            const std::string sg = pn + " Sound";
            l.add(list(partId(p, pWave), pn + " Wave", {"Tune", "Square", "Pulse", "Triangle", "Saw"}, 0, sg));
            l.add(mk(partId(p, pOctave), pn + " Octave", "", Curve::Linear, -2, 2, 0, 4, {}, sg));
            l.add(mk(partId(p, pVoices), pn + " Voices", "", Curve::Linear, 1, 3, 1, 2, {}, sg));
            l.add(mk(partId(p, pDetune), pn + " Detune", "", Curve::Linear, 0, 50, 8, 0, {}, sg));
            l.add(mk(partId(p, pSub), pn + " Sub", "%", Curve::Linear, 0, 100, 0, 0, {}, sg));
            ParamDef at = mk(partId(p, pAttack), pn + " Attack", "ms", Curve::Linear, 0, 200, 0, 0, {}, sg); at.hidden = true;     // reserved: no effect yet
            l.add(at);
            l.add(mk(partId(p, pLength), pn + " Length", "%", Curve::Linear, 25, 200, 100, 0, {}, sg));
            ParamDef vb = mk(partId(p, pVibrato), pn + " Vibrato", "%", Curve::Linear, 0, 100, 0, 0, {}, sg); vb.hidden = true;    // reserved: no effect yet
            l.add(vb);
        }
        if (p == kLead) l.add(mk(kLeadGlide, "Lead Glide", "ms", Curve::Linear, -1, 1000, -1, 0, {}, "Lead Sound"));
    }
    l.add(list(kKit, "Kit", {"Console", "Tight", "Deep"}, 0, "Drums Sound"));
    l.add(mk(kKitTune, "Kit Tune", "", Curve::Linear, -12, 12, 0, 24, {}, "Drums Sound"));
    l.add(mk(kKick, "Kick", "dB", Curve::Linear, -24, 6, 0, 0, {}, "Drums Sound"));
    l.add(mk(kSnare, "Snare", "dB", Curve::Linear, -24, 6, 0, 0, {}, "Drums Sound"));
    l.add(mk(kHat, "Hat", "dB", Curve::Linear, -24, 6, 0, 0, {}, "Drums Sound"));
    l.finish();
    return l;
}
} // namespace

const shell::ParamList& params() {
    static const shell::ParamList l = buildList();
    return l;
}

std::size_t paramIndex(std::uint32_t id) { return params().find(id); }

} // namespace hb
