// console/tests/pocket_settings_test.cpp - the stored choices of the native program (console/native/pocket_settings.hpp): a round trip, a damaged
// file, lines it does not know, the order of power, a cut between the write and the rename, and where a lost focus pauses.
// Built with -DEMBER_SETTINGS_CONTROL_INPLACE the writer works in place and the cut check must FAIL (the control).
#include <cstdio>
#include <filesystem>
#include <string>

#include "pocket_settings.hpp"

using namespace ember::pocket;
namespace fs = std::filesystem;

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #c); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static std::string slurp(const std::string& p) { std::string t; read_settings_text(p, t); return t; }
static void put(const std::string& p, const std::string& t) { std::FILE* f = std::fopen(p.c_str(), "wb"); if (f) { std::fwrite(t.data(), 1, t.size(), f); std::fclose(f); } }

int main() {
    char tmpl[] = "/tmp/ember_settings_XXXXXX";
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec);
    std::string dir;
    {
        std::string t = (base / "ember_settings_XXXXXX").string();
        std::vector<char> b(t.begin(), t.end()); b.push_back(0);
#ifndef _WIN32
        if (!mkdtemp(b.data())) { std::printf("FAIL mkdtemp\n"); return 1; }
        dir = b.data();
#else
        dir = (base / "ember_settings_test").string(); fs::create_directories(dir);
#endif
        (void)tmpl;
    }
    const std::string path = settings_path(dir);

    // round trip
    {
        SettingsFile f;
        StoredSettings none = load_settings(path, &f);
        CHECK(!none.volume && !none.look && !none.border && !none.calm && !none.speed, "a missing file holds nothing");
        StoredSettings s;
        s.volume = 3; s.look = "glow"; s.border = "handheld"; s.calm = true; s.speed = false; s.glow = "try";
        CHECK(save_settings(path, s, f), "save");
        StoredSettings r = load_settings(path);
        CHECK(r.volume == 3 && r.look == "glow" && r.border == "handheld" && r.calm == true && r.speed == false && r.glow == "try", "round trip: %s", slurp(path).c_str());
        CHECK(!fs::exists(path + ".new"), "the second file is gone after the rename");
    }
    // unknown lines are kept, in their place, through a change
    {
        put(path, "# my notes\nvolume=5\nfuture_key=abc\nlook=crisp\nplain words\n");
        SettingsFile f;
        StoredSettings r = load_settings(path, &f);
        CHECK(r.volume == 5 && r.look == "crisp", "known lines read");
        StoredSettings s = r; s.volume = 9; s.calm = true;
        CHECK(save_settings(path, s, f), "save 2");
        const std::string t = slurp(path);
        CHECK(t == "# my notes\nvolume=9\nfuture_key=abc\nlook=crisp\nplain words\ncalm=1\n", "kept lines and places: '%s'", t.c_str());
    }
    // invalid values: that choice only has its default
    {
        put(path, "volume=11\nlook=neon\nborder=full\ncalm=2\nspeed=1\nglow=maybe\n");
        StoredSettings r = load_settings(path);
        CHECK(!r.volume && !r.look && r.border == "full" && !r.calm && r.speed == true && !r.glow, "one bad value does not spoil the others");
    }
    // a damaged file: the defaults for everything, and the next write replaces it
    {
        std::string junk = "volume=4\nlook=soft\n"; junk.push_back('\0'); junk += "\xff\xfe garbage";
        put(path, junk);
        SettingsFile f;
        StoredSettings r = load_settings(path, &f);
        CHECK(f.damaged() && !r.volume && !r.look, "a file with a byte that is not text is damaged");
        StoredSettings s; s.volume = 2;
        CHECK(save_settings(path, s, f), "save over damaged");
        CHECK(slurp(path) == "volume=2\n", "the damaged file is replaced, not mixed: '%s'", slurp(path).c_str());
        put(path, std::string(kSettingsMaxBytes + 10, 'a'));
        SettingsFile g; load_settings(path, &g);
        CHECK(g.damaged(), "a file over the limit is damaged");
    }
    // a file written on a PC: a mark before the first line and a comment in another language are text, not damage; the lines are read and kept
    {
        put(path, "\xEF\xBB\xBFvolume=4\n# Lautst\xC3\xA4rke\nlook=glow\n");
        SettingsFile f;
        StoredSettings r = load_settings(path, &f);
        CHECK(!f.damaged() && r.volume == 4 && r.look == "glow", "a PC editor's file is read (damaged=%d)", int(f.damaged()));
        StoredSettings s; s.calm = true;
        CHECK(save_settings(path, s, f), "save pc");
        CHECK(slurp(path) == "volume=4\n# Lautst\xC3\xA4rke\nlook=glow\ncalm=1\n", "the comment is kept: '%s'", slurp(path).c_str());
    }
    // order of power
    {
        using O = std::optional<int>;
        CHECK(pick<int>(O(1), O(2), O(3), 4) == 1, "command line first");
        CHECK(pick<int>(O(), O(2), O(3), 4) == 2, "environment second");
        CHECK(pick<int>(O(), O(), O(3), 4) == 3, "file third");
        CHECK(pick<int>(O(), O(), O(), 4) == 4, "default last");
    }
    // a cut between the complete write and the rename leaves the old file whole
    {
        put(path, "volume=3\nlook=soft\n");
        SettingsFile f;
        load_settings(path, &f);
        StoredSettings s; s.volume = 8; s.look = "glow";
        const bool ok = save_settings(path, s, f, [] { return true; });
        CHECK(!ok, "a cut write reports failure");
        const std::string t = slurp(path);
        StoredSettings r = load_settings(path);
        CHECK(t == "volume=3\nlook=soft\n" && r.volume == 3 && r.look == "soft", "the cut left a half or a new file: '%s'", t.c_str());
        // the leftover second file does not matter: the next start reads the first, the next write replaces the second
        SettingsFile g; load_settings(path, &g);
        CHECK(save_settings(path, s, g), "a write after a cut");
        CHECK(load_settings(path).volume == 8, "and it is read");
    }
    // volume 7 is exactly the old loudness
    CHECK(volume_gain(7) == 1.0f && volume_gain(0) == 0.0f && volume_gain(10) > 1.0f && volume_gain(99) == volume_gain(10), "gains");
    // focus: windows pause, the handhelds' own drivers do not
    CHECK(focus_pause_applies("x11") && focus_pause_applies("wayland") && focus_pause_applies("dummy") && focus_pause_applies("offscreen") && focus_pause_applies("cocoa"), "window systems pause");
    CHECK(!focus_pause_applies("KMSDRM") && !focus_pause_applies("kmsdrm") && !focus_pause_applies("mali") && !focus_pause_applies("") && !focus_pause_applies(nullptr), "no pause without a window system");

    for (const char* n : {"settings.txt", "settings.txt.new"}) fs::remove(fs::path(dir) / n, ec);
    fs::remove(dir, ec);
    if (g_fail) { std::printf("pocket_settings_test: %d failed\n", g_fail); return 1; }
    std::printf("pocket_settings_test: PASS\n");
    return 0;
}
