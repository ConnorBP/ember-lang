// hb_params.hpp - Hearthbox's parameter list (plan_MUSIC_PLUGIN 5.3): 125 parameters with fixed ids, and one hidden counter.
// An id never changes its meaning, range, curve or step count (a test pins the list). New parameters go at the end.
#pragma once

#include "seq.hpp"
#include "shell_params.hpp"

namespace hb {

enum : std::uint32_t {
    kBypass = 1, kOutputGain = 3, kQuality = 5, kLimOn = 6, kCeiling = 7, kRelease = 8,
    kChangeCounter = 9,                          // hidden: counts changes of the tune, so a host that ignores setDirty still saves
    kRun = 20, kSpeed = 21, kStart = 22, kChange = 23, kSection = 24, kKeys = 25, kTranspose = 26, kMode = 27, kSound = 28,
    kOutputs = 29, kMidiOut = 30, kArpGrid = 31,
    kLeadGlide = 1050,
    kKit = 5060, kKitTune = 5061, kKick = 5062, kSnare = 5063, kHat = 5064,
};
// offsets inside a part's block (part base: Lead 1000, Bass 2000, Arp 3000, Chords 4000, Drums 5000)
enum : std::uint32_t {
    pLevel = 0, pPan = 1, pMute = 2, pSolo = 3, pVary = 4,
    pFilter = 10, pCutoff = 11, pReso = 12, pDrive = 13, pFLevel = 14, pFMode = 15, pShape = 16, pEnv = 17, pEnvDecay = 18,
    pWave = 30, pOctave = 31, pVoices = 32, pDetune = 33, pSub = 34, pAttack = 35, pLength = 36, pVibrato = 37,
};
constexpr std::uint32_t partBase(int part) { return std::uint32_t(1000 * (part + 1)); }
constexpr std::uint32_t partId(int part, std::uint32_t off) { return partBase(part) + off; }

enum : int { kQualityAuto = 0, kQualityEco = 1, kQualityGood = 2 };
enum : int { kSpeedHalf = 0, kSpeedNormal = 1, kSpeedDouble = 2 };
enum : int { kStartProject = 0, kStartFromPlay = 1 };
enum : int { kChangeAtOnce = 0, kChangeNextBar = 1, kChangeNextPass = 2 };
enum : int { kKeysKey = 0, kKeysTranspose = 1, kKeysTrigger = 2, kKeysPlayLead = 3, kKeysOff = 4 };
enum : int { kSoundConsole = 0, kSoundStudio = 1 };
enum : int { kOutMix = 0, kOutSeparate = 1 };
enum : int { kGridConsole = 0, kGridEven = 1 };
enum : int { kFilterNone = 0, kFilterHowl = 1, kFilterCascade = 2, kFilterPrism = 3, kFilterSquelch = 4, kFilterMyScript = 63, kFilterPositions = 64 };

constexpr std::size_t kParamCount = 126;          // 125 and the hidden counter

const shell::ParamList& params();
std::size_t paramIndex(std::uint32_t id);         // params().size() when unknown

} // namespace hb
