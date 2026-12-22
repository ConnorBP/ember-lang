// filter_params.hpp - the plugin's parameter list and its link to the filter scripts' own @param lines.
//
// Ids (a test pins them; an id never changes its meaning): 1 Bypass, 2 Input, 3 Output, 4 Mix, 5 Quality;
// slot A uses 1000 + n and slot B 2000 + n, with n: 0 Filter, 1 Cutoff, 2 Resonance, 3 Drive, 4 Level, then the
// filters' own switches (Howl 100..103, Cascade 200..201, Prism 300..301, Squelch 401..402) and Knob 1..8 (900..907).
#pragma once

#include "aot_info.hpp"
#include "shell_params.hpp"

namespace fp {

enum : std::uint32_t { kBypass = 1, kInput = 2, kOutput = 3, kMix = 4, kQuality = 5,
       kLimOn = 6, kCeiling = 7, kRelease = 8 };   // the output safety stage (plan, addendum 2)
enum : std::uint32_t {
    kFilter = 0, kCutoff = 1, kReso = 2, kDrive = 3, kLevel = 4,
    kHowlMode = 100, kHowlCharacter = 101, kHowlHpCutoff = 102, kHowlHpPeak = 103,
    kCascadeMode = 200, kCascadeComp = 201,
    kPrismMode = 300, kPrismMorph = 301,
    kSquelchComp = 401, kSquelchThin = 402,
    kKnob1 = 900, kKnobCount = 8,
};
constexpr std::uint32_t slotId(int slot, std::uint32_t n) { return std::uint32_t(1000 * (slot + 1)) + n; }
constexpr int kSlots = 2;

// the filter selector: 64 fixed positions (a fifth filter must not move the saved ones)
enum : int { kFilterEmpty = 0, kFilterHowl = 1, kFilterCascade = 2, kFilterPrism = 3, kFilterSquelch = 4, kFilterMyScript = 63, kFilterPositions = 64 };
enum : int { kQualityAuto = 0, kQualityEco = 1, kQualityGood = 2 };

const shell::ParamList& params();                 // the 54 parameters, in the order the host lists them
std::size_t paramIndex(std::uint32_t id);         // params().size() when unknown

// One link from a slot parameter to a script parameter, by the script's name.
struct ScriptLink {
    int filter;                 // kFilterHowl..kFilterSquelch
    const char* scriptName;     // as in the script's @param line
    std::uint32_t slotParam;    // the n of slotId()
    enum Xform { Plain, Percent, DB } xform;
};
const ScriptLink* scriptLinks(std::size_t* count);

// Fill a script's parameter array (by declared order) from one slot's plain values. `slotPlain[n]` is
// indexed by the slot parameter order in params() (0..kSlotParamCount-1). Unlinked parameters keep the script's
// own default. `eco` selects Quality 0.
inline constexpr std::size_t kSlotParamCount = 23;
void scriptValues(const aot::FilterInfo& info, int filterPosition, const double* slotPlain, bool eco, float* out);

// The linking check the tests run: every name must exist in its script with a compatible range.
// Returns the empty string when all is well, else a message naming the first problem.
std::string checkLinks();
std::string checkLinks(const ScriptLink* links, std::size_t count);   // the same check for any list (the test's control)

const aot::FilterInfo* filterInfo(int position);   // nullptr for empty/unknown positions

} // namespace fp
