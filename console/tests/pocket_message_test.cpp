// console/tests/pocket_message_test.cpp - the message screens without SDL and without a game (console/native/pocket_message.hpp,
// pocket_stop.hpp): wrapping, the plain words, the pad, the picture (inside the screen, readable, the game's picture dimmed under it).
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "pocket_message.hpp"
#include "pocket_stop.hpp"

using namespace ember::pocket;

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #c); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static long lum(const uint8_t* p) { return 3 * p[0] + 6 * p[1] + p[2]; }

int main() {
    // wrapping
    {
        auto w = wrap_message_text("it looked for something that is not there and then stopped", 20);
        bool fits = true;
        for (auto& l : w) fits = fits && int(l.size()) <= 20;
        CHECK(fits && w.size() >= 3 && w[0] == "IT LOOKED FOR", "wrapped to %zu lines, first '%s'", w.size(), w.empty() ? "" : w[0].c_str());
        auto cut = wrap_message_text("ABCDEFGHIJKLMNOPQRSTUVWXYZ", 10);
        CHECK(cut.size() == 3 && cut[0].size() == 10, "long word cut: %zu", cut.size());
        auto odd = wrap_message_text(std::string("caf\xc3\xa9 ok"), 34);
        CHECK(odd.size() == 1 && odd[0].find('?') != std::string::npos, "non ASCII becomes ?");
    }
    // the trap record and the plain words
    {
        const std::string diag = "warn\t3\t1\tunused\ntrap\t42\t7\t@on_tick: bounds check: index 12 of 10\n";
        TrapInfo t = parse_trap(diag.data(), int(diag.size()), 0);
        CHECK(t.line == 42 && t.phase == "@on_tick" && t.reason == "bounds check: index 12 of 10", "line %d phase '%s' reason '%s'", t.line, t.phase.c_str(), t.reason.c_str());
        TrapInfo none = parse_trap("", 0, 9);
        CHECK(none.line == 9 && none.reason.empty(), "no record: stat line used");
        // a game made of several files: the record names the file, and so does the screen
        const std::string in_file = "trap\tlong_belts.ember:42\t7\t@on_tick: bounds check: index 12 of 10\n";
        TrapInfo f = parse_trap(in_file.data(), int(in_file.size()), 9);
        CHECK(f.line == 42 && f.file == "long_belts.ember" && f.phase == "@on_tick" && t.file.empty(), "line %d file '%s'", f.line, f.file.c_str());
        auto has = [](const Message& m, const char* w) { for (const MessageLine& l : m.lines) if (l.text == w) return true; return false; };
        CHECK(has(stop_message(f, StopOptions{true, 1}), "LINE 42 OF long_belts.ember IN on_tick"), "the stop screen names the file");
        CHECK(has(stop_message(t, StopOptions{true, 1}), "LINE 42 IN on_tick"), "a game of one file: the line alone");
        const std::string err = "sema\thud.ember:6\t18\tundefined name 'x'\n";
        CHECK(has(swap_failed_message(err.data(), int(err.size())), "LINE 6 OF hud.ember") && has(start_failed_message("g", err.data(), int(err.size())), "LINE 6 OF hud.ember"), "an error before the start, too");
        CHECK(plain_trap_words("budget exceeded").find("stuck") != std::string::npos, "budget words");
        CHECK(plain_trap_words("divide by zero") != plain_trap_words("budget exceeded"), "different reasons, different words");
        CHECK(!plain_trap_words("something new").empty(), "unknown reason still has words");
    }
    // the stop screen's choices and the loop guard
    {
        TrapInfo t{"@on_tick", "budget exceeded", 5};
        Message a = stop_message(t, StopOptions{true, 1});
        CHECK(a.choices.size() == 2 && a.choices[0].id == kMsgAgain && a.choices[1].id == kMsgMenu && a.first == 0, "stop choices");
        Message b = stop_message(t, StopOptions{true, 2});
        CHECK(b.first == 1, "a game that stops at once again: the cursor is on MENU");
        Message c = stop_message(t, StopOptions{false, 1});
        CHECK(c.choices[1].id == kMsgQuit, "the launcher offers QUIT");
        Message p = pause_message(true);
        CHECK(p.choices.size() == 3 && p.choices[0].id == kMsgResume && p.cancel_id == kMsgResume, "pause choices");
    }
    // the screen: picture, pad, held buttons
    {
        uint8_t fb[kMsgW * kMsgH];
        for (int i = 0; i < kMsgW * kMsgH; ++i) fb[i] = uint8_t((i / 20) % 16);
        uint8_t pal[64];
        for (int i = 0; i < 16; ++i) { pal[i * 4] = uint8_t(i * 16); pal[i * 4 + 1] = uint8_t(255 - i * 16); pal[i * 4 + 2] = 100; pal[i * 4 + 3] = 255; }
        Message m = stop_message(TrapInfo{"@on_tick", "bounds check: index 12 of 10 in the tile map of the game level two", 1234}, StopOptions{true, 1});
        MessageScreen s;
        s.open(m, fb, pal, kMsgBtnA);   // A is still held when the screen opens
        CHECK(s.active() && s.take_changed() && !s.take_changed(), "open marks a change once");
        CHECK(s.step(kMsgBtnA) == kMsgNone, "a held A does not choose");
        CHECK(s.step(0) == kMsgNone && s.step(kMsgBtnA) == kMsgAgain, "A after release chooses START AGAIN");
        CHECK(s.step(0) == kMsgNone && s.step(kMsgBtnDown) == kMsgNone && s.selected() == 1 && s.take_changed(), "down moves");
        CHECK(s.step(0) == kMsgNone && s.step(kMsgBtnDown) == kMsgNone && s.selected() == 0, "down wraps");
        CHECK(s.step(0) == kMsgNone && s.step(kMsgBtnUp) == kMsgNone && s.selected() == 1, "up wraps");
        CHECK(s.step(0) == kMsgNone && s.step(kMsgBtnStart) == kMsgNone && s.step(0) == kMsgNone && s.step(kMsgBtnA) == kMsgMenu, "START does not choose, A chooses the selected one");
        CHECK(s.step(0) == kMsgNone && s.step(kMsgBtnB) == kMsgNone, "B does nothing on the stop screen");
        // colours: the picture is dimmed (no bright colour but the panel's), the panel's text is bright
        const uint8_t* P = s.palette();
        long maxpic = 0;
        for (int i = 0; i < 12; ++i) maxpic = std::max(maxpic, lum(P + i * 4));
        CHECK(maxpic < lum(P + 14 * 4) / 2, "the picture's brightest %ld against the text %ld", maxpic, lum(P + 14 * 4));
        // the panel: indices >= 12 only inside a box that lies fully on the screen; text and bar are there
        int x0 = 999, y0 = 999, x1 = -1, y1 = -1, text = 0, accent = 0;
        for (int y = 0; y < kMsgH; ++y) for (int x = 0; x < kMsgW; ++x) {
            const int v = s.indices()[y * kMsgW + x];
            if (v >= 12) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); }
            if (v == 14) ++text;
            if (v == 15) ++accent;
        }
        CHECK(x0 >= 0 && y0 >= 0 && x1 < kMsgW && y1 < kMsgH && x1 - x0 > 100 && y1 - y0 > 60, "panel box %d,%d..%d,%d", x0, y0, x1, y1);
        CHECK(text > 200 && accent > 40, "text pixels %d, accent pixels %d", text, accent);
        // the picture outside the panel is the game's picture (mapped): the top-left pixel keeps its place in the order
        CHECK(s.indices()[0] < 12, "outside the panel the picture shows");
        uint32_t rgba[kMsgW * kMsgH];
        s.render_rgba(rgba);
        CHECK((rgba[0] >> 24) == 0xFF, "flat picture is opaque");
        // a screen with no game picture and no palette still draws
        MessageScreen n;
        n.open(m, nullptr, nullptr);
        CHECK(n.active() && n.indices()[kMsgW * 70 + 80] <= 15, "no picture, no palette");
        // a very long message is cut to fit
        Message big;
        big.title = "A VERY LONG TITLE THAT DOES NOT FIT";
        for (int i = 0; i < 30; ++i) big.add("line " + std::to_string(i) + " of a message that is far too long for the screen");
        big.choices = {{"ONE", kMsgUserBase}, {"TWO", kMsgUserBase + 1}, {"THREE", kMsgUserBase + 2}, {"FOUR", kMsgUserBase + 3}};
        MessageScreen l;
        l.open(big, fb, pal);
        CHECK(l.choice_count() == 3, "at most three choices");
        int bottom = 0;
        for (int y = 0; y < kMsgH; ++y) for (int x = 0; x < kMsgW; ++x) if (l.indices()[y * kMsgW + x] == 13) bottom = std::max(bottom, y);
        CHECK(bottom < kMsgH - 1, "the panel ends inside the screen (%d)", bottom);
        CHECK(l.step(kMsgBtnA) == kMsgUserBase, "user ids come back");
    }
    // the settings screen: seven rows fit, Left and Right adjust the selected row once per press, a row's new value is drawn at once, nothing is cut off
    {
        SettingsView v;
        Message m = settings_message(v);
        CHECK(m.adjustable && m.choices.size() == size_t(kSetRows) && m.cancel_id == kSetRowBase + kSetBack, "settings rows: %zu", m.choices.size());
        std::string l, val;
        settings_row_text(v, kSetVolume, l, val);
        CHECK(l == "VOLUME" && val == "7", "volume row '%s' '%s'", l.c_str(), val.c_str());
        v.look = "glow"; v.calm = true;
        settings_row_text(v, kSetLook, l, val); CHECK(val == "GLOW", "look value '%s'", val.c_str());
        settings_row_text(v, kSetCalm, l, val); CHECK(val == "ON", "calm value '%s'", val.c_str());
        for (const auto& g : std::vector<std::pair<int, std::string>>{{-1, "PROCESSOR"}, {0, "NONE"}, {1, "1 STEP"}, {3, "3 STEPS"}, {7, "7 STEPS"}}) {
            v.glow_steps = g.first; v.glow_next.clear();
            settings_row_text(v, kSetGlow, l, val); CHECK(l == "GLOW DRAWN IN" && val == g.second, "glow row '%s' '%s'", l.c_str(), val.c_str());
        }
        v.glow_next = "again"; settings_row_text(v, kSetGlow, l, val); CHECK(l == "GLOW NEXT TIME" && val == "TRY ANEW", "glow row '%s' '%s'", l.c_str(), val.c_str());
        v.glow_next = "old"; settings_row_text(v, kSetGlow, l, val); CHECK(l == "GLOW NEXT TIME" && val == "OLD WAY", "glow row '%s' '%s'", l.c_str(), val.c_str());
        CHECK(l.size() <= 14 && val.size() <= 10, "the row fits");
        MessageScreen ms;
        ms.open(m, nullptr, nullptr);
        CHECK(ms.choice_count() == kSetRows, "all seven rows kept (%d)", ms.choice_count());
        int row = -1;
        CHECK(ms.step(kMsgBtnRight) == kMsgNone && ms.take_adjust(&row) == 1 && row == 0, "Right adjusts row 0 by +1");
        CHECK(ms.take_adjust() == 0, "an adjustment is taken once");
        ms.step(0);
        CHECK(ms.step(kMsgBtnRight) == kMsgNone && ms.step(kMsgBtnRight) == kMsgNone, "a held Right is one press");
        ms.take_adjust();
        ms.step(0);
        ms.step(kMsgBtnDown); ms.step(0);
        ms.step(kMsgBtnLeft);
        CHECK(ms.take_adjust(&row) == -1 && row == 1, "Left on the second row");
        ms.take_changed();
        std::vector<uint8_t> before(ms.indices(), ms.indices() + kMsgW * kMsgH);
        ms.set_row(1, "SCREEN LOOK", "CRISP");
        CHECK(ms.take_changed(), "a changed row marks the picture changed");
        CHECK(std::memcmp(before.data(), ms.indices(), before.size()) != 0, "a changed row changes the picture");
        int bottom = 0, left = kMsgW, right = 0;
        for (int y = 0; y < kMsgH; ++y) for (int x = 0; x < kMsgW; ++x) if (ms.indices()[y * kMsgW + x] == 13) { bottom = std::max(bottom, y); left = std::min(left, x); right = std::max(right, x); }
        CHECK(bottom < kMsgH - 1 && left > 0 && right < kMsgW - 1, "the settings panel ends inside the screen (%d..%d, bottom %d)", left, right, bottom);
        CHECK(ms.step(kMsgBtnB) == m.cancel_id, "B is BACK");
        Message plain = pause_message(true);
        MessageScreen ps2;
        ps2.open(plain, nullptr, nullptr);
        ps2.step(kMsgBtnRight);
        CHECK(ps2.take_adjust() == 0, "a plain message has no adjusting");
        Message fail = swap_failed_message("parse\t6\t18\tunexpected token ';'\n", 36);
        bool has_line = false;
        for (const MessageLine& ln : fail.lines) has_line = has_line || ln.text == "LINE 6";
        CHECK(has_line && fail.title == "NOT SWAPPED", "the swap message names the line");
    }
    if (g_fail) { std::printf("pocket_message_test: %d FAILED\n", g_fail); return 1; }
    std::printf("pocket_message_test: PASS\n");
    return 0;
}
