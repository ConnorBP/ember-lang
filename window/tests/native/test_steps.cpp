// test_steps.cpp - the two games of tests/games, compared with tests/steps.txt after every step (state hash, work, status). The same file is played in Node, workerd
// and Chromium (tests/wasm/proof.mjs): the native core, another compiler and another processor's floats, must say the same. Here also under the sanitizers.
#include "test_util.hpp"

using namespace ewt;

namespace {
struct Steps { std::string source, chain, hash; uint32_t seed = 0, steps = 0; std::vector<uint8_t> log; };

// the log's records, read by its rules (header, "the log, version 2"); the logs of steps.txt are good ones, without params
std::vector<EwInput> records_of(const std::vector<uint8_t>& log) {
    std::vector<EwInput> out; EwInput c = blank(); size_t at = kLogHead;
    auto num = [&] { uint64_t v = 0; for (int s = 0;; s += 7) { const uint8_t b = log[at++]; v |= uint64_t(b & 127) << s; if (b < 128) return v; } };
    auto diff = [&] { const uint64_t v = num(); return (v & 1) ? -int((v + 1) / 2) : int(v / 2); };
    while (at < log.size()) {
        const uint8_t op = log[at++];
        if (op & kLogRepeat) { const uint64_t n = op == 255 ? 128 + num() : (op & 127) + 1u; out.insert(out.end(), size_t(n), c); continue; }
        if (op & kLogMouse) { c.mouse_x = int16_t(c.mouse_x + diff()); c.mouse_y = int16_t(c.mouse_y + diff()); }
        if (op & kLogKeys) for (int n = log[at++]; n > 0; --n) { const uint8_t k = log[at++]; c.keys[k >> 5] ^= 1u << (k & 31); }
        if (op & kLogButtons) c.buttons = log[at++];
        if (op & kLogFlags) c.flags = log[at++];
        if (op & kLogWheel) c.wheel = int8_t(log[at++]);
        out.push_back(c);
    }
    return out;
}

// the hash over the lines "step hash units status", as playSteps in proof.mjs makes it
std::string chain_of(const Steps& s, const std::vector<EwInput>& in, bool loud) {
    uint64_t chain = kHashStart;
    auto note = [&](Game& g) {
        const std::string l = std::to_string(ew_steps(g.run)) + " " + h(g.hash()) + " " + std::to_string(ew_units_run(g.run)) + " " + std::to_string(g.status()) + "\n";
        for (char c : l) chain = (chain ^ uint8_t(c)) * kHashFactor;
    };
    Game other, g(s.source, s.seed, loud ? EW_SOUND : 0);
    if (loud) other.start(s.source, s.seed ^ 5, EW_SOUND);
    note(g);
    for (size_t i = 0; i < in.size() && g.status() == EW_RUNNING; ++i) {
        if (loud) { other.step(&in[(i * 3) % in.size()]); if (i % 3 == 0) ew_draw(other.run, int32_t(i & 255), 900, 700); }
        g.step(&in[i]);
        if (loud) for (int k = 0; k < int(i % 4); ++k) ew_draw(g.run, k * 60, 640 + int32_t(i), 360 + k);
        note(g);
    }
    CHECK_MSG(g.hash() != 0 && h(g.hash()) == s.hash, "the state at the end: " + h(g.hash()) + ", wanted " + s.hash);
    char t[20]; std::snprintf(t, sizeof t, "%016llx", (unsigned long long)chain); return t;
}
}  // namespace

EW_TEST(every_step_as_in_the_other_places) {
    int games = 0;
    for (const std::string& l : split(read_file(g_window_dir + "/tests/steps.txt"), '\n')) {
        const std::vector<std::string> p = split(l, '\t');
        if (l.empty() || l[0] == '#' || p.size() != 6) continue;
        ++games;
        Steps s; s.source = read_file(g_window_dir + "/tests/games/" + p[0] + ".ember"); s.seed = uint32_t(std::stoul(p[1])); s.steps = uint32_t(std::stoul(p[2])); s.chain = p[3]; s.hash = p[4]; s.log = from_hex(p[5]);
        std::vector<EwInput> in = records_of(s.log);
        CHECK_EQ(in.size(), size_t(s.steps));
        CHECK_EQ(chain_of(s, in, false), s.chain);
        CHECK_EQ(chain_of(s, in, true), s.chain);                  // drawn, heard, beside another run of the same game
        EwRun* r = ew_replay(reinterpret_cast<const uint8_t*>(s.source.data()), uint32_t(s.source.size()), s.seed, nullptr, s.log.data(), uint32_t(s.log.size()), EW_ANY_ENGINE);
        CHECK_EQ(ew_reason(r), (int)EW_OK); CHECK_EQ(h(ew_state_hash(r)), s.hash);
        ew_destroy(r);
        // the control: a value that a run leaves in a static variable (step() is one too high in every run after the first)
        ew_test_fault("static_leak", true);
        { Game warm("@on_step fn s() { result(0, step()); }"); warm.step(); }
        Game bad(s.source, s.seed); bad.step(&in[0]); ew_test_fault_clear();
        Game good(s.source, s.seed); good.step(&in[0]);
        CHECK(bad.hash() != good.hash());
    }
    CHECK_EQ(games, 2);
}
