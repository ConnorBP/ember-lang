// test_kept.cpp - the sources that the core keeps between the runs (window_kept.cpp): a run that takes one over is the run it would be with nothing kept, whatever the runs before it
// did; other sources, however alike, are read anew; what is kept stays within its bounds. That memory is given back when somebody needs it is looked at in WebAssembly, where there is
// an end to it (tests/wasm/kept_test.mjs).
#include "test_util.hpp"

using namespace ewt;

namespace {
// writes into whatever a game can write: every kind of global, lists, maps, texts of the source, constants' copies, results, the streams
const char kWild[] = R"(struct Dot { x: i32; hot: bool; f: f32; }
const ONE: i64[3] = [1, 2, 3];
global n: i64 = 5;
global table: i64[4] = [1, 2, 4, 8];
global view_: i64[] = [7, 8, 9];
global dot: Dot = Dot { x: 3, hot: true, f: 0.5f };
global trail: i64[..] ;
global near: map[u32]i64;
global words: map[string]i64;
global few: i64[..5];
fn scribble(t: u8[]) -> i64 { let was = t[0] as i64; t[0] = 120; return was; }
fn bump(a: i64[3]) -> i64 { let mut b = a; b[0] += n; return b[0] + b[2]; }
@entry fn setup() { view(200, 100, VIEW_FIT); push(trail, rnd(50)); sprite("12", 3); palette_set(3, 0x01020304); n += table[1] + view_[2]; }
@on_step fn tick() {
    n += scribble("abc") + scribble("abc") + bump(ONE) + ONE[1];
    table[step() % 4] += n;
    view_[step() % 3] = n ^ table[3];
    dot.x += 1; dot.hot = !dot.hot; dot.f = dot.f * 1.5f;
    push(trail, rnd(1000));
    near[(step() % 7) as u32] = n;
    words["w"] = step(); words["other"] = n;
    if (len(few) < 5) { push(few, n); }
    result(step() % 16, n % 1000003);
    trace("step");
    if (step() == 40) { let z = step() - 40; result(0, 1 / z); }
}
@on_draw fn paint() { n = 0; table[0] = -1; trail[0] = 5; cls(rnd(9)); text("abc"); spr(3, 0, 0, 0); }
)";

struct Seen { std::string chain; };
// everything a caller can ask after every step
Seen watch(const std::string& src, uint32_t seed, int steps, bool draws) {
    Seen out;
    Game g(src, seed, EW_RECORD | EW_SOUND);
    auto note = [&] {
        uint32_t n = 0;
        out.chain += std::to_string(g.status()) + " " + h(g.hash()) + " " + std::to_string(ew_units(g.run)) + " " + std::to_string(ew_units_run(g.run)) + " " + g.diag();
        const char* t = ew_trace(g.run, &n);
        out.chain.append(t, n);
        for (int i = 0; i < 16; ++i) out.chain += std::to_string(g.result(i)) + ",";
    };
    note();
    for (int i = 0; i < steps && g.status() == EW_RUNNING; ++i) {
        EwInput in = with_key(4 + i % 20);
        in.mouse_x = int16_t(i);
        g.step(&in);
        note();
        if (draws && ew_status(g.run) != EW_NOT_STARTED) {
            uint32_t w = 0;
            ew_draw(g.run, i & 255, 320, 180);
            const uint32_t* l = ew_draw_list(g.run, &w);
            out.chain += to_hex(reinterpret_cast<const uint8_t*>(l), w * 4);
        }
    }
    const std::vector<uint8_t> log = g.log();
    out.chain += to_hex(log.data(), log.size());
    return out;
}

// the games, each with nothing kept, and then after runs of itself and of the others that did all they can: "" or what differs
std::string all_as_fresh() {
    std::vector<std::string> games = {kWild, read_file(g_window_dir + "/tests/games/numbers.ember"), read_file(g_window_dir + "/tests/games/texts.ember"), read_file(g_window_dir + "/tests/contract/contract_game.ember")};
    std::vector<std::string> fresh;
    for (const std::string& g : games) { forget_readings(true); fresh.push_back(watch(g, 3, 50, true).chain); }
    forget_readings(true);
    std::string wrong;
    for (const std::string& f : fresh) if (f.size() < 5000) wrong += "a game does not run: " + f.substr(0, 200) + "; ";
    for (int round = 0; round < 3; ++round)
        for (size_t i = 0; i < games.size(); ++i) {
            watch(games[i], 77 + round, 60, round != 1);                 // another seed, to its end or its trap
            Game beside(games[i], 5);                                     // and one that is still played while the next begins
            beside.steps(7);
            if (round == 2 && i == 1) watch(games[0], 1, 60, true);
            if (watch(games[i], 3, 50, true).chain != fresh[i]) wrong += "game " + std::to_string(i) + " in round " + std::to_string(round) + "; ";
        }
    return wrong;
}
}  // namespace

EW_TEST(a_source_that_is_kept_gives_the_run_of_a_fresh_one) {
    CHECK_EQ(all_as_fresh(), std::string());
    size_t text = 0;
    CHECK_EQ(kept_readings(&text), size_t(4));
    for (const char* fault : {"kept_dirty", "kept_any"}) {
        ew_test_fault(fault, true);
        std::string found;
        found = all_as_fresh();
        ew_test_fault_clear();
        CHECK_MSG(!found.empty(), std::string("control: ") + fault);
    }
    CHECK_EQ(all_as_fresh(), std::string());
}

// the same source is the same bytes: a letter, a length, an end that is not there
EW_TEST(another_source_is_never_taken_for_a_kept_one) {
    forget_readings(true);
    auto first = [](const std::string& src) { Game g(src); g.step(); return g.status() == EW_NOT_STARTED ? int64_t(-1) : g.result(0); };
    const std::string a = "@on_step fn t() { result(0, 11); }", b = "@on_step fn t() { result(0, 12); }";
    for (int i = 0; i < 3; ++i) {
        CHECK_EQ(first(a), (int64_t)11); CHECK_EQ(first(b), (int64_t)12);
        CHECK_EQ(first(a + " "), (int64_t)11);
        CHECK_EQ(first(a.substr(0, a.size() - 1)), (int64_t)-1);      // (one that does not compile is told each time, and never kept)
        CHECK_EQ(first(""), (int64_t)-1);
        CHECK_EQ(first(a + std::string(1, '\0') + "x"), (int64_t)-1);
    }
    CHECK_EQ(kept_readings(nullptr), size_t(3));
    // warnings are told every time, and a limit that is wrong does not come near the source
    const std::string warns = "global n: i64 = step();\n@on_step fn t() { result(0, n); }";
    const std::string said = Game(warns).diag();
    CHECK(said.compare(0, 5, "warn\t") == 0);
    CHECK_EQ(Game(warns).diag(), said);
}

EW_TEST(what_is_kept_stays_within_its_bounds) {
    forget_readings(true);
    auto source = [](int n, size_t bytes) { std::string s = "@on_step fn t() { result(0, " + std::to_string(n) + "); }\n//"; s.resize(bytes, 'x'); return s; };
    auto played = [&](int n, size_t bytes) { Game g(source(n, bytes)); g.step(); CHECK_EQ(g.result(0), (int64_t)n); };
    size_t text = 0;
    for (int i = 0; i < 12; ++i) { played(i, 1000 + size_t(i)); CHECK_EQ(kept_readings(&text), size_t(std::min(i + 1, 4))); CHECK(text <= 4 * 1012); }
    for (int i = 0; i < 6; ++i) { played(i, 100000); kept_readings(&text); CHECK(text <= 262144); }
    CHECK_EQ(kept_readings(nullptr), size_t(2));
    played(1, 900000);
    CHECK_EQ(kept_readings(&text), size_t(1)); CHECK_EQ(text, size_t(900000));      // alone
    played(2, 300);
    CHECK_EQ(kept_readings(&text), size_t(1)); CHECK_EQ(text, size_t(300));
    // a run that is held keeps what it was read from, whatever is let go
    Game g(source(5, 2000)), again(source(5, 2000));
    CHECK(g.run->read == again.run->read);
    CHECK(forget_readings(false));                                      // (the one of 300 bytes)
    CHECK_EQ(kept_readings(nullptr), size_t(1));
    CHECK(forget_readings(true));
    g.step(); again.step();
    CHECK_EQ(g.hash(), again.hash());
    CHECK(!forget_readings(true));
}
