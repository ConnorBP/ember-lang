// record_file_test: the record file of a games folder (.market_meta.json) in every damaged shape, read by the one reader of the console (console/core/json_small.hpp): the program's start
// (the scan of the games folder, console_catalog.cpp) comes to an end and finds the games, and the scan and the installer (console/native/market_client.hpp) say the same about the file.
// A good file is cut off at every byte, gets zero bytes, random bytes and brackets at every place. Control: the walk from before, a copy with a count of its steps, takes no step at a zero
// byte inside a record; the count sees it, and sees nothing at the good file.
// Prints "record_file_test: PASS" on success. (A reader that does not end is ended by the time limit of the test program.)
#include "market_client.hpp"
#include "pocket_settings.hpp"
#include "save_format.hpp"
#include "console_catalog.hpp"
#include "ember_console.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>
#include <unistd.h>

using namespace ember::linux_market;
namespace con = ember::console;
namespace fs = std::filesystem;

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_fail; std::printf("FAIL %s\n", what.c_str()); } }

static const std::string kGood =
    "{\n \"offi\": { \"version\": \"1.2.0\", \"version_code\": 120, \"official\": true, \"list\": [1, -2.5e3, null, {}] },\n"
    " \"comm\": { \"version\": \"1.2.0\", \"version_code\": 7, \"official\": false, \"note\": \"a \\\"quoted\\\" \\u0041 text\" }\n}\n";

// ---- the walk from before, with a count of its steps (the control)
namespace before {
long steps = 0, most = 0;
bool stuck = false;
void ws(const std::string& j, size_t& p) { while (p < j.size() && (j[p] == ' ' || j[p] == '\t' || j[p] == '\n' || j[p] == '\r')) ++p; }
bool skip_string(const std::string& j, size_t& p) {
    if (p >= j.size() || j[p] != '"') return false;
    for (++p; p < j.size(); ++p) {
        if (j[p] == '\\') { ++p; continue; }
        if (j[p] == '"') { ++p; return true; }
    }
    return false;
}
bool skip_value(const std::string& j, size_t& p) {
    ws(j, p);
    if (p >= j.size()) return false;
    int depth = 0;
    do {
        if (++steps > most) { stuck = true; return false; }
        ws(j, p);
        if (p >= j.size()) return false;
        const char c = j[p];
        if (c == '"') { if (!skip_string(j, p)) return false; }
        else if (c == '{' || c == '[') { if (++depth > 32) return false; ++p; }
        else if (c == '}' || c == ']') { if (depth == 0) return false; --depth; ++p; }
        else if (c == ',' || c == ':') ++p;
        else { while (p < j.size() && !std::strchr(" \t\r\n,:{}[]\"", j[p])) ++p; }
    } while (depth > 0);
    return true;
}
// looks for a record that is not there, so every member is walked over; true when the walk came to its end
bool ends(const std::string& j) {
    steps = 0; most = long(j.size()) * 2 + 16; stuck = false;
    size_t p = 0;
    ws(j, p);
    if (p >= j.size() || j[p] != '{') return true;
    ++p;
    for (;;) {
        if (++steps > most) return false;
        ws(j, p);
        if (p >= j.size() || j[p] == '}') return true;
        if (j[p] == ',') { ++p; continue; }
        if (!skip_string(j, p)) return true;
        ws(j, p);
        if (p >= j.size() || j[p] != ':') return true;
        ++p;
        if (!skip_value(j, p)) return !stuck;
    }
}
}  // namespace before

static std::string g_dir;
static void put(const std::string& name, const std::string& text) { std::ofstream f(g_dir + "/" + name, std::ios::binary | std::ios::trunc); f.write(text.data(), std::streamsize(text.size())); }

// The program's start with this record file: the folder is scanned, both games are found, and what it says of them is what the installer's reader says.
static bool start_with(const std::string& meta, int* official, int* code) {
    put(".market_meta.json", meta);
    ec_set_scripts_dir(nullptr);
    if (ec_set_scripts_dir(g_dir.c_str()) != 1) return false;
    JsonVal root;
    const bool whole = JsonParser(meta).parse(root) && root.type == JsonVal::Obj;
    bool same = true;
    for (const char* name : {"offi", "comm"}) {
        const con::CatalogEntry* e = nullptr;
        for (int i = 0; i < con::catalog_count(); ++i) { const con::CatalogEntry* c = con::catalog_at(i); if (c && c->name == name) e = c; }
        if (!e) return false;
        const JsonVal* r = whole ? root.get(name) : nullptr;
        same = same && e->market_record == (r && r->type == JsonVal::Obj) && e->market_official == is_market_cart_official(g_dir, name);
        if (!std::strcmp(name, "offi")) { *official = e->market_official; *code = e->version_code; }
    }
    return same;
}

int main() {
    char t[] = "/tmp/record_file_test.XXXXXX";
    const char* d = mkdtemp(t);
    if (!d) { std::printf("FAIL mkdtemp\n"); return 2; }
    g_dir = d;
    for (const char* n : {"offi.ember", "comm.ember"}) put(n, "@on_tick\nfn tick() { cls(1); }\n");
    int official = 0, code = 0;
    check(start_with(kGood, &official, &code) && official == 1 && code == 120, "the good file: official, version code 120");

    const std::string zeros = std::string("{\"a_game\": {\"version_code\": 3, ") + std::string(2, '\0');
    check(start_with(zeros, &official, &code) && official == 0 && code == 1, "zero bytes inside a record: the program starts, and the file holds no records");
    check(before::ends(kGood), "control: the walk from before comes to the end of the good file");
    check(!before::ends(zeros), "control: the walk from before stands still at the zero bytes");

    // every place of the good file: cut there; one and three zero bytes, a bracket or a quote put in the place of what stands there; then random damage
    int bad = 0, still = 0, n = 0;
    std::mt19937 rng(20270101);
    auto one = [&](const std::string& s) { ++n; if (!start_with(s, &official, &code)) { ++bad; if (bad < 4) std::printf("FAIL at damage %d\n", n); } if (!before::ends(s)) ++still; };
    for (size_t i = 0; i < kGood.size(); ++i) {
        one(kGood.substr(0, i));
        for (const std::string& x : {std::string(1, '\0'), std::string(3, '\0'), std::string("{"), std::string("["), std::string("\""), std::string("}")}) { std::string s = kGood; s.replace(i, std::min(x.size(), s.size() - i), x); one(s); }
        std::string s = kGood.substr(0, i) + std::string(40, '\0');   // the right length and nothing but zeros behind a point: what a power cut leaves
        one(s);
    }
    for (int k = 0; k < 2000; ++k) { std::string s = kGood; for (int c = 0; c < 4; ++c) s[rng() % s.size()] = char(rng() & 255); one(s); }
    std::printf("%d damaged files: %d of them not read alike; the walk from before stands still at %d\n", n, bad, still);
    check(bad == 0, "every damaged file: the start comes to its end, both games are there, and the scan and the installer agree");
    check(still > 100, "control: the walk from before stands still at many of them");
    std::string deep = "{\"offi\": ";
    for (int k = 0; k < 100000; ++k) deep += '[';
    check(start_with(deep, &official, &code), "a hundred thousand open brackets end the reading, not the program");
    check(start_with("{\"offi\": {\"version_code\": 4294967416, \"official\": true}}", &official, &code) && code == 1, "a version code beyond every version code is none");

    // the file beside a file (side_file.hpp): a link that lies there under its name is taken away, never written through, by all three that write this way
    {
        const std::string other = g_dir + "/other.txt";
        auto text_of = [](const std::string& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); };
        const uint8_t now[] = {'n', 'o', 'w'};
        struct Way { const char* name; const char* side; std::function<bool(const std::string&)> write; };
        const Way ways[] = {{"a save", ".tmp", [&](const std::string& p) { return ember::linux_save::atomic_write_file(p, now, 3); }},
                            {"a record file", ".tmp", [&](const std::string& p) { return atomic_write_bytes(p, now, 3); }},
                            {"the settings", ".new", [&](const std::string& p) { return ember::pocket::write_settings_text(p, "now"); }}};
        for (const Way& w : ways) {
            put("other.txt", "not ours"); put("dest", "before");
            const std::string dest = g_dir + "/dest", side = dest + w.side;
            check(::symlink(other.c_str(), side.c_str()) == 0, "a link is laid");
            check(w.write(dest) && text_of(dest) == "now" && text_of(other) == "not ours", std::string(w.name) + ": written, and what the link named is as it was");
            put(std::string("dest") + w.side, "left over from a write that was cut off");
            check(w.write(dest) && text_of(dest) == "now" && !fs::exists(side), std::string(w.name) + ": a side file left over from before is in nobody's way");
        }
        put("other.txt", "not ours");
        check(::symlink(other.c_str(), (g_dir + "/dest.tmp").c_str()) == 0, "a link is laid");
        put("dest.tmp", "now");
        check(text_of(other) == "now", "control: a plain write to that name goes through the link");
        std::error_code e2;
        for (const char* f : {"other.txt", "dest", "dest.tmp"}) fs::remove(g_dir + "/" + f, e2);
    }

    ec_set_scripts_dir(nullptr);
    std::error_code ec;
    for (const char* f : {"offi.ember", "comm.ember", ".market_meta.json"}) fs::remove(g_dir + "/" + f, ec);
    fs::remove(g_dir, ec);
    std::printf("record_file_test: %s (%d checks, %d failed)\n", g_fail ? "FAIL" : "PASS", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
