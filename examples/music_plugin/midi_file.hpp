// midi_file.hpp - the tune as a Standard MIDI File (plan_MUSIC_PLUGIN 7.2): format 1, 480 ticks a beat, a track of its own for
// the tempo and time signature, then one named track for each part. Notes, channels and lengths are the ones the plugin sends live.
#pragma once

#include "seq.hpp"

#include <cstdint>
#include <vector>

namespace hb {

struct MidiOpts {
    double tempo {120.0};          // beats a minute of the file
    int startBar {0};              // the bar of the tune the file starts at
    int bars {0};                  // 0: one pass of the order
    int partMask {0x1F};           // bit per Part (kLead .. kDrums)
    int transpose {0};             // the live controls of the sequencer, as they are when the file is made
    int modeOverride {-1};
    int section {-1};
    bool varyOff[4] {false, false, false, false};
    const char* title {"hearthbox"};
};

std::vector<std::uint8_t> makeMidiFile(const TuneBox& tune, const MidiOpts& o);

// One note as read back from a file (the tests' reader lives in the tests; this is the shape only)
struct MidiNote { int track {0}, chan {0}, pitch {0}, vel {0}; std::int64_t on {0}, off {0}; };

} // namespace hb
