// hb_control.hpp - Hearthbox's private interface for the test host: make and read the tune, read the MIDI file, without a window.
// Not part of what a music program sees; its id is Hearthbox's own.
#pragma once

#include "vst3_view_abi.hpp"

namespace hb {

using namespace Steinberg;

class IHearthControl : public FUnknown {
public:
    virtual int32 PLUGIN_API getText(char* buf, int32 cap) = 0;                 // length of the text; copies up to cap (not terminated)
    virtual tresult PLUGIN_API setText(const char* text, int32 len) = 0;       // false: the tune does not parse and nothing changed
    virtual tresult PLUGIN_API getRecipe(int32* f24) = 0;                       // the 24 fields of hb_state.hpp
    virtual tresult PLUGIN_API setRecipe(const int32* f24) = 0;
    virtual tresult PLUGIN_API generateTune(int32 part) = 0;                        // -1 a new tune, 0..4 one part again
    virtual int32 PLUGIN_API midiFile(double tempo, int32 bars, int32 startBar, uint8* buf, int32 cap) = 0;   // size; copies up to cap
    virtual void PLUGIN_API setListen(TBool on) = 0;
    virtual int64 PLUGIN_API stepNow() = 0;
    virtual int32 PLUGIN_API sectionNow() = 0;
    virtual int32 PLUGIN_API exactPath() = 0;
    virtual int64 PLUGIN_API globalPos() = 0;
    virtual int64 PLUGIN_API nonFinite() = 0;
    virtual int32 PLUGIN_API latencyNow() = 0;
    virtual int32 PLUGIN_API memoryProbe() = 0;                                  // runs the engine's memory failsafe check inside the plugin's own copy of the library; 1 when it is switched off
    static inline constexpr FUID iid {0x48454152, 0x5448424F, 0x58435452, 0x4C544553};     // "HEARTHBOXCTRLTES"
};

} // namespace hb
