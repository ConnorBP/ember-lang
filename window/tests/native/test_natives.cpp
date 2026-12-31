// test_natives.cpp - what each native does and every diagnostic of plan sections 2.1 and 3: input, results, finishing, the view, refused values, constants,
// annotations, the limits of a start.
#include "test_util.hpp"

#include <cstring>

using namespace ewt;

namespace {
bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }
EwInput keys(std::initializer_list<int> ks, uint8_t buttons = 0, int8_t wheel = 0, uint8_t flags = 3, int mx = 0, int my = 0) {
    EwInput in = blank();
    for (int k : ks) in.keys[k >> 5] |= 1u << (k & 31);
    in.buttons = buttons; in.wheel = wheel; in.flags = flags; in.mouse_x = int16_t(mx); in.mouse_y = int16_t(my);
    return in;
}
}  // namespace

EW_TEST(input_functions) {
    Game g("global presses: i64 = 0; global releases: i64 = 0; global clicks: i64 = 0; global lets: i64 = 0; global wheels: i64 = 0;\n"
           "@on_step fn s() {\n"
           "  if (keyp(KEY_SPACE)) { presses += 1; }\n  if (keyr(KEY_SPACE)) { releases += 1; }\n"
           "  if (mousep(MOUSE_LEFT)) { clicks += 1; }\n  if (mouser(MOUSE_LEFT)) { lets += 1; }\n"
           "  wheels += wheel();\n"
           "  result(0, presses); result(1, releases); result(2, clicks); result(3, lets); result(4, wheels);\n"
           "  result(5, mouse_x()); result(6, mouse_y());\n"
           "  if (key(KEY_A)) { result(7, 1); } else { result(7, 0); }\n"
           "  if (mouse(MOUSE_RIGHT)) { result(8, 1); } else { result(8, 0); }\n"
           "  if (mouse_in()) { result(9, 1); } else { result(9, 0); }\n"
           "  if (focused()) { result(10, 1); } else { result(10, 0); }\n"
           "  if (key(1000) || key(-1) || mouse(9) || mousep(-3)) { result(11, 1); } else { result(11, 0); }\n"
           "}\n");
    CHECK_EQ(g.status(), (int)EW_RUNNING);
    EwInput a = keys({44, 4}, 1, 2, 3, 80, -40);
    g.step(&a);                                           // space pressed, A held, left button down
    CHECK_EQ(g.result(0), (int64_t)1); CHECK_EQ(g.result(2), (int64_t)1); CHECK_EQ(g.result(4), (int64_t)2);
    CHECK_EQ(g.result(5), (int64_t)80); CHECK_EQ(g.result(6), (int64_t)-40); CHECK_EQ(g.result(7), (int64_t)1); CHECK_EQ(g.result(9), (int64_t)1);
    CHECK_EQ(g.result(10), (int64_t)1); CHECK_EQ(g.result(11), (int64_t)0);
    g.step(&a);                                           // held: not pressed again
    CHECK_EQ(g.result(0), (int64_t)1); CHECK_EQ(g.result(2), (int64_t)1);
    EwInput b = keys({}, 2, -1, 2);                       // everything let go, right button, focus but not inside
    g.step(&b);
    CHECK_EQ(g.result(1), (int64_t)1); CHECK_EQ(g.result(3), (int64_t)1); CHECK_EQ(g.result(4), (int64_t)3);
    CHECK_EQ(g.result(7), (int64_t)0); CHECK_EQ(g.result(8), (int64_t)1); CHECK_EQ(g.result(9), (int64_t)0); CHECK_EQ(g.result(10), (int64_t)1);
    // a tap shorter than a step: the host holds it for one step, the game sees press and release
    Game t("global p: i64 = 0; global r: i64 = 0;\n@on_step fn s() { if (keyp(KEY_W)) { p += 1; } if (keyr(KEY_W)) { r += 1; } result(0, p); result(1, r); }");
    EwInput w = keys({26}), none = keys({});
    t.step(&w); t.step(&none);
    CHECK_EQ(t.result(0), (int64_t)1); CHECK_EQ(t.result(1), (int64_t)1);
}

EW_TEST(input_functions_trap_outside_the_step) {
    for (const char* call : {"key(4)", "mouse_x()", "wheel()"}) {
        Game e(std::string("@entry fn e() { let v: i64 = 0; if (") + call + " != 0) { v = 1; } }\n@on_step fn s() {}");
        CHECK_MSG(e.status() == EW_TRAPPED || e.status() == EW_NOT_STARTED, call);
    }
    Game g("@entry fn e() { view(100, 100, VIEW_FIT); }\n@on_step fn s() { result(0, step()); }\n");
    CHECK_EQ(g.step(), (int)EW_RUNNING);
    CHECK_EQ(g.result(0), (int64_t)1);                    // step() is 1 in the first step
    Game e("@entry fn e() { result(0, step()); }\n@on_step fn s() {}");
    CHECK_EQ(e.status(), (int)EW_TRAPPED);                // result() is a step's
    Game z("global at_entry: i64 = 7;\n@entry fn e() { at_entry = step(); }\n@on_step fn s() { result(0, at_entry); }");
    z.step();
    CHECK_EQ(z.result(0), (int64_t)0);                    // step() in @entry is 0
}

EW_TEST(results_and_finish) {
    Game g(step_game("", "result(15, -9007199254740991); result(2, 9007199254740991); result(3, step()); if (step() == 3) { finish(5); finish(9); result(4, 44); }"));
    g.steps(2);
    CHECK_EQ(g.status(), (int)EW_RUNNING);
    CHECK_EQ(g.step(), (int)EW_FINISHED);
    CHECK_EQ(ew_finish_reason(g.run), 5);                 // the first finish of a step counts
    CHECK_EQ(g.result(4), (int64_t)44);                   // the step goes on to its end
    CHECK_EQ(g.result(15), (int64_t)-9007199254740991); CHECK_EQ(g.result(2), (int64_t)9007199254740991);
    CHECK_EQ(g.step(), (int)EW_RUN_IS_OVER);              // later steps are refused
    CHECK_EQ(ew_steps(g.run), 3u);
    struct { const char* body; const char* word; } traps[] = {
        {"result(16, 1);", "slot"}, {"result(-1, 1);", "slot"}, {"result(0, 9007199254740992);", "outside"}, {"result(0, -9007199254740992);", "outside"},
        {"finish(-1);", "reason"}, {"finish(2147483648);", "reason"}};
    for (const auto& t : traps) {
        Game h(step_game("", t.body));
        CHECK_MSG(h.step() == EW_TRAPPED, t.body);
        CHECK_MSG(has(h.diag(), t.word), h.diag());
        CHECK_MSG(h.status() == EW_TRAPPED && ew_finish_reason(h.run) == 0, "a trap is never a finish");
    }
    Game ok(step_game("", "finish(2147483647);"));
    CHECK_EQ(ok.step(), (int)EW_FINISHED);
    CHECK_EQ(ew_finish_reason(ok.run), 2147483647);
    // a trap after finish: the run is invalid, not finished
    Game h(step_game("", "finish(1); let z: i64 = 0; result(0, 5 / z);"));
    CHECK_EQ(h.step(), (int)EW_TRAPPED);
}

EW_TEST(the_view) {
    Game d("@on_step fn s() {}");
    int32_t v[3]; ew_view(d.run, v);
    CHECK_EQ(v[0], 640); CHECK_EQ(v[1], 360); CHECK_EQ(v[2], 0);
    Game g("@entry fn e() { view(320, 180, VIEW_EXPAND); }\n@on_step fn s() {}");
    ew_view(g.run, v);
    CHECK_EQ(v[0], 320); CHECK_EQ(v[1], 180); CHECK_EQ(v[2], 1);
    for (const char* bad : {"view(15, 100, 0);", "view(100, 4097, 0);", "view(100, 100, 2);", "view(100, 100, -1);", "view(100, 100, 0); view(100, 100, 0);"}) {
        Game b(std::string("@entry fn e() { ") + bad + " }\n@on_step fn s() {}");
        CHECK_MSG(b.status() == EW_TRAPPED, bad);
    }
    Game ok("@entry fn e() { view(16, 4096, 0); }\n@on_step fn s() {}");
    CHECK_EQ(ok.status(), (int)EW_RUNNING);
}

EW_TEST(constants_and_replaced_natives) {
    Game g(step_game("", "result(0, KEY_A); result(1, KEY_ESCAPE); result(2, KEY_PAD_0); result(3, MOUSE_FORWARD); result(4, VIEW_EXPAND); result(5, FLIP_Y); result(6, KEY_CONTROL_LEFT); result(7, KEY_ALT_RIGHT);"));
    CHECK_EQ(g.step(), (int)EW_RUNNING);
    const int64_t want[] = {4, 41, 98, 4, 1, 2, 112, 118};
    for (int i = 0; i < 8; ++i) CHECK_EQ(g.result(i), want[i]);
    // a game's own constant or function of the same name wins
    Game own("const KEY_A: i64 = 99;\nfn rnd(n: i64) -> i64 { return 42; }\n@on_step fn s() { result(0, KEY_A); result(1, rnd(10)); result(2, KEY_B); }");
    CHECK_EQ(own.step(), (int)EW_RUNNING);
    CHECK_EQ(own.result(0), (int64_t)99); CHECK_EQ(own.result(1), (int64_t)42); CHECK_EQ(own.result(2), (int64_t)5);
    Game fn("fn key(k: i64) -> bool { return true; }\n@on_step fn s() { if (key(1)) { result(0, 1); } }");
    CHECK_EQ(fn.step(), (int)EW_RUNNING); CHECK_EQ(fn.result(0), (int64_t)1);
}

EW_TEST(random_numbers) {
    Game g(step_game("", "result(0, rnd(0)); result(1, rnd(-5)); let a: i64 = rnd(1); result(2, a); result(3, rnd(3000000000)); result(4, rnd(9007199254740991)); let b: i64 = rnd(10); result(5, b);"));
    g.step();
    CHECK_EQ(g.result(0), (int64_t)0); CHECK_EQ(g.result(1), (int64_t)0); CHECK_EQ(g.result(2), (int64_t)0);
    // rnd(0) and rnd(-5) draw nothing: the stream goes on as the twin's: first draws are rnd(1), rnd(3e9), rnd(2^53-1), rnd(10) of seed 1
    uint64_t s = 1;
    auto next = [&]() { uint64_t z = (s += 0x9e3779b97f4a7c15ull); z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull; z = (z ^ (z >> 27)) * 0x94d049bb133111ebull; return z ^ (z >> 31); };
    next();
    CHECK_EQ(g.result(3), (int64_t)(((next() >> 32) * 3000000000ull) >> 32));
    CHECK_EQ(g.result(4), (int64_t)(next() % 9007199254740991ull));
    CHECK_EQ(g.result(5), (int64_t)(((next() >> 32) * 10ull) >> 32));
    // the seed is the only source: two runs equal, another seed another run
    const std::string probe = step_game("global acc: i64 = 0;", "acc += rnd(1000) + step(); result(0, acc);");
    Game a(probe, 3), b(probe, 3), c(probe, 4);
    for (int i = 0; i < 20; ++i) { a.step(); b.step(); c.step(); }
    CHECK_EQ(a.hash(), b.hash()); CHECK(a.hash() != c.hash());
}

EW_TEST(float_nan_has_one_pattern) {
    Game g(step_game("", "let z: f64 = 0.0; let q: f64 = z / z; let n: f64 = -(z / z); result(0, (f64_bits(q) >> 52) as i64); result(1, (f64_bits(q) & 4503599627370495) as i64); result(2, (f64_bits(n) & 4503599627370495) as i64); result(3, (f64_bits(n) >> 63) as i64);"
                       " let zf: f32 = 0.0; let qf: f32 = zf / zf; result(4, (f32_bits(qf) & 8388607) as i64); result(5, f32_bits(qf) as i64 >> 31); result(6, f32_bits(1.0) as i64);"));
    CHECK_EQ(g.step(), (int)EW_RUNNING);
    CHECK_EQ(g.result(0), (int64_t)0x7ff);
    CHECK_EQ(g.result(1), (int64_t)0x8000000000000);       // quiet, no payload
    CHECK_EQ(g.result(2), (int64_t)0x8000000000000);
    CHECK_EQ(g.result(3), (int64_t)0);                     // no sign
    CHECK_EQ(g.result(4), (int64_t)0x400000);
    CHECK_EQ(g.result(5), (int64_t)0);
    CHECK_EQ(g.result(6), (int64_t)0x3f800000);
}

// Every native that takes a text only reads it, so the text of a map may be handed to it without a word from the compiler (it used to warn "may write through").
EW_TEST(texts_of_a_map_go_into_every_native_without_a_warning) {
    const std::string head = "global m: map[i64]string;\n@entry fn e() { m[1] = \"01\"; sprite(m[1], 1); image(m[1], 2); music(m[1]); music_section(m[1], 0); music_queue(m[1]); music_cue(m[1], 0); trace(m[1]); }\n"
                             "@on_draw fn d() { for (k, v in m) { text(v); tracen(textw(v)); } }\n";
    Game g(head + "@on_step fn s() { }");
    CHECK_EQ(g.status(), (int)EW_RUNNING); CHECK_MSG(g.diag().empty(), g.diag());
    Game w(head + "fn spoil(t: u8[]) { t[0] = 1; }\n@on_step fn s() { spoil(m[1]); }");       // the control: whoever does write is still found
    CHECK_MSG(w.diag().find("write") != std::string::npos, w.diag());
}

EW_TEST(trace_is_kept_and_cut) {
    Game g(step_game("", "trace(\"hello\"); tracen(-12); trace(\"\");"));
    g.step();
    uint32_t n = 0; const char* t = ew_trace(g.run, &n);
    CHECK_EQ(std::string(t, n), std::string("hello\n-12\n\n"));
    ew_trace_clear(g.run);
    t = ew_trace(g.run, &n); CHECK_EQ(n, 0u);
    Game big(step_game("", "for (let mut i: i64 = 0; i < 400; i += 1) { trace(\"a line of text that is not short at all\"); } tracen(1);"));
    big.step();
    t = ew_trace(big.run, &n);
    CHECK(n <= kMaxTraceBytes && n > kMaxTraceBytes - 100);   // older lines stay, newer ones are dropped
    CHECK(std::string(t, 5) == "a lin");
}

EW_TEST(compile_diagnostics) {
    auto diag_of = [](const std::string& src, int expect_status = EW_NOT_STARTED) { Game g(src); CHECK_MSG(g.status() == expect_status, src.substr(0, 60) + " -> " + std::to_string(g.status()) + " " + g.diag()); return g.diag(); };
    std::string d = diag_of("@on_step fn s() {\n  let x: i64 = ;\n}");
    CHECK_MSG(has(d, "parse\t2\t"), d);
    d = diag_of("@on_step fn s() { let x: i64 = 1 $ 2; }");
    CHECK_MSG(has(d, "lex\t1\t"), d);
    d = diag_of("@on_step fn s() {\n\n  let x: i64 = nothing;\n}");
    CHECK_MSG(has(d, "sema\t3\t"), d);
    d = diag_of("@on_tick fn t() {}\n@on_step fn s() {}");
    CHECK_MSG(has(d, "@on_tick is not available") && has(d, "@on_step"), d);
    for (const char* a : {"on_reload", "shader", "land", "far", "wake"}) { d = diag_of(std::string("@") + a + " fn t() {}\n@on_step fn s() {}"); CHECK_MSG(has(d, "load\t1\t") && has(d, "not available"), d); }
    d = diag_of("@on_stp fn s() {}\n@on_step fn t() {}");
    CHECK_MSG(has(d, "did you mean @on_step"), d);
    d = diag_of("@on_drw fn s() {}\n@on_step fn t() {}");
    CHECK_MSG(has(d, "did you mean @on_draw"), d);
    d = diag_of("@on_step fn s() {}\n@on_step fn t() {}");
    CHECK_MSG(has(d, "more than one @on_step"), d);
    d = diag_of("@on_draw fn s() {}");
    CHECK_MSG(has(d, "no @on_step"), d);
    d = diag_of("@on_step fn s(a: i64) {}");
    CHECK_MSG(has(d, "cannot be called by the host"), d);
    d = diag_of("@entry fn e() -> f64 { return 1.0; }\n@on_step fn s() {}");
    CHECK_MSG(has(d, "cannot be called by the host"), d);
    d = diag_of("");
    CHECK_MSG(has(d, "no functions"), d);
    d = diag_of(std::string(kMaxSourceBytes + 1, ' '));
    CHECK_MSG(has(d, "longer than"), d);
    d = diag_of("global big: i64[200000];\n@on_step fn s() {}");
    CHECK_MSG(has(d, "globals too large"), d);
    // a warning does not stop a start; @entry may return anything
    d = diag_of("@entry fn e() -> i64 { return 0; }\n@on_step fn s() { let unused: i64 = 3; }", EW_RUNNING);
    // limits out of range
    EwLimits l = kDefaultLimits; l.depth = 4;
    Game g("@on_step fn s() {}", 1, 0, &l);
    CHECK_EQ(g.status(), (int)EW_NOT_STARTED); CHECK(has(g.diag(), "depth"));
    // many errors: at most kMaxDiagRecords lines
    std::string many;
    for (int i = 0; i < 200; ++i) many += "fn ff_" + std::to_string(i) + "() -> i64 { return nothing_" + std::to_string(i) + "(); }\n";
    d = diag_of(many + "@on_step fn s() {}");
    int lines = 0; for (char c : d) lines += c == '\n';
    CHECK_EQ(lines, (int)kMaxDiagRecords);
    // a tab or a line end inside a text is a space
    d = diag_of("@on_step fn s() { let x: i64 = \"a\tb\"; }");
    int tabs = 0; for (char c : d) tabs += c == '\t';
    CHECK_EQ(tabs % 3, 0);
}

EW_TEST(refused_values_of_the_entry_natives) {
    const char* bad[] = {"sprite(\"12\", 256);", "sprite(\"12\", -1);", "sprite(\"\", 0);", "sprite(\"12\\n1\", 0);", "sprite(\"1x\", 0);", "image(\"\", 0);", "image(\"a\", 300);",
                         "palette_set(16, 0);", "palette_set(-1, 0);"};
    for (const char* b : bad) {
        Game g(std::string("@entry fn e() { ") + b + " }\n@on_step fn s() {}");
        CHECK_MSG(g.status() == EW_TRAPPED, b);
        CHECK_MSG(has(g.diag(), "trap"), g.diag());
    }
    std::string name(256, 'n');
    Game g("@entry fn e() { image(\"" + name + "\", 0); }\n@on_step fn s() {}");
    CHECK_EQ(g.status(), (int)EW_TRAPPED);
    name.resize(255);
    Game h("@entry fn e() { image(\"" + name + "\", 0); }\n@on_step fn s() {}");
    CHECK_EQ(h.status(), (int)EW_RUNNING);
}

// the first game of docs/EMBER_WINDOW.md: it compiles, plays, draws, and a log of it replays to the same state
EW_TEST(the_first_game_of_the_doc) {
    const std::string src = read_file(g_window_dir + "/tests/native/first_game.ember");
    CHECK(!src.empty());
    Game g(src, 3, EW_RECORD);
    CHECK_MSG(g.status() == EW_RUNNING, g.diag());
    EwInput in = blank();
    for (int i = 0; i < 400 && g.status() == EW_RUNNING; ++i) {
        in.keys[0] = 0;
        const int dir = (i / 40) % 4;
        const int k = dir == 0 ? 79 : dir == 1 ? 81 : dir == 2 ? 80 : 82;          // right, down, left, up (USB HID numbers)
        in.keys[k >> 5] = 1u << (k & 31);
        g.step(&in);
        CHECK_EQ(ew_draw(g.run, 0, 320, 180), 0);
        uint32_t n = 0; ew_draw_list(g.run, &n);
        CHECK(n > 0);
    }
    uint32_t n = 0; const uint8_t* log = ew_log(g.run, &n);
    std::vector<uint8_t> copy(log, log + n);
    EwRun* r = ew_replay(reinterpret_cast<const uint8_t*>(src.data()), uint32_t(src.size()), 3, nullptr, copy.data(), n, 0);
    CHECK(ew_reason(r) == EW_OK || ew_reason(r) == EW_R_NOT_FINISHED);
    CHECK_EQ(ew_state_hash(r), g.hash());
    ew_destroy(r);
}
