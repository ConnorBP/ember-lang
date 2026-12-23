// hb_presets.hpp - Hearthbox's starting tunes: six in the Console sound (the Music tool's own presets, note for note) and twelve in
// the Studio sound, each with its own sound settings; and the player's own, kept as small text files. A preset is the recipe of a
// tune, the values of the parameters it covers (all others stay as they are) and, for the player's own, the tune text itself.
#pragma once

#include "make.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace hb {

struct PresetValue { std::uint32_t id; double plain; };

struct Preset {
    std::string name;
    int group {0};                     // 0 CONSOLE, 1 STUDIO, 2 MINE
    Recipe recipe;
    std::vector<PresetValue> v;        // plain values; the covered parameters not named here go back to their defaults
    std::string text;                  // the player's own: the tune as written; empty for the factory ones (made from the recipe)
    bool user {false};
};

// Is this parameter part of a preset? The mix of the host (output gain, limiter, quality), transport, keys, mute and solo are not.
bool presetCovers(std::uint32_t id);
const std::vector<Preset>& factoryPresets();
const char* presetGroupName(int group);

// "name = ..." lines (parameter names as the host shows them), then a line "tune" and the text. Any editor works.
std::string presetToText(const Preset& p);
bool presetFromText(const std::string& text, Preset& out, std::string* error = nullptr);

// the player's presets: <folder>/presets/*.txt, sorted by name; a file that does not read is skipped
std::vector<Preset> loadUserPresets(const std::string& folder);
// writes <folder>/presets/<name>.txt (the next free "MINE 01" when `name` is empty); returns the name used, or "" when it failed
std::string saveUserPreset(const std::string& folder, const Preset& p, const std::string& name);

// the factory preset's tune text and a user preset's: the text a screen hands to the project
std::string slugOf(const std::string& name);

} // namespace hb
