// test_main.cpp - the runner of the native tests of the core: `ew_core_test WINDOW_DIR [name ...]`. Exit 0 when every check passed.
#include "test_util.hpp"

#include <chrono>

#include <cstring>

namespace ewt {
std::vector<Test>& tests() { static std::vector<Test> t; return t; }
int g_fails = 0, g_checks = 0;
std::string g_window_dir;
static const char* g_current = "";
void fail(const char* file, int line, const std::string& msg) {
    ++g_fails;
    const char* base = std::strrchr(file, '/');
    std::printf("FAIL %s: %s:%d: %s\n", g_current, base ? base + 1 : file, line, msg.c_str());
}
std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { fail(__FILE__, __LINE__, "cannot read " + path); return {}; }
    std::stringstream s; s << f.rdbuf(); return s.str();
}
std::vector<uint8_t> from_hex(const std::string& hx) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hx.size(); i += 2) out.push_back(uint8_t(std::stoul(hx.substr(i, 2), nullptr, 16)));
    return out;
}
std::string to_hex(const uint8_t* p, size_t n) {
    std::string s; char t[3];
    for (size_t i = 0; i < n; ++i) { std::snprintf(t, 3, "%02x", p[i]); s += t; }
    return s;
}
std::string hash_text(uint64_t v) { char t[24]; std::snprintf(t, sizeof t, "ew1:%016llx", (unsigned long long)v); return t; }
std::vector<std::string> split(const std::string& s, char c) {
    std::vector<std::string> out; std::string cur;
    for (char x : s) { if (x == c) { out.push_back(cur); cur.clear(); } else cur += x; }
    out.push_back(cur);
    return out;
}
EwInput blank() { EwInput in{}; return in; }
EwInput with_key(int k, EwInput in) { in.keys[k >> 5] |= 1u << (k & 31); return in; }
std::string step_game(const std::string& globals, const std::string& body, const std::string& extra) {
    return globals + "\n@on_step fn tick() { " + body + " }\n" + extra + "\n";
}
}  // namespace ewt

int main(int argc, char** argv) {
    using namespace ewt;
    if (argc < 2) { std::printf("usage: ew_core_test WINDOW_DIR [test ...]\n"); return 2; }
    g_window_dir = argv[1];
    if (argc >= 4 && std::strcmp(argv[2], "--bench") == 0) {      // `ew_core_test DIR --bench game.ember [steps]`: ms per step, the draw (when there is one) apart
        const std::string src = read_file(argv[3]);
        const int n = argc > 4 ? std::atoi(argv[4]) : 600;
        Game g(src, 1);
        if (g.status() != EW_RUNNING) { std::printf("does not start: %s\n", g.diag().c_str()); return 1; }
        for (int i = 0; i < 30; ++i) g.step();
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < n; ++i) g.step();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / n;
        std::printf("%s: %.4f ms per step over %d steps (status %d, hash %s)\n", argv[3], ms, n, g.status(), hash_text(g.hash()).c_str());
        return 0;
    }
    if (argc >= 4 && std::strcmp(argv[2], "--run") == 0) {    // `ew_core_test DIR --run game.ember [steps [seed]]`: a game, some steps, what came of it
        const std::string src = read_file(argv[3]);
        const int n = argc > 4 ? std::atoi(argv[4]) : 1;
        Game g(src, argc > 5 ? uint32_t(std::strtoul(argv[5], nullptr, 10)) : 1);
        int st = g.status();
        for (int i = 0; i < n && st == EW_RUNNING; ++i) st = g.step();
        std::printf("status %d steps %u units_run %llu hash %s\nresults", st, ew_steps(g.run), (unsigned long long)ew_units_run(g.run), hash_text(g.hash()).c_str());
        for (int i = 0; i < 16; ++i) std::printf(" %lld", (long long)g.result(i));
        std::printf("\n%s", g.diag().c_str());
        if (g.run) { ew_draw(g.run, 0, 640, 360); uint32_t w = 0; const uint32_t* l = ew_draw_list(g.run, &w); std::printf("draw words %u: %s\n", w, to_hex(reinterpret_cast<const uint8_t*>(l), w * 4).c_str()); std::printf("diag after draw: %s", g.diag().c_str()); }
        return 0;
    }
    if (argc >= 4 && std::strcmp(argv[2], "--games") == 0) {  // `ew_core_test DIR --games FILE...`: each played for 16 steps with pictures and compiled ahead of time, a line for each (for the sanitizers)
        for (int i = 3; i < argc; ++i) {
            const std::string src = read_file(argv[i]);
            Game g(src, 1);
            int st = g.status();
            for (int k = 0; k < 16 && st == EW_RUNNING; ++k) { st = g.step(); ew_draw(g.run, k, 640, 360); }
            uint32_t places[3], n = 0;
            ew_game_places(places);
            EwRun* const made = ew_compile(reinterpret_cast<const uint8_t*>(src.data()), uint32_t(src.size()), places);
            ew_module(made, &n);
            ew_destroy(made);
            std::printf("%s %d %u %llu %s %u\n", argv[i], st, ew_steps(g.run), (unsigned long long)ew_units_run(g.run), hash_text(g.hash()).c_str(), n);
        }
        return 0;
    }
    int ran = 0;
    for (const Test& t : tests()) {
        bool want = argc == 2;
        for (int i = 2; i < argc; ++i) want = want || std::strcmp(argv[i], t.name) == 0;
        if (!want) continue;
        g_current = t.name;
        const int before = g_fails;
        t.fn();
        ++ran;
        std::printf("%s %s\n", g_fails == before ? "ok  " : "FAIL", t.name);
        std::fflush(stdout);
    }
    std::printf("%s: %d tests, %d checks, %d failures\n", g_fails ? "FAIL" : "PASS", ran, g_checks, g_fails);
    return g_fails ? 1 : 0;
}
