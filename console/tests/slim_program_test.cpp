// slim_program_test.cpp [REPO] - a game's text without the spaces its lines begin with (web/console/cart_bundle.js, slim) is the same program.
//
//   * Every bundled game as it is delivered, and with its spaces back (console/native/cart_lines.hpp, unslim): the same start and messages, the
//     same lowered program with every place moved to where it is in the indented text, the same machine code for x86-64 and AArch64 at levels 0 and
//     2, the same 120 ticks.
//   * The indented text is the one the author wrote: each file of console/carts/<id>/, line by line (a game that leaves its comments out has the
//     rest of each line). where() names the file, the line and the column for a place in the delivered text.
//   * Controls: the fingerprint without the moved places differs; a text that lost spaces inside a string is another program; a changed
//     last line gives another text.
#include "cart_lines.hpp"
#include "ember_console.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace dbg = ember::console::debug;
namespace lines = ember::pocket::lines;

static int g_fail = 0, g_pass = 0;
static bool check(bool c, const std::string& m) {
    if (c) { ++g_pass; return true; }
    ++g_fail;
    std::fprintf(stderr, "FAIL: %s\n", m.c_str());
    return false;
}
static std::string diag() { return std::string(ec_diag_ptr(), size_t(ec_diag_len())); }
static std::string head(const std::string& s) { return s.substr(0, 200); }

struct Seen { int rc = 0; std::string diag, ir, code, run; };
static Seen look(const std::string& src, const std::vector<uint8_t>* shift) {
    Seen s;
    ec_set_backend(0);
    ec_set_seed(7);
    std::memset(ec_saves(), 0, size_t(ec_save_count()) * 4);
    char* buf = ec_src_buffer(int(src.size()));
    if (!buf) { s.rc = -99; return s; }
    std::memcpy(buf, src.data(), src.size());
    s.rc = ec_load(int(src.size()), 1);
    s.diag = lines::in_files(src, diag());
    if (s.rc < 0) return s;
    s.ir = dbg::lowered_digest(shift);
    for (int arch : {1, 2})
        for (const char* level : {"0", "2"}) s.code += dbg::jit_emit_digest(arch, level);
    int64_t units = 0, sounds = 0;
    uint64_t h = 14695981039346656037ULL;
    int rc = 0;
    for (int t = 0; t < 120 && rc == 0; ++t) {
        rc = ec_tick(t % 50 < 6 ? 16 : 0);
        units += ec_stat(0);
        sounds += ec_audio_count();
        if (t % 20 != 19) continue;
        const uint8_t* fb = reinterpret_cast<const uint8_t*>(ec_framebuffer());
        for (int i = 0; i < ec_width() * ec_height(); ++i) { h ^= fb[i]; h *= 1099511628211ULL; }
    }
    s.run = "rc " + std::to_string(rc) + " units " + std::to_string(units) + " sounds " + std::to_string(sounds) + " pictures " + std::to_string(h);
    return s;
}

static bool read_file(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream o;
    o << f.rdbuf();
    out = o.str();
    return true;
}
static std::vector<std::string> split(const std::string& t) {
    std::vector<std::string> out;
    for (const auto& l : lines::detail::split_lines(t.data(), t.size())) out.push_back(t.substr(l.first, l.second));
    return out;
}

// The lines of the joined text against the author's files; where() is asked for every `step`-th line.
static size_t against_files(const std::string& repo, const std::string& id, const std::string& slim, const std::string& full) {
    std::map<std::string, std::vector<std::string>> files;
    auto file = [&](const std::string& name) -> std::vector<std::string>& {
        auto it = files.find(name);
        if (it == files.end()) {
            std::string t;
            check(read_file(repo + "/console/carts/" + id + "/" + name, t), id + ": no file " + name);
            it = files.emplace(name, split(t)).first;
        }
        return it->second;
    };
    const bool bare = full.find("// @cart.bundle: bare") != std::string::npos;
    const std::vector<std::string> ls = split(full), thin = split(slim);
    const size_t step = ls.size() > 400 ? ls.size() / 200 : 1;
    size_t asked = 0;
    for (size_t i = 0; i < ls.size(); i += step) {
        const lines::Place p = lines::where(slim, int(i) + 1, 1);
        ++asked;
        const std::vector<std::string>& f = file(p.file);
        if (!check(p.line >= 1 && size_t(p.line) <= f.size(), id + " line " + std::to_string(i + 1) + ": " + p.file + ":" + std::to_string(p.line))) return asked;
        const std::string& want = f[size_t(p.line) - 1];
        if (ls[i].compare(0, 7, "// --- ") == 0) { check(want.find("import") != std::string::npos, id + ": " + p.file + ":" + std::to_string(p.line) + " is no import line"); continue; }
        check(bare ? want.compare(0, ls[i].size(), ls[i]) == 0 : want == ls[i], id + ": " + p.file + ":" + std::to_string(p.line) + " is '" + head(want) + "', the indented text has '" + head(ls[i]) + "'");
        if (!thin[i].empty()) check(want.compare(size_t(p.col) - 1, thin[i].size(), thin[i]) == 0, id + ": " + p.file + ":" + std::to_string(p.line) + " column " + std::to_string(p.col));
    }
    return asked;
}

int main(int argc, char** argv) {
    const std::string repo = argc > 1 ? argv[1] : ".";
    size_t games = 0, asked = 0, before = 0, after = 0;
    for (int i = 0; i < ec_cart_count(); ++i) {
        const std::string id(ec_cart_name_ptr(i), size_t(ec_cart_name_len(i))), slim(ec_cart_src_ptr(i), size_t(ec_cart_src_len(i)));
        if (slim.find("// --- begin import: ") == std::string::npos) continue;   // a game of one file is delivered as it is
        if (!check(lines::is_slim(slim), id + " is not slim")) continue;
        std::vector<uint8_t> shift;
        const std::string full = lines::unslim(slim, &shift);
        check(full.size() > slim.size() && !lines::is_slim(full) && lines::unslim(full) == full, id + ": indented");
        asked += against_files(repo, id, slim, full);
        const Seen a = look(slim, &shift), b = look(full, nullptr);
        check(a.rc == 0 && b.rc == 0, id + ": rc " + std::to_string(a.rc) + ", " + std::to_string(b.rc) + ": " + head(a.diag));
        check(a.diag == b.diag, id + ": messages: " + head(a.diag) + " | " + head(b.diag));
        check(!a.ir.empty() && a.ir == b.ir, id + ": lowered program: " + a.ir + " | " + b.ir);
        check(a.code.find("error") == std::string::npos && a.code == b.code, id + ": machine code: " + head(a.code) + " | " + head(b.code));
        check(a.run == b.run, id + ": run: " + a.run + " | " + b.run);
        if (games == 0) {
            look(slim, nullptr);
            check(dbg::lowered_digest() != b.ir, "control: the places of the delivered text were not seen to differ");
            check(dbg::lowered_digest(&shift) == b.ir, "the places moved back");
        }
        ++games;
        before += full.size();
        after += slim.size();
    }
    check(games >= 28, "only " + std::to_string(games) + " games");

    // a text with every kind of line; what is inside a string is not touched
    const std::string game =
        "@on_tick\nfn tick() {\n    let q: i64 = '\"';\n    trace(r\"\"\"\n      a\n  b\n\"\"\");\n    /* c\n      d */ if (q > 1 ||\n        q < 0) {\n\t  trace(\"x\\\n   y\");\n    }\n}\n";
    const std::string thin =
        "@on_tick\nfn tick() {\nlet q: i64 = '\"';\ntrace(r\"\"\"\n      a\n  b\n\"\"\");\n/* c\n      d */ if (q > 1 ||\nq < 0) {\n\t  trace(\"x\\\n   y\");\n}\n}\n";
    // the last line as the page writes it for this text (slim_bundle_test.cjs has the same one)
    const std::string tail = "// --- indentation left out (1:a158d6a4:5ie) ---\n";
    std::vector<uint8_t> shift;
    const std::string back = lines::unslim(thin + tail, &shift);
    check(back == game, "the indented text is:\n" + back);
    const Seen a = look(thin + tail, &shift), b = look(game, nullptr);
    check(a.rc == 0 && a.rc == b.rc && a.ir == b.ir && a.code == b.code && a.run == b.run, "the small game: " + a.ir + " | " + b.ir);
    std::string blunt = game;
    blunt.replace(blunt.find("\n  b\n"), 5, "\nb\n");
    check(look(blunt, nullptr).ir != b.ir || look(blunt, nullptr).code != b.code, "control: a string that lost its spaces is the same program");
    std::string bent = thin + tail;
    bent.replace(bent.find("let q"), 5, "let  q");
    check(lines::is_slim(bent) && lines::unslim(bent) != game, "control: a changed text");

    // places: the import line, a line of the part, one behind it, the end of the text
    const std::string parts = "// a\n// --- begin import: b.ember ---\nfn f() {\nx();\n}\n// --- end import: b.ember ---\nfn g() {\n// --- import skipped (already included): b.ember ---\n}\n";
    struct { int line, col; const char* file; int want; } cases[] = {{1, 2, "main.ember", 1}, {2, 1, "main.ember", 2}, {3, 4, "b.ember", 1}, {5, 1, "b.ember", 3}, {6, 1, "main.ember", 2}, {7, 1, "main.ember", 3}, {8, 1, "main.ember", 4}, {9, 1, "main.ember", 5}, {10, 1, "main.ember", 6}, {99, 1, "main.ember", 6}};
    for (const auto& c : cases) {
        const lines::Place p = lines::where(parts, c.line, c.col);
        check(p.file == c.file && p.line == c.want && p.col == c.col, "line " + std::to_string(c.line) + ": " + p.file + ":" + std::to_string(p.line));
    }
    const lines::Place one = lines::where("fn a() {\n}\n", 2, 1);
    check(one.file.empty() && one.line == 2 && one.col == 1, "a game of one file keeps its own numbers");
    check(lines::in_files(parts, "sema\t4\t1\tno x\nwarn\t0\t0\tall\n") == "sema\tb.ember:2\t1\tno x\nwarn\t0\t0\tall\n", "messages: " + lines::in_files(parts, "sema\t4\t1\tno x\nwarn\t0\t0\tall\n"));

    // what the handheld says of a slim game with a mistake in one of its files
    const std::string slip = "// --- begin import: belt.ember ---\n// belts\nfn belt() {\nif (true) {\nlet z: i64 = nope;\n}\n}\n// --- end import: belt.ember ---\n@on_tick\nfn tick() {\nbelt();\n}\n"
                             "// --- indentation left out (1:00000000:) ---\n";
    const Seen told = look(slip, nullptr);
    check(told.rc == -1 && told.diag.rfind("sema\tbelt.ember:4\t22\t", 0) == 0, "a mistake in a part: " + head(told.diag));
    check(diag().rfind("sema\t5\t14\t", 0) == 0, "control: the core itself names the place in the text it was given: " + head(diag()));

    std::printf("slim_program_test: %zu games, %zu -> %zu bytes, %zu places, %d checks, %d failed: %s\n", games, before, after, asked, g_pass + g_fail, g_fail, g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
