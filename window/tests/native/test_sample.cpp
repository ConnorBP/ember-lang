// test_sample.cpp - T1, the native part: the run that was played in the sample's page (tests/sample_run.txt, made by tests/browser/play_sample.mjs) gives the
// same results and the same state hash here as in Chromium, Node and workerd, which read the same file.
#include "test_util.hpp"

#include <map>

using namespace ewt;

EW_TEST(sample_run_as_in_the_browser) {
    std::map<std::string, std::string> f;
    for (const std::string& l : split(read_file(g_window_dir + "/tests/sample_run.txt"), '\n')) {
        const std::vector<std::string> p = split(l, '\t');
        if (p.size() == 2 && l[0] != '#') f[p[0]] = p[1];
    }
    CHECK(!f["log"].empty());
    if (f["log"].empty()) return;
    const std::string src = read_file(g_window_dir + "/sample/arena.ember");
    const std::vector<uint8_t> log = from_hex(f["log"]);
    EwLimits lim = kDefaultLimits;
    lim.steps = uint32_t(std::stoul(f["limit_steps"]));
    lim.work_step = uint32_t(std::stoul(f["limit_work_step"]));
    const uint32_t seed = uint32_t(std::stoul(f["seed"]));
    auto play = [&](uint32_t s, const std::vector<uint8_t>& l) {
        return ew_replay(reinterpret_cast<const uint8_t*>(src.data()), uint32_t(src.size()), s, &lim, l.data(), uint32_t(l.size()), EW_ANY_ENGINE);
    };
    EwRun* r = play(seed, log);
    CHECK_EQ(ew_reason(r), (int)EW_OK);
    CHECK_EQ(std::to_string(ew_steps(r)), f["steps"]);
    CHECK_EQ(std::to_string(ew_finish_reason(r)), f["finish_reason"]);
    CHECK_EQ(h(ew_state_hash(r)), f["state_hash"]);
    std::string res;
    for (int i = 0; i < kResultSlots; ++i) res += (i ? " " : "") + std::to_string(ew_results(r)[i]);
    CHECK_EQ(res, f["results"]);
    ew_destroy(r);
    // control: one bit of the seed, in the log too, gives another run
    std::vector<uint8_t> other = log;
    other[EW_L_SEED] ^= 1;
    r = play(seed ^ 1, other);
    CHECK(ew_steps(r) > 0);
    CHECK(h(ew_state_hash(r)) != f["state_hash"]);
    ew_destroy(r);
}
