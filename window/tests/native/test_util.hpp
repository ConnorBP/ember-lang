// test_util.hpp - what the native tests share: a tiny test runner, ways to start a game from text, to feed input, to read files.
#pragma once
#include "window_internal.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace ewt {

using namespace ember::window;

struct Test { const char* name; std::function<void()> fn; };
std::vector<Test>& tests();
struct Reg { Reg(const char* n, std::function<void()> f) { tests().push_back({n, std::move(f)}); } };
#define EW_TEST(name) static void name(); static ewt::Reg reg_##name(#name, name); static void name()

extern int g_fails, g_checks;
extern std::string g_window_dir;   // the folder window/ of the repository (argv[1])
void fail(const char* file, int line, const std::string& msg);
#define CHECK(cond) do { ++ewt::g_checks; if (!(cond)) ewt::fail(__FILE__, __LINE__, #cond); } while (0)
#define CHECK_MSG(cond, msg) do { ++ewt::g_checks; if (!(cond)) ewt::fail(__FILE__, __LINE__, std::string(#cond ": ") + (msg)); } while (0)
#define CHECK_EQ(a, b) do { ++ewt::g_checks; auto va_ = (a); auto vb_ = (b); if (!(va_ == vb_)) { std::ostringstream o_; o_ << #a " == " #b " (" << va_ << " vs " << vb_ << ")"; ewt::fail(__FILE__, __LINE__, o_.str()); } } while (0)

std::string read_file(const std::string& path);                 // empty and a failure when it cannot be read
std::vector<uint8_t> from_hex(const std::string& h);
std::string to_hex(const uint8_t* p, size_t n);
std::string hash_text(uint64_t h);                              // "ew1:" and 16 digits
std::vector<std::string> split(const std::string& s, char c);

// A run, started with the game's text.
struct Game {
    EwRun* run = nullptr;
    Game() = default;
    Game(const std::string& src, uint32_t seed = 1, uint32_t flags = 0, const EwLimits* limits = nullptr, const std::vector<int64_t>& params = {}) { start(src, seed, flags, limits, params); }
    ~Game() { if (run) ew_destroy(run); }
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;
    void start(const std::string& src, uint32_t seed = 1, uint32_t flags = 0, const EwLimits* limits = nullptr, const std::vector<int64_t>& params = {}) {
        if (run) ew_destroy(run);
        run = ew_start(reinterpret_cast<const uint8_t*>(src.data()), uint32_t(src.size()), seed, limits, flags, params.data(), uint32_t(params.size()));
    }
    int status() const { return ew_status(run); }
    std::string diag() const { uint32_t n = 0; const char* d = ew_diag(run, &n); return std::string(d, n); }
    uint64_t hash() const { return ew_state_hash(run); }
    int step(const EwInput* in = nullptr) { if (in) *ew_input(run) = *in; return ew_step(run); }
    int steps(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = step(); if (s != EW_RUNNING) break; } return s; }
    int64_t result(int i) const { return ew_results(run)[i]; }
    std::vector<uint8_t> log() const { uint32_t n = 0; const uint8_t* p = ew_log(run, &n); return std::vector<uint8_t>(p, p + n); }
};

EwInput blank();
EwInput with_key(int k, EwInput in = blank());
inline std::string h(uint64_t v) { return hash_text(v); }

// a game with one @on_step body (and optional globals before it)
std::string step_game(const std::string& globals, const std::string& body, const std::string& extra = "");

}  // namespace ewt
