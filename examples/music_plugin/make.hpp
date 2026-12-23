// make.hpp - making a tune: the generator (compiled Ember, examples/music/music_gen.ember) behind the plugin's recipe, locks,
// slides and vary lines, and the text of the tune. Control thread only; never called from the audio call.
#pragma once

#include "seq.hpp"

#include <cstdint>
#include <string>

namespace hb {

// The recipe that wrote a tune. The tune text is the tune; this is how it was made.
struct Recipe {
    int mood {0};                 // 0 calm, 1 tense, 2 upbeat, 3 wistful
    int key {5}, mode {6}, bars {4}, tps {10};
    int seed {1};
    int rolls[5] {0, 0, 0, 0, 0};     // lead, bass, arp (unused by the generator), drums, chords: the generator's own lanes 0, 1, 2, 3, 4
    int slideRoll {0};
    bool drums {true}, arp {true};
    int slides {0};               // 0 off, 1 few, 2 many
    bool vary {false};            // write the default vary lines
    int lw {-1}, lv {-1};         // lead wave and volume; -1: the mood's
    int glide {60};
    unsigned locks {0};           // bit per Part: kLead, kBass, kArp, kChords, kDrums
    bool edited {false};          // the text was changed by hand after the recipe wrote it
    char name[24] {'t', 'o', 'w', 'n', 0};
};

// The five rows of the main section as the generator and the text hold them (no bar lines).
struct Rows {
    std::string lead, bass, arp, drums, chords;
};

extern const char* const kMoodNames[4];
extern const char* const kKeyNames[12];
extern const char* const kModeWords[8];
extern const char* const kWaveWords[4];

class Maker {
public:
    Maker();
    ~Maker();
    Maker(const Maker&) = delete;
    Maker& operator=(const Maker&) = delete;
    bool ok() const;

    // Generate rows for the recipe. Parts locked in r.locks are taken from `prior` and kept (and the others are built to fit them).
    // `fit` runs the voice pass, as the Music tool does. When `restoreLocked` the locked arpeggio and drums are put back after it.
    bool run(const Recipe& r, const Rows& prior, bool fit, bool restoreLocked, Rows& out);

    // a new tune: every unlocked part is built again, locked parts stay (plan 4.2)
    bool makeTune(const Recipe& r, const Rows& prior, Rows& out);
    // one part again: its roll goes up by one, the others stay (the Music tool's reroll)
    bool reroll(Recipe& r, int part, const Rows& prior, Rows& out);

private:
    struct Impl;
    Impl* d_;
};

// The slide pass: a few or many '~' in the lead row (plan 4.3)
void applySlides(const Recipe& r, Rows& rows);

// The text of a tune: the main section of the recipe and rows, vary lines when asked. `tail` is added as it is (sections, order).
std::string printTune(const Recipe& r, const Rows& rows, const std::string& tail = "");

// The rows of the main section of a text, the way the sequencer reads them (bar lines dropped); false when a row is missing
bool rowsFromText(const std::string& text, Rows& rows);
// The text from the first `section` or `order` line on
std::string tailOfText(const std::string& text);

inline const char* moodName(int m) { return kMoodNames[m & 3]; }

} // namespace hb
