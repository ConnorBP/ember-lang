// test_draw.cpp - the draw list (every op, unit, camera, zoom, the state that starts afresh with each frame, the cut), sprites, the font and sound records.
#include "test_util.hpp"

#include <cmath>
#include <cstring>

using namespace ewt;

namespace {
struct Cmd { uint32_t op; std::vector<uint32_t> w; float f(size_t i) const { float v; std::memcpy(&v, &w[i], 4); return v; } };
std::vector<Cmd> parse(const uint32_t* l, uint32_t n) {
    std::vector<Cmd> out;
    for (uint32_t i = 0; i < n;) {
        const uint32_t len = l[i] >> 8;
        if (len == 0 || i + len > n) { out.push_back({0xffffffffu, {}}); break; }
        Cmd c; c.op = l[i] & 255;
        for (uint32_t k = 1; k < len; ++k) c.w.push_back(l[i + k]);
        out.push_back(c); i += len;
    }
    return out;
}
// the first frame of a game that draws `body`, as commands
std::vector<Cmd> drawn(const std::string& body, const std::string& entry = "", const std::string& globals = "", int w = 640, int h = 360, int* cut = nullptr) {
    Game g(globals + "\n@entry fn e() { " + entry + " }\n@on_step fn s() {}\n@on_draw fn d() { " + body + " }");
    CHECK_MSG(g.status() == EW_RUNNING, g.diag());
    g.step();
    CHECK_EQ(ew_draw(g.run, 0, w, h), 0);
    uint32_t n = 0; const uint32_t* l = ew_draw_list(g.run, &n);
    if (cut) *cut = int(ew_draw_cut(g.run));
    return parse(l, n);
}
const uint32_t kWhite = 0xffffffffu;
}  // namespace

EW_TEST(draw_every_op) {
    auto c = drawn("cls(0x102030ff); rect(1, 2, 3, 4); color(0x11223344); rectb(5, 6, 7, 8); pen(2); line(0, 0, 10, 10); circ(9, 8, 7); circb(1, 1, 5); clip(1, 2, 3, 4); noclip();");
    CHECK_EQ(c.size(), (size_t)8);
    CHECK_EQ(c[0].op, (uint32_t)EW_D_CLEAR);
    uint8_t col[4]; std::memcpy(col, &c[0].w[0], 4);
    CHECK_EQ(int(col[0]), 0x10); CHECK_EQ(int(col[1]), 0x20); CHECK_EQ(int(col[2]), 0x30); CHECK_EQ(int(col[3]), 0xff);
    CHECK_EQ(c[1].op, (uint32_t)EW_D_RECT); CHECK_EQ(c[1].f(0), 1.0f); CHECK_EQ(c[1].f(1), 2.0f); CHECK_EQ(c[1].f(2), 3.0f); CHECK_EQ(c[1].f(3), 4.0f); CHECK_EQ(c[1].w[4], kWhite);
    CHECK_EQ(c[2].op, (uint32_t)EW_D_FRAME); CHECK_EQ(c[2].w.size(), (size_t)6);
    std::memcpy(col, &c[2].w[5], 4); CHECK_EQ(int(col[0]), 0x11); CHECK_EQ(int(col[3]), 0x44);
    CHECK_EQ(c[3].op, (uint32_t)EW_D_LINE); CHECK_EQ(c[3].f(4), 2.0f);                   // pen(2) is the thickness
    CHECK_EQ(c[4].op, (uint32_t)EW_D_DISC); CHECK_EQ(c[4].f(2), 7.0f);
    CHECK_EQ(c[5].op, (uint32_t)EW_D_RING);
    CHECK_EQ(c[6].op, (uint32_t)EW_D_CLIP); CHECK_EQ(c[6].w.size(), (size_t)4);
    CHECK_EQ(c[7].op, (uint32_t)EW_D_NOCLIP);
    // an empty one: nothing is made for a width of 0 or less, an empty text, an id nothing was put in
    c = drawn("rect(0, 0, 0, 5); rect(0, 0, 5, -1); circ(0, 0, 0); text(\"\"); spr(3, 0, 0, 0);");
    CHECK(c.size() <= 1);                                // (circ with r 0 and the others make none)
    CHECK_MSG(c.empty(), "no command for a size of 0, an empty text, an id nothing was put in");
}

EW_TEST(draw_unit_camera_zoom_and_the_state_of_a_frame) {
    auto c = drawn("unit(10); rect(100, 50, 20, 30); camera(30, 0); rect(100, 50, 20, 30); zoom(512); rect(100, 50, 20, 30);");
    CHECK_EQ(c.size(), (size_t)3);
    CHECK_EQ(c[0].f(0), 10.0f); CHECK_EQ(c[0].f(1), 5.0f); CHECK_EQ(c[0].f(2), 2.0f); CHECK_EQ(c[0].f(3), 3.0f);
    CHECK_EQ(c[1].f(0), 7.0f);                                                          // the camera is in units too: 100/10 - 30/10
    CHECK_EQ(c[2].f(0), 14.0f); CHECK_EQ(c[2].f(2), 4.0f);                              // zoom 512 = twice, w h too
    // the state starts afresh with every frame
    Game g("@on_step fn s() {}\n@on_draw fn d() { rect(100, 0, 10, 10); unit(10); camera(5, 5); zoom(1024); color(0x01020304); pen(5); }");
    g.step();
    for (int i = 0; i < 3; ++i) {
        CHECK_EQ(ew_draw(g.run, 0, 640, 360), 0);
        uint32_t n = 0; const uint32_t* lw = ew_draw_list(g.run, &n); auto cs = parse(lw, n);
        CHECK_MSG(cs.size() == 1, std::to_string(n) + " words, frame " + std::to_string(i) + " " + g.diag());
        if (cs.size() != 1) break;
        CHECK_EQ(cs[0].f(0), 100.0f); CHECK_EQ(cs[0].w[4], kWhite);
    }
    // places clamp before unit divides
    c = drawn("rect(2000000000, 0, 1, 1);");
    CHECK_EQ(c[0].f(0), 1000000.0f);
}

EW_TEST(draw_sprites_and_text) {
    const std::string sp = "sprite(\"1.\\n.2\", 1);";   // two rows, two pixels set (palette entries 1 and 2)
    auto c = drawn("spr(1, 4, 5, 0); scale(512, 256); turn(1024); tint(0x80808080); spr(1, 0, 0, 3);", sp + " palette_set(1, 0xff0000ff); palette_set(2, 0x00ff00ff);");
    CHECK_EQ(c.size(), (size_t)2);
    CHECK_EQ(c[0].op, (uint32_t)EW_D_SPRITE);
    CHECK_EQ(c[0].w[0] & 0xffff, 1u); CHECK_EQ(c[0].w[0] >> 16, 0u);
    CHECK_EQ(c[0].f(1), 4.0f); CHECK_EQ(c[0].f(2), 5.0f);
    CHECK_EQ(c[1].w[0] >> 16, 3u);                                            // the flags of spr's 4th argument
    CHECK_EQ(c[1].f(3), 2.0f);                                                // sx: scale 512 = 2
    CHECK_EQ(c[1].f(5) > 1.5f && c[1].f(5) < 1.6f, true);                     // turn(1024) of 4096 is a quarter turn: pi / 2
    Game g("@entry fn e() { sprite(\"12\\n21\", 7); palette_set(1, 0x112233ff); palette_set(2, 0x44556677); }\n@on_step fn s() {}");
    uint32_t o[4] = {};
    const uint8_t* px = ew_sprite(g.run, 7, o);
    CHECK_EQ(o[0], 1u); CHECK_EQ(o[1], 2u); CHECK_EQ(o[2], 2u); CHECK_EQ(o[3], 16u);
    const uint8_t want[16] = {0x11, 0x22, 0x33, 0xff, 0x44, 0x55, 0x66, 0x77, 0x44, 0x55, 0x66, 0x77, 0x11, 0x22, 0x33, 0xff};
    CHECK(px && std::memcmp(px, want, 16) == 0);
    CHECK(ew_sprite(g.run, 8, o) == nullptr || o[0] == 0);
    Game im("@entry fn e() { image(\"hero\", 3); }\n@on_step fn s() {}");
    px = ew_sprite(im.run, 3, o);
    CHECK_EQ(o[0], 2u); CHECK_EQ(o[3], 4u); CHECK(px && std::memcmp(px, "hero", 4) == 0);
    // text: one command per line, the bytes filled up with 0, a byte outside 32 to 126 is a '?'
    c = drawn("cursor(3, 4); textsize(2); text(\"Hi\\nyo\"); num(-42); numz(7, 3);");
    CHECK_MSG(c.size() == 4, std::to_string(c.size()));
    CHECK_EQ(c[0].op, (uint32_t)EW_D_TEXT); CHECK_EQ(c[0].w[4], 2u);
    uint8_t b[8]; std::memcpy(b, &c[0].w[5], 4);
    CHECK_EQ(int(b[0]), 'H'); CHECK_EQ(int(b[1]), 'i'); CHECK_EQ(int(b[2]), 0);
    // textw is the width of a text at the size, in the places
    c = drawn("textsize(2); rect(0, 0, textw(\"abc\"), 1); textsize(4); rect(0, 0, textw(\"abc\"), 1);");
    CHECK_EQ(c.size(), (size_t)2);
    CHECK(c[0].f(2) > 0 && c[1].f(2) == 2 * c[0].f(2));
    const uint16_t* font = ew_font();
    CHECK(font != nullptr);
    CHECK_EQ(font[0], (uint16_t)0);                                           // ' ' is empty
    CHECK_EQ(font['a' - ' '], font['A' - ' ']);                               // a to z have the pictures of A to Z
    CHECK(font['A' - ' '] != 0);
}

EW_TEST(draw_list_is_cut_not_trapped) {
    int cut = 0;
    auto c = drawn("for (let mut i: i64 = 0; i < 70000; i += 1) { rect(i, 0, 1, 1); }", "", "", 640, 360, &cut);
    CHECK_EQ(c.size() * 6 + 0, (size_t)kMaxDrawWords - (kMaxDrawWords % 6));          // what fits; no trap
    CHECK_EQ(cut, 70000 - int(c.size()));
}

EW_TEST(sound_records) {
    const std::string src = "@entry fn e() { }\n@on_step fn s() { if (step() == 1) { tone(440, 440, 100); beep(880, 50); } }";
    Game on(src, 1, EW_SOUND), off(src, 1, 0);
    on.step(); off.step();
    uint32_t o[2] = {};
    const int32_t* rec = ew_sounds(on.run, o);
    CHECK_EQ(o[0], 2u); CHECK(rec != nullptr);
    CHECK_EQ(rec[kSoundFields + 1], 880);                // the second record: f0 of beep
    ew_sounds(off.run, o);
    CHECK_EQ(o[0], 0u);
    CHECK_EQ(on.hash(), off.hash());                     // sound is nothing a game can see
    CHECK_EQ(ew_units_run(on.run), ew_units_run(off.run));
    on.step();
    ew_sounds(on.run, o); CHECK_EQ(o[0], 0u);            // the sound of the last step only
    // a flood is dropped at 32
    Game f("@on_step fn s() { for (let mut i: i64 = 0; i < 100; i += 1) { beep(440, 10); } }", 1, EW_SOUND);
    f.step();
    ew_sounds(f.run, o); CHECK_EQ(o[0], (uint32_t)kMaxSounds);
    // two runs do not mix
    Game a(src, 1, EW_SOUND), b("@on_step fn s() { tone(100, 100, 10); }", 1, EW_SOUND);
    a.step(); b.step();
    ew_sounds(a.run, o); const int32_t* ra = ew_sounds(a.run, o); const uint32_t na = o[0];
    const int32_t* rb = ew_sounds(b.run, o);
    CHECK_EQ(na, 2u); CHECK_EQ(o[0], 1u); CHECK(ra != rb);
    CHECK(ew_sound_filters(a.run) != nullptr && ew_sound_mix(a.run) != nullptr);
}

namespace {
// a game that uses every sound native, step after step; the units after 300 steps, with sound and without
const char* kMusicGame = R"ew(global n: i64 = 0;
fn loud() {
    music(r"""tune test tps 4 key D lead triangle 6
lead   0...2...4...5...|7...5...4...2...
bass   r...r...o...r...|t...t...f...t...
chords 05
section b
lead   7...5...4...2...|0...2...4...5...
chords 04""");
}
@entry fn e() { loud(); }
@on_step fn s() {
    n += rnd(100);
    voice(n % 5, 9); tone(200 + n % 700, 300, 40); beep(500, 20);
    let k: i64 = step() % 40;
    if (k == 3) { music_volume(9); } if (k == 5) { music_duck(200); } if (k == 7) { music_lane(1, 5); } if (k == 9) { music_filter(0, 900, 4); }
    if (k == 11) { music_tempo(5); } if (k == 13) { music_transpose(2, 0); } if (k == 15) { music_vary(0, 4, 1, 1); } if (k == 17) { music_section("b", 1); }
    if (k == 19) { music_cue("b", 1); } if (k == 21) { music_pause(1); } if (k == 23) { music_pause(0); } if (k == 25) { music_queue("tune two tps 5 key C\nlead   0...2...4...5...\nchords 0"); }
    if (k == 31) { music_stop(); } if (k == 33) { loud(); } if (k == 35) { music("not a tune"); }
})ew";
struct Used { uint64_t units; uint64_t hash; int music; };
Used music_run(uint32_t flags) {
    Game g(kMusicGame, 1, flags);
    CHECK_EQ(g.status(), (int)EW_RUNNING);
    Used u{0, 0, 0};
    for (int i = 0; i < 300; ++i) {
        CHECK_EQ(g.step(), (int)EW_RUNNING);
        uint32_t o[2]; ew_sounds(g.run, o);
        if (o[0] > o[1]) u.music += int(o[0] - o[1]);
    }
    u.units = ew_units_run(g.run); u.hash = g.hash();
    return u;
}
}  // namespace

EW_TEST(sound_and_music_cost_the_same_with_sound_attached_or_not) {
    const Used on = music_run(EW_SOUND), off = music_run(0);
    CHECK(on.music > 20);                                // the tune did play
    CHECK_EQ(off.music, 0);
    CHECK_EQ(on.units, off.units);
    CHECK_EQ(on.hash, off.hash);
    ew_test_fault("sound_charges", true);
    const Used bad = music_run(EW_SOUND);
    ew_test_fault_clear();
    CHECK_MSG(bad.units != off.units, "a sequencer that charges for itself must be found");
}

EW_TEST(every_native_has_a_typed_shape) {
    // the interpreter on WebAssembly calls a native by its signature: only whole numbers and (bytes, length) may appear
    CHECK(native_table_ok());
    Game g("@on_step fn s() {}");
    for (const auto& kv : g.run->read->natives) CHECK_MSG(ember::interp_native_shape_typed(kv.second), kv.first);
}
