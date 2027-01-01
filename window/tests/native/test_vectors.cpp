// test_vectors.cpp - window/tests/contract/vectors.txt, made by the second implementation in JavaScript (reference.mjs): random numbers, two good
// logs with their results and hashes and pictures, and the bad logs with the reason each must be refused for.
#include "test_util.hpp"

#include <cstring>

using namespace ewt;

namespace {
struct Vectors {
    std::string source;
    std::vector<std::vector<std::string>> lines;
    bool load() {
        source = read_file(g_window_dir + "/tests/contract/contract_game.ember");
        const std::string text = read_file(g_window_dir + "/tests/contract/vectors.txt");
        for (const std::string& l : split(text, '\n'))
            if (!l.empty()) lines.push_back(split(l, '\t'));
        return !source.empty() && !lines.empty();
    }
};
// a log of the vectors, decoded by hand (a third reader, plain and slow): one EwInput per step
std::vector<EwInput> decode(const std::vector<uint8_t>& log) {
    std::vector<EwInput> out;
    EwInput cur{};
    size_t at = kLogHead + 8 * (size_t(log[EW_L_PARAMS]) | size_t(log[EW_L_PARAMS + 1]) << 8);
    auto var = [&]() { uint64_t v = 0; int sh = 0; while (true) { const uint8_t b = log[at++]; v |= uint64_t(b & 127) << sh; sh += 7; if (b < 128) break; } return v; };
    auto unzig = [](uint64_t v) { return (v & 1) ? -int64_t((v + 1) / 2) : int64_t(v / 2); };
    while (at < log.size()) {
        const uint8_t op = log[at++];
        if (op & 128) { const uint64_t n = op == 255 ? 128 + var() : (op & 127) + 1; for (uint64_t i = 0; i < n; ++i) out.push_back(cur); continue; }
        if (op & 1) { const int64_t dx = unzig(var()), dy = unzig(var()); cur.mouse_x = int16_t(cur.mouse_x + dx); cur.mouse_y = int16_t(cur.mouse_y + dy); }
        if (op & 2) { const int n = log[at++]; for (int i = 0; i < n; ++i) { const int k = log[at++]; cur.keys[k >> 5] ^= 1u << (k & 31); } }
        if (op & 4) cur.buttons = log[at++];
        if (op & 8) cur.flags = log[at++];
        if (op & 16) cur.wheel = int8_t(log[at++]);
        out.push_back(cur);
    }
    return out;
}
}  // namespace

EW_TEST(vectors_random) {
    // rnd() is the stream of the header: same numbers as the twin, through a game that writes them to the result slots
    Vectors v; CHECK(v.load());
    int n = 0;
    for (const auto& l : v.lines) {
        if (l[0] != "random") continue;
        const uint32_t seed = uint32_t(std::stoul(l[1]));
        Game g(step_game("", "result(0, rnd(6)); result(1, rnd(1000)); result(2, rnd(4294967296)); result(3, rnd(1)); result(4, rnd(9007199254740991)); finish(0);"), seed);
        CHECK_EQ(g.status(), (int)EW_RUNNING);
        CHECK_EQ(g.step(), (int)EW_FINISHED);
        for (int i = 0; i < 5; ++i) CHECK_EQ(std::to_string(g.result(i)), l[2 + i]);
        ++n;
    }
    CHECK_EQ(n, 4);
}

EW_TEST(vectors_good_and_picture) {
    Vectors v; CHECK(v.load());
    int good = 0, pics = 0;
    for (const auto& l : v.lines) {
        if (l[0] != "good") continue;
        const uint32_t seed = uint32_t(std::stoul(l[2]));
        const std::vector<uint8_t> log = from_hex(l[3]);
        const std::string name = l[1];
        auto check_run = [&](EwRun* run, const char* how) {
            CHECK_MSG(ew_status(run) == EW_FINISHED, name + " " + how);
            CHECK_MSG(std::to_string(ew_steps(run)) == l[4], name + " " + how + " steps");
            CHECK_MSG(std::to_string(ew_finish_reason(run)) == l[5], name + " " + how + " reason");
            CHECK_MSG(hash_text(ew_state_hash(run)) == l[6], name + " " + how + " hash " + hash_text(ew_state_hash(run)) + " wanted " + l[6]);
            for (int i = 0; i < 16; ++i) CHECK_MSG(std::to_string(ew_results(run)[i]) == l[7 + i], name + " " + how + " result " + std::to_string(i));
        };
        // the replay, and the log written again byte for byte
        EwRun* rp = ew_replay(reinterpret_cast<const uint8_t*>(v.source.data()), uint32_t(v.source.size()), seed, nullptr, log.data(), uint32_t(log.size()), EW_ANY_ENGINE | EW_RECORD);
        CHECK(rp != nullptr);
        CHECK_EQ(ew_reason(rp), 0);
        check_run(rp, "replay");
        uint32_t n = 0;
        const uint8_t* again = ew_log(rp, &n);
        CHECK_EQ((size_t)n, log.size());
        if (again && n == log.size()) {
            // the engine hash is part of the head: natively it is the same as the vectors', as a module it is stamped
            std::vector<uint8_t> a(again, again + n), b = log;
            std::fill(a.begin() + EW_L_ENGINE, a.begin() + EW_L_ENGINE + 32, 0); std::fill(b.begin() + EW_L_ENGINE, b.begin() + EW_L_ENGINE + 32, 0);
            CHECK_MSG(a == b, name + ": a log read is written again byte for byte");
        }
        ew_destroy(rp);
        // the same steps played live
        const std::vector<EwInput> steps = decode(log);
        Game g(v.source, seed, EW_RECORD);
        CHECK_EQ(g.status(), (int)EW_RUNNING);
        for (const EwInput& in : steps) { CHECK(g.step(&in) >= 0); }
        check_run(g.run, "live");
        // the picture
        for (const auto& p : v.lines) {
            if (p[0] != "picture" || p[1] != name) continue;
            CHECK_EQ(ew_draw(g.run, 0, 320, 180), 0);
            uint32_t words = 0;
            const uint32_t* list = ew_draw_list(g.run, &words);
            CHECK_MSG(to_hex(reinterpret_cast<const uint8_t*>(list), words * 4) == p[2], name + ": picture " + to_hex(reinterpret_cast<const uint8_t*>(list), words * 4));
            // the picture does not change the run
            CHECK_MSG(hash_text(ew_state_hash(g.run)) == l[6], name + ": hash after drawing");
            ++pics;
        }
        ++good;
    }
    CHECK_EQ(good, 2);
    CHECK_EQ(pics, 2);
}

EW_TEST(vectors_bad_logs) {
    Vectors v; CHECK(v.load());
    int n = 0;
    for (const auto& l : v.lines) {
        if (l[0] != "bad") continue;
        const int want = std::stoi(l[2]);
        const std::vector<uint8_t> log = l[3] == "-" ? std::vector<uint8_t>() : from_hex(l[3]);
        EwRun* r = ew_replay(reinterpret_cast<const uint8_t*>(v.source.data()), uint32_t(v.source.size()), 12345, nullptr, log.data(), uint32_t(log.size()), EW_ANY_ENGINE);
        CHECK(r != nullptr);
        CHECK_MSG(ew_reason(r) == want, l[1] + ": reason " + std::to_string(ew_reason(r)) + ", wanted " + std::to_string(want));
        ew_destroy(r);
        ++n;
    }
    CHECK(n >= 48);
}

// contract_params.ember: the same questions for runs with params
EW_TEST(vectors_params) {
    Vectors v; CHECK(v.load());
    const std::string source = read_file(g_window_dir + "/tests/contract/contract_params.ember");
    auto list_of = [](const std::string& t) { std::vector<int64_t> out; if (t != "-") for (const std::string& n : split(t, ' ')) out.push_back(std::stoll(n)); return out; };
    auto replay = [&](uint32_t seed, const std::vector<int64_t>& params, const std::vector<uint8_t>& log) {
        return ew_replay(reinterpret_cast<const uint8_t*>(source.data()), uint32_t(source.size()), seed, nullptr, log.data(), uint32_t(log.size()), EW_ANY_ENGINE | EW_RECORD, params.data(), uint32_t(params.size()));
    };
    std::vector<int64_t> room;
    int good = 0, bad = 0;
    for (const auto& l : v.lines) {
        if (l[0] != "pgood") continue;
        const std::string name = l[1];
        const std::vector<int64_t> params = list_of(l[2]);
        const uint32_t seed = uint32_t(std::stoul(l[3]));
        const std::vector<uint8_t> log = from_hex(l[4]);
        if (name == "room") room = params;
        auto check_run = [&](EwRun* run, const char* how) {
            CHECK_MSG(ew_status(run) == EW_FINISHED && std::to_string(ew_steps(run)) == l[5] && std::to_string(ew_finish_reason(run)) == l[6], name + " " + how);
            CHECK_MSG(hash_text(ew_state_hash(run)) == l[7], name + " " + how + " hash " + hash_text(ew_state_hash(run)) + " wanted " + l[7]);
            for (int i = 0; i < 16; ++i) CHECK_MSG(std::to_string(ew_results(run)[i]) == l[8 + i], name + " " + how + " result " + std::to_string(i));
        };
        EwRun* r = replay(seed, params, log);
        CHECK_EQ(ew_reason(r), 0);
        check_run(r, "replay");
        uint32_t n = 0;
        const uint8_t* again = ew_log(r, &n);
        CHECK_MSG(n == log.size() && std::memcmp(again, log.data(), n) == 0, name + ": a log read is written again byte for byte");
        ew_destroy(r);
        Game g(source, seed, EW_RECORD, nullptr, params);
        for (const EwInput& in : decode(log)) CHECK(g.step(&in) >= 0);
        check_run(g.run, "live");
        ew_draw(g.run, 0, 320, 180);
        uint32_t words = 0;
        const uint32_t* list = ew_draw_list(g.run, &words);
        CHECK_MSG((words ? to_hex(reinterpret_cast<const uint8_t*>(list), words * 4) : "-") == l[24], name + ": the picture");
        CHECK_MSG(hash_text(g.hash()) == l[7], name + ": hash after drawing");
        ++good;
    }
    for (const auto& l : v.lines) {
        if (l[0] != "pbad") continue;
        EwRun* r = replay(12345, room, from_hex(l[3]));
        CHECK_MSG(std::to_string(ew_reason(r)) == l[2], l[1] + ": reason " + std::to_string(ew_reason(r)) + ", wanted " + l[2]);
        CHECK_MSG(ew_steps(r) == 0 && ew_status(r) == EW_NOT_STARTED, l[1] + ": nothing was played");
        ew_destroy(r);
        ++bad;
    }
    CHECK_EQ(good, 4);
    CHECK_EQ(bad, 17);
}
