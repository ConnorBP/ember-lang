// test_phases.cpp - T3 of the plan: what a phase may do. Every native in every wrong phase (directly, through a helper and through a function handle),
// every native in its own phases, what @on_draw may do with globals, lists and maps (8 ways that work, 15 that trap), and the controls: each guard
// is taken away once (a switch of Faults) and the test must then find the fault.
#include "test_util.hpp"

#include <cstring>

using namespace ewt;

namespace {

struct NativeInfo { const char* name; const char* params; char ret; uint32_t phases; };
const NativeInfo kNatives[] = {
#define X(name, params, ret, phases) {name, params, ret[0], phases},
    EW_NATIVE_LIST(X)
#undef X
};
constexpr int kN = int(sizeof kNatives / sizeof kNatives[0]);

// a call of the native with harmless values, as a statement of the game
std::string call_of(const NativeInfo& n) {
    const std::string name = n.name;
    static const struct { const char* name; const char* text; } special[] = {
        {"trace", "trace(\"x\");"}, {"view", "view(320, 180, 0);"}, {"sprite", "sprite(\"1234\", 3);"}, {"image", "image(\"pic\", 1);"},
        {"palette_set", "palette_set(1, 0xff0000ff);"}, {"music", "music(\"x\");"}, {"music_section", "music_section(\"x\", 0);"},
        {"music_queue", "music_queue(\"x\");"}, {"music_cue", "music_cue(\"x\", 0);"}, {"text", "text(\"hi\");"}, {"textw", "let v: i64 = textw(\"hi\");"},
        {"finish", "finish(3);"}, {"result", "result(1, 5);"}, {"cursor", "cursor(1, 2);"}, {"rect", "rect(0, 0, 4, 4);"}, {"rectb", "rectb(0, 0, 4, 4);"},
        {"line", "line(0, 0, 4, 4);"}, {"circ", "circ(0, 0, 4);"}, {"circb", "circb(0, 0, 4);"}, {"spr", "spr(0, 1, 1, 0);"}, {"clip", "clip(0, 0, 4, 4);"},
        {"scale", "scale(256, 256);"}, {"camera", "camera(1, 1);"}, {"music_filter", "music_filter(0, 800, 3);"}, {"music_vary", "music_vary(0, 4, 1, 0);"},
        {"music_transpose", "music_transpose(1, 0);"}, {"music_lane", "music_lane(0, 5);"}, {"tone", "tone(440, 440, 100);"}, {"beep", "beep(440, 100);"},
        {"voice", "voice(1, 5);"}, {"numz", "numz(7, 3);"}, {"num", "num(7);"}};
    for (const auto& s : special) if (name == s.name) return s.text;
    std::string args;
    for (const char* p = n.params; *p; ++p) { if (!args.empty()) args += ", "; args += "1"; }
    if (n.ret == 'b') return "let v: bool = " + name + "(" + args + ");";
    if (n.ret == 'i') return "let v: i64 = " + name + "(" + args + ");";
    return name + "(" + args + ");";
}

enum Where { kDirect, kHelper, kHandle };
// the game: the call stands in the function of phase `phase` (1 entry, 2 step, 4 draw), the others are empty
std::string game_with(const std::string& call, uint32_t phase, Where how) {
    std::string body;
    std::string defs = "global g: i64 = 0;\n";
    if (how == kDirect) body = call;
    else if (how == kHelper) { defs += "fn helper() { " + call + " }\n"; body = "helper();"; }
    else { defs += "fn helper() { " + call + " }\n"; body = "let f = &helper; f();"; }
    auto fn = [&](uint32_t p, const char* ann, const char* name) { return std::string(ann) + " fn " + name + "() { " + (p == phase ? body : std::string("g += 1;")) + " }\n"; };
    return defs + fn(1, "@entry", "e") + fn(2, "@on_step", "s") + fn(4, "@on_draw", "d");
}

// what came of a game in a phase: 0 nothing, 1 trapped (draw: the picture is empty and the run goes on)
int outcome(const std::string& src, uint32_t phase, std::string* why = nullptr) {
    Game g(src, 1, 0, nullptr, {7, 8});
    if (phase == EW_IN_ENTRY) { if (why) *why = g.diag(); return g.status() == EW_TRAPPED ? 1 : (g.status() == EW_NOT_STARTED ? 2 : 0); }
    if (g.status() != EW_RUNNING) { if (why) *why = g.diag(); return 2; }
    if (phase == EW_IN_STEP) { const int s = g.step(); if (why) *why = g.diag(); return s == EW_TRAPPED ? 1 : (s < 0 ? 2 : 0); }
    const int d = ew_draw(g.run, 0, 640, 360);
    if (why) *why = g.diag();
    return d && g.status() == EW_RUNNING ? 1 : 0;
}

// true when every native refuses every wrong phase, in all three ways, and does its work in its own: the guard of the plan, 2.3 point 4
bool phases_hold(std::string* first_bad = nullptr) {
    bool ok = true;
    auto bad = [&](const std::string& m) { ok = false; if (first_bad && first_bad->empty()) *first_bad = m; };
    for (const NativeInfo& n : kNatives) {
        const std::string call = call_of(n);
        for (uint32_t phase : {uint32_t(EW_IN_ENTRY), uint32_t(EW_IN_STEP), uint32_t(EW_IN_DRAW)}) {
            const bool allowed = (n.phases & phase) != 0;
            for (Where how : {kDirect, kHelper, kHandle}) {
                std::string why;
                const int o = outcome(game_with(call, phase, how), phase, &why);
                if (o == 2) bad(std::string(n.name) + ": the game does not run: " + why);
                else if (allowed && o) bad(std::string(n.name) + " trapped in its own phase " + std::to_string(phase) + ": " + why);
                else if (!allowed && !o) bad(std::string(n.name) + " was not refused in phase " + std::to_string(phase) + " way " + std::to_string(how));
            }
        }
    }
    return ok;
}
}  // namespace

EW_TEST(natives_table_is_in_order) {
    CHECK(native_table_ok());
    CHECK_EQ(kN, (int)N_COUNT);
    for (int i = 0; i < kN; ++i) CHECK_MSG(std::strcmp(kNatives[i].name, kNativeNames[i]) == 0, kNatives[i].name);
}

EW_TEST(every_native_in_every_phase) {
    std::string bad;
    CHECK_MSG(phases_hold(&bad), bad);
}

EW_TEST(control_phase_check_off) {
    ew_test_fault("no_phase_check", true);
    std::string bad;
    const bool holds = phases_hold(&bad);
    ew_test_fault_clear();
    CHECK_MSG(!holds, "with the phase check off the test must find it");
    CHECK(phases_hold());
}

// ---- what @on_draw may do with globals, lists and maps -----------------------------------------------------------------------------
namespace {
struct Case { const char* what; const char* draw; bool works; };
const Case kCases[] = {
    {"xs[0] = 5", "xs[0] = 5;", true},
    {"m[k] = v, key there", "m[7] = 5;", true},
    {"m[k] += 1", "m[7] += 1;", true},
    {"text key there", "t[\"a\"] = 9;", true},
    {"read all", "let a: i64 = xs[0] + m[7] + t[\"a\"] + get(m, 99, 3) + len(xs) + len(m); for (x in xs) { rect(x, 0, 1, 1); } for (k, q in m) { rect(k, q, 1, 1); }", true},
    {"text value read", "if (s[1] == \"one\") { rect(0, 0, 3, 3); }", true},
    {"bounded local list", "let b: i64[..8]; push(b, 1); push(b, 2); rect(b[1], 0, 1, 1);", true},
    {"global bounded list", "push(bb, 4); rect(len(bb), 0, 1, 1);", true},
    {"push", "push(xs, 1);", false},
    {"pop", "let q: i64 = pop(xs);", false},
    {"insert", "insert(xs, 0, 1);", false},
    {"remove", "remove(xs, 0);", false},
    {"remove_swap", "remove_swap(xs, 0);", false},
    {"clear", "clear(xs);", false},
    {"reserve", "reserve(xs, 500);", false},
    {"xs = ys", "xs = ys;", false},
    {"m[k] = v, new key", "m[8] = 5;", false},
    {"text key new", "t[\"b\"] = 5;", false},
    {"text value", "s[1] = \"two\";", false},
    {"remove key", "remove(m, 7);", false},
    {"local list", "let l: i64[..]; rect(0, 0, 1, 1);", false},
    {"local map", "let l: map[i64]i64; rect(0, 0, 1, 1);", false},
    {"keys(m)", "let l: i64[..] = keys(m);", false},
};
std::string draw_game(const std::string& d) {
    return "global xs: i64[..]; global ys: i64[..]; global m: map[i64]i64; global t: map[string]i64; global s: map[i64]string; global bb: i64[..8];\n"
           "global plain: i64 = 3; global mix: i64[4];\n"
           "@on_step fn a() { push(xs, rnd(100)); push(ys, step()); if (len(xs) > 40) { remove_swap(xs, 3); } m[7] = step(); t[\"a\"] = step(); s[1] = \"one\"; result(0, len(xs)); plain += 1; mix[step() % 4] += 1; }\n"
           "@on_draw fn d() { cls(0); plain = 999; mix[1] = -5; let r: i64 = rnd(100); " + d + " }\n";
}
struct DrawResult { bool compiled = false; uint64_t hash[2] = {}; uint64_t units[2] = {}; int status[2] = {}; int draws_trapped = 0, empty_pictures = 0; std::string why; };
DrawResult run_case(const std::string& d) {
    DrawResult out;
    const std::string src = draw_game(d);
    for (int k = 0; k < 2; ++k) {
        Game g(src, 9);
        if (g.status() != EW_RUNNING) { out.why = g.diag(); return out; }
        for (int i = 0; i < 300 && !out.status[k]; ++i) {
            out.status[k] = g.step();
            if (k) {
                const int dr = ew_draw(g.run, 100, 640, 360);
                if (dr) { ++out.draws_trapped; if (out.why.empty()) { out.why = g.diag(); } }
                uint32_t w = 0; ew_draw_list(g.run, &w);
                if (w == 0) ++out.empty_pictures;
            }
        }
        out.hash[k] = g.hash(); out.units[k] = ew_units_run(g.run);
    }
    out.compiled = true;
    return out;
}
// true when each case does what the table says and the run after it is the run without drawing
bool draw_is_safe(std::string* first_bad = nullptr) {
    bool ok = true;
    auto bad = [&](const std::string& m) { ok = false; if (first_bad && first_bad->empty()) *first_bad = m; };
    for (const Case& c : kCases) {
        const DrawResult r = run_case(c.draw);
        if (!r.compiled) { bad(std::string(c.what) + ": does not compile: " + r.why); continue; }
        if (r.status[0] || r.status[1]) bad(std::string(c.what) + ": the run was stopped");
        if (r.hash[0] != r.hash[1] || r.units[0] != r.units[1]) bad(std::string(c.what) + ": the run after drawing is not the run without it");
        if (c.works && r.draws_trapped) bad(std::string(c.what) + ": should work but trapped: " + r.why);
        if (c.works && r.empty_pictures) bad(std::string(c.what) + ": the picture is empty");
        if (!c.works && r.draws_trapped != 300) bad(std::string(c.what) + ": should trap, trapped " + std::to_string(r.draws_trapped) + " of 300");
        if (!c.works && r.empty_pictures != 300) bad(std::string(c.what) + ": a trap must leave an empty picture");
    }
    return ok;
}
}  // namespace

EW_TEST(draw_cannot_change_the_run) {
    std::string bad;
    CHECK_MSG(draw_is_safe(&bad), bad);
}

EW_TEST(control_list_copy_off) {
    ew_test_fault("no_list_copy", true);
    std::string bad;
    const bool safe = draw_is_safe(&bad);
    ew_test_fault_clear();
    CHECK_MSG(!safe, "without putting the lists back, xs[0] = 5 must be found");
    CHECK(bad.find("xs[0] = 5") != std::string::npos || bad.find("read all") != std::string::npos || bad.find("m[k]") != std::string::npos);
}

EW_TEST(control_remove_swap_let_through) {
    ew_test_fault("allow_remove_swap", true);
    std::string bad;
    const bool safe = draw_is_safe(&bad);
    ew_test_fault_clear();
    CHECK_MSG(!safe, "remove_swap let through must be found");
    CHECK_MSG(bad.find("remove_swap") != std::string::npos, bad);
}

EW_TEST(control_put_shut_for_known_keys) {
    ew_test_fault("shut_put", true);
    std::string bad;
    const bool safe = draw_is_safe(&bad);
    ew_test_fault_clear();
    CHECK_MSG(!safe, "m[k] = v for a key that is there must still work");
    CHECK_MSG(bad.find("m[k]") != std::string::npos, bad);
}

EW_TEST(hidden_natives_are_all_listed) {
    Game g("@on_step fn t() {}");
    CHECK_EQ(g.status(), (int)EW_RUNNING);
    int listed = 0;
#define X(n, r) CHECK_MSG(g.run->read->natives.count(n) == 1, n); ++listed;
    EW_HIDDEN_NATIVE_LIST(X)
#undef X
    for (const auto& kv : g.run->read->natives)
        if (kv.first.compare(0, 8, "__ember_") == 0) {
            bool in = false;
#define X(n, r) in = in || kv.first == n;
            EW_HIDDEN_NATIVE_LIST(X)
#undef X
            CHECK_MSG(in, "the language registers a hidden native that the list does not know: " + kv.first);
        }
    CHECK(listed > 10);
}

EW_TEST(draw_alpha_and_view_in_draw_only) {
    Game g("@entry fn e() { view(300, 200, VIEW_EXPAND); }\n@on_step fn s() { result(0, 1); }\n@on_draw fn d() { cls(0); rect(0, 0, alpha(), view_w()); rect(0, 0, view_h(), 1); }");
    CHECK_EQ(g.status(), (int)EW_RUNNING);
    g.step();
    CHECK_EQ(ew_draw(g.run, 300, 1000, 700), 0);      // alpha clamps to 255, an expand view is at least its own size
    uint32_t w = 0; const uint32_t* l = ew_draw_list(g.run, &w);
    // cls is 2 words, a rectangle 6 (op, x, y, w, h, colour): the second one is rect(0, 0, alpha(), view_w()), the third rect(0, 0, view_h(), 1)
    CHECK_EQ(w, 2u + 6u + 6u);
    float a, b; std::memcpy(&a, l + 2 + 3, 4); std::memcpy(&b, l + 2 + 4, 4);
    CHECK_EQ(a, 255.0f); CHECK_EQ(b, 1000.0f);
    std::memcpy(&a, l + 2 + 6 + 3, 4);
    CHECK_EQ(a, 700.0f);
    CHECK_EQ(ew_draw(g.run, 7, 10, 10), 0);            // smaller than the view: the view's own size
    l = ew_draw_list(g.run, &w);
    std::memcpy(&a, l + 2 + 3, 4); std::memcpy(&b, l + 2 + 4, 4);
    CHECK_EQ(a, 7.0f); CHECK_EQ(b, 300.0f);
    std::memcpy(&a, l + 2 + 6 + 3, 4);
    CHECK_EQ(a, 200.0f);
}
