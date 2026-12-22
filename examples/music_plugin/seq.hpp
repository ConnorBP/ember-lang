// seq.hpp - the console's music sequencer (console/core/console_music.inc, included unmodified in seq.cpp) as an
// object a plugin instance owns. Nothing of the console's headers leaks out of this one.
//
//   TuneBox  a parsed tune in a fixed-size block (copyable, no allocation): what the window's thread hands to the audio call.
//   Seq      runs a tune step by step, can jump to any step (the state of a play-through), and says which part and
//            which MIDI note every record of the console's own event stream belongs to.
#pragma once

#include <cstdint>
#include <string>

namespace hb {

inline constexpr int kTuneBytes = 16384;       // seq.cpp asserts that a console Tune fits
inline constexpr int kMusicBytes = 65536;      // ... and a console Music

struct TuneBox {
    alignas(16) unsigned char raw[kTuneBytes];
    bool valid {false};
    TuneBox() { raw[0] = 0; }
};

// the parts, in the order of the parameter ids
enum Part : int { kLead = 0, kBass = 1, kArp = 2, kChords = 3, kDrums = 4, kParts = 5 };

// One record of the console's stream, with what the record does not say.
struct Rec {
    int part {0};
    int sub {0};            // drums: 0 kick, 1 snare, 2 hat
    std::int32_t wave {0}, f0 {0}, f1 {0}, ms {0}, vol {0};   // the console's own five fields
    int midi {0};           // the note
    int steps {1};          // length in steps (lead, bass, chords); 0 for arp and drums
    bool hold {false}, slide {false};
};

struct TuneInfo {
    char name[24] {};
    int tps {8}, key {0}, mode {0}, lead {0}, vol {8};
    int sections {1};       // main and the named ones
    int bars[5] {};         // bars of each section
    int orderLen {0};
    int vary {0};           // 1 when the main section has vary rules
    int passBars {1};       // bars in one pass of the order (or of the main section when there is no order)
    int key2[5] {};         // key of each section
};

// Parse the console's tune text (the Music tool's own parser). On a reject: false and `err` holds the console's message.
bool parseTune(const char* text, int len, TuneBox& out, std::string& err);
bool tuneInfo(const TuneBox& t, TuneInfo& out);

class Seq {
public:
    Seq();
    ~Seq();
    Seq(const Seq&) = delete;
    Seq& operator=(const Seq&) = delete;

    // Put a tune in and stand before its step 0. Live controls are not reset.
    void load(const TuneBox& t);
    // Stand before step `n` of the tune, in the state of a play-through (n may be any step >= 0).
    void seek(std::int64_t n, int preroll = 8);     // preroll: bars run silently first (the tests' control uses 0)

    // Live controls (the console's own: key shift, mode, section, per-part vary)
    void setTranspose(int semis);
    void setModeOverride(int mode);        // -1: the tune's
    void setSection(int index);            // -1: follow the order; 0 main, 1..4 the named ones
    void setVaryOff(int lane, bool off);   // lane 0..3 = lead, bass, arp, drums

    // Run the next step (the first tick of it). Writes up to 12 records and returns how many.
    int step(Rec* out);
    // Ticks in the step just run (the tune's tps now); the later ticks of the step are 1 .. ticks() - 1.
    int ticks() const;
    // Run the j-th later tick: at most one record (an arpeggio note).
    int tick(Rec* out);

    // Where the step just run was
    int section() const;                   // 0 main, 1..4
    int stepInSection() const;             // 0 .. bars*16 - 1
    int barsOfSection() const;
    std::int64_t barCount() const;         // the console's bar counter (what vary is keyed on)
    int tps() const;
    int arpTicks() const;                  // ticks between the arpeggio's notes now (0: none)
    bool hasTune() const { return loaded_; }

    struct Impl;
private:
    Impl* d_;
    bool loaded_ {false};
};

} // namespace hb
