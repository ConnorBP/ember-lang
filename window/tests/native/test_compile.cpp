// test_compile.cpp - making a game.wasm and reading its notes, natively: under the sanitizers of the CI job. That compiled games run as the interpreter runs them is
// looked at where they can run, in WebAssembly (window/tests/compiled).
#include "test_util.hpp"

#include <cstring>

using namespace ewt;

namespace {
struct Made {
    EwRun* run;
    std::vector<uint8_t> wasm;
    std::string said;
    explicit Made(const std::string& src) {
        uint32_t places[3], n = 0;
        ew_game_places(places);
        run = ew_compile(reinterpret_cast<const uint8_t*>(src.data()), uint32_t(src.size()), places);
        if (const uint8_t* p = ew_module(run, &n)) wasm.assign(p, p + n);
        const char* d = ew_diag(run, &n);
        said.assign(d, n);
    }
    ~Made() { ew_destroy(run); }
    std::vector<uint8_t> notes() const {       // the section stands at the end of the module
        const std::string mark = "EWGM";
        const auto at = std::find_end(wasm.begin(), wasm.end(), mark.begin(), mark.end());
        return std::vector<uint8_t>(at, wasm.end());
    }
};
std::string misfit(const std::vector<uint8_t>& notes, const std::string& src, uint32_t depth = kDefaultLimits.depth) {
    EwGame* g = ew_game(notes.data(), uint32_t(notes.size()), 7);
    EwLimits l = kDefaultLimits;
    l.depth = depth;
    uint32_t n = 0;
    const char* t = ew_game_misfit(g, reinterpret_cast<const uint8_t*>(src.data()), uint32_t(src.size()), &l, &n);
    const std::string out(t, n);
    ew_game_free(g);
    return out;
}
}  // namespace

EW_TEST(compile_makes_a_module_or_says_why) {
    for (const char* f : {"/sample/arena.ember", "/tests/native/game200.ember", "/tests/native/simple200.ember", "/tests/native/first_game.ember", "/tests/contract/contract_game.ember"}) {
        const std::string src = read_file(g_window_dir + f);
        const Made m(src), again(src);
        CHECK_MSG(m.wasm.size() > 200 && std::memcmp(m.wasm.data(), "\0asm\1\0\0\0", 8) == 0, std::string(f) + ": " + m.said);
        CHECK(m.wasm == again.wasm);
        CHECK_EQ(ew_status(m.run), int(EW_NOT_STARTED));
        CHECK_EQ(misfit(m.notes(), src), std::string());
        CHECK(misfit(m.notes(), src + " ").find("made from another source") != std::string::npos);
    }
    for (const char* f : {"/tests/games/numbers.ember", "/tests/games/texts.ember"}) {      // lambdas, try and throw
        const Made m(read_file(g_window_dir + f));
        CHECK(m.wasm.empty() && m.said.find("compiled\t") != std::string::npos);
        CHECK(m.said.find("try, catch and throw are not in compiled code") != std::string::npos && m.said.find("a lambda") != std::string::npos);
    }
    CHECK(Made("@on_step fn t() { nothing(); }").said.compare(0, 5, "sema\t") == 0);
    CHECK(Made("").wasm.empty());
}

// The notes come with the page's or the server's own files, but a file can be cut or damaged on the way: a sentence, never a crash.
EW_TEST(notes_that_are_damaged) {
    const std::string src = read_file(g_window_dir + "/tests/native/game200.ember");
    const Made m(src);
    const std::vector<uint8_t> good = m.notes();
    CHECK(good.size() > 300);
    for (size_t n = 0; n < good.size(); ++n) CHECK(!misfit(std::vector<uint8_t>(good.begin(), good.begin() + long(n)), src).empty());
    uint64_t rng = 5;
    int said = 0;
    for (int i = 0; i < 20000; ++i) {
        std::vector<uint8_t> bad = good;
        for (int k = 0; k < 1 + i % 3; ++k) bad[size_t(rnd_from(rng, i % 2 ? 160 : int64_t(bad.size())))] ^= uint8_t(1 + rnd_from(rng, 255));
        if (!misfit(bad, src).empty()) ++said;
    }
    CHECK(said > 9000);
}
