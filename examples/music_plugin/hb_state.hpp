// hb_state.hpp - the saved state of a project (plan_MUSIC_PLUGIN 4.2): a list of tagged chunks.
//
//   "HBXS" u32 version, then chunks: tag[4] u32 length bytes
//   PARM  u32 count, then count x (u32 id, f64 normalised value)
//   TUNE  the tune text (up to 4,096 bytes): the tune itself
//   MAKE  the recipe that wrote it (mood, key, ..., locks, edited), as little-endian i32 fields
//   VIEW  u32 page, u32 selected part
//
// Unknown chunks and unknown ids are skipped on load and kept on save, so a newer file survives an older plugin. Nothing here runs
// the generator: a project opens from the text alone. Voices, filter memory and delay lines are not saved.
#pragma once

#include "make.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hb {

struct StateData {
    std::vector<std::pair<std::uint32_t, double>> values;      // (id, normalised)
    bool haveTune {false};
    std::string tune;
    bool haveRecipe {false};
    Recipe recipe;
    std::uint32_t page {0}, selected {0};
    std::vector<std::uint8_t> unknown;
};

inline constexpr std::size_t kMaxTuneText = 4096;
inline constexpr std::size_t kMaxStateBytes = 1u << 20;

inline constexpr int kRecipeInts = 24;
// the recipe as 24 little-endian-neutral ints (the MAKE chunk's fields; also what the test interface passes), and back with every field clamped
void recipeToInts(const Recipe& r, int* f);
void recipeFromInts(const int* f, Recipe& r);

std::vector<std::uint8_t> saveState(const StateData& s);
// false when the bytes are not a state at all; damaged parts are skipped, never trusted
bool loadState(const std::uint8_t* data, std::size_t size, StateData& out);

} // namespace hb
