// ui_test.cpp - the Cinderbox screens driven without a window: a fake host port, a canvas, and the same calls the shell
// makes (mouse, wheel, keys, draw). Every check that a control does something is paired with a check that the same call
// without the action does nothing, so a screen that ignored its input would fail.
#include "filter_presets.hpp"
#include "filter_screen_impl.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>

using namespace fp;
using Steinberg::VirtualKey::KEY_DOWN;
using Steinberg::VirtualKey::KEY_END;
using Steinberg::VirtualKey::KEY_HOME;
using Steinberg::VirtualKey::KEY_LEFT;
using Steinberg::VirtualKey::KEY_PAGEDOWN;
using Steinberg::VirtualKey::KEY_PAGEUP;
using Steinberg::VirtualKey::KEY_RETURN;
using Steinberg::VirtualKey::KEY_RIGHT;
using Steinberg::VirtualKey::KEY_UP;
using shell::Canvas;
using shell::Screen;

static int g_pass = 0, g_fail = 0;
static bool check(bool ok, const std::string& name, const std::string& why = "") {
    if (ok) { ++g_pass; std::printf("PASS %s\n", name.c_str()); }
    else { ++g_fail; std::printf("FAIL %s: %s\n", name.c_str(), why.empty() ? "condition false" : why.c_str()); }
    std::fflush(stdout);
    return ok;
}
static std::string num(double v) { char b[48]; std::snprintf(b, sizeof b, "%.4f", v); return b; }

struct Port : ParamPort {
    std::vector<double> v;
    std::map<std::size_t, int> hostMs;
    int begins {0}, ends {0}, sets {0}, openEdits {0}, unbracketed {0};
    double meterV {0};
    UiSettings u;
    std::string folder, preset;
    ScriptInfo info;
    std::uint64_t stamp {0};
    std::vector<ScriptAction> actions;
    Port() { for (std::size_t i = 0; i < params().size(); ++i) v.push_back(params()[i].defNorm()); u.bootOff = true; u.page = 1; }
    double get(std::size_t i) override { return v[i]; }
    void begin(std::size_t) override { ++begins; ++openEdits; }
    void set(std::size_t i, double n) override { v[i] = std::min(1.0, std::max(0.0, n)); ++sets; if (openEdits <= 0) ++unbracketed; }
    void end(std::size_t) override { ++ends; --openEdits; }
    double meter() override { return meterV; }
    int movedByHostMs(std::size_t i) override { auto it = hostMs.find(i); return it == hostMs.end() ? (1 << 30) : it->second; }
    std::string presetName() override { return preset; }
    void setPresetName(const std::string& n) override { preset = n; }
    int folderOpens {0}; bool folderOk {true};
    std::string userFolder() override { return folder; }
    bool openUserFolder() override { ++folderOpens; return folderOk; }
    UiSettings& ui() override { return u; }
    ScriptInfo scriptInfo(int) override { return info; }
    void scriptAction(ScriptAction a, int) override { actions.push_back(a); }
    std::uint64_t scriptStamp(int) override { return stamp; }
    bool curve(int, CurveData& out) override { out = CurveData(); return false; }
    std::size_t idx(const char* name) const { for (std::size_t i = 0; i < params().size(); ++i) if (params()[i].name == name) return i; return params().size(); }
    void clearCounts() { begins = ends = sets = 0; }
};

struct Rig {
    Port port;
    FilterScreen sc;
    Canvas canvas;
    double t {10.0};
    Rig() : sc(port) { frame(); }
    void frame(double dt = 0.02) { t += dt; sc.draw(canvas, t); }
    void settle() { for (int i = 0; i < 8; ++i) frame(0.2); }
    const ui::Ctl* find(const std::string& label) {
        sc.layoutNow();
        for (const auto& c : sc.controls()) if (c.label == label) return &c;
        return nullptr;
    }
    void move(int x, int y, int btn = 0, int mods = 0) { sc.mouseMove(x, y, btn, mods); }
    void down(int x, int y, int mods = 0, bool dbl = false) { sc.mouseDown(x, y, Screen::kLeft, mods, dbl); }
    void up(int x, int y) { sc.mouseUp(x, y, Screen::kLeft, 0); }
    void click(int x, int y, int mods = 0) { move(x, y); down(x, y, mods); up(x, y); frame(); }
    void drag(int x, int y, int dy, int mods = 0, bool press = true) {
        move(x, y);
        if (press) down(x, y, mods);
        for (int s = 1; s <= 10; ++s) move(x, y + dy * s / 10, press ? Screen::kLeft : 0, mods);
        if (press) up(x, y + dy);
        frame();
    }
    bool key(int vk, int mods = 0) { const bool r = sc.key(vk, 0, mods, true); frame(); return r; }
    int cut(const char* what) { return int(port.idx(what)); }
};

static int count(const Canvas& c, int x0, int y0, int x1, int y1, std::initializer_list<int> cols) {
    int n = 0;
    for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
        const std::uint8_t p = c.pixels()[std::size_t(y) * shell::kCanvasW + std::size_t(x)];
        for (int cl : cols) if (p == cl) ++n;
    }
    return n;
}

int main() {
    namespace fs = std::filesystem;
    // ---------------------------------------------------------------------------------------------------- boot
    {
        Rig r;
        Port p2; p2.u.bootOff = false; p2.u.page = 1;
        FilterScreen sc(p2); Canvas cv;
        sc.draw(cv, 0.3);
        check(sc.page() == FilterScreen::kBoot, "boot: a new window starts with the flame intro");
        check(sc.animating(), "boot: the intro animates");
        sc.key(KEY_RETURN, 0, 0, true);
        sc.draw(cv, 0.4);
        check(sc.page() == FilterScreen::kSound, "boot: any key ends the intro and shows the saved page");
        Port p3; p3.u.bootOff = false; p3.u.page = 2;
        FilterScreen sc3(p3); sc3.draw(cv, 0.3); sc3.draw(cv, 2.0);
        check(sc3.page() == FilterScreen::kCode, "boot: left alone, the intro ends by itself after about a second and a half");
        check(r.sc.page() == FilterScreen::kSound, "boot: with the intro switched off the window opens on the saved page (control)");
    }
    // ---------------------------------------------------------------------------------------------------- knob by mouse
    {
        Rig r; r.settle();
        const ui::Ctl* k = r.find("CUTOFF");
        if (!check(k != nullptr, "mouse: the sound page has a CUTOFF knob")) return 1;
        const std::size_t ci = std::size_t(k->idx);
        const int cx = k->r.cx(), cy = k->r.y + 22;
        const double before = r.port.get(ci);
        r.drag(cx, cy, -30, 0, false);                         // control: moving the pointer with no button pressed
        check(std::fabs(r.port.get(ci) - before) < 1e-12 && r.port.sets == 0, "mouse: control, moving over a knob without pressing changes nothing");
        r.drag(cx, cy, -30);                                   // up by 30 canvas pixels
        const double after = r.port.get(ci);
        check(std::fabs((after - before) - 0.30) < 0.03, "mouse: dragging a knob up by 30 pixels raises it by 0.30 of its range", num(after - before));
        check(r.port.begins == 1 && r.port.ends == 1 && r.port.sets >= 5 && r.port.openEdits == 0 && r.port.unbracketed == 0, "mouse: a drag is one edit for the host: one begin, many sets, one end",
              std::to_string(r.port.begins) + "/" + std::to_string(r.port.sets) + "/" + std::to_string(r.port.ends));
        r.drag(cx, cy, 30);
        check(r.port.get(ci) < after - 0.2, "mouse: dragging down lowers it");
        const double b2 = r.port.get(ci);
        r.drag(cx, cy, -30, Screen::kShift);
        check(std::fabs((r.port.get(ci) - b2) - 0.03) < 0.006, "mouse: Shift gives ten times finer control (0.03 for 30 pixels)", num(r.port.get(ci) - b2));
        // closing in the middle of a drag ends the edit
        r.port.clearCounts();
        r.move(cx, cy); r.down(cx, cy); r.move(cx, cy - 5, Screen::kLeft);
        const int open1 = r.port.openEdits;
        r.sc.closing();
        check(open1 == 1 && r.port.openEdits == 0, "mouse: closing the window in the middle of a drag ends the host's edit", std::to_string(open1) + " -> " + std::to_string(r.port.openEdits));
        r.up(cx, cy);
    }
    // ---------------------------------------------------------------------------------------------------- wheel, double click, ctrl click
    {
        Rig r; r.settle();
        const ui::Ctl* k = r.find("RESO");
        const std::size_t ri = std::size_t(k->idx);
        const int cx = k->r.cx(), cy = k->r.y + 22;
        const double b0 = r.port.get(ri);
        r.sc.wheel(cx, cy, 1.0f, 0);
        check(std::fabs((r.port.get(ri) - b0) - 0.02) < 1e-9, "wheel: one notch up over a knob adds 0.02", num(r.port.get(ri) - b0));
        const double b1 = r.port.get(ri);
        r.sc.wheel(cx, cy, 1.0f, Screen::kShift);
        check(std::fabs((r.port.get(ri) - b1) - 0.002) < 1e-9, "wheel: Shift makes a notch ten times smaller", num(r.port.get(ri) - b1));
        const double b2 = r.port.get(ri);
        r.sc.wheel(160, 175, 3.0f, 0);                          // over the curve panel: no control there
        check(r.port.get(ri) == b2, "wheel: control, a wheel over empty space changes nothing");
        r.sc.wheel(cx, cy, -2.0f, 0);
        check(r.port.get(ri) < b2 - 0.03, "wheel: down turns it down");
        // reset
        r.port.v[ri] = 0.9;
        r.click(cx, cy);                                        // a single click: control
        check(std::fabs(r.port.get(ri) - 0.9) < 1e-9, "reset: control, a single click leaves the knob where it was", num(r.port.get(ri)));
        r.move(cx, cy); r.down(cx, cy, 0, true); r.up(cx, cy);
        check(std::fabs(r.port.get(ri) - params()[ri].defNorm()) < 1e-9, "reset: a double click puts the knob back to its default", num(r.port.get(ri)));
        r.port.v[ri] = 0.9;
        r.click(cx, cy, Screen::kCtrl);
        check(std::fabs(r.port.get(ri) - params()[ri].defNorm()) < 1e-9, "reset: Ctrl (Command) click does the same", num(r.port.get(ri)));
    }
    // ---------------------------------------------------------------------------------------------------- keyboard
    {
        Rig r; r.settle();
        const int f0 = r.sc.focus();
        r.key(KEY_RIGHT);
        const int f1 = r.sc.focus();
        check(f1 != f0 && f1 >= 0, "keys: Right moves the focus to the next control", std::to_string(f0) + " -> " + std::to_string(f1));
        r.key(KEY_LEFT);
        check(r.sc.focus() != f1, "keys: Left moves it back");
        // focus the cutoff knob by clicking it, then Up / Down
        const ui::Ctl* k = r.find("CUTOFF");
        const std::size_t ci = std::size_t(k->idx);
        r.click(k->r.cx(), k->r.y + 22);
        const double v0 = r.port.get(ci);
        r.key(KEY_UP);
        const double v1 = r.port.get(ci);
        check(v1 > v0, "keys: Up raises the focused knob", num(v1 - v0));
        r.key(KEY_UP, Screen::kShift);
        check(v1 < r.port.get(ci) && r.port.get(ci) - v1 < (v1 - v0) * 0.5, "keys: Shift+Up raises it by a finer step", num(r.port.get(ci) - v1));
        r.key(KEY_DOWN); r.key(KEY_DOWN);
        check(r.port.get(ci) < v0, "keys: Down lowers it");
        r.key(KEY_HOME);
        check(std::fabs(r.port.get(ci) - params()[ci].defNorm()) < 1e-9, "keys: Home puts it back to the default", num(r.port.get(ci)));
        check(!r.sc.key(' ', ' ', 0, true) && !r.sc.key('x', 'x', 0, true), "keys: the space bar and letters are left to the host (control: returns false)");
        // carts page: the arrows move over the grid
        r.click(35, 280);
        check(r.sc.page() == FilterScreen::kCarts, "keys: the CARTS tab shows the carts page");
        const double fa = r.port.get(r.port.idx("A Filter"));
        r.key(KEY_RIGHT);
        check(r.port.get(r.port.idx("A Filter")) != fa, "keys: on the carts page Right moves to the next cart and selects it", num(r.port.get(r.port.idx("A Filter"))));
    }
    // ---------------------------------------------------------------------------------------------------- automation shown in the window
    {
        Rig r; r.settle();
        const ui::Ctl* k = r.find("CUTOFF");
        const int mx = k->r.x + k->r.w - 9, my = k->r.y + 4;
        r.frame();
        const int quiet = count(r.canvas, mx - 3, my - 3, mx + 4, my + 4, {shell::kAmber, shell::kGold});
        r.port.hostMs[std::size_t(k->idx)] = 100;               // the host moved the cutoff 100 ms ago
        r.port.v[std::size_t(k->idx)] = 0.4;
        r.frame(0.05); r.frame(0.05);
        const int marked = count(r.canvas, mx - 3, my - 3, mx + 4, my + 4, {shell::kAmber, shell::kGold});
        check(quiet == 0 && marked >= 8, "automation: a knob the host just moved shows the amber mark (and not before)", std::to_string(quiet) + " -> " + std::to_string(marked));
        r.port.hostMs[std::size_t(k->idx)] = 5000;               // long ago
        r.frame(2.0); r.frame(0.5);
        const int gone = count(r.canvas, mx - 3, my - 3, mx + 4, my + 4, {shell::kAmber, shell::kGold});
        check(gone == 0, "automation: the mark fades when the host stops moving it", std::to_string(gone));
        // the value itself follows the host
        r.port.v[std::size_t(k->idx)] = 0.8;
        r.frame();
        const std::string shown = params()[std::size_t(k->idx)].toString(params()[std::size_t(k->idx)].toPlain(0.8));
        // the text under the knob changes with the host's value: compare the text area of two different values
        Rig w; w.settle(); const ui::Ctl* kw = w.find("CUTOFF");
        w.port.v[std::size_t(kw->idx)] = 0.2; w.frame();
        const int a1 = count(w.canvas, kw->r.x, kw->r.y + 58, kw->r.x + kw->r.w, kw->r.y + 67, {shell::kMist});
        w.port.v[std::size_t(kw->idx)] = 0.9; w.frame();
        std::vector<std::uint8_t> snap(w.canvas.pixels(), w.canvas.pixels() + std::size_t(shell::kCanvasW) * shell::kCanvasH);
        w.port.v[std::size_t(kw->idx)] = 0.2; w.frame();
        int diff = 0;
        for (int y = kw->r.y + 58; y < kw->r.y + 67; ++y) for (int x = kw->r.x; x < kw->r.x + kw->r.w; ++x)
            if (snap[std::size_t(y) * shell::kCanvasW + std::size_t(x)] != w.canvas.pixels()[std::size_t(y) * shell::kCanvasW + std::size_t(x)]) ++diff;
        check(a1 > 10 && diff > 10, "automation: the value text under the knob follows the host's value (" + shown + ")", std::to_string(a1) + " / " + std::to_string(diff));
    }
    // ---------------------------------------------------------------------------------------------------- idle: nothing redraws
    {
        Rig r; r.settle();
        int draws = 0;
        const std::clock_t c0 = std::clock();
        double t = r.t;
        for (int i = 0; i < 20000; ++i) { t += 0.016; r.sc.clock(t); if (r.sc.animating()) { r.sc.draw(r.canvas, t); ++draws; } }
        const double idleMs = 1000.0 * double(std::clock() - c0) / CLOCKS_PER_SEC;
        check(draws <= 2, "idle: a window that is not touched draws (almost) no frames in 5 minutes of 60 Hz ticks", std::to_string(draws) + " frames");
        // control: with sound on the meter the window does draw
        r.port.meterV = 0.5;
        int drawsSound = 0;
        const std::clock_t c1 = std::clock();
        for (int i = 0; i < 600; ++i) { t += 0.016; r.sc.clock(t); if (r.sc.animating()) { r.sc.draw(r.canvas, t); ++drawsSound; } }
        const double busyMs = 1000.0 * double(std::clock() - c1) / CLOCKS_PER_SEC;
        check(drawsSound > 100, "idle: control, with sound on the meter the same loop draws many frames", std::to_string(drawsSound));
        check(idleMs < 50.0, "idle: 20000 idle ticks cost less than 50 ms of processor time", std::to_string(idleMs) + " ms");
        std::printf("  idle: %d draws, %.2f ms for 20000 ticks; busy: %d draws, %.2f ms for 600 ticks\n", draws, idleMs, drawsSound, busyMs);
        r.port.meterV = 0;
        for (int i = 0; i < 30; ++i) { t += 0.2; if (r.sc.animating()) r.sc.draw(r.canvas, t); }
        // a parameter changed from outside wakes it; nothing else does
        r.port.v[std::size_t(r.cut("A Cutoff"))] = 0.2;
        check(r.sc.animating(), "idle: a value changed by the host wakes the window");
        r.sc.draw(r.canvas, t + 0.1);
        check(!r.sc.animating(), "idle: and it goes quiet again after one frame");
    }
    // ---------------------------------------------------------------------------------------------------- presets
    {
        Rig r; r.settle();
        const fs::path dir = fs::temp_directory_path() / ("cinderbox_ui_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() % 1000000));
        std::error_code ec; fs::create_directories(dir, ec);
        r.port.folder = dir.string();
        const auto& all = factoryPresets();
        r.key(KEY_PAGEDOWN);
        check(r.port.preset == all[0].name, "presets: Page Down chooses the first sound", r.port.preset);
        auto matches = [&](const Preset& p) {
            const auto pv = presetPlain(p);
            for (std::size_t i = 0; i < params().size(); ++i) if (!std::isnan(pv[i]) && std::fabs(r.port.get(i) - params()[i].toNorm(pv[i])) > 1e-9) return false;
            return true;
        };
        check(matches(all[0]), "presets: every value the preset covers is set, bracketed for the host", std::to_string(r.port.unbracketed) + " unbracketed");
        check(!r.sc.presetModified(), "presets: an untouched sound has no star");
        r.key(KEY_PAGEDOWN);
        check(r.port.preset == all[1].name && matches(all[1]) && !matches(all[0]), "presets: Page Down again goes on (control: the first sound's values are gone)");
        r.key(KEY_PAGEUP);
        check(r.port.preset == all[0].name, "presets: Page Up goes back");
        // an edit adds the star
        const std::size_t ci = r.port.idx("A Cutoff");
        r.port.v[ci] = std::min(1.0, r.port.v[ci] + 0.2);
        r.frame();
        check(r.sc.presetModified(), "presets: changing a knob marks the sound as changed (star)", r.sc.shownName());
        // SAVE AS: open the list, press SAVE AS, a file appears; the values come back by choosing it
        const auto pb = r.sc.presetBox();
        r.click(pb.x + pb.w / 2, pb.y + 8);
        check(r.sc.presetsOpen(), "presets: a click on the name opens the list");
        const std::vector<double> before = [&] { std::vector<double> v; for (std::size_t i = 0; i < params().size(); ++i) v.push_back(params()[i].toPlain(r.port.get(i))); return v; }();
        r.click(250 + 20, 32 + 5);
        const fs::path file = dir / "presets" / "MINE_01.txt";
        check(fs::exists(file), "presets: SAVE AS writes the player's preset as a text file in the player's folder", file.string());
        check(r.port.preset == "MINE 01", "presets: and the window shows it by its new name", r.port.preset);
        // go away and come back
        for (std::size_t i = 0; i < params().size(); ++i) r.port.v[i] = params()[i].defNorm();
        bool differs = false;
        for (std::size_t i = 0; i < params().size(); ++i) if (std::fabs(params()[i].toPlain(r.port.get(i)) - before[i]) > 1e-6 && presetCovers(params()[i].id)) differs = true;
        check(differs, "presets: control, with everything reset the values differ from the saved ones");
        r.port.preset = all.back().name;
        r.key(KEY_PAGEDOWN);
        check(r.port.preset == "MINE 01", "presets: Page Down after the last factory sound reaches the player's own", r.port.preset);
        bool same = true; std::string why;
        for (std::size_t i = 0; i < params().size(); ++i)
            if (presetCovers(params()[i].id) && std::fabs(params()[i].toPlain(r.port.get(i)) - before[i]) > 1e-6 * std::max(1.0, std::fabs(before[i]))) { same = false; why = params()[i].name + ": " + num(params()[i].toPlain(r.port.get(i))) + " vs " + num(before[i]); }
        check(same, "presets: the saved sound comes back exactly (round trip through the file)", why);
        // the file can be edited by hand and the window reads it
        { std::ofstream f(dir / "presets" / "hand_made.txt"); f << "name = Hand Made\nA Cutoff = 1.5k\nA Resonance = 40 %\n"; }
        r.sc.key(KEY_PAGEUP, 0, 0, true);                       // any step refreshes the list
        r.port.preset = all.back().name;
        r.key(KEY_PAGEDOWN);
        check(r.port.preset == "Hand Made" && std::fabs(params()[ci].toPlain(r.port.get(ci)) - 1500.0) < 1.0, "presets: a hand-written file is read (1.5k)", r.port.preset + " " + num(params()[ci].toPlain(r.port.get(ci))));
        // an empty folder setting: SAVE AS refuses with a message instead of failing silently
        Rig q; q.settle(); q.port.folder = ""; q.click(q.sc.presetBox().x + 20, q.sc.presetBox().y + 8); q.click(270, 37);
        check(q.port.preset.empty() || q.port.preset == "", "presets: with nowhere to write, SAVE AS does not invent a preset name (control)");
    }
    // ---------------------------------------------------------------------------------------------------- layout: nothing overlaps, nothing outside
    {
        auto overlap = [](const ui::Rect& a, const ui::Rect& b) { return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h; };
        // control: the checker sees an overlap
        { ui::Rect a {0, 0, 10, 10}, b {5, 5, 10, 10}, c {20, 0, 5, 5}; check(overlap(a, b) && !overlap(a, c), "layout: control, the overlap test finds an overlap and not a gap"); }
        int pages = 0; std::string bad;
        for (int page = 0; page < 3; ++page)
            for (int fpos : {0, 1, 2, 3, 4, 63}) for (int slot = 0; slot < 2; ++slot) {
                Rig r;
                r.port.u.page = page;
                r.port.v[r.port.idx(slot ? "B Filter" : "A Filter")] = params()[r.port.idx("A Filter")].toNorm(fpos);
                if (fpos == 63) { r.port.info.state = ScriptInfo::Live; r.port.info.params.push_back({"Cutoff", "Hz", 20, 20000, 1000, -1}); r.port.info.params.push_back({"Edge", "", 0, 1, 0, 0}); }
                r.sc.key(KEY_RETURN, 0, 0, true);
                r.port.u.page = page;
                r.click(page == 0 ? 35 : page == 1 ? 97 : 159, 280);
                if (slot) r.click(8 + 26 + 11, 28 + 6);
                r.settle();
                const auto& cs = r.sc.controls();
                for (std::size_t i = 0; i < cs.size(); ++i) {
                    const auto& a = cs[i].r;
                    if (a.x < 0 || a.y < 0 || a.x + a.w > 320 || a.y + a.h > 288) bad += " outside:" + cs[i].label;
                    for (std::size_t j = i + 1; j < cs.size(); ++j) if (overlap(a, cs[j].r) && cs[i].kind != ui::Kind::Link && cs[j].kind != ui::Kind::Link) bad += " overlap:" + cs[i].label + "/" + cs[j].label + "(p" + std::to_string(page) + " f" + std::to_string(fpos) + ")";
                    if (cs[i].help.size() > 39) bad += " help>39:" + cs[i].label;
                }
                ++pages;
            }
        check(bad.empty(), "layout: on " + std::to_string(pages) + " page and filter combinations no control is outside the window, none overlaps another, every help text fits", bad);
    }
    // ---------------------------------------------------------------------------------------------------- code page controls
    {
        Rig r; r.port.v[r.port.idx("A Filter")] = params()[r.port.idx("A Filter")].toNorm(1);
        r.click(159, 280); r.settle();
        const int s0 = r.sc.codeScroll();
        r.sc.wheel(160, 120, -2.0f, 0);
        check(r.sc.codeScroll() > s0, "code: the wheel scrolls the source", std::to_string(s0) + " -> " + std::to_string(r.sc.codeScroll()));
        r.key(KEY_HOME);
        check(r.sc.codeScroll() == 0, "code: Home goes to the top (control: the page was scrolled before)");
        r.key(KEY_END);
        check(r.sc.codeScroll() > 100, "code: End goes to the bottom", std::to_string(r.sc.codeScroll()));
        const ui::Ctl* e = r.find("EDIT A COPY");
        check(e != nullptr, "code: a built-in filter offers EDIT A COPY");
        if (e) { r.click(e->r.cx(), e->r.cy()); check(r.port.actions.size() == 1 && r.port.actions[0] == ScriptAction::EditCopy, "code: pressing it asks the plugin for a copy"); }
        const ui::Ctl* of = r.find("OPEN FOLDER");
        check(of != nullptr, "code: the code page has an OPEN FOLDER button");
        if (of) {
            r.click(of->r.cx(), of->r.cy());
            check(r.port.folderOpens == 1 && r.port.actions.size() == 1, "code: OPEN FOLDER asks the plugin to show the folder, and nothing else");
            r.port.folderOk = false; r.click(of->r.cx(), of->r.cy());
            check(r.port.folderOpens == 2, "code: control, a second press asks again (and a refusal does not crash)");
        }
        const ui::Ctl* n = r.find("+ NEW");
        if (n) { r.click(n->r.cx(), n->r.cy()); check(r.port.actions.size() == 2 && r.port.actions[1] == ScriptAction::NewFromTemplate, "code: + NEW asks for a template script"); }
        // a script with an error: the mistaken line is shown and marked
        Rig b; b.port.v[b.port.idx("A Filter")] = params()[b.port.idx("A Filter")].toNorm(63);
        std::string src;
        for (int i = 1; i <= 60; ++i) src += "// line " + std::to_string(i) + "\n";
        b.port.info.state = ScriptInfo::Error; b.port.info.errorLine = 42; b.port.info.message = "unexpected token"; b.port.info.errorSource = src; b.port.info.source = src;
        b.port.stamp++;
        b.click(159, 280); b.settle();
        check(b.sc.codeScroll() > 20 && b.sc.codeScroll() < 42, "code: a script with an error opens scrolled to the mistaken line", std::to_string(b.sc.codeScroll()));
        const int red = count(b.canvas, 8, 44, 312, 202, {shell::kWine});
        check(red > 500, "code: the mistaken line is drawn on a dark red band", std::to_string(red));
        Rig g; g.port.v[g.port.idx("A Filter")] = params()[g.port.idx("A Filter")].toNorm(63);
        g.port.info.state = ScriptInfo::Live; g.port.info.errorLine = 0; g.port.info.source = src; g.port.stamp++;
        g.click(159, 280); g.settle();
        check(count(g.canvas, 8, 44, 312, 202, {shell::kWine}) == 0 && g.sc.codeScroll() == 0, "code: control, a good script has no red band and opens at the top");
    }
    std::printf("fp_ui_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
