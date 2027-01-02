// Test of tidy.h: a scratch folder with links to a folder outside must leave that folder untouched,
// and paths that are "/", empty, the home folder or not directly under the temp directory are refused.
#include "tidy.h"
#include <fstream>
#include <cstring>
#include <cstdio>

static int fails = 0;
static void check(bool c, const char* what) { if (!c) { std::printf("FAIL %s\n", what); ++fails; } }
static bool exists(const std::string& p) { struct stat st; return ::lstat(p.c_str(), &st) == 0; }
// the wrong way, for the control: follows links (stat, not lstat)
static void wrong_remove(const std::string& dir) {
    DIR* d = ::opendir(dir.c_str()); if (!d) return;
    std::vector<std::string> names;
    while (dirent* e = ::readdir(d)) { std::string n = e->d_name; if (n != "." && n != "..") names.push_back(n); }
    ::closedir(d);
    for (auto& n : names) {
        std::string p = dir + "/" + n; struct stat st;
        if (::stat(p.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) { wrong_remove(p); ::rmdir(p.c_str()); } else ::unlink(p.c_str());
    }
}
static void put(const std::string& p, const char* t) { std::ofstream(p) << t; }

int main() {
    // a folder outside the scratch folder; it is in tidy's list too, so it is cleaned up at the end (after its checks)
    const std::string outside = tidy::mk("tidy_outside");
    put(outside + "/precious.txt", "keep me");
    ::mkdir((outside + "/sub").c_str(), 0700);
    put(outside + "/sub/deep.txt", "keep me too");

    const std::string scratch = tidy::mk("tidy_scratch");
    put(scratch + "/a.txt", "a");
    ::mkdir((scratch + "/d").c_str(), 0700);
    ::mkdir((scratch + "/d/e").c_str(), 0700);
    put(scratch + "/d/e/f.txt", "f");
    ::symlink(outside.c_str(), (scratch + "/link_to_dir").c_str());
    ::symlink((outside + "/precious.txt").c_str(), (scratch + "/d/link_to_file").c_str());
    ::symlink("/nonexistent/nowhere", (scratch + "/dangling").c_str());
    ::mkdir((scratch + "/ro").c_str(), 0700); put(scratch + "/ro/x", "x"); ::chmod((scratch + "/ro").c_str(), 0500);

    check(tidy::refusal(scratch).empty(), "a scratch folder is accepted");
    check(tidy::refusal("") == "empty path", "empty path refused");
    check(!tidy::refusal("/").empty(), "/ refused");
    const char* home = std::getenv("HOME");
    if (home) check(!tidy::refusal(home).empty(), "the home folder refused");
    check(!tidy::refusal(tidy::root()).empty(), "the temp directory itself refused");
    check(!tidy::refusal(scratch + "/d").empty(), "a folder below the scratch folder refused");
    check(!tidy::refusal(scratch + "/link_to_dir").empty(), "a link refused");
    check(!tidy::refusal(scratch + "/a.txt").empty(), "a file refused");
    check(!tidy::remove("/") && !tidy::remove("") && exists("/etc"), "remove of / and empty does nothing");
    if (home) check(!tidy::remove(home) && exists(home), "remove of the home folder does nothing");

    // EMBER_KEEP_TMP keeps, a failure keeps
    ::setenv("EMBER_KEEP_TMP", "1", 1);
    std::fprintf(stderr, "(the next two lines of 'kept scratch folder' are expected)\n");
    { std::vector<std::string> saved = tidy::made(); tidy::done(0); check(exists(scratch + "/a.txt"), "EMBER_KEEP_TMP=1 keeps the folder"); tidy::made() = saved; }
    ::unsetenv("EMBER_KEEP_TMP");
    { std::vector<std::string> saved = tidy::made(); tidy::done(1); check(exists(scratch + "/a.txt"), "a failing run keeps the folder"); tidy::made() = saved; }

    // a removal of the scratch folder leaves what the links point to alone
    check(tidy::remove(scratch), "remove() of the scratch folder works");
    check(!exists(scratch), "the scratch folder is gone");
    check(exists(outside + "/precious.txt") && exists(outside + "/sub/deep.txt") && exists(outside + "/sub"), "the folder behind the links is untouched");

    // control: a remover that follows links (the wrong way) empties the folder behind a link; the same
    // fixture must show it, or the check above proves nothing
    const std::string wrong_outside = tidy::mk("tidy_wrong_outside");
    put(wrong_outside + "/precious.txt", "x");
    const std::string wrong_scratch = tidy::mk("tidy_wrong_scratch");
    ::symlink(wrong_outside.c_str(), (wrong_scratch + "/link_to_dir").c_str());
    wrong_remove(wrong_scratch);
    check(!exists(wrong_outside + "/precious.txt"), "control: a link-following remover is caught by this fixture");

    // done(0) of a passing run removes everything that is left
    const std::string all_outside = outside;
    const int rc = fails;
    tidy::done(rc);
    if (rc == 0) check(!exists(all_outside), "done(0) removes the folders it made");
    return fails ? (std::printf("FAILED\n"), 1) : (std::printf("tidy_test PASS\n"), 0);
}
