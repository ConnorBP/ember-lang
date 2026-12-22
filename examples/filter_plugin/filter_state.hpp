// filter_state.hpp - the saved state: a list of tagged chunks.
//
//   "CBXS" u32 version, then chunks: tag[4] u32 length bytes
//   PARM: u32 count, then count x (u32 id, f64 normalised value)
//
// Unknown chunks and unknown ids are skipped on load and kept on save, so a newer file survives an older plugin.
// Delay lines and filter memory are not saved: a project must not open with a ringing filter.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace fp {

struct StateData {
    std::vector<std::pair<std::uint32_t, double>> values;      // (id, normalised)
    std::vector<std::uint8_t> unknown;                         // raw chunks this version does not know
};

std::vector<std::uint8_t> saveState(const StateData& s);
// false when the bytes are not a state at all; damaged parts are skipped, never trusted
bool loadState(const std::uint8_t* data, std::size_t size, StateData& out);

inline constexpr std::size_t kMaxStateBytes = 4u << 20;

} // namespace fp
