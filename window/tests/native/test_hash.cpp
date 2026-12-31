// test_hash.cpp - T9 of the plan: the state hash against the JavaScript twin. types.txt (made by make_types.mjs from ../contract/reference.mjs) has a game for
// every type a global can have and the hash that the twin writes for its state. The control leaves one field out of the walk.
#include "test_util.hpp"

#include <cstring>

using namespace ewt;

namespace {
struct Row { std::string name; uint32_t seed; int steps; std::string hash, source; };
std::vector<Row> rows() {
    std::vector<Row> out;
    for (const std::string& l : split(read_file(g_window_dir + "/tests/native/types.txt"), '\n')) {
        const auto f = split(l, '\t');
        if (f.size() < 5) continue;
        Row r{f[0], uint32_t(std::stoul(f[1])), std::stoi(f[2]), f[3], {}};
        for (size_t i = 0; i < f[4].size(); ++i) { if (f[4][i] == '\\' && i + 1 < f[4].size() && f[4][i + 1] == 'n') { r.source += '\n'; ++i; } else r.source += f[4][i]; }
        out.push_back(r);
    }
    return out;
}
// true when every row has the twin's hash; `bad` names the first that has not
bool table_holds(std::string* bad) {
    bool ok = true;
    for (const Row& r : rows()) {
        Game g(r.source, r.seed);
        std::string got;
        if (g.status() != EW_RUNNING) got = "does not start: " + g.diag();
        else { for (int i = 0; i < r.steps; ++i) g.step(); got = hash_text(g.hash()); }
        if (got != r.hash) { ok = false; if (std::getenv("EW_VERBOSE")) std::printf("  %s: %s vs %s\n", r.name.c_str(), got.c_str(), r.hash.c_str()); if (bad && bad->empty()) *bad = r.name + ": " + got + " vs " + r.hash; }
    }
    return ok;
}
}  // namespace

EW_TEST(hash_equals_the_twin_for_every_type) {
    CHECK(rows().size() >= 15);
    std::string bad;
    CHECK_MSG(table_holds(&bad), bad);
}

EW_TEST(control_a_field_left_out) {
    ew_test_fault("hash_skip_last_field", true);
    std::string bad;
    const bool holds = table_holds(&bad);
    ew_test_fault_clear();
    CHECK_MSG(!holds, "a field that the walk leaves out must be found by the table");
    CHECK(table_holds(nullptr));
}

EW_TEST(hash_ignores_what_it_should) {
    // equal runs, equal hashes, whatever the address of a list: a list that grew and one that was made big at once
    const std::string a = "global xs: i64[..]; global pad: i64[..];\n@entry fn e() { for (let mut i: i64 = 0; i < 100; i += 1) { push(pad, i); } }\n@on_step fn s() { push(xs, step()); }";
    const std::string b = "global xs: i64[..]; global pad: i64[..];\n@entry fn e() { reserve(xs, 1000); for (let mut i: i64 = 0; i < 100; i += 1) { push(pad, i); } }\n@on_step fn s() { push(xs, step()); }";
    Game ga(a), gb(b);
    for (int i = 0; i < 30; ++i) { ga.step(); gb.step(); }
    CHECK_EQ(ga.hash(), gb.hash());
    // NaN in any form is one value
    Game n1("global a: f64 = 0.0;\n@on_step fn s() { let z: f64 = 0.0; a = z / z; }"), n2("global a: f64 = 0.0;\n@on_step fn s() { let z: f64 = 0.0; a = -(z / z); }");
    n1.step(); n2.step();
    CHECK_EQ(n1.hash(), n2.hash());
    // the value counts
    Game v1("global a: i64 = 0;\n@on_step fn s() { a = 1; }"), v2("global a: i64 = 0;\n@on_step fn s() { a = 2; }");
    v1.step(); v2.step();
    CHECK(v1.hash() != v2.hash());
    // before anything was started: 0
    Game bad("@on_step fn s() { nonsense }");
    CHECK_EQ(bad.hash(), (uint64_t)0);
    // the handle of a function: the same hash in two runs, another hash for another function
    const std::string f1 = "fn a() {}\nfn b() {}\nglobal f: fn() -> void = &a;\n@entry fn e() { }\n@on_step fn s() {}";
    const std::string f2 = "fn a() {}\nfn b() {}\nglobal f: fn() -> void = &b;\n@entry fn e() { }\n@on_step fn s() {}";
    Game h1(f1), h2(f1), h3(f2);
    h1.step(); h2.step(); h3.step();
    CHECK_EQ(h1.hash(), h2.hash()); CHECK(h1.hash() != h3.hash());
}

// Structures inside structures: the innermost value counts however deep it lies, and a type deeper than the hash goes is refused (it used to be left out without a word).
EW_TEST(hash_sees_the_innermost_value) {
    auto nested = [](int n, const std::string& around, int value) {
        std::string s = "struct S0 { a: i64; }\n", at = "g";
        for (int i = 1; i < n; ++i) s += "struct S" + std::to_string(i) + " { s: S" + std::to_string(i - 1) + around + "; b: u8; }\n";
        for (int i = 1; i < n; ++i) at += ".s";
        return s + "global g: S" + std::to_string(n - 1) + ";\n@on_step fn t() { " + (around.empty() ? at + ".a = " + std::to_string(value) + ";" : "") + " }\n";
    };
    for (const int n : {90, 100, 250}) {
        Game a(nested(n, "", 1)), b(nested(n, "", 2)), c(nested(n, "", 1));
        CHECK_MSG(a.step() == EW_RUNNING, a.diag()); b.step(); c.step();
        CHECK(a.hash() != b.hash()); CHECK_EQ(a.hash(), c.hash());
    }
    Game fits(nested(170, "[1]", 1)), deep(nested(200, "[1][1]", 1));
    CHECK_MSG(fits.step() == EW_RUNNING && fits.hash() != 0, fits.diag());
    CHECK_EQ(deep.status(), (int)EW_NOT_STARTED); CHECK_MSG(deep.diag().find("nested too deeply") != std::string::npos, deep.diag());
    ew_test_fault("hash_shallow", true);                        // the control
    Game a(nested(250, "", 1)), b(nested(250, "", 2)); a.step(); b.step();
    const bool blind = a.hash() == b.hash();
    ew_test_fault_clear();
    CHECK(blind);
}
