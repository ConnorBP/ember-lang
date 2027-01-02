// save_start_test: the saves of a game on the handheld's program, from start to start, with the program's own functions (load_cart_into_core, save_cart_saves, the store of the big saves).
//   1. blob_load in @entry gives the stored save, as load does: a game that counts its starts with both counts 1, 2, 3 with both. Control: @entry run before the saves are handed over
//      (ec_load without the hold, the order from before) finds none.
//   2. a blob_save in @entry is stored; a game whose @entry stops is not loaded, and nothing it did reaches the saves of the game before it or its own
//   3. a game that was mended while it ran (hot swap) after its @entry had stopped starts with its saves
//   4. two places: the game's folder cannot be written for some starts, then it can again. Hundreds of evenings in any order, some of them ended in the middle of the saving: what the
//      player finds is always what was saved last, in the small save, the big save and the regions, also after a world was erased. Control: with only the place that is written now read, as before, saves are forgotten.
//   5. another game of the same name in another folder never gets these saves
// Prints "save_start_test: PASS" on success.
#include "blob_store.hpp"
#include "pocket_host.hpp"
#include "pocket_paths.hpp"
#include "ember_console.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <vector>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace ls = ember::linux_save;
namespace fs = std::filesystem;
using namespace ember::pocket;

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_fail; std::printf("FAIL %s\n", what.c_str()); } }

static std::string g_root;
static void spit(const std::string& p, const std::string& t) { std::ofstream f(p, std::ios::binary | std::ios::trunc); f << t; }
static std::string dir(const char* n) { const std::string p = g_root + "/" + n; ::mkdir(p.c_str(), 0755); return p; }
static void clear(const std::string& d) {   // the plain files of one folder, by name
    std::error_code ec; std::vector<fs::path> v;
    for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) if (fs::is_regular_file(fs::symlink_status(it->path(), ec))) v.push_back(it->path());
    for (const fs::path& f : v) { std::error_code e2; fs::remove(f, e2); }
}
static CartSource disk_game(const std::string& path) {
    CartSource c;
    std::ifstream f(path, std::ios::binary);
    c.src.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    c.id = fs::path(path).stem().string();
    c.script_path = path;
    c.from_direct_file = true;
    return c;
}
static const char* const kCount =
    "global G: u8[64]; global n: i64 = 0; global b: i64 = 0;\n"
    "@entry fn boot() { n = load(0); if (blob_load(G[..], 0) > 0) { b = G[0] as i64; } }\n"
    "@on_tick fn tick() { cls(1); if (frame() == 5) { n = n + 1; save(0, n); G[0] = (b + 1) as u8; blob_save(G[..], 64 << 4); } }\n";
static ls::SaveTarget target(const CartSource& c, const std::string& saves) { return posix_default_paths(saves).make_save_target(c.id, c.script_path, false, false); }
static ls::BlobHost& host() { return ls::blob_host(); }
static void play(const CartSource& c, const std::string& saves, int ticks) {
    for (int i = 0; i < ticks; ++i) { ec_tick(0); host().poll(); }
    host().leave([] { ec_tick(0); });
    save_cart_saves(saves, c);
}
static int blob0(const fs::path& base, int slot = 0) { const ls::BlobRead r = ls::blob_read_best(base, slot); return r.state == 2 && !r.data.empty() ? int(r.data[0]) : -1; }

// ---- 4: the evenings. The two places are made by the target (prefer_sibling), so the test also runs for a user who may write everywhere; the real folder rights are tried once after it
struct Evening { int small = 0, big = 0; std::map<std::pair<int64_t, int64_t>, int> reg; };   // the state of a game: a small number, a big save, the regions of its world by place
static ls::SaveTarget target_of(const std::string& game, const std::string& saves, bool writable) {
    ls::SaveTarget t; t.cart_id = fs::path(game).stem().string(); t.script_path = game; t.saves_dir = saves; t.prefer_sibling = writable; return t;
}
static std::vector<uint8_t> bytes_of(int v) { return std::vector<uint8_t>{uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), 1}; }
static int value_of(const std::vector<uint8_t>& d) { return d.size() == 4 ? int(d[0]) | int(d[1]) << 8 | int(d[2]) << 16 : -1; }
// The stores as the program uses them, without the console: what bind and the two threads do for a slot and a region
static const int64_t kWorld = 77;
// What a start finds. both: with both places, as the program reads them; else only the place that is written now (the program from before)
static ls::SavePlaces places_of(const ls::SaveTarget& t, bool both) { ls::SavePlaces p = ls::save_places(t); if (!both) p.other.clear(); return p; }
static Evening read_all(const ls::SaveTarget& t, bool both, uint32_t* counter) {
    Evening e;
    int32_t s[64] = {0};
    const ls::SavePlaces p = places_of(t, both);
    if (both) ls::load_save_slots(t, s, 64); else ls::read_epsav_file(p.base, s, 64);
    e.small = s[0];
    const ls::BlobRead b = ls::blob_read_places(p, 0);
    e.big = b.state == 2 ? value_of(b.data) : 0;
    *counter = b.counter;
    ls::region_settle_erased(p);
    for (int64_t x = 0; x < 3; ++x) { const ls::RegionRead r = ls::region_read_places(p, kWorld, x, 0); if (r.state == 2) e.reg[{x, 0}] = value_of(r.data); }
    std::vector<int64_t> worlds;
    ls::region_list_places(p, &worlds);
    if (worlds.size() != (e.reg.empty() ? 0u : 1u)) e.big = -7;   // the list of the worlds says the same
    return e;
}

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    // thousands of saves, each waited for until it is on the disk: in memory where there is a place for it
    char t[] = "/dev/shm/save_start_test.XXXXXX", t2[] = "/tmp/save_start_test.XXXXXX";
    const char* d0 = mkdtemp(t);
    if (!d0) d0 = mkdtemp(t2);
    if (!d0) { std::printf("FAIL mkdtemp\n"); return 2; }
    g_root = d0;
    host().min_gap_ms = 0;
    const std::string games = dir("games"), saves = dir("saves"), games2 = dir("games2");
    // ---- 4 and 5 with the program's own functions, the real rights of a folder, and a program that is killed while it saves. First of all, while this program has no thread of a store yet:
    // the programs that are split off from it would have none of their own then
    if (::geteuid() != 0) {
        const std::string game = games2 + "/count.ember";
        spit(game, kCount);
        int lo[2] = {0, 0}, hi[2] = {0, 0}, bad = 0, killed = 0, starts = 0;   // what the next start may find in the small and in the big save
        std::mt19937 rng(11);
        for (int n = 0; n < 60; ++n) {
            ::chmod(games2.c_str(), rng() % 2 ? 0755 : 0555);
            int pfd[2];
            if (pipe(pfd) != 0) return 2;
            const int at = rng() % 3 == 0 ? int(rng() % 12) : -1;   // the program is killed after this tick (the save is made in tick 5, and written beside the ticks)
            std::fflush(stdout);
            const pid_t pid = fork();
            if (pid == 0) {
                if (!std::freopen("/dev/null", "w", stderr)) _exit(8);
                CartSource c = disk_game(game);
                if (!load_cart_into_core(c, saves, true, nullptr)) _exit(9);
                const int v[2] = {int(ec_saves()[0]), ec_blob_len(0) > 0 ? int(ec_blob_data(0)[0]) : 0};
                if (::write(pfd[1], v, sizeof v) != ssize_t(sizeof v)) _exit(7);
                for (int i = 0; i < 12; ++i) { ec_tick(0); host().poll(); if (ec_saves_dirty()) save_cart_saves(saves, c); if (i == at) raise(SIGKILL); }
                host().leave([] { ec_tick(0); });
                save_cart_saves(saves, c);
                _exit(0);
            }
            close(pfd[1]);
            int v[2] = {-1, -1};
            size_t got = 0;
            for (ssize_t k; got < sizeof v && (k = ::read(pfd[0], reinterpret_cast<char*>(v) + got, sizeof v - got)) > 0;) got += size_t(k);
            close(pfd[0]);
            int st = 0; waitpid(pid, &st, 0);
            ++starts;
            const bool dead = WIFSIGNALED(st);
            if (dead) ++killed; else if (WEXITSTATUS(st) != 0) ++bad;
            for (int k = 0; k < 2; ++k) {
                if (v[k] < lo[k] || v[k] > hi[k]) { ++bad; std::printf("evening %d: found %d in the %s save, %d to %d were possible\n", n, v[k], k ? "big" : "small", lo[k], hi[k]); }
                lo[k] = dead ? v[k] : v[k] + 1; hi[k] = v[k] + 1;
            }
        }
        ::chmod(games2.c_str(), 0755);
        check(bad == 0 && killed > 5, "the program itself, " + std::to_string(starts) + " starts in a folder that is now and then read-only, killed " + std::to_string(killed) + " times: both counts go on (" + std::to_string(bad) + " wrong)");
        // ---- 5
        const std::string other = dir("other");
        spit(other + "/count.ember", kCount);
        int32_t s[64] = {0};
        const ls::SaveTarget tg = target(disk_game(other + "/count.ember"), saves);
        ls::load_save_slots(tg, s, 64);
        check(s[0] == 0 && ls::other_save_base(tg).empty(), "a game of the same name in another folder does not get these saves");
        clear(other); ::rmdir(other.c_str());
    } else std::printf("(the rights of a folder do not bind this user: the part with real rights was left out)\n");
    // ---- 1
    {
        spit(games + "/count.ember", kCount);
        for (int start = 1; start <= 3; ++start) {
            CartSource c = disk_game(games + "/count.ember");
            check(load_cart_into_core(c, saves, true, nullptr), "start " + std::to_string(start) + ": the game loads");
            play(c, saves, 10);
            int32_t s[64] = {0};
            ls::read_epsav_file(games + "/count.epsav", s, 64);
            check(s[0] == start && blob0(games + "/count.epsav") == start, "start " + std::to_string(start) + ": both counts are " + std::to_string(start) + " (" + std::to_string(s[0]) + ", " + std::to_string(blob0(games + "/count.epsav")) + ")");
        }
        // control: the order from before
        CartSource c = disk_game(games + "/count.ember");
        char* b = ec_src_buffer(int(c.src.size()));
        std::memcpy(b, c.src.data(), c.src.size());
        ec_hold_start(0);
        check(ec_load(int(c.src.size()), 1) == 0, "control: the game loads");
        host().bind(target(c, saves), true);
        play(c, saves, 10);
        check(blob0(games + "/count.epsav") == 1, "control: with @entry run before the saves are handed over the count begins again at 1");
        host().unbind();
    }
    // ---- 2
    {
        spit(games + "/first.ember", "global G: u8[8];\n@entry fn boot() { G[0] = 9; blob_save(G[..], 2 + (8 << 4)); }\n@on_tick fn tick() { cls(1); }\n");
        CartSource c = disk_game(games + "/first.ember");
        check(load_cart_into_core(c, saves, true, nullptr), "a game that saves in @entry loads");
        play(c, saves, 3);
        check(blob0(games + "/first.epsav", 2) == 9, "what it saved in @entry is stored");
        spit(games + "/stops.ember", "global G: u8[8]; global z: i64 = 0;\n@entry fn boot() { G[0] = 5; save(0, 5); blob_save(G[..], 2 + (8 << 4)); z = 1 / z; }\n@on_tick fn tick() { cls(1); }\n");
        CartSource s = disk_game(games + "/stops.ember");
        check(!load_cart_into_core(s, saves, true, nullptr), "a game whose @entry stops is not loaded");
        host().poll(); host().wait_idle(8000);
        check(blob0(games + "/stops.epsav", 2) == -1 && blob0(games + "/first.epsav", 2) == 9, "nothing it did reaches a file, its own or that of the game before");
    }
    {   // a length that was forgotten: the slot is emptied, as it is asked, and the log says it, once
        spit(games + "/zero.ember", "global G: u8[8];\n@on_tick fn tick() { cls(1); G[0] = 3; blob_save(G[..], 2); }\n");
        CartSource c = disk_game(games + "/zero.ember");
        check(load_cart_into_core(c, saves, true, nullptr), "the game that forgets the length loads");
        ec_log_clear();
        for (int i = 0; i < 5; ++i) { ec_tick(0); host().poll(); }
        const std::string log(ec_log_ptr(), size_t(ec_log_len()));
        const size_t at = log.find("the length is 0, so slot 2 is empty now");
        check(at != std::string::npos && log.find("the length is 0", at + 1) == std::string::npos, "a save of length 0 with bytes at hand is told in the log, once (" + log + ")");
        ec_log_clear();
        CartSource f = disk_game(games + "/first.ember");
        check(load_cart_into_core(f, saves, true, nullptr), "the other game loads again");
        for (int i = 0; i < 5; ++i) ec_tick(0);
        check(std::string(ec_log_ptr(), size_t(ec_log_len())).find("the length is 0") == std::string::npos, "control: a save with its length says nothing");
        host().unbind();
    }
    // ---- 3
    {
        spit(games + "/mend.ember", kCount);
        CartSource c = disk_game(games + "/mend.ember");
        load_cart_into_core(c, saves, true, nullptr);
        play(c, saves, 10);                                                                // 1 is stored
        const std::string stops = std::string("global z: i64 = 0; fn bad() { z = 1 / z; }\n") + kCount;
        std::string text = stops; text.replace(text.find("{ n = load(0);"), 1, "{ bad();");
        spit(games + "/mend.ember", text);
        std::string diag;
        check(hot_swap_cart(c, diag, saves, true) == -2, "the swapped text stops in its @entry");
        spit(games + "/mend.ember", std::string(kCount) + "// mended\n");
        check(hot_swap_cart(c, diag, saves, false) == 0, "the mended text starts afresh");
        play(c, saves, 10);
        check(blob0(games + "/mend.epsav") == 2, "and it goes on from its stored save (" + std::to_string(blob0(games + "/mend.epsav")) + ")");
        host().unbind();
    }
    // ---- 4
    for (int control = 0; control < 2; ++control) {
        const std::string g = dir(control ? "g4c" : "g4"), s = dir(control ? "s4c" : "s4"), game = g + "/land.ember";
        spit(game, "@on_tick fn tick() { cls(1); }\n");
        std::mt19937 rng(7);
        Evening now;
        int v = 0, forgotten = 0, early = 0, changes = 0;
        bool writable = true;
        for (int n = 0; n < 600; ++n) {
            if (rng() % 3 == 0) { writable = !writable; ++changes; }
            const ls::SaveTarget tg = target_of(game, s, writable);
            uint32_t counter = 0;
            const Evening got = read_all(tg, !control, &counter);
            if (got.small != now.small || got.big != now.big || got.reg != now.reg) ++forgotten;
            // the evening: each part may change, one after the other; the program may end before any of these steps
            const ls::SavePlaces p = places_of(tg, !control);
            const bool note = !control && p.other_fixed;
            std::vector<std::function<void()>> steps;
            if (rng() % 2) { const int64_t x = rng() % 3; const int nv = ++v; steps.push_back([&, x, nv] { ls::region_write_places(p, kWorld, x, 0, bytes_of(nv), ls::region_default_writer); if (note) ls::note_saves_folder(tg); now.reg[{x, 0}] = nv; }); }
            if (rng() % 2) { const int nv = ++v; steps.push_back([&, nv] { ls::blob_write(p.base, 0, counter + 1, bytes_of(nv), nullptr); if (note) ls::note_saves_folder(tg); now.big = nv; }); }
            if (rng() % 2) { const int nv = ++v; steps.push_back([&, nv] { int32_t a[64] = {0}; a[0] = nv; ls::save_save_slots(tg, a, 64); now.small = nv; }); }
            if (rng() % 12 == 0) { steps.push_back([&] { ls::region_erase_places(p, kWorld); now.reg.clear(); }); if (note) steps.push_back([&] { ls::note_saves_folder(tg); }); }
            size_t stop = steps.size();
            if (rng() % 4 == 0) { stop = rng() % (steps.size() + 1); ++early; }
            for (size_t i = 0; i < stop; ++i) steps[i]();
        }
        if (!control) check(forgotten == 0 && changes > 100 && early > 50, "two places: 600 evenings, the folder's rights changed " + std::to_string(changes) + " times, " + std::to_string(early) + " evenings ended early: what was saved last is always found (" + std::to_string(forgotten) + " times not)");
        else check(forgotten > 50, "control: with one place read at a time saves are forgotten (" + std::to_string(forgotten) + " of 600 evenings)");
        clear(g); clear(s);
    }
    for (const char* n : {"games", "games2", "saves", "g4", "g4c", "s4", "s4c"}) { clear(g_root + "/" + n); ::rmdir((g_root + "/" + n).c_str()); }
    ::rmdir(g_root.c_str());
    std::printf("save_start_test: %s (%d checks, %d failed)\n", g_fail ? "FAIL" : "PASS", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
