// Scratch folders for C++ tests that take away what they made when they pass.
//
//   #include "../../tools/test_tmp/tidy.h"
//   std::string dir = tidy::mk("my_test");      // a new folder directly under the temp directory
//   ...
//   return tidy::done(failures ? 1 : 0);        // removes the folders on 0, keeps them (path printed) otherwise
//
// With EMBER_KEEP_TMP=1 the folders are kept and printed even when the test passes. A test that
// leaves without calling done() keeps its folders and prints them. Only folders made here
// with a unique name, directly under the temp directory, are ever touched: files and links are
// unlinked by name (a link is never followed), emptied folders are taken out bottom up, the
// walk stays on the device of the folder it started in. POSIX only.
#pragma once
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <dirent.h>

namespace tidy {

inline std::vector<std::string>& made() { static std::vector<std::string> v; return v; }
inline bool& finished() { static bool f = false; return f; }

inline std::string real(const std::string& p) {
    char buf[4096];
    return ::realpath(p.c_str(), buf) ? std::string(buf) : std::string();
}

inline std::string root() {
    const char* t = std::getenv("TMPDIR");
    std::string r = real((t && *t) ? t : "/tmp");
    return r;
}

inline bool keep_requested() {
    const char* k = std::getenv("EMBER_KEEP_TMP");
    return k && *k && std::string(k) != "0";
}

// "" when `dir` may be emptied and removed, otherwise the reason it is refused.
inline std::string refusal(const std::string& dir) {
    if (dir.empty()) return "empty path";
    struct stat st;
    if (::lstat(dir.c_str(), &st) != 0) return "missing";
    if (S_ISLNK(st.st_mode)) return "a link";
    if (!S_ISDIR(st.st_mode)) return "not a folder";
    const std::string abs = real(dir);
    if (abs.empty() || abs == "/") return "the root of the file system";
    if (const char* h = std::getenv("HOME")) { if (*h && abs == real(h)) return "the home folder"; }
    const std::string r = root();
    if (r.empty()) return "no temp directory";
    if (abs == r) return "the temp directory itself";
    const size_t cut = abs.find_last_of('/');
    const std::string parent = cut == 0 ? std::string("/") : abs.substr(0, cut);
    if (parent != r) return "not directly under the temp directory (" + r + ")";
    return "";
}

// Unlinks what is inside `dir` (never following links, staying on `dev`). Returns entries left.
inline int empty_folder(const std::string& dir, dev_t dev) {
    int left = 0;
    ::chmod(dir.c_str(), 0700);
    DIR* d = ::opendir(dir.c_str());
    if (!d) return 1;
    std::vector<std::string> names;
    while (dirent* e = ::readdir(d)) {
        const std::string n = e->d_name;
        if (n != "." && n != "..") names.push_back(n);
    }
    ::closedir(d);
    for (const std::string& n : names) {
        const std::string p = dir + "/" + n;
        struct stat st;
        if (::lstat(p.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (st.st_dev != dev) { ++left; continue; }
            left += empty_folder(p, dev);
            if (::rmdir(p.c_str()) != 0) ++left;
        } else if (::unlink(p.c_str()) != 0) {
            ++left;
        }
    }
    return left;
}

// Removes the folder and what is in it. Refuses unsafe paths (returns false, says why).
inline bool remove(const std::string& dir) {
    const std::string why = refusal(dir);
    if (!why.empty()) { if (why != "missing") std::fprintf(stderr, "tidy: not removing '%s': %s\n", dir.c_str(), why.c_str()); return false; }
    struct stat st;
    ::lstat(dir.c_str(), &st);
    const int left = empty_folder(dir, st.st_dev);
    return ::rmdir(dir.c_str()) == 0 && left == 0;
}

inline void at_exit_keep() {
    if (finished()) return;
    for (const std::string& d : made()) std::fprintf(stderr, "kept scratch folder: %s\n", d.c_str());
}

// A new folder with a unique name directly under the temp directory.
inline std::string mk(const char* prefix = "test") {
    static bool hooked = false;
    if (!hooked) { hooked = true; std::atexit(at_exit_keep); }
    std::string tmpl = root() + "/" + prefix + ".XXXXXX";
    std::vector<char> b(tmpl.begin(), tmpl.end()); b.push_back('\0');
    if (!::mkdtemp(b.data())) { std::fprintf(stderr, "tidy: cannot make a scratch folder under %s\n", root().c_str()); std::exit(2); }
    made().push_back(b.data());
    return b.data();
}

// Removes the folders when rc == 0 (and EMBER_KEEP_TMP is not set); otherwise keeps them and prints the paths. Returns rc.
inline int done(int rc) {
    finished() = true;
    const bool keep = (rc != 0 && rc != 77) || keep_requested();
    for (const std::string& d : made()) {
        if (keep) std::fprintf(stderr, "kept scratch folder: %s\n", d.c_str());
        else if (!remove(d) && ::access(d.c_str(), F_OK) == 0) std::fprintf(stderr, "kept scratch folder (not fully removed): %s\n", d.c_str());
    }
    made().clear();
    return rc;
}

}  // namespace tidy
