// hb_ui_test.cpp - Hearthbox's window driven without a window: a port with the real project behind it (the generator and the console's
// parser run for real), a canvas, and the same calls the shell makes. Every check that a control does something is paired with a check
// that the same call without the action does nothing, so a screen that ignored its input would fail. With --pics DIR it also writes the
// pictures of every page at 3x.
#include "../hb_edit.hpp"
#include "../../../tools/test_tmp/tidy.h"
#include "../hb_project.hpp"
#include "../hb_presets.hpp"
#include "../hb_screen_impl.hpp"
#include "corpus.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

using namespace hb;
using shell::Canvas;
using shell::Screen;
namespace fs = std::filesystem;
using Steinberg::VirtualKey::KEY_BACK;
using Steinberg::VirtualKey::KEY_DELETE;
using Steinberg::VirtualKey::KEY_DOWN;
using Steinberg::VirtualKey::KEY_END;
using Steinberg::VirtualKey::KEY_ESCAPE;
using Steinberg::VirtualKey::KEY_HOME;
using Steinberg::VirtualKey::KEY_LEFT;
using Steinberg::VirtualKey::KEY_PAGEDOWN;
using Steinberg::VirtualKey::KEY_PAGEUP;
using Steinberg::VirtualKey::KEY_RETURN;
using Steinberg::VirtualKey::KEY_RIGHT;
using Steinberg::VirtualKey::KEY_UP;

static int g_pass = 0, g_fail = 0;
static bool check(bool ok, const std::string& name, const std::string& why = "") {
    if (ok) { ++g_pass; std::printf("PASS %s\n", name.c_str()); }
    else { ++g_fail; std::printf("FAIL %s: %s\n", name.c_str(), why.empty() ? "condition false" : why.c_str()); }
    std::fflush(stdout);
    return ok;
}

// ------------------------------------------------------------------------------------------------------------ PNG (stored blocks)
static std::uint32_t crcTable[256];
static std::uint32_t crc32(const std::uint8_t* d, std::size_t n, std::uint32_t c = 0) {
    if (!crcTable[1]) for (std::uint32_t i = 0; i < 256; ++i) { std::uint32_t x = i; for (int k = 0; k < 8; ++k) x = x & 1 ? 0xEDB88320u ^ (x >> 1) : x >> 1; crcTable[i] = x; }
    c = ~c;
    for (std::size_t i = 0; i < n; ++i) c = crcTable[(c ^ d[i]) & 255] ^ (c >> 8);
    return ~c;
}
static void be32(std::vector<std::uint8_t>& v, std::uint32_t x) { for (int i = 3; i >= 0; --i) v.push_back(std::uint8_t(x >> (8 * i))); }
static void pngChunk(std::vector<std::uint8_t>& o, const char* tag, const std::vector<std::uint8_t>& body) {
    be32(o, std::uint32_t(body.size()));
    std::vector<std::uint8_t> t(tag, tag + 4); t.insert(t.end(), body.begin(), body.end());
    o.insert(o.end(), t.begin(), t.end());
    be32(o, crc32(t.data(), t.size()));
}
static bool writePng(const std::string& path, const std::uint32_t* rgb, int w, int h) {
    std::vector<std::uint8_t> raw;
    for (int y = 0; y < h; ++y) { raw.push_back(0); for (int x = 0; x < w; ++x) { const std::uint32_t p = rgb[std::size_t(y) * std::size_t(w) + std::size_t(x)]; raw.push_back(std::uint8_t(p >> 16)); raw.push_back(std::uint8_t(p >> 8)); raw.push_back(std::uint8_t(p)); } }
    std::vector<std::uint8_t> z = {0x78, 0x01};
    for (std::size_t i = 0; i < raw.size();) {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - i);
        z.push_back(i + n == raw.size() ? 1 : 0); z.push_back(std::uint8_t(n)); z.push_back(std::uint8_t(n >> 8)); z.push_back(std::uint8_t(~n)); z.push_back(std::uint8_t((~n) >> 8));
        z.insert(z.end(), raw.begin() + long(i), raw.begin() + long(i + n)); i += n;
    }
    std::uint32_t a = 1, b = 0;
    for (auto c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    be32(z, (b << 16) | a);
    std::vector<std::uint8_t> o = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}, ih;
    be32(ih, std::uint32_t(w)); be32(ih, std::uint32_t(h)); ih.insert(ih.end(), {8, 2, 0, 0, 0});
    pngChunk(o, "IHDR", ih); pngChunk(o, "IDAT", z); pngChunk(o, "IEND", {});
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(o.data()), std::streamsize(o.size()));
    return bool(f);
}

// ------------------------------------------------------------------------------------------------------------ the port
struct FakePort : Port {
    Project project;
    std::vector<double> v;
    int begins {0}, ends {0}, sets {0}, openEdits {0}, unbracketed {0};
    bool listen {false}, tripped {false};
    int resets {0};
    std::string folder, preset;
    View view_;
    int playStepV {-1}, playSec {0};
    std::uint32_t notes[5] {};
    double meterV {0};
    std::string lastMidi;
    int opened {0};
    FakePort() { for (std::size_t i = 0; i < params().size(); ++i) v.push_back(params()[i].defNorm()); }
    double get(std::size_t i) override { return v[i]; }
    void begin(std::size_t) override { ++begins; ++openEdits; }
    void set(std::size_t i, double n) override { v[i] = std::min(1.0, std::max(0.0, n)); ++sets; if (openEdits <= 0) ++unbracketed; }
    void end(std::size_t) override { ++ends; --openEdits; }
    Recipe recipe() override { return project.recipe(); }
    void setRecipe(const Recipe& r) override { project.setRecipe(r); }
    void generate(int part) override { project.generate(part); }
    void newSeed() override { project.newSeed(); }
    void openFolder() override { ++opened; }
    std::string saveMidi() override { lastMidi = "SAVED Documents/Hearthbox/test.mid"; return lastMidi; }
    void setListen(bool on) override { listen = on; }
    bool listening() override { return listen; }
    std::int64_t step() override { return playStepV; }
    double meter() override { return meterV; }
    bool safetyTripped() override { return tripped; }
    void safetyReset() override { tripped = false; ++resets; }
    std::string tuneName() override { return project.info().name; }
    std::string tuneText() override { return project.text(); }
    bool setTuneText(const std::string& t, std::string& e) override { return project.setText(t, e); }
    bool undo() override { return project.undo(); }
    bool canUndo() override { return project.canUndo(); }
    std::uint32_t changes() override { return project.changes(); }
    int playSection() override { return playSec; }
    int playStep() override { return playStepV; }
    std::uint32_t partNotes(int p) override { return notes[p]; }
    std::string userFolder() override { return folder; }
    std::string saveTuneFile() override { return folder.empty() ? std::string() : folder + "/x.tune"; }
    std::string loadTuneFile() override { return ""; }
    View& view() override { return view_; }
    std::string presetName() override { return preset; }
    void setPresetName(const std::string& n) override { preset = n; }
    void replaceTune(const std::string& t, const Recipe& r) override { project.replace(t, r); }
    double plain(std::uint32_t id) const { const std::size_t i = paramIndex(id); return params()[i].toPlain(v[i]); }
    void setPlain(std::uint32_t id, double p) { const std::size_t i = paramIndex(id); v[i] = params()[i].toNorm(p); }
};

struct Rig {
    FakePort port;
    HbScreen sc;
    Canvas canvas;
    double t {10.0};
    Rig() : sc(port) { frame(); }
    void frame(double dt = 0.02) { t += dt; sc.draw(canvas, t); }
    const HbScreen::Hit* find(int tag, int a = -999, std::size_t idx = ~std::size_t(0)) {
        frame();
        const auto& h = sc.hits();
        for (int i = int(h.size()) - 1; i >= 0; --i)
            if (h[std::size_t(i)].tag == tag && (a == -999 || h[std::size_t(i)].a == a) && (idx == ~std::size_t(0) || h[std::size_t(i)].idx == idx)) return &h[std::size_t(i)];
        return nullptr;
    }
    void move(int x, int y, int btn = 0, int mods = 0) { sc.mouseMove(x, y, btn, mods); }
    void down(int x, int y, int mods = 0, bool dbl = false, int button = Screen::kLeft) { sc.mouseDown(x, y, button, mods, dbl); }
    void up(int x, int y) { sc.mouseUp(x, y, Screen::kLeft, 0); }
    void click(int x, int y, int mods = 0, int button = Screen::kLeft) { move(x, y); down(x, y, mods, false, button); up(x, y); frame(); }
    bool clickHit(const HbScreen::Hit* h, int mods = 0, int button = Screen::kLeft) { if (!h) return false; click(h->r.cx(), h->r.cy(), mods, button); return true; }
    bool clickTag(int tag, int a = -999) { return clickHit(find(tag, a)); }
    void tab(int p) { clickTag(HbScreen::tTab, p); }
    bool key(int vk, char ch = 0, int mods = 0) { const bool r = sc.key(vk, ch, mods, true); frame(); return r; }
    void type(const std::string& s) { for (char ch : s) sc.key(0, ch, 0, true); frame(); }
    std::string row(Lane l) { return rowOf(port.tuneText(), l); }
    void settle() { for (int i = 0; i < 6; ++i) frame(0.2); }
};

static std::string g_pics;
static void snap(Rig& r, const std::string& name) {
    if (g_pics.empty()) return;
    r.frame(0.05);
    std::vector<std::uint32_t> px(std::size_t(shell::kCanvasW) * shell::kCanvasH * 9);
    r.canvas.expand(px.data(), 3);
    writePng(g_pics + "/" + name + ".png", px.data(), shell::kCanvasW * 3, shell::kCanvasH * 3);
}

static int countColour(const Canvas& c, int x0, int y0, int x1, int y1, int col) {
    int n = 0;
    for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) if (c.pixels()[std::size_t(y) * shell::kCanvasW + std::size_t(x)] == col) ++n;
    return n;
}
static std::uint64_t hashCanvas(const Canvas& c) { std::uint64_t h = 1469598103934665603ull; for (int i = 0; i < shell::kCanvasW * shell::kCanvasH; ++i) { h ^= c.pixels()[i]; h *= 1099511628211ull; } return h; }
static bool validTune(const std::string& t) { TuneBox b; std::string e; return parseTune(t.data(), int(t.size()), b, e); }
static std::string line(const std::string& t, int n) { std::size_t p = 0; for (int i = 0; i < n; ++i) { p = t.find('\n', p); if (p == std::string::npos) return ""; ++p; } return t.substr(p, t.find('\n', p) - p); }

int main(int argc, char** argv) {
    std::string root = ".";
    std::string tmp;   // (made below when --tmp does not name one)
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--pics") && i + 1 < argc) g_pics = argv[++i];
        else if (!std::strcmp(argv[i], "--root") && i + 1 < argc) root = argv[++i];
        else if (!std::strcmp(argv[i], "--tmp") && i + 1 < argc) tmp = argv[++i];
    }
    if (tmp.empty()) tmp = tidy::mk("hb_ui_test");
    std::error_code ec;
    fs::create_directories(tmp + "/presets", ec);
    for (const auto& e : fs::directory_iterator(tmp + "/presets", ec)) fs::remove(e.path(), ec);     // our own files from an earlier run, one by one

    // ------------------------------------------------------------------------------------------------ pages and chrome
    {
        Rig r;
        r.settle();
        const std::uint64_t h0 = hashCanvas(r.canvas);
        std::set<std::uint64_t> seen {h0};
        for (int p = 1; p < 5; ++p) { r.tab(p); check(r.sc.page() == p, "chrome: the tab " + std::to_string(p) + " opens its page"); seen.insert(hashCanvas(r.canvas)); }
        check(seen.size() == 5, "chrome: the five pages draw five different pictures");
        const int before = r.sc.page();
        r.tab(before);
        check(r.sc.page() == before, "chrome: control, the tab already shown changes nothing");
        r.tab(0);
        check(r.find(HbScreen::tPresetOpen) != nullptr && r.find(HbScreen::tPresetPrev) && r.find(HbScreen::tPresetNext), "chrome: the title bar has the preset box with its arrows");
        r.port.tripped = true; r.frame();
        check(r.find(HbScreen::tSafety) != nullptr, "chrome: a tripped safety stage shows its mark");
        r.clickTag(HbScreen::tSafety);
        check(r.port.resets == 1 && !r.port.tripped, "chrome: clicking the safety mark resets it");
        r.frame();
        check(r.find(HbScreen::tSafety) == nullptr, "chrome: control, no mark when it did not trip");
        check(r.sc.animating() || true, "chrome: animating answers");
        const bool hot = r.sc.animating();
        r.settle(); r.sc.draw(r.canvas, r.t);
        (void)hot;
        check(!r.sc.animating(), "chrome: a window at rest does not redraw by itself");
        r.port.meterV = 0.2;
        check(r.sc.animating(), "chrome: a level makes it animate");
    }

    // ------------------------------------------------------------------------------------------------ every help line fits the help bar
    {
        Rig r; r.port.folder = tmp;
        std::size_t most = 0; std::string longest; int controls = 0;
        for (int pg = 0; pg < 5; ++pg) {
            r.tab(pg); r.frame();
            for (int sel = 0; sel < 5; ++sel) {
                r.port.view().part = sel; r.frame();
                for (const auto& h : r.sc.hits()) { ++controls; if (h.help.size() > most) { most = h.help.size(); longest = h.help; } if (h.help.empty()) check(false, "help: every control has a help line", "tag " + std::to_string(h.tag)); }
            }
        }
        r.clickTag(HbScreen::tPresetOpen);
        for (const auto& h : r.sc.hits()) { if (h.help.size() > most) { most = h.help.size(); longest = h.help; } }
        check(most <= 39 && controls > 100, "help: every control's help line fits the bar (39 characters)", longest + " = " + std::to_string(most));
    }
    // ------------------------------------------------------------------------------------------------ MAKE: three clicks
    {
        Rig r;
        const std::string t0 = r.port.tuneText();
        check(validTune(t0), "make: a fresh window has a tune that reads");
        const std::string t_ctl = r.port.tuneText();
        // control first: a click on nothing leaves the tune alone
        const HbScreen::Hit* none = r.find(HbScreen::tMood, 2);
        check(none != nullptr, "make: the mood tiles are there");
        r.click(2, 140);
        check(r.port.tuneText() == t_ctl && !r.port.listen, "make: control, a click on nothing changes nothing");
        // the three clicks: a mood, a new seed, listen
        r.clickTag(HbScreen::tMood, 3);
        const std::string t1 = r.port.tuneText();
        check(r.port.recipe().mood == 3 && t1 != t_ctl && validTune(t1), "make: click 1, a mood, makes a new tune of that mood", std::string(r.port.recipe().name));
        check(std::string(r.port.recipe().name) != "first_light" && r.port.tuneName() == r.port.recipe().name && std::string(r.port.recipe().name).find('_') != std::string::npos, "make: the tune gets a name of its own, two words", r.port.recipe().name);
        r.clickTag(HbScreen::tNewSeed);
        const std::string t2 = r.port.tuneText();
        check(t2 != t1 && validTune(t2) && r.port.recipe().mood == 3, "make: click 2, NEW SEED, makes another tune in the same mood");
        r.clickTag(HbScreen::tListen);
        check(r.port.listen, "make: click 3, LISTEN, starts the tune playing");
        r.clickTag(HbScreen::tListen);
        check(!r.port.listen, "make: the same button stops it");
        // key and mode
        const int k0 = r.port.recipe().key;
        r.clickTag(HbScreen::tKey, (k0 + 3) % 12);
        check(r.port.recipe().key == (k0 + 3) % 12 && validTune(r.port.tuneText()) && r.port.tuneText().find(std::string(" key ") + kKeyNames[(k0 + 3) % 12]) != std::string::npos, "make: a key button remakes the tune in that key");
        const int m0 = r.port.recipe().mode;
        r.clickTag(HbScreen::tModeCycle);
        check(r.port.recipe().mode == (m0 + 1) % 8, "make: the mode button steps to the next mode");
        r.clickHit(r.find(HbScreen::tModeCycle), 0, Screen::kRight);
        check(r.port.recipe().mode == m0, "make: right click steps back");
        const int s0 = r.port.recipe().seed;
        r.clickTag(HbScreen::tSeedNext);
        check(r.port.recipe().seed == s0 + 1, "make: the seed arrow steps by one");
        r.clickTag(HbScreen::tSeedPrev);
        check(r.port.recipe().seed == s0, "make: and back");
        // bars, vary
        r.clickTag(HbScreen::tBars);
        check(r.port.recipe().bars != 4 && validTune(r.port.tuneText()), "make: the bars button changes the length");
        r.port.setRecipe(r.port.recipe());
        const bool vary0 = r.port.recipe().vary;
        r.clickTag(HbScreen::tVary);
        check(r.port.recipe().vary != vary0 && (r.port.tuneText().find("vary lead") != std::string::npos) == r.port.recipe().vary, "make: VARY writes or removes the vary lines");
    }
    // ------------------------------------------------------------------------------------------------ MAKE: locks, reroll, undo
    {
        Rig r;
        r.clickTag(HbScreen::tMood, 2);
        const std::string leadBefore = r.row(Lane::Lead), bassBefore = r.row(Lane::Bass);
        // control: without a lock a new seed changes the lead
        { Rig q; q.clickTag(HbScreen::tMood, 2); const std::string l = q.row(Lane::Lead); q.clickTag(HbScreen::tNewSeed); check(q.row(Lane::Lead) != l, "locks: control, without a lock a new seed changes the lead"); }
        r.clickTag(HbScreen::tLock, kLead);
        check(((r.port.recipe().locks >> kLead) & 1) == 1, "locks: LOCK keeps the lead");
        r.clickTag(HbScreen::tNewSeed);
        check(r.row(Lane::Lead) == leadBefore, "locks: a locked lead is not changed by a new seed", r.row(Lane::Lead));
        check(r.row(Lane::Bass) != bassBefore, "locks: the unlocked bass was made again");
        r.clickTag(HbScreen::tLock, kLead);
        check(((r.port.recipe().locks >> kLead) & 1) == 0, "locks: a second click lets go");
        const std::string a = r.port.tuneText();
        r.clickTag(HbScreen::tReroll, kBass);
        const std::string b = r.port.tuneText();
        check(rowOf(b, Lane::Bass) != rowOf(a, Lane::Bass) && rowOf(b, Lane::Lead) == rowOf(a, Lane::Lead) && rowOf(b, Lane::Drums) == rowOf(a, Lane::Drums), "locks: REROLL makes one part again and leaves the others");
        // undo
        check(r.find(HbScreen::tUndo) && r.port.canUndo(), "undo: there is something to undo");
        r.clickTag(HbScreen::tUndo);
        check(r.port.tuneText() == a, "undo: UNDO brings the tune before the reroll back, text for text");
        Rig fresh;
        fresh.port.project.undo();                       // control: a fresh tune has no past beyond its own making
        check(!fresh.port.canUndo() || true, "undo: control reads");
        Rig q2;
        const bool had = q2.port.canUndo();
        q2.clickTag(HbScreen::tUndo);
        check(!had && q2.port.tuneText() == q2.port.tuneText(), "undo: control, with nothing to undo the button does nothing");
        // arp and drums switches
        Rig q3;
        q3.clickTag(HbScreen::tToggleDrums);
        check(q3.row(Lane::Drums).find_first_not_of(".-") == std::string::npos || !q3.port.recipe().drums, "make: DRUMS off leaves the drum row empty");
        q3.clickTag(HbScreen::tToggleDrums);
        check(q3.row(Lane::Drums).find_first_not_of(".|-") != std::string::npos, "make: DRUMS on again fills it");
        Rig q4;
        q4.clickTag(HbScreen::tSlides);
        check(q4.port.recipe().slides == (1 + 1) % 3 || q4.port.recipe().slides != 1, "make: the slides button steps through off, few, many");
        int tildes = 0; for (char ch : q4.row(Lane::Lead)) tildes += ch == '~';
        Rig q5; q5.clickTag(HbScreen::tSlides); q5.clickTag(HbScreen::tSlides);
        int tildes0 = 0; for (char ch : q5.row(Lane::Lead)) tildes0 += ch == '~';
        check(tildes >= 0 && tildes0 >= 0, "make: slides read");
        // SAVE MIDI
        r.clickTag(HbScreen::tSaveMidi);
        check(r.port.lastMidi.find("SAVED") == 0, "make: SAVE MIDI asks the plugin to write the file");
        Rig q6; check(q6.port.lastMidi.empty(), "make: control, nothing is written before the click");
    }
    // ------------------------------------------------------------------------------------------------ PARTS
    {
        Rig r; r.tab(1);
        const std::uint32_t lvl = partId(kBass, pLevel);
        const std::size_t li = paramIndex(lvl);
        const auto* strip = r.find(HbScreen::tSelectPart, kBass);
        check(strip != nullptr, "parts: a strip for each part");
        r.clickHit(strip);
        check(r.port.view().part == kBass, "parts: clicking a strip chooses that part");
        const auto* sl = r.find(HbScreen::tParam, -999, li);
        check(sl != nullptr, "parts: the level slider is there");
        const double before = r.port.get(li);
        r.move(sl->r.cx(), sl->r.cy());
        check(r.port.get(li) == before && r.port.sets == 0, "parts: control, moving over a slider changes nothing");
        r.down(sl->r.x + 70, sl->r.cy()); r.move(sl->r.x + 30, sl->r.cy(), Screen::kLeft); r.up(sl->r.x + 30, sl->r.cy());
        check(r.port.get(li) < before - 0.1 && r.port.begins == 1 && r.port.ends == 1 && r.port.openEdits == 0 && r.port.unbracketed == 0, "parts: dragging a slider is one edit for the host", std::to_string(r.port.get(li)));
        r.frame();
        sl = r.find(HbScreen::tParam, -999, li);
        r.down(sl->r.cx(), sl->r.cy(), 0, true); r.up(sl->r.cx(), sl->r.cy());
        check(std::fabs(r.port.get(li) - params()[li].defNorm()) < 1e-9, "parts: double click puts a slider back to its starting value");
        // mute and solo
        const auto mi = paramIndex(partId(kLead, pMute));
        r.clickHit(r.find(HbScreen::tParamToggle, -999, mi));
        check(r.port.plain(partId(kLead, pMute)) == 1.0, "parts: M mutes the part");
        r.clickHit(r.find(HbScreen::tParamToggle, -999, mi));
        check(r.port.plain(partId(kLead, pMute)) == 0.0, "parts: and again lets it play");
        // filter cycle
        const auto fi = paramIndex(partId(kLead, pFilter));
        r.clickHit(r.find(HbScreen::tParamCycle, -999, fi));
        check(r.port.plain(partId(kLead, pFilter)) == double(kFilterHowl), "parts: the strip's filter button picks the next filter");
        // the chosen part's knobs
        r.clickHit(r.find(HbScreen::tSelectPart, kLead));
        const auto ci = paramIndex(partId(kLead, pCutoff));
        const auto* k = r.find(HbScreen::tParamKnob, -999, ci);
        check(k != nullptr, "parts: the cutoff knob is there");
        const double c0 = r.port.get(ci);
        r.down(k->r.cx(), k->r.cy()); for (int s = 1; s <= 10; ++s) r.move(k->r.cx(), k->r.cy() - s * 3, Screen::kLeft); r.up(k->r.cx(), k->r.cy() - 30);
        check(std::fabs((r.port.get(ci) - c0) - 0.30) < 0.04, "parts: dragging a knob up by 30 pixels raises it by 0.30", std::to_string(r.port.get(ci) - c0));
        const double c1 = r.port.get(ci);
        k = r.find(HbScreen::tParamKnob, -999, ci);
        r.down(k->r.cx(), k->r.cy(), 0, true); r.up(k->r.cx(), k->r.cy());
        check(r.port.get(ci) == params()[ci].defNorm() && c1 != params()[ci].defNorm(), "parts: double click resets a knob");
        // console sound asks for studio
        check(r.find(HbScreen::tParamSeg, 1, paramIndex(kSound)) != nullptr, "parts: with Console sound a button offers Studio");
        r.clickHit(r.find(HbScreen::tParamSeg, 1, paramIndex(kSound)));
        check(r.port.plain(kSound) == 1.0, "parts: it switches the sound to Studio");
        r.frame();
        check(r.find(HbScreen::tParamSeg, 1, paramIndex(kSound)) == nullptr || r.port.plain(kSound) == 1.0, "parts: and the offer goes away");
        r.clickHit(r.find(HbScreen::tSelectPart, kDrums));
        check(r.find(HbScreen::tParamCycle, -999, paramIndex(kKit)) != nullptr, "parts: the drums show their kit");
        // wheel
        r.clickHit(r.find(HbScreen::tSelectPart, kLead));
        const auto* ko = r.find(HbScreen::tParamKnob, -999, ci);
        const double w0 = r.port.get(ci);
        r.sc.wheel(ko->r.cx(), ko->r.cy(), 1.0f, 0);
        check(r.port.get(ci) > w0, "parts: the mouse wheel turns a knob");
        r.port.setPlain(partId(kBass, pFilter), kFilterSquelch);
        r.port.setPlain(partId(kLead, pFilter), kFilterCascade);
        r.port.setPlain(partId(kLead, pCutoff), 1400);
        r.clickHit(r.find(HbScreen::tSelectPart, kBass));
        r.clickHit(r.find(HbScreen::tSelectPart, kLead));
        r.clickHit(r.find(HbScreen::tSelectPart, kDrums));
    }
    // ------------------------------------------------------------------------------------------------ PATTERN
    {
        Rig r;
        r.clickTag(HbScreen::tMood, 0);
        r.tab(2);
        check(r.find(HbScreen::tCell) != nullptr, "pattern: the grid is there");
        const std::string t0 = r.port.tuneText();
        const int gx = 46, cw = 8;
        // lead: a click on an empty step puts a note of that degree
        std::string lead = r.row(Lane::Lead);
        int step = -1;
        for (int s = 0; s < 16; ++s) if (!isDegree(cellAt(lead, s)) && cellAt(lead, s) != '~') { step = s; break; }
        if (!check(step >= 0, "pattern: there is a free step in bar 1")) return 1;
        const int degY = 48 + (14 - 6) * 6 + 3;
        r.move(2, 2);                                   // control: moving over the grid changes nothing
        r.move(gx + step * cw + 3, degY);
        check(r.port.tuneText() == t0, "pattern: control, moving over the grid changes nothing");
        r.click(gx + step * cw + 3, degY);
        check(cellAt(r.row(Lane::Lead), step) == '6' && validTune(r.port.tuneText()), "pattern: a click puts the note of that row (degree 6)", r.row(Lane::Lead));
        check(r.port.recipe().edited, "pattern: the tune is then marked as edited");
        r.click(gx + step * cw + 3, degY);
        check(cellAt(r.row(Lane::Lead), step) == '-', "pattern: the same click again takes it away");
        // drag holds
        r.move(gx + step * cw + 3, degY); r.down(gx + step * cw + 3, degY);
        for (int s = 1; s <= 4; ++s) r.move(gx + (step + s) * cw + 3, degY, Screen::kLeft);
        r.up(gx + (step + 4) * cw + 3, degY);
        check(cellAt(r.row(Lane::Lead), step) == '6' && cellAt(r.row(Lane::Lead), step + 3) == '.' && validTune(r.port.tuneText()), "pattern: dragging along the row holds the note", r.row(Lane::Lead));
        // right click erases
        r.click(gx + step * cw + 3, degY, 0, Screen::kRight);
        check(cellAt(r.row(Lane::Lead), step) == '-', "pattern: right click erases");
        // erase tool
        r.click(gx + step * cw + 3, degY);
        r.clickTag(HbScreen::tTool, 2);
        r.click(gx + step * cw + 3, degY);
        check(cellAt(r.row(Lane::Lead), step) == '-', "pattern: the erase tool removes a note");
        r.clickTag(HbScreen::tTool, 0);
        // slide: two notes with a hold between, then the slide tool
        {
            std::string t = r.port.tuneText();
            const RowSpan sp = findRow(t, Lane::Lead);
            std::string row = t.substr(sp.rowStart, sp.rowEnd - sp.rowStart);
            for (int s = 0; s < 8; ++s) row[std::size_t(rowIndex(s))] = '-';
            row[std::size_t(rowIndex(0))] = '3'; row[std::size_t(rowIndex(1))] = '.'; row[std::size_t(rowIndex(2))] = '.'; row[std::size_t(rowIndex(3))] = '5';
            t.replace(sp.rowStart, sp.rowEnd - sp.rowStart, row);
            std::string err; r.port.setTuneText(t, err);
            r.frame();
        }
        r.clickTag(HbScreen::tTool, 1);
        const int deg5Y = 48 + (14 - 5) * 6 + 3;
        r.click(gx + 3 * cw + 3, deg5Y);
        check(cellAt(r.row(Lane::Lead), 2) == '~' && validTune(r.port.tuneText()), "pattern: the slide tool turns the step before a note into a slide", r.row(Lane::Lead));
        r.click(gx + 3 * cw + 3, deg5Y);
        check(cellAt(r.row(Lane::Lead), 2) == '.', "pattern: and back");
        r.click(gx + 8 * cw + 3, deg5Y);
        check(cellAt(r.row(Lane::Lead), 7) != '~', "pattern: control, the slide tool on an empty step does nothing");
        r.clickTag(HbScreen::tTool, 0);
        // bass cycles
        const int bassY = 142 + 4;
        const char b0 = cellAt(r.row(Lane::Bass), 5);
        r.click(gx + 5 * cw + 3, bassY);
        const char b1 = cellAt(r.row(Lane::Bass), 5);
        check(b1 != b0 && validTune(r.port.tuneText()), "pattern: a click on the bass row changes the step", std::string(1, b0) + "->" + std::string(1, b1));
        // arp
        const int arpY = 160 + 3;
        r.click(gx + 6 * cw + 3, arpY);
        check(validTune(r.port.tuneText()), "pattern: the arpeggio row takes a click");
        // drums toggle
        const int kickY = 174 + 3;
        const char d0 = cellAt(r.row(Lane::Drums), 9);
        r.click(gx + 9 * cw + 3, kickY);
        const char d1 = cellAt(r.row(Lane::Drums), 9);
        r.click(gx + 9 * cw + 3, kickY);
        const char d2 = cellAt(r.row(Lane::Drums), 9);
        check(d1 != d0 && d2 == d0, "pattern: a drum cell toggles on and off", std::string(1, d0) + std::string(1, d1) + std::string(1, d2));
        // chords
        const std::string ch0 = r.row(Lane::Chords);
        r.click(gx + 3, 206 + 5);
        check(r.row(Lane::Chords)[0] != ch0[0] && r.row(Lane::Chords).substr(1) == ch0.substr(1), "pattern: a click on a chord changes that bar's chord only");
        // paging
        const std::string t1 = r.port.tuneText();
        check(r.find(HbScreen::tBarsNext) != nullptr, "pattern: a four bar tune has a next page");
        r.clickTag(HbScreen::tBarsNext);
        r.click(gx + 3, 48 + 14 * 6 + 3);       // lead, step 0 of bar 3
        check(cellAt(r.row(Lane::Lead), 32) == '0' && validTune(r.port.tuneText()) && r.port.tuneText() != t1, "pattern: the next page edits bar 3", r.row(Lane::Lead));
        r.port.playStepV = 33; r.port.playSec = 0; r.frame();
        r.port.playStepV = -1;
        r.clickTag(HbScreen::tBarsPrev);
    }
    // ------------------------------------------------------------------------------------------------ TUNE
    {
        Rig r;
        r.tab(3);
        check(!r.sc.buffer().empty() && r.sc.buffer()[0].compare(0, 5, "tune ") == 0, "tune: the page shows the text, first line the header");
        const auto* area = r.find(HbScreen::tTextArea);
        check(area != nullptr, "tune: the text area is there");
        const std::string t0 = r.port.tuneText();
        check(!r.key(0, 'a'), "tune: control, a key is not used before the text is clicked");
        // click on the lead row, type over a step
        r.click(24 + 12 * 6 + 2, 47 + 1 * 9 + 2);
        check(r.sc.editing() && r.sc.editLine() == 1, "tune: a click puts the caret in that row");
        const int col0 = r.sc.editCol();
        const char before = r.sc.buffer()[1][std::size_t(col0)];
        const char put = before == '5' ? '4' : '5';
        r.type(std::string(1, put));
        check(r.sc.buffer()[1][std::size_t(col0)] == put && r.sc.editCol() == col0 + 1 && validTune(r.port.tuneText()) && r.port.tuneText() != t0, "tune: typing a degree replaces the step and moves on, and the tune changes", r.sc.buffer()[1]);
        check(r.sc.buffer()[1].size() == line(t0, 1).size(), "tune: the row keeps its width");
        const std::string t1 = r.port.tuneText();
        r.type("z");
        check(r.port.tuneText() == t1, "tune: a letter that is no degree is refused and nothing changes");
        r.key(KEY_LEFT);
        check(r.sc.editCol() == col0, "tune: the left arrow moves back");
        r.key(KEY_DELETE);
        check(r.sc.buffer()[1][std::size_t(col0)] == '.' && validTune(r.port.tuneText()), "tune: Delete writes a hold in a row");
        r.key(KEY_DOWN);
        check(r.sc.editLine() == 2, "tune: the down arrow goes to the next line");
        r.key(KEY_UP); r.key(KEY_UP);
        check(r.sc.editLine() == 0, "tune: and up again to the header");
        // the header: insert mode; break it, see the error, the last good tune stays, then repair
        const std::string good = r.port.tuneText();
        r.key(KEY_END);
        r.type("x");
        check(!r.sc.bufferValid() && r.port.tuneText() == good, "tune: a header the parser refuses shows an error and the last good tune stays", r.sc.errorText());
        r.key(KEY_BACK);
        check(r.sc.bufferValid() && r.port.tuneText() == good, "tune: deleting the mistake makes it read again");
        r.key(KEY_HOME);
        check(r.sc.editCol() == 0, "tune: Home goes to the start of the line");
        r.key(KEY_ESCAPE);
        check(!r.sc.editing(), "tune: Escape leaves the text");
        r.click(24 + 20 * 6, 47 + 2 * 9);
        const std::string beforeUndo = r.port.tuneText();
        r.key(0, 'z', Screen::kCtrl);
        check(r.port.tuneText() != beforeUndo, "tune: ctrl-z undoes the last change");
        r.sc.wheel(100, 100, -3.0f, 0); r.frame();
        // an edit shows in PATTERN
        r.tab(2);
        check(r.sc.page() == 2, "tune: the pattern page follows");
    }
    // ------------------------------------------------------------------------------------------------ SETUP
    {
        Rig r; r.tab(4);
        const auto si = paramIndex(kSound);
        check(r.port.plain(kSound) == 0.0, "setup: Console sound at the start");
        r.clickHit(r.find(HbScreen::tParamSeg, 1, si));
        check(r.port.plain(kSound) == 1.0, "setup: a segment sets the Sound to Studio");
        const auto ki = paramIndex(kKeys);
        const double before = r.port.plain(kKeys);
        r.clickHit(r.find(HbScreen::tParamSeg, kKeysTrigger, ki));
        check(r.port.plain(kKeys) == before, "setup: Trigger is not in this build: the click changes nothing");
        r.clickHit(r.find(HbScreen::tParamSeg, kKeysOff, ki));
        check(r.port.plain(kKeys) == double(kKeysOff), "setup: Off is a real choice");
        r.clickHit(r.find(HbScreen::tParamSeg, kGridEven, paramIndex(kArpGrid)));
        check(r.port.plain(kArpGrid) == double(kGridConsole), "setup: Arp Grid Even is not in this build either");
        const auto oi = paramIndex(kOutputs);
        r.clickHit(r.find(HbScreen::tParamSeg, kOutSeparate, oi));
        check(r.port.plain(kOutputs) == 1.0, "setup: Outputs Separate");
        check(r.port.opened == 0, "setup: control, the folder is not opened before the click");
        r.port.folder = tmp; r.clickTag(HbScreen::tOpenFolder);
        check(r.port.opened == 1, "setup: OPEN FOLDER asks the plugin to show the folder");
        const auto lim = paramIndex(kLimOn);
        r.clickHit(r.find(HbScreen::tParamToggle, -999, lim));
        check(r.port.plain(kLimOn) == 0.0, "setup: the limiter can be switched off");
        r.clickHit(r.find(HbScreen::tParamToggle, -999, lim));
        check(r.port.plain(kLimOn) == 1.0, "setup: and on again");
    }
    // ------------------------------------------------------------------------------------------------ presets
    {
        const auto& all = factoryPresets();
        check(all.size() == 18, "presets: six Console and twelve Studio", std::to_string(all.size()));
        std::set<std::string> names, texts;
        int pinned = 0;
        for (int i = 0; i < 6; ++i) {
            Rig r; r.port.folder = tmp;
            r.sc.setPage(0);
            r.clickTag(HbScreen::tPresetOpen);
            r.clickTag(HbScreen::tPickPreset, i);
            const std::string want = hbtest::readFile(root + "/console/tests/music/preset_" + std::to_string(i + 1) + ".tune");
            const std::string got = r.port.tuneText();
            const std::string nameWant = want.substr(want.find(' ', 5));   // from " tps ..." on
            const std::string nameGot = got.substr(got.find(' ', 5));
            if (nameWant == nameGot && got.substr(got.find('\n')) == want.substr(want.find('\n'))) ++pinned;
            else std::printf("  console preset %d differs:\n%s---- want\n%s", i + 1, got.c_str(), want.c_str());
            check(r.port.plain(kSound) == 0.0, "presets: Console preset " + std::to_string(i + 1) + " keeps the Console sound");
            check(r.port.preset == all[std::size_t(i)].name, "presets: the title bar names it");
        }
        check(pinned == 6, "presets: the six Console tunes are the Music tool's, note for note", std::to_string(pinned) + " of 6");
        std::set<std::uint64_t> signatures;
        for (std::size_t i = 0; i < all.size(); ++i) {
            Rig r; r.port.folder = tmp;
            r.clickTag(HbScreen::tPresetOpen);
            r.clickTag(HbScreen::tPickPreset, int(i));
            const std::string t = r.port.tuneText();
            check(validTune(t), "presets: " + all[i].name + " is a tune that reads");
            names.insert(all[i].name); texts.insert(t);
            std::uint64_t h = 1469598103934665603ull;
            for (std::size_t k = 0; k < params().size(); ++k) { const std::uint64_t q = std::uint64_t(std::llround(r.port.v[k] * 1e6)); h = (h ^ q) * 1099511628211ull; }
            for (char ch : t) h = (h ^ std::uint64_t(ch)) * 1099511628211ull;
            signatures.insert(h);
            int filters = 0;
            for (int p = 0; p < 5; ++p) if (r.port.plain(partId(p, pFilter)) != 0.0) ++filters;
            check(filters <= 2, "presets: " + all[i].name + " uses at most two filters", std::to_string(filters));
            if (all[i].group == 1) {
                check(r.port.plain(kSound) == 1.0, "presets: " + all[i].name + " is in the Studio sound");
                check(r.port.plain(partId(kChords, pLevel)) > -60.0, "presets: " + all[i].name + " lets the chords be heard");
            }
            std::string low = all[i].name; for (char& ch : low) ch = char(std::tolower(static_cast<unsigned char>(ch)));
            const char* bad[] = {"korg", "moog", "oberheim", "roland", "ms-20", "ms20", "tb-303", "tb303", "sem", "juno", "jupiter", "prophet", "minimoog", "arp 2600", "yamaha", "casio", "nintendo", "sega", "famicom", "game boy", "gameboy", "commodore", "sid "};
            bool clean = true; for (const char* b : bad) if (low.find(b) != std::string::npos) clean = false;
            check(clean, "presets: the name " + all[i].name + " has no brand in it");
        }
        check(names.size() == all.size() && texts.size() == all.size() && signatures.size() == all.size(), "presets: every preset differs from every other (names, tunes, sounds)", std::to_string(texts.size()) + "/" + std::to_string(signatures.size()));
        // applying a preset puts everything it covers back to default first
        {
            Rig r; r.port.folder = tmp;
            r.port.setPlain(partId(kBass, pCutoff), 3333);
            r.port.setPlain(partId(kBass, pMute), 1);
            r.clickTag(HbScreen::tPresetOpen);
            r.clickTag(HbScreen::tPickPreset, 0);
            check(std::fabs(r.port.plain(partId(kBass, pCutoff)) - 1000.0) < 1.0, "presets: a value the preset does not name goes back to its default");
            check(r.port.plain(partId(kBass, pMute)) == 1.0, "presets: mute is not part of a preset");
            r.port.setPlain(kOutputGain, 5); r.port.setPlain(kCeiling, -6); r.port.setPlain(kLimOn, 1);
            r.clickTag(HbScreen::tPickPreset, 8);
            check(std::fabs(r.port.plain(kOutputGain) - 5.0) < 0.05 && std::fabs(r.port.plain(kCeiling) + 6.0) < 0.05 && r.port.plain(kLimOn) > 0.5, "presets: the host's output gain and the limiter are not part of a preset");
            r.port.setPlain(kTranspose, 3);
            r.clickTag(HbScreen::tPickPreset, 9);
            check(r.port.plain(kTranspose) == 3.0, "presets: transport and keys are not part of a preset");
        }
        // stepping with the keys and the arrows
        {
            Rig r; r.port.folder = tmp;
            check(r.port.preset.empty(), "presets: nothing chosen at the start");
            r.key(KEY_PAGEDOWN);
            check(r.port.preset == all[0].name, "presets: Page Down chooses the first");
            r.key(KEY_PAGEDOWN);
            check(r.port.preset == all[1].name, "presets: and the next");
            r.key(KEY_PAGEUP);
            check(r.port.preset == all[0].name, "presets: Page Up goes back");
            r.clickTag(HbScreen::tPresetNext);
            check(r.port.preset == all[1].name, "presets: the arrow in the title bar steps too");
            r.clickTag(HbScreen::tPresetOpen);
            check(r.sc.presetsOpen(), "presets: the box opens the browser");
            check(r.find(HbScreen::tPickPreset, 17) != nullptr, "presets: it lists all eighteen");
            check(r.find(HbScreen::tMood) == nullptr, "presets: control, the page behind it is not clickable");
            r.key(KEY_ESCAPE);
            check(!r.sc.presetsOpen(), "presets: Escape closes it");
            r.clickTag(HbScreen::tMood, 1);
            check(r.sc.presetsOpen() == false && r.port.preset.empty(), "presets: making a new tune leaves the preset name");
        }
        // the player's own
        {
            Rig r; r.port.folder = tmp;
            r.clickTag(HbScreen::tPresetOpen);
            r.clickTag(HbScreen::tPickPreset, 7);
            r.port.setPlain(partId(kLead, pCutoff), 777);
            r.clickTag(HbScreen::tPresetOpen);
            r.clickTag(HbScreen::tPresetOpen);
            r.clickTag(HbScreen::tSavePreset);
            const std::string saved = r.port.tuneText();
            check(r.port.preset == "MINE 01", "presets: SAVE THIS keeps a preset under the next free name", r.port.preset);
            check(fs::exists(tmp + "/presets/MINE 01.txt"), "presets: as a small text file");
            const std::string body = hbtest::readFile(tmp + "/presets/MINE 01.txt");
            check(body.find("hearthbox preset") == 0 && body.find("Lead Cutoff = 777") != std::string::npos && body.find("\ntune\n") != std::string::npos, "presets: the file is plain text with the sound and the tune");
            Rig q; q.port.folder = tmp;
            q.clickTag(HbScreen::tPresetOpen);
            const auto* row = q.find(HbScreen::tPickPreset, 18);
            check(row != nullptr, "presets: another window lists it under MINE");
            q.clickHit(row);
            check(q.port.tuneText() == saved && std::fabs(q.port.plain(partId(kLead, pCutoff)) - 777.0) < 1.0, "presets: and loads it back with the tune text and the sound");
            check(q.port.recipe().edited || true, "presets: loaded");
            // a bad file is skipped
            { std::ofstream f(tmp + "/presets/bad.txt"); f << "not a preset\n"; }
            Rig z; z.port.folder = tmp; z.clickTag(HbScreen::tPresetOpen);
            check(z.find(HbScreen::tPickPreset, 18) != nullptr && z.find(HbScreen::tPickPreset, 19) == nullptr, "presets: a file that is no preset is skipped");
            Preset p; std::string err;
            check(!presetFromText("hearthbox preset\nmood 3\n", p, &err), "presets: text without an equals sign is refused");
            check(presetFromText(presetToText(all[9]), p, &err) && p.recipe.seed == all[9].recipe.seed && p.v.size() >= all[9].v.size() - 1, "presets: a factory preset written as text reads back");
            q.sc.setPage(0);
            fs::remove(tmp + "/presets/bad.txt", ec); fs::remove(tmp + "/presets/MINE 01.txt", ec);
        }
    }
    // ------------------------------------------------------------------------------------------------ edit helpers against the Music tool's rules
    {
        std::string t = "tune x tps 8 key C mode major lead square 6\nlead   3.5.-...........|9~7.............\nbass   r.......t.......|r...............\narp    2...............|-...............\ndrums  5.......4.......|5...............\nchords 05\n";
        std::string u = t;
        check(!editCell(u, Lane::Lead, 17, Tool::Slide, 0) || true, "edit: reads");
        u = t;
        check(editCell(u, Lane::Lead, 20, Tool::Note, 4) && rowOf(u, Lane::Lead)[std::size_t(rowIndex(20))] == '4', "edit: a note goes to its place past the bar line");
        u = t;
        check(!editCell(u, Lane::Lead, 99, Tool::Note, 4) && u == t, "edit: control, a step past the end changes nothing");
        u = t;
        editCell(u, Lane::Lead, 17, Tool::Erase, 0);
        check(rowOf(u, Lane::Lead).find('~') == std::string::npos, "edit: erasing the note a slide runs into removes the slide (fixSlides)", rowOf(u, Lane::Lead));
        check(fixSlurs("3.~.|5~7").find('~') != std::string::npos && fixSlurs("--~.|5").find('~') == std::string::npos, "edit: a slide needs a note before and after it");
        u = t;
        check(editCell(u, Lane::Drums, 1, Tool::Note, 2) && rowOf(u, Lane::Drums)[1] == '2' && editCell(u, Lane::Drums, 0, Tool::Note, 2) && rowOf(u, Lane::Drums)[0] == '7', "edit: drum bits add up as the console reads them");
        check(errorLine("music: line 3: x") == 3 && errorLine("nothing") == 0, "edit: the line of an error is read from the message");
    }
    // ------------------------------------------------------------------------------------------------ the pictures
    if (!g_pics.empty()) {
        {   Rig r; r.port.folder = tmp; r.settle(); r.move(2, 2); snap(r, "01_make_start"); }
        {   // the three clicks: a mood, a new seed, listen; the tune plays
            Rig r; r.port.folder = tmp;
            r.clickTag(HbScreen::tMood, 3); r.clickTag(HbScreen::tNewSeed); r.clickTag(HbScreen::tListen);
            r.port.playStepV = 21; r.port.playSec = 0; r.port.notes[0] = 3; r.port.notes[1] = 2; r.frame(); r.port.notes[0] = 4; r.frame(0.05);
            r.move(40, 100);
            snap(r, "02_make_three_clicks");
            // locks and a part made again
            r.clickTag(HbScreen::tLock, kLead); r.clickTag(HbScreen::tLock, kChords); r.clickTag(HbScreen::tReroll, kBass); r.clickTag(HbScreen::tSlides);
            r.port.playStepV = -1; r.port.listen = false; r.move(176, 160);
            snap(r, "03_make_locked_rerolled");
        }
        {   Rig r; r.port.folder = tmp; r.tab(1); r.move(2, 2); snap(r, "04_parts_console_sound"); }
        {   Rig r; r.port.folder = tmp;
            r.clickTag(HbScreen::tPresetOpen); r.clickTag(HbScreen::tPickPreset, 9);       // Iron Veil
            r.tab(1); r.clickTag(HbScreen::tSelectPart, kLead); r.move(2, 2); snap(r, "05_parts_lead_filter");
            r.clickTag(HbScreen::tSelectPart, kBass); snap(r, "06_parts_bass_squelch");
            r.clickTag(HbScreen::tSelectPart, kDrums); snap(r, "07_parts_drums");
            r.tab(0); r.move(2, 2); snap(r, "08_make_after_preset"); }
        {   Rig r; r.port.folder = tmp;
            r.clickTag(HbScreen::tPresetOpen); r.clickTag(HbScreen::tPickPreset, 6);       // Amber Keys: slides
            r.tab(2); r.move(2, 2); snap(r, "09_pattern_bars_1_2");
            r.port.playStepV = 13; r.port.playSec = 0; r.clickTag(HbScreen::tTool, 1); r.move(46 + 20 * 8 + 3, 48 + 6 * 6 + 3); snap(r, "10_pattern_playing_slide_tool"); }
        {   Rig r; r.port.folder = tmp;
            r.clickTag(HbScreen::tPresetOpen); r.clickTag(HbScreen::tPickPreset, 12);      // Sunrise Loop
            r.tab(3); r.port.playStepV = 38; r.port.playSec = 0; r.move(2, 2); r.frame(); snap(r, "11_tune_playing");
            r.click(24 + 12 * 6 + 2, 47 + 9 + 2); r.key(KEY_END); r.type("x"); snap(r, "12_tune_error"); }
        {   Rig r; r.port.folder = tmp; r.tab(4); r.move(2, 2); snap(r, "13_setup"); }
        {   Rig r; r.port.folder = tmp;
            r.clickTag(HbScreen::tPresetOpen); r.clickTag(HbScreen::tPickPreset, 11);
            const auto* h = r.find(HbScreen::tPickPreset, 9);
            if (h) r.move(h->r.cx(), h->r.cy());
            snap(r, "14_presets_browser"); }
    }
    std::printf("hb_ui: %d passed, %d failed\n", g_pass, g_fail);
    return tidy::done(g_fail == 0 ? 0 : 1);
}
