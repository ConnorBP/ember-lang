// filter_presets.hpp - the factory presets (named after sounds), the player's presets as small text files, and the
// rules for what a preset covers. A preset is a list of (parameter id, plain value); everything it does not name
// is at its default. Bypass, Input, Quality and the safety stage's three controls are never part of a preset: a
// preset must not switch off the limiter or change what the host's channel is doing.
#pragma once

#include "filter_params.hpp"

#include <string>
#include <vector>

namespace fp {

struct PresetValue { std::uint32_t id; double plain; };
struct Preset {
    std::string name;
    int group {0};                       // 1..4 the filter in slot A, 5 for presets that use both slots
    std::vector<PresetValue> v;
    bool user {false};
};

bool presetCovers(std::uint32_t id);                        // is this parameter part of a preset
const std::vector<Preset>& factoryPresets();
const char* presetGroupName(int group);                     // "HOWL" ... "STACKS", "MINE"

// Plain value of every parameter, by index in params(); uncovered parameters are NaN.
std::vector<double> presetPlain(const Preset& p);

// The text form: "name = ...", then "A Cutoff = 900" lines (names as the host shows them). Any editor works.
std::string presetToText(const std::vector<double>& plainByIndex, const std::string& name);
bool presetFromText(const std::string& text, Preset& out, std::string* error = nullptr);

// The player's presets: <folder>/presets/*.txt, sorted by name. A file that does not read is skipped.
std::vector<Preset> loadUserPresets(const std::string& folder);
// Writes the next free "MINE 01"... when `name` is empty, else `name`. Returns the name used, or "" on failure.
std::string saveUserPreset(const std::string& folder, const std::vector<double>& plainByIndex, const std::string& name);

// The five numbers the window shows when a preset differs from what is playing: true when every covered value is
// within a hair of the preset's.
bool presetMatches(const std::vector<double>& preset, const std::vector<double>& current);

} // namespace fp
