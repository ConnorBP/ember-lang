// Fresh random seed for every cart load in the windowed native host.
//
// Without this, every start of the program (and every cold load inside it) plays the same random numbers, because
// pocket_host.cpp seeds the cart RNG once with the constant kDefaultSeed. The web page picks a new seed per load; the
// handheld now does the same, unless the run is meant to be repeatable (see wants_fresh_seed).
#pragma once

#include <chrono>
#include <cstdint>
#include <random>

namespace ember::pocket {

// True only for an interactive (windowed) run with nothing asking for repeatability: --headless, --seed, --ticks and
// --input each keep today's deterministic behaviour (golden hashes, scripted tests, replays).
inline bool wants_fresh_seed(bool headless, bool seed_given, bool ticks_given, bool has_input) {
    return !headless && !seed_given && !ticks_given && !has_input;
}

inline uint64_t splitmix64(uint64_t& s) {
    uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

// A positive odd 31-bit seed (the page's range). std::random_device where it works, mixed with the clocks and a counter
// so that a device that returns a constant (or throws) still gives a different seed each call.
inline uint32_t fresh_seed() {
    static uint64_t counter = 0;
    uint64_t s = 0x243f6a8885a308d3ULL + (++counter) * 0x9e3779b97f4a7c15ULL;
    try {
        std::random_device rd;
        s ^= (uint64_t(rd()) << 32) | uint64_t(rd());
    } catch (...) {
    }
    s ^= uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
    uint64_t t = uint64_t(std::chrono::system_clock::now().time_since_epoch().count());
    s = splitmix64(s) ^ splitmix64(t);
    return uint32_t(splitmix64(s) & 0x7fffffffu) | 1u;
}

}  // namespace ember::pocket
