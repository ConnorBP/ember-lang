// region_places_test: a world that is erased while the game's own folder cannot be written (console/native/region_store.hpp). The regions beside the game stay where they are; a marker in the
// saves folder says that they count no more, and they are taken out when the folder can be written again. What must never happen: that a marker takes land that was built after it.
//   1. the erasing itself: the old land is not seen any more, what is built afterwards is, and the old files go when the folder can be written again
//   2. the program is killed at every moment of the erasing, and the evenings go on: read-only, writable, read-only, writable. The land built afterwards is always there.
//   3. a marker that could not be taken away when its work was done (it lies there again at every start): what was built since stays, also in regions that were never stored before
//   4. a game of the same name in another folder: the marker of the one does nothing to the land of the other, and nothing to the first one's own after the note was the other's
//   5. a marker in the form of before (one byte), a cut one, one without its note: nothing is hidden and nothing is erased
// Prints "region_places_test: PASS" on success.
#include "../native/region_store.hpp"

#include <cstdio>
#include <functional>
#include <signal.h>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace ember::linux_save;

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_fail; std::printf("FAIL %s\n", what.c_str()); } }

static const int64_t kWorld = 4000;
static std::string g_root;
static SaveTarget target(const char* games, bool writable) {
    SaveTarget t; t.cart_id = "land"; t.script_path = g_root + "/" + games + "/land.ember"; t.saves_dir = g_root + "/saves"; t.prefer_sibling = writable; return t;
}
static void spit(const fs::path& p, const std::string& t) { std::ofstream f(p, std::ios::binary | std::ios::trunc); f << t; }
static std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static void clear(const std::string& d) {   // the plain files of one folder, by name
    std::error_code ec; std::vector<fs::path> v;
    for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) if (fs::is_regular_file(fs::symlink_status(it->path(), ec))) v.push_back(it->path());
    for (const fs::path& f : v) { std::error_code e2; fs::remove(f, e2); }
}
static void fresh() {
    for (const char* d : {"games", "other", "saves"}) { clear(g_root + "/" + d); ::mkdir((g_root + "/" + d).c_str(), 0755); }
    for (const char* d : {"games", "other"}) spit(g_root + "/" + d + "/land.ember", "x");
}
// One evening: the places as a start finds them, then what is done, as the host does it (the note after each write while the game's folder cannot be written)
struct Evening {
    SaveTarget t; SavePlaces p;
    Evening(const char* games, bool writable) : t(target(games, writable)), p(save_places(t)) { region_settle_erased(p); }
    void build(int64_t rx, int v, int times = 1) { for (int i = 0; i < times; ++i) { region_write_places(p, kWorld, rx, 0, std::vector<uint8_t>(300, uint8_t(v)), region_default_writer); note_saves_folder(t); } }
    int land(int64_t rx) const { const RegionRead r = region_read_places(p, kWorld, rx, 0); return r.state == 2 ? int(r.data[0]) : r.state == 0 ? 0 : -r.state; }
    std::string all() const { std::string s; for (int64_t x = 0; x < 4; ++x) s += (x ? " " : "") + std::to_string(land(x)); return s; }
    bool listed() const { std::vector<int64_t> w; region_list_places(p, &w); return w == std::vector<int64_t>{kWorld}; }
    bool erase() { const bool ok = region_erase_places(p, kWorld); note_saves_folder(t); return ok; }
};
static int files_of(const char* d) { int n = 0; std::error_code ec; for (fs::directory_iterator it(g_root + "/" + d, ec), end; !ec && it != end; it.increment(ec)) { const std::string s = it->path().filename().string(); n += s.rfind("land.epr", 0) == 0 && s.find("_erased") == std::string::npos; } return n; }
static fs::path marker() { return region_erased_marker(saves_folder_base(target("games", false)), kWorld); }

enum Moment { kNever, kBeforeMarker, kCutMarker, kAfterMarker, kBeforeHostsNote };
static const char* const kMoments[] = {"not at all", "before the marker is written", "in the middle of writing the marker", "after the marker, before the regions of the saves folder go", "after the erasing, before the host writes its note"};
static void erase_and_die(Moment m) {
    std::fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        Evening e("games", false);
        region_erase_places(e.p, kWorld, [&](const fs::path& p, const uint8_t* d, size_t n) {
            if (m == kBeforeMarker) raise(SIGKILL);
            if (m == kCutMarker) { spit(p.string() + ".tmp", std::string(reinterpret_cast<const char*>(d), n / 2)); raise(SIGKILL); }
            const bool ok = region_default_writer(p, d, n);
            if (m == kAfterMarker) raise(SIGKILL);
            return ok;
        });
        if (m == kBeforeHostsNote) raise(SIGKILL);
        note_saves_folder(e.t);
        _exit(0);
    }
    int st = 0;
    waitpid(pid, &st, 0);
}

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    char t[] = "/tmp/region_places_test.XXXXXX";
    if (!mkdtemp(t)) { std::printf("FAIL mkdtemp\n"); return 2; }
    g_root = t;
    // ---- 1
    {
        fresh();
        { Evening e("games", true); e.build(0, 1, 5); e.build(1, 1); check(e.all() == "1 1 0 0", "the old land stands beside the game: " + e.all()); }
        { Evening e("games", false); check(e.all() == "1 1 0 0", "it is seen when the folder cannot be written"); check(e.erase() && e.all() == "0 0 0 0" && !e.listed(), "erased: nothing of it is seen, and the world is not in the list: " + e.all()); }
        { Evening e("games", false); check(e.all() == "0 0 0 0" && files_of("games") == 3, "nor at the next start; its files lie there still"); e.build(1, 2); check(e.all() == "0 2 0 0" && e.listed(), "the new land is: " + e.all()); }
        { Evening e("games", false); check(e.all() == "0 2 0 0", "and at the next start: " + e.all()); check(e.erase() && e.all() == "0 0 0 0", "erased a second time: " + e.all()); e.build(2, 3); }
        { Evening e("games", true); check(e.all() == "0 0 3 0" && files_of("games") == 0 && !fs::exists(marker()), "the folder can be written again: the old files are gone, the marker too, the new land is there: " + e.all()); e.build(0, 4); e.build(2, 4); }
        { Evening e("games", false); check(e.all() == "4 0 4 0", "and the numbers go on: " + e.all()); }
    }
    // ---- 2
    for (Moment m : {kNever, kBeforeMarker, kCutMarker, kAfterMarker, kBeforeHostsNote}) {
        const std::string when = std::string(" (killed ") + kMoments[m] + ")";
        fresh();
        { Evening e("games", true); e.build(0, 1, 5); e.build(1, 1); }
        erase_and_die(m);
        {
            Evening e("games", true);
            const std::string s = e.all();
            check(s == (m == kBeforeMarker || m == kCutMarker ? "1 1 0 0" : "0 0 0 0"), "the old land is there whole, or gone whole: " + s + when);
            e.build(0, 2); e.build(2, 2);
        }
        { Evening e("games", false); check(e.land(0) == 2 && e.land(2) == 2 && e.listed(), "read-only again: what was built since is seen: " + e.all() + when); e.build(3, 3); check(e.land(0) == 2 && e.land(2) == 2 && e.land(3) == 3, "also after something was stored: " + e.all() + when); }
        { Evening e("games", true); check(e.land(0) == 2 && e.land(2) == 2 && e.land(3) == 3 && e.listed(), "writable again: everything built since is there: " + e.all() + when); }
    }
    // the note cannot be written: then nothing is erased, and it is told
    {
        fresh();
        { Evening e("games", true); e.build(0, 1); }
        const fs::path note = save_note_path(saves_folder_base(target("games", false)));
        ::mkdir((note.string() + ".tmp").c_str(), 0755);
        { Evening e("games", false); check(!e.erase() && e.all() == "1 0 0 0" && !fs::exists(marker()), "without a note there is no marker: " + e.all()); }
        ::rmdir((note.string() + ".tmp").c_str());
        { Evening e("games", false); check(e.erase() && e.all() == "0 0 0 0", "control: with one there is: " + e.all()); }
    }
    // ---- 3
    {
        fresh();
        { Evening e("games", true); e.build(0, 1, 5); e.build(1, 1); }
        { Evening e("games", false); e.erase(); }
        const std::string text = slurp(marker());
        { Evening e("games", true); check(e.all() == "0 0 0 0" && files_of("games") == 0, "the old land is taken out"); spit(marker(), text); e.build(0, 2); e.build(2, 2); }
        { Evening e("games", true); check(e.all() == "2 0 2 0", "the marker still lies there, and what was built since stays: " + e.all()); spit(marker(), text); }
        { Evening e("games", false); check(e.all() == "2 0 2 0" && e.listed(), "nor does it hide it while the folder cannot be written: " + e.all()); }
        { Evening e("games", true); check(e.all() == "2 0 2 0", "nor take it at the end: " + e.all()); }
    }
    // a damaged region of the erased world would keep its place from ever being stored: it goes with the world
    {
        fresh();
        { Evening e("games", true); e.build(0, 1); e.build(1, 1); }
        spit(region_path(sibling_epsav_path(g_root + "/games/land.ember"), kWorld, 0, 0, 'a'), "damaged");
        { Evening e("games", false); check(e.all() == "-4 1 0 0", "a damaged region is told: " + e.all()); e.erase(); check(e.all() == "0 0 0 0", "and hidden with its world: " + e.all()); }
        { Evening e("games", true); e.build(0, 2); check(e.all() == "2 0 0 0", "its place can be built on again: " + e.all()); }
    }
    // ---- 4
    {
        fresh();
        { Evening e("games", true); e.build(0, 1, 5); }
        { Evening e("other", true); e.build(0, 7, 2); e.build(1, 7); }
        { Evening e("games", false); e.erase(); check(e.all() == "0 0 0 0", "the first game's world is erased"); }
        { Evening e("other", false); check(e.land(0) == 7 && e.land(1) == 7 && e.listed(), "the other game's land is seen: " + e.all()); e.build(3, 8); check(e.land(0) == 7 && e.land(1) == 7, "also after the note is its own: " + e.all()); }
        // the first game again: its marker counted while the note was its own, and never again after that
        { Evening e("games", true); check(e.land(0) == 1, "the note is the other's now: the first game's old land stays: " + e.all()); e.build(0, 2); e.build(2, 2); }
        { Evening e("games", false); check(e.land(0) == 2 && e.land(2) == 2, "what it built since is seen: " + e.all()); e.build(1, 3); check(e.land(0) == 2 && e.land(2) == 2, "also after the note is its own again: " + e.all()); }
        { Evening e("games", true); check(e.land(0) == 2 && e.land(1) == 3 && e.land(2) == 2, "and stays: " + e.all()); }
        { Evening e("other", true); check(e.land(0) == 7 && e.land(1) == 7, "and nothing of the other game's is taken: " + e.all()); }
    }
    // ---- 5
    {
        const auto tried = [&](const std::string& what, const std::function<std::string(const std::string&)>& change, bool note) {
            fresh();
            { Evening e("games", true); e.build(0, 1); e.build(1, 1); }
            { Evening e("games", false); e.erase(); }
            spit(marker(), change(slurp(marker())));
            if (!note) { std::error_code ec; fs::remove(save_note_path(saves_folder_base(target("games", false))), ec); }
            { Evening e("games", false); check(e.all() == "1 1 0 0" && e.listed(), what + ": nothing is hidden: " + e.all()); e.build(2, 2); check(e.all() == "1 1 2 0", what + ": also after something was stored: " + e.all()); }
            { Evening e("games", true); check(e.all() == "1 1 2 0" && !fs::exists(marker()), what + ": nothing is erased, and the marker is gone: " + e.all()); }
        };
        tried("a marker of one byte", [](const std::string&) { return std::string("\1"); }, true);
        tried("an empty marker", [](const std::string&) { return std::string(); }, true);
        tried("a cut marker", [](const std::string& s) { return s.substr(0, s.size() - 1); }, true);
        tried("a marker without its number", [](const std::string& s) { return s.substr(0, s.find('\n') + 1); }, true);
        tried("a marker of another game", [](const std::string& s) { return "/elsewhere" + s; }, true);
        tried("a marker with a number too large", [](const std::string& s) { return s.substr(0, s.find('\n') + 1) + "99999999999\n"; }, true);
        tried("a marker without its note", [](const std::string& s) { return s; }, false);
        fresh();
        { Evening e("games", true); e.build(0, 1); }
        { Evening e("games", false); e.erase(); spit(marker(), slurp(marker())); check(e.all() == "0 0 0 0", "control: the marker as it was written counts"); }
    }
    for (const char* d : {"games", "other", "saves"}) { clear(g_root + "/" + d); ::rmdir((g_root + "/" + d).c_str()); }
    ::rmdir(g_root.c_str());
    std::printf("region_places_test: %s (%d checks, %d failed)\n", g_fail ? "FAIL" : "PASS", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
