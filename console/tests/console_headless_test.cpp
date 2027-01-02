// console_headless_test - the console core test (docs/planning/plan_RETRO_CONSOLE.md 5.1 / 5.2).
//
//   console_headless_test --repo <REPO> [--golden PATH] [--write-golden] [--backend jit|interp|auto]
//
// --backend (native only; the default is interp, the core's own default): jit and auto select the native JIT for
// every load (docs/planning/plan_CONSOLE_JIT.md). With jit, EVERY load must also end on the JIT (ec_stat(16) != 0)
// unless the case is on the explicit fallback list (AllowFallback below); a case that falls back unlisted fails.
// auto does the same selection without that assertion.
//
// Calls only the `ec_*` ABI plus ember::console::debug. The same source runs natively (ctest
// `console_headless`) and under node in the WASM trees (NODERAWFS), which proves the natives' C
// signatures match in WASM and, against the golden file, that native and WASM framebuffers are identical.
//
// Cart mode (this deviates from plan 2.21, which also had a frozen mode): the golden file is
// required. With it absent the test fails and asks for --write-golden, which (re)creates it.
// The embedded live carts (the shipped game source) gate. HOMEFIRE (the third cart) has its
// own gate (plan_CART2_LIFESIM 2.7): information only (`LIVE (info): ...` lines never fail the
// test) until the golden has `homefire` lines or --write-golden is given.
#include "ember_console.hpp"

#include "../../extensions/math/ext_math.hpp"
#include "../core/console_internal.hpp"
#include "../core/console_catalog.hpp"
#include "lit.hpp"
#include "json_lite.hpp"

// The private-stack cases (a fiber on a 1 MiB malloc'ed stack, where the stack headroom is unknown) need ucontext. ASan does not
// follow a plain swapcontext fiber switch, so they are compiled out under it.
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#if defined(__SANITIZE_ADDRESS__)
#define HEADLESS_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define HEADLESS_ASAN 1
#endif
#endif
#if !defined(HEADLESS_ASAN)
#define HEADLESS_PRIVATE_STACK 1
#include <ucontext.h>
#endif
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <tuple>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace dbg = ember::console::debug;
static constexpr int kMaxSourceBytes = ember::console::kMaxSourceBytes;

// ------------------------------------------------------------------ harness
static int g_fail = 0;
static bool g_info = false;          // LIVE (info) mode: failures are printed, never counted
static int g_section = 0;
static std::set<int> g_failed_sections;
static int g_checks = 0;
static int g_backend_mode = 1;       // --backend: 0 auto, 1 interp, 2 jit (auto + every load must end on the JIT)
static bool g_allow_fallback = false;   // inside an AllowFallback scope

static void check(bool ok, const std::string& what) {
    ++g_checks;
    if (ok) return;
    if (g_info) {
        std::printf("LIVE (info): %s\n", what.c_str());
        return;
    }
    std::printf("FAIL [section %d] %s\n", g_section, what.c_str());
    ++g_fail;
    g_failed_sections.insert(g_section);
}
static void section(int n, const char* title) {
    g_section = n;
    std::printf("== %d. %s\n", n, title);
}

struct Rec { std::string kind; int line = 0, col = 0; std::string msg; };
static std::vector<Rec> parse_diag(const std::string& text) {
    std::vector<Rec> out;
    size_t i = 0;
    while (i < text.size()) {
        size_t e = text.find('\n', i);
        if (e == std::string::npos) e = text.size();
        const std::string row = text.substr(i, e - i);
        i = e + 1;
        if (row.empty()) continue;
        Rec r;
        std::vector<std::string> f;
        size_t j = 0;
        for (int k = 0; k < 3; ++k) {
            const size_t t = row.find('\t', j);
            if (t == std::string::npos) { f.push_back(row.substr(j)); j = row.size(); break; }
            f.push_back(row.substr(j, t - j));
            j = t + 1;
        }
        r.kind = f.size() > 0 ? f[0] : "";
        r.line = f.size() > 1 ? std::atoi(f[1].c_str()) : 0;
        r.col = f.size() > 2 ? std::atoi(f[2].c_str()) : 0;
        r.msg = j <= row.size() ? row.substr(std::min(j, row.size())) : "";
        out.push_back(r);
    }
    return out;
}
static std::vector<Rec> diag() { return parse_diag(std::string(ec_diag_ptr(), size_t(ec_diag_len()))); }
static bool is_error_kind(const std::string& k) {
    return k == "lex" || k == "parse" || k == "sema" || k == "load" || k == "lower" || k == "internal";
}
static int error_count(const std::vector<Rec>& d) {
    int n = 0;
    for (const Rec& r : d) n += is_error_kind(r.kind) ? 1 : 0;
    return n;
}
static int count_kind(const std::vector<Rec>& d, const char* k) {
    int n = 0;
    for (const Rec& r : d) n += (r.kind == k) ? 1 : 0;
    return n;
}
static bool contains(const std::string& s, const char* sub) { return s.find(sub) != std::string::npos; }

// Wall-clock limits are for real hardware (x64, Apple silicon, the ANS13). Under an emulator (qemu-user in CI is about
// 13x slower) CMake sets EMBER_WALLCLOCK_SCALE on the test; a manual emulated run sets it by hand.
static double wallclock_scale() {
    const char* v = std::getenv("EMBER_WALLCLOCK_SCALE");
    const double s = v ? std::atof(v) : 1.0;
    return s >= 1.0 ? s : 1.0;
}

static bool read_file(const std::string& path, std::string* out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[8192];
    size_t n;
    out->clear();
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out->append(buf, n);
    std::fclose(f);
    return true;
}

static uint32_t fnv_fb() {
    const uint8_t* p = ec_framebuffer();
    uint32_t h = 2166136261u;
    for (int i = 0; i < ec_width() * ec_height(); ++i) { h ^= p[i]; h *= 16777619u; }
    return h;
}
static bool fb_all_valid() {
    const uint8_t* p = ec_framebuffer();
    for (int i = 0; i < ec_width() * ec_height(); ++i)
        if (p[i] > 15) return false;
    return true;
}
static int distinct_indices() {
    const uint8_t* p = ec_framebuffer();
    bool seen[256] = {};
    int n = 0;
    for (int i = 0; i < ec_width() * ec_height(); ++i)
        if (!seen[p[i]]) { seen[p[i]] = true; ++n; }
    return n;
}

static void clear_saves() { std::memset(ec_saves(), 0, size_t(ember::console::kSaveSlots) * sizeof(int32_t)); (void)ec_saves_dirty(); }

// Loads `src` through the pinned ABI path (ec_src_buffer + ec_load), no backend assertion.
static int load_raw(const std::string& src, int flags = 0) {
    char* p = ec_src_buffer(int(src.size()));
    if (!p) return -99;
    if (!src.empty()) std::memcpy(p, src.data(), src.size());
    return ec_load(int(src.size()), flags);
}
// The cases that legitimately stay on the interpreter under --backend jit (the 1,023-struct ladder, the
// stack-rule cases); everything else must be on the JIT.
struct AllowFallback {
    AllowFallback() { g_allow_fallback = true; }
    ~AllowFallback() { g_allow_fallback = false; }
};
// Loads `src` through the pinned ABI path; under --backend jit asserts the module is on the JIT.
static int load(const std::string& src, int flags = 0) {
    const int rc = load_raw(src, flags);
    if (g_backend_mode == 2 && rc != -1 && rc != -99 && ec_stat(16) == 0 && !g_allow_fallback)
        check(false, std::string("load fell back to the interpreter: ") + ec_backend_reason());
    return rc;
}

static std::string g_repo;
static std::string fixture(const char* name) {
    std::string s;
    const std::string path = g_repo + "/console/tests/fixtures/" + name;
    if (!read_file(path, &s)) {
        std::printf("FAIL cannot read fixture %s\n", path.c_str());
        ++g_fail;
        g_failed_sections.insert(g_section);
    }
    return s;
}
// Line (1-based) of the first line of `text` that contains `needle`; 0 if none.
static int line_of(const std::string& text, const std::string& needle) {
    const size_t p = text.find(needle);
    if (p == std::string::npos) return 0;
    int line = 1;
    for (size_t i = 0; i < p; ++i) line += text[i] == '\n' ? 1 : 0;
    return line;
}

static int64_t gi(const char* name) {
    int64_t v = -123456789;
    if (!dbg::read_global_i64(name, &v)) return -123456789;
    return v;
}

static void cold_start_defaults() {
    ec_set_limits(2000000, 10000000, 256);
    ec_set_seed(0xC0FFEE);
    clear_saves();
}

// ------------------------------------------------------------------ HOMEFIRE helpers (plan_CART2_LIFESIM 2.6, 2.9, 2.11)
// The block between the BEGIN and END markers has the same behaviour in console_abi_test.cjs (home_script, checksum,
// decode_save, patch_pinned); the cross-language probe of the H2 work extracts both blocks and compares them.
// BEGIN homefire helpers
static std::vector<int> home_script() {   // mask for ticks 1..3600 (2.6: 1-tick taps followed by a release tick)
    std::vector<int> m(3601, 0);
    static const int taps[][2] = {{30, 64},  {90, 16},  {100, 16}, {400, 16}, {430, 16}, {460, 16}, {490, 16},
                                  {520, 16}, {550, 16}, {580, 16}, {640, 32}, {700, 128}, {720, 32}, {740, 16},
                                  {760, 16}, {780, 8},  {800, 8},  {820, 16}, {840, 128}};
    for (const auto& t : taps) { m[size_t(t[0])] = t[1]; m[size_t(t[0] + 1)] = 0; }
    return m;
}
// the music script of WARMLINGS (the same taps as GAME_SCRIPT.warmlings in music_kit_test.cjs): title, lane, goal card (it takes A after 30 ticks), the board, a pause
static std::vector<int> warm_script() {
    std::vector<int> m(1301, 0);
    static const int taps[][2] = {{30, 64},  {60, 16},  {95, 16},  {400, 16}, {430, 2},  {460, 16}, {490, 4},
                                  {520, 16}, {550, 64}, {610, 64}, {640, 8},  {670, 16}, {700, 1},  {730, 16}};
    for (const auto& t : taps) { m[size_t(t[0])] = t[1]; m[size_t(t[0] + 1)] = 0; }
    return m;
}
// 2.9: checksum of slots 0..37 (a missing slot counts as 0).
static int64_t checksum(const std::vector<int64_t>& w) {
    int64_t c = 0;
    for (size_t i = 0; i < 38; ++i) c = (c * 31 + (i < w.size() ? w[i] : 0)) & 0x7fffffff;
    return c;
}
struct SaveView {
    bool valid;
    int64_t day, hour, goals, tut, beads, xp, house, floor_style, wall_style, coal, berries;
    int64_t need[5];                       // restored values (the stored value x 10)
    int64_t ob_n, ob_k[24], ob_x[24], ob_y[24], ob_r[24];
    int64_t wall_n, wall_k[12], wall_s[12];
};
// 2.9 decode of the raw words, without the load-time validation (no item is dropped); items in array order, no gaps.
static SaveView decode_save(const std::vector<int64_t>& w) {
    SaveView v{};
    auto W = [&](size_t i) { return i < w.size() ? w[i] : int64_t(0); };
    v.valid = W(0) == 1212547072 + 1 && W(63) == checksum(w);
    v.day = W(1) & 0xffff; v.hour = (W(1) >> 16) & 31; v.goals = (W(1) >> 21) & 7; v.tut = (W(1) >> 24) & 15;
    v.beads = W(2); v.xp = W(3);
    v.house = W(4) & 3; v.floor_style = (W(4) >> 2) & 3; v.wall_style = (W(4) >> 4) & 3;
    v.coal = (W(4) >> 6) & 1; v.berries = (W(4) >> 7) & 7;
    v.need[0] = (W(5) & 1023) * 10; v.need[1] = ((W(5) >> 10) & 1023) * 10; v.need[2] = ((W(5) >> 20) & 1023) * 10;
    v.need[3] = (W(6) & 1023) * 10; v.need[4] = ((W(6) >> 10) & 1023) * 10;
    for (size_t i = 0; i < 12; ++i) {   // item i sits in slot 8 + i % 6, bits 9 * (i / 6) and up (two 9-bit halves)
        const int64_t s = (W(8 + i % 6) >> (9 * (i / 6))) & 511;
        if ((s & 15) == 0) continue;
        v.wall_k[v.wall_n] = s & 15; v.wall_s[v.wall_n] = (s >> 4) & 31; ++v.wall_n;
    }
    for (size_t i = 0; i < 24; ++i) {
        const int64_t s = W(14 + i);
        if ((s & 63) == 0) continue;
        v.ob_k[v.ob_n] = (s & 63) - 1; v.ob_x[v.ob_n] = (s >> 6) & 15; v.ob_y[v.ob_n] = (s >> 10) & 15;
        v.ob_r[v.ob_n] = (s >> 14) & 1; ++v.ob_n;
    }
    return v;
}
// 2.11: replaces the pinned line `from_line` with `to_line`. It must occur exactly once, at a line start, alone on its
// line (followed by LF, CR LF or the end of the text). Returns false (and leaves *out empty) otherwise.
static bool patch_pinned(const std::string& src, const std::string& from_line, const std::string& to_line, std::string* out) {
    out->clear();
    const size_t at = src.find(from_line);
    if (at == std::string::npos || src.find(from_line, at + 1) != std::string::npos) return false;
    if (at != 0 && src[at - 1] != '\n') return false;
    const size_t end = at + from_line.size();
    const bool alone = end == src.size() || src[end] == '\n' || (src[end] == '\r' && end + 1 < src.size() && src[end + 1] == '\n');
    if (!alone) return false;
    *out = src.substr(0, at) + to_line + src.substr(end);
    return true;
}
// END homefire helpers

// 2.7 gating: HOMEFIRE checks are information only until the golden has homefire lines (or --write-golden is given).
static bool g_home_gates = false;
struct HomeGate {
    bool saved;
    HomeGate() : saved(g_info) { if (!g_home_gates) g_info = true; }
    ~HomeGate() { g_info = saved; }
};
static void hcheck(bool ok, const std::string& what) { check(ok, "homefire: " + what); }
// A failure that is never informational (a broken test input, not a cart finding).
static void fail_hard(const std::string& what) {
    ++g_checks;
    std::printf("FAIL [section %d] %s\n", g_section, what.c_str());
    ++g_fail;
    g_failed_sections.insert(g_section);
}
static bool patch_or_fail(const std::string& src, const std::string& from_line, const std::string& to_line, std::string* out) {
    ++g_checks;
    if (patch_pinned(src, from_line, to_line, out)) return true;
    fail_hard("homefire: pinned line not found: " + from_line);
    return false;
}

// ------------------------------------------------------------------ scripted inputs (2.20)
static std::vector<int> std_script() {
    std::vector<int> m(3601, 0);   // mask for ticks 1..3600
    auto set = [&](int from, int mask) { for (int t = from; t <= 3600; ++t) m[t] = mask; };
    set(30, 64); set(31, 0);
    for (int t = 100; t <= 1450; t += 50) { set(t, 16); set(t + 12, 0); }
    set(2400, 16); set(2412, 0);
    for (int t = 2450; t <= 3550; t += 50) { set(t, 16); set(t + 12, 0); }
    return m;
}
static std::vector<int> hello_script() {
    std::vector<int> m(121, 0);
    auto set = [&](int from, int mask) { for (int t = from; t <= 120; ++t) m[t] = mask; };
    set(10, 2); set(40, 0); set(50, 16); set(51, 0); set(60, 32); set(61, 0);
    return m;
}

struct RunResult {
    bool ok = false;           // loaded and ran with no trap
    uint32_t fnv[4] = {0, 0, 0, 0};   // @600, @1800, @3600 (std) or @120 (hello) in [0]
    int max_units = 0;
    long audio_total = 0;
    int saves0 = 0;
    double us_per_tick = 0;
};

// The LAST EMBER std run (section 4). Returns the checksums for section 5.
static RunResult run_std(const std::string& src) {
    RunResult r;
    cold_start_defaults();
    const int rc = load(src, 1);
    const std::vector<Rec> d = diag();
    check(rc == 0, "std: cold load returns 0 (got " + std::to_string(rc) + ")");
    check(error_count(d) == 0, "std: zero error records");
    for (const Rec& w : d)
        if (w.kind == "warn") std::printf("  warn %d:%d %s\n", w.line, w.col, w.msg.c_str());
    if (rc != 0) return r;
    const std::vector<int> mask = std_script();
    bool trapped = false, bytes_ok = true, audio_ok = true;
    const auto t0 = std::chrono::steady_clock::now();
    for (int t = 1; t <= 3600; ++t) {
        const int trc = ec_tick(mask[t]);
        if (trc != 0) {
            check(false, "std: tick " + std::to_string(t) + " returned " + std::to_string(trc));
            const std::vector<Rec> dd = diag();
            for (const Rec& x : dd) std::printf("  %s %d:%d %s\n", x.kind.c_str(), x.line, x.col, x.msg.c_str());
            trapped = true;
            break;
        }
        if (!fb_all_valid()) bytes_ok = false;
        const int ac = ec_audio_count();
        const int acm = ec_audio_music();   // the cart's records are [0, acm); the music's follow
        if (acm > 32 || ac > 40 || acm < 0 || acm > ac) audio_ok = false;
        r.audio_total += acm;
        if (t == 40) check(gi("g_mode") == 1, "std: after tick 40 g_mode == 1 (got " + std::to_string(gi("g_mode")) + ")");
        if (t == 600) r.fnv[0] = fnv_fb();
        if (t == 1800) r.fnv[1] = fnv_fb();
        if (t == 2399) check(gi("g_mode") == 2, "std: after tick 2399 g_mode == 2 (got " + std::to_string(gi("g_mode")) + ")");
        if (t == 2420) check(gi("g_mode") == 1, "std: after tick 2420 g_mode == 1 (got " + std::to_string(gi("g_mode")) + ")");
        if (t == 3600) r.fnv[2] = fnv_fb();
        if (t == 600 || t == 1800 || t == 3600)
            check(int(fnv_fb() & 0x7fffffffu) == ec_stat(3), "std: ec_stat(3) matches the framebuffer FNV at tick " + std::to_string(t));
    }
    const auto t1 = std::chrono::steady_clock::now();
    r.us_per_tick = std::chrono::duration<double, std::micro>(t1 - t0).count() / 3600.0;
    check(!trapped, "std: no trap in 3600 ticks");
    check(bytes_ok, "std: every framebuffer byte <= 15");
    check(audio_ok, "std: every tick's cart audio count <= 32 and the whole window <= 40");
    check(r.audio_total >= 50, "std: total audio events >= 50 (got " + std::to_string(r.audio_total) + ")");
    r.max_units = ec_stat(2);
    r.saves0 = ec_saves()[0];
    check(r.max_units <= 500000, "std: ec_stat(2) <= 500000 (got " + std::to_string(r.max_units) + ")");
    check(r.saves0 > 0, "std: save slot 0 > 0 (got " + std::to_string(r.saves0) + ")");
    r.ok = !trapped;
    return r;
}

static RunResult run_hello(const std::string& src) {
    RunResult r;
    cold_start_defaults();
    const int rc = load(src, 1);
    const std::vector<Rec> d = diag();
    check(rc == 0, "hello: cold load returns 0 (got " + std::to_string(rc) + ")");
    check(error_count(d) == 0, "hello: zero error records");
    for (const Rec& w : d)
        if (w.kind == "warn") std::printf("  warn %d:%d %s\n", w.line, w.col, w.msg.c_str());
    if (rc != 0) return r;
    const std::vector<int> mask = hello_script();
    bool trapped = false;
    for (int t = 1; t <= 120; ++t) {
        if (ec_tick(mask[t]) != 0) { trapped = true; check(false, "hello: tick " + std::to_string(t) + " trapped"); break; }
        r.audio_total += ec_audio_count();
    }
    check(!trapped, "hello: 120 ticks, no trap");
    check(distinct_indices() >= 2, "hello: at least 2 distinct palette indices on screen (got " + std::to_string(distinct_indices()) + ")");
    r.fnv[0] = fnv_fb();
    r.max_units = ec_stat(2);
    r.ok = !trapped;
    return r;
}

// ------------------------------------------------------------------ golden file (2.21)
struct GoldenEntry { std::string cart, input; int tick; uint32_t fnv; };
static bool read_golden(const std::string& path, std::vector<GoldenEntry>* out, bool* exists) {
    std::string text;
    *exists = read_file(path, &text);
    if (!*exists) return true;
    size_t i = 0;
    while (i < text.size()) {
        size_t e = text.find('\n', i);
        if (e == std::string::npos) e = text.size();
        const std::string row = text.substr(i, e - i);
        i = e + 1;
        if (row.empty() || row[0] == '#') continue;
        char cart[64], input[64];
        int seed = 0, tick = 0;
        unsigned fnv = 0;
        if (std::sscanf(row.c_str(), "%63s seed=%d input=%63s tick=%d fnv=%x", cart, &seed, input, &tick, &fnv) != 5)
            return false;
        out->push_back({cart, input, tick, uint32_t(fnv)});
    }
    return true;
}
static std::string golden_line(const char* cart, const char* input, int tick, uint32_t fnv) {
    char b[160];
    std::snprintf(b, sizeof b, "%s seed=12648430 input=%s tick=%d fnv=%08x\n", cart, input, tick, fnv);
    return b;
}

// ------------------------------------------------------------------ sections
static std::string fx_swap_base;

static void sec_shapes() {
    section(1, "native shapes");
    std::string why;
    check(dbg::validate_native_shapes(&why), "validate_native_shapes: " + why);
    static const char* kConsole[160] = {"cls", "color", "pset", "pget", "rect", "rectb", "line", "circ", "circb",
        "sprite", "spr", "cursor", "textscale", "text", "textw", "num", "numz", "pal", "palreset", "camera", "btn",
        "btnp", "voice", "tone", "beep", "rnd", "seed", "frame", "save", "load", "trace", "tracen", "zmode", "zclear",
        "zdepth", "ztent", "zsprite", "zget", "zhidden", "backlight", "light", "music", "music_stop", "music_pause",
        "music_volume", "music_duck", "music_pos",
        "cart_count", "cart_draw_name", "cart_name_w", "cart_has_icon", "cart_load_icon", "cart_draw_icon",
        "cart_launch", "cart_launch_name",
        "music_lane", "music_tempo", "music_transpose", "music_vary", "music_section", "music_queue", "music_cue",
        "runtime_version", "runtime_draw_version",
        "market_available", "market_state", "market_refresh", "market_count",
        "market_draw_name", "market_draw_author", "market_draw_tag", "market_draw_version",
        "market_icon", "market_installed", "market_info", "market_install", "market_launch", "market_progress",
        "lb_available", "lb_status", "lb_board", "lb_fetch", "lb_submit",
        "lb_count", "lb_rank", "lb_score", "lb_draw_name", "lb_name_char", "lb_my_rank", "stick",
        "palette", "palette_fade", "palette_set", "palette_ui",
        "vox_new", "vox_get", "vox_set", "vox_box", "vox_ball", "vox_tex", "vox_block", "vox_cam", "vox_look", "vox_sky", "vox_mark",
        "vox_draw", "vox_pick", "vox_at", "vox_spr", "vox_icon",
        "body_set", "body_size", "body_vel", "body_step", "body_get", "vox_light", "vox_base", "vox_tidy", "vox_pack", "vox_unpack",
        "vox_path", "vox_toward", "vox_relight", "blob_save", "blob_load", "blob_info", "pad_caps", "leaving",
        "music_filter", "gpu", "away", "vox_view", "at", "vox_endless", "vox_ready", "vox_face", "far",
        "vox_saved", "vox_world", "vox_world_erase", "vox_sun", "thing_put", "thing_get", "thing_set", "thing_del", "thing_near", "thing_nth", "sget", "vox_world_count", "vox_world_nth", "spr_fit", "vox_model", "vox_body", "vox_flow", "vox_level", "flow_next", "flow_was", "vox_dip", "vox_land", "vox_unsaved"};
    std::set<std::string> want(kConsole, kConsole + 160);
    const auto cn = dbg::console_native_names();
    check(cn.size() == 160 && std::set<std::string>(cn.begin(), cn.end()) == want, "the console natives are exactly the 160 of 2.5, dynamic music kit, bootloader, cart market, leaderboards, sticks, music_filter, the palette natives, the block renderer and its bodies, saves, pads, the GPU world (gpu, away, vox_view) and the endless window (at, vox_endless, vox_ready, vox_face) and the far map (far) and what is stored at a place (vox_unsaved) and the sun map (vox_sun) and the things that sleep (thing_put, thing_get, thing_set, thing_del, thing_near, thing_nth) and the list of stored worlds (vox_world_count, vox_world_nth) and the sprite of any size (spr_fit) and the bodies of boxes (vox_model, vox_body) and the running liquids (vox_flow, vox_level, flow_next, flow_was, vox_dip)");
    std::unordered_map<std::string, ember::NativeSig> math;
    ember::ext_math::register_natives(math);
    for (const auto& kv : math) want.insert(kv.first);
    const auto all = dbg::registered_native_names();
    check(std::set<std::string>(all.begin(), all.end()) == want && all.size() == want.size(),
          "the registered table is the 160 console natives plus the ext_math set (" + std::to_string(all.size()) + " names)");
    check(!want.empty() && math.size() > 0, "ext_math contributes natives");
}

// A by-reference lambda capture that a call changes: values read before the call keep their value, and a checked index stays
// checked, on the interpreter and on the native JIT alike (this runs under --backend jit as console_headless_jit).
static void sec_lambda_refs() {
    cold_start_defaults();
    const std::string ok =
        "global A: i64[4] = [10, 20, 30, 40];\nglobal Z: i64[64];\n"
        "global a: i64 = 0; global b: i64 = 0; global out: i64 = 0; global t: i64 = 0;\n"
        "fn pick(x: i64, y: i64) -> i64 { return x * 100000 + y; }\n"
        "@on_tick fn tick() {\n"
        "  t += 1;\n  Z[20] = 4242;\n  let mut k: i64 = 2;\n"
        "  let g = fn[&k](x: i64) -> i64 { k = k + 1000; return x; };\n"
        "  let mut i: i64 = 0;\n  while (i < 3) { a = a + (k + g(1)); i += 1; }\n"
        "  k = 2;\n  let th = fn[&k](x: i64) -> i64 { k = 1000; if (x == 5) { throw 7; } return x; };\n"
        "  try { b = pick(k, th(5)); } catch (e) { b = k; }\n"
        "  let mut j: i64 = 0;\n  while (j < 2) { k = 2; out = out + A[..k][g(j)]; j += 1; }\n"
        "}\n";
    check(load(ok, 1) == 0, "lambda refs: the cart loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
    check(ec_tick(0) == 0, "lambda refs: the tick runs");
    check(gi("a") == 3009 && gi("b") == 1000 && gi("out") == 30,
          "lambda refs: values read before a call that changes a captured local keep their value (a, b, out = " +
              std::to_string(gi("a")) + ", " + std::to_string(gi("b")) + ", " + std::to_string(gi("out")) + ")");
    const std::string bad =
        "global A: i64[4] = [10, 20, 30, 40];\nglobal Z: i64[64];\nglobal out: i64 = 0;\n"
        "@on_tick fn tick() {\n  Z[20] = 4242;\n  let mut k: i64 = 2;\n"
        "  let f = fn[&k](x: i64) -> i64 { k = 1000; return x; };\n"
        "  out = A[..k][f(24)];\n}\n";
    check(load(bad, 1) == 0, "lambda refs: the second cart loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
    check(ec_tick(0) != 0 && gi("out") == 0, "lambda refs: an index past the slice made before the call traps, it does not read the next array");
    cold_start_defaults();
}

static void sec_nomodule() {
    section(0, "no module yet");
    check(ec_stat(4) == 2, "status IDLE before any load");
    check(ec_tick(0) == 2, "ec_tick with no module returns 2");
    check(ec_resume() == 2, "ec_resume with no module returns the IDLE status");
    check(ec_reset() == 2, "ec_reset with no module returns 2");
    const auto d = diag();
    check(d.size() == 1 && d[0].kind == "load" && contains(d[0].msg, "nothing to reset"), "ec_reset with no module: 'nothing to reset' record");
    check(ec_stat(6) == 2, "ec_stat(6) records the reset result");
    check(ec_stat(14) == 0 && ec_stat(15) == 0, "compiled size is 0 / 0 before any load");
    check(ec_palette_rgba()[0] == 0x0b && ec_palette_rgba()[63] == 255, "palette bytes readable before any load");
    // the display block and the light plane on a fresh instance (the web crash-reboot path), before any load and
    // after a failed first compile (plan_DISPLAY.md 11.1)
    {
        const auto fresh_default = [&] {
            const uint8_t* b = ec_display();
            bool zeros = true;
            for (int i = 3; i < 16; ++i) zeros = zeros && b[i] == 0;
            bool amb = true;
            const uint8_t* lp = ec_light_plane();
            for (int i = 0; i < ec_width() * ec_height(); ++i) amb = amb && lp[i] == 255;
            return b[0] == 1 && b[1] == 100 && b[2] == 0 && zeros && amb;
        };
        check(fresh_default(), "before any load: ec_display is {1, 100, 0, 0 ...} and the light plane is all 255");
        check(load("@on_tick\nfn tick() { backlight(; }\n", 1) == -1, "a failed first compile returns -1");
        check(fresh_default(), "after a failed first compile: the display block and the plane are still the defaults");
        check(ec_stat(14) == 0 && ec_stat(15) == 0, "after a failed first compile: compiled size is still 0 / 0");
    }
}

static void sec_embedded(const std::vector<std::string>& cart_names) {
    section(2, "embedded carts");
    const int n = static_cast<int>(cart_names.size());
    check(ec_cart_count() == n, "ec_cart_count == " + std::to_string(n));
    for (int i = 0; i < n; ++i) {
        const std::string name(ec_cart_name_ptr(i), size_t(ec_cart_name_len(i)));
        check(name == cart_names[size_t(i)], "cart " + std::to_string(i) + " is '" + cart_names[size_t(i)] + "' (got '" + name + "')");
        const std::string src(ec_cart_src_ptr(i), size_t(ec_cart_src_len(i)));
        std::string disk;
        const bool have = read_file(g_repo + "/console/carts/" + cart_names[size_t(i)] + ".ember", &disk);
        check(have, "console/carts/" + cart_names[size_t(i)] + ".ember exists");
        check(have && disk == src, "embedded " + cart_names[size_t(i)] + " equals the file on disk (rebuild and re-run once if C published in between)");
        check(ec_cart_src_ptr(i)[ec_cart_src_len(i)] == 0, "embedded cart source is NUL-terminated");
    }
}

static void sec_compile(const std::string& ember_src, const std::string& hello_src, const std::string& home_src) {
    section(3, "carts compile");
    cold_start_defaults();
    for (const auto* c : {&ember_src, &hello_src}) {
        const int rc = load(*c, 1);
        const auto d = diag();
        const char* nm = c == &ember_src ? "last_ember" : "hello";
        check(rc == 0, std::string(nm) + " loads FRESH (got " + std::to_string(rc) + ")");
        check(error_count(d) == 0, std::string(nm) + " has zero error records");
        check(ec_stat(14) > 0, std::string(nm) + ": ec_stat(14) reports code ops");
        std::printf("  compiled size %s: %d ops, %d literal bytes\n", nm, ec_stat(14), ec_stat(15));
        for (const Rec& w : d)
            if (w.kind == "warn") std::printf("  warn %s %d:%d %s\n", nm, w.line, w.col, w.msg.c_str());
    }
    {   // HOMEFIRE: rc 0 and zero records of any kind (2.7 gating)
        HomeGate gate;
        const int rc = load(home_src, 1);
        const auto d = diag();
        hcheck(rc == 0, "compile: loads FRESH (got " + std::to_string(rc) + ")");
        hcheck(d.empty(), "compile: zero records of any kind (got " + std::to_string(d.size()) + ")");
        for (const Rec& w : d) std::printf("  %s homefire %d:%d %s\n", w.kind.c_str(), w.line, w.col, w.msg.c_str());
        std::printf("  compiled size homefire: %d ops, %d literal bytes\n", ec_stat(14), ec_stat(15));
        hcheck(ec_stat(14) > 0 && ec_stat(14) <= 45000 && ec_stat(15) <= 40000,
               "compiled size within 45,000 ops and 40,000 literal bytes (CART2 2.12)");
    }
}

struct Digests { RunResult ember, hello; };

static void sec_swap(const std::string& ember_src) {
    section(7, "hot swap on LAST EMBER");
    cold_start_defaults();
    check(load(ember_src, 1) == 0, "cold load");
    const std::vector<int> mask = std_script();
    for (int t = 1; t <= 500; ++t) ec_tick(mask[t]);
    const int rc = load(ember_src, 0);
    check(rc == 1, "identical source returns 1 PRESERVED (got " + std::to_string(rc) + ")");
    check(ec_stat(7) == dbg::mutable_global_count(), "ec_stat(7) == mutable_global_count (" + std::to_string(ec_stat(7)) + " vs " + std::to_string(dbg::mutable_global_count()) + ")");
    check(ec_stat(8) == 0 && ec_stat(9) == 0, "ec_stat(8) == 0 and ec_stat(9) == 0");
    check(ec_stat(0) == 500, "frame() continues: ec_stat(0) == 500 (got " + std::to_string(ec_stat(0)) + ")");
    check(ec_tick(mask[501]) == 0 && ec_stat(0) == 501, "one more tick: ec_stat(0) == 501");
    bool ok = true;
    for (int t = 502; t <= 801; ++t)
        if (ec_tick(mask[t]) != 0) { ok = false; break; }
    check(ok, "300 more ticks, no trap");
}

static void sec_migration() {
    section(8, "migration fixtures");
    fx_swap_base = fixture("swap_base.ember");
    auto start_base = [&]() {
        cold_start_defaults();
        const int rc = load(fx_swap_base, 1);
        check(rc == 0, "swap_base loads FRESH");
        for (int i = 0; i < 10; ++i) ec_tick(0);
        int64_t u = -1, v = -1;
        check(dbg::read_global_field_i64("qs", 0, &u) && u == 10, "base: qs[0].u == 10");
        check(dbg::read_global_field_i64("qs", 8, &v) && v == 1000, "base: qs[0].v == 1000");
        check(gi("a") == 11, "base: a == 11 (got " + std::to_string(gi("a")) + ")");
    };
    const int mutable_n = []() { cold_start_defaults(); load(fixture("swap_base.ember"), 1); return dbg::mutable_global_count(); }();
    check(mutable_n == 6, "swap_base has 6 mutable globals (got " + std::to_string(mutable_n) + ")");

    {   // a const that becomes a global takes the new initializer
        cold_start_defaults();
        const std::string a = "const K: i64 = 5;\nglobal n: i64 = 0;\n@on_tick\nfn tick() { n = K; }\n";
        const std::string b = "global K: i64 = 10;\nglobal n: i64 = 0;\n@on_tick\nfn tick() { n = K; }\n";
        check(load(a, 1) == 0 && load(b, 0) == 1, "const->global swap loads");
        check(gi("K") == 10, "const->global swap: K starts at the new initializer (got " + std::to_string(gi("K")) + ")");
    }
    {   // exponential struct nesting is refused before sema
        cold_start_defaults();
        std::string bomb = "struct S0 { }\n";
        for (int k = 1; k <= 40; ++k)
            bomb += "struct S" + std::to_string(k) + " { a: S" + std::to_string(k - 1) + "; b: S" + std::to_string(k - 1) + "; }\n";
        bomb += "@on_tick\nfn tick() { let mut x: S40; }\n";
        const auto t0 = std::chrono::steady_clock::now();
        const int rc = load(bomb, 1);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        check(rc == -1 && ms < 2000.0, "struct bomb is rejected quickly (rc " + std::to_string(rc) + ", " + std::to_string(ms) + " ms)");
    }
    {   // slice-field fan-out, a very deep by-value chain, and many typed lets are refused or load quickly
        auto timed = [&](const std::string& src, const std::string& what, bool want_reject) {
            cold_start_defaults();
            const auto t0 = std::chrono::steady_clock::now();
            const int rc = load(src, 1);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            check((want_reject ? rc == -1 : rc == 0) && ms < 2000.0,
                  what + " (rc " + std::to_string(rc) + ", " + std::to_string(ms) + " ms)");
        };
        std::string sl = "struct S0 { }\n";
        for (int k = 1; k <= 24; ++k) {
            const std::string p = "S" + std::to_string(k - 1) + "[]";
            sl += "struct S" + std::to_string(k) + " { f0: " + p + "; f1: " + p + "; f2: " + p + "; }\n";
        }
        sl += "@on_tick\nfn tick() { let mut x: S24; }\n";
        timed(sl, "slice-field struct bomb is rejected quickly", true);
        std::string deep = "struct S0 { v: i64; }\n";
        for (int k = 1; k <= 6000; ++k)
            deep += "struct S" + std::to_string(k) + " { a: S" + std::to_string(k - 1) + "; }\n";
        deep += "@on_tick\nfn tick() { }\n";
        timed(deep, "6000-deep struct chain is refused without a stack overflow", true);
        std::string big = "struct S0 { v: i64; }\n";
        for (int k = 1; k <= 18; ++k)
            big += "struct S" + std::to_string(k) + " { a: S" + std::to_string(k - 1) + "; b: S" + std::to_string(k - 1) + "; }\n";
        big += "@on_tick\nfn tick() {\n";
        for (int i = 0; i < 300; ++i) big += "let mut x" + std::to_string(i) + ": S18;\n";
        big += "}\n";
        timed(big, "a 2^18 struct tree with many typed lets is refused", true);
    }
    {   // hot swap of many globals whose keyword is separated from the name stays linear
        std::string a, b;
        for (int i = 0; i < 6000; ++i) {
            a += "global // c\n g" + std::to_string(i) + ": i64 = 0;\n";
            b += "global // c\n g" + std::to_string(i) + ": i32 = 0;\n";
        }
        a += "@on_tick\nfn tick() { }\n";
        b += "@on_tick\nfn tick() { }\n";
        cold_start_defaults();
        const int r0 = load(a, 1);
        const auto t0 = std::chrono::steady_clock::now();
        const int r1 = load(b, 0);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("    6000-global type-change swap with comments: %.1f ms\n", ms);
        // qemu-user in CI measured 2.3 s against 0.17 s on the host; a quadratic swap would still take minutes.
        const double swap_limit_ms = 1500.0 * wallclock_scale();
        check(r0 == 0 && r1 == 1 && ms < swap_limit_ms, "6000-global type-change swap with comments is fast (" + std::to_string(ms) + " ms)");
    }
    {   // const
        start_base();
        const std::string s = fixture("swap_const.ember");
        const int rc = load(s, 0);
        check(rc == 1, "swap_const: rc 1");
        check(ec_stat(9) == 0, "swap_const: nothing reset");
        check(gi("a") == 11, "swap_const: a continues from 11");
        ec_tick(0);
        check(gi("k_seen") == 9, "swap_const: after one tick k_seen == 9 (const not copied), got " + std::to_string(gi("k_seen")));
        check(gi("a") == 12, "swap_const: a == 12");
    }
    {   // add
        start_base();
        const int rc = load(fixture("swap_add.ember"), 0);
        check(rc == 1 && ec_stat(8) == 1, "swap_add: rc 1, added 1");
        check(gi("b") == 7, "swap_add: b == 7");
        check(gi("a") == 11, "swap_add: a kept");
        check(ec_stat(7) == mutable_n && ec_stat(9) == 0, "swap_add: everything old kept");
    }
    {   // type
        start_base();
        const std::string s = fixture("swap_type.ember");
        const int rc = load(s, 0);
        check(rc == 1, "swap_type: rc 1");
        check(ec_stat(9) == 1, "swap_type: reset 1");
        const auto d = diag();
        int resets = 0;
        for (const Rec& r : d)
            if (r.kind == "reset") {
                ++resets;
                check(r.msg == "a", "swap_type: reset record message is 'a' (got '" + r.msg + "')");
                check(r.line == line_of(s, "global a") && r.line > 0, "swap_type: reset line is the line of `global a` (got " + std::to_string(r.line) + ")");
                check(r.col == 1, "swap_type: reset col is 1, the global keyword (got " + std::to_string(r.col) + ")");
            }
        check(resets == 1, "swap_type: exactly one reset record");
        check(gi("a") == 1, "swap_type: a back to 1 (got " + std::to_string(gi("a")) + ")");
        check(ec_stat(7) == mutable_n - 1, "swap_type: all other globals kept");
    }
    {   // GA-LANG-16 item 0: no-initializer globals start zero, Reset zeroes them, hot swap keeps/adds/resets them
        const std::string base =
            "struct P { x: i64; y: i64; }\n"
            "global a: i64 = 1;\n"
            "global n: i64;\n"
            "global buf: u8[432];\n"
            "global p: P;\n"
            "global ps: P[4];\n"
            "@on_tick\nfn tick() { n += 1; buf[3] = 7; p.x = 9; ps[2].y = 5; }\n";
        auto fld = [&](const char* name, int64_t off) {
            int64_t v = -777;
            if (!dbg::read_global_field_i64(name, off, &v)) return int64_t(-777);
            return v;
        };
        auto byte3 = [&]() { return (fld("buf", 0) >> 24) & 0xff; };
        cold_start_defaults();
        check(load(base, 1) == 0, "zero globals: cold load ok");
        check(gi("n") == 0 && fld("p", 0) == 0 && fld("ps", 40) == 0 && byte3() == 0, "zero globals: all start zero");
        ec_tick(0); ec_tick(0);
        check(gi("n") == 2 && fld("p", 0) == 9 && fld("ps", 40) == 5 && byte3() == 7, "zero globals: written by two ticks");
        check(ec_reset() == 0, "zero globals: ec_reset ok");
        check(gi("n") == 0 && fld("p", 0) == 0 && fld("ps", 40) == 0 && byte3() == 0, "zero globals: reset zeroes them again");
        ec_tick(0);
        check(load(base + "global z: i64;\nglobal zs: P[2];\n", 0) == 1, "zero globals: swap adding no-init globals is rc 1");
        check(ec_stat(8) == 2 && ec_stat(9) == 0, "zero globals: swap added 2, reset 0");
        check(gi("z") == 0 && gi("n") == 1, "zero globals: z == 0 and n kept");
        std::string ty = base;
        ty.replace(ty.find("global n: i64;"), 14, "global n: i32;");
        check(load(ty, 0) == 1 && ec_stat(9) == 1 && gi("n") == 0, "zero globals: type-changed no-init global is reset to 0");
    }
    {   // typed containers phase 1: bounded-list pools are kept across a hot swap only when type and element layout match
        const std::string part3 = "struct Part { x: i32; y: i32; life: i32; }\n";
        const std::string part4 = "struct Part { x: i32; y: i32; life: i32; hue: i32; }\n";
        auto mk = [&](const std::string& st, const char* cap, const char* life) {
            return st +
                "global parts: Part[.." + cap + "];\n"
                "global seeded: Part[..4] = [Part { x: 1, y: 2, life: 3" + std::string(st == part4 ? ", hue: 0" : "") + " }, Part { x: 4, y: 5, life: 6" + (st == part4 ? ", hue: 0" : "") + " }];\n"
                "@on_tick\nfn tick() {\n"
                "  if (parts.len < cap(parts)) { parts.push(Part { x: 1, y: 2, life: " + life + (st == part4 ? ", hue: 0" : "") + " }); }\n"
                "  if (seeded.len > 0) { seeded.pop(); }\n"
                "}\n";
        };
        auto fld = [&](const char* name, int64_t off) {
            int64_t v = -777;
            if (!dbg::read_global_field_i64(name, off, &v)) return int64_t(-777);
            return v;
        };
        cold_start_defaults();
        check(load(mk(part3, "64", "30"), 1) == 0, "pool: cold load ok");
        check(fld("parts", 0) == 0 && fld("seeded", 0) == 2, "pool: cold load: parts.len 0, seeded.len 2");
        ec_tick(0); ec_tick(0); ec_tick(0);
        check(fld("parts", 0) == 3 && fld("seeded", 0) == 0, "pool: after 3 ticks parts.len 3, seeded.len 0");
        check(load(mk(part3, "64", "31"), 0) == 1 && ec_stat(9) == 0, "pool: swap with the same declarations is rc 1, nothing reset");
        check(fld("parts", 0) == 3 && (fld("parts", 8) & 0xffffffff) == 1, "pool: swap keeps parts: len 3, first x == 1");
        check(load(mk(part3, "32", "31"), 0) == 1 && ec_stat(9) >= 1 && fld("parts", 0) == 0, "pool: swap with a smaller capacity resets parts to empty");
        ec_tick(0);
        check(fld("parts", 0) == 1, "pool: the reset pool is usable (len 1 after a tick)");
        check(load(mk(part4, "32", "31"), 0) == 1 && ec_stat(9) >= 1 && fld("parts", 0) == 0, "pool: swap with Part gaining a field resets parts (nested fingerprint)");
        check(ec_reset() == 0 && fld("parts", 0) == 0 && fld("seeded", 0) == 2, "pool: ec_reset empties parts and restores the baked seeded list");
    }
    {   // typed containers phase 2: growable lists grow in a cart, survive a hot swap, empty on Reset, and stop at the quota
        const std::string kStruct = "struct Dot { x: i64; y: i64; }\n";
        auto mk = [&](const char* body) {
            return kStruct +
                "global dots: Dot[..];\nglobal total: i64;\n"
                "@on_tick\nfn tick() {\n" + std::string(body) + "\n}\n";
        };
        auto fld = [&](const char* name, int64_t off) {
            int64_t v = -777;
            if (!dbg::read_global_field_i64(name, off, &v)) return int64_t(-777);
            return v;
        };
        cold_start_defaults();
        int lrc = load(mk("push(dots, Dot { x: len(dots), y: 2 }); total = dots[len(dots) - 1].x;"), 1);
        check(lrc == 0,
              "lists: the cart loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
        for (int i = 0; i < 20; ++i) ec_tick(0);
        check(gi("total") == 19 && fld("dots", 8) == 20, "lists: 20 ticks grow the list to 20 elements");
        // a changed tick body, the same declarations: the elements stay
        check(load(mk("push(dots, Dot { x: len(dots), y: 3 }); total = dots[len(dots) - 1].x;"), 0) == 1 && ec_stat(9) == 0,
              "lists: a swap with the same declarations resets nothing");
        check(fld("dots", 8) == 20 && gi("total") == 19, "lists: the swap kept all 20 elements");
        ec_tick(0);
        check(gi("total") == 20 && fld("dots", 8) == 21, "lists: the list goes on growing after the swap");
        check(ec_reset() == 0 && fld("dots", 8) == 0, "lists: ec_reset empties the list");
        ec_tick(0);
        check(gi("total") == 0 && fld("dots", 8) == 1, "lists: the emptied list is usable");
        // after the reset the old elements are gone for good: growing the list again gives zeroes, never what was there before
        check(load(mk("push(dots, Dot { x: 41, y: 42 }); push(dots, Dot { x: 43, y: 44 }); push(dots, Dot { x: 45, y: 46 });"), 0) >= 0, "lists: the reset probe cart loads");
        check(ec_reset() == 0 && fld("dots", 8) == 0, "lists: ec_reset before the probe");
        ec_tick(0);
        check(fld("dots", 8) == 3, "lists: the probe pushed three elements");
        check(ec_reset() == 0 && fld("dots", 8) == 0, "lists: ec_reset empties the list again");
        check(load(mk("resize(dots, 3); total = dots[0].x + dots[1].y + dots[2].x;"), 0) >= 0, "lists: the grow-after-reset cart loads");
        ec_tick(0);
        check(fld("dots", 8) == 3 && gi("total") == 0, "lists: after ec_reset a list grown again holds zeroes, not the elements it had before");
        // the quota: 16 MiB of list memory in all. A cart that never stops pushing ends with a message that names the list
        check(load(mk("for (let mut i: i64 = 0; i < 4000; i += 1) { push(dots, Dot { x: 1, y: 1 }); }"), 0) >= 0, "lists: the quota cart loads");
        int trapped = 0;
        for (int i = 0; i < 4000 && !trapped; ++i) trapped = ec_tick(0) != 0;
        const std::string msg(ec_diag_ptr(), size_t(ec_diag_len()));
        check(trapped && contains(msg, "dots"), "lists: at the quota the cart stops, and the message names the list");
        // the example cart: a path that grows past what a bounded list of 256 could keep
        std::string trail;
        check(read_file(g_repo + "/console/examples/trail.ember", &trail), "lists: read the trail example");
        cold_start_defaults();
        check(load(trail, 1) == 0, "lists: the trail example loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
        bool tok = true;
        for (int i = 0; i < 700 && tok; ++i) tok = ec_tick((i / 100) % 2 ? 2 : 8) == 0;   // 100 steps down, 100 steps right, ...
        check(tok && fld("path", 8) > 256, "lists: the trail example ran 700 ticks and its path holds more than a bounded list of 256");
    }
    {   // typed containers phase 3: maps grow in a cart, survive a hot swap, empty on Reset, and stop at the quota
        auto mk = [&](const char* body) {
            return std::string("global stock: map[u32]i64;\nglobal total: i64;\n@on_tick\nfn tick() {\n") + body + "\n}\n";
        };
        auto fld = [&](const char* name, int64_t off) {
            int64_t v = -777;
            if (!dbg::read_global_field_i64(name, off, &v)) return int64_t(-777);
            return v;
        };
        cold_start_defaults();
        int mrc = load(mk("stock[(total * 7) as u32] = total; total += 1;"), 1);
        check(mrc == 0, "maps: the cart loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
        for (int i = 0; i < 20; ++i) ec_tick(0);
        check(gi("total") == 20 && fld("stock", 8) == 20 && fld("stock", 24) == 20, "maps: 20 ticks put 20 keys into the map (keys and values)");
        // a changed tick body, the same declarations: the entries stay
        check(load(mk("stock[(total * 7) as u32] = total + 100; total += 1;"), 0) == 1 && ec_stat(9) == 0,
              "maps: a swap with the same declarations resets nothing");
        check(fld("stock", 8) == 20 && gi("total") == 20, "maps: the swap kept all 20 entries");
        ec_tick(0);
        check(gi("total") == 21 && fld("stock", 8) == 21, "maps: the map goes on growing after the swap");
        check(ec_reset() == 0 && fld("stock", 8) == 0 && fld("stock", 24) == 0, "maps: ec_reset empties the map");
        ec_tick(0);
        check(gi("total") == 1 && fld("stock", 8) == 1, "maps: the emptied map is usable");
        // after the reset the old keys are gone for good and a key put again holds its new value (7 and 140 were keys before, 0 held 0 before)
        check(load(mk("total = (has(stock, 7 as u32) ? 1000 : 0) + (has(stock, 140 as u32) ? 100 : 0) + (has(stock, 0 as u32) ? stock[0 as u32] : -1);"), 0) >= 0,
              "maps: the look-after-reset cart loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
        ec_tick(0);
        check(gi("total") == 100 && fld("stock", 8) == 1, "maps: after ec_reset the old keys are not found and the key put again holds its new value (got " + std::to_string(gi("total")) + ")");
        // a changed value type resets the map (the layout is not the same)
        check(load(std::string("global stock: map[u32]i32;\nglobal total: i64;\n@on_tick\nfn tick() { stock[(total * 7) as u32] = 1; total += 1; }\n"), 0) >= 0,
              "maps: a swap that changes the value type loads");
        check(fld("stock", 8) == 0, "maps: the map of another value type starts empty");
        // the quota: 16 MiB of list memory in all; a cart that never stops adding keys ends with a message that names the map
        check(load(mk("for (let mut i: i64 = 0; i < 4000; i += 1) { stock[(total * 4000 + i) as u32] = 1; } total += 1;"), 0) >= 0, "maps: the quota cart loads");
        int mtrapped = 0;
        for (int i = 0; i < 4000 && !mtrapped; ++i) mtrapped = ec_tick(0) != 0;
        const std::string mmsg(ec_diag_ptr(), size_t(ec_diag_len()));
        check(mtrapped && contains(mmsg, "stock"), "maps: at the quota the cart stops, and the message names the map");
        // the example cart: a sparse canvas
        std::string paint;
        check(read_file(g_repo + "/console/examples/paint.ember", &paint), "maps: read the paint example");
        cold_start_defaults();
        check(load(paint, 1) == 0, "maps: the paint example loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
        bool pok = true;
        for (int i = 0; i < 300 && pok; ++i) pok = ec_tick(((i / 3) % 2) ? 8 : 1 + ((i / 40) % 2) * 15) == 0;   // wander, painting (the A button, mask 16, is part of it)
        check(pok, "maps: the paint example ran 300 ticks");
    }
    {   // maps with words as keys: map[string]V keeps its own copy of the letters (plan_MAP_STRING_KEYS.md)
        auto mk = [&](const char* body) {
            return std::string("global ages: map[string]i64;\nglobal buf: u8[..16];\nglobal total: i64;\nglobal hit: i64;\n"
                               "fn key(i: i64) { clear(buf); push(buf, 'k'); push(buf, '0' + (i / 10) as u8); push(buf, '0' + (i % 10) as u8); }\n"
                               "@on_tick\nfn tick() {\n") + body + "\n}\n";
        };
        auto fld = [&](const char* name, int64_t off) {
            int64_t v = -777;
            if (!dbg::read_global_field_i64(name, off, &v)) return int64_t(-777);
            return v;
        };
        cold_start_defaults();
        check(load(mk("key(total); ages[buf[..]] = total * 3; total += 1;"), 1) == 0, "text maps: the cart loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
        for (int i = 0; i < 20; ++i) ec_tick(0);
        check(gi("total") == 20 && fld("ages", 8) == 20 && fld("ages", 24) == 20 && fld("ages", 40) == 60, "text maps: 20 ticks put 20 keys (entries, values, 60 letters)");
        // a changed tick body, the same declarations: the entries and the letters stay, and the keys are found by their letters
        check(load(mk("key(7); hit = has(ages, buf[..]) ? ages[buf[..]] : -1; key(total); ages[buf[..]] = 5; total += 1;"), 0) == 1 && ec_stat(9) == 0,
              "text maps: a swap with the same declarations resets nothing");
        check(fld("ages", 8) == 20 && fld("ages", 40) == 60 && gi("total") == 20, "text maps: the swap kept the entries and the letters");
        ec_tick(0);
        check(gi("hit") == 21 && fld("ages", 8) == 21, "text maps: after the swap a key is found by its letters (hit " + std::to_string(gi("hit")) + ")");
        check(ec_reset() == 0 && fld("ages", 8) == 0 && fld("ages", 40) == 0, "text maps: ec_reset empties the map and its letters");
        ec_tick(0);
        check(fld("ages", 8) == 1 && fld("ages", 40) == 3, "text maps: the emptied map is usable");
        // a changed value type resets the map; so does a map that goes back to number keys
        check(load(std::string("global ages: map[string]i32;\nglobal total: i64;\n@on_tick\nfn tick() { ages[\"a\"] = 1; total += 1; }\n"), 0) >= 0,
              "text maps: a swap that changes the value type loads");
        check(fld("ages", 8) == 0, "text maps: the map of another value type starts empty");
        // a key that is not there: the message names the map and the key
        check(load(mk("ages[\"Romi\"] = 7; hit = ages[\"Romy\"];"), 0) >= 0, "text maps: the missing-key cart loads");
        ec_tick(0);
        {
            const std::string msg(ec_diag_ptr(), size_t(ec_diag_len()));
            check(contains(msg, "the map 'ages' has no key \"Romy\": test with has(ages, k) or read with get(ages, k, d)"),
                  "text maps: a key that is not there stops with its name (got: " + msg.substr(0, 160) + ")");
        }
        // the key of a walk cannot be written: a native that writes its slice (blob_load) refuses it, directly and through a helper, and a
        // helper that only hands it to a reading native (text) is neither refused nor warned about
        {
            cold_start_defaults();
            check(load(mk("ages[\"ab\"] = 1; for (k in ages) { hit = blob_load(k, 0); }"), 1) == -1, "text maps: blob_load into the key of a walk is refused");
            const std::string d1(ec_diag_ptr(), size_t(ec_diag_len()));
            check(contains(d1, "'blob_load' writes through parameter 1; 'a key or a text of a map' is const"), "text maps: the refusal names blob_load and the key (got: " + d1.substr(0, 160) + ")");
            const std::string head = "global ages: map[string]i64;\nglobal hit: i64;\n";
            check(load(head + "fn fill(s: u8[]) { hit = blob_load(s, 0); }\n@on_tick\nfn tick() { ages[\"ab\"] = 1; for (k in ages) { fill(k); } }\n", 1) == -1,
                  "text maps: a helper that hands the key to blob_load is refused");
            const std::string d2(ec_diag_ptr(), size_t(ec_diag_len()));
            check(contains(d2, "'fill' writes through parameter 1"), "text maps: the refusal names the helper (got: " + d2.substr(0, 160) + ")");
            check(load(head + "global buf: u8[16];\nfn show(s: u8[]) { text(s); }\n@on_tick\nfn tick() { ages[\"ab\"] = 1; hit = blob_load(buf[..], 0); for (k in ages) { show(k); } }\n", 1) == 0,
                  "text maps: a helper that only draws the key loads, and blob_load into the cart's own buffer too");
            const std::string d3(ec_diag_ptr(), size_t(ec_diag_len()));
            check(!contains(d3, "may write"), "text maps: no warning for a helper that only reads the key (got: " + d3.substr(0, 160) + ")");
        }
        // the 16 MiB: keys of 255 bytes each; a cart that never stops adding them ends with a message that names the map
        check(load(std::string("global ages: map[string]i64;\nglobal buf: u8[..300];\nglobal total: i64;\n@on_tick\nfn tick() {\n"
                               "  for (let mut i: i64 = 0; i < 40; i += 1) {\n    clear(buf);\n    for (let mut j: i64 = 0; j < 255; j += 1) { push(buf, 'a'); }\n"
                               "    buf[0] = '0' + (total / 10000 % 10) as u8; buf[1] = '0' + (total / 1000 % 10) as u8; buf[2] = '0' + (total / 100 % 10) as u8;\n"
                               "    buf[3] = '0' + (total / 10 % 10) as u8; buf[4] = '0' + (total % 10) as u8;\n    ages[buf[..]] = total; total += 1;\n  }\n}\n"), 0) >= 0,
              "text maps: the quota cart loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
        int ttrapped = 0;
        for (int i = 0; i < 4000 && !ttrapped; ++i) ttrapped = ec_tick(0) != 0;
        const std::string tmsg(ec_diag_ptr(), size_t(ec_diag_len()));
        check(ttrapped && contains(tmsg, "the map 'ages' needs") && contains(tmsg, "bytes"),
              "text maps: at the quota the cart stops, and the message names the map (got: " + tmsg.substr(0, 200) + ")");
        // the example cart: a shop whose goods are found by name
        std::string shop;
        check(read_file(g_repo + "/console/examples/inventory.ember", &shop), "text maps: read the inventory example");
        cold_start_defaults();
        check(load(shop, 1) == 0, "text maps: the inventory example loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
        ec_tick(0);
        check(gi("gold") == 50 && fld("owned", 8) == 5 && fld("price", 8) == 5, "text maps: the shop has five goods and 50 gold");
        ec_tick(8); ec_tick(0);        // DOWN: the rope
        ec_tick(16); ec_tick(0);       // A: buy it (5 gold)
        check(gi("gold") == 45, "text maps: buying the rope costs 5 gold (gold " + std::to_string(gi("gold")) + ")");
        ec_tick(32); ec_tick(0);       // B: sell it back
        check(gi("gold") == 50, "text maps: selling it gives the gold back (gold " + std::to_string(gi("gold")) + ")");
    }
    {   // maps with texts as values: map[K]string keeps its own copy of the letters (plan_MAP_STRING_KEYS.md 2.5)
        auto fld = [&](const char* name, int64_t off) {
            int64_t v = -777;
            if (!dbg::read_global_field_i64(name, off, &v)) return int64_t(-777);
            return v;
        };
        auto mk = [&](const char* body) {
            return std::string("global lines: map[u32]string;\nglobal words: map[string]string;\nglobal buf: u8[..300];\nglobal total: i64;\nglobal hit: i64;\n"
                               "fn fill(n: i64, seed: i64) { clear(buf); for (let mut i: i64 = 0; i < n; i += 1) { push(buf, 97 + ((seed * 7 + i * 3) % 26) as u8); } }\n"
                               "@on_tick\nfn tick() {\n") + body + "\n}\n";
        };
        cold_start_defaults();
        check(load(mk("fill(50 + total % 200, total); lines[(total % 3) as u32] = buf[..]; words[\"w\"] = lines[(total % 3) as u32]; total += 1;"), 1) == 0,
              "text values: the cart loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
        for (int i = 0; i < 6; ++i) ec_tick(0);
        check(gi("total") == 6 && fld("lines", 8) == 3 && fld("words", 8) == 1, "text values: 6 ticks put 3 numbered texts and one named text");
        // the same entries rewritten for 20,000 ticks: the free letters are reused (the letters stay a few KiB, no stop at the 16 MiB)
        bool ok = true;
        for (int i = 0; i < 20000 && ok; ++i) ok = ec_tick(0) == 0;
        check(ok && fld("lines", 8) == 3, "text values: 20,000 rewrites of three entries run on");
        check(fld("lines", 40) > 0 && fld("lines", 40) < 16384 && fld("words", 40) < 16384, "text values: the letters stay small (" + std::to_string(fld("lines", 40)) + ", " + std::to_string(fld("words", 40)) + " bytes)");
        // a changed tick body, the same declarations: the entries and the letters are kept
        const int64_t n_before = fld("lines", 8), letters_before = fld("lines", 40);
        check(load(mk("hit = len(lines[1]) * 1000 + len(words[\"w\"]);"), 0) == 1 && ec_stat(9) == 0, "text values: a swap with the same declarations resets nothing");
        check(fld("lines", 8) == n_before && fld("lines", 40) == letters_before, "text values: the swap kept the entries and the letters");
        ec_tick(0);
        check(gi("hit") / 1000 >= 50 && gi("hit") % 1000 >= 50, "text values: after the swap the texts are read from the kept letters (hit " + std::to_string(gi("hit")) + ")");
        check(ec_reset() == 0 && fld("lines", 8) == 0 && fld("lines", 40) == 0 && fld("words", 8) == 0, "text values: ec_reset empties the maps and the letters");
        // a text of a map that is not there: the message names the map and the key
        check(load(mk("lines[1] = \"abc\"; hit = len(lines[2]);"), 0) >= 0, "text values: the missing-key cart loads");
        ec_tick(0);
        {
            const std::string msg(ec_diag_ptr(), size_t(ec_diag_len()));
            check(contains(msg, "the map 'lines' has no key 2: test with has(lines, k) or read with get(lines, k, d)"),
                  "text values: a key that is not there stops with its name (got: " + msg.substr(0, 160) + ")");
        }
        // a text of a map cannot be written: a native that writes its slice (blob_load) refuses it, directly and through a helper
        {
            cold_start_defaults();
            check(load(mk("lines[1] = \"ab\"; hit = blob_load(lines[1], 0);"), 1) == -1, "text values: blob_load into a text of a map is refused");
            const std::string d1(ec_diag_ptr(), size_t(ec_diag_len()));
            check(contains(d1, "'blob_load' writes through parameter 1; 'a key or a text of a map' is const"), "text values: the refusal names blob_load (got: " + d1.substr(0, 160) + ")");
            check(load(mk("lines[1] = \"ab\"; hit = blob_load(get(lines, 1, \"x\"), 0);"), 1) == -1, "text values: blob_load into get(...) of a map is refused");
            check(load(mk("lines[1] = \"ab\"; hit = blob_load(buf[..], 0);"), 1) == 0, "text values: blob_load into the cart's own buffer loads");
        }
        // the 16 MiB: new numbered texts of 300 bytes each; a cart that never stops adding them ends with a message that names the map
        check(load(std::string("global lines: map[u32]string;\nglobal buf: u8[..300];\nglobal total: u32;\n@on_tick\nfn tick() {\n"
                               "  for (let mut i: i64 = 0; i < 40; i += 1) {\n    clear(buf);\n    for (let mut j: i64 = 0; j < 300; j += 1) { push(buf, 'a'); }\n"
                               "    lines[total] = buf[..]; total += 1;\n  }\n}\n"), 0) >= 0,
              "text values: the quota cart loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
        int vtrapped = 0;
        for (int i = 0; i < 6000 && !vtrapped; ++i) vtrapped = ec_tick(0) != 0;
        const std::string vmsg(ec_diag_ptr(), size_t(ec_diag_len()));
        check(vtrapped && contains(vmsg, "the map 'lines' needs") && contains(vmsg, "bytes"),
              "text values: at the quota the cart stops, and the message names the map (got: " + vmsg.substr(0, 200) + ")");
        // the allowance reached in the middle of a write: an entry that is REPLACED keeps its old text, and a NEW key that got no text
        // is there with the empty text. Seen from a second cart that is swapped in after the stop (same declarations: the map is kept).
        for (int fresh = 0; fresh < 2; ++fresh) {
            const std::string decl = "global m: map[u32]string;\nglobal big: u8[..];\nglobal TK: i64;\nglobal h: i64;\nglobal h2: i64;\n@on_tick\nfn tick() {\n  TK += 1;\n";
            cold_start_defaults();
            check(load(decl + "  if (TK == 2) { for (let mut i: i64 = 0; i < 60000; i += 1) { push(big, 65); } return; }\n"
                              "  if (TK == 3) { m[1] = \"old value\"; return; }\n"
                              "  if (TK == 4) { for (let mut i: u32 = 100; i < 169; i += 1) { m[i] = big[..]; } return; }\n"
                              "  if (TK == 5) { " + std::string(fresh ? "m[999] = big[..];" : "m[1] = big[..];") + " }\n}\n", 1) == 0,
                  "text values: the allowance cart loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
            int stopped = 0;
            for (int i = 0; i < 5 && !stopped; ++i) stopped = ec_tick(0) != 0;
            const std::string omsg(ec_diag_ptr(), size_t(ec_diag_len()));
            check(stopped && gi("TK") == 5 && contains(omsg, "the map 'm' needs"), "text values: the write at the allowance stops the cart (got: " + omsg.substr(0, 160) + ")");
            check(load(decl + "  h = len(m[1]) * 1000 + len(m) + (m[1] == \"old value\" ? 500000 : 0);\n"
                              "  h2 = has(m, 999) ? 1000 + len(m[999]) : 0;\n}\n", 0) == 1,
                  "text values: the reader cart is swapped in after the stop: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
            check(ec_tick(0) == 0, "text values: the reader cart runs");
            if (!fresh) check(gi("h") == 509000 + 70 && gi("h2") == 0, "text values: a replace refused at the allowance left the old text (h " + std::to_string(gi("h")) + ")");
            else check(gi("h") == 509000 + 71 && gi("h2") == 1000, "text values: a new key refused at the allowance is there with the empty text (h " +
                       std::to_string(gi("h")) + ", h2 " + std::to_string(gi("h2")) + ")");
        }
        // the example cart: a village whose people say what the story gives them
        std::string talk;
        check(read_file(g_repo + "/console/examples/dialogue.ember", &talk), "text values: read the dialogue example");
        cold_start_defaults();
        check(load(talk, 1) == 0, "text values: the dialogue example loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
        ec_tick(0);
        check(fld("says", 8) == 3 && fld("lines", 8) == 4, "text values: the village has three people and four lines");
        const int64_t l0 = fld("says", 40);
        ec_tick(16); ec_tick(0);       // A: the first person hears the first line
        check(fld("says", 8) == 3 && fld("says", 40) > l0, "text values: a line of the story is copied into the first person's text");
        for (int i = 0; i < 3000; ++i) { ec_tick(16); ec_tick(0); ec_tick(32); ec_tick(0); }   // hear, hush, hear, hush
        check(fld("says", 8) == 3 && fld("says", 40) < 4096, "text values: 3,000 times heard and hushed, the letters stay small (" + std::to_string(fld("says", 40)) + ")");
    }
    {   // struct
        start_base();
        const int rc = load(fixture("swap_struct.ember"), 0);
        check(rc == 1, "swap_struct: rc 1");
        check(ec_stat(9) == 1 && ec_stat(7) == mutable_n - 1, "swap_struct: only p reset");
        const auto d = diag();
        check(count_kind(d, "reset") == 1 && d.size() >= 1, "swap_struct: one reset record");
        for (const Rec& r : d)
            if (r.kind == "reset") check(r.msg == "p", "swap_struct: the reset global is p");
        check(gi("a") == 11, "swap_struct: a kept");
    }
    {   // struct array (field reorder inside Q[2])
        start_base();
        const std::string s = fixture("swap_struct_array.ember");
        const int rc = load(s, 0);
        check(rc == 1, "swap_struct_array: rc 1");
        check(ec_stat(9) == 1, "swap_struct_array: ec_stat(9) == 1");
        check(ec_stat(7) == mutable_n - 1, "swap_struct_array: ec_stat(7) == mutable_global_count - 1");
        const auto d = diag();
        check(count_kind(d, "reset") == 1, "swap_struct_array: exactly one reset record");
        for (const Rec& r : d)
            if (r.kind == "reset") {
                check(r.msg == "qs", "swap_struct_array: the reset global is qs (got '" + r.msg + "')");
                // the first line of the four-line declaration, not its `];` line
                check(r.line == line_of(s, "global qs") && r.line > 0 && r.col == 1,
                      "swap_struct_array: reset record at the `global qs` line (got " + std::to_string(r.line) + ":" + std::to_string(r.col) + ")");
            }
        ec_tick(0);
        check(gi("q_seen") == 0, "swap_struct_array: after one tick q_seen == 0 (a wrong copy gives 1000), got " + std::to_string(gi("q_seen")));
    }
    {   // reset-record cap (2.13/2.14): 100 retyped globals -> ec_stat(9) == 100, exactly 32 records
        auto cart = [](const char* ty) {
            std::string c;
            for (int i = 0; i < 100; ++i) c += "global g" + std::to_string(i) + ": " + ty + " = 1;\n";
            c += "@on_tick\nfn tick() { g0 += 1; }\n";
            return c;
        };
        check(load(cart("i32"), 1) == 0, "reset cap: base cart loads");
        const int rc = load(cart("i64"), 0);
        check(rc == 1, "reset cap: swap rc 1");
        check(ec_stat(9) == 100 && ec_stat(7) == 0, "reset cap: ec_stat(9) == 100 and nothing kept (got " + std::to_string(ec_stat(9)) + "/" + std::to_string(ec_stat(7)) + ")");
        const auto d = diag();
        check(count_kind(d, "reset") == 32, "reset cap: exactly 32 reset records (got " + std::to_string(count_kind(d, "reset")) + ")");
    }
    {   // layout fingerprint: enum identity and field-name boundaries are part of a nested struct's layout
        auto cart = [](const char* decls, const char* fields, const char* init) {
            return std::string(decls) + "struct S { " + fields + " }\nglobal g: S = S { " + init + " };\n@on_tick\nfn tick() { }\n";
        };
        auto expect = [&](const std::string& a, const std::string& b, bool reset, const char* tag) {
            check(load(a, 1) == 0, std::string(tag) + ": base loads");
            const int rc = load(b, 0);
            check(rc == 1, std::string(tag) + ": swap rc 1");
            const auto d = diag();
            const int want = reset ? 1 : 0;
            check(ec_stat(9) == want && ec_stat(7) == (reset ? 0 : 1),
                  std::string(tag) + ": reset=" + std::to_string(want) + " (got " + std::to_string(ec_stat(9)) + "/" + std::to_string(ec_stat(7)) + ")");
            check(count_kind(d, "reset") == want, std::string(tag) + ": " + std::to_string(want) + " reset record(s)");
            for (const Rec& r : d)
                if (r.kind == "reset") check(r.msg == "g", std::string(tag) + ": the reset global is g");
        };
        const char* col = "enum Color : i64 { Red, Green, Blue }\n";
        expect(cart(col, "c: i64; n: i64;", "c: 1, n: 5"), cart(col, "c: Color; n: i64;", "c: Color::Green, n: 5"), true, "fp i64->Color");
        const char* ee = "enum Ea : u8 { A0, A1 }\nenum Eb : u8 { B0, B1 }\n";
        expect(cart(ee, "c: Ea; n: i64;", "c: Ea::A1, n: 5"), cart(ee, "c: Eb; n: i64;", "c: Eb::B1, n: 5"), true, "fp Ea->Eb");
        expect(cart(ee, "c: Ea; n: i64;", "c: Ea::A1, n: 5"), cart(ee, "c: Ea; n: i64;", "c: Ea::A1, n: 5"), false, "fp identical re-swap");
        expect(cart("", "ab: i32; c: i32;", "ab: 1, c: 2"), cart("", "a: i32; bc: i32;", "a: 1, bc: 2"), true, "fp field-name boundary");
        {   // top-level global: same-name struct<->enum and an enum backing change (to_string() prints only the name)
            auto g1 = [](const std::string& decl, const char* init) { return decl + "global g: S = " + init + ";\n@on_tick\nfn tick() { }\n"; };
            const std::string st = "struct S { a: i32; b: i32; }\n", en = "enum S : i64 { X = 0, Y = 1 }\n";
            expect(g1(st, "S { a: 5, b: 9 }"), g1(en, "S::X"), true, "top-level struct S -> enum S");
            expect(g1(en, "S::Y"), g1(st, "S { a: 5, b: 9 }"), true, "top-level enum S -> struct S");
            expect(g1(st, "S { a: 5, b: 9 }"), g1(st, "S { a: 5, b: 9 }"), false, "top-level identical struct keeps");
            expect(g1(en, "S::Y"), g1(en, "S::Y"), false, "top-level identical enum keeps");
            auto g2 = [](const char* back) {
                return std::string("enum E : ") + back + " { A = 1, B = 2 }\nstruct W { e: E; }\nglobal g: E = E::B;\nglobal w: W = W { e: E::B };\n@on_tick\nfn tick() { }\n";
            };
            check(load(g2("i32"), 1) == 0, "enum backing: base loads");
            check(load(g2("u32"), 0) == 1 && ec_stat(9) == 2 && ec_stat(7) == 0, "enum backing i32->u32: g: E and w: W both reset (got " + std::to_string(ec_stat(9)) + "/" + std::to_string(ec_stat(7)) + ")");
            check(load(g2("i32"), 1) == 0 && load(g2("i32"), 0) == 1 && ec_stat(9) == 0 && ec_stat(7) == 2, "enum backing identical swap keeps both");
        }
    }
    {   // migrate() scales with structs + globals, not their product: 1000 globals of a type whose by-value
        // closure is a 1023-struct binary tree (distinct structs), swapped with keep-state
        const int N = 1023;
        std::string types;
        for (int i = N - 1; i >= 0; --i) {
            const int l = 2 * i + 1, r = 2 * i + 2;
            types += "struct N" + std::to_string(i) + " { ";
            if (l < N) types += "a: N" + std::to_string(l) + "; b: N" + std::to_string(r) + "; }\n";
            else types += "x: u8; }\n";
        }
        auto cart = [&](const char* tail) {
            std::string c = types + "fn mk() -> N0 { let t: N0; return t; }\n";
            for (int i = 0; i < 1000; ++i) c += "global g" + std::to_string(i) + ": N0 = mk();\n";
            c += "@on_tick\nfn tick() { }\n";
            return c + tail;
        };
        AllowFallback fallback_ok;   // 1,023 distinct struct layouts exceed IR_MAX_STRUCT_LAYOUTS: the interpreter runs it
        check(load(cart(""), 1) == 0, "migrate scale: base cart loads");
        if (g_backend_mode != 1)
            check(ec_stat(16) == 0 && std::strstr(ec_backend_reason(), "struct") != nullptr,
                  std::string("migrate scale: the ladder cart falls back with a reason naming the struct limit (got '") + ec_backend_reason() + "')");
        const auto t0 = std::chrono::steady_clock::now();
        const int rc = load(cart("// edit\n"), 0);
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("    migrate scale: 1000 globals x 1023 structs, keep-state swap %.3f s (kept %d)\n", secs, ec_stat(7));
        check(rc == 1 && ec_stat(9) == 0 && ec_stat(7) == 1000, "migrate scale: swap rc 1, all 1000 globals kept, none reset");
        check(secs < 1.0, "migrate scale: the swap stays well under 1 s");
    }
    {   // K1 reachability (sema type_contains_callable): recursive struct cycles through slices
        const std::string tail = "@on_tick\nfn tick() { let a: A; let b: B; }\n";
        check(load("struct A { b: B[]; n: i64; }\nstruct B { a: A[]; }\n" + tail, 1) == 0,
              "K1: a recursive struct cycle with no callable loads (typed lets accepted)");
        check(load("struct A { b: B[]; f: fn(i64) -> i64; }\nstruct B { a: A[]; }\n" + tail, 1) != 0,
              "K1: the same cycle with a handle field is rejected (typed let w/o initializer)");
        check(load("struct A { f: fn(i64) -> i64; b: B[]; }\nstruct B { a: A[]; }\n" + tail, 1) != 0,
              "K1: ... in the other field order too");
    }
    {   // FORCE_COLD
        start_base();
        const int rc = load(fx_swap_base, 1);
        check(rc == 0, "FORCE_COLD reload: rc 0");
        check(gi("a") == 1, "FORCE_COLD reload: a == 1 after zero ticks");
        check(ec_stat(0) == 0, "FORCE_COLD reload: ec_stat(0) == 0");
    }
    {   // ec_reset restores the initial globals image without recompiling
        start_base();
        const int builds = ec_stat(10);
        const int rc = ec_reset();
        check(rc == 0 && gi("a") == 1 && ec_stat(0) == 0, "ec_reset: rc 0, a back to 1, frame 0");
        check(ec_stat(10) == builds + 1, "ec_reset counts as a build");
        int64_t u = -1;
        check(dbg::read_global_field_i64("qs", 0, &u) && u == 0, "ec_reset: qs[0].u == 0");
    }
}

struct ErrCase { const char* file; const char* kind; int line; const char* msg; };

static void sec_errors() {
    section(9, "compile-error fixtures");
    static const ErrCase cases[] = {
        {"err_lex.ember", "lex", 3, "unescaped newline"},
        {"err_parse.ember", "parse", 3, "expected ';'"},
        {"err_unknown_fn.ember", "sema", 4, "unknown function"},
        {"err_arity.ember", "sema", 4, "expects 1 args"},
        {"err_two_tick.ember", "load", 4, "more than one @on_tick function"},
        {"err_reload_param.ember", "load", 2, "cannot be called by the host"},
        {"err_link.ember", "load", 1, "link is not available in the console"},
        {"err_import.ember", "parse", 1, ""},
        {"err_fstring.ember", "sema", 4, "string_"},
    };
    for (const ErrCase& c : cases) {
        cold_start_defaults();
        check(load(fx_swap_base, 1) == 0, std::string(c.file) + ": base loads");
        for (int i = 0; i < 3; ++i) ec_tick(0);
        const int a_before = int(gi("a"));
        const int builds = ec_stat(10);
        const std::string src = fixture(c.file);
        const int rc = load(src, 0);
        const auto d = diag();
        check(rc == -1, std::string(c.file) + ": load returns -1 (got " + std::to_string(rc) + ")");
        check(!d.empty() && d[0].kind == c.kind, std::string(c.file) + ": first record kind is " + c.kind + (d.empty() ? "" : " (got " + d[0].kind + ")"));
        check(!d.empty() && d[0].line == c.line, std::string(c.file) + ": first record line is " + std::to_string(c.line) + (d.empty() ? "" : " (got " + std::to_string(d[0].line) + ")"));
        if (std::string(c.kind) != "load") check(!d.empty() && d[0].col > 0, std::string(c.file) + ": col > 0");
        bool has_msg = false;
        for (const Rec& r : d) has_msg = has_msg || contains(r.msg, c.msg);
        check(has_msg, std::string(c.file) + ": a record mentions '" + c.msg + "'");
        check(ec_stat(6) == -1, std::string(c.file) + ": ec_stat(6) == -1");
        // the old program keeps running
        check(ec_stat(4) == 0 && ec_stat(10) == builds, std::string(c.file) + ": status RUNNING, same build");
        check(ec_tick(0) == 0 && ec_stat(0) == 4 && gi("a") == a_before + 1, std::string(c.file) + ": the previous program keeps ticking");
    }
    {   // one byte over the cap: ec_src_buffer refuses it; the core's own check reports it
        const size_t over = size_t(kMaxSourceBytes) + 1;
        check(ec_src_buffer(int(over)) == nullptr, "ec_src_buffer(kMaxSourceBytes + 1) returns 0");
        cold_start_defaults();
        check(load(fx_swap_base, 1) == 0, "base loads");
        const int ops_before = ec_stat(14), literal_before = ec_stat(15);
        std::string big = "// ";
        big.append(over - big.size() - 1, 'x');
        big += "\n";
        const int rc = dbg::load_source(big.data(), big.size(), 0);
        const auto d = diag();
        check(rc == -1 && !d.empty() && d[0].kind == "load" && d[0].line == 0 && contains(d[0].msg, "source too large"),
              "an over-cap source: load record at line 0 'source too large'");
        check(contains(d.empty() ? "" : d[0].msg, std::to_string(over).c_str()) && contains(d.empty() ? "" : d[0].msg, std::to_string(kMaxSourceBytes).c_str()),
              "the message names the size and the cap");
        check(ec_tick(0) == 0, "the previous program keeps ticking");
        check(ec_stat(14) == ops_before && ec_stat(15) == literal_before, "a refused load keeps the running build's compiled size");
    }
    {   // a small source must not use memory and time out of proportion to its size while it loads
        auto nested = [](int n) {
            std::string x = "0";
            for (int i = 0; i < n; ++i) x = "LL[" + x + "][0]";
            return "global LL: i64[..4][4];\n@on_tick fn tick() { let v = " + x + "; }\n";
        };
        auto defers = [](int n) {
            std::string body;
            for (int i = 0; i < n; ++i) body += "defer h(); if (g == 5) { return; }\n";
            return "global g: i64 = 0;\nfn h() { g += 1; }\n@on_tick fn tick() {\n" + body + "}\n";
        };
        cold_start_defaults();
        check(load_raw(nested(4), 1) == 0, "four nested list indexes load");
        check(load_raw(defers(20), 1) == 0, "twenty defers with early returns load");
        const auto t0 = std::chrono::steady_clock::now();
        const int rn = load_raw(nested(18), 1);
        auto d = diag();
        check(rn == -1 && !d.empty() && contains(d[0].msg, "compute the index into a local first"),
              "eighteen nested list indexes are refused with a plain message");
        const int rd = load_raw(defers(700), 1);
        d = diag();
        check(rd == -1 && !d.empty() && contains(d[0].msg, "IR instructions"), "seven hundred defers with early returns are refused for their size before the function is written out");
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        check(secs < 3.0, "both are refused within moments (" + std::to_string(secs) + " s)");
        // the limits of one expression and one function hold for the whole program, too
        auto many_nested = [](int n) {
            std::string x = "0";
            for (int i = 0; i < 6; ++i) x = "LL[" + x + "][0]";
            std::string body;
            for (int i = 0; i < n; ++i) body += "let v" + std::to_string(i) + " = " + x + ";\n";
            return "global LL: i64[..4][4];\n@on_tick fn tick() {\n" + body + "}\n";
        };
        auto many_defer_fns = [](int n) {
            std::string body, fns;
            for (int i = 0; i < 85; ++i) body += "defer h(); if (g == 5) { return; }\n";
            for (int i = 0; i < n; ++i) fns += "fn q" + std::to_string(i) + "() {\n" + body + "}\n";
            return "global g: i64 = 0;\nfn h() { g += 1; }\n" + fns + "@on_tick fn tick() { }\n";
        };
        check(load_raw(many_nested(8), 1) == 0, "eight statements with six nested list indexes load");
        check(load_raw(many_defer_fns(8), 1) == 0, "eight functions of 85 defers with early returns load");
        const int rmn = load_raw(many_nested(300), 1);
        d = diag();
        check(rmn == -1 && !d.empty() && contains(d[0].msg, "compute the inner indexes into locals first"),
              "three hundred statements with six nested list indexes are refused with a plain message");
        const int rmd = load_raw(many_defer_fns(100), 1);
        d = diag();
        check(rmd == -1 && !d.empty() && contains(d[0].msg, "IR instructions in all"), "a hundred functions of 85 defers with early returns are refused for the size of the whole cart");
        // thirty thousand globals: loading time grows with their number, not with its square
        std::string many = "@on_tick fn tick() { }\n";
        for (int i = 0; i < 30000; ++i) many += "global g" + std::to_string(i) + ": i64 = " + std::to_string(i) + ";\n";
        const auto t1 = std::chrono::steady_clock::now();
        check(load_raw(many, 1) == 0, "thirty thousand globals load");
        const double secs2 = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
        check(secs2 < 2.0, "and in moments (" + std::to_string(secs2) + " s)");
    }
    {
        const std::string tick_only = "@on_tick\nfn tick() {\n}\n";
        check(load(tick_only, 1) == 0, "the tick-only cart loads");
        const int ops_plain = ec_stat(14);
        std::string ok = tick_only + "// ";
        ok.append(size_t(kMaxSourceBytes) - ok.size() - 1, 'y');
        ok += "\n";
        check(ok.size() == size_t(kMaxSourceBytes), "source of exactly kMaxSourceBytes built");
        check(load(ok, 1) == 0, "a source of exactly kMaxSourceBytes loads");
        check(ec_stat(14) == ops_plain, "its comment adds no code ops");
    }
    {   // up to 50 error records, then one overflow record
        std::string many = "@on_tick\nfn tick() {\n";
        for (int i = 0; i < 80; ++i) many += "    nope" + std::to_string(i) + "();\n";
        many += "}\n";
        cold_start_defaults();
        const int rc = load(many, 1);
        const auto d = diag();
        check(rc == -1 && d.size() == 51, "80 errors: 50 records plus one overflow record (got " + std::to_string(d.size()) + ")");
        check(!d.empty() && d.back().kind == "load" && d.back().line == 0 && contains(d.back().msg, "30 more errors"), "overflow record '(30 more errors)'");
    }
}

static void sec_traps() {
    section(10, "trap fixtures");
    {   // out-of-bounds index on a known line
        cold_start_defaults();
        const std::string s = fixture("trap_oob.ember");
        const int line = line_of(s, "a[i] = 1;");
        check(load(s, 1) == 0, "trap_oob loads");
        check(ec_tick(0) == 0 && ec_tick(0) == 0, "ticks 1 and 2 are fine");
        const int rc = ec_tick(0);
        check(rc == 1, "tick 3 traps (rc " + std::to_string(rc) + ")");
        const auto d = diag();
        int traps = 0;
        for (const Rec& r : d)
            if (r.kind == "trap") {
                ++traps;
                check(r.line == line && line > 0, "the trap record is on line " + std::to_string(line) + " (got " + std::to_string(r.line) + ")");
                check(r.col > 0 && contains(r.msg, "@on_tick") && contains(r.msg, "bounds"), "trap record names the phase and reason: " + r.msg);
            }
        check(traps == 1, "exactly one trap record");
        check(ec_stat(11) == line, "ec_stat(11) is the trap line");
        check(ec_stat(12) == 3 && ec_stat(4) == 1, "ec_stat(12) == 3 and status TRAPPED");
        check(ec_tick(0) == 1, "the next tick returns 1");
        check(count_kind(diag(), "trap") == 1, "no new trap record");
        check(ec_resume() == 0 && ec_stat(4) == 0 && count_kind(diag(), "trap") == 0, "ec_resume clears the trap and its record");
        check(ec_tick(0) == 0, "ticking again after ec_resume (frame 4)");
        // load a fixed source after a tick trap
        cold_start_defaults();
        load(s, 1);
        ec_tick(0); ec_tick(0); ec_tick(0);
        check(ec_stat(4) == 1, "trapped again");
        const int fx = load(fixture("trap_oob_fixed.ember"), 0);
        check(fx == 1 && ec_stat(4) == 0, "a fixed source after a tick trap gives rc 1 and status 0");
        check(ec_tick(0) == 0 && count_kind(diag(), "trap") == 0, "and ticks");
    }
    {   // runaway loop
        cold_start_defaults();
        check(load(fixture("trap_loop.ember"), 1) == 0, "trap_loop loads");
        const auto t0 = std::chrono::steady_clock::now();
        const int rc = ec_tick(0);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        check(rc == 1, "while(true) traps");
        const auto d = diag();
        bool found = false;
        for (const Rec& r : d) found = found || (r.kind == "trap" && contains(r.msg, "budget exceeded"));
        check(found, "trap message says budget exceeded");
        for (const Rec& r : d)
            if (r.kind == "trap") check(r.msg == "@on_tick: budget exceeded", "trap text reads the reason once (got '" + r.msg + "')");
#ifdef __EMSCRIPTEN__
        check(ms < 3000.0, "the budget trap takes under 3 s under WASM (took " + std::to_string(ms) + " ms)");
#else
        check(ms < 200.0 * wallclock_scale(), "the budget trap takes under 200 ms, scaled under emulation (took " + std::to_string(ms) + " ms)");
#endif
        check(ec_stat(5) == 2000000 && ec_stat(1) >= 1999000, "the whole 2,000,000-unit budget was used");
        check(ec_tick(0) == 1 && count_kind(diag(), "trap") == 1, "ticking stops after the trap");
    }
    {   // unbounded recursion
        cold_start_defaults();
        check(load(fixture("trap_recursion.ember"), 1) == 0, "trap_recursion loads");
        check(ec_tick(0) == 1, "unbounded recursion traps");
        bool found = false;
        for (const Rec& r : diag()) found = found || (r.kind == "trap" && contains(r.msg, "stack overflow"));
        check(found, "trap message says stack overflow");
        ec_set_limits(0, 0, 8);   // shallower depth limit applies to the next call
        ec_resume();
        check(ec_tick(0) == 1, "still traps with max depth 8");
#ifndef __EMSCRIPTEN__
        // depth 1024 is the largest the limit can be set to; a browser's native stack may not hold that many
        // interpreted levels (the page keeps the default 256), so this runs natively only
        ec_set_limits(0, 0, 100000);   // clamped to 1024
        ec_resume();
        check(ec_tick(0) == 1, "still traps with a clamped max depth");
#endif
        ec_set_limits(0, 0, 256);
    }
    {   // native work is charged to the budget
        cold_start_defaults();
        check(load(fixture("trap_rect.ember"), 1) == 0, "trap_rect loads");
        check(ec_tick(0) == 1, "an unbounded rect(0,0,160,144) loop traps");
        bool found = false;
        for (const Rec& r : diag()) found = found || (r.kind == "trap" && contains(r.msg, "work charged by native 'rect'"));
        check(found, "trap message names native 'rect'");
        check(fb_all_valid(), "the framebuffer is still valid after the trap");
    }
    {   // trap in @entry
        cold_start_defaults();
        const std::string s = fixture("trap_entry.ember");
        const int rc = load(s, 1);
        check(rc == -2, "a trap in @entry gives load -2 (got " + std::to_string(rc) + ")");
        check(ec_stat(12) == 1 && ec_stat(4) == 1, "phase 1, status TRAPPED");
        check(ec_stat(11) == line_of(s, "a[i] = 1;"), "the entry trap line");
        check(ec_resume() == 1 && ec_stat(4) == 1, "ec_resume keeps status 1 after an @entry trap");
        check(ec_tick(0) == 1, "ticks return 1");
        // a load after an @entry trap is always a cold start
        const int rc2 = load(fixture("swap_base.ember"), 0);
        check(rc2 == 0 && ec_stat(4) == 0, "a load after an @entry trap is FRESH and clears the trap");
    }
    {   // declined @entry
        cold_start_defaults();
        const std::string s = fixture("decline_entry.ember");
        const int rc = load(s, 1);
        check(rc == -2, "@entry returning 0 gives -2 (got " + std::to_string(rc) + ")");
        check(ec_stat(4) == 2 && ec_stat(12) == 0, "status IDLE, ec_stat(12) == 0");
        const auto d = diag();
        check(error_count(d) == 0, "no blocking record");
        int warns = 0;
        for (const Rec& r : d)
            if (r.kind == "warn" && contains(r.msg, "declined to start")) {
                ++warns;
                check(r.line == line_of(s, "fn boot") && r.col > 0, "the warn record is at the entry's line");
            }
        check(warns == 1 && d.size() == 1, "exactly one warn record");
        check(ec_tick(0) == 2, "ticking an idle program returns 2");
    }
    {   // trap in @on_reload
        cold_start_defaults();
        check(load(fixture("trap_reload.ember"), 1) == 0, "trap_reload loads");
        ec_tick(0);
        const int rc = load(fixture("trap_reload.ember"), 0);
        check(rc == -2, "a trap in @on_reload gives -2 (got " + std::to_string(rc) + ")");
        check(ec_stat(12) == 2 && ec_stat(4) == 1, "phase 2, status TRAPPED");
        check(ec_resume() == 0 && ec_stat(12) == 0, "ec_resume recovers");
        check(ec_tick(0) == 0, "ticks again");
        // a fixed source loads PRESERVED after a trapped reload
        check(load(fixture("trap_reload.ember"), 0) == -2, "trap again");
        check(load(fixture("trap_reload_fixed.ember"), 0) == 1 && ec_stat(4) == 0, "a fixed @on_reload loads rc 1, status 0");
    }
    {   // ec_reset after a trap
        cold_start_defaults();
        load(fixture("trap_oob.ember"), 1);
        ec_tick(0); ec_tick(0); ec_tick(0);
        check(ec_stat(4) == 1, "trapped");
        check(ec_reset() == 0 && ec_stat(4) == 0 && ec_stat(0) == 0, "ec_reset clears a tick trap and restarts");
        check(count_kind(diag(), "trap") == 0, "no trap records after reset");
    }
}

struct SandboxCase { const char* stmt; const char* fn; };

static void sec_sandbox() {
    section(11, "sandbox");
    static const SandboxCase cases[] = {
        {"print_i64(1);", "print_i64"},
        {"file_read_bytes(\"x\");", "file_read_bytes"},
        {"let s: string = string_from_slice(\"a\");", "string_from_slice"},
        {"let h: i64 = array_new(8, 1);", "array_new"},
        {"gc_collect();", "gc_collect"},
        {"thread_spawn();", "thread_spawn"},
        {"register_routine(&f, 0);", "register_routine"},
    };
    for (const SandboxCase& c : cases) {
        const std::string src = std::string("fn f() {\n}\n@on_tick\nfn tick() {\n    ") + c.stmt + "\n}\n";
        cold_start_defaults();
        const int rc = load(src, 1);
        const auto d = diag();
        check(rc == -1, std::string(c.fn) + ": rejected (rc " + std::to_string(rc) + ")");
        bool found = false;
        for (const Rec& r : d)
            if (r.kind == "sema" && contains(r.msg, (std::string("unknown function '") + c.fn + "'").c_str())) {
                found = true;
                check(r.line == 5, std::string(c.fn) + ": reported at the call's line (got " + std::to_string(r.line) + ")");
            }
        check(found, std::string(c.fn) + ": a sema record names it as an unknown function");
    }
    {   // coroutines
        cold_start_defaults();
        const std::string s = fixture("err_yield.ember");
        const int rc = load(s, 1);
        const auto d = diag();
        check(rc == -1 && !d.empty() && d[0].kind == "load" && d[0].line == line_of(s, "fn gen") &&
                  contains(d[0].msg, "coroutines are not available on the console"),
              "err_yield: load record at gen's line");
    }
    {   // `new` and `delete`: the console has no heap; a plain load error with the line, never a crash (JIT: address 0)
        struct HeapCase { const char* file; const char* word; const char* needle; };
        const HeapCase hc[] = {{"err_new.ember", "new Node", "`new` is not available"},
                               {"err_delete.ember", "delete head", "`delete` is not available"}};
        for (const HeapCase& c : hc) {
            const std::string s = fixture(c.file);
            for (int be = 0; be <= 1; ++be) {   // 0 = JIT where there is one, 1 = interpreter
                cold_start_defaults();
                ec_set_backend(be);
                const int rc = load_raw(s, 1);
                const auto d = diag();
                check(rc == -1 && !d.empty() && d[0].kind == "load" && d[0].line == line_of(s, c.word) &&
                          contains(d[0].msg, c.needle) && contains(d[0].msg, "has no heap") && d.size() == 1,
                      std::string(c.file) + " (backend " + std::to_string(be) + "): one load record at the line, 'has no heap'");
            }
            ec_set_backend(0);
            // a hot swap to such a source keeps the running build
            cold_start_defaults();
            check(load(fx_swap_base, 1) == 0, std::string(c.file) + ": base loads");
            const int builds = ec_stat(10);
            check(load(s, 0) == -1 && ec_stat(10) == builds && ec_stat(4) == 0,
                  std::string(c.file) + ": a hot swap to it is refused, same build");
            check(ec_tick(0) == 0, std::string(c.file) + ": the previous program keeps ticking");
        }
    }
    {
        cold_start_defaults();
        const int rc = load(fixture("err_reload_param.ember"), 1);
        const auto d = diag();
        check(rc == -1 && !d.empty() &&
                  contains(d[0].msg, "@on_reload function 'r' cannot be called by the host: takes 1 parameter(s), expected 0"),
              "err_reload_param message per 2.14");
    }
    {   // a NUL byte in the source never reaches the diagnostics text
        cold_start_defaults();
        const std::string nul = std::string("@on_tick\nfn tick() {\n    cls(1);\n") + std::string(1, '\0') + " oops(;\n";
        const int rc = load(nul, 1);
        check(rc == -1, "a source with a NUL byte is rejected");
        check(size_t(ec_diag_len()) == std::strlen(ec_diag_ptr()), "diag text contains no NUL");
    }
    {   // a string global cannot allocate: a clean error, not a crash
        cold_start_defaults();
        const int rc = load("global s: string = \"hi\";\n@on_tick\nfn tick() {\n}\n", 1);
        check(rc == -1 && !diag().empty() && diag()[0].kind == "sema", "a string global is a clean sema error (rc " + std::to_string(rc) + ")");
    }
    {   // a near-1 MiB globals block loads and runs
        std::string big = "global big: i64[130000] = [";
        for (int i = 0; i < 129999; ++i) big += "0,";
        big += "0];\n@on_tick\nfn tick() {\n    big[5] += 1;\n}\n";
        cold_start_defaults();
        const int rc = load(big, 1);
        check(rc == 0, "a 1,040,000-byte globals block loads (rc " + std::to_string(rc) + ")");
        check(ec_tick(0) == 0, "and ticks cleanly");
        { int64_t bv = 0; check(dbg::read_global_field_i64("big", 40, &bv) && bv == 1, "big[5] == 1 after one tick"); }
        {
            std::string over = "global big: i64[140000] = [";
            for (int i = 0; i < 139999; ++i) over += "0,";
            over += "0];\n@on_tick\nfn tick() {\n}\n";
            check(over.size() < size_t(kMaxSourceBytes), "the 140,000-element source is under the source cap");
            cold_start_defaults();
            const int over_rc = load(over, 1);
            const auto od = diag();
            check(over_rc == -1 && !od.empty() && od[0].kind == "load" && contains(od[0].msg, "globals too large (1120000 bytes, max 1048576)"),
                  "a 1,120,000-byte globals block is refused with the globals cap record");
        }
        // sema rejects an initializer of the wrong length before the 1 MiB globals cap (defense in depth) can matter
        check(load("global big: i64[200000] = [0];\n@on_tick\nfn tick() {\n}\n", 1) == -1, "a short initializer for a huge array is a sema error");
    }
    {   // no functions
        cold_start_defaults();
        const int rc = load("// nothing here\n", 1);
        const auto d = diag();
        check(rc == -1 && !d.empty() && d[0].kind == "load" && d[0].line == 1 && d[0].col == 1 &&
                  contains(d[0].msg, "no functions in the cart"),
              "an empty cart: 'no functions in the cart' at 1:1");
        check(load("", 1) == -1, "a zero-byte source is a clean compile error");
        check(contains(diag().empty() ? "" : diag()[0].msg, "no functions"), "and says so");
    }
    {   // no @on_tick: warn + IDLE
        cold_start_defaults();
        const int rc = load("fn helper() -> i64 { return 1; }\n", 1);
        const auto d = diag();
        check(rc == 0 && ec_stat(4) == 2, "no @on_tick: loads, status IDLE");
        check(count_kind(d, "warn") == 1 && d[0].line == 0 && contains(d[0].msg, "no @on_tick function"), "the missing-@on_tick warn record");
        check(ec_tick(0) == 2, "IDLE tick returns 2");
    }
    {   // an @entry-only cart can draw a still picture
        cold_start_defaults();
        const int rc = load("@entry\nfn boot() {\n    cls(2);\n    color(12);\n    rect(10, 10, 20, 20);\n}\n", 1);
        check(rc == 0 && ec_stat(4) == 2, "@entry-only cart loads, IDLE");
        check(ec_framebuffer()[10 * 160 + 10] == 12 && ec_framebuffer()[0] == 2, "and drew its picture");
    }
}

static void sec_device() {
    section(12, "device probe");
    cold_start_defaults();
    const int rc = load(fixture("device_probe.ember"), 1);
    check(rc == 0, "device_probe loads (rc " + std::to_string(rc) + ")");
    const int32_t* s = ec_saves();
    check(s[0] == 78, "textscale(2); textw(\"LAST EMBER\") == 78 (got " + std::to_string(s[0]) + ")");
    check(s[1] == 2147483647, "save(1, 5000000000) stores 2147483647 (got " + std::to_string(s[1]) + ")");
    check(s[2] == 24, "cursor(0,0); numz(42, 6) == 24 (got " + std::to_string(s[2]) + ")");
    check(s[3] == 8, "cursor(0,0); text(\"HI\") == 8 (got " + std::to_string(s[3]) + ")");
    check(s[4] == 63, "sprite results: ok, indented ok, ragged/'g'/33 columns/id 64 rejected (mask " + std::to_string(s[4]) + ")");
    check((s[5] & 255) == 7, "after color(7); rect(-5,-5,400,400) pget(159,143) == 7");
    check((s[5] >> 8) == 12, "pal(7, 12) then pset stores 12");
    check(s[6] == 7, "rnd(0) == 0, rnd(1) == 0 and the wild-argument calls returned (mask " + std::to_string(s[6]) + ")");
    check(s[7] == 0, "slot 7 untouched");
    {
        bool mid_zero = true;
        for (int i = 8; i < 63; ++i) mid_zero = mid_zero && s[i] == 0;
        check(mid_zero, "save(64, 1) and save(-1, 1) are ignored: slots 8..62 read 0");
        check(s[63] == 7, "save(63, load(64) + 7): slot 63 is writable and load(64) == 0 (got " + std::to_string(s[63]) + ")");
        check(ec_save_count() == 64 && ember::console::kSaveSlots == 64, "ec_save_count() == 64");
    }
    check(ec_saves_dirty() == 1 && ec_saves_dirty() == 0, "ec_saves_dirty is 1 once, then 0");
    const std::string log(ec_log_ptr(), size_t(ec_log_len()));
    int lines = 0;
    for (char c : log) lines += c == '\n' ? 1 : 0;
    check(lines == 4, "four sprite rejections each added one log line (got " + std::to_string(lines) + ")");
    check(contains(log, "row 2 has 3 px, expected 2") && contains(log, "bad char 'g' (use 0-9 a-f or .)") &&
              contains(log, "id 64 out of range 0..63") && contains(log, "wider than 32"),
          "the sprite log lines use the pinned wording");
    ec_log_clear();
    check(ec_log_len() == 0, "ec_log_clear empties the log");
    check(fb_all_valid(), "framebuffer bytes <= 15 after the wild draw calls");
    // 40 tone calls in one tick queue exactly 32 records, every field in range
    check(ec_tick(0) == 0, "tick with 40 tone calls");
    check(ec_audio_count() == 32, "exactly 32 audio records (got " + std::to_string(ec_audio_count()) + ")");
    const int32_t* a = ec_audio_ptr();
    bool in_range = true;
    for (int i = 0; i < ec_audio_count(); ++i) {
        const int32_t* e = a + i * 5;
        if (e[0] < 0 || e[0] > 4 || e[1] < 20 || e[1] > 20000 || e[2] < 20 || e[2] > 20000 || e[3] < 1 || e[3] > 2000 || e[4] < 0 || e[4] > 15)
            in_range = false;
    }
    check(in_range, "every audio field is in range");
    check(a[0] == 0 && a[1] == 20 && a[2] == 20000 && a[3] == 2000 && a[4] == 15, "tone/voice clamps: wave 0, 20..20000 Hz, 2000 ms, volume 15");
    check(ec_tick(0) == 0 && ec_audio_count() == 32, "the queue is cleared and refilled every tick");
    // the queue is cleared by ec_load and ec_reset as well
    load(fixture("swap_base.ember"), 1);
    check(ec_audio_count() == 0, "ec_load clears the audio queue");
    // a trace-heavy cart fills the log once with [log full]
    cold_start_defaults();
    std::string many = "@on_tick\nfn tick() {\n    let mut i: i64 = 0;\n    while (i < 400) {\n        trace(\"a line of trace output that is rather long, long enough to fill the buffer sooner\");\n        i += 1;\n    }\n}\n";
    check(load(many, 1) == 0, "trace flood cart loads");
    ec_log_clear();
    ec_tick(0);
    ec_tick(0);
    const std::string fl(ec_log_ptr(), size_t(ec_log_len()));
    check(ec_log_len() <= 8192 && ec_log_len() > 7000, "the log buffer is capped at 8192 bytes (got " + std::to_string(ec_log_len()) + ")");
    size_t full = 0, at = 0;
    while ((at = fl.find("[log full]\n", at)) != std::string::npos) { ++full; at += 1; }
    check(full == 1 && fl.size() >= 11 && fl.compare(fl.size() - 11, 11, "[log full]\n") == 0, "'[log full]' appears once, at the end");
    ec_log_clear();
    ec_tick(0);
    check(ec_log_len() > 0, "after ec_log_clear logging resumes");
    // tracing control bytes and long lines
    cold_start_defaults();
    check(load("@on_tick\nfn tick() {\n    trace(\"tab\\there\\r\\nx\");\n    tracen(0 - 7);\n}\n", 1) == 0, "trace control bytes cart loads");
    ec_log_clear();
    ec_tick(0);
    const std::string cl(ec_log_ptr(), size_t(ec_log_len()));
    check(cl.find('\t') == std::string::npos && cl.find('\r') == std::string::npos, "tabs and CR in a trace line become spaces");
    check(contains(cl, "-7\n"), "tracen logs the decimal value");
}

// ---- depth buffer (plan_RETRO_CONSOLE 2.5 "Depth"): console/tests/fixtures/depth_probe.ember stores every reading
// in a save slot; the expected values below are worked out by hand from the per-pixel rule, not copied from a run.
// sprite rows (plan_ARM_SPEED.md P2): spr() draws whole rows when no depth mode is on; zmode(1) keeps the pixel loop (it draws the same picture and
static void sec_sprite_rows() {
    // writes only the depth buffer), so the same drawing must give the same picture, light plane and charge in both modes, edges and flips included
    uint32_t seed = 0x51ED270Bu;
    auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    auto art = [&](int w, int h, int clear_per_8) {
        std::string a;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) a += (int(rnd() % 8) < clear_per_8) ? '.' : "0123456789abcdef"[rnd() % 16];
            if (y + 1 < h) a += "\\n";
        }
        return a;
    };
    // sizes: a few that are not multiples of 8, the 16x16 of the games, the 32x32 maximum, one pixel, one row, one column
    const int dims[][2] = {{16, 16}, {5, 3}, {32, 32}, {1, 1}, {31, 1}, {1, 7}, {9, 17}, {24, 8}};
    int rounds = 0, bad = 0;
    for (int lit = 0; lit < 2; ++lit) {
        for (int variant = 0; variant < 6; ++variant) {
            std::string boot = "@entry\nfn boot() -> i64 {\n";
            for (int id = 0; id < 8; ++id)
                boot += "    sprite(\"" + art(dims[id][0], dims[id][1], variant == 1 ? 0 : (variant == 2 ? 8 : 2 + variant % 3 * 2)) + "\", " + std::to_string(id) + ");\n";
            boot += "    return 1;\n}\n";
            std::string calls = "    cls(2);\n";
            if (variant >= 3) calls += "    pal(3, 9);\n    pal(7, 1);\n    pal(15, 4);\n";
            if (lit) calls += "    light(55);\n";
            for (int i = 0; i < 90; ++i) {
                if (lit && i % 9 == 0) calls += "    light(" + std::to_string(int(rnd() % 120) - 10) + ");\n";
                const int id = int(rnd() % 8), flags = int(rnd() % 8);
                int x = int(rnd() % 230) - 50, y = int(rnd() % 210) - 50;
                if (i % 7 == 0) x = (i % 2) ? -dims[id][0] * (flags & 4 ? 2 : 1) + int(rnd() % 3) : 160 - int(rnd() % 3);   // right at an edge
                if (i % 11 == 0) y = (i % 2) ? 144 - int(rnd() % 3) : -dims[id][1] * (flags & 4 ? 2 : 1) + int(rnd() % 3);
                calls += "    spr(" + std::to_string(id) + ", " + std::to_string(x) + ", " + std::to_string(y) + ", " + std::to_string(flags) + ");\n";
            }
            std::vector<uint8_t> fb[2], lp[2];
            int units[2] = {0, 0};
            bool ran = true;
            for (int mode = 0; mode < 2; ++mode) {
                cold_start_defaults();
                const std::string src = boot + "@on_tick\nfn tick() {\n    zmode(" + std::to_string(mode) + ");\n" + calls + "}\n";
                ran = ran && load(src, 1) == 0 && ec_tick(0) == 0;
                units[mode] = ec_stat(1);
                fb[mode].assign(ec_framebuffer(), ec_framebuffer() + 160 * 144);
                if (lit && ec_display()[2] == 1) lp[mode].assign(ec_light_plane(), ec_light_plane() + 160 * 144);
            }
            ++rounds;
            if (!ran || fb[0] != fb[1] || lp[0] != lp[1] || units[0] != units[1] || (lit && lp[0].empty())) {
                ++bad;
                std::printf("sprite rows: lit=%d variant=%d ran=%d fb %s lp %s units %d vs %d\n", lit, variant, int(ran), fb[0] == fb[1] ? "same" : "DIFFER",
                            lp[0] == lp[1] ? "same" : "DIFFER", units[0], units[1]);
            }
            if (rounds == 1) check(units[0] > 2000, "sprite rows: the drawing is charged (" + std::to_string(units[0]) + " units)");
        }
    }
    check(bad == 0 && rounds == 12, "sprite rows: picture, light plane and units equal to the pixel loop in all " + std::to_string(rounds) + " scenes");
}

// spr_fit(): a sprite at any size. The picture is compared with one worked out here from the art and the rule "a pixel of the box shows the texel under its middle"
// (cut boxes, mirrors, the chessboard, palette map, camera and light included); zmode(1) takes the pixel loop and must give the same picture and charge; the own size is spr()
static void sec_sprite_fit() {
    uint32_t seed = 0x2F6E2B1u;
    auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    const int dims[][2] = {{16, 16}, {5, 3}, {32, 32}, {1, 1}, {31, 1}, {1, 7}, {9, 17}, {24, 30}};
    int bad = 0, drawn = 0;
    for (int variant = 0; variant < 6; ++variant) {
        std::string art[8], boot = "@entry\nfn boot() -> i64 {\n";
        for (int id = 0; id < 8; ++id) {
            std::string text;
            for (int y = 0; y < dims[id][1]; ++y) {
                for (int x = 0; x < dims[id][0]; ++x) art[id] += (int(rnd() % 8) < variant) ? '.' : "0123456789abcdef"[rnd() % 16];
                text += art[id].substr(size_t(y * dims[id][0]), size_t(dims[id][0])) + (y + 1 < dims[id][1] ? "\\n" : "");
            }
            boot += "    sprite(\"" + text + "\", " + std::to_string(id) + ");\n";
        }
        boot += "    return 1;\n}\n";
        std::vector<uint8_t> want(160 * 144, 2), wlp(160 * 144, 255);
        int pm[16];
        for (int i = 0; i < 16; ++i) pm[i] = i;
        const int cam_x = variant * 3 - 4, cam_y = 5 - variant * 2;
        std::string calls = "    cls(2);\n    light(35);\n    camera(" + std::to_string(cam_x) + ", " + std::to_string(cam_y) + ");\n";
        if (variant >= 3) { calls += "    pal(3, 9);\n    pal(7, 1);\n"; pm[3] = 9; pm[7] = 1; }
        int64_t area = 0;
        for (int i = 0; i < 60; ++i) {
            const int id = int(rnd() % 8), flags = int(rnd() % 4) + (i % 4 == 3 ? 8 : 0);
            int w = int(rnd() % 90) - 2, h = int(rnd() % 90) - 2, x = int(rnd() % 230) - 50, y = int(rnd() % 210) - 50;
            if (i % 10 == 0) { w = 300 + int(rnd() % 3000); h = 200 + int(rnd() % 900); x = -int(rnd() % 1500); y = -int(rnd() % 300); }   // far larger than the screen
            calls += "    spr_fit(" + std::to_string(id) + ", " + std::to_string(x) + ", " + std::to_string(y) + ", " + std::to_string(w) + ", " + std::to_string(h) + ", " + std::to_string(flags) + ");\n";
            for (int j = 0; j < h; ++j)
                for (int k = 0; k < w; ++k) {
                    const int sx = x + k - cam_x, sy = y + j - cam_y;
                    if (sx < 0 || sy < 0 || sx >= 160 || sy >= 144) continue;
                    ++area;
                    int tx = int((k + 0.5) * dims[id][0] / w), ty = int((j + 0.5) * dims[id][1] / h);
                    if (flags & 1) tx = dims[id][0] - 1 - tx;
                    if (flags & 2) ty = dims[id][1] - 1 - ty;
                    const char c = art[id][size_t(ty * dims[id][0] + tx)];
                    if (c == '.' || ((flags & 8) && ((sx + sy) & 1))) continue;       // 8: a chessboard on the screen
                    want[size_t(sy * 160 + sx)] = uint8_t(pm[c >= 'a' ? c - 'a' + 10 : c - '0']);
                    wlp[size_t(sy * 160 + sx)] = 35;
                    ++drawn;
                }
        }
        int units[2] = {0, 0};
        for (int mode = 0; mode < 2; ++mode) {
            cold_start_defaults();
            const bool ran = load(boot + "@on_tick\nfn tick() {\n    zmode(" + std::to_string(mode) + ");\n" + calls + "}\n", 1) == 0 && ec_tick(0) == 0;
            units[mode] = ec_stat(1);
            const bool same = ran && std::equal(want.begin(), want.end(), ec_framebuffer());
            bool lit = ran && ec_display()[2] == 1;
            for (size_t i = 0; lit && i < wlp.size(); ++i) lit = ec_light_plane()[i] == wlp[i];
            if (!same || !lit) { ++bad; std::printf("spr_fit: variant=%d mode=%d ran=%d picture %s light %s\n", variant, mode, int(ran), same ? "same" : "DIFFERS", lit ? "same" : "DIFFERS"); }
        }
        if (units[0] != units[1] || int64_t(units[0]) < (area >> 4) - 60) { ++bad; std::printf("spr_fit: units %d and %d for %lld pixels\n", units[0], units[1], (long long)area); }
    }
    check(bad == 0 && drawn > 100000, "spr_fit: picture, light plane and charge as worked out from the art in 6 scenes, with and without depth (" + std::to_string(drawn) + " pixels)");
    // its own size is spr, and a box without a size, a bad number and an empty sprite draw nothing
    cold_start_defaults();
    check(load("@entry\nfn boot() -> i64 {\n    sprite(\"12.4\\n5678\\n9.ab\", 3);\n    return 1;\n}\n@on_tick\nfn tick() {\n    cls(0);\n    spr(3, 10, 10, 1);\n    spr_fit(3, 30, 10, 4, 3, 1);\n"
               "    spr_fit(3, 50, 10, 0, 9, 0);\n    spr_fit(3, 50, 10, 9, -4, 0);\n    spr_fit(64, 50, 10, 9, 9, 0);\n    spr_fit(-1, 50, 10, 9, 9, 0);\n    spr_fit(7, 50, 10, 9, 9, 0);\n"
               "    let mut same: i64 = 1;\n    let mut none: i64 = 0;\n    for (let mut i: i64 = 0; i < 81; i += 1) {\n        if (i % 9 < 6 && i / 9 < 5 && pget(9 + i % 9, 9 + i / 9) != pget(29 + i % 9, 9 + i / 9)) { same = 0; }\n"
               "        if (pget(50 + i % 9, 10 + i / 9) != 0) { none += 1; }\n    }\n    save(0, same); save(1, none); save(2, pget(33, 10));\n}\n", 1) == 0 && ec_tick(0) == 0 &&
              ec_saves()[0] == 1 && ec_saves()[1] == 0 && ec_saves()[2] == 1,
          "spr_fit: a box of the sprite's own size is spr's picture; no size, a bad number or an empty sprite draws nothing");
}

static void sec_depth() {
    section(33, "depth buffer");
    auto P3 = [](int a, int b, int c) { return a + 256 * b + 65536 * c; };
    cold_start_defaults();
    ec_log_clear();
    const int rc = load(fixture("depth_probe.ember"), 1);
    check(rc == 0, "depth_probe loads (rc " + std::to_string(rc) + ")");
    const int32_t* s = ec_saves();
    int bad = 0;
    auto eq = [&](int slot, int want, const char* what) {
        if (s[slot] != want) {
            ++bad;
            check(false, std::string("depth_probe slot ") + std::to_string(slot) + " (" + what + ") == " + std::to_string(want) +
                             " (got " + std::to_string(s[slot]) + ")");
        }
    };
    // modes
    eq(0, 77, "mode 0 leaves the buffer alone");
    eq(1, 100 + 256 * 5, "mode 1 writes depth and colour");
    eq(2, 50, "mode 2 does not write depth");
    eq(3, 6, "mode 2 draws z 60 over 50");
    eq(4, 0, "mode 2 rejects z 40 over 50");
    eq(5, 16, "the rejected 4x4 rect counts 16 hidden pixels");
    eq(6, 2, "an equal depth wins in mode 3 (ties pass)");
    eq(7, 2 + 256 * 100, "z 99 over 100 is rejected and writes nothing");
    eq(8, 16, "the rejected rect counts 16 hidden pixels");
    eq(9, 7, "mode 4 draws z 50 over 100");
    eq(10, 0, "mode 4 rejects the tie");
    eq(11, 16, "mode 4 counts only the first rect");
    eq(12, 100, "mode 4 writes no depth");
    eq(13, 50 + 256 * 3, "mode 5 draws behind and writes depth");
    eq(14, 9, "mode 6 draws everywhere");
    eq(15, 16, "mode 6 counts the hidden pixels");
    eq(16, 100, "mode 6 writes no depth");
    eq(17, 0, "mode 9 leaves the colour");
    eq(18, 77, "mode 9 stamps depth");
    eq(19, 0, "zhidden is 0 after zclear");
    eq(20, 16, "zhidden keeps counting through zdepth and zmode");
    eq(21, 0, "zclear resets zhidden");
    eq(22, 16, "rectb visits its corners twice (16 visits)");
    // tents
    eq(23, P3(100, 90, 90), "tent peak and sides");
    eq(24, P3(80, 81, 99), "tent far sides");
    eq(25, P3(100, 90, 110), "ramp rising to the right");
    eq(26, P3(100, 110, 110), "V");
    eq(27, P3(100, 99, 99), "(8, 8) near the peak");
    eq(28, P3(98, 100, 99), "(8, 8) both sides");
    eq(29, P3(100, 101, 101), "(-8, -8) near the peak");
    eq(30, P3(102, 100, 101), "(-8, -8) both sides: symmetric rounding");
    eq(31, P3(255, 255, 250), "upper clamp is on the final value");
    eq(32, P3(10, 5, 0), "lower clamp");
    eq(33, P3(255, 245, 155), "an off-screen peak is not cut at the call");
    eq(34, P3(40, 40, 40), "zdepth after ztent wins");
    eq(35, P3(100, 95, 90), "ztent after zdepth wins");
    eq(36, P3(100, 95, 90), "the camera is read at draw time");
    // zsprite
    eq(37, 255, "eight rejections return 0");
    eq(38, 1, "a good map returns 1");
    eq(39, P3(100, 115, 0), "map row 0: 0 f .");
    eq(40, P3(101, 0, 102), "map row 1: 1 . 2");
    eq(41, 3 + 256 * 5, "'.' still draws its colour");
    eq(42, P3(0, 115, 100), "flip x, row 0");
    eq(43, P3(102, 0, 101), "flip x, row 1");
    eq(44, P3(101, 0, 102), "flip y, row 0");
    eq(45, P3(100, 115, 0), "flip y, row 1");
    eq(46, P3(102, 0, 101), "both flips, row 0");
    eq(47, P3(0, 115, 100), "both flips, row 1");
    eq(48, P3(100, 115, 0), "double size, top");
    eq(49, P3(101, 0, 102), "double size, bottom");
    eq(50, P3(115, 0, 0), "clipped at the left edge");
    eq(51, P3(102, 100, 115), "clipped at the left and right edges");
    eq(52, 101, "right edge, second row");
    eq(53, 33 + 256 * 1, "mode 0 ignores the map and the buffer");
    eq(54, 115, "a rejected sprite() keeps the map");
    eq(55, P3(100, 100, 100), "a successful sprite() clears the map");
    // misc
    eq(56, 0, "zget is 0 off screen");
    eq(57, 9, "zget reads the clear value");
    eq(58, 4 + 256 * 200, "cls ignores depth");
    eq(59, 0 + 256 * 7, "glyphs are depth tested");
    eq(60, 11, "the failed 'H' counts 11 hidden pixels");
    eq(61, P3(150, 150, 0), "text writes depth in mode 3");
    eq(62, 77 + 256 * 5, "zmode keeps the low four bits");
    eq(63, 1, "the entry ran to the end");
    check(bad == 0, "depth_probe: every slot matches its hand-computed value");
    const std::string log(ec_log_ptr(), size_t(ec_log_len()));
    check(log == "zsprite: id 99 out of range 0..63\n"
                 "zsprite 10: empty\n"
                 "zsprite 10: bad char 'g' (use 0-9 a-f or .)\n"
                 "zsprite 10: row 2 has 2 px, expected 3\n"
                 "zsprite 10: row 1 is wider than 32 px\n"
                 "zsprite 10: taller than 32 rows\n"
                 "zsprite 10: map is 2x2, sprite 10 is 3x2\n"
                 "zsprite 11: sprite 11 is empty\n"
                 "sprite 10: bad char 'g' (use 0-9 a-f or .)\n",
          "each rejection logs exactly one pinned line (sprite() wording unchanged); got: " + log);
    check(fb_all_valid(), "the framebuffer holds only palette indices");
    {   // len > 8192 is rejected before parsing
        cold_start_defaults();
        ec_log_clear();
        const std::string big = "@entry\nfn boot() -> i64 {\n    sprite(\"12\", 3);\n    save(0, zsprite(\"" + std::string(8193, '0') +
                                "\", 3));\n    save(1, zsprite(\"" + std::string(8192, '0') + "\", 3));\n    return 1;\n}\n@on_tick\nfn tick() {}\n";
        check(load(big, 1) == 0, "oversized map cart loads");
        const std::string l(ec_log_ptr(), size_t(ec_log_len()));
        check(ec_saves()[0] == 0 && ec_saves()[1] == 0, "8193 and 8192 byte maps are rejected");
        check(l == "zsprite 3: source too large (max 8192 bytes)\nzsprite 3: row 1 is wider than 32 px\n",
              "8193 bytes: 'source too large'; 8192 bytes passes the size check (got: " + l + ")");
    }
    {   // budget: zclear is charged like cls, and every pixel a draw touches is charged in every mode
        auto units = [&](const std::string& body) {
            cold_start_defaults();
            check(load("@on_tick\nfn tick() {\n" + body + "\n}\n", 1) == 0, "budget cart loads");
            check(ec_tick(0) == 0, "budget cart ticks");
            return ec_stat(1);
        };
        const int u_empty = units("");
        const int u_cls = units("cls(0);");
        const int u_zclear = units("zclear(0);");
        check(u_zclear == u_cls && u_zclear - u_empty >= 1440, "zclear costs like cls: " + std::to_string(u_zclear - u_empty) + " units over an empty tick");
        const int u_m0 = units("zclear(255); zdepth(0); zmode(0); color(3); rect(0, 0, 160, 144);");
        const int u_m6 = units("zclear(255); zdepth(0); zmode(6); color(3); rect(0, 0, 160, 144);");
        const int u_m2 = units("zclear(255); zdepth(0); zmode(2); color(3); rect(0, 0, 160, 144);");
        const int u_m9 = units("zclear(255); zdepth(0); zmode(9); color(3); rect(0, 0, 160, 144);");
        check(u_m0 == u_m6 && u_m0 == u_m2 && u_m0 == u_m9,
              "a full-screen rect costs the same in modes 0, 6, 2 (all rejected) and 9 (" + std::to_string(u_m0) + "/" + std::to_string(u_m6) + "/" +
                  std::to_string(u_m2) + "/" + std::to_string(u_m9) + ")");
        check(u_m0 - u_zclear >= 1440, "and the 23,040 pixels cost 1440 units");
        const int pz = units("zclear(255); zmode(0); zdepth(0); color(3); pset(5, 5, 3); line(0, 0, 100, 50); circb(80, 70, 30);");
        const int p2 = units("zclear(255); zmode(2); zdepth(0); color(3); pset(5, 5, 3); line(0, 0, 100, 50); circb(80, 70, 30);");
        check(p2 == pz, "pset, line and circb charge rejected pixels too (" + std::to_string(p2) + " vs " + std::to_string(pz) + ")");
    }
    sec_sprite_rows();
    sec_sprite_fit();
    // state: cold start clears it, a hot swap and a trap keep it
    const char* kDirty =
        "@entry\nfn boot() -> i64 {\n"
        "    if (load(0) == 0) {\n"
        "        save(0, 1);\n"
        "        zclear(77);\n        zdepth(10);\n        zmode(6);\n        color(5);\n        rect(0, 0, 4, 4);\n"
        "    } else {\n"
        "        save(1, zget(5, 5));\n        save(2, zhidden());\n        color(5);\n        rect(0, 0, 8, 8);\n        save(3, pget(1, 1));\n        save(4, zhidden());\n"
        "    }\n    return 1;\n}\n@on_tick\nfn tick() {}\n";
    {   // ec_reset is a cold start: zget, zhidden and the mode are back to 0
        cold_start_defaults();
        check(load(kDirty, 1) == 0 && ec_saves()[0] == 1, "dirty cart loads and dirties the depth state");
        check(ec_reset() == 0, "ec_reset");
        const int32_t* r = ec_saves();
        check(r[1] == 0 && r[2] == 0, "after ec_reset: zget(5, 5) == 0 and zhidden() == 0 (got " + std::to_string(r[1]) + "/" + std::to_string(r[2]) + ")");
        check(r[3] == 5 && r[4] == 0, "and zmode is 0 again: the rect draws and counts nothing (got " + std::to_string(r[3]) + "/" + std::to_string(r[4]) + ")");
    }
    {   // a forced cold load clears it as well
        cold_start_defaults();
        check(load(kDirty, 1) == 0, "dirty cart loads");
        check(load(kDirty, 1) == 0, "a FORCE_COLD reload runs the entry again");
        const int32_t* r = ec_saves();
        check(r[1] == 0 && r[2] == 0 && r[4] == 0,
              "after a forced cold load the depth state is clear (got " + std::to_string(r[1]) + "/" + std::to_string(r[2]) + "/" + std::to_string(r[4]) + ")");
    }
    {   // a hot swap keeps the mode, the pen depth, the buffer and the counter
        cold_start_defaults();
        const std::string k =
            "@entry\nfn boot() -> i64 {\n    zclear(200);\n    zdepth(10);\n    zmode(6);\n    color(5);\n    rect(0, 0, 4, 4);\n"
            "    sprite(\"12\", 3);\n    zsprite(\"5.\", 3);\n    zdepth(90);\n    return 1;\n}\n"
            "@on_tick\nfn tick() {\n    save(1, zget(5, 5));\n    save(2, zhidden());\n    rect(10, 10, 2, 2);\n    save(3, zhidden());\n"
            "    zclear(0);\n    zmode(3);\n    spr(3, 20, 20, 0);\n    save(4, zget(20, 20));\n}\n";
        check(load(k, 1) == 0, "swap cart loads");
        check(load(k + "// v2\n", 0) == 1, "an identical hot swap");
        check(ec_tick(0) == 0, "tick after the swap");
        const int32_t* r = ec_saves();
        check(r[1] == 200 && r[2] == 16 && r[3] == 20,
              "the swap kept the buffer (200), the counter (16) and the mode (the 2x2 rect counted 4 more): " + std::to_string(r[1]) + "/" +
                  std::to_string(r[2]) + "/" + std::to_string(r[3]));
        check(r[4] == 95, "and the pen depth (90) and the depth map (+5): the sprite stamped 95, not 5 or 90 (got " + std::to_string(r[4]) + ")");
    }
    {   // a trap keeps it too: the tick after ec_resume runs against the same depth state
        cold_start_defaults();
        const std::string t =
            "global a: i64[4] = [1, 2, 3, 4];\n@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() {\n"
            "    if (load(0) == 0) {\n        save(0, 1);\n        zclear(66);\n        zdepth(10);\n        zmode(6);\n        color(5);\n        rect(0, 0, 4, 4);\n"
            "        sprite(\"12\", 3);\n        zsprite(\"5.\", 3);\n        zdepth(90);\n"
            "        let i: i64 = 100 + frame();\n        a[i] = 1;\n    } else {\n        save(1, zget(5, 5));\n        save(2, zhidden());\n"
            "        zclear(0);\n        zmode(3);\n        spr(3, 20, 20, 0);\n        save(3, zget(20, 20));\n    }\n}\n";
        check(load(t, 1) == 0, "trap cart loads");
        check(ec_tick(0) == 1 && ec_stat(4) == 1, "the first tick traps");
        check(ec_resume() == 0 && ec_tick(0) == 0, "ec_resume, then the next tick runs");
        check(ec_saves()[1] == 66 && ec_saves()[2] == 16,
              "the trap kept the buffer and the counter (got " + std::to_string(ec_saves()[1]) + "/" + std::to_string(ec_saves()[2]) + ")");
        check(ec_saves()[3] == 95, "and the pen depth and the depth map: the sprite stamped 95 (got " + std::to_string(ec_saves()[3]) + ")");
    }
}

// ------------------------------------------------------------------ display (plan_DISPLAY.md 1.1, 2, 11.1)
static void sec_display() {
    section(34, "display: backlight and ec_display");
    auto disp = [] { return ec_display(); };
    auto lvl = [&] { return int(disp()[1]); };
    // the block, before this section touches anything: stable pointer, layout 1, backlight 100 on a cold start
    const uint8_t* const blk = ec_display();
    check(blk != nullptr && blk == ec_display(), "ec_display returns one stable pointer");
    cold_start_defaults();
    check(load("@on_tick\nfn tick() {}\n", 1) == 0, "an empty cart loads cold");
    {
        bool zeros = true;
        for (int i = 3; i < 16; ++i) zeros = zeros && blk[i] == 0;
        check(blk[0] == 1 && blk[1] == 100 && blk[2] == 0 && zeros, "a cold start: {1, 100, 0, 0 ...}");
    }
    // clamps and the last value in a tick wins
    const std::string probe = fixture("display_probe.ember");
    auto run_level = [&](int64_t v) {
        ec_saves()[0] = int32_t(v);
        return ec_tick(0);
    };
    cold_start_defaults();
    check(load(probe, 1) == 0, "display_probe loads");
    ec_saves()[0] = -9999;
    check(ec_tick(0) == 0 && lvl() == 100, "a tick with no backlight call leaves 100");
    check(run_level(-5) == 0 && lvl() == 0, "backlight(-5) -> 0");
    check(run_level(250) == 0 && lvl() == 100, "backlight(250) -> 100");
    check(run_level(37) == 0 && lvl() == 37, "backlight(37) -> 37");
    check(run_level(0) == 0 && lvl() == 0, "backlight(0) -> 0");
    check(run_level(100) == 0 && lvl() == 100, "backlight(100) -> 100");
    check(run_level(-2147483647) == 0 && lvl() == 0, "a huge negative level clamps to 0");
    check(run_level(2147483647) == 0 && lvl() == 100, "a huge level clamps to 100");
    {   // the last call in a tick wins
        cold_start_defaults();
        check(load("@on_tick\nfn tick() {\n    backlight(20);\n    backlight(80);\n    backlight(40);\n}\n", 1) == 0 && ec_tick(0) == 0 && lvl() == 40,
              "the last backlight call in a tick wins");
    }
    // the framebuffer is untouched by the backlight
    {
        cold_start_defaults();
        check(load(probe, 1) == 0, "display_probe loads (framebuffer run)");
        ec_saves()[0] = -9999;
        check(ec_tick(0) == 0, "tick without a call");
        const int h0 = ec_stat(3);
        const int p0 = ec_saves()[1];
        ec_saves()[0] = 30;
        check(ec_tick(0) == 0, "tick with backlight(30)");
        check(ec_stat(3) == h0 && int(ec_saves()[1]) == p0, "the frame hash and pget are the same with and without backlight");
        check(p0 == 9 + 256 * 12, "and pget returns the stored indices (9 and 12)");
    }
    // charge parity: 1000 backlight calls cost what 1000 zmode calls cost
    {
        auto units = [&](const char* call) {
            cold_start_defaults();
            const std::string body = std::string("@on_tick\nfn tick() {\n    let mut i: i64 = 0;\n    while (i < 1000) {\n        ") + call + ";\n        i += 1;\n    }\n}\n";
            check(load(body, 1) == 0 && ec_tick(0) == 0, std::string("charge cart loads and ticks: ") + call);
            return ec_stat(1);
        };
        const int ub = units("backlight(50)"), uz = units("zmode(0)");
        check(ub == uz && ub > 0, "1000 backlight calls cost the same as 1000 zmode calls (" + std::to_string(ub) + " vs " + std::to_string(uz) + ")");
    }
    // lifecycle
    const char* kSet = "@entry\nfn boot() -> i64 {\n    backlight(42);\n    return 1;\n}\n@on_tick\nfn tick() {}\n";
    {   // a hot swap keeps the value, then @on_reload runs; FORCE_COLD restores 100
        cold_start_defaults();
        check(load(kSet, 1) == 0 && lvl() == 42, "the entry set 42");
        check(load("@on_tick\nfn tick() {\n    cls(1);\n}\n", 0) == 1 && lvl() == 42, "a hot swap with no backlight call keeps 42");
        check(load("@on_tick\nfn tick() {}\n", 1) == 0 && lvl() == 100, "FORCE_COLD restores 100");
    }
    {   // a failed compile leaves the old program and the value alone
        cold_start_defaults();
        check(load(kSet, 1) == 0 && lvl() == 42, "kept 42");
        check(load("@on_tick\nfn tick() { backlight(; }\n", 0) == -1 && lvl() == 42, "a failed compile leaves the value untouched");
        check(ec_tick(0) == 0, "and the old program still ticks");
    }
    {   // a trap keeps it, ec_resume keeps it, ec_reset restores it (a crash then Reset is a cold start)
        cold_start_defaults();
        const std::string t =
            "global a: i64[4] = [1, 2, 3, 4];\n@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() {\n"
            "    if (frame() == 1) {\n        backlight(33);\n        let i: i64 = 100 + frame();\n        a[i] = 1;\n    }\n}\n";
        check(load(t, 1) == 0, "trap cart loads");
        check(ec_tick(0) == 1 && ec_stat(4) == 1 && lvl() == 33, "the trap keeps the value written before it");
        check(ec_resume() == 0 && lvl() == 33, "ec_resume keeps it");
        check(ec_reset() == 0 && lvl() == 100, "ec_reset restores 100");
    }
    {   // a reset on a running cart: back to 100
        cold_start_defaults();
        check(load(probe, 1) == 0, "probe loads");
        check(run_level(42) == 0 && lvl() == 42, "the tick set 42");
        check(ec_reset() == 0 && lvl() == 100, "ec_reset on a running cart restores 100 (the entry does not set it)");
    }
    // shapes, and the selector that stays unused
    check(ec_stat(17) == 0, "ec_stat(17) is still 0 (no selector for the display block)");
    check(load("@on_tick\nfn tick() { let x: i64 = backlight(5); }\n", 1) == -1, "backlight returns void");
    check(load("@on_tick\nfn tick() { backlight(1, 2); }\n", 1) == -1, "backlight takes one argument");
    check(load("@on_tick\nfn tick() { backlight(); }\n", 1) == -1, "backlight takes exactly one argument");
    // the FX-off picture: lit.hpp equals the vectors file (the same file the JS test checks)
    {
        std::string vj;
        check(read_file(g_repo + "/console/tests/display_lut_vectors.json", &vj), "display_lut_vectors.json is readable");
        const size_t key = vj.find("\"soft:0\"");
        check(key != std::string::npos, "the vectors hold soft:0");
        const size_t rows = vj.find("\"rows\"", key);
        int compared = 0, bad = 0;
        const uint8_t* pal = ec_palette_rgba();
        static const int kRows[] = {0, 1, 30, 55, 100};
        for (int r : kRows) {
            const std::string k = "\"" + std::to_string(r) + "\": \"";
            const size_t at = vj.find(k, rows);
            if (at == std::string::npos) { ++bad; continue; }
            const std::string hexs = vj.substr(at + k.size(), 128);   // 16 colours x 4 bytes x 2 hex digits
            for (int i = 0; i < 16; ++i) {
                uint8_t o[3];
                ember::console::lit::rgb(pal, i, r, o);
                for (int c = 0; c < 3; ++c) {
                    const int want = int(std::strtol(hexs.substr(size_t(i) * 8 + size_t(c) * 2, 2).c_str(), nullptr, 16));
                    ++compared;
                    if (o[c] != want) ++bad;
                }
            }
        }
        check(compared == 5 * 48 && bad == 0, "lit.hpp rows 0, 1, 30, 55, 100 equal the LUT vectors (" + std::to_string(compared) + " bytes, " + std::to_string(bad) + " bad)");
        uint8_t o[3];
        ember::console::lit::rgb(pal, 7, 100, o);
        check(o[0] == pal[28] && o[1] == pal[29] && o[2] == pal[30], "level 100 is the palette byte for byte");
        ember::console::lit::rgb(pal, 7, 0, o);
        check(o[0] == 0 && o[1] == 0 && o[2] == 0, "level 0 is black");
    }
    // lit::frame (what --dump-lit writes) on a plane-on frame at backlight 30 against the same vector rows: a pixel
    // under light(100) reads row 100, light(55) row 55, ambient row 30, and the
    // k x k scaling repeats the pixel
    {
        cold_start_defaults();
        check(load("@on_tick\nfn tick() {\n    backlight(30);\n    cls(0);\n    color(7);\n    light(100);\n    rect(10, 10, 8, 8);\n"
                   "    light(55);\n    color(13);\n    rect(30, 10, 8, 8);\n    light(0 - 1);\n    color(10);\n    rect(50, 10, 8, 8);\n}\n", 1) == 0 &&
                  ec_tick(0) == 0 && lvl() == 30 && ec_display()[2] == 1, "the lit-frame cart runs: backlight 30, plane on");
        std::string vj;
        read_file(g_repo + "/console/tests/display_lut_vectors.json", &vj);
        const size_t rows = vj.find("\"rows\"", vj.find("\"soft:0\""));
        const auto vrow = [&](int r, int idx, uint8_t o[3]) {
            const std::string k = "\"" + std::to_string(r) + "\": \"";
            const size_t at = vj.find(k, rows);
            const std::string hexs = at == std::string::npos ? std::string(128, '0') : vj.substr(at + k.size(), 128);
            for (int c = 0; c < 3; ++c) o[c] = uint8_t(std::strtol(hexs.substr(size_t(idx) * 8 + size_t(c) * 2, 2).c_str(), nullptr, 16));
        };
        const int k = 3, w = ec_width(), h = ec_height();
        std::vector<uint8_t> img(size_t(w) * k * size_t(h) * k * 3);
        ember::console::lit::frame(ec_framebuffer(), ec_palette_rgba(), ec_light_plane(), lvl(), w, h, k, img.data());
        const auto at = [&](int x, int y, int dx, int dy, uint8_t o[3]) {
            const uint8_t* p = &img[(size_t(y * k + dy) * size_t(w * k) + size_t(x * k + dx)) * 3];
            o[0] = p[0]; o[1] = p[1]; o[2] = p[2];
        };
        uint8_t got[3], want[3];
        at(12, 12, 1, 2, got); vrow(100, 7, want);
        check(std::memcmp(got, want, 3) == 0, "lit::frame: light(100) pixels read vector row 100 at backlight 30");
        at(32, 12, 0, 0, got); vrow(55, 13, want);
        check(std::memcmp(got, want, 3) == 0, "lit::frame: light(55) pixels read vector row 55");
        at(52, 12, 2, 1, got); vrow(30, 10, want);
        check(std::memcmp(got, want, 3) == 0, "lit::frame: ambient pixels read the backlight row (30)");
        at(100, 100, 1, 1, got);
        check(ec_light_plane()[100 * w + 100] == 255, "the cls before the first light() left 255 at an untouched pixel");
        vrow(30, 0, want);
        check(std::memcmp(got, want, 3) == 0, "lit::frame: an ambient background pixel reads row 30 of index 0");
        // k x k scaling: the 9 sub-pixels of one game pixel are equal
        bool same = true;
        uint8_t first[3];
        at(12, 12, 0, 0, first);
        for (int dy = 0; dy < k; ++dy)
            for (int dx = 0; dx < k; ++dx) { uint8_t o[3]; at(12, 12, dx, dy, o); same = same && std::memcmp(o, first, 3) == 0; }
        check(same, "lit::frame scales each game pixel to a k x k block");
        // the plane vector (the same cells the JS test checks): pixel_level + rgb give each expected colour
        {
            const auto ints = [&](const char* key, std::vector<int>* out) {
                size_t at = vj.find(std::string("\"") + key + "\": [", vj.find("\"plane\": {"));
                if (at == std::string::npos) return false;
                at = vj.find('[', at) + 1;
                const size_t end = vj.find(']', at);
                for (size_t i = at; i < end;) {
                    while (i < end && (vj[i] < '0' || vj[i] > '9')) ++i;
                    if (i >= end) break;
                    out->push_back(int(std::strtol(vj.c_str() + i, nullptr, 10)));
                    while (i < end && vj[i] >= '0' && vj[i] <= '9') ++i;
                }
                return true;
            };
            std::vector<int> pfb, ppl;
            const size_t pk = vj.find("\"plane\": {");
            const bool parsed = ints("fb", &pfb) && ints("plane", &ppl) && pk != std::string::npos;
            const size_t lk = parsed ? vj.find("\"level\": ", pk) : std::string::npos;
            const int plevel = lk == std::string::npos ? -1 : int(std::strtol(vj.c_str() + lk + 9, nullptr, 10));
            const size_t rk = parsed ? vj.find("\"rgb\": [", pk) : std::string::npos;
            int bad = 0;
            std::vector<uint8_t> plane(pfb.size());
            for (size_t i = 0; i < ppl.size(); ++i) plane[i] = uint8_t(ppl[i]);
            // the i-th quoted rgb string
            std::vector<std::string> rgbs;
            if (rk != std::string::npos) {
                size_t i = rk + 8;
                const size_t end = vj.find(']', i);
                while (i < end) {
                    const size_t a1 = vj.find('"', i);
                    if (a1 == std::string::npos || a1 >= end) break;
                    const size_t a2 = vj.find('"', a1 + 1);
                    rgbs.push_back(vj.substr(a1 + 1, a2 - a1 - 1));
                    i = a2 + 1;
                }
            }
            check(parsed && plevel == 30 && pfb.size() == ppl.size() && rgbs.size() == pfb.size() && pfb.size() > 8, "the plane vector parses (" + std::to_string(pfb.size()) + " cells, level " + std::to_string(plevel) + ")");
            for (size_t i = 0; i < pfb.size() && i < rgbs.size(); ++i) {
                uint8_t o[3];
                ember::console::lit::rgb(ec_palette_rgba(), pfb[i], ember::console::lit::pixel_level(plane.data(), int(i), plevel), o);
                char hx[8];
                std::snprintf(hx, sizeof hx, "%02x%02x%02x", o[0], o[1], o[2]);
                if (rgbs[i] != hx) ++bad;
            }
            check(bad == 0, "lit::pixel_level + lit::rgb equal the plane vector (" + std::to_string(bad) + " cells differ)");
        }
        // the console_run display line, pinned
        const uint8_t blk[16] = {1, 100, 0};
        const uint8_t b37[16] = {1, 37, 0};
        const uint8_t bpl[16] = {1, 60, 1};
        check(ember::console::lit::display_line(5, blk, 0).empty(), "display line: not printed at the default block");
        check(ember::console::lit::display_line(2, b37, 0) == "display t=2 bl=37 plane=0", "display line: 'display t=2 bl=37 plane=0'");
        check(ember::console::lit::display_line(9, bpl, 0xf2b7a6u) == "display t=9 bl=60 plane=1 lp_fnv=00f2b7a6", "display line: the plane form carries lp_fnv");
        const uint8_t pl_default[16] = {1, 100, 1};
        check(ember::console::lit::display_line(1, pl_default, 0x1u) == "display t=1 bl=100 plane=1 lp_fnv=00000001", "display line: plane on at backlight 100 still prints");
    }
    cold_start_defaults();
}

static void sec_input() {
    section(13, "input");
    cold_start_defaults();
    check(load(fixture("input_probe.ember"), 1) == 0, "input_probe loads");
    const int seq[4] = {16, 16, 0, 16};
    for (int t = 0; t < 4; ++t) check(ec_tick(seq[t]) == 0, "tick");
    check(ec_saves()[0] == 9, "btnp(4) is true exactly on ticks 1 and 4 (mask " + std::to_string(ec_saves()[0]) + ")");
    check(ec_saves()[1] == 11, "btn(4) is held on ticks 1, 2 and 4 (mask " + std::to_string(ec_saves()[1]) + ")");
    check(ec_saves()[2] == 0, "btn/btnp outside 0..7 are false");
    // only the low 8 bits are latched
    cold_start_defaults();
    load(fixture("input_probe.ember"), 1);
    ec_tick(0x100 | 16);
    check(ec_saves()[0] == 1, "tick latches buttons & 0xFF");
}

static void sec_lambda() {
    section(14, "no GC needed");
    cold_start_defaults();
    check(load(fixture("lambda.ember"), 1) == 0, "lambda fixture loads");
    bool ok = true;
    for (int i = 0; i < 10; ++i) ok = ok && ec_tick(0) == 0;
    check(ok, "10 ticks with a local lambda and an &fn handle call, no trap");
    check(gi("total") == 225, "the lambda computed the expected total (got " + std::to_string(gi("total")) + ")");
}

static void sec_math() {
    section(15, "ext_math smoke");
    cold_start_defaults();
    const int rc = load(fixture("ext_math_all.ember"), 1);
    check(rc == 0, "ext_math_all loads (rc " + std::to_string(rc) + ")");
    if (rc != 0) for (const Rec& r : diag()) std::printf("  %s %d:%d %s\n", r.kind.c_str(), r.line, r.col, r.msg.c_str());
    bool ok = true;
    for (int i = 0; i < 3; ++i) ok = ok && ec_tick(0) == 0;
    check(ok, "every ext_math native called once, no trap");
    check(gi("acc") != -123456789 && gi("acc") > 0, "the accumulated result is positive (got " + std::to_string(gi("acc")) + ")");
}

static void sec_consts() {
    section(43, "consts built from consts");
    cold_start_defaults();
    const int rc = load(fixture("const_from_const.ember"), 1);
    check(rc == 0, "const_from_const loads (rc " + std::to_string(rc) + ")");
    check(diag().empty(), "const_from_const has zero diagnostics");
    check(ec_tick(0) == 0, "const_from_const ticks");
    const std::pair<const char*, int64_t> expected[] = {{"A", 3}, {"B", 4}, {"C", 12}, {"B5", 3}, {"B6", 12}, {"B7", 8}, {"BUTTON_X", 30}, {"seen", 30}};
    for (const auto& e : expected)
        check(gi(e.first) == e.second, std::string("const ") + e.first + " == " + std::to_string(e.second) + " (got " + std::to_string(gi(e.first)) + ")");
    cold_start_defaults();
    check(load("const A: i64 = B;\nconst B: i64 = A;\n@on_tick\nfn tick() { }\n", 1) == -1, "a const cycle fails to load");
    const auto d = diag();
    check(!d.empty() && contains(d[0].msg.c_str(), "depends on itself") && d[0].line == 1, "the cycle error names the const and its line");
}

static void sec_abi() {
    section(17, "ABI bounds");
    check(ec_abi_version() == 1 && ec_width() == 160 && ec_height() == 144, "version 1, 160 x 144");
    check(ec_display() != nullptr && ec_display() == ec_display() && ec_display()[0] == 1 &&
              ec_light_plane() != nullptr && ec_light_plane() == ec_light_plane() && ec_light_plane() != ec_display(),
          "ec_display (layout 1) and ec_light_plane are stable, distinct pointers");
    check(ec_src_buffer(-1) == nullptr, "ec_src_buffer(-1) is null");
    check(ec_src_buffer(kMaxSourceBytes + 1) == nullptr, "ec_src_buffer(kMaxSourceBytes + 1) is null");
    check(ec_src_buffer(0) != nullptr, "ec_src_buffer(0) is not null");
    check(ec_src_buffer(kMaxSourceBytes) != nullptr, "ec_src_buffer(kMaxSourceBytes) is not null");
    cold_start_defaults();
    check(load(fx_swap_base, 1) == 0, "base loads");
    char* p = ec_src_buffer(16);
    check(p != nullptr, "ec_src_buffer(16)");
    check(ec_load(17, 0) == -1 && !diag().empty() && diag()[0].kind == "load" && contains(diag()[0].msg, "bad source length"),
          "ec_load(len > buffer) gives -1 with 'bad source length'");
    check(ec_load(-1, 0) == -1, "ec_load(-1) gives -1");
    check(ec_tick(0) == 0, "the program is unharmed");
    p = ec_src_buffer(0);
    check(p != nullptr && ec_load(0, 0) == -1 && contains(diag().empty() ? "" : diag()[0].msg, "no functions"),
          "an emptied editor loads and reports 'no functions in the cart'");
    check(ec_cart_name_ptr(-1)[0] == 0 && ec_cart_name_len(-1) == 0 && ec_cart_src_len(-1) == 0 && ec_cart_src_ptr(-1)[0] == 0,
          "ec_cart_* with index -1: empty");
    const int n_carts = ec_cart_count();
    check(ec_cart_name_ptr(n_carts)[0] == 0 && ec_cart_name_len(n_carts) == 0 && ec_cart_src_len(n_carts) == 0 && ec_cart_src_ptr(n_carts)[0] == 0,
          "ec_cart_* with index ec_cart_count(): empty");
    check(ec_cart_name_len(1000000) == 0 && ec_cart_src_len(0x7fffffff) == 0 && ec_cart_name_len(-0x7fffffff) == 0,
          "ec_cart_* with huge indices: empty");
    check(ec_stat(-1) == 0 && ec_stat(17) == 0 && ec_stat(1000000) == 0 && ec_stat(0x7fffffff) == 0, "ec_stat of an unknown selector is 0");
    ec_set_limits(-5, 0, -1);
    check(ec_stat(5) == 2000000, "ec_set_limits keeps a value <= 0");
    ec_set_limits(1234, 0, 0);
    check(ec_stat(5) == 1234, "ec_set_limits changes the tick budget");
    ec_set_limits(0x7fffffff, 0, 0);
    check(ec_stat(5) == 0x7fffffff, "a large tick budget is accepted");
    ec_set_limits(2000000, 10000000, 256);
    const uint8_t* pal = ec_palette_rgba();
    static const uint8_t kPal[16][3] = {{0x0b,0x0e,0x14},{0x15,0x1b,0x27},{0x21,0x2a,0x3a},{0x32,0x3e,0x53},{0x4b,0x5a,0x70},
        {0x71,0x81,0x9a},{0xa5,0xb2,0xc4},{0xdd,0xe5,0xee},{0x3e,0x13,0x16},{0x8e,0x1d,0x19},{0xd4,0x40,0x1c},{0xf4,0x7b,0x1b},
        {0xff,0xb5,0x3d},{0xff,0xe3,0x8b},{0xff,0xf8,0xe7},{0x4b,0x9b,0xc9}};
    bool pal_ok = true;
    for (int i = 0; i < 16; ++i)
        pal_ok = pal_ok && pal[4 * i] == kPal[i][0] && pal[4 * i + 1] == kPal[i][1] && pal[4 * i + 2] == kPal[i][2] && pal[4 * i + 3] == 255;
    check(pal_ok, "the palette bytes equal 2.2");
    // seeds: the same seed gives the same first frame; a different seed differs
    const std::string probe = "@on_tick\nfn tick() {\n    cls(0);\n    let mut i: i64 = 0;\n    while (i < 200) { color(1 + rnd(14)); pset(rnd(160), rnd(144), 1 + rnd(14)); i += 1; }\n}\n";
    auto frame_for = [&](int seed) {
        ec_set_seed(seed);
        load(probe, 1);
        ec_tick(0);
        return fnv_fb();
    };
    const uint32_t f1 = frame_for(12345), f2 = frame_for(12345), f3 = frame_for(54321);
    check(f1 == f2 && f1 != f3, "ec_set_seed: same seed same frame, different seed different frame");
    ec_set_seed(0);
    load(probe, 1);
    ec_tick(0);
    check(ec_stat(4) == 0, "seed 0 falls back to 0x12345678");
    ec_set_seed(0xC0FFEE);
}

// ------------------------------------------------------------------ HOMEFIRE sections 18-25 (plan_CART2_LIFESIM 5.1)
static int64_t ga(const char* name, int i) {
    int64_t v = -123456789;
    if (!dbg::read_global_field_i64(name, int64_t(8) * i, &v)) return -123456789;
    return v;
}
static std::string hx(uint32_t v) { char b[16]; std::snprintf(b, sizeof b, "%08x", v); return b; }
static std::string num(int64_t v) { return std::to_string((long long)v); }

// Stick input (plan_CONSOLE_STICKS 9.1): stick(n, axis), buttons 8..13, ec_tick_ex. The probe cart records every read.
static int64_t pax(int n, int a) { return ga("g_ax", n * 3 + a); }
static void sec_sticks() {
    section(47, "sticks");
    cold_start_defaults();
    check(load(fixture("stick_probe.ember"), 1) == 0, "stick_probe loads");
    // (a) exact values
    check(ec_tick_ex(0, 100, -50, 127, -127) == 0, "ec_tick_ex runs");
    check(pax(0, 0) == 100 && pax(0, 1) == -50 && pax(1, 0) == 127 && pax(1, 1) == -127,
          "(a) stick values are exact (" + num(pax(0, 0)) + "," + num(pax(0, 1)) + "," + num(pax(1, 0)) + "," + num(pax(1, 1)) + ")");
    // (b) clamp
    ec_tick_ex(0, -128, 500, -500, 127);
    check(pax(0, 0) == -127 && pax(0, 1) == 127 && pax(1, 0) == -127 && pax(1, 1) == 127,
          "(b) -128, 500 and -500 clamp to -127, 127 and -127 (" + num(pax(0, 0)) + "," + num(pax(0, 1)) + "," + num(pax(1, 0)) + ")");
    // (c) out-of-range stick and axis numbers read 0
    ec_tick_ex(0, 9, 9, 9, 9);
    check(pax(2, 0) == 0 && pax(2, 1) == 0 && pax(0, 2) == 0 && pax(1, 2) == 0 && pax(2, 2) == 0, "(c) stick(2, a) and stick(n, 2) are 0");
    {
        cold_start_defaults();
        const std::string src =
            "global r: i64[3] = [7, 7, 7];\n@on_tick\nfn tick() { r[0] = stick(0 - 1, 0); r[1] = stick(0, 0 - 1); r[2] = stick(100, 100); }\n";
        check(load(src, 1) == 0, "(c) negative-index probe loads");
        ec_tick_ex(0, 50, 50, 50, 50);
        check(ga("r", 0) == 0 && ga("r", 1) == 0 && ga("r", 2) == 0, "(c) stick(-1, 0), stick(0, -1) and stick(100, 100) are 0");
    }
    // (d) buttons 8..13 held and pressed, per bit, the same edges as sec_input's A sequence (16, 16, 0, 16)
    for (int bit = 8; bit <= 13; ++bit) {
        cold_start_defaults();
        load(fixture("stick_probe.ember"), 1);
        const int v = 1 << bit;
        const int seq[4] = {v, v, 0, v};
        const int64_t want_press[4] = {v, 0, 0, v}, want_held[4] = {v, v, 0, v};
        bool ok = true;
        for (int t = 0; t < 4; ++t) {
            ec_tick_ex(seq[t], 0, 0, 0, 0);
            ok = ok && gi("g_press") == want_press[t] && gi("g_held") == want_held[t];
        }
        check(ok, "(d) bit " + num(bit) + " btn and btnp edges (16, 16, 0, 16 pattern)");
    }
    // (e) bits 14..19 (the physical D-pad and the stick clicks) are latched; bits 20 and up are not
    cold_start_defaults();
    load(fixture("stick_probe.ember"), 1);
    ec_tick_ex(0x100000 | 0x200000 | 1, 0, 0, 0, 0);
    check(gi("g_held") == 1 && gi("g_press") == 1, "(e) bits 20 and 21 give btn false (held " + num(gi("g_held")) + ")");
    ec_tick_ex(0x4000 | 0x8000 | 0x40000 | 0x80000 | 1, 0, 0, 0, 0);
    check(gi("g_held") == (0x4000 | 0x8000 | 0x40000 | 0x80000 | 1) && gi("g_press") == (0x4000 | 0x8000 | 0x40000 | 0x80000), "(e) the D-pad bits 14, 15 and the stick clicks 18, 19 reach the cart (held " + num(gi("g_held")) + ")");
    // (f) ec_tick latches buttons & 0xFF and zeroes the axes
    ec_tick_ex(0, 60, 60, 60, 60);
    check(pax(0, 0) == 60, "(f) axes set by ec_tick_ex");
    ec_tick(0x100 | 16);
    check(gi("g_held") == 16 && pax(0, 0) == 0 && pax(0, 1) == 0 && pax(1, 0) == 0 && pax(1, 1) == 0,
          "(f) ec_tick latches buttons & 0xFF and zeroes the axes (held " + num(gi("g_held")) + ")");
    // (g) cold start zeroes the axes, a hot swap keeps them
    ec_tick_ex(0, 11, 22, 33, 44);
    {
        const int8_t* ax = ember::console::device().axes;
        check(ax[0] == 11 && ax[1] == 22 && ax[2] == 33 && ax[3] == 44, "(g) the device holds the latched axes");
        check(load(fixture("stick_probe.ember"), 0) == 1, "(g) the same source hot swaps (PRESERVED)");
        check(ax[0] == 11 && ax[1] == 22 && ax[2] == 33 && ax[3] == 44, "(g) a hot swap keeps the axes");
        check(ec_reset() == 0, "(g) ec_reset");
        check(ax[0] == 0 && ax[1] == 0 && ax[2] == 0 && ax[3] == 0, "(g) a cold start zeroes the axes");
    }
    // (h) validate_native_shapes and the exact native list (with "stick") are pinned in section 1
    // (i) determinism: one 60-tick axis script gives the same frame on two runs (and the pinned FNV on both backends)
    {
        uint32_t f[2] = {0, 0};
        for (int run = 0; run < 2; ++run) {
            cold_start_defaults();
            load(fixture("stick_probe.ember"), 1);
            for (int t = 0; t < 60; ++t) ec_tick_ex((t * 37) & 0x3FFF, (t * 7) % 255 - 127, (t * 13) % 255 - 127, 127 - t * 3, t * 4 - 120);
            f[run] = fnv_fb();
        }
        check(f[0] == f[1], "(i) the same 60-tick axis script gives the same frame twice");
        check(f[0] == 0x1ab4e0feu, "(i) the 60-tick axis script frame FNV is the pinned value (got " + hx(f[0]) + ")");
    }
    // (j) input never touches saves
    {
        cold_start_defaults();
        load(fixture("stick_probe.ember"), 1);
        (void)ec_saves_dirty();
        int32_t before[ember::console::kSaveSlots];
        std::memcpy(before, ec_saves(), sizeof before);
        for (int t = 0; t < 60; ++t) ec_tick_ex(0x3FFF & (t * 977), 127 - t * 4, t * 4 - 127, -127 + t, 127 - t);
        check(ec_saves_dirty() == 0 && std::memcmp(before, ec_saves(), sizeof before) == 0, "(j) full-range input leaves the saves untouched and clean");
    }
}

// ------------------------------------------------------------------ per-game palettes (plan_CART_PALETTES 1, 8.2)
// Expected values come from console/tests/palette_vectors.json, written by tools/palette_vectors.py (an independent
// pure-Python reading of the rules), so the core is not checked against itself.
static jl::Value g_palvec;
static bool pal_vectors() {
    static bool tried = false;
    if (!tried) {
        tried = true;
        std::string text;
        if (!read_file(g_repo + "/console/tests/palette_vectors.json", &text) || !jl::parse(text, g_palvec)) g_palvec = jl::Value();
    }
    return g_palvec.kind == jl::Value::Obj;
}
static std::string pal_hex(const uint8_t* rgba) {
    std::string s;
    char b[8];
    for (int i = 0; i < 16; ++i) { std::snprintf(b, sizeof b, "%02x%02x%02x", rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2]); s += b; }
    return s;
}
static std::string pal_log() { return std::string(ec_log_ptr(), size_t(ec_log_len())); }
static bool pal_alpha_ok() {
    const uint8_t* p = ec_palette_rgba();
    for (int i = 0; i < 16; ++i) if (p[i * 4 + 3] != 255) return false;
    return true;
}
static std::vector<int> pal_ints(const jl::Value& a) {
    std::vector<int> v;
    for (size_t i = 0; i < a.size(); ++i) v.push_back(a.at(i).i());
    return v;
}
// the shown glow (16 values then 16 warmth) as the vectors list them
static bool pal_glow_is(const std::vector<int>& glow, const std::vector<int>& warm) {
    const uint8_t* g = ec_palette_glow();
    for (int i = 0; i < 16; ++i) if (g[i] != glow[size_t(i)] || g[16 + i] != warm[size_t(i)]) return false;
    return true;
}
static bool pal_is_console_now() { return dbg::palette_is_console(); }
// 600 ticks of varied input, then: are the colours and the glow still the console's?
static bool pal_stays_console(const std::string& src, int ticks) {
    cold_start_defaults();
    if (load(src, 1) < 0) return false;
    uint32_t x = 0x9e3779b9u;
    for (int t = 0; t < ticks; ++t) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        if (ec_tick_ex(int((x >> 3) & 0x3FFF) & ((t & 7) < 3 ? 0x3FFF : 0), int(x & 255) - 127, int((x >> 8) & 255) - 127, 0, 0) == 1) break;
        if (!pal_is_console_now()) return false;
    }
    return pal_is_console_now();
}
// CAIRNLIGHT is the one shipped cart with its own colours (plan_CART_PALETTES 7.1): after 300 ticks it shows exactly these 16 and
// glows only in FLAME (*2) and AMBER (*5), never in a green, a brown, the sand or a grey
static bool pal_is_cairnlight(const std::string& src, int ticks) {
    cold_start_defaults();
    if (load(src, 1) < 0) return false;
    for (int t = 0; t < ticks; ++t) if (ec_tick_ex(0, 0, 0, 0, 0) == 1) break;
    static const uint8_t want[16][3] = {{0x0b, 0x0e, 0x14}, {0x15, 0x1b, 0x27}, {0x21, 0x2a, 0x3a}, {0x35, 0x42, 0x5a}, {0x34, 0x50, 0x3a}, {0x68, 0x78, 0x91},
        {0xa5, 0xb2, 0xc4}, {0xdd, 0xe5, 0xee}, {0x40, 0x26, 0x1c}, {0x8e, 0x1d, 0x19}, {0xd4, 0x40, 0x1c}, {0x85, 0x55, 0x2f}, {0xff, 0xb5, 0x3d},
        {0xef, 0xd0, 0x8c}, {0x83, 0x99, 0x5e}, {0x4b, 0x9b, 0xc9}};
    const ember::console::Device& d = ember::console::device();
    for (int i = 0; i < 16; ++i) {
        for (int c = 0; c < 3; ++c) if (d.pal_rgba[i * 4 + c] != want[i][c]) return false;
        const int g = (i == 10) ? 32 : (i == 12 ? 80 : 0);
        if (d.pal_glow[i] != g) return false;
    }
    return !pal_is_console_now();
}
// The five showcase games, STEAMWORKS and room_404 draw with their own 16 colours from boot (palette() in their load_palette); the colours and glow marks after 300
// ticks of no input, pinned from a real run (the same pins as console_abi_test.cjs, which reads them through the web module)
struct OwnPal { const char* name; const char* hex; int glow[16]; };
static const OwnPal kOwnPal[] = {
        {"wyrm_grid", "090d100e18191425261e393a3458566c8c84b5ccc0f2f5e90f664221c7707effb4c48118ffd44730d5fff2433ad16bff", {0, 0, 0, 0, 0, 0, 0, 0, 16, 32, 64, 32, 80, 64, 64, 64}},
        {"lantern_cross", "060a100c14221425371d3a4b2c5b6a25352841653b77a7513a281e6a452d9d714ab7c7d4c93a2bf27b1dffc842fff6cf", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 64, 80, 96}},
        {"kiln_stack", "0d0a0c1b14182e22284d3b3f7c625ebfa496fff1dc46a6a8e8b438a8599e60a856d941363f73bfe6732cffcf5cfff7d6", {0, 0, 0, 0, 0, 0, 0, 0, 32, 0, 0, 16, 0, 48, 80, 96}},
        {"drift_rock", "04060d080e1c111b321d2e4e3550705b7d9e9bc0d9eef7ff184e5e28a5bd7ef3ff992820ef4e35f59e24ffe56efffbe6", {0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 80, 32, 64, 64, 80, 96}},
        {"steamworks", "0b0e14151b27212a3a323e534b5a7071819aa5b2c4dde5ee3e13168e1d19d4401cf47b1bffb53dffe38bfff8e73fa6e8", {0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 48, 64, 0, 0, 0, 0}},
        {"prism_break", "07091411162c1c24442f3b6656658f98a8cfc8d4f0f2f6ff441236d92662ff6b2bffce292ee86c19d8ff8d5cffffffff", {0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 48, 64, 48, 64, 48, 96}},
        {"room_404", "0b0d121418221f253330394b49556c6d7a929ea8b8e8ebf02a171c6e2329c84437e87a4af4b24effe3993b5169789bb8", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 32, 64, 80, 0, 0}},
        {"wildfire_karts", "0b0e142b2f4220304e38527a565a6c666b7ea3acbff6f3e84a1a227c2a24d9381ef58220ffc8403fae52a45fd856b6e6", {0,0,0,0,0,0,0,0,0,0,32,48,64,0,0,0}},
        {"ember_brawl", "0b0e142b2f421b16303a274856396a4a3a4ea3acbff6f3e88a2f24e0b080d9381ef58220ffc8403fae52a45fd856b6e6", {0,0,0,0,0,0,0,0,0,0,32,32,48,0,0,0}},
};
static const OwnPal* own_pal_of(const std::string& name) {
    for (const OwnPal& p : kOwnPal) if (name == p.name) return &p;
    return nullptr;
}
static bool pal_is_pinned(const std::string& src, int ticks, const OwnPal& p) {
    cold_start_defaults();
    if (load(src, 1) < 0) return false;
    for (int t = 0; t < ticks; ++t) if (ec_tick_ex(0, 0, 0, 0, 0) == 1) break;
    const ember::console::Device& d = ember::console::device();
    for (int i = 0; i < 16; ++i) {
        for (int c = 0; c < 3; ++c) {
            const unsigned v = unsigned(std::stoi(std::string(p.hex).substr(size_t(i * 6 + c * 2), 2), nullptr, 16));
            if (d.pal_rgba[i * 4 + c] != v) return false;
        }
        if (d.pal_glow[i] != p.glow[i]) return false;
    }
    return !pal_is_console_now();
}
// a cart whose entry makes one palette-family call with `text` and leaves the result in r
static std::string pal_entry_cart(const char* call, const std::string& text) {
    return std::string("global r: i64 = 7;\n@entry fn boot() -> i64 { r = ") + call + "(r\"\"\"" + text + "\"\"\"); return 1; }\n@on_tick fn tick() { }\n";
}

// The launcher decodes an icon to the nearest console colour (console_catalog.cpp), whatever palette a game shows: the publish
// page's preview does the same in JS. console/tests/icon_quant_vectors.json lists colour -> index; the real decoder must agree.
static void icon_quant_vectors() {
    std::string text;
    jl::Value v;
    check(read_file(g_repo + "/console/tests/icon_quant_vectors.json", &text) && jl::parse(text, v), "icon_quant_vectors.json loads");
    if (v.kind != jl::Value::Obj) return;
    const jl::Value& cols = v.at("colours");
    const int n = int(cols.size());
    // one 24-bit bottom-up BMP, 48 wide (the decoder's limit), the colours in reading order
    const int W = 48, H = (n + W - 1) / W, row = W * 3;
    std::vector<uint8_t> bmp(size_t(54 + row * H), 0);
    auto put32 = [&](size_t at, uint32_t x) { for (int k = 0; k < 4; ++k) bmp[at + size_t(k)] = uint8_t(x >> (8 * k)); };
    bmp[0] = 'B'; bmp[1] = 'M';
    put32(2, uint32_t(bmp.size())); put32(10, 54); put32(14, 40); put32(18, uint32_t(W)); put32(22, uint32_t(H));
    bmp[26] = 1; bmp[28] = 24;
    for (int i = 0; i < n; ++i) {
        const size_t at = size_t(54 + (H - 1 - i / W) * row + (i % W) * 3);
        bmp[at + 0] = uint8_t(cols.at(size_t(i)).at(size_t(2)).i());
        bmp[at + 1] = uint8_t(cols.at(size_t(i)).at(size_t(1)).i());
        bmp[at + 2] = uint8_t(cols.at(size_t(i)).at(size_t(0)).i());
    }
    ember::console::DecodedIcon icon;
    const bool ok = ember::console::decode_bmp_to_palette(bmp.data(), bmp.size(), icon, 48);
    check(ok && icon.w == W && icon.h == H, "icon quantisation vectors: the decoder reads the " + std::to_string(n) + "-colour strip");
    if (!ok || icon.w != W) return;
    int bad = 0;
    for (int i = 0; i < n; ++i) if (int(icon.px[size_t(i)]) != cols.at(size_t(i)).at(size_t(3)).i()) ++bad;
    check(bad == 0, "icon quantisation vectors: the real decoder gives the listed console colour for every one (" + std::to_string(bad) + " differ)");
}

static void sec_palette() {
    section(48, "per-game palettes");
    icon_quant_vectors();
    check(pal_vectors(), "palette_vectors.json loads");
    if (!pal_vectors()) return;
    const jl::Value& con = g_palvec.at("console");
    const std::vector<int> con_glow = pal_ints(con.at("glow")), con_warm = pal_ints(con.at("warm"));

    // ---- the console palette at the start, and its glow marks ----
    cold_start_defaults();
    check(load(fixture("palette_probe.ember"), 1) == 0, "palette_probe loads");
    {
        std::string want;
        for (size_t i = 0; i < 16; ++i) want += con.at("rgb").at(i).s;
        check(pal_hex(ec_palette_rgba()) == want && pal_alpha_ok(), "(a) a fresh cart shows the console palette (ec_palette_rgba)");
        check(pal_glow_is(con_glow, con_warm), "(a) its glow is *1..*6 on slots 9..14 and warmth on R >= G >= B (ec_palette_glow)");
        check(ec_palette_glow() != nullptr && ec_palette_glow() == ec_palette_glow() && static_cast<const void*>(ec_palette_glow()) != static_cast<const void*>(ec_palette_rgba()),
              "(a) ec_palette_glow is a stable pointer apart from ec_palette_rgba");
        check(ember::console::kPaletteRGBA[0] == 0x0b && std::memcmp(ember::console::kPaletteGlow, ec_palette_glow(), 32) == 0, "(a) the console tables are untouched");
    }

    // ---- palette(): every text in the vectors, with the exact log line, all or nothing ----
    {
        const jl::Value& cases = g_palvec.at("parse");
        int ok_n = 0, bad_n = 0;
        bool all_ok = true;
        for (size_t k = 0; k < cases.size(); ++k) {
            const jl::Value& c = cases.at(k);
            const std::string name = "(b) palette() " + c.at("name").s;
            cold_start_defaults();
            ec_log_clear();
            check(load(pal_entry_cart("palette", c.at("text").s), 1) == 0, name + ": loads");
            const bool want_ok = c.at("ok").i() == 1;
            check(gi("r") == (want_ok ? 1 : 0), name + ": returns " + (want_ok ? "1" : "0") + " (got " + num(gi("r")) + ")");
            const std::string want_log = c.at("log").s.empty() ? "" : c.at("log").s + "\n";
            const bool log_ok = pal_log() == want_log;
            check(log_ok, name + ": log is '" + want_log + "' (got '" + pal_log() + "')");
            if (want_ok) {
                ++ok_n;
                check(pal_hex(ec_palette_rgba()) == c.at("rgb").s && pal_alpha_ok() && pal_glow_is(pal_ints(c.at("glow")), pal_ints(c.at("warm"))),
                      name + ": the 16 colours, glow and warmth are as the vectors say");
            } else {
                ++bad_n;
                // all or nothing: all 64 colour bytes and the 32 glow bytes are as before (the console palette at a cold start)
                check(pal_is_console_now(), name + ": a bad text leaves the 64 bytes and the glow as they were");
            }
            all_ok = all_ok && log_ok;
        }
        check(ok_n >= 10 && bad_n >= 25, "(b) the vectors hold enough good (" + num(ok_n) + ") and bad (" + num(bad_n) + ") texts");
        // a bad text after a good one keeps the good one
        cold_start_defaults();
        ec_log_clear();
        const std::string cairn = g_palvec.at("ui").at(0).at("text").s;
        const std::string two = "global r: i64 = 7;\n@entry fn boot() -> i64 { palette(r\"\"\"" + cairn + "\"\"\"); r = palette(r\"\"\"nonsense\"\"\"); return 1; }\n@on_tick fn tick() { }\n";
        check(load(two, 1) == 0 && gi("r") == 0, "(b) a bad text after a good one returns 0");
        const std::string kept = pal_hex(ec_palette_rgba());
        check(kept != pal_hex(ember::console::kPaletteRGBA) && kept.substr(0, 6) == "0b0e14" && kept.substr(24, 6) == "34503a",
              "(b) ... and the good colours stay on screen (CAIRNLIGHT slot 4 is MOSS)");
        check(pal_log() == "palette: colour 0 'nonsense': want 6 hex digits\n", "(b) ... with its one log line");
    }

    // ---- the base, palette_fade(): exact at 0 and 256, clamped, no drift ----
    {
        const jl::Value& fades = g_palvec.at("fade");
        for (size_t f = 0; f < fades.size(); ++f) {
            const jl::Value& fe = fades.at(f);
            const std::string base = fe.at("base").s, target = fe.at("target").s;
            const std::string nm = "(c) fade " + fe.at("base_name").s + " -> " + fe.at("target_name").s;
            const std::string src = "global r: i64 = 7;\n@entry fn boot() -> i64 { palette(r\"\"\"" + base + "\"\"\"); return 1; }\n"
                                    "@on_tick fn tick() { r = palette_fade(r\"\"\"" + target + "\"\"\", load(0)); }\n";
            cold_start_defaults();
            check(load(src, 1) == 0, nm + ": loads");
            bool exact = true;
            for (size_t k = 0; k < fe.at("cases").size(); ++k) {
                const jl::Value& c = fe.at("cases").at(k);
                ec_saves()[0] = c.at("t").i();
                ec_tick(0);
                const bool ok = gi("r") == 1 && pal_hex(ec_palette_rgba()) == c.at("rgb").s && pal_alpha_ok() &&
                                pal_glow_is(pal_ints(c.at("glow")), pal_ints(c.at("warm")));
                if (!ok) check(false, nm + ": t=" + num(c.at("t").i()) + " differs from the vectors");
                exact = exact && ok;
            }
            check(exact, nm + ": all " + num(int64_t(fe.at("cases").size())) + " values of t match the vectors (0, 256 and the clamps among them)");
        }
        // no drift: 1,000 calls at a middle t leave exactly what one call gives; t = 0 then returns to the base byte for byte
        const std::string base = fades.at(0).at("base").s, target = fades.at(0).at("target").s;
        const std::string src = "global r: i64 = 7;\n@entry fn boot() -> i64 { palette(r\"\"\"" + base + "\"\"\"); return 1; }\n"
                                "@on_tick fn tick() { r = palette_fade(r\"\"\"" + target + "\"\"\", load(0)); }\n";
        cold_start_defaults();
        load(src, 1);
        ec_saves()[0] = 77;
        ec_tick(0);
        const std::string once = pal_hex(ec_palette_rgba());
        const std::string once_glow(reinterpret_cast<const char*>(ec_palette_glow()), 32);
        for (int i = 0; i < 1000; ++i) { ec_saves()[0] = (i & 1) ? 77 : 200; ec_tick(0); }
        ec_saves()[0] = 77;
        ec_tick(0);
        check(pal_hex(ec_palette_rgba()) == once && std::string(reinterpret_cast<const char*>(ec_palette_glow()), 32) == once_glow,
              "(c) after 1,000 calls (alternating t) a fade to t = 77 is what the first call gave (the base does not move)");
        ec_saves()[0] = 0;
        ec_tick(0);
        std::string base_hex;
        for (size_t i = 0; i < 16; ++i) base_hex += con.at("rgb").at(i).s;
        check(pal_hex(ec_palette_rgba()) == base_hex && pal_glow_is(con_glow, con_warm), "(c) t = 0 is the base byte for byte");
        // a failed fade changes nothing
        ec_saves()[0] = 100;
        ec_tick(0);
        const std::string before = pal_hex(ec_palette_rgba());
        const std::string bad = "global r: i64 = 7;\n@entry fn boot() -> i64 { palette(r\"\"\"" + base + "\"\"\"); palette_fade(r\"\"\"" + target + "\"\"\", 100); r = palette_fade(r\"\"\"1 2 3\"\"\", 256); return 1; }\n@on_tick fn tick() { }\n";
        ec_log_clear();
        load(bad, 1);
        check(gi("r") == 0 && pal_hex(ec_palette_rgba()) == before && pal_log() == "palette_fade: colour 0 '1': want 6 hex digits\n",
              "(c) a bad fade text returns 0, changes nothing and logs once, with its own name");
    }

    // ---- palette_set(): one slot, until the next palette() or palette_fade() ----
    {
        const std::string src = "global r: i64 = 7;\n@entry fn boot() -> i64 { palette(r\"\"\"" + g_palvec.at("ui").at(0).at("text").s + "\"\"\"); return 1; }\n"
                                "@on_tick fn tick() { palette_set(load(0), load(1)); }\n";
        cold_start_defaults();
        load(src, 1);
        const std::string before = pal_hex(ec_palette_rgba());
        const std::string glow_before(reinterpret_cast<const char*>(ec_palette_glow()), 16);
        ec_saves()[0] = 12;           // AMBER, marked *5
        ec_saves()[1] = 0x1a2b3c;
        ec_tick(0);
        const uint8_t* p = ec_palette_rgba();
        check(p[48] == 0x1a && p[49] == 0x2b && p[50] == 0x3c && p[51] == 255, "(d) palette_set(12, 0x1a2b3c) shows 1a2b3c in slot 12");
        std::string after = pal_hex(p);
        check(before.substr(0, 72) == after.substr(0, 72) && before.substr(78) == after.substr(78), "(d) ... and moves no other slot");
        check(std::string(reinterpret_cast<const char*>(ec_palette_glow()), 16) == glow_before, "(d) ... and keeps the slot's glow mark (*5 stays)");
        check(ec_palette_glow()[16 + 12] == 0, "(d) ... while its warmth follows the new colour (1a2b3c has R < G: 0)");
        ec_saves()[0] = 12 + 16 * 5;     // & 15
        ec_saves()[1] = 0xff7000 | 0x1000000;   // the top byte is ignored
        ec_tick(0);
        check(p[48] == 0xff && p[49] == 0x70 && p[50] == 0x00 && ec_palette_glow()[16 + 12] == 255, "(d) the slot is i & 15 and rgb is 0xRRGGBB (a warm colour makes the slot warm)");
        ec_saves()[0] = -4;   // -4 & 15 = 12
        ec_saves()[1] = 0xabcdef;
        ec_tick(0);
        check(p[48] == 0xab && p[49] == 0xcd && p[50] == 0xef, "(d) a negative slot wraps like the other natives");
        // palette_set then the cart's next palette() or palette_fade goes back to the base
        const std::string src2 = "global r: i64 = 7;\n@entry fn boot() -> i64 { palette(r\"\"\"" + g_palvec.at("ui").at(0).at("text").s + "\"\"\"); return 1; }\n"
                                 "@on_tick fn tick() { if (load(2) == 1) { palette_set(3, 0x123456); } if (load(2) == 2) { palette_fade(r\"\"\"" + g_palvec.at("ui").at(0).at("text").s + "\"\"\", 0); } }\n";
        cold_start_defaults();
        load(src2, 1);
        const std::string base_now = pal_hex(ec_palette_rgba());
        ec_saves()[2] = 1;
        ec_tick(0);
        check(pal_hex(ec_palette_rgba()) != base_now, "(d) palette_set changed the shown colour");
        ec_saves()[2] = 2;
        ec_tick(0);
        check(pal_hex(ec_palette_rgba()) == base_now, "(d) palette_fade(base, 0) puts the base back exactly (the pulse is over)");
    }

    // ---- reset, launch, return, hot swap, trap, compile error, saves (1.4) ----
    {
        const std::string probe = fixture("palette_probe.ember");
        const std::string cairn = g_palvec.at("ui").at(0).at("text").s;
        const std::string setter = "global g: i64 = 0;\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { g += 1; if (g == 3) { palette(r\"\"\"" + cairn + "\"\"\"); } }\n";
        cold_start_defaults();
        load(setter, 1);
        for (int i = 0; i < 5; ++i) ec_tick(0);
        check(!pal_is_console_now(), "(e) the cart's own colours are on screen after its palette() call");
        check(ec_reset() == 0 && pal_is_console_now(), "(e) Reset: the console palette comes back before @entry runs (no frame in between)");
        for (int i = 0; i < 5; ++i) ec_tick(0);
        check(!pal_is_console_now(), "(e) ... and the cart sets its own again");
        check(load(fixture("device_probe.ember"), 1) >= 0 && pal_is_console_now(), "(e) a cold load of another cart (launch, cart switch, return to the launcher) starts in the console palette");
        // the cold load path also covers a recovery after a crash (it is the same load with flag 1)
        // hot swap: kept, then @on_reload
        const std::string entry_pal = "global n: i64 = 0;\n@entry fn boot() -> i64 { palette(r\"\"\"" + cairn + "\"\"\"); return 1; }\n@on_reload fn reloaded() { n += 1; }\n@on_tick fn tick() { }\n";
        cold_start_defaults();
        load(entry_pal, 1);
        const std::string mine = pal_hex(ec_palette_rgba());
        check(load(entry_pal + "// edited\n", 0) == 1 && pal_hex(ec_palette_rgba()) == mine && gi("n") == 1,
              "(e) a hot swap keeps the colours, then @on_reload runs");
        std::string no_call = entry_pal;
        const size_t at = no_call.find("palette(");
        no_call.replace(at, 8, "plette(");
        no_call = "fn plette(s: u8[]) -> i64 { return 1; }\n" + no_call;
        check(load(no_call, 0) == 1 && pal_is_console_now(), "(e) a hot swap to a source that no longer calls palette( brings the console palette back");
        // compile error: unchanged
        cold_start_defaults();
        load(entry_pal, 1);
        check(load("this is not a cart", 0) == -1 && pal_hex(ec_palette_rgba()) == mine, "(e) a compile error changes nothing, the old program keeps running");
        // trap: frozen with the picture
        const std::string trapper = "global g: i64 = 0;\n@entry fn boot() -> i64 { palette(r\"\"\"" + cairn + "\"\"\"); return 1; }\n@on_tick fn tick() { g += 1; if (g == 3) { let z: i64 = 0; g = 10 / z; } }\n";
        cold_start_defaults();
        load(trapper, 1);
        int trc = 0;
        for (int i = 0; i < 6 && trc == 0; ++i) trc = ec_tick(0);
        check(trc == 1 && ec_stat(4) == 1 && pal_hex(ec_palette_rgba()) == mine, "(e) a trap leaves the colours as they were (frozen with the picture)");
        // saves are never touched by the palette natives
        cold_start_defaults();
        load(fixture("palette_probe.ember"), 1);
        (void)ec_saves_dirty();
        int32_t sv[ember::console::kSaveSlots];
        std::memcpy(sv, ec_saves(), sizeof sv);
        for (int i = 0; i < 480; ++i) ec_tick(0);
        check(ec_saves_dirty() == 0 && std::memcmp(sv, ec_saves(), sizeof sv) == 0, "(e) the palette natives never touch the saves");
        (void)probe;
    }

    // ---- the test cart: sets, fades and resets ----
    {
        cold_start_defaults();
        load(fixture("palette_probe.ember"), 1);
        auto step = [&](int to) { while (gi("g_t") < to) ec_tick(0); };
        step(59);
        check(pal_is_console_now() && gi("g_step") == 0, "(f) palette_probe: console palette until tick 59");
        step(60);
        const std::string cairn = g_palvec.at("ui").at(0).at("text").s;
        check(!pal_is_console_now() && gi("g_ok") == 1 && ec_palette_rgba()[4 * 4] == 0x34 && ec_palette_glow()[12] == 80, "(f) tick 60: CAIRNLIGHT (MOSS in slot 4, AMBER glow *5 = 80)");
        step(120);
        check(gi("g_step") == 2 && ec_palette_rgba()[0] == 0x0b, "(f) tick 120: fade t = 0 is still the base");
        step(248);   // t = 128: half way between CAIRNLIGHT and HEATHLAND
        check(ec_palette_rgba()[0] == ((0x0b * 128 + 0x18 * 128 + 128) >> 8) && ec_palette_rgba()[4 * 4 + 1] == ((0x50 * 128 + 0x3f * 128 + 128) >> 8), "(f) tick 248: the mix at t = 128");
        step(376);
        check(pal_hex(ec_palette_rgba()).substr(0, 6) == "18112b" && ec_palette_glow()[11] == 64, "(f) tick 376: t = 256 is HEATHLAND (slot 11 marked *4)");
        step(400);
        check(ec_palette_rgba()[60] == 0xff && ec_palette_rgba()[61] == 0x4f && ec_palette_rgba()[62] == 0xd8, "(f) tick 400: palette_set(15, 0xff4fd8)");
        step(440);
        check(gi("g_ok") == 1 && pal_is_console_now(), "(f) tick 440: palette(\"default\") is the console palette again");
        // a source with and without the calls: the same frame, tick by tick (the colours never reach the framebuffer)
        std::string plain = fixture("palette_probe.ember");
        for (const char* needle : {"g_ok = cairnlight();", "g_ok = dusk(g_t - 120);", "palette_set(15, 0xff4fd8);", "g_ok = palette(\"default\");"}) {
            const size_t at = plain.find(needle);
            if (at != std::string::npos) plain.replace(at, std::strlen(needle), "g_ok = 1;");
        }
        check(plain.find("palette_set(15, 0xff4fd8);") == std::string::npos && plain.find("dusk(g_t - 120);") == std::string::npos && plain.find("cairnlight();") == std::string::npos, "(f) the plain variant has no palette call left in its tick");
        // (the cairnlight()/dusk() helpers stay defined but are never called)
        uint32_t a[500], b[500];
        cold_start_defaults();
        load(fixture("palette_probe.ember"), 1);
        for (int t = 0; t < 500; ++t) { ec_tick(0); a[t] = fnv_fb(); }
        cold_start_defaults();
        load(plain, 1);
        for (int t = 0; t < 500; ++t) { ec_tick(0); b[t] = fnv_fb(); }
        int diff = 0;
        for (int t = 0; t < 500; ++t) diff += a[t] != b[t];
        check(diff == 0 && pal_is_console_now(), "(f) one cart with and without palette() calls gives equal frames on all 500 ticks (the framebuffer holds slots)");
        // palette() does not write the palette map, and pal() does not touch the 16 colours
        cold_start_defaults();
        load(fixture("palette_probe.ember"), 1);
        for (int t = 0; t < 130; ++t) ec_tick(0);
        bool ident = true;
        for (int i = 0; i < 16; ++i) ident = ident && ember::console::device().palmap[i] == i;
        check(ident, "(f) palette() and palette_fade() leave the pal() map as the identity");
        const std::string pm = "@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { pal(1, 9); pal(7, 14); }\n";
        load(pm, 1);
        ec_tick(0);
        check(pal_is_console_now() && ember::console::device().palmap[1] == 9, "(f) pal(a, b) does not touch the 16 colours");
        // the checker has teeth: the probe is not the console palette partway through
        cold_start_defaults();
        load(fixture("palette_probe.ember"), 1);
        check(!pal_stays_console(fixture("palette_probe.ember"), 100), "(f) control: pal_stays_console fails for a cart that calls palette()");
    }

    // ---- palette_ui ----
    {
        // identity on the console palette
        cold_start_defaults();
        load(fixture("palette_probe.ember"), 1);
        bool ident = true;
        for (int s = 0; s < 16; ++s) ident = ident && dbg::palette_ui(s) == s;
        check(ident && dbg::palette_ui(16) == 0 && dbg::palette_ui(-1) == 15, "(g) palette_ui is the identity on the console palette (slots wrap & 15)");
        const jl::Value& uis = g_palvec.at("ui");
        ember::console::Device& dev = ember::console::device();
        bool all_ok = true;
        for (size_t k = 0; k < uis.size(); ++k) {
            // set the shown colours directly (the vectors' palettes) and ask
            const std::string t = uis.at(k).at("text").s;
            cold_start_defaults();
            load(pal_entry_cart("palette", t), 1);
            bool ok = true;
            for (int s = 0; s < 16; ++s) ok = ok && dbg::palette_ui(s) == uis.at(k).at("map").at(size_t(s)).i();
            if (!ok) check(false, "(g) palette_ui map of " + uis.at(k).at("name").s + " differs from the vectors");
            all_ok = all_ok && ok;
        }
        check(all_ok, "(g) palette_ui matches the vectors for the 6 named palettes and 40 random ones");
        // through a cart, both backends: the native's shim returns the same
        {
            cold_start_defaults();
            const std::string src = "global r: i64[16] = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];\n@entry fn boot() -> i64 { palette(r\"\"\"" + uis.at(0).at("text").s +
                                    "\"\"\"); return 1; }\n@on_tick fn tick() { let mut i: i64 = 0; while (i < 16) { r[i] = palette_ui(i); i += 1; } }\n";
            load(src, 1);
            ec_tick(0);
            bool ok = true;
            for (int s = 0; s < 16; ++s) ok = ok && ga("r", s) == uis.at(0).at("map").at(size_t(s)).i();
            check(ok, "(g) palette_ui called from a cart (CAIRNLIGHT) gives the same 16 slots");
        }
        // the property: 10,000 random palettes that have a light and a dark colour (7:1) keep every overlay colour readable
        uint32_t x = 0xC0FFEE11u;
        auto rnd = [&]() { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; };
        auto lum = [](const uint8_t* c) { return 2126LL * c[0] * c[0] + 7152LL * c[1] * c[1] + 722LL * c[2] * c[2]; };
        const long long K = 500LL * 255 * 255;
        auto ratio_ge = [&](const uint8_t* a, const uint8_t* b, long long n) {
            const long long ya = lum(a), yb = lum(b);
            return std::max(ya, yb) + K >= n * (std::min(ya, yb) + K);
        };
        int tested = 0, worst_fail = 0;
        for (int iter = 0; iter < 30000 && tested < 10000; ++iter) {
            for (int i = 0; i < 16; ++i) { dev.pal_rgba[i * 4] = uint8_t(rnd()); dev.pal_rgba[i * 4 + 1] = uint8_t(rnd()); dev.pal_rgba[i * 4 + 2] = uint8_t(rnd()); dev.pal_rgba[i * 4 + 3] = 255; }
            int lo = 0, hi = 0;
            for (int i = 0; i < 16; ++i) { if (lum(dev.pal_rgba + i * 4) < lum(dev.pal_rgba + lo * 4)) lo = i; if (lum(dev.pal_rgba + i * 4) > lum(dev.pal_rgba + hi * 4)) hi = i; }
            if (!ratio_ge(dev.pal_rgba + lo * 4, dev.pal_rgba + hi * 4, 7)) continue;
            ++tested;
            const int m0 = dbg::palette_ui(0), m1 = dbg::palette_ui(1), m2 = dbg::palette_ui(2);
            bool ok = m0 == lo && ratio_ge(dev.pal_rgba + m1 * 4, dev.pal_rgba + hi * 4, 7) && ratio_ge(dev.pal_rgba + m2 * 4, dev.pal_rgba + hi * 4, 7);
            for (int s = 3; s < 16 && ok; ++s) {
                const int m = dbg::palette_ui(s);
                ok = ratio_ge(dev.pal_rgba + m * 4, dev.pal_rgba + m0 * 4, 5) && ratio_ge(dev.pal_rgba + m * 4, dev.pal_rgba + m1 * 4, 5) && ratio_ge(dev.pal_rgba + m * 4, dev.pal_rgba + m2 * 4, 5);
            }
            worst_fail += ok ? 0 : 1;
        }
        check(tested == 10000 && worst_fail == 0, "(g) 10,000 random palettes with a 7:1 pair: slot 0 darkest, slots 1 and 2 at 7:1 with the lightest, every other slot at 5:1 on all three (" + num(worst_fail) + " failures)");
        cold_start_defaults();
        load(fixture("palette_probe.ember"), 1);   // restore the device
    }

    // ---- the name rule (1.5) ----
    {
        // the list of natives a cart's own function replaces is exactly the ones added after runtime 1.2.0 (natives 0..89): stick,
        // the four palette natives, and the block game's vox_*, body_*, blob_*, pad_caps and leaving, and music_filter
        const auto ov = dbg::overridable_native_names();
        std::set<std::string> want_ov = {"stick", "palette", "palette_fade", "palette_set", "palette_ui",
            "vox_new", "vox_get", "vox_set", "vox_box", "vox_ball", "vox_tex", "vox_block", "vox_cam", "vox_look", "vox_sky", "vox_mark",
            "vox_draw", "vox_pick", "vox_at", "vox_spr", "vox_icon", "body_set", "body_size", "body_vel", "body_step", "body_get",
            "vox_light", "vox_base", "vox_tidy", "vox_pack", "vox_unpack", "vox_path", "vox_toward", "vox_relight",
            "blob_save", "blob_load", "blob_info", "pad_caps", "leaving", "music_filter", "gpu", "away", "vox_view", "at", "vox_endless",
            "vox_ready", "vox_face", "far", "vox_saved", "vox_world", "vox_world_erase", "vox_sun", "thing_put", "thing_get", "thing_set", "thing_del", "thing_near", "thing_nth", "sget", "vox_world_count", "vox_world_nth", "spr_fit", "vox_model", "vox_body", "vox_flow", "vox_level", "flow_next", "flow_was", "vox_dip", "vox_land", "vox_unsaved"};
        check(std::set<std::string>(ov.begin(), ov.end()) == want_ov && ov.size() == 71,
              "(h) the overridable natives are exactly the 71 added after 1.2.0: stick, the four palette natives, the block game's, music_filter, gpu, away, vox_view and the endless window's at, vox_endless, vox_ready, vox_face and far, and the saving calls vox_saved, vox_unsaved, vox_world and vox_world_erase and the sun map's vox_sun and the six calls of the sleeping things (thing_put, thing_get, thing_set, thing_del, thing_near, thing_nth) and the list of stored worlds (vox_world_count, vox_world_nth) and the sprite of any size (spr_fit) and the bodies of boxes (vox_model, vox_body) and the running liquids (vox_flow, vox_level, flow_next, flow_was, vox_dip)");
        // a new native must join that list (a published cart may already have a function of the same name); runtime 1.2.0 shipped
        // exactly 89 console natives, so the others are the ones added since. Adding a native without listing it fails here.
        check(dbg::console_native_names().size() == 89 + ov.size(), "(h) every console native is one of the 89 released in runtime 1.2.0 or is overridable (" + std::to_string(dbg::console_native_names().size()) + " = 89 + " + std::to_string(ov.size()) + ")");
        cold_start_defaults();
        check(load(fixture("palette_clash.ember"), 1) >= 0, "(h) a cart with its own palette, palette_fade, palette_set, palette_ui and stick compiles");
        ec_tick(0);
        check(ga("r", 0) == 105 && ga("r", 1) == 10203 && ga("r", 2) == -3 && ga("r", 3) == 43 && ga("r", 5) == 16,
              "(h) ... and its own functions are the ones called (" + num(ga("r", 0)) + "," + num(ga("r", 1)) + "," + num(ga("r", 2)) + "," + num(ga("r", 3)) + "," + num(ga("r", 5)) + ")");
        check(pal_is_console_now(), "(h) ... and the console palette is untouched");
        // control: without the rule the same cart does not compile (seen on the starting commit for fn light)
        dbg::set_name_rule(false);
        const int rc = load_raw(fixture("palette_clash.ember"), 1);
        dbg::set_name_rule(true);
        check(rc == -1, "(h) control: with the rule off the clashing cart fails to compile");
        // a native that was already in runtime 1.2.0 is NOT replaced: the cart still fails to compile, as before
        check(load_raw("fn light(a: i64, b: i64) { }\n@on_tick fn tick() { light(1, 2); }\n", 1) == -1, "(h) a function named like a released native (light) still fails to compile, as on the starting commit");
        // a function inside a namespace is not the bare name: the native stays, and both are callable
        {
            const std::string ns_src =
                "namespace Foo {\n fn stick(a: i64, b: i64) -> i64 { return 77; }\n fn palette(a: i64) -> i64 { return 5; }\n}\n"
                "global g: i64 = 0;\n@entry fn boot() -> i64 { return 1; }\n"
                "@on_tick fn tick() { g = Foo::stick(0, 0) * 1000 + Foo::palette(1) + stick(0, 0) + palette(\"default\"); }\n";
            cold_start_defaults();
            check(load_raw(ns_src, 1) >= 0, "(h) namespaced Foo::stick and Foo::palette next to the native stick and palette compile");
            ec_tick(0);
            check(gi("g") == 77006, "(h) ... and Foo::stick, Foo::palette and the natives are all called (g = " + num(gi("g")) + ")");
            cold_start_defaults();
            // a bare call made inside the namespace means the namespace's own function, as before these natives existed; the same bare
            // call outside it is the native
            const std::string in_src =
                "namespace Foo {\n fn stick(a: i64, b: i64) -> i64 { return 7; }\n fn palette(a: i64) -> i64 { return 50; }\n"
                " fn palette_fade(a: i64) -> i64 { return 300; }\n fn palette_set(a: i64) -> i64 { return 2000; }\n fn palette_ui(a: i64, b: i64, c: i64) -> i64 { return 10000; }\n"
                " fn use() -> i64 { return stick(0, 0) + palette(1) + palette_fade(1) + palette_set(1) + palette_ui(1, 2, 3); }\n"
                "}\n"
                "global g: i64 = 0;\nglobal o: i64 = 0;\n@entry fn boot() -> i64 { return 1; }\n"
                "@on_tick fn tick() { g = Foo::use(); o = stick(0, 0) * 100 + palette_ui(5) * 10 + palette(\"default\"); }\n";
            check(load_raw(in_src, 1) >= 0, "(h) bare calls inside a namespace that defines all five names compile");
            ec_tick(0);
            check(gi("g") == 12357, "(h) ... and reach the namespace's own functions (g = " + num(gi("g")) + ")");
            check(gi("o") == 51, "(h) ... while the same names outside it are the natives (o = " + num(gi("o")) + ")");
            cold_start_defaults();
        }
        // identifiers of other kinds are untouched
        cold_start_defaults();
        check(load(fixture("palette_idents.ember"), 1) == 0, "(h) globals, parameters, locals and struct fields named stick, palette, palette_set, palette_ui and light compile");
        ec_tick(0);
        ec_tick(0);
        check(fnv_fb() == 0x56bb83dau, "(h) ... and draw what the starting commit drew (56bb83da, got " + hx(fnv_fb()) + ")");
        // no cart is affected unless it defines one of the five: every embedded cart's functions miss all five names
        bool clash = false;
        for (int i = 0; i < ec_cart_count(); ++i) {
            const std::string s(ec_cart_src_ptr(i), size_t(ec_cart_src_len(i)));
            for (const char* n : {"fn stick(", "fn palette(", "fn palette_fade(", "fn palette_set(", "fn palette_ui("})
                clash = clash || s.find(n) != std::string::npos;
        }
        check(!clash, "(h) no embedded cart defines a function with one of the five names");
    }

    // ---- every shipped cart keeps the console palette and its glow (6) ----
    {
        int n = 0;
        bool all = true;
        for (int i = 0; i < ec_cart_count(); ++i) {
            const std::string name(ec_cart_name_ptr(i), size_t(ec_cart_name_len(i)));
            const std::string s(ec_cart_src_ptr(i), size_t(ec_cart_src_len(i)));
            const OwnPal* own = own_pal_of(name);
            const bool ok = name == "cairnlight" ? pal_is_cairnlight(s, 300) : own ? pal_is_pinned(s, 300, *own) : pal_stays_console(s, 600);
            if (!ok) check(false, "(i) cart " + name + (name == "cairnlight" ? " does not show its own CAIRNLIGHT palette and glow marks" : own ? " does not show its own pinned palette and glow marks" : " left the console palette"));
            all = all && ok;
            ++n;
        }
        for (const char* m : {"ember_spark", "glacier_slide", "star_hopper"}) {
            std::string s;
            if (!read_file(g_repo + "/market/carts/" + m + "/cart.ember", &s)) { check(false, std::string("(i) cannot read market cart ") + m); continue; }
            const bool ok = pal_stays_console(s, 600);
            if (!ok) check(false, std::string("(i) market cart ") + m + " left the console palette");
            all = all && ok;
            check(s.find("palette(") == std::string::npos && s.find("palette_fade(") == std::string::npos && s.find("palette_set(") == std::string::npos &&
                      s.find("fn palette") == std::string::npos && s.find("fn stick") == std::string::npos,
                  std::string("(i) market cart ") + m + " calls and defines none of the palette natives or stick");
            ++n;
        }
        check(all && n == ec_cart_count() + 3, "(i) all " + num(n) + " shipped carts (embedded and Market) show the console palette and glow for 600 ticks of varied input");
    }
    cold_start_defaults();
}

static std::vector<int64_t> save_words() {
    const size_t n_slots = size_t(ember::console::kSaveSlots);
    std::vector<int64_t> w(n_slots);
    const int32_t* s = ec_saves();
    for (size_t i = 0; i < w.size(); ++i) w[i] = s[i];
    return w;
}
static const std::vector<int64_t>& new_game_words() {   // 2.9
    static std::vector<int64_t> w;
    if (w.empty()) {
        w.assign(64, 0);
        w[0] = 1212547073; w[1] = 458753; w[2] = 60; w[5] = 734823200; w[6] = 103300;
        w[14] = 2; w[15] = 67; w[16] = 19457;
        w[63] = 1847381472;
    }
    return w;
}

// The 2.8 new-game state, read from the live globals.
static void check_new_game(const std::string& tag) {
    auto eq = [&](const std::string& name, int64_t got, int64_t want) {
        hcheck(got == want, tag + ": " + name + " == " + num(want) + ": got " + num(got));
    };
    eq("g_mode", gi("g_mode"), 1); eq("g_panel", gi("g_panel"), 0); eq("g_house", gi("g_house"), 0);
    eq("ob_n", gi("ob_n"), 3); eq("wall_n", gi("wall_n"), 0);
    static const int64_t k[4] = {1, 2, 0, 0}, x[4] = {0, 1, 0, 0}, y[4] = {0, 0, 3, 0}, r[4] = {0, 0, 1, 0};
    for (int i = 0; i < 4; ++i) {
        const std::string n = "[" + std::to_string(i) + "]";
        eq("ob_k" + n, ga("ob_k", i), k[i]); eq("ob_x" + n, ga("ob_x", i), x[i]);
        eq("ob_y" + n, ga("ob_y", i), y[i]); eq("ob_r" + n, ga("ob_r", i), r[i]);
    }
    eq("w_tx", gi("w_tx"), 2); eq("w_ty", gi("w_ty"), 2); eq("w_state", gi("w_state"), 0);
    eq("g_cx", gi("g_cx"), 1); eq("g_cy", gi("g_cy"), 0);
    static const int64_t need[5] = {8000, 8000, 7000, 9000, 1000};
    for (int i = 0; i < 5; ++i) eq("need[" + std::to_string(i) + "]", ga("need", i), need[i]);
    eq("g_beads", gi("g_beads"), 60); eq("g_xp", gi("g_xp"), 0); eq("g_level", gi("g_level"), 1);
    eq("g_day", gi("g_day"), 1); eq("g_min", gi("g_min"), 420); eq("g_coal", gi("g_coal"), 0);
    eq("g_hold_k", gi("g_hold_k"), -1); eq("g_auto", gi("g_auto"), 0);
}
static void check_words_equal(const std::string& tag, const std::vector<int64_t>& want) {
    const std::vector<int64_t> got = save_words();
    int bad = -1;
    for (size_t i = 0; i < 64 && bad < 0; ++i)
        if (got[i] != want[i]) bad = int(i);
    hcheck(bad < 0, tag + ": save words 0..63 equal the expected words" +
                        (bad < 0 ? "" : ": slot " + std::to_string(bad) + " want " + num(want[size_t(bad)]) + " got " + num(got[size_t(bad)])));
}

struct HomeRun {
    bool ok = false;
    uint32_t fnv[3] = {0, 0, 0};              // @600, @1800, @3600
    int entry_units = 0, peak_units = 0;
    long long sum_units = 0;
    long audio_total = 0;
    double us_per_tick = 0;
    std::vector<int64_t> words;               // the 64 slots after the last tick
    int64_t auto850 = 0, min850 = 0;
};

// Loads FORCE_COLD from cleared slots at seed 0xC0FFEE; false when it does not load.
static bool home_start(const std::string& src, const std::string& tag) {
    cold_start_defaults();
    const int rc = load(src, 1);
    const std::vector<Rec> d = diag();
    hcheck(rc == 0, tag + ": cold load returns 0 (got " + std::to_string(rc) + ")");
    hcheck(error_count(d) == 0, tag + ": zero error records");
    if (rc != 0) {
        for (const Rec& x : d) std::printf("  %s %d:%d %s\n", x.kind.c_str(), x.line, x.col, x.msg.c_str());
        return false;
    }
    (void)ec_saves_dirty();
    return true;
}
// One tick as the page does it: the saves flag is drained after every tick. Prints the trap record.
static bool home_tick(int t, int mask, const std::string& tag) {
    const int trc = ec_tick(mask);
    (void)ec_saves_dirty();
    if (trc == 0) return true;
    hcheck(false, tag + ": tick " + std::to_string(t) + " returned " + std::to_string(trc));
    for (const Rec& x : diag()) std::printf("  %s %d:%d %s\n", x.kind.c_str(), x.line, x.col, x.msg.c_str());
    return false;
}

// Sections 18 (and the runs of 19, 20 and 21): the 2.6 `home` run to tick `last`. `checks` enables the 2.6 table.
static HomeRun run_home(const std::string& src, int last, bool checks, const std::string& tag) {
    HomeRun r;
    if (!home_start(src, tag)) return r;
    r.entry_units = ec_stat(13);
    const std::vector<int> mask = home_script();
    bool trapped = false, bytes_ok = true, audio_ok = true;
    int64_t beads730 = -1;
    long ticks = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int t = 1; t <= last; ++t) {
        if (!home_tick(t, mask[size_t(t)], tag)) { trapped = true; break; }
        ++ticks;
        r.sum_units += ec_stat(1);
        if (!fb_all_valid()) bytes_ok = false;
        const int ac = ec_audio_count();
        const int acm = ec_audio_music();
        if (acm > 32 || ac > 40 || acm < 0 || acm > ac) audio_ok = false;
        r.audio_total += acm;
        if (t == 600) r.fnv[0] = fnv_fb();
        if (t == 1800) r.fnv[1] = fnv_fb();
        if (t == 3600) r.fnv[2] = fnv_fb();
        if (t == 600 || t == 1800 || t == 3600)
            hcheck(int(fnv_fb() & 0x7fffffffu) == ec_stat(3), tag + ": ec_stat(3) matches the framebuffer FNV at tick " + std::to_string(t));
        if (!checks) continue;
        auto eq = [&](const char* name, int64_t got, int64_t want) {
            hcheck(got == want, tag + ": after tick " + std::to_string(t) + " " + name + " == " + num(want) + ": got " + num(got));
        };
        switch (t) {
            case 31:
                check_new_game(tag + ": after tick 31");
                check_words_equal(tag + ": after tick 31", new_game_words());
                break;
            case 100: {
                const int64_t p = gi("g_panel"), s = gi("w_state");
                hcheck((p == 0 && s == 1) || (p == 4 && s == 5),
                       tag + ": after tick 100 (g_panel, w_state) is (0, 1) WALK or (4, 5) CRAFT: got (" + num(p) + ", " + num(s) + ")");
                break;
            }
            case 390: eq("g_panel", gi("g_panel"), 4); eq("w_state", gi("w_state"), 5); break;
            case 650:
                eq("g_panel", gi("g_panel"), 0);
                hcheck(gi("g_beads") > 60, tag + ": after tick 650 g_beads > 60: got " + num(gi("g_beads")));
                break;
            case 710: eq("g_mode", gi("g_mode"), 2); break;
            case 730: eq("g_panel", gi("g_panel"), 2); beads730 = gi("g_beads"); break;
            case 750:
                eq("g_panel", gi("g_panel"), 0); eq("g_hold_k", gi("g_hold_k"), 3); eq("ob_n", gi("ob_n"), 3);
                hcheck(gi("g_beads") < beads730, tag + ": after tick 750 g_beads is lower than after tick 730 (" + num(beads730) + "): got " + num(gi("g_beads")));
                break;
            case 760:
                eq("ob_n", gi("ob_n"), 3);
                hcheck(ec_audio_count() >= 1, tag + ": at least one audio record queued in tick 760 (got " + std::to_string(ec_audio_count()) + ")");
                break;
            case 801: eq("g_cx", gi("g_cx"), 1); eq("g_cy", gi("g_cy"), 2); break;
            case 830:
                eq("ob_n", gi("ob_n"), 4); eq("ob_k[3]", ga("ob_k", 3), 3); eq("ob_x[3]", ga("ob_x", 3), 1);
                eq("ob_y[3]", ga("ob_y", 3), 2); eq("ob_r[3]", ga("ob_r", 3), 0); eq("g_hold_k", gi("g_hold_k"), -1);
                break;
            case 850: {
                eq("g_mode", gi("g_mode"), 1);
                const std::vector<int64_t> w = save_words();
                hcheck(w[17] == 2116, tag + ": after tick 850 save slot 17 == 2116 (STOOL at (1,2)): got " + num(w[17]));
                hcheck(w[63] == checksum(w), tag + ": after tick 850 slot 63 == the checksum of slots 0..37: got " + num(w[63]) + " want " + num(checksum(w)));
                r.auto850 = gi("g_auto");
                r.min850 = gi("g_min");
                break;
            }
            default: break;
        }
    }
    const auto t1 = std::chrono::steady_clock::now();
    if (ticks > 0) r.us_per_tick = std::chrono::duration<double, std::micro>(t1 - t0).count() / double(ticks);
    r.peak_units = ec_stat(2);
    r.words = save_words();
    if (checks && !trapped && last >= 3600) {
        hcheck(ec_stat(2) <= 500000, tag + ": ec_stat(2) <= 500000 (got " + std::to_string(r.peak_units) + ")");
        hcheck(gi("g_coal") == 0, tag + ": after tick 3600 g_coal == 0 (got " + num(gi("g_coal")) + ")");
        hcheck(gi("g_auto") > r.auto850, tag + ": g_auto after 3600 (" + num(gi("g_auto")) + ") > g_auto after 850 (" + num(r.auto850) + ")");
        hcheck(gi("g_min") != r.min850, tag + ": g_min after 3600 (" + num(gi("g_min")) + ") != g_min after 850 (" + num(r.min850) + ")");
        hcheck(bytes_ok, tag + ": every framebuffer byte <= 15");
        hcheck(audio_ok, tag + ": every tick's cart audio count <= 32 and the whole window <= 40");
        hcheck(r.audio_total >= 3, tag + ": total audio events >= 3 (got " + std::to_string(r.audio_total) + ")");
    }
    r.ok = !trapped;
    return r;
}

struct HomeSnap {
    int64_t beads = 0, ob_n = 0, ob_k[24] = {}, need[5] = {};
};
static HomeSnap snap_home() {
    HomeSnap s;
    s.beads = gi("g_beads");
    s.ob_n = gi("ob_n");
    for (int i = 0; i < 24; ++i) s.ob_k[i] = ga("ob_k", i);
    for (int i = 0; i < 5; ++i) s.need[i] = ga("need", i);
    return s;
}

static void sec_home(const std::string& src, HomeRun* out) {
    HomeGate gate;
    section(18, "HOMEFIRE home run");
    HomeRun a = run_home(src, 3600, true, "home");
    *out = a;
    section(19, "HOMEFIRE determinism");
    const HomeRun b = run_home(src, 3600, false, "home rerun");
    hcheck(a.ok && b.ok, "determinism: two identical home runs completed");
    for (int i = 0; i < 3; ++i)
        hcheck(a.fnv[i] == b.fnv[i], "determinism: second run FNV #" + std::to_string(i) + " matches the first (" + hx(a.fnv[i]) + " vs " + hx(b.fnv[i]) + ")");

    section(20, "HOMEFIRE hot swap keeps the house");
    if (home_start(src, "swap")) {
        const std::vector<int> mask = home_script();
        bool ok = true;
        for (int t = 1; t <= 2000 && ok; ++t) ok = home_tick(t, mask[size_t(t)], "swap");
        const HomeSnap before = snap_home();
        (void)ec_saves_dirty();
        const int rc = load(src, 0);
        hcheck(rc == 1, "swap: identical source returns 1 PRESERVED (got " + std::to_string(rc) + ")");
        hcheck(ec_stat(7) == dbg::mutable_global_count(), "swap: ec_stat(7) == mutable_global_count (" + std::to_string(ec_stat(7)) + " vs " + std::to_string(dbg::mutable_global_count()) + ")");
        hcheck(ec_stat(8) == 0 && ec_stat(9) == 0, "swap: ec_stat(8) == 0 and ec_stat(9) == 0 (got " + std::to_string(ec_stat(8)) + "/" + std::to_string(ec_stat(9)) + ")");
        const HomeSnap after = snap_home();
        bool same = before.beads == after.beads && before.ob_n == after.ob_n;
        for (int i = 0; i < 24 && i < before.ob_n; ++i) same = same && before.ob_k[i] == after.ob_k[i];
        for (int i = 0; i < 5; ++i) same = same && before.need[i] == after.need[i];
        hcheck(same, "swap: ob_n, ob_k[0..ob_n), g_beads and need[0..5) are unchanged by the swap");
        for (int t = 2001; t <= 3600 && ok; ++t) ok = home_tick(t, mask[size_t(t)], "swap");
        hcheck(ok && fnv_fb() == a.fnv[2], "swap: the tick-3600 FNV equals section 18's (" + hx(fnv_fb()) + " vs " + hx(a.fnv[2]) + ")");
    }

    section(21, "HOMEFIRE restore");
    std::vector<int64_t> words;
    {
        const HomeRun c = run_home(src, 3600, false, "restore");
        words = c.words;
        (void)ec_saves_dirty();
        const int rc = ec_reset();
        hcheck(rc == 0, "restore: ec_reset returns 0 (got " + std::to_string(rc) + ")");
        hcheck(save_words() == words, "restore: the 64 save words are unchanged by ec_reset");
        hcheck(ec_saves_dirty() == 0, "restore: ec_saves_dirty() == 0 after @entry");
        hcheck(gi("g_mode") == 0 && gi("g_has_save") == 1, "restore: g_mode == 0 and g_has_save == 1 (got " + num(gi("g_mode")) + "/" + num(gi("g_has_save")) + ")");
        const SaveView v = decode_save(words);
        hcheck(v.valid, "restore: the snapshot is a valid 2.9 save (magic and checksum)");
        auto eq = [&](const std::string& name, int64_t got, int64_t want) {
            hcheck(got == want, "restore: " + name + " == " + num(want) + " (decode_save): got " + num(got));
        };
        eq("g_beads", gi("g_beads"), v.beads); eq("g_xp", gi("g_xp"), v.xp); eq("g_day", gi("g_day"), v.day);
        eq("g_house", gi("g_house"), v.house);
        for (int i = 0; i < 5; ++i) eq("need[" + std::to_string(i) + "]", ga("need", i), v.need[i]);
        eq("ob_n", gi("ob_n"), v.ob_n); eq("wall_n", gi("wall_n"), v.wall_n);
        bool arrays = true;
        for (int i = 0; i < 24; ++i)
            arrays = arrays && ga("ob_k", i) == (i < v.ob_n ? v.ob_k[i] : 0) && ga("ob_x", i) == (i < v.ob_n ? v.ob_x[i] : 0) &&
                     ga("ob_y", i) == (i < v.ob_n ? v.ob_y[i] : 0) && ga("ob_r", i) == (i < v.ob_n ? v.ob_r[i] : 0);
        for (int i = 0; i < 12; ++i)
            arrays = arrays && ga("wall_k", i) == (i < v.wall_n ? v.wall_k[i] : 0) && ga("wall_s", i) == (i < v.wall_n ? v.wall_s[i] : 0);
        hcheck(arrays, "restore: every ob_k/ob_x/ob_y/ob_r and wall_k/wall_s entry equals decode_save(words)");
        // CONTINUE: 30 ticks with A at tick 10
        const int64_t ob_n = gi("ob_n");
        for (int t = 1; t <= 30; ++t) home_tick(t, t == 10 ? 16 : 0, "restore");
        hcheck(gi("g_mode") == 1 && gi("ob_n") == ob_n, "restore: A on TITLE continues: g_mode == 1 and ob_n unchanged (got " + num(gi("g_mode")) + "/" + num(gi("ob_n")) + ")");
        // START OVER: B at 10, UP at 30, A at 50 on a fresh ec_reset
        (void)ec_saves_dirty();
        hcheck(ec_reset() == 0, "restore: second ec_reset returns 0");
        for (int t = 1; t <= 50; ++t) {
            const int m = t == 10 ? 32 : (t == 30 ? 4 : (t == 50 ? 16 : 0));
            home_tick(t, m, "restore");
        }
        check_new_game("start over: after tick 50");
        check_words_equal("start over: after tick 50", new_game_words());
    }

    section(22, "HOMEFIRE survive");
    {
        std::string patched;
        if (patch_or_fail(src, "const MIN_TICKS: i64 = 12;", "const MIN_TICKS: i64 = 2;", &patched) && home_start(patched, "survive")) {
            std::vector<int64_t> au(10001, 0);
            bool traps = false;
            int coal_t = 0, fuel_t = 0, beads_t = 0;
            for (int t = 1; t <= 10000; ++t) {
                const int m = t == 30 ? 64 : 0;
                if (!home_tick(t, m, "survive")) { traps = true; break; }
                au[size_t(t)] = gi("g_auto");
                if (t > 31) {
                    if (!coal_t && gi("g_coal") != 0) coal_t = t;
                    if (!fuel_t && ga("need", 0) <= 0) fuel_t = t;
                    if (!beads_t && gi("g_beads") < 0) beads_t = t;
                }
            }
            hcheck(!traps, "survive: every tick returns 0 over 10,000 ticks");
            hcheck(coal_t == 0, "survive: g_coal == 0 at every tick after 31" + (coal_t ? ": first coal at tick " + std::to_string(coal_t) : std::string()));
            hcheck(fuel_t == 0, "survive: need[0] > 0 at every tick after 31" + (fuel_t ? ": first empty at tick " + std::to_string(fuel_t) : std::string()));
            hcheck(beads_t == 0, "survive: g_beads >= 0 at every tick after 31" + (beads_t ? ": negative at tick " + std::to_string(beads_t) : std::string()));
            int auto_bad = 0;
            for (int t = 1231; t <= 10000 && !auto_bad; ++t)
                if (!(au[size_t(t)] > au[size_t(t - 1200)])) auto_bad = t;
            hcheck(!traps && auto_bad == 0, "survive: g_auto(t) > g_auto(t - 1200) for every t >= 1231" + (auto_bad ? ": first failure at tick " + std::to_string(auto_bad) : std::string()));
            hcheck(gi("g_day") >= 4, "survive: g_day >= 4 at the end (got " + num(gi("g_day")) + ")");
        }
    }

    section(23, "HOMEFIRE starve");
    {
        std::string patched;
        if (patch_or_fail(src, "const DECAY: i64[5] = [600, 420, 720, 300, 0];", "const DECAY: i64[5] = [60000, 420, 720, 300, 0];", &patched) &&
            home_start(patched, "starve")) {
            int first_coal = 0, relights = 0, pending = -1;
            bool traps = false, coal_prev = false, relit_ok = true;
            std::string why;
            for (int t = 1; t <= 1800; ++t) {
                const int m = t == 30 ? 64 : (t == pending ? 16 : 0);
                if (!home_tick(t, m, "starve")) { traps = true; break; }
                const bool coal = gi("g_coal") == 1;
                if (t == pending) {
                    if (gi("g_coal") == 0 && ga("need", 0) > 0) ++relights;
                    else { relit_ok = false; why = ": after the A tap at tick " + std::to_string(t) + " g_coal " + num(gi("g_coal")) + " need[0] " + num(ga("need", 0)); }
                    pending = -1;
                } else if (coal && !coal_prev && pending < 0) {
                    if (!first_coal) first_coal = t;
                    pending = t + 10;
                }
                coal_prev = coal;
            }
            hcheck(!traps, "starve: every tick returns 0 over 1,800 ticks");
            hcheck(first_coal != 0 && first_coal - 30 <= 600, "starve: the first coal within 600 ticks of START (first coal at tick " + std::to_string(first_coal) + ")");
            hcheck(relit_ok, "starve: after each A tap g_coal == 0 and need[0] > 0" + why);
            hcheck(relights >= 2, "starve: at least 2 relights (got " + std::to_string(relights) + ")");
        }
    }

    section(24, "HOMEFIRE save integrity");
    {
        // each case: the unpatched cart cold-loaded on empty slots, the snapshot written, then ec_reset
        auto start_with = [&](const std::vector<int64_t>& w, const std::string& tag) {
            if (!home_start(src, tag)) return false;
            int32_t* s = ec_saves();
            for (size_t i = 0; i < 64; ++i) s[i] = int32_t(w[i]);
            (void)ec_saves_dirty();
            const int rc = ec_reset();
            hcheck(rc == 0, tag + ": ec_reset returns 0 (got " + std::to_string(rc) + ")");
            return true;
        };
        if (words.size() != 64 || !decode_save(words).valid) {
            hcheck(false, "integrity: the section 21 snapshot is not a valid save, cases skipped");
        } else {
            {   // (a) checksum slot + 1
                std::vector<int64_t> w = words;
                w[63] += 1;
                if (start_with(w, "integrity (a)")) {
                    hcheck(gi("g_has_save") == 0 && gi("g_mode") == 0, "integrity (a): slot 63 + 1: g_has_save == 0 and g_mode == 0 (got " + num(gi("g_has_save")) + "/" + num(gi("g_mode")) + ")");
                    for (int t = 1; t <= 31; ++t) home_tick(t, t == 30 ? 64 : 0, "integrity (a)");
                    check_new_game("integrity (a): after START");
                }
            }
            {   // (b) slots 8..63 zeroed
                std::vector<int64_t> w = words;
                for (size_t i = 8; i < 64; ++i) w[i] = 0;
                if (start_with(w, "integrity (b)"))
                    hcheck(gi("g_has_save") == 0, "integrity (b): slots 8..63 zeroed: g_has_save == 0 (got " + num(gi("g_has_save")) + ")");
            }
            {   // (c) version 2 with a correct checksum
                std::vector<int64_t> w = words;
                w[0] = 1212547072 + 2;
                w[63] = checksum(w);
                if (start_with(w, "integrity (c)"))
                    hcheck(gi("g_has_save") == 0, "integrity (c): HF_MAGIC + 2 with a correct checksum: g_has_save == 0 (got " + num(gi("g_has_save")) + ")");
            }
            {   // (d) floor item 0 moved onto the entry tile
                std::vector<int64_t> w = words;
                const SaveView v = decode_save(w);
                const int64_t n = 5 + v.house;
                w[14] = (w[14] & 63) | ((n - 2) << 6) | (int64_t(0) << 10);
                w[63] = checksum(w);
                if (start_with(w, "integrity (d)")) {
                    hcheck(gi("g_has_save") == 1, "integrity (d): g_has_save == 1 (got " + num(gi("g_has_save")) + ")");
                    hcheck(gi("ob_n") == v.ob_n - 1, "integrity (d): the item on the entry tile is dropped: ob_n == " + num(v.ob_n - 1) + " (got " + num(gi("ob_n")) + ")");
                }
            }
        }
    }
}

static void sec_home_report(const HomeRun& r) {
    section(25, "HOMEFIRE report (information)");
    const double avg = r.sum_units > 0 ? double(r.sum_units) / 3600.0 : 0.0;
    std::printf("homefire home: entry_units=%d avg_units=%.0f peak_units=%d us_per_tick=%.1f audio=%ld\n", r.entry_units, avg, r.peak_units,
                r.us_per_tick, r.audio_total);
    std::printf("homefire fnv @600=%08x @1800=%08x @3600=%08x\n", r.fnv[0], r.fnv[1], r.fnv[2]);
}

static void sec_gates(const std::string& ember_src, const std::string& hello_src, const std::string& home_src, Digests* dg) {
    sec_compile(ember_src, hello_src, home_src);
    section(4, "LAST EMBER std run");
    dg->ember = run_std(ember_src);
    section(5, "determinism");
    const RunResult again = run_std(ember_src);
    check(again.ok && dg->ember.ok, "two identical std runs completed");
    for (int i = 0; i < 3; ++i)
        check(again.fnv[i] == dg->ember.fnv[i], "second run FNV #" + std::to_string(i) + " matches the first (" + std::to_string(dg->ember.fnv[i]) + " vs " + std::to_string(again.fnv[i]) + ")");
    section(6, "HELLO run");
    dg->hello = run_hello(hello_src);
    const RunResult hello2 = run_hello(hello_src);
    check(hello2.fnv[0] == dg->hello.fnv[0], "second hello run has the same FNV");
    sec_swap(ember_src);
}

// ------------------------------------------------------------------ HOMEFIRE furniture fixes (wave 3, part 1)
// Section 32 is numbered clear of 26-31, the save, dream, promotion and event sections of wave 3 (sec_wave3).
// "t:mask,t:mask,..." as console_run's --input: the mask holds from tick t until the next entry.
static std::vector<int> mask_script(const std::string& spec, int n) {
    std::vector<int> m(size_t(n) + 2, 0);
    std::vector<std::pair<int, int>> ev;
    size_t i = 0;
    while (i < spec.size()) {
        const size_t c = spec.find(':', i);
        if (c == std::string::npos) break;
        size_t e = spec.find(',', c);
        if (e == std::string::npos) e = spec.size();
        ev.emplace_back(std::atoi(spec.substr(i, c - i).c_str()), std::atoi(spec.substr(c + 1, e - c - 1).c_str()));
        i = e + 1;
    }
    int cur = 0;
    size_t k = 0;
    for (int t = 0; t <= n + 1; ++t) {
        while (k < ev.size() && ev[k].first <= t) cur = ev[k++].second;
        m[size_t(t)] = cur;
    }
    return m;
}
static std::vector<int64_t> fixture_words(const char* name) {
    std::vector<int64_t> w;
    const std::string s = fixture(name);
    const char* p = s.c_str();
    char* end = nullptr;
    for (;;) {
        const long long v = std::strtoll(p, &end, 10);
        if (end == p) break;
        w.push_back(v);
        p = end;
    }
    return w;
}
// The unpatched cart cold-loaded, the words written, then ec_reset (the way a page reload reads a save).
// `old` with the body of every sprite(r"""...""", NAME); that `cur` also defines replaced by cur's body, so two cart
// versions can be compared with the same art. Sprites only in one of them are left alone.
static std::string with_sprite_art(const std::string& old, const std::string& cur) {
    auto bodies = [](const std::string& s) {
        std::vector<std::tuple<size_t, size_t, std::string>> out;   // body start, body end, NAME
        static const std::string open = "sprite(r\"\"\"\n", close = "\"\"\", ";
        for (size_t p = s.find(open); p != std::string::npos; p = s.find(open, p + 1)) {
            const size_t b = p + open.size(), e = s.find(close, b);
            if (e == std::string::npos) break;
            const size_t n0 = e + close.size(), n1 = s.find(')', n0);
            if (n1 == std::string::npos) break;
            out.emplace_back(b, e, s.substr(n0, n1 - n0));
        }
        return out;
    };
    std::map<std::string, std::string> art;
    for (const auto& [b, e, name] : bodies(cur)) art[name] = cur.substr(b, e - b);
    std::string out = old;
    const auto ob = bodies(old);
    for (auto it = ob.rbegin(); it != ob.rend(); ++it) {
        const auto& [b, e, name] = *it;
        const auto f = art.find(name);
        if (f != art.end()) out.replace(b, e - b, f->second);
    }
    return out;
}

static bool furn_boot(const std::string& src, const std::vector<int64_t>& w, const std::string& tag) {
    if (!home_start(src, tag)) return false;
    int32_t* s = ec_saves();
    for (size_t i = 0; i < 64 && i < w.size(); ++i) s[i] = int32_t(w[i]);
    (void)ec_saves_dirty();
    const int rc = ec_reset();
    hcheck(rc == 0, tag + ": ec_reset returns 0 (got " + std::to_string(rc) + ")");
    return rc == 0;
}
static std::vector<int64_t> with_checksum(std::vector<int64_t> w) {
    w[63] = checksum(w);
    return w;
}

// Ticks `from..to` of a mask script on the booted game. `obs(t)` runs right after the tick returns and before the saves flag is
// drained, so a check can read ec_saves_dirty() itself.
static bool fx_ticks(const std::vector<int>& m, int from, int to, const std::string& tag, const std::function<void(int)>& obs) {
    for (int t = from; t <= to; ++t) {
        const int trc = ec_tick(m[size_t(t)]);
        if (trc != 0) {
            hcheck(false, tag + ": tick " + std::to_string(t) + " returned " + std::to_string(trc));
            for (const Rec& x : diag()) std::printf("  %s %d:%d %s\n", x.kind.c_str(), x.line, x.col, x.msg.c_str());
            return false;
        }
        if (obs) obs(t);
        (void)ec_saves_dirty();
    }
    return true;
}
static void sec_furniture(const std::string& src) {
    HomeGate gate;
    section(32, "HOMEFIRE furniture fixes (S, W, 2, 4 and the hearth rule)");

    // Every fixture is a 64-word line whose slot 63 verifies, and loads as a save (the bad extension block is ignored).
    static const char* const names[] = {"homefire_v1_day2_localhost.txt", "homefire_v1_day4.txt", "homefire_v1_day4_badext.txt",
        "homefire_ext_day4.txt", "homefire_ext_day4_otherhome.txt", "homefire_ext_day4_morexp.txt", "homefire_ext_day4_clamp.txt",
        "homefire_v1_day6.txt", "homefire_v1_day7_h22.txt", "homefire_ext_day6_h8.txt", "homefire_v1_day9_h15.txt",
        "homefire_v1_day5_h10.txt", "homefire_v1_day4_h9.txt", "homefire_v1_day4_cot.txt", "homefire_w4_full.txt"};
    for (const char* nm : names) {
        const std::vector<int64_t> w = fixture_words(nm);
        const bool ok = w.size() == 64 && checksum(w) == w[63];
        hcheck(ok, std::string("fixture ") + nm + ": 64 words and slot 63 == checksum of slots 0..37");
        if (!ok) continue;
        if (furn_boot(src, w, std::string("fixture ") + nm))
            hcheck(gi("g_has_save") == 1, std::string("fixture ") + nm + ": loads as a save (g_has_save == 1)");
    }

    const std::vector<int64_t> cot = fixture_words("homefire_v1_day4_cot.txt");
    if (cot.size() != 64) return;

    // F1 (#4): moving the lamp and staying in DESIGN mode saves slot 19 (HEAD left 262).
    if (furn_boot(src, cot, "F1")) {
        const std::vector<int> m = mask_script("30:16,31:0,40:128,41:0,50:2,51:0,60:2,61:0,70:2,71:0,80:16,81:0,90:8,91:0,100:16,101:0", 120);
        bool ok = true;
        for (int t = 1; t <= 120 && ok; ++t) ok = home_tick(t, m[size_t(t)], "F1");
        hcheck(ok && save_words()[19] == 1286, "F1: after the lamp move, slot 19 == 1286 (HEAD 262): got " + num(save_words()[19]));
        hcheck(gi("g_mode") == 2, "F1: still in DESIGN mode (g_mode == 2): got " + num(gi("g_mode")));
    }

    // F2 (#2): picking up the chair Wick sits on lets him stand up (HEAD: w_seat 1, w_obj 3, w_state 2).
    if (furn_boot(src, cot, "F2")) {
        const std::vector<int> m = mask_script("30:16,31:0,40:1,41:0,50:8,51:0,60:8,61:0,70:16,71:0,80:16,81:0,200:128,201:0,210:16,211:0,220:2,221:0,230:2,231:0,250:16,251:0,270:128,271:0", 240);
        bool ok = true;
        int64_t seat[2] = {-1, -1}, obj[2] = {-2, -2}, st[2] = {-1, -1};
        for (int t = 1; t <= 240 && ok; ++t) {
            ok = home_tick(t, m[size_t(t)], "F2");
            if (t == 212 || t == 232) {
                const int j = t == 232 ? 1 : 0;
                seat[j] = gi("w_seat"); obj[j] = gi("w_obj"); st[j] = gi("w_state");
            }
        }
        for (int j = 0; j < 2; ++j)
            hcheck(ok && seat[j] == 0 && obj[j] == -1 && st[j] == 0,
                   std::string("F2: at t") + (j ? "232" : "212") + " w_seat == 0, w_obj == -1, w_state == 0 (HEAD 1, 3, 2): got " + num(seat[j]) + " " + num(obj[j]) + " " + num(st[j]));
    }

    // F3 (W): the turned COT. Wick's pose follows the flip, so the t3000 frame is not HEAD's (0a7ffbf8).
    // Day 4 is a RAIN day (wave 3), so on the combined cart the frame is 64aef418 (Part 1 alone gave 5f558efb).
    // The iso redraw of the cot and the armchair (mattress up to the headboard, arms on the sides) made it 9aaf6d7e;
    // the headboard 1 px lower (its apex inside the sprite) and the audit redraws of the crate and bench make it 20cdf305.
    if (furn_boot(src, cot, "F3")) {
        const std::vector<int> m = mask_script("30:64,31:0", 3000);
        bool ok = true;
        for (int t = 1; t <= 3000 && ok; ++t) ok = home_tick(t, m[size_t(t)], "F3");
        const uint32_t f = fnv_fb();
        hcheck(ok && f == 0x20cdf305u, "F3: the turned COT sleep frame at t3000 is 20cdf305 (audit redraws; iso cot and armchair 9aaf6d7e; before them 1c6c9b10, before the night rain colour fix 64aef418; Part 1 alone 5f558efb, HEAD 0a7ffbf8): got " + hx(f));
        hcheck(ok && gi("w_state") == 3 && gi("w_obj") == 2, "F3: Wick is asleep on object 2 (w_state 3): got state " + num(gi("w_state")) + " obj " + num(gi("w_obj")));
        hcheck(ok && gi("w_hidden") == 0, "F3: asleep on the cot in the clear, no see-through shape (w_hidden 0): got " + num(gi("w_hidden")));
    }

    // F4 (x-ray 3a): with his scarf (level 6 here) Wick stands behind a tall item and his see-through shape must not flicker.
    // Day 7 home with ONE item, put at (x, y): the tall kind 15 at (5,3) stands in front of the spot where Wick works from about
    // tick 480 (state 2, his pose changes every 14 ticks); HEAD's probes flipped w_hidden 0/1 every 14 to 42 ticks there.
    {
        const std::vector<int64_t> d7 = fixture_words("homefire_v1_day7_h22.txt");
        for (int pass = 0; pass < 2 && d7.size() == 64; ++pass) {
            std::vector<int64_t> room = d7;
            for (int i = 14; i < 38; ++i) room[size_t(i)] = 0;
            if (pass == 0) room[14] = (15 + 1) | (5 << 6) | (3 << 10);   // kind 15, x 5, y 3, unturned
            room = with_checksum(room);
            const std::string tag = pass == 0 ? "F4 behind a tall item" : "F4 open room";
            if (!furn_boot(src, room, tag)) continue;
            const std::vector<int> m = mask_script("10:64,11:0", 700);
            bool ok = true;
            int flips = 0, hidden_ticks = 0, shown_ticks = 0;
            int zh_body = 0, zh_zero = 0;   // ticks with w_zh 27 or 28 (his body pixels behind the tall item), ticks with w_zh 0
            int64_t prev = -1;
            for (int t = 1; t <= 700 && ok; ++t) {
                ok = home_tick(t, m[size_t(t)], tag);
                const int64_t h = gi("w_hidden");
                if (t >= 480) {
                    const int64_t zh = gi("w_zh");
                    if (zh == 27 || zh == 28) ++zh_body;
                    if (zh == 0) ++zh_zero;
                    if (prev >= 0 && h != prev) ++flips;
                    prev = h;
                    (h != 0 ? hidden_ticks : shown_ticks)++;
                }
            }
            if (pass == 0)
                hcheck(ok && flips == 0 && hidden_ticks == 221, tag + ": w_hidden is steady 1 over ticks 480..700 (HEAD flipped about every 14..42 ticks): flips " + num(flips) + ", hidden ticks " + num(hidden_ticks) + " of 221");
            else
                hcheck(ok && flips == 0 && shown_ticks == 221 && gi("g_level") == 6, tag + ": w_hidden stays 0 over ticks 480..700 with the scarf on: flips " + num(flips) + ", shown ticks " + num(shown_ticks) + " of 221");
            // w_zh is his body pixels the depth test rejected this frame: 27 (front pose) or 28 (use pose) on 183 of the 221 ticks behind
            // the tall item (the other 38 ticks he is mostly or wholly behind it: 47, 42 or 35), none in the open room
            if (pass == 0)
                hcheck(ok && zh_body == 183 && zh_zero == 0, tag + ": w_zh is 27 or 28 on 183 of 221 ticks and never 0: got " + std::to_string(zh_body) + " and " + std::to_string(zh_zero) + " zero");
            else
                hcheck(ok && zh_zero == 221 && zh_body == 0, tag + ": w_zh is 0 on all 221 ticks in the open room: got " + std::to_string(zh_zero));
        }
    }

    // F5: he walks behind furniture (hidden), then starts work at the hearth in the open with the scarf over his waist probes:
    // the shape must go at once, not stay up for about 26 ticks (round 1 held the walking answer). Day 7 save, CONTINUE.
    {
        const std::vector<int64_t> d7 = fixture_words("homefire_v1_day7_h22.txt");
        if (d7.size() == 64 && furn_boot(src, d7, "F5 stale shape")) {
            const std::vector<int> m = mask_script("30:64,31:0", 5030);
            int64_t h4983 = -1, h4984 = -1, st4984 = -1, h4984z = -1;
            int stale = 0;
            bool ok = true;
            for (int t = 1; t <= 5030 && ok; ++t) {
                ok = home_tick(t, m[size_t(t)], "F5 stale shape");
                if (t == 4983) h4983 = gi("w_hidden");
                if (t == 4984) { h4984 = gi("w_hidden"); st4984 = gi("w_state"); h4984z = gi("w_zh"); }
                if (t >= 4990 && t <= 5009 && gi("w_hidden") != 0) ++stale;
            }
            hcheck(ok && h4983 == 1 && st4984 == 2 && h4984 == 0 && stale == 0, "F5: hidden while walking at t4983, shown the tick he starts work (t4984) and stays shown to t5009: got " + num(h4983) + " " + num(h4984) + " state " + num(st4984) + " stale ticks " + std::to_string(stale));
            // the feet (rows -3..-1) are behind the music box and the planter, so 9 body pixels fail the depth test, yet no probe is covered
            hcheck(ok && h4984z == 9 && h4984 == 0, "F5: w_zh is 9 at t4984 while w_hidden is 0: got " + num(h4984z) + " " + num(h4984));
        }
    }

    // F6: the sweep's worst case. v1_day4 (CONTINUE): Wick walks past the edge of the canopy bed between ticks 3100 and 3720;
    // the colour-compare x-ray blinked real Wick for 2 to 5 ticks at t3133..3143 and t3692..3701. With the sentinel probes
    // (the depth probes read the same) and the old art his shape went up once (t3112) and down once (t3702). With the iso
    // quilt bed (a thin headboard and a low mattress in place of a full-height slab) he is truly in view from t3133 to
    // t3147, feet behind the mattress, so the shape is up t3110..3132, down 15 ticks, up t3148..3701. No stretch is
    // shorter than XRAY_HOLD + 1 ticks: no blink.
    {
        const std::vector<int64_t> d4 = fixture_words("homefire_v1_day4.txt");
        if (d4.size() == 64 && furn_boot(src, d4, "F6 walk past the edge")) {
            const std::vector<int> m = mask_script("30:64,31:0", 3720);
            bool ok = true;
            std::string flips;
            int64_t prev = -1, last = 3100, shortest = 1 << 30;
            uint32_t f3128 = 0, f3332 = 0;
            for (int t = 1; t <= 3720 && ok; ++t) {
                ok = home_tick(t, m[size_t(t)], "F6 walk past the edge");
                if (t == 3128) f3128 = fnv_fb();
                if (t == 3332) f3332 = fnv_fb();
                const int64_t h = gi("w_hidden");
                if (t >= 3100) {
                    if (prev >= 0 && h != prev) {
                        flips += (flips.empty() ? "" : " ") + std::string(h != 0 ? "up" : "down") + std::to_string(t);
                        if (!flips.empty() && last > 3100) shortest = std::min<int64_t>(shortest, t - last);
                        last = t;
                    }
                    prev = h;
                }
            }
            // The see-through look (the user's pick V1, 2026-12-09): only the hidden part of him turns FOG with a VOID outline (BEHIND
            // test), the parts in view keep their colours. t3128: his feet behind the quilt bed; t3332: most of him behind the canopy.
            // With the whole-body FOG shape (V2) these frames were 0f472a6f and bb3741e1.
            hcheck(ok && f3128 == 0x7dee20b6u && f3332 == 0xabfce8ccu, "F6: the see-through frames at t3128 and t3332 are 7dee20b6 and abfce8cc (V1, hidden part only): got " + hx(f3128) + " " + hx(f3332));
            hcheck(ok && flips == "up3110 down3133 up3148 down3702" && shortest >= 7, "F6: over ticks 3100..3720 w_hidden is up3110 down3133 up3148 down3702 and no stretch is under 7 ticks (HEAD flipped 8 times; old art up3112 down3702): got " + flips + ", shortest " + std::to_string(shortest));
        }
    }

    // F7: the walking hold. v1_day4_h9 (CONTINUE): Wick walks out from behind furniture around t6294..6313. The hold counts
    // a tile centre of a longer walk (path tiles left) as still walking and lasts 6 ticks, so a gap of up to 5 ticks (2 px
    // at STEP 16 to 20) between two items no longer blinks him (at STEP 24 a 2 px gap lasts 6 ticks and can still drop the
    // shape for 1 tick); the shape that went up at t6294 (the tick he is first covered) now falls at t6313 (hold 4: t6311).
    // t6282 and t6418 are tile centres in the middle of a path (w_p 0, tiles left) and t6419..6422 the next step's first
    // ticks: the hold must keep the shape up on all six (a hold that only counted w_p != 0 drops it).
    {
        const std::vector<int64_t> h9 = fixture_words("homefire_v1_day4_h9.txt");
        if (h9.size() == 64 && furn_boot(src, h9, "F7 walking hold")) {
            const std::vector<int> m = mask_script("30:64,31:0", 6430);
            bool ok = true;
            int64_t prev = -1, up = -1, down = -1;
            int mid_hidden = 0, mid_n = 0;
            for (int t = 1; t <= 6430 && ok; ++t) {
                ok = home_tick(t, m[size_t(t)], "F7 walking hold");
                const int64_t h = gi("w_hidden");
                if (t >= 6290 && t <= 6330) {
                    if (prev >= 0 && h != prev) (h != 0 ? up : down) = t;
                    prev = h;
                }
                if (t == 6282 || (t >= 6418 && t <= 6422)) { ++mid_n; mid_hidden += int(h); }
            }
            hcheck(ok && up == 6294 && down == 6313, "F7: w_hidden up at t6294 and down at t6313 (hold 4: t6311): up " + std::to_string(up) + " down " + std::to_string(down));
            hcheck(ok && mid_n == 6 && mid_hidden == 6, "F7: w_hidden stays 1 at the mid-path ticks t6282 and t6418..6422 (tile centres at t6282 and t6418, tiles left): " + std::to_string(mid_hidden) + " of " + std::to_string(mid_n));
        }
    }

    // The turned STRAW PILE (kind 0, no pillow) keeps today's pose. On the wave 2 cart (fixture) the t3000 frame is 2bddb2c0, HEAD's.
    // The wave 3 cart adds only the "A ON WICK: JOIN THE DREAM" prompt (JOIN HIS DREAM before F2) on the message line (Wick is asleep on night 2 and
    // nobody pressed a button), so every row above the message line is identical once both carts draw the same sprite art
    // (the room holds the crate and the bench, redrawn since wave 2): the reference is the wave 2 cart with every sprite()
    // body replaced by the current cart's.
    {
        const std::vector<int64_t> loc = fixture_words("homefire_v1_day2_localhost.txt");
        const std::string old = fixture("homefire_wave2.ember");
        const std::string old_art = with_sprite_art(old, src);
        std::vector<uint8_t> ref;
        const int fw = ec_width(), fh = ec_height();
        for (int pass = 0; pass < 3 && loc.size() == 64 && !old.empty(); ++pass) {
            const std::string tag = pass == 0 ? "straw wave 2" : (pass == 1 ? "straw wave 2 current art" : "straw");
            if (!furn_boot(pass == 0 ? old : (pass == 1 ? old_art : src), loc, tag)) continue;
            const std::vector<int> m = mask_script("30:64,31:0", 3000);
            const bool ok = fx_ticks(m, 1, 3000, tag, nullptr);
            const uint32_t f = fnv_fb();
            if (pass == 0) {
                hcheck(ok && f == 0x2bddb2c0u, "straw: the wave 2 cart's t3000 frame is 2bddb2c0 (HEAD's): got " + hx(f));
            } else if (pass == 1) {
                hcheck(ok && old_art != old, "straw: the wave 2 cart takes the current sprite art");
                ref.assign(ec_framebuffer(), ec_framebuffer() + size_t(fw) * size_t(fh));
            } else {
                int first_diff = -1, last_diff = -1;
                for (int y = 0; y < fh && ref.size() == size_t(fw) * size_t(fh); ++y)
                    for (int x = 0; x < fw; ++x)
                        if (ec_framebuffer()[y * fw + x] != ref[size_t(y) * size_t(fw) + size_t(x)]) { if (first_diff < 0) first_diff = y; last_diff = y; }
                hcheck(ok && f == 0x695e253eu, "straw: the frame at t3000 is 695e253e (fb03cb32 before F2 changed the prompt to JOIN THE DREAM; 401fef80 before the audit redraws of the crate and bench): got " + hx(f));
                hcheck(ok && first_diff >= 124 && last_diff < 132, "straw: the wave 3 frame differs from the wave 2 frame (same sprite art) only on the message line (rows 124..131): got rows " + std::to_string(first_diff) + ".." + std::to_string(last_diff));
            }
        }
    }

    // The hearth must have its back against a wall (floor_reason, kind 19). A level 6 home with one stool at (0,4) and
    // 5000 beads; buy the HEARTH from the catalogue (it opens on the cursor at (1,0)), then probe spots.
    {
        std::vector<int64_t> room(64, 0);
        room[0] = 1212547073; room[1] = 458753; room[2] = 5000; room[3] = 1400; room[5] = 734823200; room[6] = 103300;
        room[14] = 4098;
        room = with_checksum(room);
        if (furn_boot(src, room, "hearth")) {
            std::string spec = "30:16,31:0,40:128,41:0,50:32,51:0,60:2,61:0,70:2,71:0,80:2,81:0,90:8,91:0,100:2,101:0,110:16,111:0";
            // t120 DOWN (1,1); t130 LEFT (0,1); t140 A (refused); t150 UP (0,0); t160 SELECT (turn); t170 RIGHT (1,0);
            // t180 LEFT (0,0); t190 DOWN (0,1); t200 A (place)
            const int steps[] = {120, 8, 130, 1, 140, 16, 150, 4, 160, 128, 170, 2, 180, 1, 190, 8, 200, 16};
            for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i += 2)
                spec += "," + std::to_string(steps[i]) + ":" + std::to_string(steps[i + 1]) + "," + std::to_string(steps[i] + 1) + ":0";
            const std::vector<int> m = mask_script(spec, 220);
            struct Obs { int64_t hold, cx, cy, ok, hr, obn, toast; };
            Obs ob[221] = {};
            bool ok = true;
            for (int t = 1; t <= 210 && ok; ++t) {
                ok = home_tick(t, m[size_t(t)], "hearth");
                ob[t] = {gi("g_hold_k"), gi("g_cx"), gi("g_cy"), gi("d_ok"), gi("d_hr"), gi("ob_n"), ga("ts_id", 0)};
            }
            auto at = [&](int t, const char* what, int64_t cx, int64_t cy, int64_t hr, int64_t want_ok) {
                const Obs& o = ob[t];
                hcheck(ok && o.hold == 19 && o.cx == cx && o.cy == cy && o.hr == hr && o.ok == want_ok,
                       std::string("hearth: ") + what + ": d_ok == " + num(want_ok) + " at (" + num(cx) + "," + num(cy) + ") turn " + num(hr) +
                           ": got d_ok " + num(o.ok) + " at (" + num(o.cx) + "," + num(o.cy) + ") turn " + num(o.hr) + " holding " + num(o.hold));
            };
            at(115, "unturned along the back wall (1,0) is accepted", 1, 0, 0, 0);
            at(125, "unturned with no wall behind it (1,1) is refused (26)", 1, 1, 0, 26);
            at(135, "unturned side-on against the left wall (0,1) is refused (26; HEAD accepted it)", 0, 1, 0, 26);
            hcheck(ok && ob[145].toast == 26 && ob[145].obn == 1 && ob[145].hold == 19, "hearth: A on the side-on spot shows the refusal (toast 26) and places nothing: got toast " + num(ob[145].toast) + " ob_n " + num(ob[145].obn));
            at(155, "unturned in the corner (0,0) is accepted", 0, 0, 0, 0);
            at(165, "turned in the corner (0,0) is accepted", 0, 0, 1, 0);
            at(175, "turned along the back wall (1,0) is refused (26; HEAD accepted it)", 1, 0, 1, 26);
            at(185, "turned in the corner again (0,0) is accepted", 0, 0, 1, 0);
            hcheck(ok && ob[195].hold == 19 && ob[195].cx == 0 && ob[195].cy == 1 && ob[195].hr == 1 && ob[195].ok == 0, "hearth: turned against the left wall (0,1) is accepted: got d_ok " + num(ob[195].ok) + " at (" + num(ob[195].cx) + "," + num(ob[195].cy) + ")");
            hcheck(ok && ob[205].hold == -1 && ob[205].obn == 2, "hearth: A places it (g_hold_k == -1, ob_n == 2): got hold " + num(ob[205].hold) + " ob_n " + num(ob[205].obn));
            // kind 19 + 1, x 0, y 1, turned: 20 + 1024 + 16384
            hcheck(ok && save_words()[15] == 17428, "hearth: the placed hearth is saved in slot 15 as 17428: got " + num(save_words()[15]));
        }
        // A save that already holds a side-on hearth loads as it was (placement rules run only when placing).
        std::vector<int64_t> old = room;
        old[15] = 20 + 1024;   // kind 19 unturned at (0,1)
        old = with_checksum(old);
        if (furn_boot(src, old, "hearth load")) {
            hcheck(gi("g_has_save") == 1 && gi("ob_n") == 2 && ga("ob_k", 1) == 19 && ga("ob_x", 1) == 0 && ga("ob_y", 1) == 1 && ga("ob_r", 1) == 0,
                   "hearth load: a save with a side-on hearth keeps it (ob_n 2, kind 19 at (0,1), unturned): got ob_n " + num(gi("ob_n")) + " k " + num(ga("ob_k", 1)));
            bool ok = true;
            const std::vector<int> m = mask_script("30:64,31:0", 400);
            for (int t = 1; t <= 400 && ok; ++t) ok = home_tick(t, m[size_t(t)], "hearth load");
            const std::vector<int64_t> now = save_words();
            hcheck(ok && now[14] == old[14] && now[15] == old[15], "hearth load: slots 14 and 15 are unchanged after 400 ticks");
        }
    }
}

// ------------------------------------------------------------------ HOMEFIRE wave 3 sections 26-31 (plan_CART2_LIFESIM 5.1)
static std::string words_str(const std::vector<int64_t>& w, size_t a, size_t b) {
    std::string s;
    for (size_t i = a; i < b && i < w.size(); ++i) s += (i > a ? " " : "") + num(w[i]);
    return s;
}
static int64_t ext_sum31(const std::vector<int64_t>& w) {   // slot 47: the checksum formula over slots 38..46
    int64_t c = 0;
    for (size_t i = 38; i < 47; ++i) c = (c * 31 + w[i]) & 0x7fffffff;
    return c;
}

// ------------------------------------------------------------------ HOMEFIRE wave 4: furniture (plan_HOMEFIRE_WAVE4 2, 7.2)
static const char* const kOldFixtures[] = {"homefire_v1_day2_localhost.txt", "homefire_v1_day4.txt", "homefire_v1_day4_badext.txt",
    "homefire_ext_day4.txt", "homefire_ext_day4_otherhome.txt", "homefire_ext_day4_morexp.txt", "homefire_ext_day4_clamp.txt",
    "homefire_v1_day6.txt", "homefire_v1_day7_h22.txt", "homefire_ext_day6_h8.txt", "homefire_v1_day9_h15.txt",
    "homefire_v1_day5_h10.txt", "homefire_v1_day4_h9.txt", "homefire_v1_day4_cot.txt"};

// What a freshly loaded cart holds of the house: the counts, every item and the block values, as one string.
static std::string house_state(int walls) {
    std::string r;
    for (const char* g : {"g_has_save", "g_house", "ob_n", "wall_n", "g_beads", "g_xp", "g_rank", "g_merit", "dr_best", "dr_last"}) r += num(gi(g)) + " ";
    for (int i = 0; i < 24; ++i) r += num(ga("ob_k", i)) + "," + num(ga("ob_x", i)) + "," + num(ga("ob_y", i)) + "," + num(ga("ob_r", i)) + " ";
    for (int i = 0; i < walls; ++i) r += num(ga("wall_k", i)) + "," + num(ga("wall_s", i)) + " ";
    return r;
}

// Loads `w` into `cart`, records the loaded house, then CONTINUE and a DESIGN round trip (a save). Returns false on a trap.
static bool design_round_trip(const std::string& cart, int walls, const std::vector<int64_t>& w, const std::string& tag, std::string* loaded, std::vector<int64_t>* saved) {
    if (!furn_boot(cart, w, tag)) return false;
    *loaded = house_state(walls);
    const std::vector<int> m = mask_script("30:64,31:0,60:128,61:0,90:128,91:0", 120);
    const bool ok = fx_ticks(m, 1, 120, tag, nullptr);
    *saved = save_words();
    return ok;
}

// A tap: the button for one tick, then a release tick.
struct Driver {
    int t = 0;
    bool ok = true;
    std::string tag;
    void tap(int mask) {
        for (int m : {mask, 0}) { if (ok) ok = home_tick(++t, m, tag); }
    }
    void idle(int n) { for (int i = 0; i < n; ++i) { if (ok) ok = home_tick(++t, 0, tag); } }
    int64_t toast0() { return ga("ts_id", 0); }
};

// B opens the catalogue, then the d-pad walks to card `sel` of tab `tab`.
static void open_card(Driver& d, int tab, int sel) {
    d.tap(32);
    for (int i = 0; i < 60 && d.ok; ++i) {
        const int64_t t = gi("cat_tab"), c = gi("cat_sel");
        if (t != tab) { d.tap(1); continue; }
        if (c == sel) break;
        if (c / 3 > sel / 3) d.tap(4);
        else if (c / 3 < sel / 3) d.tap(8);
        else d.tap(c < sel ? 2 : 1);
    }
}

// Buys the first card of the floor tab (the STOOL) and places it on the first tile the room accepts.
static bool buy_and_place_stool(Driver& d, bool* refused28) {
    const int64_t n0 = gi("ob_n");
    open_card(d, 0, 0);              // card 0 of the floor tab is the STOOL
    d.tap(16);                       // A: buy
    if (gi("g_hold_k") != 3) { *refused28 = d.toast0() == 28; d.tap(32); return false; }
    int dir = 2;
    for (int i = 0; i < 90 && d.ok && gi("ob_n") == n0; ++i) {
        d.tap(16);
        if (gi("ob_n") != n0) break;
        const int64_t x = gi("g_cx");
        if (dir == 2 && x < gi("g_n") - 1) d.tap(2);
        else if (dir == 1 && x > 0) d.tap(1);
        else { d.tap(8); dir = dir == 2 ? 1 : 2; }
    }
    return d.ok && gi("ob_n") == n0 + 1;
}

// Buys the wall card at `sel` of the wall tab (tab 5: WINDOW, CLOCK, PAINTING) and walks the wall segments until A places it.
static bool buy_and_place_wall(Driver& d, int sel, bool* refused29) {
    const int64_t w0 = gi("wall_n");
    open_card(d, 5, sel);
    d.tap(16);
    if (gi("g_hold_k") < 100) { *refused29 = d.toast0() == 29; d.tap(32); return false; }
    const int64_t n = gi("g_n");
    bool leftward = false;   // the right wall is walked to its end, then back toward the left wall
    for (int i = 0; i < 90 && d.ok && gi("wall_n") == w0; ++i) {
        d.tap(16);
        if (gi("wall_n") != w0) break;
        const int64_t s = gi("d_wall");
        if (s >= 16) {
            if (s == 16 + n - 1) leftward = true;
            d.tap(leftward ? 1 : 2);
        } else {
            d.tap(s < n - 1 ? 8 : 4);
        }
    }
    return d.ok && gi("wall_n") == w0 + 1;
}

static void sec_wave4_furniture(const std::string& src, int64_t* cost_avg, int64_t* cost_peak) {
    section(38, "HOMEFIRE wave 4: furniture and saves in both directions");
    const std::string wave3 = fixture("homefire_wave3.ember");
    const std::string wave2 = fixture("homefire_wave2.ember");

    // (a) every older save: the new cart loads the same house, rank, best and last as the wave 3 cart, and a DESIGN round trip writes slots 0..47 alike.
    for (const char* nm : kOldFixtures) {
        const std::vector<int64_t> w = fixture_words(nm);
        const std::string tag = std::string("old save ") + nm;
        std::string ln, lo;
        std::vector<int64_t> sn, so;
        const bool a = design_round_trip(src, 6, w, tag + " (wave 4)", &ln, &sn);
        const bool b = design_round_trip(wave3, 6, w, tag + " (wave 3)", &lo, &so);
        hcheck(a && b && ln == lo && ln.rfind("1 ", 0) == 0, tag + ": loads the same house, beads, XP, rank, merit, best and last as the wave 3 cart");
        bool same = a && b;
        for (size_t i = 0; i < 48 && same; ++i) same = sn[i] == so[i];
        hcheck(same, tag + ": a DESIGN round trip writes slots 0..47 as the wave 3 cart does");
        hcheck(a && sn[63] == checksum(sn), tag + ": slot 63 equals the checksum of slots 0..37");
    }

    // (c) 24 floor items and 9 walls: loaded whole, and a round trip leaves slots 8..47 as they were.
    const std::vector<int64_t> full = fixture_words("homefire_w4_full.txt");
    hcheck(full.size() == 64 && checksum(full) == full[63], "w4_full: 64 words and slot 63 == checksum of slots 0..37");
    if (full.size() == 64) {
        const SaveView v = decode_save(full);
        hcheck(v.valid && v.ob_n == 24 && v.wall_n == 9, "w4_full: decode_save reads 24 floor items and 9 walls: got " + num(v.ob_n) + " " + num(v.wall_n));
        std::string l;
        std::vector<int64_t> s;
        const bool ok = design_round_trip(src, 12, full, "w4_full", &l, &s);
        hcheck(ok && gi("ob_n") == 24 && gi("wall_n") == 9, "w4_full: loads with ob_n 24 and wall_n 9: got " + num(gi("ob_n")) + " " + num(gi("wall_n")));
        bool same = ok;
        for (size_t i = 8; i < 48 && same; ++i) same = s[i] == full[i];
        hcheck(same, "w4_full: after a DESIGN round trip slots 8..47 are unchanged");
        const SaveView back = decode_save(s);
        hcheck(ok && back.ob_n == 24 && back.wall_n == 9 && back.valid, "w4_full: the saved words decode to 24 floor items and 9 walls");

        // (d) the new save in older carts: both load it and keep what they can hold; their next save drops the rest (the rollback loss).
        const std::pair<const char*, const std::string*> olds[] = {{"wave 3", &wave3}, {"wave 2", &wave2}};
        for (const auto& o : olds) {
            const std::string tag = std::string("w4_full in the ") + o.first + " cart";
            std::string l2;
            std::vector<int64_t> s2;
            const bool ok2 = design_round_trip(*o.second, 6, full, tag, &l2, &s2);
            hcheck(ok2 && gi("g_has_save") == 1 && gi("ob_n") == 20 && gi("wall_n") == 6, tag + ": loads with ob_n 20 and wall_n 6: got " + num(gi("g_has_save")) + " " + num(gi("ob_n")) + " " + num(gi("wall_n")));
            hcheck(ok2 && s2[8] == 17 && s2[9] == 66 && s2[10] == 99 && s2[34] == 0 && s2[35] == 0 && s2[36] == 0 && s2[37] == 0,
                   tag + ": its next save drops the upper wall halves and the last four floor items (slots 8..10 = 17 66 99, 34..37 = 0): got " + words_str(s2, 8, 11) + " / " + words_str(s2, 34, 38));
        }
    }

    // (c2) a 7x7 room with 20 floor items, 7 walls (item 6 in the upper half) and an extension block that uses dr_lg and slot 42.
    const std::vector<int64_t> blk = fixture_words("homefire_w4_7x7_block.txt");
    hcheck(blk.size() == 64 && checksum(blk) == blk[63] && ext_sum31(blk) == blk[47], "w4_7x7_block: 64 words, slot 63 and slot 47 verify");
    if (blk.size() == 64) {
        std::string l;
        std::vector<int64_t> s;
        const bool ok = design_round_trip(src, 12, blk, "w4_7x7_block", &l, &s);
        hcheck(ok && gi("ob_n") == 20 && gi("wall_n") == 7 && gi("dr_lg") == 3 && ga("dr_bg", 1) == 1023 && ga("dr_bg", 2) == 1023 && ga("dr_bg", 3) == 1023,
               "w4_7x7_block: loads with ob_n 20, wall_n 7, dr_lg 3 and the other bests 1023: got " + num(gi("ob_n")) + " " + num(gi("wall_n")) + " " + num(gi("dr_lg")));
        bool same = ok;
        for (size_t i = 8; i < 63 && same; ++i) same = s[i] == blk[i];
        hcheck(same, "w4_7x7_block: after a DESIGN round trip slots 8..62 are unchanged");
        const std::pair<const char*, const std::string*> olds[] = {{"wave 3", &wave3}, {"wave 2", &wave2}};
        std::vector<int64_t> w3;
        for (const auto& o : olds) {
            const std::string tag = std::string("w4_7x7_block in the ") + o.first + " cart";
            std::string l2;
            std::vector<int64_t> s2;
            const bool ok2 = design_round_trip(*o.second, 6, blk, tag, &l2, &s2);
            if (!ok2) { hcheck(false, tag + ": round trip trapped"); continue; }
            if (o.second == &wave3) {
                w3 = s2;
                hcheck(gi("ob_n") == 16 && gi("wall_n") == 4, tag + ": loads with ob_n 16 and wall_n 4: got " + num(gi("ob_n")) + " " + num(gi("wall_n")));
                hcheck(s2[8] == 1 && s2[9] == 34 && s2[10] == 67 && s2[11] == 97 && s2[12] == 0 && s2[13] == 0,
                       tag + ": slots 8..13 = 1 34 67 97 0 0: got " + words_str(s2, 8, 14));
                hcheck(s2[40] == 67043342 && s2[42] == 0 && s2[47] == ext_sum31(s2) && s2[38] == blk[38] && s2[39] == blk[39] && s2[41] == blk[41],
                       tag + ": slot 40 = 67043342, slot 42 = 0, slot 47 valid, slots 38, 39, 41 kept: got " + words_str(s2, 38, 43) + " / " + num(s2[47]));
                bool rest = true;
                for (size_t i = 48; i < 63; ++i) rest = rest && s2[i] == blk[i];
                hcheck(rest, tag + ": slots 48..62 are kept");
            } else {
                bool sameHouse = w3.size() == 64, ext = true;
                for (size_t i = 8; i < 38 && sameHouse; ++i) sameHouse = s2[i] == w3[i];
                for (size_t i = 38; i < 48; ++i) ext = ext && s2[i] == blk[i];
                hcheck(sameHouse && ext, tag + ": writes the same house words as the wave 3 cart and leaves slots 38..47 untouched");
            }
        }
    }

    // (e) placing past the old caps, from the 20-item 8x8 house with 6 walls (day 9).
    const std::vector<int64_t> d9 = fixture_words("homefire_v1_day9_h15.txt");
    if (d9.size() == 64 && furn_boot(src, d9, "place past the caps")) {
        Driver d;
        d.tag = "place past the caps";
        d.tap(64);
        d.idle(30);
        d.tap(128);
        d.idle(5);
        bool refused28 = false, refused29 = false;
        bool stools = true;
        for (int i = 0; i < 4; ++i) stools = stools && buy_and_place_stool(d, &refused28);
        hcheck(d.ok && stools && gi("ob_n") == 24, "place: four STOOLs go down on free tiles of the 8x8 room (ob_n 24): got " + num(gi("ob_n")));
        std::vector<int64_t> s = save_words();
        hcheck(d.ok && (s[34] != 0 || s[35] != 0 || s[36] != 0 || s[37] != 0), "place: slots 34..37 now hold floor items: got " + words_str(s, 34, 38));
        const int64_t beads = gi("g_beads");
        const bool fifth = buy_and_place_stool(d, &refused28);
        hcheck(d.ok && !fifth && refused28 && gi("ob_n") == 24 && gi("g_beads") == beads, "place: a 25th floor item is refused with toast 28 and no beads are taken: got toast " + num(d.toast0()));
        bool walls = true;
        for (int i = 0; i < 3; ++i) walls = walls && buy_and_place_wall(d, i, &refused29);
        hcheck(d.ok && walls && gi("wall_n") == 9, "place: a WINDOW, a CLOCK and a PAINTING go on free segments (wall_n 9): got " + num(gi("wall_n")));
        s = save_words();
        hcheck(d.ok && ((s[8] >> 9) != 0 || (s[9] >> 9) != 0 || (s[10] >> 9) != 0), "place: bits 9-17 of slots 8..10 now hold the upper wall items: got " + words_str(s, 8, 11));
        const bool tenth = buy_and_place_wall(d, 0, &refused29);
        hcheck(d.ok && !tenth && refused29 && gi("wall_n") == 9, "place: a 10th wall item is refused with toast 29: got toast " + num(d.toast0()));
        const std::string before = house_state(12);
        const std::vector<int64_t> saved = save_words();
        hcheck(furn_boot(src, saved, "place reload") && house_state(12) == before && gi("ob_n") == 24 && gi("wall_n") == 9,
               "place: a cold reload of the new save brings back 24 floor items and 9 walls: got " + num(gi("ob_n")) + " " + num(gi("wall_n")));
    }

    // The user's own 5x5 room (7 floor items, 2 walls): the caps there are 10 and 3. 2,000 beads, so the caps are what refuses.
    const std::vector<int64_t> cot = fixture_words("homefire_v1_day4_cot.txt");
    if (cot.size() == 64) {
        std::vector<int64_t> rich = cot;
        rich[2] = 2000;
        rich = with_checksum(rich);
        if (furn_boot(src, rich, "5x5 caps")) {
            Driver d;
            d.tag = "5x5 caps";
            d.tap(64);
            d.idle(30);
            d.tap(128);
            d.idle(5);
            bool r28 = false, r29 = false;
            for (int i = 0; i < 3; ++i) buy_and_place_stool(d, &r28);
            hcheck(d.ok && gi("g_house") == 0 && gi("ob_n") == 10, "5x5: three more floor items fit under the new cap of 10 (ob_n 10): got " + num(gi("ob_n")));
            const bool more = buy_and_place_stool(d, &r28);
            hcheck(d.ok && !more && r28 && gi("ob_n") == 10, "5x5: the 11th floor item is refused (toast 28)");
            buy_and_place_wall(d, 0, &r29);
            hcheck(d.ok && gi("wall_n") == 3, "5x5: a third wall item fits under the new cap of 3: got " + num(gi("wall_n")));
            const bool wmore = buy_and_place_wall(d, 1, &r29);
            hcheck(d.ok && !wmore && r29 && gi("wall_n") == 3, "5x5: a fourth wall item is refused (toast 29)");
        }
    }

    // (f) the guard: a creator who sets the caps past the arrays still gets refused at 24 floor items and 12 wall items, with no trap.
    if (full.size() == 64) {
        std::string patched = src;
        const std::string cap1 = "const HOUSE_CAP: i64[4] = [10, 15, 20, 24];";
        const std::string cap2 = "const WALL_CAP: i64[4] = [3, 5, 7, 9];";
        const size_t p1 = patched.find(cap1), p2 = patched.find(cap2);
        hcheck(p1 != std::string::npos && p2 != std::string::npos, "guard: the caps lines are present");
        if (p1 != std::string::npos && p2 != std::string::npos) {
            patched.replace(p2, cap2.size(), "const WALL_CAP: i64[4] = [3, 5, 7, 20];");
            patched.replace(p1, cap1.size(), "const HOUSE_CAP: i64[4] = [10, 15, 20, 40];");
            if (furn_boot(patched, full, "guard")) {
                Driver d;
                d.tag = "guard";
                d.tap(64);
                d.idle(30);
                d.tap(128);
                d.idle(5);
                bool r28 = false, r29 = false;
                const bool floor25 = buy_and_place_stool(d, &r28);
                hcheck(d.ok && !floor25 && r28 && gi("ob_n") == 24, "guard: with HOUSE_CAP 40 the 25th floor item is still refused (toast 28), no trap");
                bool w = true;
                for (int i = 0; i < 3; ++i) w = w && buy_and_place_wall(d, i, &r29);
                const int64_t want = gi("wall_n");
                hcheck(d.ok && w && want == 12, "guard: with WALL_CAP 20 three more walls reach 12: got " + num(want));
                const bool wall13 = buy_and_place_wall(d, 0, &r29);
                hcheck(d.ok && !wall13 && r29 && gi("wall_n") == 12, "guard: the 13th wall item is refused (toast 29), no trap");
            }
        }
    }

    // (g) cost (information): idle DESIGN on the full house.
    if (full.size() == 64 && furn_boot(src, full, "cost")) {
        const std::vector<int> m = mask_script("30:64,31:0,60:128,61:0", 560);
        int64_t sum = 0, peak = 0, n = 0;
        const bool ok = fx_ticks(m, 1, 560, "cost", [&](int t) {
            if (t >= 61) { const int64_t u = ec_stat(1); sum += u; peak = std::max(peak, u); ++n; }
        });
        *cost_avg = n ? sum / n : 0;
        *cost_peak = peak;
        std::printf("information: full 8x8 house at its cap, idle DESIGN: %lld units per tick on average, peak %lld\n", (long long)*cost_avg, (long long)peak);
        hcheck(ok && peak <= 250000, "cost: the peak of 500 idle DESIGN ticks on the full house is at most 250,000 units: got " + num(peak));
    }
}

// ------------------------------------------------------------------ HOMEFIRE dream rotation (plan_HOMEFIRE_WAVE4 3, 7.2)
// The night fixture: the day 7 22:00 save with its day set to n; with `last` >= 0 also an extension block that says the dream of
// night `last` was played, game `lg`, with the stars best `best` and the other games' bests `bg`.
static std::vector<int64_t> nightfix(int n, int last = -1, int lg = 0, int best = 0, int64_t bg1 = 0, int64_t bg2 = 0, int64_t bg3 = 0) {
    std::vector<int64_t> w = fixture_words("homefire_v1_day7_h22.txt");
    if (w.size() != 64) return w;
    w[1] = (w[1] & ~int64_t(65535)) | n;
    if (last >= 0) {
        w[38] = 1213726721; w[39] = n; w[40] = last + (int64_t(best) << 16) + (int64_t(lg) << 26); w[41] = w[3];
        w[42] = bg1 + (bg2 << 10) + (bg3 << 20);
        w[47] = ext_sum31(w);
    }
    return with_checksum(w);
}

// DR_ORDER as the cart declares it.
static std::vector<int> dr_order_of(const std::string& src) {
    std::vector<int> v;
    const size_t at = src.find("const DR_ORDER: i64[");
    if (at == std::string::npos) return v;
    size_t i = src.find('[', src.find('=', at));
    for (++i; i < src.size() && src[i] != ']'; ++i)
        if (src[i] >= '0' && src[i] <= '9') v.push_back(src[i] - '0');
    return v;
}

// A scripted round, as in the stars round of section 30: RIGHT from 262, A at 268 starts play, LEFT/RIGHT every 70 ticks from
// 282, a 1-tick A every 45 from 292; 55 ticks after the round ends a 1-tick A closes the result card. The fireflies round
// flies a square and swings every 14 ticks instead.
static std::string round_spec(int play_ticks, int game) {
    std::string spec = "30:64,31:0";
    int p = -1;
    const int end = 268 + play_ticks;
    for (int t = 262; t < end - 8; ++t) {
        int v = (t < 282 ? 2 : (((t - 282) / 70) % 2 == 0 ? 1 : 2)) + ((t == 268 || (t >= 292 && (t - 292) % 45 == 0)) ? 16 : 0);
        if (game == 2) {   // fireflies: fly a square (RIGHT, DOWN, LEFT, UP) and swing the jar every 14 ticks
            static const int dirs[4] = {2, 8, 1, 4};
            v = (t < 282 ? 0 : dirs[((t - 282) / 36) % 4]) + ((t >= 282 && (t - 282) % 14 == 0) ? 16 : 0) + (t == 268 ? 16 : 0);
        }
        if (v != p) { spec += "," + std::to_string(t) + ":" + std::to_string(v); p = v; }
    }
    spec += "," + std::to_string(end - 8) + ":0," + std::to_string(end + 55) + ":16," + std::to_string(end + 56) + ":0";
    return spec;
}

struct GamePin { int game; int64_t pts, count, pay, xp; };

static void sec_dream_rotation(const std::string& src) {
    section(39, "HOMEFIRE dream rotation");
    const std::vector<int> order = dr_order_of(src);
    const int N = int(order.size());
    const size_t nights_at = src.find("const DR_NIGHTS: i64 = ");
    const int nights = nights_at == std::string::npos ? -1 : std::atoi(src.c_str() + nights_at + 23);
    hcheck(nights == N, "DR_NIGHTS (" + std::to_string(nights) + ") equals the size of DR_ORDER (" + std::to_string(N) + ")");
    hcheck(N >= 1 && order[size_t(1) % size_t(N)] == 0 && order[size_t(7) % size_t(N)] == 0, "DR_ORDER is declared and puts the stars game on nights 1 and 7");
    if (N < 1) return;
    const std::string wave3 = fixture("homefire_wave3.ember");

    // (a) the pick: night n dreams DR_ORDER[n % N].
    std::string picks;
    for (int n = 1; n <= 12; ++n) {
        if (!furn_boot(src, nightfix(n), "pick")) continue;
        const std::vector<int> m = mask_script("30:64,31:0", 400);
        int first10 = 0;
        int64_t game = -1;
        const bool ok = fx_ticks(m, 1, 400, "pick", [&](int t) { if (!first10 && gi("g_panel") == 10) { first10 = t; game = gi("dr_game"); } });
        hcheck(ok && first10 > 0 && game == order[size_t(n) % size_t(N)], "pick: night " + std::to_string(n) + " opens with game " + std::to_string(order[size_t(n) % size_t(N)]) + ": got " + num(game) + " at t" + std::to_string(first10));
        if (n == 7) hcheck(ok && first10 == 213, "pick: night 7 opens at t213 as in section 29: got t" + std::to_string(first10));
    }

    // (b) a game that was played is not offered the next night.
    for (int n = 2; n <= 13; ++n) {
        const int want = order[size_t(n + 1) % size_t(N)];
        if (!furn_boot(src, nightfix(n, n - 1, order[size_t(n) % size_t(N)]), "no repeat")) continue;
        const std::vector<int> m = mask_script("30:64,31:0", 400);
        int64_t game = -1;
        int first10 = 0;
        const bool ok = fx_ticks(m, 1, 400, "no repeat", [&](int t) { if (!first10 && gi("g_panel") == 10) { first10 = t; game = gi("dr_game"); } });
        hcheck(ok && first10 > 0 && game == want, "no repeat: night " + std::to_string(n) + " after game " + std::to_string(order[size_t(n) % size_t(N)]) + " dreams game " + std::to_string(want) + ": got " + num(game));
    }

    // (c) after a slip the same game comes back: A at 268 starts play, B at 280 slips, then A on Wick reopens the dream.
    {
        int other = -1;
        for (int n = 2; n < 2 + N && other < 0; ++n) if (order[size_t(n) % size_t(N)] != 0) other = n;
        for (int n : {7, other}) {
            if (n < 0 || !furn_boot(src, nightfix(n), "sticky")) continue;
            Driver d;
            d.tag = "sticky";
            d.t = 0;
            const std::vector<int> m = mask_script("30:64,31:0,268:16,269:0,280:32,281:0,320:16,321:0", 400);
            bool ok = fx_ticks(m, 1, 400, "sticky", nullptr);
            d.t = 400;
            const int64_t g1 = gi("dr_game"), last = gi("dr_last");
            hcheck(ok && gi("g_panel") == 0 && last == n - 1 && g1 == order[size_t(n) % size_t(N)], "sticky: night " + std::to_string(n) + " after the slip the night is not spent (dr_last " + num(last) + ") and dr_game is " + num(g1));
            const int64_t obj = gi("w_obj");   // asleep, the cursor must be on the bed he lies on
            const int64_t tx = obj >= 0 ? ga("ob_x", int(obj)) : gi("w_tx"), ty = obj >= 0 ? ga("ob_y", int(obj)) : gi("w_ty");
            for (int i = 0; i < 20 && d.ok && gi("g_cx") != tx; ++i) d.tap(gi("g_cx") < tx ? 2 : 1);
            for (int i = 0; i < 20 && d.ok && gi("g_cy") != ty; ++i) d.tap(gi("g_cy") < ty ? 8 : 4);
            d.tap(16);
            d.idle(40);
            hcheck(d.ok && gi("g_panel") == 10 && gi("dr_game") == g1 && gi("dr_last") == n - 1, "sticky: night " + std::to_string(n) + " A on Wick reopens the same game " + num(g1) + ": got panel " + num(gi("g_panel")) + " game " + num(gi("dr_game")));
        }
    }

    // (d) each other game's scripted round, on the first night that dreams it.
    static const GamePin pins[] = {
        {3, 11, 9, 5, 7},   // the pillow pile
        {2, 2, 2, 1, 5},   // fireflies
        {1, 17, 6, 8, 8},   // counting sheep
    };
    std::vector<int> seen;
    for (int g : order) {
        if (g == 0 || std::find(seen.begin(), seen.end(), g) != seen.end()) continue;
        seen.push_back(g);
        int n = 2;
        while (order[size_t(n) % size_t(N)] != g) ++n;
        const std::string tag = "game " + std::to_string(g) + " round (night " + std::to_string(n) + ")";
        if (!furn_boot(src, nightfix(n), tag)) continue;
        const int end = 268 + 1200;
        const std::vector<int> m = mask_script(round_spec(1200, g), end + 700);
        int64_t ph = -1, pts = -1, count = -1, pay = -1, xp = -1, beads0 = -1, beads1 = -1, xp0 = -1, xp1 = -1, game = -1;
        std::vector<int64_t> after;
        const bool ok = fx_ticks(m, 1, end + 700, tag, [&](int t) {
            if (t == 267) { beads0 = gi("g_beads"); xp0 = gi("g_xp"); }
            if (t == end) { ph = gi("dr_ph"); pts = gi("dr_pts"); count = gi("dr_count"); pay = gi("dr_pay"); xp = gi("dr_xp"); beads1 = gi("g_beads"); xp1 = gi("g_xp"); game = gi("dr_game"); }
            if (t == end + 700) after = save_words();
        });
        hcheck(ok && game == g && ph == 4 && pts > 0, tag + ": the round ends at t" + std::to_string(end) + " on the result card with points: got game " + num(game) + " ph " + num(ph) + " pts " + num(pts));
        hcheck(ok && beads1 - beads0 == pay && xp1 - xp0 == xp && pay > 0, tag + ": beads and XP paid equal dr_pay and dr_xp: got " + num(beads1 - beads0) + " " + num(xp1 - xp0));
        std::printf("information: %s: points %lld, count %lld, pay %lld, xp %lld\n", tag.c_str(), (long long)pts, (long long)count, (long long)pay, (long long)xp);
        for (const GamePin& p : pins)
            if (p.game == g) hcheck(ok && pts == p.pts && count == p.count && pay == p.pay && xp == p.xp, tag + ": points " + num(p.pts) + ", count " + num(p.count) + ", pay " + num(p.pay) + ", XP " + num(p.xp) + ": got " + num(pts) + " " + num(count) + " " + num(pay) + " " + num(xp));
        if (after.size() != 64) continue;
        const int64_t bg_shift = 10 * (g - 1);
        hcheck(ok && after[38] == 1213726721 && after[40] == n + (int64_t(g) << 26) && after[42] == (pts << bg_shift) && after[47] == ext_sum31(after),
               tag + ": the saved block has dr_last " + std::to_string(n) + ", the game " + std::to_string(g) + " in slot 40 bits 26-27, its best in slot 42 and a valid slot 47: got " + words_str(after, 38, 43) + " / " + num(after[47]));
        // the night is used: reloading the saved words never offers a dream again
        if (furn_boot(src, after, tag + " reload")) {
            const std::vector<int> m2 = mask_script("30:64,31:0", 2000);
            bool never10 = true;
            const bool ok2 = fx_ticks(m2, 1, 2000, tag + " reload", [&](int) { if (gi("g_panel") == 10) never10 = false; });
            hcheck(ok2 && never10, tag + ": reloading the saved words never shows g_panel == 10 (the night is used)");
            hcheck(gi("dr_lg") == g && ga("dr_bg", g) == pts && gi("dr_last") == n, tag + ": reloading keeps dr_lg, the game's best and dr_last: got " + num(gi("dr_lg")) + " " + num(ga("dr_bg", g)) + " " + num(gi("dr_last")));
        }
        // (f) rollback: the wave 3 cart reads the words (best, last), and its next save clears the new fields and nothing else
        std::string l;
        std::vector<int64_t> back;
        const bool ok3 = design_round_trip(wave3, 6, after, tag + " in the wave 3 cart", &l, &back);
        hcheck(ok3 && gi("g_has_save") == 1 && gi("dr_last") == n && gi("dr_best") == 0, tag + ": loads in the wave 3 cart with dr_last " + std::to_string(n) + " and the stars best 0: got " + num(gi("dr_last")) + " " + num(gi("dr_best")));
        hcheck(ok3 && back[38] == after[38] && back[39] == after[39] && back[40] == n && back[41] == after[41] && back[42] == 0 && back[47] == ext_sum31(back),
               tag + ": its next save clears slot 40 bits 26-27 and slot 42 and nothing else in 38..41: got " + words_str(back, 38, 43));
    }

    // (g) DREAM_ON 0: no dream on nights 1-4.
    {
        const std::string on = "const DREAM_ON: i64 = 1;";
        std::string off = src;
        const size_t at = off.find(on);
        hcheck(at != std::string::npos, "DREAM_ON is a const of 1 in the tuning block");
        if (at != std::string::npos) {
            off.replace(at, on.size(), "const DREAM_ON: i64 = 0;");
            for (int n = 1; n <= 4; ++n) {
                if (!furn_boot(off, nightfix(n), "dream off")) continue;
                const std::vector<int> m = mask_script("30:64,31:0", 3000);
                bool never10 = true;
                const bool ok = fx_ticks(m, 1, 3000, "dream off", [&](int) { if (gi("g_panel") == 10) never10 = false; });
                hcheck(ok && never10, "DREAM_ON 0: night " + std::to_string(n) + " never opens a dream in 3000 ticks");
            }
        }
    }

    // (g') the tenth catch: with every swing catching every firefly, each 10th catch pays 5 more.
    {
        const std::string swing = "if (dr_act == 12 && ff_lit(i) && abs_i64(st_x[i] / 16 - dr_x / 16 - 6) < 10 && abs_i64(st_y[i] / 16 - dr_y / 16 + 7) < 10) {";
        std::string every = src;
        const size_t at = every.find(swing);
        hcheck(at != std::string::npos, "the firefly catch test is the line the tenth-catch patch replaces");
        const int n = 2;
        if (at != std::string::npos && order[size_t(n) % size_t(N)] == 2) {
            every.replace(at, swing.size(), "if (dr_act == 12) {");
            if (furn_boot(every, nightfix(n), "tenth catch")) {
                const int end = 268 + 1200;
                int64_t pts = -1, count = -1;
                const bool ok = fx_ticks(mask_script(round_spec(1200, 2), end + 1), 1, end + 1, "tenth catch", [&](int t) { if (t == end) { pts = gi("dr_pts"); count = gi("dr_count"); } });
                hcheck(ok && count >= 30 && pts == count + 5 * (count / 10), "tenth catch: every catch is 1 point and every 10th pays 5 more: got " + num(count) + " catches, " + num(pts) + " points");
            }
        }
    }

    // (h') a block with a game played last and every best set loads whole.
    for (const std::vector<int64_t>& bests : {std::vector<int64_t>{11, 222, 999}, std::vector<int64_t>{1023, 1, 512}}) {
        const int n = 5;
        if (!furn_boot(src, nightfix(n, n, 2, 37, bests[0], bests[1], bests[2]), "bests")) continue;
        hcheck(gi("dr_best") == 37 && gi("dr_lg") == 2 && gi("dr_last") == n && ga("dr_bg", 1) == bests[0] && ga("dr_bg", 2) == bests[1] && ga("dr_bg", 3) == bests[2],
               "bests: dr_best 37, dr_lg 2, dr_last 5 and the other bests " + num(bests[0]) + " " + num(bests[1]) + " " + num(bests[2]) + " load: got " + num(gi("dr_best")) + " " + num(gi("dr_lg")) + " " + num(ga("dr_bg", 1)) + " " + num(ga("dr_bg", 2)) + " " + num(ga("dr_bg", 3)));
    }

    // (h) an older block (best 40, last 3, no game): loads with the stars as the last game and no other bests.
    {
        const std::vector<int64_t> e4 = fixture_words("homefire_ext_day4.txt");
        if (e4.size() == 64 && furn_boot(src, e4, "old block")) {
            hcheck(gi("dr_best") == 40 && gi("dr_last") == 3 && gi("dr_lg") == 0 && ga("dr_bg", 1) == 0 && ga("dr_bg", 2) == 0 && ga("dr_bg", 3) == 0,
                   "old block: ext_day4 loads best 40, last 3, dr_lg 0 and no other bests");
        }
    }
}

#ifndef __EMSCRIPTEN__
// Walks the cursor to floor tile (x, y), then A picks up what lies there.
static void pick_up_floor(Driver& d, int64_t x, int64_t y) {
    for (int i = 0; i < 60 && d.ok && (gi("g_cx") != x || gi("g_cy") != y); ++i) {
        if (gi("g_cx") < x) d.tap(2);
        else if (gi("g_cx") > x) d.tap(1);
        else d.tap(gi("g_cy") < y ? 8 : 4);
    }
    d.tap(16);
}

// Walks the cursor onto wall segment `seg` (0..15 on the left wall, 16.. on the right), then A picks up the item there.
static void pick_up_wall(Driver& d, int64_t seg) {
    if (gi("d_wall") < 0) {
        const int64_t x = seg < 16 ? 0 : seg - 16, y = seg < 16 ? seg : 0;
        for (int i = 0; i < 60 && d.ok && (gi("g_cx") != x || gi("g_cy") != y); ++i) {
            if (gi("g_cx") < x) d.tap(2);
            else if (gi("g_cx") > x) d.tap(1);
            else d.tap(gi("g_cy") < y ? 8 : 4);
        }
        d.tap(seg < 16 ? 1 : 4);
    }
    d.tap(16);
}

static void sec_wave4_life(const std::string& src) {
    section(40, "HOMEFIRE wave 4 life run");
    std::vector<int64_t> w = fixture_words("homefire_w4_full.txt");
    if (w.size() != 64) { hcheck(false, "life run: the w4_full fixture is missing"); return; }
    w[1] = (w[1] & ~int64_t(65535)) | 1;   // nights 1..4 dream games 0, 2, 3, 1
    const std::vector<int> order = dr_order_of(src);
    const int N = int(order.size());
    if (N < 1 || !furn_boot(src, with_checksum(w), "life run")) { hcheck(false, "life run: the cart did not start"); return; }
    Driver d;
    d.tag = "life run";
    d.idle(30);
    d.tap(64);
    const int days = 4;
    bool edited_day[days + 2] = {};
    bool in_dream = false, order_ok = true, edits_ok = true, caps_ok = true;
    int64_t max_units = 0;
    std::vector<int> seen;
    std::string why;
    int dreams = 0;
    const int stop = 160000;
    while (d.ok && d.t < stop) {
        const int64_t day = gi("g_day"), minute = gi("g_min"), panel = gi("g_panel");
        if (day > days && minute >= 900) break;
        if (day <= days && !edited_day[day] && panel == 0 && minute >= 540 && minute <= 1000 && gi("w_state") != 3) {
            edited_day[day] = true;
            const int64_t walls0 = gi("wall_n"), floor0 = gi("ob_n");
            d.tap(128);
            pick_up_floor(d, ga("ob_x", 0), ga("ob_y", 0));
            d.tap(64);
            d.tap(4);
            d.tap(16);
            bool refused = false;
            const bool bought = buy_and_place_stool(d, &refused);
            edits_ok = edits_ok && bought && gi("ob_n") == floor0;
            const int64_t slot[4] = {2, 6, 8, 0};
            const int64_t wi = slot[day - 1] % gi("wall_n");
            const int64_t kind = ga("wall_k", int(wi));
            pick_up_wall(d, ga("wall_s", int(wi)));
            const bool held = gi("g_hold_k") == 100 + kind;
            d.tap(64);
            d.tap(4);
            d.tap(16);
            const bool sold = gi("wall_n") == walls0 - 1;
            bool refused29 = false;
            const bool rebought = buy_and_place_wall(d, int(kind - 1), &refused29);
            edits_ok = edits_ok && held && sold && rebought && gi("wall_n") == walls0;
            for (int i = 0; i < 4 && gi("g_mode") != 1; ++i) d.tap(gi("g_hold_k") >= 0 ? 32 : 128);
            edits_ok = edits_ok && gi("g_mode") == 1;
            caps_ok = caps_ok && gi("ob_n") <= 24 && gi("wall_n") <= 9;
            if (!edits_ok && why.empty()) why = "day " + num(day) + ": bought " + num(bought) + " held " + num(held) + " sold " + num(sold) + " rebought " + num(rebought) + " ob_n " + num(gi("ob_n")) + " wall_n " + num(gi("wall_n")) + " mode " + num(gi("g_mode"));
        }
        if (panel == 10 && !in_dream) {
            in_dream = true;
            ++dreams;
            const int64_t n = minute >= 720 ? day : day - 1;
            int64_t g = order[size_t(n) % size_t(N)];
            if (gi("dr_last") != 0 && g == gi("dr_lg")) g = order[size_t(n + 1) % size_t(N)];
            const int64_t got = gi("dr_game");
            if (got != g) { order_ok = false; why = "night " + num(n) + ": expected game " + num(g) + ", got " + num(got); }
            if (std::find(seen.begin(), seen.end(), int(got)) == seen.end()) seen.push_back(int(got));
        }
        if (panel != 10) in_dream = false;
        const bool night = minute >= 1140 || minute < 330;   // at night the cursor keys keep the dream on offer without disturbing him
        if (d.t % 45 < 2) d.tap(panel != 10 && night ? ((d.t / 45) % 2 ? 1 : 2) : 16); else d.idle(1);
        max_units = std::max<int64_t>(max_units, ec_stat(2));
    }
    hcheck(d.ok, "life run: every tick returns 0 over four game days (" + std::to_string(d.t) + " ticks)");
    hcheck(edits_ok && caps_ok, "life run: the DESIGN edits (sell and re-buy a floor item, move a wall item) kept 24 floor items and 9 walls" + (why.empty() ? std::string() : ": " + why));
    hcheck(order_ok && dreams >= days, "life run: every night's dream follows DR_ORDER (" + std::to_string(dreams) + " dreams)" + (why.empty() ? std::string() : ": " + why));
    hcheck(seen.size() == 4, "life run: all four games came up (" + std::to_string(seen.size()) + ")");
    hcheck(max_units <= 400000, "life run: the peak units stay within 400,000: got " + num(max_units));
    std::printf("information: life run: %lld ticks, peak units %lld, %d dreams, floor %lld/24, walls %lld/9\n", (long long)d.t, (long long)max_units, dreams, (long long)gi("ob_n"), (long long)gi("wall_n"));
}
#endif

static void sec_wave3(const std::string& src) {
    HomeGate gate;
    const std::vector<int64_t> d4 = fixture_words("homefire_v1_day4.txt"), d2 = fixture_words("homefire_v1_day2_localhost.txt"),
                               d6 = fixture_words("homefire_v1_day6.txt"), d7 = fixture_words("homefire_v1_day7_h22.txt");
    if (d4.size() != 64 || d2.size() != 64 || d6.size() != 64 || d7.size() != 64) { hcheck(false, "wave 3: a fixture is missing"); return; }

    // ---- 26. Version 1 saves load unchanged ----
    section(26, "HOMEFIRE v1 saves load unchanged");
    {
        struct V1 { const char* name; const std::vector<int64_t>* w; int64_t ob_n, ev; };
        const V1 cases[] = {{"v1_day4", &d4, 20, 8}, {"v1_day2_localhost", &d2, 5, 0}, {"v1_day6", &d6, 20, 0}};
        for (const V1& c : cases) {
            const std::string tag = std::string("v1 ") + c.name;
            const std::vector<int64_t>& w = *c.w;
            if (!furn_boot(src, w, tag)) continue;
            hcheck(gi("g_has_save") == 1, tag + ": g_has_save == 1");
            hcheck(gi("g_day") == (w[1] & 65535) && gi("g_xp") == w[3] && gi("ob_n") == c.ob_n,
                   tag + ": g_day, g_xp and ob_n equal the core (" + num(w[1] & 65535) + ", " + num(w[3]) + ", " + num(c.ob_n) + "): got " + num(gi("g_day")) + ", " + num(gi("g_xp")) + ", " + num(gi("ob_n")));
            hcheck(gi("g_rank") == 0 && gi("g_merit") == 0 && gi("dr_best") == 0 && gi("dr_last") == 0, tag + ": rank, merit, dream best and last are 0");
            hcheck(gi("g_ev") == c.ev, tag + ": g_ev == " + num(c.ev) + ": got " + num(gi("g_ev")));
            const std::vector<int> m = mask_script("30:64,31:0", 2000);
            bool dirty_seen = false;
            const bool ok = fx_ticks(m, 1, 2000, tag, [&](int) { dirty_seen = dirty_seen || ec_saves_dirty() != 0; });
            const std::vector<int64_t> now = save_words();
            bool ext0 = true, rem = true;
            for (size_t i = 38; i < 48; ++i) ext0 = ext0 && now[i] == 0;
            for (size_t i = 48; i < 63; ++i) rem = rem && now[i] == w[i];
            hcheck(ok && dirty_seen, tag + ": at least one autosave happened in 2000 ticks");
            hcheck(ok && ext0, tag + ": slots 38..47 are all 0 after 2000 ticks: got " + words_str(now, 38, 48));
            hcheck(ok && rem, tag + ": slots 48..62 (the remix words) are unchanged");
            hcheck(ok && now[63] == checksum(now), tag + ": slot 63 equals the checksum of slots 0..37");
        }
    }

    // ---- 27. Extension block ----
    section(27, "HOMEFIRE extension block");
    {
        struct Ex { const char* name; int64_t rank, merit, best, last; };
        const Ex cases[] = {{"homefire_ext_day4.txt", 2, 3, 40, 3}, {"homefire_v1_day4_badext.txt", 0, 0, 0, 0}, {"homefire_ext_day4_otherhome.txt", 0, 0, 0, 0},
                            {"homefire_ext_day4_morexp.txt", 0, 0, 0, 0}, {"homefire_ext_day4_clamp.txt", 4, 9, 0, 0}};
        for (const Ex& c : cases) {
            const std::string tag = std::string("ext ") + c.name;
            const std::vector<int64_t> w = fixture_words(c.name);
            if (w.size() != 64 || !furn_boot(src, w, tag)) continue;
            hcheck(gi("g_has_save") == 1 && gi("g_xp") == 1350 && gi("ob_n") == 20, tag + ": the core loads (g_has_save 1, XP 1350, ob_n 20): got " + num(gi("g_has_save")) + ", " + num(gi("g_xp")) + ", " + num(gi("ob_n")));
            hcheck(gi("g_rank") == c.rank && gi("g_merit") == c.merit, tag + ": rank " + num(c.rank) + " merit " + num(c.merit) + ": got " + num(gi("g_rank")) + " " + num(gi("g_merit")));
            if (c.best != 0 || c.last != 0)
                hcheck(gi("dr_best") == c.best && gi("dr_last") == c.last, tag + ": best " + num(c.best) + " last " + num(c.last) + ": got " + num(gi("dr_best")) + " " + num(gi("dr_last")));
            else
                hcheck(gi("dr_best") == 0 && gi("dr_last") == 0, tag + ": dream best and last are at their defaults");
        }
        const std::vector<int64_t> w = fixture_words("homefire_ext_day4.txt");
        if (w.size() == 64 && furn_boot(src, w, "ext autosave")) {
            const std::vector<int> m = mask_script("30:64,31:0", 900);
            const bool ok = fx_ticks(m, 1, 900, "ext autosave", nullptr);
            const std::vector<int64_t> now = save_words();
            hcheck(ok && words_str(now, 38, 42) == "1213726721 1703940 2621443 1350" && now[47] == 324020922,
                   "ext autosave: after the 19:00 autosave slots 38..41 are 1213726721 1703940 2621443 1350 and slot 47 is 324020922: got " + words_str(now, 38, 42) + " / " + num(now[47]));
        }
    }

    // ---- 28. SAVE NOW ----
    section(28, "HOMEFIRE SAVE NOW");
    {
        // START at 60 pauses (g_min 542); UP, UP selects SAVE NOW (row 4). A at 90 and again at 110.
        if (furn_boot(src, d6, "save now")) {
            const std::vector<int> m = mask_script("30:64,31:0,60:64,61:0,70:4,71:0,80:4,81:0,90:16,91:0,110:16,111:0", 120);
            std::vector<int64_t> snap;
            bool toast49 = false, ok = true;
            ok = fx_ticks(m, 1, 120, "save now", [&](int t) {
                if (t == 89) hcheck(gi("g_svt") != 90, "save now: g_svt is not 90 before the first A");
                if (t == 90) {
                    hcheck(ec_saves_dirty() == 1, "save now: the saves flag is set right after tick 90");
                    hcheck(gi("menu_sel") == 4 && gi("g_panel") == 6 && gi("g_svt") == 90 && gi("ts_n") == 1,
                           "save now: tick 90 menu_sel 4, g_panel 6, g_svt 90, ts_n 1: got " + num(gi("menu_sel")) + " " + num(gi("g_panel")) + " " + num(gi("g_svt")) + " " + num(gi("ts_n")));
                    for (int i = 0; i < gi("ts_n") && i < 4; ++i) toast49 = toast49 || ga("ts_id", i) == 49;
                    hcheck(toast49, "save now: toast 49 is in ts_id[0..ts_n)");
                    snap = save_words();
                    std::string diff;
                    bool only = true;
                    for (size_t i = 0; i < 64; ++i)
                        if (snap[i] != d6[i]) { diff += " " + std::to_string(i); only = only && (i == 5 || i == 6 || i == 63); }
                    hcheck(only && !diff.empty(), "save now: slots 0..63 differ from the fixture only in 5, 6 and 63 (differ:" + diff + ")");
                    hcheck(snap[63] == checksum(snap), "save now: slot 63 verifies");
                }
                if (t == 110) {
                    hcheck(ec_saves_dirty() == 1, "save now: the second SAVE NOW sets the saves flag with nothing changed (forced write)");
                    hcheck(save_words() == snap, "save now: all 64 words equal the first snapshot");
                    hcheck(gi("g_svt") == 110 && gi("ts_n") == 1, "save now: tick 110 g_svt 110 and ts_n 1 (no second toast): got " + num(gi("g_svt")) + " " + num(gi("ts_n")));
                }
            });
            hcheck(ok && !snap.empty(), "save now: the run completed");
        }
        // Row wiring: DOWN selects LETTER (1) and A opens it (panel 5); UP from RESUME wraps to START OVER (5).
        if (furn_boot(src, d6, "rows a")) {
            const std::vector<int> m = mask_script("30:64,31:0,60:64,61:0,70:8,71:0,80:16,81:0", 90);
            int64_t sel70 = -1, pan80 = -1;
            fx_ticks(m, 1, 90, "rows a", [&](int t) { if (t == 70) sel70 = gi("menu_sel"); if (t == 80) pan80 = gi("g_panel"); });
            hcheck(sel70 == 1 && pan80 == 5, "rows: DOWN gives menu_sel 1 and A gives g_panel 5 (the LETTER): got " + num(sel70) + " " + num(pan80));
        }
        if (furn_boot(src, d6, "rows b")) {
            const std::vector<int> m = mask_script("30:64,31:0,60:64,61:0,70:4,71:0", 80);
            int64_t sel = -1;
            fx_ticks(m, 1, 80, "rows b", [&](int t) { if (t == 70) sel = gi("menu_sel"); });
            hcheck(sel == 5, "rows: UP from RESUME wraps to menu_sel 5 (START OVER): got " + num(sel));
        }
    }

    // ---- 29. The dream: timeout, and the absent player ----
    section(29, "HOMEFIRE dream timeout and the absent player");
    {
        if (furn_boot(src, d7, "dream timeout")) {
            const std::vector<int> m = mask_script("30:64,31:0", 2000);
            int first10 = 0, last10 = 0;
            int64_t ph237 = -1, ph837 = -1, pan885 = -1, ph836 = -1, ready_state = -1;
            bool last_zero = true, min_const = true, after_zero = true, ok;
            int64_t min10 = -1;
            ok = fx_ticks(m, 1, 2000, "dream timeout", [&](int t) {
                const int64_t p = gi("g_panel");
                if (gi("dr_last") != 0) last_zero = false;
                if (p == 10) {
                    if (!first10) { first10 = t; min10 = gi("g_min"); }
                    last10 = t;
                    if (gi("g_min") != min10) min_const = false;
                } else if (first10 && t > last10 && p != 0) after_zero = false;
                if (t > 885 && p != 0) after_zero = false;
                if (t == 237) ph237 = gi("dr_ph");
                if (t == 836) ph836 = gi("dr_ph");
                if (t == 837) ph837 = gi("dr_ph");
                if (t == 885) pan885 = p;
                if (t == 886) ready_state = gi("w_state");
            });
            hcheck(ok && first10 == 213, "dream timeout: g_panel is 10 from t213 (the player pressed START 183 ticks ago): got t" + std::to_string(first10));
            hcheck(ok && ph237 == 2 && ph836 == 2 && ph837 == 5, "dream timeout: dr_ph is 2 at t237, still 2 at t836 and 5 at t837: got " + num(ph237) + " " + num(ph836) + " " + num(ph837));
            hcheck(ok && last10 == 884 && pan885 == 0, "dream timeout: g_panel is 10 to t884 and 0 at t885: got last " + std::to_string(last10) + " then " + num(pan885));
            hcheck(ok && last_zero, "dream timeout: dr_last stays 0 throughout (the prompt waits for later)");
            hcheck(ok && min_const, "dream timeout: g_min does not change while g_panel == 10");
            hcheck(ok && ready_state == 3 && after_zero, "dream timeout: after the close Wick is still asleep (w_state 3) and g_panel stays 0 to t2000: got w_state " + num(ready_state));
        }
        if (furn_boot(src, d2, "absent")) {
            const std::vector<int> m = mask_script("30:64,31:0", 15000);
            bool never10 = true;
            const bool ok = fx_ticks(m, 1, 15000, "absent", [&](int) { if (gi("g_panel") == 10) never10 = false; });
            hcheck(ok && never10, "absent player: g_panel is never 10 in 15000 ticks (the night 2 edge has no recent press)");
            hcheck(ok && gi("g_beads") == 184, "absent player: at t15000 g_beads == 184 (164 plus the day 3 firefly gift): got " + num(gi("g_beads")));
        }
        // SELECT (DESIGN) pressed on the tick the dream would open: the dream must not open inside DESIGN (it froze the game there).
        if (furn_boot(src, d7, "dream select")) {
            const std::vector<int> m = mask_script("30:64,31:0,60:8,61:0,120:8,121:0,180:8,181:0,222:128,223:0,322:128,323:0", 700);
            bool stuck = false;
            int64_t mode323 = -1, pan323 = -1, ready = -1;
            const bool ok = fx_ticks(m, 1, 700, "dream select", [&](int t) {
                if (gi("g_mode") == 2 && gi("g_panel") == 10) stuck = true;
                if (t == 323) { mode323 = gi("g_mode"); pan323 = gi("g_panel"); }
                if (t == 700) ready = gi("dr_last");
            });
            hcheck(ok && !stuck, "dream select: g_panel is never 10 while g_mode is 2 (DESIGN)");
            hcheck(ok && mode323 == 1 && pan323 == 0 && ready == 0, "dream select: back in LIVE at t323 with no dream and dr_last 0 (A on Wick can still start it): got " + num(mode323) + " " + num(pan323) + " " + num(ready));
        }
        // B within the first second of play with nothing caught is a slip: the night's dream is not spent. A late B spends it.
        for (int pass = 0; pass < 2; ++pass) {
            const std::string tag = pass == 0 ? "dream early B" : "dream late B";
            if (!furn_boot(src, d7, tag)) continue;
            const std::vector<int> m = mask_script(pass == 0 ? "30:64,31:0,268:16,269:0,280:32,281:0,320:16,321:0" : "30:64,31:0,268:16,269:0,380:32,381:0,430:16,431:0", 500);
            int64_t last = -1, ph = -1, pay = -1, deep = -1, min400 = -1, min450 = -1;
            int64_t ph330 = -1, play330 = -1, ph495 = -1, deep495 = -1;
            const bool ok = fx_ticks(m, 1, 500, tag, [&](int t) {
                if (t == 330) { ph330 = gi("dr_ph"); play330 = gi("dr_play"); }
                if (t == 495) { ph495 = gi("dr_ph"); deep495 = gi("dr_deep"); }
                if (t == 400) min400 = gi("g_min");
                if (t == 450) { last = gi("dr_last"); ph = gi("dr_ph"); pay = gi("dr_pay"); deep = gi("dr_deep"); min450 = gi("g_min"); }
            });
            // after a slip the night runs at the normal sleep speed (no fast dawn), so there is time to try the dream again
            if (pass == 0) hcheck(ok && deep == 0 && min450 - min400 >= 0 && min450 - min400 <= 30, tag + ": the night does not race to dawn (dr_deep 0, under 30 game minutes in 50 ticks): got deep " + num(deep) + " and " + num(min450 - min400));
            // the closing eyelids (dr_ph 5) show DREAM OVER only when dr_play is 1; with 0 they would show the intro card
            if (pass == 0) hcheck(ok && ph330 == 5 && play330 == 1, tag + ": A on the DREAM OVER card closes the eyelids with dr_play 1 (the card, not the intro card): got ph " + num(ph330) + " play " + num(play330));
            else hcheck(ok && ph495 == 0 && deep495 == 1, tag + ": a late B then A keeps the fast dawn (dr_ph 0, dr_deep 1): got ph " + num(ph495) + " deep " + num(deep495));
            hcheck(ok && (ph >= 4 || (pass == 0 && ph == 0)) && pay == 0 && last == (pass == 0 ? 6 : 7), tag + ": the round ends with no pay and dr_last is " + (pass == 0 ? "6 (the night is not spent)" : "7 (the night is spent)") + ": got ph " + num(ph) + " pay " + num(pay) + " last " + num(last));
        }
    }

    // ---- 30. Dream play ----
    section(30, "HOMEFIRE dream play");
    {
        // The C1 input: RIGHT from 262, A at 268 (play starts), LEFT/RIGHT every 70 ticks from 282, a 1-tick A every 45 from 292.
        std::string spec = "30:64,31:0";
        {
            int p = -1;
            for (int t = 262; t < 2060; ++t) {
                const int v = (t < 282 ? 2 : (((t - 282) / 70) % 2 == 0 ? 1 : 2)) + ((t == 268 || (t >= 292 && (t - 292) % 45 == 0)) ? 16 : 0);
                if (v != p) { spec += "," + std::to_string(t) + ":" + std::to_string(v); p = v; }
            }
            spec += ",2060:0,2123:16,2124:0";
        }
        static const int64_t MOOD_PCT[4] = {125, 100, 75, 50};
        std::vector<int64_t> at2171, at2700;
        if (furn_boot(src, d7, "dream play")) {
            const std::vector<int> m = mask_script(spec, 2700);
            int64_t last267 = -1, last268 = -1, ph2068 = -1, pts2068 = -1, sheep = -1, ph2123 = -1, pan2171 = -1;
            bool hop_in_air = false;
            int64_t beads0 = -1, xp0 = -1, beads1 = -1, xp1 = -1, pay = -1, dxp = -1, best = -1, mood = -1, slot40 = -1, ph237 = -1, ev = -1;
            const bool ok = fx_ticks(m, 1, 2700, "dream play", [&](int t) {
                if (t == 237) ph237 = gi("dr_ph");
                if (t == 267) last267 = gi("dr_last");
                if (t == 268) last268 = gi("dr_last");
                if (t == 2067) { beads0 = gi("g_beads"); xp0 = gi("g_xp"); }
                if (t == 2068) {
                    ph2068 = gi("dr_ph"); pts2068 = gi("dr_pts"); sheep = gi("dr_count"); beads1 = gi("g_beads"); xp1 = gi("g_xp");
                    pay = gi("dr_pay"); dxp = gi("dr_xp"); best = gi("dr_best"); mood = gi("g_mood"); ev = gi("g_ev");
                }
                if (t == 2100) slot40 = save_words()[40];
                if (t == 2123) ph2123 = gi("dr_ph");
                if (t == 2171) { pan2171 = gi("g_panel"); at2171 = save_words(); }
                if (t == 2700) at2700 = save_words();
                if (t >= 2068 && t <= 2123 && gi("dr_act") != 0) hop_in_air = true;
            });
            hcheck(ok && !hop_in_air, "dream play: dr_act is 0 on the result card (Wick does not hang in the air after a mid-hop end)");
            hcheck(ok && ph237 == 2, "dream play: dr_ph == 2 at t237: got " + num(ph237));
            hcheck(ok && last267 == 0 && last268 == 7, "dream play: dr_last is 0 at t267 and 7 at t268 (A starts the play): got " + num(last267) + " " + num(last268));
            hcheck(ok && ph2068 == 4 && pts2068 > 0, "dream play: dr_ph == 4 at t2068 with dr_pts > 0: got " + num(ph2068) + " " + num(pts2068));
            hcheck(ok && pts2068 == 20 && sheep == 2, "dream play: C1 values dr_pts 20 and dr_count 2: got " + num(pts2068) + " " + num(sheep));
            const int64_t x2 = ev == 2 ? 2 : 1;
            const int64_t want_pay = pts2068 > 0 ? x2 * std::min<int64_t>(40, std::max<int64_t>(1, pts2068 * MOOD_PCT[mood & 3] / 200)) : 0;
            hcheck(ok && ev == 2 && pay == want_pay && pay == 20, "dream play: dr_pay == 2 * min(40, max(1, dr_pts * MOOD_PCT[g_mood] / 200)) == 20 on a STARFALL night: got " + num(pay) + " want " + num(want_pay));
            hcheck(ok && beads1 - beads0 == pay && xp1 - xp0 == dxp, "dream play: the beads delta equals dr_pay and the XP delta equals dr_xp: got " + num(beads1 - beads0) + " and " + num(xp1 - xp0));
            hcheck(ok && dxp == 13 && beads1 == 1660 && xp1 == 1363, "dream play: C1 dr_xp 13, beads 1660, XP 1363: got " + num(dxp) + " " + num(beads1) + " " + num(xp1));
            hcheck(ok && slot40 == 7 + (best << 16) && best > 0, "dream play: after the flush slot 40 == 7 + (dr_best << 16): got " + num(slot40) + " with best " + num(best));
            hcheck(ok && ph2123 == 5, "dream play: dr_ph == 5 at t2123 (A dismisses the result): got " + num(ph2123));
            hcheck(ok && pan2171 == 0, "dream play: g_panel == 0 at t2171: got " + num(pan2171));
            hcheck(ok && at2700.size() == 64 && words_str(at2700, 38, 42) == "1213726721 8 1310727 1363" && at2700[47] == 1826802509,
                   "dream play: slots 38..41 are 1213726721 8 1310727 1363 and slot 47 is 1826802509: got " + words_str(at2700, 38, 42) + " / " + (at2700.size() == 64 ? num(at2700[47]) : "?"));
            hcheck(ok && at2700.size() == 64 && at2700[47] == ext_sum31(at2700), "dream play: slot 47 is the sum31 of slots 38..46");
        }
        // The night is used: reloading the words, nothing offers the dream again (the t2700 words wake on day 8 morning).
        for (int which = 0; which < 2; ++which) {
            const std::vector<int64_t>& w = which == 0 ? at2700 : at2171;
            const std::string tag = which == 0 ? "dream play reload (t2700)" : "dream play reload (t2171, still night)";
            if (w.size() != 64 || !furn_boot(src, w, tag)) continue;
            const std::vector<int> m = mask_script("30:64,31:0", 2000);
            bool never10 = true;
            const bool ok = fx_ticks(m, 1, 2000, tag, [&](int) { if (gi("g_panel") == 10) never10 = false; });
            hcheck(ok && never10, tag + ": g_panel is never 10 in 2000 ticks (the night is used)");
        }
        // Decline: B three ticks into the title card lets him sleep. No guard on B.
        std::vector<int64_t> at1200;
        if (furn_boot(src, d7, "dream decline")) {
            const std::vector<int> m = mask_script("30:64,31:0,240:32,241:0", 1200);
            int64_t ph240 = -1, last240 = -1, pan288 = -1, play = -1, deep = -1, beads = -1, xp = -1;
            const bool ok = fx_ticks(m, 1, 1200, "dream decline", [&](int t) {
                if (t == 240) { ph240 = gi("dr_ph"); last240 = gi("dr_last"); }
                if (t == 288) { pan288 = gi("g_panel"); play = gi("dr_play"); deep = gi("dr_deep"); beads = gi("g_beads"); xp = gi("g_xp"); }
                if (t == 1200) at1200 = save_words();
            });
            hcheck(ok && ph240 == 5 && last240 == 7, "decline: dr_ph == 5 and dr_last == 7 at t240: got " + num(ph240) + " " + num(last240));
            hcheck(ok && pan288 == 0, "decline: g_panel == 0 at t288: got " + num(pan288));
            hcheck(ok && play == 0 && deep == 0 && beads == 1640 && xp == 1350, "decline: dr_play 0, dr_deep 0, beads and XP unchanged: got " + num(play) + " " + num(deep) + " " + num(beads) + " " + num(xp));
            hcheck(ok && at1200.size() == 64 && words_str(at1200, 38, 42) == "1213726721 8 7 1350" && at1200[47] == 899664698,
                   "decline: at t1200 slots 38..41 are 1213726721 8 7 1350 and slot 47 is 899664698: got " + (at1200.size() == 64 ? words_str(at1200, 38, 42) + " / " + num(at1200[47]) : "?"));
        }
        if (at1200.size() == 64 && furn_boot(src, at1200, "decline reload")) {
            const std::vector<int> m = mask_script("30:64,31:0", 2000);
            bool never10 = true;
            const bool ok = fx_ticks(m, 1, 2000, "decline reload", [&](int) { if (gi("g_panel") == 10) never10 = false; });
            hcheck(ok && never10, "decline reload: the saved words never show g_panel == 10 in 2000 ticks");
        }
    }

    // ---- 31. Promotion, events, swap ----
    section(31, "HOMEFIRE promotion, events and hot swap");
    {
        const std::vector<int64_t> h8 = fixture_words("homefire_ext_day6_h8.txt");
        if (h8.size() == 64 && furn_boot(src, h8, "promotion")) {
            const std::vector<int> m = mask_script("30:64,31:0,40:2,41:0,50:2,51:0,60:2,61:0,70:2,71:0,80:2,81:0,90:16,91:0,100:16,101:0", 3000);
            int64_t st100 = -1, wm100 = -1, rank = -1, merit = -1, beads = -1, xp = -1, t0 = -1, t1 = -1, slot39 = -1;
            const bool ok = fx_ticks(m, 1, 3000, "promotion", [&](int t) {
                if (t == 100) { st100 = gi("w_state"); wm100 = gi("w_wmood"); }
                if (t == 1312) { rank = gi("g_rank"); merit = gi("g_merit"); beads = gi("g_beads"); xp = gi("g_xp"); t0 = ga("ts_id", 0); t1 = ga("ts_id", 1); }
                if (t == 3000) slot39 = save_words()[39];
            });
            hcheck(ok && st100 == 4 && wm100 == 0, "promotion: at t100 Wick is at work (w_state 4) and left in a BRIGHT mood (w_wmood 0): got " + num(st100) + " " + num(wm100));
            hcheck(ok && rank == 1 && merit == 1, "promotion: at t1312 rank 1 merit 1: got " + num(rank) + " " + num(merit));
            hcheck(ok && beads == 1765 && xp == 1395, "promotion: beads +125 (1765) and XP +45 (1395): got " + num(beads) + " " + num(xp));
            hcheck(ok && t0 == 17 && t1 == 56, "promotion: toasts 17 then 56: got " + num(t0) + " " + num(t1));
            hcheck(ok && slot39 == 589830, "promotion: at t3000 slot 39 == 589830 (day 6, rank 1, merit 1): got " + num(slot39));
        }
        const std::vector<int64_t> h15 = fixture_words("homefire_v1_day9_h15.txt");
        if (h15.size() == 64 && furn_boot(src, h15, "firefly")) {
            const std::vector<int> m = mask_script("30:64,31:0", 3631);
            int64_t t2190 = -1, b2190 = -1, b3629 = -1, b3630 = -1, a3630 = -1, c3630 = -1, ev = gi("g_ev");
            const bool ok = fx_ticks(m, 1, 3631, "firefly", [&](int t) {
                if (t == 2190) { t2190 = ga("ts_id", 0); b2190 = gi("g_beads"); }
                if (t == 3629) b3629 = gi("g_beads");
                if (t == 3630) { b3630 = gi("g_beads"); a3630 = ga("ts_id", 0); c3630 = ga("ts_id", 1); }
            });
            hcheck(ok && ev == 4, "firefly: day 9 has the FIREFLY event (g_ev == 4): got " + num(ev));
            hcheck(ok && t2190 == 53, "firefly: toast 53 at 18:00 (t2190): got " + num(t2190));
            hcheck(ok && b3630 - b3629 == 15 && b3630 == b2190 + 15, "firefly: the gift at 20:00 (t3630) is +15 beads: got " + num(b3630 - b3629));
            hcheck(ok && a3630 == 54 && c3630 == 17, "firefly: toasts 54 then 17 at t3630: got " + num(a3630) + " " + num(c3630));
        }
        const std::vector<int64_t> h10 = fixture_words("homefire_v1_day5_h10.txt");
        // The fixtures hold 20 items (a full house), so the last word is cleared first (slot 63 is recomputed) to leave room to buy.
        auto buy_stool = [&](std::vector<int64_t> w, const std::string& tag, int64_t* ev, int64_t* price, int64_t* paid, int64_t* hold) {
            w[33] = 0;
            w = with_checksum(w);
            if (!furn_boot(src, w, tag)) return;
            *ev = gi("g_ev");
            // SELECT -> DESIGN, B opens the catalogue (the first card is the STOOL, kind 3, price 15), A buys it.
            const std::vector<int> m = mask_script("30:16,31:0,40:128,41:0,50:32,51:0,60:16,61:0", 80);
            const int64_t beads0 = gi("g_beads");
            fx_ticks(m, 1, 80, tag, [&](int t) { if (t == 70) { *price = gi("d_price"); *paid = beads0 - gi("g_beads"); *hold = gi("g_hold_k"); } });
        };
        if (h10.size() == 64) {
            int64_t ev = -1, price = -1, paid = -1, hold = -1;
            buy_stool(h10, "market", &ev, &price, &paid, &hold);
            hcheck(ev == 1, "market: day 5 is MARKET DAY (g_ev == 1): got " + num(ev));
            hcheck(hold == 3 && price == 12 && paid == 12, "market: buying the STOOL costs 12, 80% of 15: got hold " + num(hold) + " price " + num(price) + " paid " + num(paid));
            ev = price = paid = hold = -1;
            buy_stool(d6, "no market", &ev, &price, &paid, &hold);
            hcheck(ev == 0 && hold == 3 && price == 15 && paid == 15, "market: on day 6 (no event) the STOOL costs the full 15: got ev " + num(ev) + " price " + num(price) + " paid " + num(paid));
        }
        const std::vector<int64_t> h9 = fixture_words("homefire_v1_day4_h9.txt");
        if (h9.size() == 64 && furn_boot(src, h9, "rain")) hcheck(gi("g_ev") == 8, "rain: day 4 is a RAIN day (g_ev == 8): got " + num(gi("g_ev")));

        // Hot swap: the wave 2 cart runs on ext_day4, the wave 3 cart is loaded at t100. The old cart has no block globals;
        // they arrive at their defaults and `reloaded()` reads the block back, so the next autosave keeps it.
        const std::vector<int64_t> e4 = fixture_words("homefire_ext_day4.txt");
        const std::string old = fixture("homefire_wave2.ember");
        if (e4.size() == 64 && !old.empty() && furn_boot(old, e4, "swap old")) {
            const std::vector<int> m = mask_script("30:64,31:0", 900);
            bool ok = fx_ticks(m, 1, 100, "swap old", nullptr);
            const int rc = load(src, 0);
            hcheck(rc == 1, "swap: the wave 3 source over the wave 2 cart returns 1 PRESERVED (got " + std::to_string(rc) + ")");
            hcheck(ec_stat(7) == 186 && ec_stat(8) == 82 && ec_stat(9) == 3, "swap: kept 186, added 82 (34, the music phase, the 4 dream rotation globals, dr_y, the 15 family globals and the 10 of F2: fm_who, fm_pick, fm_heart_until, fm_wick_goal, fm_visitor_tile, fm_seat, fm_sweet, fm_famday, fm_dearday, letter_stars_lack, plus the 17 Global Scoreboard overlay globals g_lb_open, g_lb_inited, g_lb_run_open, g_lb_run_score, g_lb_run_board, g_lb_run_mode, g_lb_board, g_lb_sub_wait, g_lb_sent, g_lb_failed, g_lb_cur, g_lb_t, g_lb_ch, g_lb_auto_pending, g_lb_auto_t, g_lb_is_new_best, g_lb_auto_opened), reset 3 (the wall arrays grow to 12, menu_v to 5): got " + std::to_string(ec_stat(7)) + " " + std::to_string(ec_stat(8)) + " " + std::to_string(ec_stat(9)));
            hcheck(gi("g_rank") == 2 && gi("g_merit") == 3 && gi("dr_best") == 40 && gi("dr_last") == 3 && gi("g_ev") == 8,
                   "swap: the block comes back (rank 2, merit 3, best 40, last 3, g_ev 8): got " + num(gi("g_rank")) + " " + num(gi("g_merit")) + " " + num(gi("dr_best")) + " " + num(gi("dr_last")) + " " + num(gi("g_ev")));
            ok = ok && fx_ticks(m, 101, 900, "swap new", nullptr);
            const std::vector<int64_t> now = save_words();
            hcheck(ok && words_str(now, 38, 42) == "1213726721 1703940 2621443 1350" && now[47] == 324020922,
                   "swap: the 19:00 autosave keeps the block (slots 38..41 and slot 47 == 324020922): got " + words_str(now, 38, 42) + " / " + num(now[47]));
        }
    }
}


// ------------------------------------------------------------------ the neighbour (HOMEFIRE family, wave F1; plan_HOMEFIRE_FAMILY.md 12.2)
// The day the save's letter is for: the day from 07:00, the day before until then.
static int64_t letter_day_of(const std::vector<int64_t>& w) {
    const int64_t day = w[1] & 65535;
    return ((w[1] >> 16) & 31) >= 7 ? day : std::max<int64_t>(1, day - 1);
}
// A family-day flag (bit 26) carries the low 3 bits of its letter day in bits 27-29; a save built for a day and hour has them.
static std::vector<int64_t> stamped(std::vector<int64_t> w) {
    if (w[38] != 0 && ((w[43] >> 26) & 1) != 0) {
        w[43] = (w[43] & ~(int64_t(7) << 27)) | ((letter_day_of(w) & 7) << 27);
        w[47] = ext_sum31(w);
    }
    return with_checksum(w);
}
// Word 43 of a save, bits 0-6 GLIM's warmth and bit 25 "a visit happened today"; the rest of the block is made if missing.
static std::vector<int64_t> with_family(std::vector<int64_t> w, int64_t word43, bool stamp = true) {
    if (w[38] == 0) {
        w[38] = 1213726721; w[39] = w[1] & 65535; w[40] = 0; w[41] = w[3]; w[42] = 0;
    }
    w[43] = word43;
    w[47] = ext_sum31(w);
    return stamp ? stamped(w) : with_checksum(w);
}
static std::vector<int64_t> at_hour(std::vector<int64_t> w, int hour) {
    w[1] = (w[1] & ~(int64_t(31) << 16)) | (int64_t(hour) << 16);
    return stamped(w);
}

// START, the cursor to the door (the 5x5 room's door tile is (3, 0)), A: the door menu is open.
static void open_door(Driver& d) {
    d.idle(30);
    d.tap(64);
    d.tap(2);
    d.tap(2);
    d.tap(16);
}

// The number of rows of the door menu, and its last row, for a save.
static void door_rows(const std::string& src, const std::vector<int64_t>& w, const std::string& tag, int64_t want_n, bool invite) {
    if (!furn_boot(src, w, tag)) return;
    Driver d;
    d.tag = tag;
    open_door(d);
    const int64_t n = gi("menu_n");
    hcheck(d.ok && gi("g_panel") == 1 && n == want_n, tag + ": the door menu has " + num(want_n) + " rows: got " + num(n));
    hcheck(d.ok && ((n > 0 && ga("menu_v", int(n) - 1) == 43) == invite), tag + (invite ? ": the last row is INVITE GLIM (43)" : ": no INVITE GLIM row"));
}

static int64_t last_toast() { return gi("ts_n") > 0 ? ga("ts_id", int(gi("ts_n")) - 1) : -1; }

static void sec_family_visit(const std::string& src) {
    section(41, "HOMEFIRE family F1: the visit");
    const std::vector<int64_t> cot = fixture_words("homefire_v1_day4_cot.txt");
    if (cot.size() != 64) { hcheck(false, "visit: the user's room fixture is missing"); return; }

    // The INVITE row: level 2 or more, 09:00-18:00, once a day, not while Wick sulks.
    door_rows(src, cot, "row at 15:00", 3, true);
    door_rows(src, at_hour(cot, 8), "row at 08:00", 2, false);
    door_rows(src, at_hour(cot, 9), "row at 09:00", 3, true);
    door_rows(src, at_hour(cot, 17), "row at 17:00", 3, true);
    door_rows(src, at_hour(cot, 18), "row at 18:00", 2, false);
    {
        std::vector<int64_t> w = cot;
        w[3] = 0;
        door_rows(src, with_checksum(w), "row at level 1", 2, false);
        w = cot;
        w[4] |= int64_t(3) << 7;   // 3 berries: SELL BERRIES comes before INVITE
        door_rows(src, with_checksum(w), "row with berries", 4, true);
        w = cot;
        w[5] &= ~(int64_t(1023) << 20);   // no JOY: Wick sulks
        door_rows(src, with_checksum(w), "row while Wick sulks", 2, false);
    }
    door_rows(src, with_family(cot, int64_t(1) << 25), "row after today's visit", 2, false);

    if (!furn_boot(src, cot, "visit")) return;
    Driver d;
    d.tag = "visit";
    const int64_t xp0 = gi("g_xp");
    open_door(d);
    d.tap(4);   // UP from the first row wraps to the last
    hcheck(d.ok && gi("menu_sel") == 2, "visit: UP from row 0 reaches INVITE GLIM (row 2): got " + num(gi("menu_sel")));
    hcheck(d.ok && fnv_fb() == 0x62326e6eu, "visit: the door menu with INVITE GLIM selected: " + hx(fnv_fb()));
    d.tap(16);
    const int64_t m0 = gi("g_min");
    hcheck(d.ok && gi("vis_on") == 1 && gi("fm_visited") == 1 && gi("g_panel") == 0 && ga("fm_warm", 0) == 0, "visit: GLIM is in (fm_on 1, fm_visited 1, no warmth yet): got " + num(gi("vis_on")) + " " + num(gi("fm_visited")));
    hcheck(d.ok && last_toast() == 58 && gi("vis_cell") == 14 && gi("fm_left") == 180, "visit: toast 58, GLIM at the door cell 14, 180 minutes left: got " + num(last_toast()) + " " + num(gi("vis_cell")) + " " + num(gi("fm_left")));
    {
        std::vector<int64_t> s = save_words();
        hcheck(s[43] == 33554432 && s[47] == ext_sum31(s) && s[38] == 1213726721, "visit: the invite saved word 43 = bit 25 and a valid block: got " + num(s[43]));
    }
    d.idle(2);
    hcheck(d.ok && fnv_fb() == 0x3382fffdu, "visit: GLIM at the door, the toast up: " + hx(fnv_fb()));

    // Wait for GLIM to cross the room: walking, depth-sorted against the cot and the armchair.
    bool walked = false;
    for (int i = 0; i < 400 && d.ok && !walked; ++i) {
        d.idle(1);
        if (gi("vis_step") == 7 && gi("vis_cell") != 14) walked = true;
    }
    hcheck(walked, "visit: GLIM walks into the room");
    hcheck(d.ok && fnv_fb() == 0x0ac3afe6u, "visit: GLIM walking (cell " + num(gi("vis_cell")) + " to " + num(gi("vis_next")) + "): " + hx(fnv_fb()));

    auto settle = [&]() {   // GLIM sits at the goal, off the door tile where A opens the door menu, with at least 40 ticks before wandering off
        for (int i = 0; i < 900 && d.ok; ++i) {
            if (gi("g_panel") == 0 && gi("vis_step") == 0 && gi("vis_cell") == gi("vis_goal") && gi("vis_cell") != 14 && gi("fm_wait") >= 40 && gi("fm_job") == 0 && gi("vis_job_ticks") == 0 && gi("vis_on") == 1) return true;
            d.idle(1);
        }
        return false;
    };
    auto tap_glim = [&](int row) {   // the cursor onto GLIM, A, the row, A
        const int64_t c = gi("vis_cell");
        const int64_t x = c % 10 - 1, y = c / 10 - 1;
        for (int i = 0; i < 20 && d.ok; ++i) {
            if (gi("g_cx") < x) d.tap(2); else if (gi("g_cx") > x) d.tap(1);
            else if (gi("g_cy") < y) d.tap(8); else if (gi("g_cy") > y) d.tap(4);
            else break;
        }
        d.tap(16);
        if (gi("g_panel") != 1 || gi("menu_obj") != -2) return false;
        for (int i = 0; i < row; ++i) d.tap(8);
        return true;
    };
    auto finish = [&]() {   // the verb runs to its end
        for (int i = 0; i < 1600 && d.ok; ++i) { if (gi("fm_job") == 0 && gi("w_state") != 1) return true; d.idle(1); }
        return false;
    };
    auto joined = [&](int verb) {   // wait for both to be there: the verb starts
        for (int i = 0; i < 1200 && d.ok; ++i) { if (gi("vis_job_ticks") > 0 && gi("fm_job") == verb) return true; d.idle(1); }
        return false;
    };

    // A on GLIM: the panel with its four actions.
    hcheck(settle() && tap_glim(0), "visit: A on GLIM opens the panel (g_panel 1, menu_obj -2)");
    hcheck(d.ok && gi("menu_n") == 4 && ga("menu_v", 0) == 40 && ga("menu_v", 1) == 41 && ga("menu_v", 2) == 42 && ga("menu_v", 3) == 44, "visit: the panel has CHAT, SHARE SNACK, SIT BY LAMP and PLAY A TUNE (40, 41, 42, 44)");
    hcheck(d.ok && fnv_fb() == 0x88b80fb6u, "visit: the panel: name, stage word and four actions: " + hx(fnv_fb()));

    // CHAT +3 warmth and +2 xp.
    d.tap(16);
    hcheck(joined(40), "visit: CHAT starts once Wick and GLIM are together");
    hcheck(d.ok && ga("fm_warm", 0) == 3 && gi("g_xp") == xp0 + 2 && last_toast() == 60 && ga("ts_val", int(gi("ts_n")) - 1) == 3, "visit: CHAT: warmth 3, xp +2, toast 60 with 3: got " + num(ga("fm_warm", 0)) + " " + num(gi("g_xp") - xp0) + " " + num(last_toast()));
    d.idle(30);
    hcheck(d.ok && fnv_fb() == 0x7b82c4abu, "visit: Wick and GLIM chatting, the warmth toast up: " + hx(fnv_fb()));
    hcheck(finish(), "visit: CHAT ends");

    // SHARE SNACK +5, the crate's snack costs 2 beads.
    const int64_t beads0 = gi("g_beads"), fuel0 = ga("need", 0);
    hcheck(settle(), "visit: GLIM settles again");
    hcheck(tap_glim(1), "visit: A on GLIM again");
    d.tap(16);
    hcheck(joined(41), "visit: SHARE SNACK starts at the crate, table or stove");
    hcheck(d.ok && ga("fm_warm", 0) == 8 && gi("g_xp") == xp0 + 6 && gi("g_beads") == beads0 - 2 && ga("need", 0) > fuel0, "visit: SHARE SNACK: warmth 8, xp +6 in all, 2 beads paid, fuel up: got " + num(ga("fm_warm", 0)) + " " + num(gi("g_xp") - xp0) + " " + num(beads0 - gi("g_beads")));
    hcheck(finish(), "visit: SHARE SNACK ends");

    // SIT BY LAMP +5 and +2 for a lamp, which GLIM likes: 7, cut by the cap of 12 a visit to 4.
    hcheck(settle() && tap_glim(2), "visit: A on GLIM a third time");
    d.tap(16);
    hcheck(joined(42), "visit: SIT BY LAMP starts at a lamp, the stove or the hearth");
    hcheck(d.ok && ga("fm_warm", 0) == 12 && gi("fm_gain") == 12 && gi("g_xp") == xp0 + 10, "visit: SIT BY LAMP: the cap of 12 cuts it to 4, warmth 12, xp +10 in all: got " + num(ga("fm_warm", 0)) + " " + num(gi("fm_gain")) + " " + num(gi("g_xp") - xp0));
    hcheck(finish(), "visit: SIT BY LAMP ends");

    // The cap: a fourth verb adds nothing, gives no xp and says so.
    hcheck(settle() && tap_glim(0), "visit: A on GLIM a fourth time");
    d.tap(16);
    hcheck(joined(40), "visit: CHAT again");
    hcheck(d.ok && ga("fm_warm", 0) == 12 && gi("g_xp") == xp0 + 10 && last_toast() == 61, "visit: at the cap CHAT adds no warmth and no xp and toasts 61: got " + num(ga("fm_warm", 0)) + " " + num(gi("g_xp") - xp0) + " " + num(last_toast()));
    hcheck(finish(), "visit: CHAT ends at the cap");
    {
        const std::vector<int64_t> s = save_words();
        hcheck(s[43] == 12 + 33554432 && s[47] == ext_sum31(s), "visit: slot 43 holds warmth 12 and the visited bit: got " + num(s[43]));
    }

    // The visit ends 180 game minutes after it began, GLIM leaves by the door and waves there.
    int64_t g_leave = -1, wait_at_door = -1, left_at = -1;
    for (int i = 0; i < 6000 && d.ok && gi("vis_on") != 0; ++i) {
        d.idle(1);
        if (g_leave < 0 && gi("vis_on") == 2) g_leave = gi("g_min");
        if (wait_at_door < 0 && gi("vis_on") == 2 && gi("vis_cell") == 14 && gi("vis_step") == 0) { wait_at_door = d.t; hcheck(fnv_fb() == 0xda31c6ceu, "visit: GLIM waves at the door: " + hx(fnv_fb())); }
        if (gi("vis_on") == 0) left_at = d.t;
    }
    hcheck(d.ok && left_at > 0 && g_leave >= 0, "visit: GLIM left");
    hcheck(d.ok && g_leave == m0 + 180, "visit: GLIM starts for the door at minute " + num(m0 + 180) + " (3 hours after the invite): got " + num(g_leave));
    hcheck(d.ok && wait_at_door > 0 && left_at - wait_at_door >= 89 && left_at - wait_at_door <= 91 && last_toast() == 59, "visit: GLIM waves for 90 ticks, then toast 59: waited " + num(left_at - wait_at_door));
    hcheck(d.ok && gi("vis_cell") == 14 && ga("fm_warm", 0) == 12, "visit: GLIM left from the door cell, the warmth is still 12");
    d.idle(10);
    hcheck(d.ok && fnv_fb() == 0x865d0164u, "visit: the room after GLIM left: " + hx(fnv_fb()));

    // Once a day: the row stays hidden for the rest of the day.
    for (int i = 0; i < 20 && d.ok; ++i) {
        if (gi("g_cx") < 3) d.tap(2); else if (gi("g_cx") > 3) d.tap(1);
        else if (gi("g_cy") > 0) d.tap(4);
        else break;
    }
    d.tap(16);
    hcheck(d.ok && gi("g_panel") == 1 && gi("menu_n") == 2, "visit: the door menu has no INVITE row for the rest of the day: got " + num(gi("menu_n")));
    d.tap(32);

    // Save and reload cold: the warmth and the visited bit come back, and so does slot 47.
    {
        const std::vector<int64_t> s = save_words();
        if (furn_boot(src, s, "visit reload")) {
            hcheck(ga("fm_warm", 0) == 12 && gi("fm_visited") == 1 && gi("vis_on") == 0, "visit: a cold reload reads warmth 12, visited today, nobody here: got " + num(ga("fm_warm", 0)) + " " + num(gi("fm_visited")) + " " + num(gi("vis_on")));
            Driver r;
            r.tag = "visit reload";
            r.idle(30); r.tap(64); r.tap(128); r.idle(20); r.tap(128); r.idle(20);
            const std::vector<int64_t> s2 = save_words();
            hcheck(r.ok && s2[43] == s[43] && s2[47] == s[47], "visit: the reload re-saves slot 43 and slot 47 as they were");
        }
    }

    // The next day: midnight clears the bit and the row is back at 09:00.
    {
        std::vector<int64_t> w = with_family(at_hour(cot, 23), 5 + (int64_t(1) << 25));
        if (furn_boot(src, w, "midnight")) {
            Driver r;
            r.tag = "midnight";
            r.idle(30); r.tap(64);
            hcheck(r.ok && gi("fm_visited") == 1 && ga("fm_warm", 0) == 5, "visit: 23:00 starts with the bit set and warmth 5");
            for (int i = 0; i < 1500 && r.ok && gi("fm_visited") == 1; ++i) r.idle(1);
            hcheck(r.ok && gi("fm_visited") == 0 && gi("g_day") == 5 && ga("fm_warm", 0) == 5, "visit: midnight clears the bit and keeps the warmth (day 5): got " + num(gi("fm_visited")) + " " + num(gi("g_day")));
        }
    }

    // WORK is refused while GLIM visits: Wick stays, GLIM stays, and the toast says who is here.
    {
        if (furn_boot(src, at_hour(cot, 10), "work during a visit")) {
            Driver r;
            r.tag = "work during a visit";
            open_door(r);
            r.tap(4);
            r.tap(16);
            r.tap(16);
            hcheck(r.ok && gi("vis_on") == 1 && gi("g_panel") == 1 && gi("menu_obj") == -1 && gi("menu_n") == 2 && ga("menu_v", 0) == 28, "visit: A at the door while GLIM stands there opens the door menu (WORK, LETTER)");
            r.tap(16);
            r.idle(30);
            hcheck(r.ok && gi("w_state") != 4 && gi("vis_on") == 1 && last_toast() == 58, "visit: WORK during a visit is refused with toast 58: state " + num(gi("w_state")) + " toast " + num(last_toast()));
        }
    }

    // Warmth 100 reads CLOSE FRIEND like 99: nobody is the dear one before PAIR FLAMES.
    {
        uint32_t panel_hash[2] = {0, 0};
        const int64_t warmths[2] = {99, 100};
        for (int n = 0; n < 2; ++n) {
            if (!furn_boot(src, with_family(cot, warmths[n]), "stage word")) continue;
            Driver r;
            r.tag = "stage word";
            r.idle(30); r.tap(64);
            r.tap(2); r.tap(2); r.tap(16);
            r.tap(4); r.tap(16);
            for (int i = 0; i < 900 && r.ok; ++i) {
                if (gi("g_panel") == 0 && gi("vis_step") == 0 && gi("vis_cell") == gi("vis_goal") && gi("vis_cell") != 14 && gi("fm_wait") >= 40 && gi("vis_on") == 1) break;
                r.idle(1);
            }
            const int64_t c = gi("vis_cell");
            for (int i = 0; i < 20 && r.ok; ++i) {
                if (gi("g_cx") < c % 10 - 1) r.tap(2); else if (gi("g_cx") > c % 10 - 1) r.tap(1);
                else if (gi("g_cy") < c / 10 - 1) r.tap(8); else if (gi("g_cy") > c / 10 - 1) r.tap(4);
                else break;
            }
            r.tap(16);
            if (r.ok && gi("g_panel") == 1 && gi("menu_obj") == -2) panel_hash[n] = fnv_fb();
        }
        hcheck(panel_hash[0] != 0 && panel_hash[0] == panel_hash[1], "visit: GLIM's panel at warmth 100 is the one at 99 (CLOSE FRIEND, not DEAR ONE): " + hx(panel_hash[0]) + " " + hx(panel_hash[1]));
    }

    // The critical override covers GLIM's verbs: a starving Wick is not pulled away from the meal, and a second A forces the verb.
    {
        std::vector<int64_t> w = cot;
        w[5] = (w[5] & ~int64_t(1023)) | 100;   // FUEL 1000
        if (furn_boot(src, with_checksum(w), "crit")) {
            Driver r;
            r.tag = "crit";
            r.idle(30); r.tap(64);
            r.tap(2); r.tap(2); r.tap(16);
            r.tap(4); r.tap(16);
            bool at_rest = false;
            for (int i = 0; i < 900 && r.ok && !at_rest; ++i) {
                at_rest = gi("g_panel") == 0 && gi("vis_step") == 0 && gi("vis_cell") == gi("vis_goal") && gi("vis_cell") != 14 && gi("vis_on") == 1 && ga("need", 0) < 1500;
                if (!at_rest) r.idle(1);
            }
            hcheck(r.ok && at_rest, "visit: a starving Wick (FUEL " + num(ga("need", 0)) + ") with GLIM settled in the room");
            if (r.ok && at_rest) {
                const int64_t c = gi("vis_cell");
                for (int i = 0; i < 20 && r.ok; ++i) {
                    if (gi("g_cx") < c % 10 - 1) r.tap(2); else if (gi("g_cx") > c % 10 - 1) r.tap(1);
                    else if (gi("g_cy") < c / 10 - 1) r.tap(8); else if (gi("g_cy") > c / 10 - 1) r.tap(4);
                    else break;
                }
                r.tap(16);
                hcheck(r.ok && gi("g_panel") == 1 && gi("menu_obj") == -2, "visit: A on GLIM opens the panel while Wick is starving");
                r.tap(16);
                hcheck(r.ok && gi("g_panel") == 1 && gi("crit_row") == 0 && gi("fm_job") == 0, "visit: CHAT is refused while FUEL is critical (the panel stays, crit_row 0): got " + num(gi("g_panel")) + " " + num(gi("crit_row")));
                r.tap(16);
                hcheck(r.ok && gi("g_panel") == 0 && gi("fm_job") == 40, "visit: a second A forces CHAT: got " + num(gi("g_panel")) + " " + num(gi("fm_job")));
            }
        }
    }

    // After a verb on the door tile GLIM walks off it, so A on the door opens the door menu rather than hiding behind GLIM.
    {
        if (furn_boot(src, cot, "door parking")) {
            Driver r;
            r.tag = "door parking";
            r.idle(30); r.tap(64);
            r.tap(2); r.tap(2); r.tap(16);
            r.tap(4); r.tap(16);
            bool at_rest = false;
            for (int i = 0; i < 900 && r.ok && !at_rest; ++i) {
                at_rest = gi("g_panel") == 0 && gi("vis_step") == 0 && gi("vis_cell") == gi("vis_goal") && gi("vis_cell") != 14 && gi("fm_wait") >= 40 && gi("vis_on") == 1;
                if (!at_rest) r.idle(1);
            }
            const int64_t c = gi("vis_cell");
            for (int i = 0; i < 20 && r.ok && at_rest; ++i) {
                if (gi("g_cx") < c % 10 - 1) r.tap(2); else if (gi("g_cx") > c % 10 - 1) r.tap(1);
                else if (gi("g_cy") < c / 10 - 1) r.tap(8); else if (gi("g_cy") > c / 10 - 1) r.tap(4);
                else break;
            }
            r.tap(16);
            r.tap(8); r.tap(8);
            r.tap(16);
            bool joined_lamp = false;
            for (int i = 0; i < 1200 && r.ok && !joined_lamp; ++i) { joined_lamp = gi("vis_job_ticks") > 0; if (!joined_lamp) r.idle(1); }
            hcheck(r.ok && joined_lamp && gi("fm_job") == 42, "visit: SIT BY LAMP starts for the door parking check");
            const int64_t job_cell = gi("vis_job_cell");
            for (int i = 0; i < 1600 && r.ok && gi("fm_job") != 0; ++i) r.idle(1);
            int parked = 0;
            for (int i = 0; i < 60 && r.ok; ++i) { r.idle(1); if (gi("vis_cell") == 14 && gi("vis_step") == 0) ++parked; }
            hcheck(r.ok && parked <= 2, "visit: after SIT BY LAMP (job cell " + num(job_cell) + ") GLIM leaves the door tile at once: parked " + num(parked) + " of 60 ticks");
        }
    }

    // Furniture set down on GLIM's tile moves GLIM to the nearest free tile.
    {
        if (furn_boot(src, cot, "design over glim")) {
            Driver r;
            r.tag = "design over glim";
            r.idle(30); r.tap(64);
            r.tap(2); r.tap(2); r.tap(16);
            r.tap(4); r.tap(16);
            bool at_rest = false;
            for (int i = 0; i < 900 && r.ok && !at_rest; ++i) {
                at_rest = gi("g_panel") == 0 && gi("vis_step") == 0 && gi("vis_cell") == gi("vis_goal") && gi("vis_cell") != 14 && gi("fm_wait") >= 40 && gi("vis_on") == 1;
                if (!at_rest) r.idle(1);
            }
            int64_t item = -1;
            for (int64_t i = 0; i < gi("ob_n"); ++i) {
                const int64_t k = ga("ob_k", int(i));
                const bool one = k == 1 || k == 3 || k == 5 || k == 8 || k == 10 || k == 11 || k == 12 || k == 16 || k == 17 || k == 20;
                if (one && (ga("ob_y", int(i)) + 1) * 10 + ga("ob_x", int(i)) + 1 != gi("vis_cell") && i != gi("w_obj")) { item = i; break; }
            }
            hcheck(r.ok && at_rest && item >= 0, "visit: a one-tile item to move onto GLIM");
            if (r.ok && at_rest && item >= 0) {
                const int64_t gc = gi("vis_cell");
                auto cursor_to = [&](int64_t x, int64_t y) {
                    for (int i = 0; i < 30 && r.ok; ++i) {
                        if (gi("g_cx") < x) r.tap(2); else if (gi("g_cx") > x) r.tap(1);
                        else if (gi("g_cy") < y) r.tap(8); else if (gi("g_cy") > y) r.tap(4);
                        else break;
                    }
                };
                r.tap(128);
                cursor_to(ga("ob_x", int(item)), ga("ob_y", int(item)));
                r.tap(16);
                cursor_to(gc % 10 - 1, gc / 10 - 1);
                r.tap(16);
                const bool placed = r.ok && gi("g_hold_k") < 0;
                hcheck(placed, "visit: the item is set down on GLIM's tile");
                const int64_t moved_to = gi("vis_cell");
                hcheck(r.ok && placed && moved_to != gc && gi("vis_goal") == moved_to && gi("vis_step") == 0,
                       "visit: GLIM steps off the covered tile " + num(gc) + " to " + num(moved_to));
                r.tap(128);
                bool onto_item = false;
                for (int i = 0; i < 250 && r.ok; ++i) { r.idle(1); onto_item = onto_item || gi("vis_cell") == gc || (gi("vis_step") > 0 && gi("vis_next") == gc); }
                hcheck(r.ok && gi("vis_on") != 0 && !onto_item, "visit: and GLIM never walks onto the furniture");
            }
        }
    }

    // Furniture set down on the tile GLIM is walking to: GLIM stops short, and A on the tile opens the item's menu.
    {
        if (furn_boot(src, cot, "design over goal")) {
            Driver r;
            r.tag = "design over goal";
            r.idle(30); r.tap(64);
            r.tap(2); r.tap(2); r.tap(16);
            r.tap(4); r.tap(16);
            auto tiles_to_goal = [&] { return std::abs(gi("vis_cell") % 10 - gi("vis_goal") % 10) + std::abs(gi("vis_cell") / 10 - gi("vis_goal") / 10); };
            bool walking = false;
            for (int i = 0; i < 1500 && r.ok && !walking; ++i) {
                walking = gi("g_panel") == 0 && gi("vis_step") == 0 && gi("vis_on") == 1 && gi("fm_job") == 0 && gi("vis_goal") != 14 && tiles_to_goal() >= 2;
                if (!walking) r.idle(1);
            }
            int64_t item = -1;
            for (int64_t i = 0; walking && i < gi("ob_n"); ++i) {
                const int64_t k = ga("ob_k", int(i));
                const bool one = k == 1 || k == 3 || k == 5 || k == 8 || k == 10 || k == 11 || k == 12 || k == 16 || k == 17 || k == 20;
                if (one && (ga("ob_y", int(i)) + 1) * 10 + ga("ob_x", int(i)) + 1 != gi("vis_goal") && i != gi("w_obj")) { item = i; break; }
            }
            hcheck(r.ok && walking && item >= 0, "visit: GLIM is 2 or more tiles from the goal, and a one-tile item can move onto it");
            if (r.ok && walking && item >= 0) {
                const int64_t goal = gi("vis_goal");
                auto cursor_to = [&](int64_t x, int64_t y) {
                    for (int i = 0; i < 30 && r.ok; ++i) {
                        if (gi("g_cx") < x) r.tap(2); else if (gi("g_cx") > x) r.tap(1);
                        else if (gi("g_cy") < y) r.tap(8); else if (gi("g_cy") > y) r.tap(4);
                        else break;
                    }
                };
                r.tap(128);
                cursor_to(ga("ob_x", int(item)), ga("ob_y", int(item)));
                r.tap(16);
                cursor_to(goal % 10 - 1, goal / 10 - 1);
                r.tap(16);
                hcheck(r.ok && gi("g_hold_k") < 0, "visit: the item is set down on GLIM's goal tile");
                r.tap(128);
                bool onto_goal = false;
                for (int i = 0; i < 400 && r.ok && !onto_goal; ++i) { r.idle(1); onto_goal = gi("vis_cell") == goal || (gi("vis_step") > 0 && gi("vis_next") == goal); }
                hcheck(r.ok && gi("vis_on") != 0 && !onto_goal, "visit: GLIM never stands on, or steps onto, the covered goal tile");
                cursor_to(goal % 10 - 1, goal / 10 - 1);
                r.tap(16);
                hcheck(r.ok && gi("g_panel") == 1 && gi("menu_obj") >= 0, "visit: A on the goal tile opens the item's menu, not GLIM's panel: got panel " + num(gi("g_panel")) + " obj " + num(gi("menu_obj")));
            }
        }
    }

    // GLIM is never here unless invited: the 3600-tick home run's frames are the goldens (section 18), checked there.
    {
        if (furn_boot(src, cot, "quiet")) {
            Driver r;
            r.tag = "quiet";
            r.idle(30); r.tap(64);
            r.idle(1800);
            hcheck(r.ok && gi("vis_on") == 0 && ga("fm_warm", 0) == 0 && gi("fm_visited") == 0, "visit: with no invite nobody comes in 1,800 ticks");
        }
    }
}


// The 16 save fixtures of the wave 4 plan 7.2 (every HOMEFIRE save the harness has).
static const char* const kFamilyFixtures[] = {"homefire_v1_day2_localhost.txt", "homefire_v1_day4.txt", "homefire_v1_day4_badext.txt",
    "homefire_ext_day4.txt", "homefire_ext_day4_otherhome.txt", "homefire_ext_day4_morexp.txt", "homefire_ext_day4_clamp.txt",
    "homefire_v1_day6.txt", "homefire_v1_day7_h22.txt", "homefire_ext_day6_h8.txt", "homefire_v1_day9_h15.txt",
    "homefire_v1_day5_h10.txt", "homefire_v1_day4_h9.txt", "homefire_v1_day4_cot.txt", "homefire_w4_full.txt", "homefire_w4_7x7_block.txt"};

// A save booted, START at 30, SELECT at 60 and 90 (DESIGN in and out saves), then the words and the family globals.
static bool family_save_after(const std::string& cart, const std::vector<int64_t>& w, const std::string& tag, std::vector<int64_t>* saved, int extra_ticks = 0) {
    if (!furn_boot(cart, w, tag)) return false;
    const std::vector<int> m = mask_script("30:64,31:0,60:128,61:0,90:128,91:0", 120 + extra_ticks);
    const bool ok = fx_ticks(m, 1, 120 + extra_ticks, tag, nullptr);
    *saved = save_words();
    return ok;
}

static void sec_family_saves(const std::string& src) {
    section(42, "HOMEFIRE family F1: the save rules");
    const std::string wave4 = fixture("homefire_wave4.ember");
    const std::vector<int64_t> cot = fixture_words("homefire_v1_day4_cot.txt");
    const std::vector<int64_t> e4 = fixture_words("homefire_ext_day4.txt");
    if (wave4.empty() || cot.size() != 64 || e4.size() != 64) { hcheck(false, "saves: a fixture is missing"); return; }

    // (a) Every existing save loads and re-saves slots 0..47 as the wave 4 cart does, with no family.
    int same = 0;
    for (const char* nm : kFamilyFixtures) {
        const std::vector<int64_t> w = fixture_words(nm);
        std::vector<int64_t> a, b;
        const bool ok = w.size() == 64 && family_save_after(wave4, w, std::string("wave 4 ") + nm, &a) && family_save_after(src, w, std::string("family ") + nm, &b);
        const bool eq = ok && std::equal(a.begin(), a.begin() + 48, b.begin()) && b[43] == 0 && b[44] == 0 && b[45] == 0 && b[46] == 0 && ga("fm_warm", 0) == 0 && gi("fm_visited") == 0;
        hcheck(eq, std::string("fixture ") + nm + ": the family cart re-saves slots 0..47 as the wave 4 cart does, 43..46 stay 0");
        if (eq) ++same;
    }
    hcheck(same == 16, "saves: all 16 fixtures are identical (" + std::to_string(same) + ")");

    // (b) A home with warmth and nothing else writes its block (ext_used); the visited bit alone does too.
    {
        std::vector<int64_t> after;
        if (family_save_after(src, with_family(cot, 40), "warmth only", &after)) {
            hcheck(ga("fm_warm", 0) == 40 && gi("fm_visited") == 0, "saves: warmth 40 loads from a block with no rank, merit or dream best");
            hcheck(after[38] == 1213726721 && after[43] == 40 && after[47] == ext_sum31(after) && after[39] == 4 && after[41] == after[3], "saves: it re-saves the block with word 43 = 40 and slot 47 valid: got " + words_str(after, 38, 48));
        }
        if (family_save_after(src, with_family(cot, int64_t(1) << 25), "bit only", &after))
            hcheck(gi("fm_visited") == 1 && after[43] == 33554432 && after[47] == ext_sum31(after), "saves: the visited bit alone is kept and re-saved");
        // a home with no family at all still writes no block
        if (family_save_after(src, cot, "no family", &after))
            hcheck(after[38] == 0 && after[43] == 0 && after[47] == 0, "saves: a home with no rank, merit, best or family writes no block (slots 38..47 stay 0)");
    }

    // (c) Forged blocks are ignored and the save is still accepted; warmth 127 clamps to 100.
    {
        const std::vector<int64_t> good = with_family(cot, 50);
        const std::pair<const char*, std::vector<int64_t>> forged[] = {
            {"a later day", [&] { auto w = good; w[39] = 5; w[47] = ext_sum31(w); return with_checksum(w); }()},
            {"more xp", [&] { auto w = good; w[41] = w[3] + 1; w[47] = ext_sum31(w); return with_checksum(w); }()},
            {"a bad checksum", [&] { auto w = good; w[47] += 1; return with_checksum(w); }()},
            {"a bad magic", [&] { auto w = good; w[38] += 1; w[47] = ext_sum31(w); return with_checksum(w); }()},
        };
        if (furn_boot(src, good, "good block")) hcheck(ga("fm_warm", 0) == 50 && gi("g_has_save") == 1, "saves: the unforged block gives warmth 50");
        for (const auto& f : forged) {
            if (furn_boot(src, f.second, std::string("forged ") + f.first))
                hcheck(gi("g_has_save") == 1 && ga("fm_warm", 0) == 0 && gi("fm_visited") == 0 && gi("g_day") == 4, std::string("saves: a block from ") + f.first + " is ignored and the save is still accepted: warmth " + num(ga("fm_warm", 0)));
        }
        if (furn_boot(src, with_family(cot, 127 + (int64_t(1) << 25)), "clamp"))
            hcheck(ga("fm_warm", 0) == 100 && gi("fm_visited") == 1, "saves: warmth 127 clamps to 100: got " + num(ga("fm_warm", 0)));
        // the visited bit counts only on the block's own day
        {
            auto w = with_family(cot, 5 + (int64_t(1) << 25));
            w[39] = 3; w[47] = ext_sum31(w); w = with_checksum(w);
            if (furn_boot(src, w, "bit from an earlier day"))
                hcheck(gi("fm_visited") == 0 && ga("fm_warm", 0) == 5, "saves: a visited bit written on an earlier day is not read, the warmth is: got " + num(gi("fm_visited")) + " " + num(ga("fm_warm", 0)));
            door_rows(src, w, "row with a visited bit from an earlier day", 3, true);
        }
        // bits of a later wave (23, 24) are not read
        if (furn_boot(src, with_family(cot, 20 + (int64_t(3) << 23)), "later bits"))
            hcheck(ga("fm_warm", 0) == 20 && gi("fm_visited") == 0, "saves: the bits of later waves are not read: got " + num(ga("fm_warm", 0)) + " " + num(gi("fm_visited")));
    }

    // (d) Hot swap before wave 4's first autosave: slot 43 is still there, the family cart reads it back.
    {
        std::vector<int64_t> fam = e4;
        fam[43] = 40 + (int64_t(1) << 25);
        fam[47] = ext_sum31(fam);
        fam = with_checksum(fam);
        if (furn_boot(wave4, fam, "swap old")) {
            const std::vector<int> m = mask_script("30:64,31:0", 1000);
            bool ok = fx_ticks(m, 1, 100, "swap old", nullptr);
            hcheck(ok && save_words()[43] == fam[43] && gi("g_rank") == 2, "saves: before the swap slot 43 is still there (wave 4 has not saved) and its rank is 2");
            const int rc = load(src, 0);
            hcheck(rc == 1 && ec_stat(9) == 1, "saves: the family source over the wave 4 cart returns 1 PRESERVED and resets one global, menu_v (i64[4] to i64[5] for the 5-row panel): rc " + std::to_string(rc) + ", reset " + std::to_string(ec_stat(9)));
            std::printf("information: swap from wave 4: kept %d, added %d, reset %d\n", ec_stat(7), ec_stat(8), ec_stat(9));
            hcheck(ga("fm_warm", 0) == 40 && gi("fm_visited") == 1 && gi("g_rank") == 2 && gi("g_merit") == 3 && gi("dr_best") == 40, "saves: the family-only read brings warmth 40 and the visited bit back and keeps rank 2, merit 3, best 40: got " + num(ga("fm_warm", 0)) + " " + num(gi("fm_visited")) + " " + num(gi("g_rank")));
            ok = ok && fx_ticks(m, 101, 1000, "swap new", nullptr);
            const std::vector<int64_t> now = save_words();
            hcheck(ok && now[43] == fam[43] && now[47] == ext_sum31(now) && words_str(now, 38, 43) == words_str(fam, 38, 43), "saves: the autosave after the swap keeps the family (slot 43 and 47): got " + words_str(now, 38, 48));
        }
    }

    // (e) Rollback: the wave 4 cart loads a family save, keeps its own fields, and its next autosave writes 43..46 = 0.
    {
        std::vector<int64_t> fam = e4;
        fam[43] = 40 + (int64_t(1) << 25);
        fam[47] = ext_sum31(fam);
        fam = with_checksum(fam);
        std::vector<int64_t> after;
        if (family_save_after(wave4, fam, "rollback", &after, 900)) {
            hcheck(after[43] == 0 && after[44] == 0 && after[45] == 0 && after[46] == 0, "saves: rollback: the wave 4 cart's autosave writes 43..46 = 0 (the family is lost): got " + words_str(after, 43, 47));
            hcheck(after[38] == fam[38] && after[39] > 0 && after[40] != 0 && after[47] == ext_sum31(after) && gi("g_rank") == 2, "saves: rollback: its own block fields survive (rank 2) with a valid slot 47");
            if (furn_boot(src, after, "after rollback")) hcheck(ga("fm_warm", 0) == 0 && gi("fm_visited") == 0 && gi("g_rank") == 2, "saves: the family cart then loads that save with no family and rank 2");
        }
    }

    // (f) Rollback of a home whose block holds only the family: wave 4 writes no block at all, so 38..47 are all 0 and the rest is what it writes for the same save with no family.
    {
        const std::vector<int64_t> fam = with_family(cot, 40 + (int64_t(1) << 25));
        std::vector<int64_t> after;
        if (family_save_after(wave4, fam, "rollback family only", &after, 900)) {
            bool block_zero = true;
            for (int i = 38; i <= 47; ++i) block_zero = block_zero && after[size_t(i)] == 0;
            hcheck(block_zero, "saves: rollback of a family-only block: the wave 4 cart writes 38..47 = 0: got " + words_str(after, 38, 48));
            std::vector<int64_t> plain;
            const bool have_plain = family_save_after(wave4, cot, "rollback without the family", &plain, 900);
            std::string diff;
            for (int i = 0; i < 64; ++i) if ((i < 38 || i > 47) && have_plain && after[size_t(i)] != plain[size_t(i)]) diff += " " + std::to_string(i);
            hcheck(have_plain && diff.empty(), "saves: rollback of a family-only block: slots 0..37 and 48..63 equal those of the same save with no family:" + diff);
            if (furn_boot(src, after, "after family-only rollback")) hcheck(ga("fm_warm", 0) == 0 && gi("fm_visited") == 0 && gi("g_day") == 4, "saves: the family cart then loads that save with fm_warm 0 and the day kept");
        }
    }

    // (g) Words 43..46 of a later wave: this build keeps every bit it does not own and replaces its own (bits 0-22 and 25-30 of word 43).
    {
        const int64_t later = int64_t(3) << 23;
        auto with_words = [&](std::vector<int64_t> w, int64_t w43) {
            w = with_family(w, w43);
            w[44] = 123456789; w[45] = 7; w[46] = 0x7fffffff;
            w[47] = ext_sum31(w);
            return with_checksum(w);
        };
        auto save_now_after = [&](const std::vector<int64_t>& w, const std::string& tag, std::vector<int64_t>* saved) {
            if (!furn_boot(src, w, tag)) return false;
            const std::vector<int> m = mask_script("30:64,31:0,60:64,61:0,70:4,71:0,80:4,81:0,90:16,91:0", 100);
            const bool ok = fx_ticks(m, 1, 100, tag, nullptr);
            *saved = save_words();
            return ok;
        };
        const std::vector<int64_t> kept = with_words(e4, 40 + (int64_t(1) << 25) + later);
        std::vector<int64_t> after;
        if (family_save_after(src, kept, "later words", &after)) {
            hcheck(ga("fm_warm", 0) == 40 && gi("fm_visited") == 1 && words_str(after, 38, 48) == words_str(kept, 38, 48), "saves: a block with later-wave bits in 43 and words 44..46 re-saves unchanged: got " + words_str(after, 38, 48));
        }
        if (save_now_after(kept, "later words, SAVE NOW", &after))
            hcheck(words_str(after, 38, 48) == words_str(kept, 38, 48) && after[47] == ext_sum31(after), "saves: SAVE NOW writes the same words back: got " + words_str(after, 38, 48));
        const std::vector<int64_t> forged = with_words(e4, 127 + later);
        if (family_save_after(src, forged, "later words, forged warmth", &after)) {
            hcheck(ga("fm_warm", 0) == 100 && after[43] == (forged[43] & ~int64_t(127)) + 100 && after[44] == forged[44] && after[45] == forged[45] && after[46] == forged[46] && after[47] == ext_sum31(after),
                   "saves: warmth 127 re-saves as 100 and every later bit stays: got " + words_str(after, 43, 48));
        }
        const std::vector<int64_t> only_later = with_words(cot, later);
        if (family_save_after(src, only_later, "later words only", &after))
            hcheck(words_str(after, 38, 48) == words_str(only_later, 38, 48), "saves: a block that holds only later-wave words is written back, not dropped: got " + words_str(after, 38, 48));
    }
}


// ------------------------------------------------------------------ three neighbours and courting (HOMEFIRE family, wave F2)
static std::vector<int64_t> with_day(std::vector<int64_t> w, int day) {
    w[1] = (w[1] & ~int64_t(65535)) | day;
    if (w[38] != 0) { w[39] = day; w[47] = ext_sum31(w); }
    return stamped(w);
}
// Word 43 as F2 lays it out: three warmths, the dear one (0 none, 1..3), the visited-today and family-day flags, and the
// dear-one-day flag. The letter-day stamp (bits 27-29) comes from with_family, with_day and at_hour.
static int64_t fam_word(int64_t glim, int64_t taper, int64_t stub, int64_t sweet = 0, bool visited = false, bool famday = false, bool dear = false) {
    return glim + (taper << 7) + (stub << 14) + (sweet << 21) + (visited ? int64_t(1) << 25 : 0) + (famday ? int64_t(1) << 26 : 0) + (dear ? int64_t(1) << 30 : 0);
}
static std::vector<int64_t> drop_kind(std::vector<int64_t> w, int kind) {
    for (int i = 14; i < 38; ++i) if ((w[size_t(i)] & 63) - 1 == kind) w[size_t(i)] = 0;
    return w;
}
static std::vector<int64_t> put_item(std::vector<int64_t> w, int kind, int x, int y) {
    for (int i = 14; i < 38; ++i) if (w[size_t(i)] == 0) { w[size_t(i)] = (kind + 1) + x * 64 + y * 1024; break; }
    return w;
}
static std::vector<int64_t> no_windows(std::vector<int64_t> w) {
    for (int i = 8; i < 14; ++i) w[size_t(i)] = 0;
    return with_checksum(w);
}
// The full 8x8 house (level 6) with two stools at (4,6) and (5,6) in place of its ferns: two seats side by side that leave
// the door column free (stools at (6,3) and (6,4) seal the door pocket in).
static std::vector<int64_t> block_with_seat_pair(const std::vector<int64_t>& blk) { return with_checksum(put_item(put_item(drop_kind(blk, 10), 3, 4, 6), 3, 5, 6)); }
// The full house without a music box, a stargazer or a window.
static std::vector<int64_t> block_bare(const std::vector<int64_t>& blk) { return no_windows(with_checksum(drop_kind(drop_kind(blk, 12), 20))); }

static void cursor_to(Driver& d, int64_t x, int64_t y) {
    for (int i = 0; i < 30 && d.ok; ++i) {
        if (gi("g_cx") < x) d.tap(2); else if (gi("g_cx") > x) d.tap(1);
        else if (gi("g_cy") < y) d.tap(8); else if (gi("g_cy") > y) d.tap(4);
        else break;
    }
}
static int64_t door_cell_now() { return gi("g_n") + 9; }
static void open_door_menu_at(Driver& d) {
    d.idle(30);
    d.tap(64);
    cursor_to(d, gi("g_n") - 2, 0);
    d.tap(16);
}
// INVITE: the door menu, UP to the INVITE row (the last), RIGHT `rights` times, A.
static void invite_neighbour(Driver& d, int rights) {
    open_door_menu_at(d);
    d.tap(4);
    for (int i = 0; i < rights; ++i) d.tap(2);
    d.tap(16);
}
// The visitor sits at rest off the door tile with at least 40 ticks before they wander.
static bool visitor_settled(Driver& d) {
    for (int i = 0; i < 1500 && d.ok; ++i) {
        if (gi("g_panel") == 0 && gi("vis_step") == 0 && gi("vis_cell") == gi("vis_goal") && gi("vis_cell") != door_cell_now() && gi("fm_wait") >= 40 && gi("fm_job") == 0 && gi("vis_job_ticks") == 0 && gi("vis_on") == 1) return true;
        d.idle(1);
    }
    return false;
}
// The cursor on the visitor, A: the panel (menu_obj -2). `rows` DOWN presses select a row.
static bool open_visitor_panel(Driver& d, int rows = 0) {
    const int64_t c = gi("vis_cell");
    cursor_to(d, c % 10 - 1, c / 10 - 1);
    d.tap(16);
    if (gi("g_panel") != 1 || gi("menu_obj") != -2) return false;
    for (int i = 0; i < rows; ++i) d.tap(8);
    return true;
}
// WALK HERE: the cursor on a free tile, A, and wait until Wick stands on it.
static bool walk_wick_to(Driver& d, int64_t x, int64_t y) {
    cursor_to(d, x, y);
    d.tap(16);
    for (int i = 0; i < 900 && d.ok; ++i) {
        if (gi("w_tx") == x && gi("w_ty") == y && gi("w_state") == 0 && gi("w_p") == 0) return true;
        d.idle(1);
    }
    return false;
}
// DESIGN: pick the item up and sell it (START, A on the confirm panel), then back to the room.
static bool sell_item_at(Driver& d, int64_t item) {
    const int64_t n = gi("ob_n");
    d.tap(128);
    cursor_to(d, ga("ob_x", int(item)), ga("ob_y", int(item)));
    d.tap(16);
    d.tap(64);
    d.tap(4);
    d.tap(16);
    const bool sold = d.ok && gi("ob_n") == n - 1;
    d.tap(128);
    return sold;
}
static bool verb_joined(Driver& d, int verb) {
    for (int i = 0; i < 2000 && d.ok; ++i) { if (gi("vis_job_ticks") > 0 && gi("fm_job") == verb) return true; d.idle(1); }
    return false;
}
static bool verb_over(Driver& d) {
    for (int i = 0; i < 2000 && d.ok; ++i) { if (gi("fm_job") == 0 && gi("w_state") != 1) return true; d.idle(1); }
    return false;
}
// The pause panel's LETTER row: START, START, DOWN, A. The frame hash of the open letter, 0 when the letter did not open.
static uint32_t letter_frame(Driver& d) {
    d.idle(30); d.tap(64); d.tap(64); d.tap(8); d.tap(16); d.idle(2);
    hcheck(d.ok && gi("g_panel") == 5, "letters: the letter panel is open (g_panel 5): got " + num(gi("g_panel")));
    return d.ok && gi("g_panel") == 5 ? fnv_fb() : 0;
}
// The neighbour goal that takes slot 2 of the letter on a family day (the cart's goal_of): 16..18, 16..19 with a dear one.
static int64_t family_goal(int64_t day, bool dear) {
    const int64_t h = day * 2654435761LL % 2147483648LL;
    return 16 + (h / (16 * 15 * 14)) % (dear ? 4 : 3);
}
// The goal slot s of an ordinary letter shows on a day from 4 (the 16-goal letter that F1 draws, and F2 in slots 0 and 1).
static int64_t base_goal(int64_t day, int64_t s) {
    const int64_t p = 16;
    const int64_t h = day * 2654435761LL % 2147483648LL;
    const int64_t i0 = h % p;
    if (s == 0) return i0;
    const int64_t r1 = (h / p) % (p - 1);
    const int64_t i1 = r1 >= i0 ? r1 + 1 : r1;
    if (s == 1) return i1;
    int64_t r2 = (h / (p * (p - 1))) % (p - 2);
    if (r2 >= std::min(i0, i1)) ++r2;
    if (r2 >= std::max(i0, i1)) ++r2;
    return r2;
}
// The first day from 4 on which slot `slot` of an ordinary letter is goal g (and slot 2 of a family-day letter is not).
static int day_with_base_goal(int64_t goal, int64_t slot) {
    for (int day = 4; day < 400; ++day) if (base_goal(day, slot) == goal) return day;
    return -1;
}
// The first day from 4 whose family-day letter has neighbour goal g in slot 2.
static int day_with_goal(int64_t goal, bool dear) {
    for (int day = 4; day < 400; ++day) if (family_goal(day, dear) == goal) return day;
    return -1;
}
// The first day from `from` on which a friend may knock (the cart's hash bit), or on which none does.
static int knock_day(int from, bool knocks, int mod3 = -1) {
    for (int day = from; day < from + 400; ++day) {
        const bool bit = ((int64_t(day) * 2654435761LL) >> 7) % 2 != 0;
        if (bit == knocks && (mod3 < 0 || day % 3 == mod3)) return day;
    }
    return -1;
}

// The panel rows by stage and furniture, the verbs, PAIR FLAMES and the courting verbs.
static void family_courting(const std::string& src) {
    const std::vector<int64_t> cot = fixture_words("homefire_v1_day4_cot.txt");
    const std::vector<int64_t> blk = fixture_words("homefire_w4_full.txt");
    const std::vector<int64_t> pair = block_with_seat_pair(blk);
    const std::vector<int64_t> bare = block_bare(blk);

    // (d) The rows of a neighbour's panel: four for a neighbour, PAIR FLAMES as a fifth from CLOSE FRIEND (75) while nobody is the
    // dear one, and for the dear one CHAT, the three courting verbs and SHARE SNACK, whatever the house holds.
    struct Panel { const char* tag; std::vector<int64_t> save; int rights; std::vector<int> rows; };
    const std::vector<Panel> panels = {
        {"TAPER at 10", with_family(at_hour(blk, 10), fam_word(5, 10, 0)), 1, {40, 41, 42, 44}},
        {"TAPER at 74", with_family(at_hour(blk, 10), fam_word(5, 74, 0)), 1, {40, 41, 42, 44}},
        {"TAPER at 75", with_family(at_hour(blk, 10), fam_word(5, 75, 0)), 1, {40, 41, 42, 44, 45}},
        {"STUB at 100", with_family(at_hour(blk, 10), fam_word(5, 5, 100)), 2, {40, 41, 42, 44, 45}},
        {"GLIM at 80 while TAPER is the dear one", with_family(at_hour(blk, 10), fam_word(80, 80, 0, 2)), 0, {40, 41, 42, 44}},
        {"dear one TAPER in the full house (stargazer, music box, no seat pair)", with_family(at_hour(blk, 10), fam_word(5, 80, 0, 2)), 1, {40, 46, 47, 48, 41}},
        {"dear one TAPER with a seat pair", with_family(at_hour(pair, 10), fam_word(5, 80, 0, 2)), 1, {40, 46, 47, 48, 41}},
        {"dear one TAPER, no music box, stargazer or window", with_family(at_hour(bare, 10), fam_word(5, 80, 0, 2)), 1, {40, 46, 47, 48, 41}},
        {"dear one GLIM in the user's room (the window is walled off by the cot, no music box)", with_family(at_hour(cot, 10), fam_word(80, 0, 0, 1)), 0, {40, 46, 47, 48, 41}},
    };
    for (const Panel& p : panels) {
        if (!furn_boot(src, p.save, p.tag)) continue;
        Driver d;
        d.tag = p.tag;
        invite_neighbour(d, p.rights);
        hcheck(d.ok && visitor_settled(d) && open_visitor_panel(d), std::string("courting: ") + p.tag + ": A on the visitor opens the panel");
        std::string got;
        for (int r = 0; r < gi("menu_n"); ++r) got += (r ? " " : "") + num(ga("menu_v", r));
        std::string want;
        for (size_t r = 0; r < p.rows.size(); ++r) want += (r ? " " : "") + std::to_string(p.rows[r]);
        hcheck(d.ok && got == want, std::string("courting: ") + p.tag + ": the rows are " + want + ": got " + got);
    }

    // (e) PLAY A TUNE at the music box (TAPER likes it: 5 + 2), and the lack toast when the house has none.
    {
        if (furn_boot(src, with_family(at_hour(blk, 10), fam_word(5, 10, 0)), "tune")) {
            Driver d;
            d.tag = "tune";
            invite_neighbour(d, 1);
            const int64_t xp0 = gi("g_xp");
            hcheck(visitor_settled(d) && open_visitor_panel(d, 3), "courting: TAPER's panel, row PLAY A TUNE");
            hcheck(d.ok && ga("menu_v", 3) == 44, "courting: row 3 is PLAY A TUNE");
            d.tap(16);
            hcheck(verb_joined(d, 44), "courting: PLAY A TUNE starts once both are at the music box");
            hcheck(d.ok && ga("fm_warm", 1) == 17 && gi("g_xp") == xp0 + 4 && gi("fm_gain") == 7, "courting: PLAY A TUNE: TAPER 10 + 5 + 2 for a liked verb = 17, xp +4: got " + num(ga("fm_warm", 1)) + " " + num(gi("g_xp") - xp0));
            hcheck(d.ok && ga("fm_warm", 0) == 5 && ga("fm_warm", 2) == 0, "courting: the other neighbours' warmth did not move");
        }
        if (furn_boot(src, with_family(at_hour(bare, 10), fam_word(5, 10, 0)), "tune lack")) {
            Driver d;
            d.tag = "tune lack";
            invite_neighbour(d, 1);
            hcheck(visitor_settled(d) && open_visitor_panel(d, 3), "courting: TAPER's panel in a house without a music box");
            d.tap(16);
            d.idle(2);
            hcheck(d.ok && gi("fm_job") == 0 && last_toast() == 62 && ga("ts_val", int(gi("ts_n")) - 1) == 8, "courting: PLAY A TUNE with no music box toasts NEEDS A MUSIC BOX (62, lack 8): got " + num(last_toast()));
        }
    }

    // (f) Likes: each neighbour's liked verb adds 2 (GLIM the lamp, TAPER the tune, STUB the snack); a verb nobody likes adds none.
    {
        struct Like { const char* tag; int64_t word; int rights; int row; int64_t before; int64_t want; int who; };
        const Like likes[] = {
            {"GLIM SIT BY LAMP (liked)", fam_word(10, 0, 0), 0, 2, 10, 17, 0},
            {"TAPER SIT BY LAMP (not liked)", fam_word(5, 10, 0), 1, 2, 10, 15, 1},
            {"STUB SHARE SNACK (liked)", fam_word(5, 5, 10), 2, 1, 10, 17, 2},
            {"GLIM CHAT", fam_word(10, 0, 0), 0, 0, 10, 13, 0},
        };
        for (const Like& l : likes) {
            if (!furn_boot(src, with_family(at_hour(blk, 10), l.word), l.tag)) continue;
            Driver d;
            d.tag = l.tag;
            invite_neighbour(d, l.rights);
            hcheck(visitor_settled(d) && open_visitor_panel(d, l.row), std::string("courting: likes: ") + l.tag + ": the panel");
            d.tap(16);
            hcheck(verb_joined(d, int(ga("menu_v", l.row))) && ga("fm_warm", l.who) == l.want, std::string("courting: likes: ") + l.tag + ": warmth " + num(l.before) + " -> " + num(l.want) + ": got " + num(ga("fm_warm", l.who)));
        }
    }

    // (g) PAIR FLAMES at CLOSE FRIEND: the neighbour becomes the dear one, the others stay friends, nobody else can be asked.
    {
        if (furn_boot(src, with_family(at_hour(blk, 10), fam_word(75, 75, 0)), "pair flames")) {
            Driver d;
            d.tag = "pair flames";
            invite_neighbour(d, 1);
            const int64_t xp0 = gi("g_xp");
            hcheck(visitor_settled(d) && open_visitor_panel(d), "courting: TAPER at 75, the panel");
            d.tap(4);
            hcheck(d.ok && ga("menu_v", int(gi("menu_sel"))) == 45, "courting: UP from the first row reaches PAIR FLAMES (45)");
            d.tap(16);
            hcheck(verb_joined(d, 45), "courting: PAIR FLAMES starts once both are together");
            hcheck(d.ok && gi("fm_sweet") == 2 && last_toast() == 64 && gi("g_xp") == xp0 + 4 && ga("fm_warm", 1) == 75, "courting: TAPER is the dear one (fm_sweet 2), toast 64, xp +4, warmth unchanged: got " + num(gi("fm_sweet")) + " " + num(last_toast()));
            hcheck(d.ok && gi("w_emote") == 9 && gi("fm_heart_until") > gi("g_tick") && gi("fm_heart_until") <= gi("g_tick") + 120, "courting: the dear one heart emote shows beside Wick and TAPER, for at most 120 ticks");
            const std::vector<int64_t> s = save_words();
            hcheck(((s[43] >> 21) & 3) == 2 && s[47] == ext_sum31(s), "courting: the dear one is saved in word 43 bits 21-22");
            hcheck(verb_over(d), "courting: the verb ends");
            d.idle(130);
            hcheck(d.ok && gi("w_emote") != 9 && gi("fm_heart_until") <= gi("g_tick"), "courting: the heart is gone 130 ticks later");
            // the panel now shows the dear one's rows, and a second neighbour cannot be asked
            hcheck(visitor_settled(d) && open_visitor_panel(d), "courting: the panel after PAIR FLAMES");
            std::string rows;
            for (int r = 0; r < gi("menu_n"); ++r) rows += (r ? " " : "") + num(ga("menu_v", r));
            hcheck(d.ok && rows == "40 46 47 48 41", "courting: the dear one's rows are CHAT, COUNT STARS, SWAY, SIT CLOSE and SHARE SNACK: got " + rows);
        }
        // CLOSE FRIEND but the dear one is someone else: no PAIR FLAMES (checked in the panel table above); a dear one arrives with a heart
        if (furn_boot(src, with_family(at_hour(blk, 10), fam_word(5, 80, 0, 2)), "dear one arrives")) {
            Driver d;
            d.tag = "dear one arrives";
            invite_neighbour(d, 1);
            hcheck(d.ok && gi("fm_who") == 1 && gi("w_emote") == 9 && gi("fm_heart_until") > gi("g_tick"), "courting: the dear one's visit starts with the heart emote beside both flames");
            d.idle(125);
            hcheck(d.ok && gi("fm_heart_until") <= gi("g_tick") && gi("w_emote") != 9, "courting: and it is gone 125 ticks later");
        }
        if (furn_boot(src, with_family(at_hour(blk, 10), fam_word(80, 5, 0, 1)), "other arrives")) {
            Driver d;
            d.tag = "other arrives";
            invite_neighbour(d, 1);
            hcheck(d.ok && gi("fm_who") == 1 && gi("fm_heart_until") <= gi("g_tick") && gi("w_emote") != 9, "courting: a friend who is not the dear one arrives with no heart");
        }
    }
}

// SWAY, SIT CLOSE and COUNT STARS, the cap, and the letter goals the neighbours complete.
static void family_verbs_and_letters(const std::string& src, const std::string& f1) {
    const std::vector<int64_t> blk = fixture_words("homefire_w4_full.txt");
    const std::vector<int64_t> pair = block_with_seat_pair(blk);

    // (h) SWAY (liked by TAPER: 6 + 2), then SIT CLOSE on two seats side by side (6, cut to 4 by the cap of 12 a visit).
    if (furn_boot(src, with_family(at_hour(pair, 10), fam_word(5, 80, 0, 2)), "sway")) {
        Driver d;
        d.tag = "sway";
        invite_neighbour(d, 1);
        const int64_t xp0 = gi("g_xp");
        hcheck(visitor_settled(d) && open_visitor_panel(d, 2) && ga("menu_v", 2) == 47, "verbs: the dear one's panel, row SWAY");
        d.tap(16);
        hcheck(verb_joined(d, 47), "verbs: SWAY starts once both are at the music box");
        hcheck(d.ok && ga("fm_warm", 1) == 88 && gi("fm_gain") == 8 && gi("g_xp") == xp0 + 4 && gi("w_emote") == 9 && gi("fm_heart_until") > gi("g_tick"),
               "verbs: SWAY: warmth 80 + 6 + 2 = 88, xp +4, the heart emote: got " + num(ga("fm_warm", 1)) + " " + num(gi("g_xp") - xp0));
        hcheck(verb_over(d), "verbs: SWAY ends");
        hcheck(visitor_settled(d) && open_visitor_panel(d, 3) && ga("menu_v", 3) == 48, "verbs: row SIT CLOSE");
        d.tap(16);
        hcheck(verb_joined(d, 48), "verbs: SIT CLOSE starts once Wick is on a seat and the visitor at the seat beside it");
        const int64_t seat = gi("fm_seat");
        const int64_t kind = ga("ob_k", int(seat));
        int64_t mate = -1;
        for (int64_t j = 0; j < gi("ob_n"); ++j) {
            const int64_t kj = ga("ob_k", int(j));
            if (j != seat && (kj == 3 || kj == 11) && std::abs(ga("ob_x", int(j)) - ga("ob_x", int(seat))) + std::abs(ga("ob_y", int(j)) - ga("ob_y", int(seat))) == 1) mate = j;
        }
        hcheck(d.ok && (kind == 3 || kind == 11) && mate >= 0 && gi("w_seat") == 1 && gi("w_obj") == seat, "verbs: SIT CLOSE: Wick sits on a stool or armchair (item " + num(seat) + ") with another beside it (" + num(mate) + ")");
        hcheck(d.ok && ga("fm_warm", 1) == 92 && gi("fm_gain") == 12, "verbs: SIT CLOSE: the cap of 12 cuts 6 to 4, warmth 92: got " + num(ga("fm_warm", 1)) + " " + num(gi("fm_gain")));
        hcheck(verb_over(d) && gi("w_seat") == 0 && gi("w_obj") == -1, "verbs: SIT CLOSE ends and Wick stands up");
        // COUNT STARS before 19:00 is refused with the stars toast, and starts nothing
        hcheck(visitor_settled(d) && open_visitor_panel(d, 1) && ga("menu_v", 1) == 46, "verbs: row COUNT STARS");
        d.tap(16);
        d.idle(2);
        hcheck(d.ok && last_toast() == 15 && gi("fm_job") == 0, "verbs: COUNT STARS by day toasts STARS COME OUT AT 19:00 (15): got " + num(last_toast()));
    }
    {
        // COUNT STARS at night, GLIM the dear one (likes it: 6 + 2), on a day whose letter asks for it
        const int64_t slot = 2;
        const int day = day_with_goal(19, true);
        hcheck(day > 0, "verbs: a day whose letter has COUNT STARS TOGETHER exists");
        if (day > 0 && furn_boot(src, with_family(at_hour(with_day(pair, day), 17), fam_word(80, 0, 0, 1, false, true, true)), "stars")) {
            Driver d;
            d.tag = "stars";
            invite_neighbour(d, 0);
            hcheck(d.ok && gi("vis_on") == 1 && gi("g_lday") == day && gi("fm_famday") == 1 && gi("fm_dearday") == 1 && ((gi("g_goals") >> slot) & 1) == 0, "verbs: stars: day " + num(day) + ", the goal not done yet");
            for (int i = 0; i < 12 * 60 * 3 && d.ok && gi("g_min") < 1140; ++i) d.idle(1);
            hcheck(d.ok && gi("g_min") >= 1140 && gi("vis_on") == 1, "verbs: stars: 19:00 and the visit goes on (4 hours from FAST FRIEND)");
            hcheck(visitor_settled(d) && open_visitor_panel(d, 1) && ga("menu_v", 1) == 46, "verbs: stars: row COUNT STARS");
            d.tap(16);
            hcheck(verb_joined(d, 46), "verbs: COUNT STARS starts at night at the stargazer");
            hcheck(d.ok && ga("fm_warm", 0) == 88 && gi("w_emote") == 9, "verbs: COUNT STARS: warmth 80 + 6 + 2 = 88, the heart emote: got " + num(ga("fm_warm", 0)));
            hcheck(d.ok && ((gi("g_goals") >> slot) & 1) == 1, "verbs: the letter goal COUNT STARS TOGETHER is done");
            const int64_t at = gi("fm_wick_goal");
            bool near_star = false;
            for (int64_t j = 0; j < gi("ob_n"); ++j) if (ga("ob_k", int(j)) == 20) {
                const int64_t x = at % 10 - 1, y = at / 10 - 1, sx = ga("ob_x", int(j)), sy = ga("ob_y", int(j));
                near_star = std::abs(x - sx) + std::abs(y - sy) == 1;
            }
            hcheck(near_star, "verbs: Wick stands beside the stargazer");
        }
    }
    // COUNT STARS at a window when there is no stargazer: the tile in front of it or beside it along the wall
    if (furn_boot(src, with_family(at_hour(drop_kind(pair, 20), 17), fam_word(80, 0, 0, 1)), "window stars")) {
        Driver d;
        d.tag = "window stars";
        invite_neighbour(d, 0);
        d.idle(12 * 60 * 2 + 30);
        hcheck(d.ok && gi("g_min") >= 1140 && gi("vis_on") == 1 && visitor_settled(d) && open_visitor_panel(d, 1) && ga("menu_v", 1) == 46, "verbs: a window alone offers COUNT STARS");
        d.tap(16);
        hcheck(verb_joined(d, 46) && ga("fm_warm", 0) == 88, "verbs: COUNT STARS at a window: warmth 88");
    }

    // The letter's COUNT STARS TOGETHER line says what is missing in a room whose window is blocked, and the line goes when the cot moves.
    {
        std::vector<int64_t> cot = fixture_words("homefire_v1_day4_cot.txt");
        cot[1] &= ~(int64_t(7) << 21);
        const int day = day_with_goal(19, true);
        const std::vector<int64_t> blocked = with_family(at_hour(with_day(cot, day), 10), fam_word(80, 30, 30, 1, false, true, true));
        const std::vector<int64_t> clear = with_checksum(put_item(drop_kind(blocked, 7), 7, 3, 3));
        auto lack_pixels = [&](const std::vector<int64_t>& w, const char* tag) {
            int64_t n = -1;
            if (!furn_boot(src, w, tag)) return n;
            Driver d;
            d.tag = tag;
            letter_frame(d);
            n = 0;
            const uint8_t* p = ec_framebuffer();
            for (int i = 0; i < ec_width() * ec_height(); ++i) n += p[i] == 4 ? 1 : 0;
            return n;
        };
        const int64_t with_lack = lack_pixels(blocked, "letter, window blocked"), without = lack_pixels(clear, "letter, window clear");
        hcheck(day > 0 && with_lack > without && without >= 0, "letters: COUNT STARS TOGETHER shows a lack line while the cot hides the window, and none once it is moved: " + num(with_lack) + " against " + num(without));
    }

    // SIT CLOSE is ordered from anywhere in the house: the visitor's tile beside the second seat is the one the join expects, wherever
    // Wick started. Two stools in the middle of the open room, Wick walked to a far corner first.
    {
        const std::vector<int64_t> open_pair = with_checksum(put_item(put_item(drop_kind(drop_kind(blk, 10), 13), 3, 3, 3), 3, 4, 3));
        int refused = 0, tried = 0;
        const int64_t starts[][2] = {{0, 4}, {7, 7}, {6, 1}, {4, 6}};
        for (const auto& st : starts) {
            if (!furn_boot(src, with_family(at_hour(open_pair, 10), fam_word(5, 80, 0, 2)), "sit close start")) continue;
            Driver d;
            d.tag = "sit close start";
            invite_neighbour(d, 1);
            const bool placed = visitor_settled(d) && walk_wick_to(d, st[0], st[1]);
            if (!placed) continue;
            ++tried;
            const int64_t before = ga("fm_warm", 1);
            const bool opened = visitor_settled(d) && open_visitor_panel(d, 3) && ga("menu_v", 3) == 48;
            if (opened) d.tap(16);
            const bool joined = opened && verb_joined(d, 48) && ga("fm_warm", 1) == before + 6;
            refused += joined ? 0 : 1;
        }
        hcheck(tried == 4 && refused == 0, "verbs: SIT CLOSE joins from every start tile: " + num(refused) + " refused of " + num(tried));
    }
    // Three stools in a row: the visitor's stool is sold while Wick walks to a seat, and the visitor goes beside a stool that is still there.
    if (furn_boot(src, with_family(at_hour(with_checksum(put_item(put_item(put_item(drop_kind(drop_kind(blk, 10), 13), 3, 2, 3), 3, 3, 3), 3, 4, 3)), 10), fam_word(5, 80, 0, 2)), "three stools")) {
        Driver d;
        d.tag = "three stools";
        invite_neighbour(d, 1);
        hcheck(visitor_settled(d) && walk_wick_to(d, 3, 1) && visitor_settled(d) && open_visitor_panel(d, 3) && ga("menu_v", 3) == 48, "verbs: three stools: the SIT CLOSE row");
        d.tap(16);
        d.idle(2);
        const int64_t seat = gi("fm_seat"), mark = gi("vis_job_cell");
        int64_t beside = -1;
        for (int64_t j = 0; j < gi("ob_n"); ++j) {
            if (j == seat || ga("ob_k", int(j)) != 3) continue;
            const int64_t x = mark % 10 - 1, y = mark / 10 - 1;
            if (std::abs(ga("ob_x", int(j)) - x) + std::abs(ga("ob_y", int(j)) - y) == 1) beside = j;
        }
        hcheck(d.ok && gi("fm_job") == 48 && beside >= 0, "verbs: three stools: SIT CLOSE ordered, the visitor's tile is beside a second stool");
        hcheck(d.ok && beside >= 0 && sell_item_at(d, beside), "verbs: three stools: that stool is sold");
        hcheck(verb_joined(d, 48), "verbs: three stools: SIT CLOSE still joins once the visitor has moved to a stool that is left");
        const int64_t v = gi("vis_cell");
        bool beside_left = false;
        for (int64_t j = 0; j < gi("ob_n"); ++j) {
            if (j == gi("fm_seat") || ga("ob_k", int(j)) != 3) continue;
            beside_left = beside_left || std::abs(ga("ob_x", int(j)) - (v % 10 - 1)) + std::abs(ga("ob_y", int(j)) - (v / 10 - 1)) == 1;
        }
        hcheck(d.ok && beside_left, "verbs: three stools: the visitor sits beside a stool that is still there");
    }

    // The letter goals that share their words with a solo verb: PLAY A TUNE (11) from PLAY A TUNE and SWAY with a neighbour, EAT A SNACK (1)
    // from SHARE SNACK.
    {
        struct Goal { const char* tag; int goal; int64_t word; int rights; int row; int verb; const std::vector<int64_t>* house; };
        const Goal goals[] = {
            {"PLAY A TUNE with TAPER", 11, fam_word(5, 10, 0), 1, 3, 44, &blk},
            {"SWAY with the dear one", 11, fam_word(5, 80, 0, 2), 1, 2, 47, &blk},
            {"SHARE SNACK with GLIM", 1, fam_word(10, 0, 0), 0, 1, 41, &blk},
        };
        for (const Goal& g : goals) {
            const int day = day_with_base_goal(g.goal, 0);
            hcheck(day > 0, std::string("letters: a day whose letter has goal ") + std::to_string(g.goal) + " in slot 0 exists");
            if (day <= 0 || !furn_boot(src, with_family(at_hour(with_day(*g.house, day), 10), g.word), g.tag)) continue;
            Driver d;
            d.tag = g.tag;
            invite_neighbour(d, g.rights);
            hcheck(d.ok && (gi("g_goals") & 1) == 0, std::string("letters: ") + g.tag + ": the goal is not done yet");
            hcheck(visitor_settled(d) && open_visitor_panel(d, g.row) && ga("menu_v", g.row) == g.verb, std::string("letters: ") + g.tag + ": the row");
            d.tap(16);
            hcheck(verb_joined(d, g.verb) && (gi("g_goals") & 1) == 1, std::string("letters: ") + g.tag + ": the letter goal is done when the verb starts");
        }
    }
    // The heart bubble of a dear one lasts 120 ticks even while the visitor's panel is open.
    if (furn_boot(src, with_family(at_hour(blk, 10), fam_word(5, 80, 0, 2)), "heart with the panel open")) {
        Driver d;
        d.tag = "heart with the panel open";
        invite_neighbour(d, 1);
        hcheck(d.ok && gi("fm_who") == 1 && gi("fm_heart_until") > gi("g_tick"), "verbs: the dear one arrives with the heart");
        const int64_t arrived = gi("g_tick");
        hcheck(visitor_settled(d) && open_visitor_panel(d), "verbs: the panel opens on the dear one");
        d.idle(int(arrived + 125 - gi("g_tick")));
        hcheck(d.ok && gi("g_panel") == 1 && gi("fm_heart_until") <= gi("g_tick"), "verbs: with the panel open the heart is still over 120 ticks after the arrival");
    }
    // A seat sold while Wick walks to it: SIT CLOSE does not start on another item and pays nothing.
    if (furn_boot(src, with_family(at_hour(pair, 10), fam_word(5, 80, 0, 2)), "seat sold")) {
        Driver d;
        d.tag = "seat sold";
        invite_neighbour(d, 1);
        hcheck(visitor_settled(d) && open_visitor_panel(d, 3) && ga("menu_v", 3) == 48, "verbs: row SIT CLOSE");
        d.tap(16);
        d.idle(2);
        const int64_t seat = gi("fm_seat");
        const int64_t n0 = gi("ob_n");
        const int64_t warm0 = ga("fm_warm", 1);
        hcheck(d.ok && gi("fm_job") == 48 && gi("w_state") == 1, "verbs: Wick is walking to the pair of seats");
        d.tap(128);
        cursor_to(d, ga("ob_x", int(seat)), ga("ob_y", int(seat)));
        d.tap(16);
        d.tap(64);
        d.tap(4);
        d.tap(16);
        hcheck(d.ok && gi("ob_n") == n0 - 1, "verbs: the seat is sold: " + num(gi("ob_n")) + " items of " + num(n0));
        d.tap(128);
        d.idle(400);
        hcheck(d.ok && gi("fm_job") == 0 && ga("fm_warm", 1) == warm0 && gi("w_seat") == 0, "verbs: SIT CLOSE with a seat sold starts nothing and pays nothing: warmth " + num(ga("fm_warm", 1)) + " of " + num(warm0));
    }
    // A knock answers the letter's neighbour goal: the door is opened and the goal is done, with no invite needed.
    {
        int knocking = -1;
        for (int cand = 4; cand < 400 && knocking < 0; ++cand) if (family_goal(cand, false) == 16 && knock_day(cand, true) == cand) knocking = cand;
        hcheck(knocking > 0, "letters: a knock day whose letter asks for a neighbour exists: day " + std::to_string(knocking));
        if (knocking > 0 && furn_boot(src, with_family(at_hour(with_day(blk, knocking), 10), fam_word(30, 0, 0, 0, false, true)), "knock answers the goal")) {
            Driver d;
            d.tag = "knock answers the goal";
            d.idle(30); d.tap(64);
            hcheck(d.ok && ((gi("g_goals") >> 2) & 1) == 0, "letters: the neighbour goal is open at 10:00");
            for (int i = 0; i < 20000 && d.ok && gi("g_min") < 1050; ++i) d.idle(1);
            hcheck(d.ok && gi("g_min") >= 1050 && ((gi("g_goals") >> 2) & 1) == 1, "letters: the knock at the door counts for HAVE A NEIGHBOUR OVER by 17:30");
        }
    }
    // A knock day from 08:00: the dear one knocks after 16:00, and COUNT STARS TOGETHER is reachable at 19:00.
    {
        int knocking = -1;
        for (int cand = 4; cand < 400 && knocking < 0; ++cand) if (family_goal(cand, true) == 19 && knock_day(cand, true) == cand) knocking = cand;
        hcheck(knocking > 0, "verbs: a knock day with COUNT STARS TOGETHER exists: day " + std::to_string(knocking));
        if (knocking > 0 && furn_boot(src, with_family(at_hour(with_day(pair, knocking), 8), fam_word(80, 0, 0, 1, false, true, true)), "knock to stars")) {
            Driver d;
            d.tag = "knock to stars";
            d.idle(30); d.tap(64);
            int64_t knocked_at = -1;
            for (int i = 0; i < 20000 && d.ok && knocked_at < 0 && gi("g_min") < 1140; ++i) { d.idle(1); if (gi("vis_on") == 1) knocked_at = gi("g_min"); }
            hcheck(d.ok && knocked_at >= 960 && knocked_at < 1020 && gi("fm_who") == 0, "verbs: the dear one knocks between 16:00 and 17:00: " + num(knocked_at));
            for (int i = 0; i < 12 * 60 * 3 && d.ok && gi("g_min") < 1140; ++i) d.idle(1);
            hcheck(d.ok && gi("g_min") >= 1140 && gi("vis_on") == 1, "verbs: the knock-visit is still on at 19:00");
            hcheck(visitor_settled(d) && open_visitor_panel(d, 1) && ga("menu_v", 1) == 46, "verbs: row COUNT STARS");
            d.tap(16);
            hcheck(verb_joined(d, 46) && ((gi("g_goals") >> 2) & 1) == 1, "verbs: COUNT STARS TOGETHER is done in the visit the knock began");
        }
    }

    // (i) The letter goals: INVITE A NEIGHBOUR (16), CHAT WITH A NEIGHBOUR (17), SNACK WITH A NEIGHBOUR (18), each on a day whose
    // letter has it, in a home that began the day with a family; the same days in a home without the flag have the 16-goal letters.
    {
        const int goals[3] = {16, 17, 18};
        for (int g : goals) {
            const int64_t slot = 2;
            const int day = day_with_goal(g, false);
            hcheck(day > 0, "letters: a day whose letter has goal " + std::to_string(g) + " exists: day " + std::to_string(day));
            if (day <= 0) continue;
            for (int fam = 1; fam >= 0; --fam) {
                if (!furn_boot(src, with_family(at_hour(with_day(blk, day), 10), fam_word(5, 0, 0, 0, false, fam != 0)), "letters")) continue;
                Driver d;
                d.tag = "letters";
                invite_neighbour(d, 0);
                bool done = ((gi("g_goals") >> slot) & 1) != 0;
                if (g == 16) {
                    hcheck(d.ok && done == (fam != 0), "letters: goal 16 on day " + num(day) + (fam ? " with the family flag: done by the invite" : " without it: not in the pool, not done"));
                    continue;
                }
                hcheck(d.ok && !done, "letters: goal " + std::to_string(g) + ": not done by the invite alone");
                hcheck(visitor_settled(d) && open_visitor_panel(d, g == 17 ? 0 : 1), "letters: the panel");
                d.tap(16);
                hcheck(verb_joined(d, g == 17 ? 40 : 41), "letters: the verb starts");
                done = ((gi("g_goals") >> slot) & 1) != 0;
                hcheck(d.ok && done == (fam != 0), "letters: goal " + std::to_string(g) + " on day " + num(day) + (fam ? " with the family flag: done" : " without it: not done"));
            }
        }
        // the goal counts even when the visit's warmth is spent
        const int64_t slot = 2;
        const int day = day_with_goal(17, false);
        if (day > 0 && furn_boot(src, with_family(at_hour(with_day(blk, day), 10), fam_word(5, 0, 0, 0, false, true)), "letters at the cap")) {
            Driver d;
            d.tag = "letters at the cap";
            invite_neighbour(d, 0);
            hcheck(visitor_settled(d) && open_visitor_panel(d, 1), "letters: SHARE SNACK first");
            d.tap(16);
            hcheck(verb_joined(d, 41) && verb_over(d), "letters: SHARE SNACK ends");
            hcheck(visitor_settled(d) && open_visitor_panel(d, 2), "letters: SIT BY LAMP");
            d.tap(16);
            hcheck(verb_joined(d, 42) && gi("fm_gain") == 12 && ga("fm_warm", 0) == 17, "letters: SHARE SNACK 5 and SIT BY LAMP 5 + 2 use up the allowance of 12: got " + num(gi("fm_gain")));
            hcheck(verb_over(d) && visitor_settled(d) && open_visitor_panel(d, 0), "letters: CHAT at the cap");
            d.tap(16);
            hcheck(verb_joined(d, 40) && last_toast() != 60 && ((gi("g_goals") >> slot) & 1) == 1, "letters: CHAT with no warmth left still completes the goal");
        }
        // the letter is chosen at 07:00 by whether the home has a family: GLIM at 30 and the flag clear at 06:00, set at 07:00 with
        // the letter day's stamp, kept by a reload; with a dear one the dear-one-day flag is set too
        for (int dear = 0; dear < 2; ++dear) {
            std::vector<int64_t> early = at_hour(with_family(blk, dear ? fam_word(80, 0, 0, 1) : fam_word(30, 0, 0)), 6);
            if (!furn_boot(src, early, "07:00")) continue;
            Driver d;
            d.tag = "07:00";
            d.idle(30); d.tap(64);
            hcheck(d.ok && gi("fm_famday") == 0 && gi("fm_dearday") == 0, "letters: the family flag is clear before 07:00");
            for (int i = 0; i < 12 * 60 * 2 && d.ok && gi("g_min") < 421; ++i) d.idle(1);
            hcheck(d.ok && gi("fm_famday") == 1 && gi("fm_dearday") == dear && gi("g_lday") == gi("g_day"), "letters: at 07:00 a home with warmth starts the day with the family flag (dear one " + num(dear) + "): got " + num(gi("fm_famday")) + " " + num(gi("fm_dearday")));
            d.idle(40);
            const std::vector<int64_t> sv = save_words();
            hcheck(((sv[43] >> 26) & 1) == 1 && ((sv[43] >> 27) & 7) == (gi("g_day") & 7) && ((sv[43] >> 30) & 1) == dear && sv[47] == ext_sum31(sv),
                   "letters: the flag is saved in word 43 bit 26 with the letter day's stamp in 27-29 and the dear-one flag in bit 30");
            if (furn_boot(src, sv, "07:00 reload")) hcheck(gi("fm_famday") == 1 && gi("fm_dearday") == dear, "letters: a reload keeps both flags");
        }
        if (furn_boot(src, with_checksum(at_hour(blk, 6)), "07:00 none")) {
            Driver d;
            d.tag = "07:00 none";
            d.idle(30); d.tap(64);
            for (int i = 0; i < 12 * 60 * 2 && d.ok && gi("g_min") < 421; ++i) d.idle(1);
            hcheck(d.ok && gi("fm_famday") == 0, "letters: a home with no warmth keeps the 16-goal letter at 07:00");
        }
        // a home with no family flag shows the same letter as the released F1 cart; with the flag the same day's letter has a
        // neighbour goal in slot 2 and differs
        const int day16 = day_with_goal(16, false);
        uint32_t f1_hash = 0, f2_plain = 0, f2_flag = 0;
        for (int variant = 0; variant < 3; ++variant) {
            const std::string& cart = variant == 0 ? f1 : src;
            if (!furn_boot(cart, with_family(at_hour(with_day(blk, day16), 10), fam_word(5, 0, 0, 0, false, variant == 2)), "letter frame")) continue;
            Driver d;
            d.tag = "letter frame";
            const uint32_t h = letter_frame(d);
            (variant == 0 ? f1_hash : (variant == 1 ? f2_plain : f2_flag)) = h;
        }
        hcheck(f1_hash != 0 && f1_hash == f2_plain, "letters: with no family flag the letter on day " + num(day16) + " is the released F1 cart's: " + hx(f1_hash) + " " + hx(f2_plain));
        hcheck(f2_flag != 0 && f2_flag != f2_plain, "letters: with the family flag the same day's letter differs (slot 2 is INVITE A NEIGHBOUR): " + hx(f2_flag));
    }
}

static void sec_family_neighbours(const std::string& src, const std::string& f1) {
    section(45, "HOMEFIRE family F2: neighbours, knocks, visits, courting");
    const std::vector<int64_t> cot = fixture_words("homefire_v1_day4_cot.txt");
    const std::vector<int64_t> blk = fixture_words("homefire_w4_full.txt");
    if (cot.size() != 64 || blk.size() != 64) { hcheck(false, "neighbours: a fixture is missing"); return; }

    // (a) The INVITE row cycles the neighbours met so far, then the next one not met yet.
    {
        struct Case { const char* tag; int64_t word; int start; int step; int want; };
        const Case cases[] = {
            {"nobody met: RIGHT stays on GLIM", 0, 0, 2, 0},
            {"nobody met: LEFT stays on GLIM", 0, 0, 1, 0},
            {"GLIM met: RIGHT reaches TAPER (the next unmet)", fam_word(5, 0, 0), 0, 2, 1},
            {"GLIM met: LEFT reaches TAPER", fam_word(5, 0, 0), 0, 1, 1},
            {"GLIM met, at TAPER: RIGHT wraps to GLIM (STUB is not offered yet)", fam_word(5, 0, 0), 1, 2, 0},
            {"GLIM and TAPER met, at TAPER: RIGHT reaches STUB", fam_word(5, 5, 0), 1, 2, 2},
            {"GLIM and TAPER met, at STUB: RIGHT wraps to GLIM", fam_word(5, 5, 0), 2, 2, 0},
            {"GLIM and TAPER met, at GLIM: LEFT reaches STUB", fam_word(5, 5, 0), 0, 1, 2},
            {"all met, at GLIM: LEFT reaches STUB", fam_word(5, 5, 5), 0, 1, 2},
        };
        for (const Case& c : cases) {
            if (!furn_boot(src, c.word ? with_family(cot, c.word) : cot, c.tag)) continue;
            Driver d;
            d.tag = c.tag;
            open_door_menu_at(d);
            d.tap(4);
            for (int i = 0; i < c.start; ++i) d.tap(2);
            const int before = int(gi("fm_pick"));
            d.tap(c.step);
            hcheck(d.ok && before == c.start && gi("fm_pick") == c.want && gi("vis_on") == 0 && ga("menu_v", int(gi("menu_n")) - 1) == 43, std::string("neighbours: ") + c.tag + ": got " + num(gi("fm_pick")));
        }
        if (furn_boot(src, with_family(cot, fam_word(5, 0, 0)), "row label")) {
            Driver d;
            d.tag = "row label";
            open_door_menu_at(d);
            d.tap(4);
            hcheck(d.ok && fnv_fb() != 0, "neighbours: the INVITE row with GLIM met shows the arrows");
            const uint32_t glim = fnv_fb();
            d.tap(2);
            hcheck(d.ok && gi("fm_pick") == 1 && fnv_fb() != glim, "neighbours: RIGHT changes the row to INVITE TAPER");
        }
    }

    // (b) A visit by TAPER: a 3 hour visit for a neighbour, 4 hours from FAST FRIEND (50), STUB likewise.
    {
        struct Case { const char* tag; int64_t word; int rights; int who; int minutes; };
        const Case cases[] = {
            {"TAPER at 49", fam_word(5, 49, 0), 1, 1, 180},
            {"TAPER at 50", fam_word(5, 50, 0), 1, 1, 240},
            {"STUB at 80", fam_word(5, 5, 80), 2, 2, 240},
            {"GLIM at 50", fam_word(50, 0, 0), 0, 0, 240},
        };
        for (const Case& c : cases) {
            if (!furn_boot(src, with_family(cot, c.word), c.tag)) continue;
            Driver d;
            d.tag = c.tag;
            invite_neighbour(d, c.rights);
            const int64_t m0 = gi("g_min");
            hcheck(d.ok && gi("vis_on") == 1 && gi("fm_who") == c.who && last_toast() == 58 && gi("fm_left") == c.minutes && ga("fm_warm", c.who) > 0,
                   std::string("neighbours: ") + c.tag + ": the invite brings neighbour " + num(c.who) + " for " + num(c.minutes) + " minutes: got who " + num(gi("fm_who")) + " left " + num(gi("fm_left")));
            int64_t left_at = -1;
            for (int i = 0; i < 60000 && d.ok && left_at < 0; ++i) { d.idle(1); if (gi("vis_on") == 2) left_at = gi("g_min"); }
            hcheck(d.ok && left_at == m0 + c.minutes, std::string("neighbours: ") + c.tag + ": they start for the door at minute " + num(m0 + c.minutes) + ": got " + num(left_at));
        }
    }

    // (c) Knocks: on about half the days (a hash bit of the day), a friend (25 or more) knocks in the hour from 16:00, the dear one
    // first, only in a home that began the day with a family.
    {
        struct Case { const char* tag; std::vector<int64_t> save; bool knock; int who; };
        auto at15 = [&](int64_t word, int day) { return with_day(at_hour(with_family(cot, word), 15), day); };
        const int knocks0 = knock_day(4, true, 0), knocks1 = knock_day(4, true, 1), knocks2 = knock_day(4, true, 2), quiet = knock_day(4, false);
        std::vector<int64_t> sulk = at15(fam_word(30, 30, 0, 0, false, true), knocks1);
        sulk[5] &= ~(int64_t(1023) << 20);
        sulk = with_checksum(sulk);
        const Case cases[] = {
            {"two friends: the first from day % 3", at15(fam_word(30, 30, 0, 0, false, true), knocks1), true, 1},
            {"day % 3 picks STUB", at15(fam_word(30, 0, 30, 0, false, true), knocks2), true, 2},
            {"the dear one first, whatever the day", at15(fam_word(30, 80, 0, 2, false, true), knocks0), true, 1},
            {"a day with no knock", at15(fam_word(30, 30, 0, 0, false, true), quiet), false, 0},
            {"no family flag (a home that began the day without one)", at15(fam_word(30, 30, 0), knocks1), false, 0},
            {"warmth 24 is not a friend", at15(fam_word(24, 24, 24, 0, false, true), knocks1), false, 0},
            {"already visited today", at15(fam_word(30, 30, 0, 0, true, true), knocks1), false, 0},
            {"Wick is sulking", sulk, false, 0},
        };
        for (const Case& c : cases) {
            if (!furn_boot(src, c.save, c.tag)) continue;
            Driver d;
            d.tag = c.tag;
            d.idle(30); d.tap(64);
            const int64_t day = gi("g_day");
            const int64_t minute = 960 + day * 37 % 60;
            int64_t knocked_at = -1;
            for (int i = 0; i < 20000 && d.ok && knocked_at < 0 && gi("g_day") == day && gi("g_min") < 1200; ++i) { d.idle(1); if (gi("vis_on") == 1) knocked_at = gi("g_min"); }
            if (c.knock) {
                hcheck(d.ok && knocked_at == minute && gi("fm_who") == c.who && last_toast() == 65 && gi("fm_visited") == 1 && gi("fm_left") >= 180,
                       std::string("neighbours: knock: ") + c.tag + ": at minute " + num(minute) + " neighbour " + num(c.who) + ": got " + num(knocked_at) + " " + num(gi("fm_who")) + " toast " + num(last_toast()));
                const std::vector<int64_t> sv = save_words();
                hcheck(((sv[43] >> 25) & 3) == 3 && sv[47] == ext_sum31(sv), "neighbours: knock: the visited bit and the family-day bit are saved");
            } else {
                hcheck(d.ok && knocked_at < 0, std::string("neighbours: knock: ") + c.tag + ": nobody knocks before 20:00 (got " + num(knocked_at) + ")");
            }
        }
        // once a day: after the knock-visit ends nobody else knocks until midnight
        if (furn_boot(src, at15(fam_word(30, 30, 30, 0, false, true), knocks1), "knock once")) {
            Driver d;
            d.tag = "knock once";
            d.idle(30); d.tap(64);
            const int64_t day = gi("g_day");
            int arrivals = 0;
            int64_t prev = 0;
            for (int i = 0; i < 20000 && d.ok && gi("g_day") == day && gi("g_min") < 1200; ++i) { d.idle(1); if (gi("vis_on") == 1 && prev != 1) ++arrivals; prev = gi("vis_on"); }
            hcheck(d.ok && arrivals == 1, "neighbours: knock: one knock between 15:00 and 20:00: " + num(arrivals));
        }
        // a knock is only the neighbour at the door: the first INVITE never needs one
        if (furn_boot(src, at_hour(with_family(cot, fam_word(0, 0, 0, 0, false, true)), 12), "no knock without a friend")) {
            Driver d;
            d.tag = "no knock without a friend";
            d.idle(30); d.tap(64);
            d.idle(12 * 60 * 5);
            hcheck(d.ok && gi("vis_on") == 0, "neighbours: knock: no neighbour has been met, so none knocks");
        }
        // the INVITE row is free through the morning of a knock day: the knock comes after 16:00
        if (furn_boot(src, with_day(at_hour(with_family(cot, fam_word(30, 0, 0, 0, false, true)), 9), knocks1), "invite before the knock")) {
            Driver d;
            d.tag = "invite before the knock";
            d.idle(30); d.tap(64);
            for (int i = 0; i < 12 * 60 * 5 && d.ok; ++i) d.idle(1);
            hcheck(d.ok && gi("vis_on") == 0 && gi("g_min") >= 14 * 60, "neighbours: knock: nobody knocks before 16:00 (14:00 and nobody is here)");
        }
    }    family_courting(src);
    family_verbs_and_letters(src, f1);
}

static void sec_family_saves_f2(const std::string& src, const std::string& f1) {
    section(46, "HOMEFIRE family F2: the save rules");
    const std::string wave4 = fixture("homefire_wave4.ember");
    const std::vector<int64_t> cot = fixture_words("homefire_v1_day4_cot.txt");
    const std::vector<int64_t> e4 = fixture_words("homefire_ext_day4.txt");
    if (f1.empty() || wave4.empty() || cot.size() != 64 || e4.size() != 64) { hcheck(false, "saves F2: a fixture is missing"); return; }
    const int64_t later = int64_t(3) << 23;

    // (a) Every committed save fixture loads whole: the F2 cart re-saves slots 0..47 as the released F1 cart does, with no family words.
    {
        int same = 0, total = 0;
        for (const char* nm : kFamilyFixtures) {
            const std::vector<int64_t> w = fixture_words(nm);
            std::vector<int64_t> a, b;
            const bool ok = w.size() == 64 && family_save_after(f1, w, std::string("f1 ") + nm, &a) && family_save_after(src, w, std::string("f2 ") + nm, &b);
            const bool eq = ok && std::equal(a.begin(), a.begin() + 48, b.begin()) && b[43] == 0 && b[44] == 0 && b[45] == 0 && b[46] == 0 && ga("fm_warm", 0) == 0 && ga("fm_warm", 1) == 0 && ga("fm_warm", 2) == 0 && gi("fm_sweet") == 0;
            hcheck(eq, std::string("saves F2: fixture ") + nm + ": the F2 cart re-saves slots 0..47 as the F1 cart does, 43..46 stay 0");
            ++total;
            same += eq ? 1 : 0;
        }
        hcheck(same == total && total == 16, "saves F2: all 16 fixtures are identical (" + std::to_string(same) + " of " + std::to_string(total) + ")");
    }

    // (b) The layout: three warmths, the dear one, the visited bit, the family-day flag with its letter-day stamp and the dear-one flag;
    // each reads back and re-saves as it was. The stamp is added by with_family; `raw` cases keep the word as written.
    {
        struct Case { const char* tag; int64_t word; int64_t want; int64_t w0, w1, w2, sweet, famday; int64_t dear = 0; bool raw = false; };
        const int64_t v = int64_t(1) << 25, f = int64_t(1) << 26;
        const int64_t stale = ((letter_day_of(cot) + 1) & 7) << 27;
        const Case cases[] = {
            {"three warmths", fam_word(10, 20, 30), fam_word(10, 20, 30), 10, 20, 30, 0, 0},
            {"a dear one at 75", fam_word(5, 75, 0, 2), fam_word(5, 75, 0, 2), 5, 75, 0, 2, 0},
            {"STUB the dear one at 100, both flags", fam_word(1, 2, 100, 3) + v + f, fam_word(1, 2, 100, 3) + v + f, 1, 2, 100, 3, 1},
            {"a dear one below 75 is dropped", fam_word(5, 74, 0, 2), fam_word(5, 74, 0), 5, 74, 0, 0, 0},
            {"a dear one with no warmth is dropped", fam_word(40, 0, 0, 3), fam_word(40, 0, 0), 40, 0, 0, 0, 0},
            {"each warmth 127 clamps to 100", fam_word(127, 127, 127), fam_word(100, 100, 100), 100, 100, 100, 0, 0},
            {"the family flag with no warmth is dropped", fam_word(0, 0, 0, 0, false, true, true), 0, 0, 0, 0, 0, 0},
            {"the family flag with warmth is kept", fam_word(0, 30, 0, 0, false, true), fam_word(0, 30, 0, 0, false, true), 0, 30, 0, 0, 1},
            {"the dear-one flag is kept beside the family flag", fam_word(0, 80, 0, 2, false, true, true), fam_word(0, 80, 0, 2, false, true, true), 0, 80, 0, 2, 1, 1},
            {"a dear-one flag with no dear one is dropped", fam_word(30, 30, 30, 0, false, true, true), fam_word(30, 30, 30, 0, false, true), 30, 30, 30, 0, 1, 0},
            {"a dear-one flag with a dear one below 75 is dropped", fam_word(5, 74, 0, 2, false, true, true), fam_word(5, 74, 0, 0, false, true), 5, 74, 0, 0, 1, 0},
            {"a dear-one flag with no family flag is dropped", fam_word(0, 30, 0, 0, false, false, true), fam_word(0, 30, 0), 0, 30, 0, 0, 0},
            {"a family flag stamped for another letter day is dropped", fam_word(0, 30, 0, 0, false, true, true) + stale, fam_word(0, 30, 0), 0, 30, 0, 0, 0, 0, true},
            {"stamp bits with no family flag are dropped", fam_word(0, 30, 0) + (int64_t(5) << 27), fam_word(0, 30, 0), 0, 30, 0, 0, 0, 0, true},
        };
        for (const Case& c : cases) {
            std::vector<int64_t> after;
            const std::vector<int64_t> w = with_family(cot, c.word, !c.raw);
            if (!family_save_after(src, w, c.tag, &after)) continue;
            hcheck(ga("fm_warm", 0) == c.w0 && ga("fm_warm", 1) == c.w1 && ga("fm_warm", 2) == c.w2 && gi("fm_sweet") == c.sweet && gi("fm_famday") == c.famday && gi("fm_dearday") == c.dear,
                   std::string("saves F2: ") + c.tag + ": reads " + num(c.w0) + " " + num(c.w1) + " " + num(c.w2) + " sweet " + num(c.sweet) + " flag " + num(c.famday) + " dear " + num(c.dear) + ": got " + num(ga("fm_warm", 0)) + " " + num(ga("fm_warm", 1)) + " " + num(ga("fm_warm", 2)) + " " + num(gi("fm_sweet")) + " " + num(gi("fm_famday")) + " " + num(gi("fm_dearday")));
            const int64_t want43 = with_family(cot, c.want)[43];
            if (c.want != 0) hcheck(after[43] == want43 && after[47] == ext_sum31(after), std::string("saves F2: ") + c.tag + ": re-saves word 43 = " + num(want43) + ": got " + num(after[43]));
            else hcheck(after[38] == 0 && after[43] == 0 && after[47] == 0, std::string("saves F2: ") + c.tag + ": nothing to write, slots 38..47 stay 0");
        }
        // the visited bit still counts only on the block's own day
        std::vector<int64_t> w = with_family(cot, fam_word(5, 0, 0, 0, true));
        w[39] = 3; w[47] = ext_sum31(w); w = with_checksum(w);
        if (furn_boot(src, w, "bit from an earlier day")) hcheck(gi("fm_visited") == 0 && ga("fm_warm", 0) == 5, "saves F2: a visited bit from an earlier day is not read");
    }

    // (c) Bits of a later wave (23, 24, 27..30) and words 44..46 survive a DESIGN save and SAVE NOW; forged warmth clamps beside them.
    {
        auto with_words = [&](std::vector<int64_t> w, int64_t w43) {
            w = with_family(w, w43);
            w[44] = 123456789; w[45] = 7; w[46] = 0x7fffffff;
            w[47] = ext_sum31(w);
            return with_checksum(w);
        };
        std::vector<int64_t> after;
        const std::vector<int64_t> good = with_words(e4, fam_word(40, 80, 60, 2, true, true) + later);
        if (family_save_after(src, good, "later words kept", &after))
            hcheck(gi("fm_sweet") == 2 && words_str(after, 38, 48) == words_str(good, 38, 48), "saves F2: later-wave bits in word 43 and words 44..46 re-save unchanged: got " + words_str(after, 38, 48));
        const std::vector<int> m = mask_script("30:64,31:0,60:64,61:0,70:4,71:0,80:4,81:0,90:16,91:0", 100);
        if (furn_boot(src, good, "later words, SAVE NOW")) {
            const bool ok = fx_ticks(m, 1, 100, "later words, SAVE NOW", nullptr);
            const std::vector<int64_t> now = save_words();
            hcheck(ok && words_str(now, 38, 48) == words_str(good, 38, 48), "saves F2: SAVE NOW writes the same words back: got " + words_str(now, 38, 48));
        }
        const std::vector<int64_t> forged = with_words(e4, fam_word(127, 127, 127, 3, false, true) + later);
        if (family_save_after(src, forged, "later words, forged", &after))
            hcheck(ga("fm_warm", 2) == 100 && after[43] == with_family(e4, fam_word(100, 100, 100, 3, false, true) + later)[43] && after[44] == forged[44] && after[45] == forged[45] && after[46] == forged[46] && after[47] == ext_sum31(after),
                   "saves F2: three warmths 127 re-save as 100 with a dear one kept and every later bit: got " + words_str(after, 43, 48));
        const std::vector<int64_t> only_later = with_words(cot, later);
        if (family_save_after(src, only_later, "later words only", &after))
            hcheck(words_str(after, 38, 48) == words_str(only_later, 38, 48), "saves F2: a block that holds only later-wave words is written back: got " + words_str(after, 38, 48));

        // (d) An F2 save in the released F1 cart: it keeps every bit it does not read (TAPER, STUB, the dear one, the flags), and
        // the F2 cart reads the F1 cart's save back whole.
        const std::vector<int64_t> f2save = with_words(e4, fam_word(40, 80, 60, 2, true, true) + later);
        std::vector<int64_t> f1after;
        if (family_save_after(f1, f2save, "F2 save in F1", &f1after)) {
            hcheck(words_str(f1after, 38, 48) == words_str(f2save, 38, 48), "saves F2: the F1 cart re-saves an F2 block unchanged (DESIGN save): got " + words_str(f1after, 38, 48));
            std::vector<int64_t> viaf2;
            if (family_save_after(src, f1after, "F1 save in F2", &viaf2))
                hcheck(words_str(viaf2, 38, 48) == words_str(f2save, 38, 48) && gi("fm_sweet") == 2 && ga("fm_warm", 1) == 80, "saves F2: and the F2 cart reads it back whole: got " + words_str(viaf2, 38, 48));
        }
        if (furn_boot(f1, f2save, "F2 save in F1, SAVE NOW")) {
            const bool ok = fx_ticks(m, 1, 100, "F2 save in F1, SAVE NOW", nullptr);
            hcheck(ok && words_str(save_words(), 38, 48) == words_str(f2save, 38, 48), "saves F2: the F1 cart's SAVE NOW keeps them too: got " + words_str(save_words(), 38, 48));
        }
    }

    // (e) Hot swap from the released F1 cart into the F2 cart: the family comes back from the save, and a visit in progress ends cleanly.
    {
        const std::vector<int64_t> fam = with_family(at_hour(cot, 10), fam_word(40, 30, 20, 0, false, true) + later);
        if (furn_boot(f1, fam, "swap from F1")) {
            Driver d;
            d.tag = "swap from F1";
            invite_neighbour(d, 0);
            hcheck(d.ok && gi("fm_on") == 1, "swap F1: GLIM is visiting in the F1 cart");
            const int rc = load(src, 0);
            hcheck(rc == 1, "swap F1: the F2 source over the running F1 cart returns 1 PRESERVED: rc " + std::to_string(rc));
            std::printf("information: swap from F1: kept %d, added %d, reset %d\n", ec_stat(7), ec_stat(8), ec_stat(9));
            hcheck(ga("fm_warm", 0) == 40 && ga("fm_warm", 1) == 30 && ga("fm_warm", 2) == 20 && gi("fm_famday") == 1 && gi("fm_visited") == 1, "swap F1: the three warmths, the family flag and the visited bit come back from the save: got " + num(ga("fm_warm", 0)) + " " + num(ga("fm_warm", 1)) + " " + num(ga("fm_warm", 2)));
            hcheck(gi("vis_on") == 0, "swap F1: the visit in progress ends (the visitor's cell did not survive the swap)");
            d.idle(300);
            hcheck(d.ok && gi("vis_on") == 0, "swap F1: 300 ticks later no trap and nobody is here");
        }
    }

    // (e2) The other way: from the F2 cart back to the released F1 cart in the middle of a visit. F1 names its visit flag differently,
    // so its own flag starts at 0 and nothing indexes cell 0.
    {
        const std::vector<int64_t> fam = with_family(at_hour(cot, 10), fam_word(40, 30, 20, 0, false, true) + later);
        if (furn_boot(src, fam, "swap back to F1")) {
            Driver d;
            d.tag = "swap back to F1";
            invite_neighbour(d, 0);
            hcheck(d.ok && gi("vis_on") == 1, "swap back: GLIM is visiting in the F2 cart");
            const int rc = load(f1, 0);
            hcheck(rc == 1, "swap back: the F1 source over the running F2 cart returns 1 PRESERVED: rc " + std::to_string(rc));
            d.idle(300);
            hcheck(d.ok && gi("fm_on") == 0, "swap back: 300 ticks later in F1 no trap and nobody is here");
        }
    }

    // (g) F2, then F1 across 07:00, then F2 again: F1 rolls the next letter and leaves bit 26 as it was, so the stamp no longer matches
    // and F2 reads the letter F1 showed (the 16-goal letter) instead of drawing the day's goals again from a family day.
    {
        const std::vector<int64_t> fam = with_family(at_hour(with_day(fixture_words("homefire_w4_full.txt"), 10), 6), fam_word(30, 0, 0, 0, false, true));
        std::vector<int64_t> rolled;
        if (furn_boot(f1, fam, "F1 rolls the letter")) {
            Driver d;
            d.tag = "F1 rolls the letter";
            d.idle(30); d.tap(64);
            for (int i = 0; i < 12 * 60 * 4 && d.ok && gi("g_min") < 430; ++i) d.idle(1);
            hcheck(d.ok && gi("g_lday") == 10, "saves F2: the F1 cart rolls the letter for day 10 at 07:00: g_lday " + num(gi("g_lday")));
            d.tap(128); d.idle(20); d.tap(128); d.idle(5);
            rolled = save_words();
            hcheck(d.ok && ((rolled[43] >> 26) & 1) == 1 && ((rolled[43] >> 27) & 7) == 1 && rolled[47] == ext_sum31(rolled), "saves F2: F1 keeps the flag and the old stamp as they were: word 43 " + num(rolled[43]));
        }
        uint32_t via_f1 = 0, via_f2 = 0;
        if (!rolled.empty() && furn_boot(f1, rolled, "letter in F1")) { Driver d; d.tag = "letter in F1"; via_f1 = letter_frame(d); }
        if (!rolled.empty() && furn_boot(src, rolled, "letter in F2")) {
            Driver d;
            d.tag = "letter in F2";
            hcheck(gi("fm_famday") == 0 && gi("fm_dearday") == 0, "saves F2: the stale flag is not read: got " + num(gi("fm_famday")));
            via_f2 = letter_frame(d);
        }
        hcheck(via_f1 != 0 && via_f1 == via_f2, "saves F2: F2 shows the letter F1 rolled, goals and ticks alike: " + hx(via_f1) + " " + hx(via_f2));
    }

    // (h) An F2 save with a family-day letter in the F1 cart: F1 does not know the flag and draws the day's letter from its 16 goals,
    // the same letter as without the flag. Slots 0 and 1 are the same goals in both carts; only slot 2 differs, and its done bit stays.
    {
        const std::vector<int64_t> day = with_day(at_hour(cot, 10), 10);
        uint32_t f1_with = 0, f1_without = 0, f2_with = 0;
        const int64_t family = fam_word(30, 0, 0, 0, false, true);
        if (furn_boot(f1, with_family(day, family), "F1 family day")) { Driver d; d.tag = "F1 family day"; f1_with = letter_frame(d); }
        if (furn_boot(f1, with_family(day, fam_word(30, 0, 0)), "F1 plain day")) { Driver d; d.tag = "F1 plain day"; f1_without = letter_frame(d); }
        if (furn_boot(src, with_family(day, family), "F2 family day")) { Driver d; d.tag = "F2 family day"; f2_with = letter_frame(d); }
        hcheck(f1_with != 0 && f1_with == f1_without, "saves F2: F1 draws the same 16-goal letter with or without the family flag: " + hx(f1_with) + " " + hx(f1_without));
        hcheck(f2_with != 0 && f2_with != f1_with, "saves F2: F2 draws a neighbour goal in slot 2 on the same save: " + hx(f2_with));
    }

    // (f) Rollback: the wave 4 cart loads an F2 save, keeps its own fields and writes 43..46 = 0, as it does for an F1 save.
    {
        std::vector<int64_t> fam = e4;
        fam[43] = fam_word(40, 80, 60, 2, true, true) + later;
        fam[47] = ext_sum31(fam);
        fam = with_checksum(fam);
        std::vector<int64_t> after;
        if (family_save_after(wave4, fam, "rollback F2", &after, 900)) {
            hcheck(after[43] == 0 && after[44] == 0 && after[45] == 0 && after[46] == 0, "saves F2: rollback: the wave 4 cart writes 43..46 = 0 for an F2 save (the family is lost): got " + words_str(after, 43, 47));
            hcheck(after[38] == fam[38] && gi("g_rank") == 2 && after[47] == ext_sum31(after), "saves F2: rollback: its own block fields survive (rank 2) with a valid slot 47");
        }
    }
}

// ------------------------------------------------------------------ light plane (plan_DISPLAY.md 1.2, 11.2)
static uint32_t fnv_bytes(const uint8_t* p, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
    return h;
}
static bool plane_all(uint8_t v) {
    const uint8_t* p = ec_light_plane();
    for (int i = 0; i < ec_width() * ec_height(); ++i)
        if (p[i] != v) return false;
    return true;
}
// Injects `light(77);` as the first statement of @entry's boot().
static std::string with_entry_light(const std::string& src, const std::string& tag) {
    const std::string key = "fn boot() -> i64 {";
    const size_t at = src.find(key);
    if (at == std::string::npos) { check(false, tag + ": no boot() to inject light(77) into"); return src; }
    return src.substr(0, at + key.size()) + "\n    light(77);" + src.substr(at + key.size());
}

static void sec_light(const std::string& ember_src, const std::string& hello_src, const std::string& home_src, const Digests& dg, const HomeRun& home) {
    section(35, "light plane: light(level), ec_light_plane");
    const int N = ec_width() * ec_height();
    auto lvl = [&] { return int(ec_display()[1]); };
    auto on = [&] { return int(ec_display()[2]); };
    const uint8_t* const lp = ec_light_plane();
    check(lp != nullptr && lp == ec_light_plane(), "ec_light_plane returns one stable pointer");
    // opt-in: a cart that never calls light() leaves the plane off and all ambient
    cold_start_defaults();
    check(load("@on_tick\nfn tick() { cls(3); rect(4, 4, 20, 20); backlight(60); }\n", 1) == 0 && ec_tick(0) == 0, "a cart without light() runs");
    check(on() == 0 && plane_all(255), "no light() call: the plane stays off and all 255");
    // clamps and ambient
    {
        const std::string c =
            "@on_tick\nfn tick() {\n    light(40);\n    cls(1);\n    color(9);\n    light(200);\n    rect(0, 0, 4, 4);\n    light(0 - 5);\n    rect(10, 0, 4, 4);\n"
            "    light(0 - 1);\n    rect(20, 0, 4, 4);\n    light(0);\n    rect(30, 0, 4, 4);\n}\n";
        cold_start_defaults();
        check(load(c, 1) == 0 && ec_tick(0) == 0 && on() == 1, "light() opts in");
        check(lp[1] == 100 && lp[11] == 255 && lp[21] == 255 && lp[31] == 0 && lp[100 * 160 + 80] == 40, "light(200) -> 100, light(-5) -> 255, light(-1) -> 255, light(0) -> 0; the rest holds the cls light 40");
    }
    // each drawing native latches the light it draws under: disjoint boxes, one native each, distinct levels
    {
        struct Call { const char* name; const char* body; };   // %X% %Y% are the box origin
        static const Call calls[] = {
            {"pset", "pset(%X%+3, %Y%+3, 9); pset(%X%+9, %Y%+5, 9);"},
            {"line", "line(%X%+2, %Y%+2, %X%+25, %Y%+18);"},
            {"rect", "rect(%X%+2, %Y%+2, 20, 10);"},
            {"rectb", "rectb(%X%+2, %Y%+2, 20, 12);"},
            {"circ", "circ(%X%+12, %Y%+12, 8);"},
            {"circb", "circb(%X%+12, %Y%+12, 9);"},
            {"spr", "spr(1, %X%+5, %Y%+5, 0);"},
            {"text", "cursor(%X%+2, %Y%+2); text(\"HI\");"},
            {"num", "cursor(%X%+2, %Y%+2); num(1234);"},
            {"numz", "cursor(%X%+2, %Y%+2); numz(42, 5);"},
            {"ztent", "zmode(1); ztent(%X%+2, 50, 4, 4); rect(%X%+2, %Y%+2, 20, 10); zmode(0);"},
            {"zsprite", "zmode(1); zdepth(9); spr(2, %X%+5, %Y%+5, 0); zmode(0);"},
            {"spr double", "spr(1, %X%+2, %Y%+2, 4);"},
            {"spr_fit", "spr_fit(1, %X%+2, %Y%+2, 11, 9, 0);"},
            {"rect inset", "rect(%X%+0, %Y%+0, 9, 9);"},
            {"pset camera", "camera(3, 2); pset(%X%+9, %Y%+9, 9); camera(0, 0);"}};
        const int nc = int(sizeof calls / sizeof calls[0]);
        std::string cart = "@entry\nfn boot() -> i64 {\n    sprite(\"2345\\n3452\\n4523\\n5234\", 1);\n    sprite(\"23\\n45\", 2);\n    zsprite(\"11\\n11\", 2);\n    return 1;\n}\n"
                           "@on_tick\nfn tick() {\n    light(5);\n    cls(1);\n    color(9);\n    textscale(1);\n";
        int bx[32], by[32];
        for (int k = 0; k < nc; ++k) {
            bx[k] = 5 + (k % 5) * 30;
            by[k] = 8 + (k / 5) * 30;
            std::string body = calls[k].body;
            for (const char* key : {"%X%", "%Y%"}) {
                const std::string kk = key, v = std::to_string(kk == "%X%" ? bx[k] : by[k]);
                size_t p;
                while ((p = body.find(kk)) != std::string::npos) body.replace(p, kk.size(), v);
            }
            cart += "    light(" + std::to_string(10 + k) + ");\n    " + body + "\n";
        }
        cart += "    light(0 - 1);\n}\n";
        cold_start_defaults();
        check(load(cart, 1) == 0 && ec_tick(0) == 0, "the per-native light cart loads and ticks");
        const uint8_t* fb = ec_framebuffer();
        for (int k = 0; k < nc; ++k) {
            int changed = 0, wrong = 0;
            for (int y = by[k]; y < by[k] + 28; ++y)
                for (int x = bx[k]; x < bx[k] + 28; ++x) {
                    const int i = y * 160 + x;
                    if (fb[i] != 1) { ++changed; if (lp[i] != 10 + k) ++wrong; }
                    else if (lp[i] != 5) ++wrong;
                }
            check(changed > 0 && wrong == 0, std::string("light latches at ") + calls[k].name + ": " + std::to_string(changed) + " changed pixels carry " + std::to_string(10 + k) +
                                                 ", the rest keep 5 (" + std::to_string(wrong) + " wrong)");
        }
        // edges, pal, flips, text scale: regions with known levels. `want` regions must be all that level; the whole
        // screen outside them keeps the cls light (5).
        {
            struct Reg { int x0, y0, x1, y1, lv; };   // inclusive-exclusive, already clipped to the screen
            std::vector<Reg> regs;
            const auto reg = [&](int x, int y, int w, int h, int lv) { regs.push_back({std::max(x, 0), std::max(y, 0), std::min(x + w, 160), std::min(y + h, 144), lv}); };
            std::string e = "@entry\nfn boot() -> i64 {\n    sprite(\"2345\\n3452\\n4523\\n5234\", 1);\n    return 1;\n}\n@on_tick\nfn tick() {\n    light(5);\n    cls(1);\n    color(9);\n";
            const auto add = [&](int lv, const std::string& body) { e += "    light(" + std::to_string(lv) + ");\n    " + body + "\n"; };
            add(21, "rect(0 - 5, 0 - 5, 12, 12);");           reg(-5, -5, 12, 12, 21);      // top left corner
            add(22, "rect(152, 136, 12, 12);");               reg(152, 136, 12, 12, 22);    // bottom right
            add(23, "rect(150, 0 - 4, 12, 10);");             reg(150, -4, 12, 10, 23);     // top right
            add(24, "rect(0 - 6, 138, 12, 10);");             reg(-6, 138, 12, 10, 24);     // bottom left
            add(25, "rect(0 - 3996, 60, 4096, 4);");          reg(-3996, 60, 4096, 4, 25);  // starts far off-screen (w clamps at 4096)
            add(26, "pal(9, 1); rect(40, 20, 10, 10); palreset();");  reg(40, 20, 10, 10, 26);   // pal to the background colour: still a write
            add(27, "spr(1, 60, 20, 1);");                    reg(60, 20, 4, 4, 27);        // flip x
            add(28, "spr(1, 70, 20, 2);");                    reg(70, 20, 4, 4, 28);        // flip y
            add(29, "spr(1, 80, 20, 3);");                    reg(80, 20, 4, 4, 29);        // both
            add(30, "camera(7, 3); rect(100, 40, 10, 10); camera(0, 0);");  reg(93, 37, 10, 10, 30);  // camera shifts the box
            e += "    light(0 - 1);\n}\n";
            cold_start_defaults();
            check(load(e, 1) == 0 && ec_tick(0) == 0, "the edge/pal/flip light cart loads and ticks");
            int wrong = 0;
            std::string where;
            for (int y = 0; y < 144; ++y)
                for (int x = 0; x < 160; ++x) {
                    int want = 5;
                    for (const Reg& r : regs) if (x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1) want = r.lv;   // later regions win
                    if (lp[y * 160 + x] != want) { if (++wrong <= 3) where += " (" + std::to_string(x) + "," + std::to_string(y) + ": " + std::to_string(lp[y * 160 + x]) + " want " + std::to_string(want) + ")"; }
                }
            if (wrong) std::printf("  edge cart wrong:%s\n", where.c_str());
            check(wrong == 0, "light latches at every screen edge, off-screen, under pal, flips and camera (" + std::to_string(wrong) + " wrong pixels)");
            // text at scale 3: the changed pixels carry the light, the rest keep the old one
            std::string t = "@on_tick\nfn tick() {\n    light(5);\n    cls(1);\n    color(9);\n    light(41);\n    textscale(3);\n    cursor(10, 10);\n    text(\"AB\");\n    cursor(10, 50);\n    num(1234);\n    light(0 - 1);\n}\n";
            cold_start_defaults();
            check(load(t, 1) == 0 && ec_tick(0) == 0, "the scaled text light cart ticks");
            const uint8_t* fb = ec_framebuffer();
            int changed = 0, bad = 0;
            for (int i = 0; i < 160 * 144; ++i) {
                if (fb[i] != 1) { ++changed; if (lp[i] != 41) ++bad; }
                else if (lp[i] != 5 && lp[i] != 41) ++bad;      // a glyph's own background pixels may be written too
            }
            check(changed > 100 && bad == 0, "textscale 3 text and num latch their light (" + std::to_string(changed) + " glyph pixels, " + std::to_string(bad) + " wrong)");
            // light() is charged exactly like backlight(): nothing beyond the call. The @entry cost is stat 13
            // (last_setup_units); stat 1 is the last tick's and still reads 0 straight after the load.
            const auto units = [&](const std::string& call) {
                cold_start_defaults();
                check(load("@entry\nfn boot() -> i64 {\n    " + call + "\n    return 1;\n}\n@on_tick\nfn tick() {\n    " + call + "\n    cls(1);\n    rect(1, 1, 20, 20);\n}\n", 1) == 0, "the charge cart loads");
                const int boot_units = ec_stat(13);
                check(ec_tick(0) == 0, "the charge cart ticks");
                return std::make_pair(boot_units, ec_stat(1));
            };
            const auto ul = units("light(50);"), ub = units("backlight(50);");
            check(ul.first > 0 && ul.first == ub.first, "light(50) costs the same units as backlight(50) in @entry (" + std::to_string(ul.first) + " vs " + std::to_string(ub.first) + ")");
            check(ul.second > 0 && ul.second == ub.second, "light(50) costs the same units as backlight(50) in a tick (" + std::to_string(ul.second) + " vs " + std::to_string(ub.second) + ")");
        }
        // cls under a light fills the whole plane with it
        cold_start_defaults();
        check(load("@on_tick\nfn tick() {\n    light(20);\n    cls(2);\n    light(61);\n    cls(3);\n}\n", 1) == 0 && ec_tick(0) == 0 && plane_all(61), "cls fills the plane with the draw light");
        check(load("@on_tick\nfn tick() {\n    light(20);\n    cls(2);\n    light(0 - 1);\n    cls(3);\n}\n", 1) == 0 && ec_tick(0) == 0 && plane_all(255), "light(-1) then cls fills the plane with 255");
    }
    // depth: rejected pixels and depth-only draws keep the old light
    {
        const std::string c =
            "@on_tick\nfn tick() {\n    light(10);\n    cls(1);\n    zclear(100);\n    light(77);\n    color(9);\n"
            "    zmode(2);\n    zdepth(50);\n    rect(10, 10, 20, 10);\n    zdepth(150);\n    rect(40, 10, 20, 10);\n"
            "    zmode(9);\n    rect(70, 10, 20, 10);\n    zmode(0);\n}\n";
        cold_start_defaults();
        check(load(c, 1) == 0 && ec_tick(0) == 0, "the depth light cart ticks");
        const uint8_t* fb = ec_framebuffer();
        check(fb[12 * 160 + 15] == 1 && lp[12 * 160 + 15] == 10, "a depth-rejected pixel keeps the old light (and colour)");
        check(fb[12 * 160 + 45] == 9 && lp[12 * 160 + 45] == 77, "a depth-passing pixel carries the draw light");
        check(fb[12 * 160 + 75] == 1 && lp[12 * 160 + 75] == 10, "a depth-only draw (zmode bit 8) keeps the old light");
    }
    // pinned plane hash and lifecycle
    {
        const std::string c =
            "@on_tick\nfn tick() {\n    light(10);\n    cls(1);\n    light(77);\n    color(9);\n    rect(10, 10, 30, 20);\n    light(0 - 1);\n    rect(50, 50, 10, 10);\n"
            "    light(0);\n    rect(100, 100, 40, 30);\n    light(200);\n    rect(0, 0, 5, 5);\n}\n";
        cold_start_defaults();
        check(load(c, 1) == 0 && ec_tick(0) == 0, "the pinned-plane cart ticks");
        const uint32_t h0 = fnv_bytes(lp, N);
        check(h0 == 0x92699defu, "lp_fnv of the pinned scene is 92699def (got " + std::to_string(h0) + ")");
        check(on() == 1 && lvl() == 100, "the block reads plane on, backlight 100");
        // a hot swap keeps the plane and its on flag
        check(load("@on_tick\nfn tick() {}\n", 0) == 1 && on() == 1 && fnv_bytes(lp, N) == h0, "a hot swap keeps the plane");
        // a FORCE_COLD load resets it
        check(load("@on_tick\nfn tick() {}\n", 1) == 0 && on() == 0 && plane_all(255), "a forced cold load turns the plane off and resets it to 255");
        // ec_reset resets it
        check(load(c, 1) == 0 && ec_tick(0) == 0 && on() == 1, "the scene again");
        check(ec_reset() == 0 && on() == 0 && plane_all(255), "ec_reset resets the plane");
        // after a reset the next light() starts a clean plane and the draw light is ambient again
        check(load("@on_tick\nfn tick() { color(9); rect(0, 0, 4, 4); light(30); rect(10, 0, 4, 4); }\n", 1) == 0 && ec_tick(0) == 0 && lp[1] == 255 && lp[11] == 30,
              "a cart that draws before its first light(): those pixels are ambient (255)");
        // a trap keeps it
        const std::string t =
            "global a: i64[4] = [1, 2, 3, 4];\n@on_tick\nfn tick() {\n    if (frame() == 1) {\n        light(10);\n        cls(1);\n        light(77);\n        color(9);\n        rect(10, 10, 30, 20);\n"
            "        let i: i64 = 100 + frame();\n        a[i] = 1;\n    }\n}\n";
        cold_start_defaults();
        check(load(t, 1) == 0 && ec_tick(0) == 1 && ec_stat(4) == 1, "the trap cart traps after drawing");
        check(on() == 1 && lp[12 * 160 + 15] == 77 && lp[0] == 10, "a trap keeps the plane");
        check(ec_resume() == 0 && ec_tick(0) == 0 && on() == 1 && lp[12 * 160 + 15] == 77, "ec_resume keeps it");
    }
    // shapes
    check(load("@on_tick\nfn tick() { let x: i64 = light(5); }\n", 1) == -1, "light returns void");
    check(load("@on_tick\nfn tick() { light(1, 2); }\n", 1) == -1 && load("@on_tick\nfn tick() { light(); }\n", 1) == -1, "light takes exactly one argument");
    check(ec_stat(17) == 0, "ec_stat(17) is still 0");
    // the all-write-paths invariant: light(77) at @entry of LAST EMBER, HELLO and HOMEFIRE. Every cart clears the screen each frame
    // (so the plane is all 77 at every tick), and the framebuffer goldens do not move.
    {
        const auto pcheck = [&](const std::string& tag, int t, uint32_t got, uint32_t want, bool gate_fnv) {
            if (gate_fnv) check(got == want, tag + ": the framebuffer at tick " + std::to_string(t) + " is unchanged by light(77) (" + std::to_string(got) + " vs " + std::to_string(want) + ")");
            check(on() == 1 && plane_all(77), tag + ": the plane is all 77 at tick " + std::to_string(t));
        };
        {   // LAST EMBER
            cold_start_defaults();
            const std::string src = with_entry_light(ember_src, "last_ember");
            check(load(src, 1) == 0, "last_ember + light(77) loads");
            const std::vector<int> mask = std_script();
            bool bad = false;
            for (int t = 1; t <= 3600 && !bad; ++t) {
                if (ec_tick(mask[t]) != 0) { check(false, "last_ember + light(77): tick " + std::to_string(t) + " trapped"); bad = true; break; }
                if (t == 600) pcheck("last_ember", t, fnv_fb(), dg.ember.fnv[0], true);
                else if (t == 1800) pcheck("last_ember", t, fnv_fb(), dg.ember.fnv[1], true);
                else if (t == 3600) pcheck("last_ember", t, fnv_fb(), dg.ember.fnv[2], true);
                else if (t % 100 == 0) pcheck("last_ember", t, 0, 0, false);
            }
        }
        {   // HELLO
            cold_start_defaults();
            check(load(with_entry_light(hello_src, "hello"), 1) == 0, "hello + light(77) loads");
            const std::vector<int> mask = hello_script();
            for (int t = 1; t <= 120; ++t) {
                if (ec_tick(mask[t]) != 0) { check(false, "hello + light(77): tick " + std::to_string(t) + " trapped"); break; }
                if (t == 120) pcheck("hello", t, fnv_fb(), dg.hello.fnv[0], true);
                else if (t % 20 == 0) pcheck("hello", t, 0, 0, false);
            }
        }
        {   // HOMEFIRE
            const std::string src = with_entry_light(home_src, "homefire");
            if (home_start(src, "light(77)")) {
                const std::vector<int> mask = home_script();
                for (int t = 1; t <= 3600; ++t) {
                    if (!home_tick(t, mask[size_t(t)], "light(77)")) break;
                    if (t == 600) pcheck("homefire", t, fnv_fb(), home.fnv[0], true);
                    else if (t == 1800) pcheck("homefire", t, fnv_fb(), home.fnv[1], true);
                    else if (t == 3600) pcheck("homefire", t, fnv_fb(), home.fnv[2], true);
                    else if (t % 100 == 0) pcheck("homefire", t, 0, 0, false);
                }
            }
        }
    }
    cold_start_defaults();
}

// ------------------------------------------------------------------ the music sequencer (plan_MUSIC_KIT 2.3, 2.4, 5.3)
// Fixtures: console/tests/music/ (the 22 pinned tunes with their event FNVs, and the lifecycle carts).
using MuRec = std::array<int, 5>;   // wave, f0, f1, ms, vol
struct MuTape {
    std::vector<std::vector<MuRec>> music, cart;   // by tick; slot 0 holds the @entry window
    int max_cart = 0, max_music = 0, max_all = 0;
    std::vector<std::array<int32_t, 24>> flt;   // ec_audio_filters() after each tick
    bool split_ok = true;   // 0 <= ec_audio_music() <= ec_audio_count() <= 40 and cart <= 32 in every window
};
static void mu_take(MuTape& tp, int t) {
    if (int(tp.music.size()) <= t) { tp.music.resize(size_t(t) + 1); tp.cart.resize(size_t(t) + 1); }
    const int n = ec_audio_count(), mf = ec_audio_music();
    if (mf < 0 || mf > n || n > 40 || mf > 32) tp.split_ok = false;
    const int32_t* q = ec_audio_ptr();
    if (int(tp.flt.size()) <= t) tp.flt.resize(size_t(t) + 1);
    for (int k = 0; k < 24; ++k) tp.flt[size_t(t)][size_t(k)] = ec_audio_filters()[k];
    for (int r = 0; r < n; ++r) {
        const MuRec rec = {q[r * 5], q[r * 5 + 1], q[r * 5 + 2], q[r * 5 + 3], q[r * 5 + 4]};
        (r >= mf ? tp.music : tp.cart)[size_t(t)].push_back(rec);
    }
    if (t >= 1) {
        tp.max_all = std::max(tp.max_all, n);
        tp.max_cart = std::max(tp.max_cart, mf);
        tp.max_music = std::max(tp.max_music, n - mf);
    }
}
static uint32_t mu_hash(const MuTape& tp, int from = 1, int to = 1 << 30) {
    uint32_t h = 2166136261u;
    for (int t = std::max(from, 1); t <= to && t < int(tp.music.size()); ++t)
        for (const MuRec& r : tp.music[size_t(t)]) {
            const std::string s = std::to_string(t) + "," + std::to_string(r[0]) + "," + std::to_string(r[1]) + "," +
                                  std::to_string(r[2]) + "," + std::to_string(r[3]) + "," + std::to_string(r[4]) + "\n";
            for (char c : s) { h ^= uint8_t(c); h *= 16777619u; }
        }
    return h;
}
static int mu_count(const MuTape& tp, int from, int to) {
    int n = 0;
    for (int t = from; t <= to && t < int(tp.music.size()); ++t) n += int(tp.music[size_t(t)].size());
    return n;
}
// The arpeggio (pulse) and the drums (kick: triangle at volume 12, snare and hat: noise) of the d and e test tunes.
static bool mu_arpdrum(const MuRec& r) { return r[0] == 1 || r[0] == 4 || (r[0] == 2 && r[4] == 12); }
static int mu_count_arpdrum(const MuTape& tp, int from, int to) {
    int n = 0;
    for (int t = from; t <= to && t < int(tp.music.size()); ++t)
        for (const MuRec& r : tp.music[size_t(t)]) n += mu_arpdrum(r) ? 1 : 0;
    return n;
}
static int mu_first_arpdrum(const MuTape& tp, int from) {
    for (int t = from; t < int(tp.music.size()); ++t)
        for (const MuRec& r : tp.music[size_t(t)])
            if (mu_arpdrum(r)) return t;
    return -1;
}
static bool mu_same_window(const MuTape& a, int ta, const MuTape& b, int tb) {
    const std::vector<MuRec> empty;
    const std::vector<MuRec>& x = ta < int(a.music.size()) ? a.music[size_t(ta)] : empty;
    const std::vector<MuRec>& y = tb < int(b.music.size()) ? b.music[size_t(tb)] : empty;
    return x == y;
}
static std::vector<std::string> mu_log() {   // drains the Log into lines
    std::vector<std::string> out;
    const int n = ec_log_len();
    if (n > 0) {
        const std::string l(ec_log_ptr(), size_t(n));
        size_t i = 0;
        while (i < l.size()) {
            size_t e = l.find('\n', i);
            if (e == std::string::npos) e = l.size();
            out.push_back(l.substr(i, e - i));
            i = e + 1;
        }
    }
    ec_log_clear();
    return out;
}
static std::string mu_file(const std::string& name) {
    std::string s;
    const std::string path = g_repo + "/console/tests/music/" + name;
    if (!read_file(path, &s)) {
        std::printf("FAIL cannot read fixture %s\n", path.c_str());
        ++g_fail;
        g_failed_sections.insert(g_section);
    }
    return s;
}
static std::string mu_lit(const std::string& text) { return "r\"\"\"" + text + "    \"\"\""; }
// A cart whose @entry runs `entry` and whose @on_tick runs `every` and then the `at` statements on their frame.
static std::string mu_cart(const std::string& entry, const std::string& every, const std::vector<std::pair<int, std::string>>& at) {
    std::string s = "@entry\nfn boot() -> i64 {\n" + entry + "    return 1;\n}\n\n@on_tick\nfn tick() {\n" + every;
    for (const auto& a : at) s += "    if (frame() == " + std::to_string(a.first) + ") { " + a.second + " }\n";
    return s + "}\n";
}
static const char* const kMuD = "tune d tps 5 lead saw 9\nlead   0.0.0.0.0.0.0.0.\nbass   r.r.r.r.r.r.r.r.\narp    3...............\ndrums  5.5.5.5.5.5.5.5.\nchords 0\n";
static const char* const kMuE = "tune e tps 5 lead saw 9\nlead   1.1.1.1.1.1.1.1.\nbass   r.r.r.r.r.r.r.r.\narp    3...............\ndrums  5.5.5.5.5.5.5.5.\nchords 0\n";
static std::string mu_call(const char* text) { return "music(" + mu_lit(text) + ");"; }
// Runs `src` cold, then ticks 1..n; `before(t)` runs ahead of tick t (a hot swap, a reset, a resume). Returns the tape.
static MuTape mu_run(const std::string& src, int n, const std::function<void(int, MuTape&)>& before = nullptr, int* load_rc = nullptr) {
    MuTape tp;
    cold_start_defaults();
    const int rc = load(src, 1);
    if (load_rc) *load_rc = rc;
    check(rc == 0 && ec_audio_music() == ec_audio_count(), "music: the cart loads, and its load window holds no music record (rc " + std::to_string(rc) + ")");
    mu_take(tp, 0);
    for (int t = 1; t <= n; ++t) {
        if (before) before(t, tp);
        ec_tick(0);
        mu_take(tp, t);
    }
    return tp;
}

// plan_MUSIC_SLIDE T1: every embedded cart's audio record stream is pinned. 1800 ticks of a scripted mask (START at 30,
// then the presses music_kit_test's shipped_carts uses); FNV-1a of the music records and of the cart records
// separately ("t,field0,f0,f1,ms,vol\n" lines, as console_run --audio summarises them). The pins were taken on master's
// code before any slide change, so a flagless record must stay byte-identical. Only a deliberate music change moves a
// pin (cinder_run, in S8). `--write-music-pins` rewrites the file.
static bool g_write_music_pins = false;
static bool g_music_only = false;
static bool g_sprites_only = false;   // --sprites-only: just the sprite-row comparison (a quick loop, and the one run on a handheld)
static bool g_palette_only = false;   // --palette-only: sections 1 (native lists) and 48 (per-game palettes)
using ember::console::kAudioFlagMask;
using ember::console::kAudioGlideShift;
using ember::console::kAudioHold;
using ember::console::kAudioSlide;   // --music-only: the music sections alone (a quick loop while editing the sequencer)
static void sec_music_streams(const std::vector<std::string>& names) {
    section(47, "music record streams of every embedded cart (plan_MUSIC_SLIDE T1)");
    constexpr int kTicks = 1800;
    std::vector<int> mask(size_t(kTicks) + 1, 0);
    mask[30] = 64;
    static const int kPress[6] = {16, 32, 16, 128, 8, 16};
    for (int t = 100; t <= kTicks; t += 50)
        for (int k = t; k <= t + 12 && k <= kTicks; ++k) mask[size_t(k)] = kPress[(t / 50) % 6];
    std::string out = "# plan_MUSIC_SLIDE T1: name music_records music_fnv cart_records cart_fnv (console_headless_test --write-music-pins)\n";
    std::map<std::string, std::string> pins;
    {
        std::string txt;
        read_file(g_repo + "/console/tests/music/cart_audio_pins.txt", &txt);
        size_t i = 0;
        while (i < txt.size()) {
            size_t e = txt.find('\n', i);
            if (e == std::string::npos) e = txt.size();
            const std::string line = txt.substr(i, e - i);
            i = e + 1;
            if (line.empty() || line[0] == '#') continue;
            const size_t sp = line.find(' ');
            pins[line.substr(0, sp)] = line.substr(sp + 1);
        }
    }
    for (size_t c = 0; c < names.size(); ++c) {
        cold_start_defaults();
        const std::string src(ec_cart_src_ptr(int(c)), size_t(ec_cart_src_len(int(c))));
        const int rc = load(src, 1);
        check(rc == 0, names[c] + ": loads for the stream pin");
        uint32_t hm = 2166136261u, hc = 2166136261u;
        long nm = 0, nc = 0;
        for (int t = 1; t <= kTicks; ++t) {
            ec_tick(mask[size_t(t)]);
            const int n = ec_audio_count(), mf = ec_audio_music();
            const int32_t* q = ec_audio_ptr();
            for (int r = 0; r < n; ++r) {
                char line[96];
                const int len = std::snprintf(line, sizeof line, "%d,%d,%d,%d,%d,%d\n", t, q[r * 5], q[r * 5 + 1],
                                              q[r * 5 + 2], q[r * 5 + 3], q[r * 5 + 4]);
                if (r < mf) check((q[r * 5] & ~(7 | ember::console::kAudioSoft)) == 0 && (q[r * 5] & 7) <= 4, names[c] + ": a cart record carries no flag but that of a soft tone (t " + std::to_string(t) + ")");
                else check((q[r * 5] & 7) <= 4 && (q[r * 5] & ~(7 | kAudioFlagMask | ember::console::kAudioLaneMask | ember::console::kAudioDryMask)) == 0, names[c] + ": a music record's field 0 is a wave 0..4 plus flag, lane and fallback bits only");
                uint32_t& h = r >= mf ? hm : hc;
                for (int k = 0; k < len; ++k) { h ^= uint8_t(line[k]); h *= 16777619u; }
                (r >= mf ? nm : nc) += 1;
            }
        }
        char got[96];
        std::snprintf(got, sizeof got, "%ld %08x %ld %08x", nm, hm, nc, hc);
        out += names[c] + " " + got + "\n";
        if (!g_write_music_pins) {
            const auto it = pins.find(names[c]);
            check(it != pins.end() && it->second == got,
                  names[c] + ": the music and cart record streams equal the pin (want " + (it == pins.end() ? std::string("none") : it->second) +
                      ", got " + got + ")");
        }
    }
    if (g_write_music_pins) {
        FILE* f = std::fopen((g_repo + "/console/tests/music/cart_audio_pins.txt").c_str(), "wb");
        if (f) { std::fwrite(out.data(), 1, out.size(), f); std::fclose(f); }
        std::printf("wrote console/tests/music/cart_audio_pins.txt\n");
    }
}

// plan_MUSIC_SLIDE T3/T5/T12: the slur mark, the glide word and the slide flags of the lead's records.

// The music's filters (docs/planning/plan_FILTER_LAB.md 6.1): the `filter` line, the `bass` wave, lane bits in field 0,
// ec_audio_filters(), music_filter(), and that a tune without them is byte for byte what it was.
// Music Mix S3-S5 (plan_MUSIC_MIX.md): pad lane, reverb/send, glue compressor, kick ducking, ec_audio_mix().
static void sec_music_mix() {
    section(49, "music mix S3-S5: pad lane, reverb, send, glue, duck, ec_audio_mix");
    using ember::console::kAudioMixLaneMask;
    using ember::console::kAudioMixLaneShift;
    using ember::console::kAudioPad;
    using ember::console::kMixFields;
    auto run_mix = [&](const std::string& text, int ticks, const std::vector<std::pair<int, std::string>>& at = {},
                       std::vector<std::array<int32_t, kMixFields>>* mix_out = nullptr) {
        const std::string src = mu_cart("    " + mu_call(text.c_str()) + "\n", "", at);
        if (!mix_out) return mu_run(src, ticks);
        load(src, 1);
        MuTape tp;
        tp.music.push_back({});
        mix_out->assign(size_t(ticks + 1), {});
        for (int t = 1; t <= ticks; ++t) {
            ec_tick(0);
            const int n = ec_audio_count(), mf = ec_audio_music();
            const int32_t* q = ec_audio_ptr();
            std::vector<MuRec> mr;
            for (int r = mf; r < n; ++r) mr.push_back({q[r * 5], q[r * 5 + 1], q[r * 5 + 2], q[r * 5 + 3], q[r * 5 + 4]});
            tp.music.push_back(std::move(mr));
            const int32_t* mx = ec_audio_mix();
            for (int k = 0; k < kMixFields; ++k) (*mix_out)[size_t(t)][size_t(k)] = mx[k];
        }
        return tp;
    };
    const std::string rows =
        "lead   0.2.4.2.0.2.4.7.\nbass   r.r.t.r.r.f.r.o.\narp    2...............\ndrums  1.4.2.4.1.4.2.4.\nchords 0\n";
    const std::string plain = "tune mx0 tps 5 key C mode major lead saw 7\n" + rows;
    std::vector<std::array<int32_t, kMixFields>> mix_plain;
    const MuTape tp_plain = run_mix(plain, 48, {}, &mix_plain);
    bool all_zero = true, no_mix_bits = true;
    for (size_t t = 1; t < mix_plain.size(); ++t)
        for (int v : mix_plain[t]) if (v != 0) all_zero = false;
    for (size_t t = 1; t < tp_plain.music.size(); ++t)
        for (const MuRec& r : tp_plain.music[t]) if (r[0] & (kAudioPad | kAudioMixLaneMask)) no_mix_bits = false;
    check(all_zero, "dry tune without pad/reverb/glue/duck: ec_audio_mix() is all zero on every tick");
    check(no_mix_bits, "dry tune without pad/reverb/glue/duck: zero pad and mix-lane bits emitted");

    // S3: pad lane (default triangle 6, chord 'c' emits 3 triad notes in octave 3-4 with kAudioPad)
    const std::string with_pad = "tune mx1 tps 5 key C mode major lead saw 7 pad triangle 6\npad    c...............\n" + rows;
    const MuTape tp_pad = run_mix(with_pad, 24);
    int pad_cnt = 0;
    bool pad_ok = true;
    for (const MuRec& r : tp_pad.music[1]) {
        if (r[0] & kAudioPad) {
            ++pad_cnt;
            if ((r[0] & 7) != 2 || r[4] != 6 || r[1] < 120 || r[1] > 420) pad_ok = false;
        }
    }
    check(pad_cnt == 3 && pad_ok, "pad c: emits 3 triad triangle@6 notes in octave 3-4 with kAudioPad (got " + std::to_string(pad_cnt) + ")");
    const MuTape tp_pad_mute = run_mix(with_pad, 24, {{1, "music_lane(4, 0);"}});
    int muted_pads = 0;
    for (size_t t = 2; t < tp_pad_mute.music.size(); ++t)
        for (const MuRec& r : tp_pad_mute.music[t]) if (r[0] & kAudioPad) ++muted_pads;
    check(muted_pads == 0, "music_lane(4, 0) mutes pad lane cleanly");

    // S4 + S5: reverb, default sends, explicit send override, glue preset, duck + kick trigger counter
    const std::string full =
        "tune mx2 tps 5 key C mode major lead saw 7 pad triangle 6\n"
        "reverb 9 6 7\n"
        "send arp 8\n"
        "glue warm 12\n"
        "duck 10 160\n"
        "pad    c...............\n" + rows;
    std::vector<std::array<int32_t, kMixFields>> mix_full;
    const MuTape tp_full = run_mix(full, 48, {}, &mix_full);
    const auto& m1 = mix_full[1];
    check(m1[0] == 9 && m1[1] == 6 && m1[2] == 7, "reverb 9 6 7 reflected in ec_audio_mix()[0..2]");
    check(m1[3] == 5 && m1[4] == 0 && m1[5] == 8 && m1[6] == 10 && m1[7] == 2,
          "default sends lead=5 bass=0 pad=10 drums=2 and explicit arp=8 override");
    check(m1[8] == 2 && m1[9] == 12 && m1[11] == 10 && m1[12] == 160, "glue warm 12 and duck 10 160 in ec_audio_mix()");
    check(m1[13] >= 1 && mix_full[48][13] > m1[13], "kick trigger counter increments on kick hits");
    int seen_ml = 0;
    for (const MuRec& r : tp_full.music[1]) seen_ml |= (1 << ((r[0] & kAudioMixLaneMask) >> kAudioMixLaneShift));
    check((seen_ml & (1 << 4)) && (seen_ml & (1 << 5)), "pad (4) and kick (5) mix-lane bits tagged when mix active");

    // Reset clears both ec_audio_filters() and ec_audio_mix() tables.
    ec_reset();
    {
        const int32_t* fl = ec_audio_filters();
        const int32_t* mx = ec_audio_mix();
        bool fl_zero = true, mx_zero = true;
        for (int i = 0; i < ember::console::kFilterLanes * ember::console::kFilterFields; ++i)
            if (fl[i] != 0) fl_zero = false;
        for (int i = 0; i < kMixFields; ++i)
            if (mx[i] != 0) mx_zero = false;
        check(fl_zero && mx_zero, "ec_reset zeroes ec_audio_filters() and ec_audio_mix()");
    }

    // A section's reverb line preserves inherited explicit sends from the main tune while still letting the section override them.
    const std::string sec_rev =
        "tune mxsec tps 5 key C mode major lead saw 7 pad triangle 6\n"
        "reverb 9 6 7\n"
        "send lead 0\n"
        "send pad 14\n"
        "pad    c...............\n" + rows +
        "section b\n"
        "reverb 10 5 6\n"
        "send arp 12\n"
        "order b\n";
    std::vector<std::array<int32_t, kMixFields>> mix_sec;
    run_mix(sec_rev, 8, {}, &mix_sec);
    const auto& ms1 = mix_sec[1];
    check(ms1[0] == 10 && ms1[1] == 5 && ms1[2] == 6, "section reverb 10 5 6 applied");
    check(ms1[3] == 0 && ms1[4] == 0 && ms1[5] == 12 && ms1[6] == 14 && ms1[7] == 2,
          "section reverb inherits main send lead=0 and pad=14, overrides arp=12, defaults bass=0 drums=2");

    // Validation rejects bad pad/reverb/send/glue/duck lines
    auto reject = [&](const std::string& body, const char* what) {
        const std::string src = mu_cart("    " + mu_call(body.c_str()) + "\n", "", {});
        ec_log_clear();
        const int rc = load(src, 1);
        const std::string lg(ec_log_ptr(), size_t(ec_log_len()));
        check(rc == 0 && lg.find("music:") != std::string::npos, std::string("reject ") + what + " (got: " + lg + ")");
        ec_log_clear();
    };
    reject("tune b1 pad bogus\nchords 0\n", "bad pad wave");
    reject("tune b2\nreverb 20 5 5\nchords 0\n", "reverb out of range");
    reject("tune b3\nsend kick 5\nchords 0\n", "bad send lane");
    reject("tune b4\nglue mega\nchords 0\n", "bad glue preset");
    reject("tune b5\nduck 10 5\nchords 0\n", "duck release < 20");
}

static void sec_music_filters() {
    section(48, "music filters: filter lines, lane bits, ec_audio_filters, music_filter, the bass wave");
    using ember::console::kAudioLaneMask;
    using ember::console::kAudioLaneShift;
    auto run_text = [&](const std::string& text, int ticks, const std::vector<std::pair<int, std::string>>& at = {}) {
        return mu_run(mu_cart("    " + mu_call(text.c_str()) + "\n", "", at), ticks);
    };
    auto lane_of = [](const MuRec& r) { return (r[0] & kAudioLaneMask) >> kAudioLaneShift; };
    auto lanes_seen = [&](const MuTape& tp, int from, int to) {   // bit set per lane + 1 seen in the music records of the ticks
        int m = 0;
        for (int t = from; t <= to && t < int(tp.music.size()); ++t)
            for (const MuRec& r : tp.music[size_t(t)]) m |= 1 << lane_of(r);
        return m;
    };
    const std::string rows =
        "lead   0.2.4.2.0.2.4.7.\nbass   r.r.t.r.r.f.r.o.\narp    2...............\ndrums  5.5.5.5.5.5.5.5.\nchords 0\n";
    const std::string plain = "tune f1 tps 5 key A mode minor lead saw 7\n" + rows;
    const std::string flt = "tune f1 tps 5 key A mode minor lead saw 7\nfilter lead howl cut 1800 res 6 env 8 dec 220 key 6\n"
                            "filter bass squelch cut 300 res 11 env 10 dec 160 drive 4\n" + rows;
    const MuTape p = run_text(plain, 96), f = run_text(flt, 96);
    // control: a tune without a filter line has no lane bits and an all-zero table, on every tick
    check(lanes_seen(p, 1, 96) == 1, "no filter line: no record carries lane bits");
    bool zero = true;
    for (const auto& row : p.flt) for (int v : row) if (v != 0) zero = false;
    check(zero, "no filter line: ec_audio_filters() is all zero on every tick");
    // the filtered tune: lead and bass records carry lane 1 and 2, the arpeggio and drums none, and the sound records are otherwise identical
    check(lanes_seen(f, 1, 96) == ((1 << 0) | (1 << 1) | (1 << 2)), "filter lead + bass: records of lane 1 and 2 and plain ones (lanes seen mask " + std::to_string(lanes_seen(f, 1, 96)) + ")");
    bool same_sound = true;
    for (size_t t = 1; t < p.music.size() && t < f.music.size(); ++t) {
        if (p.music[t].size() != f.music[t].size()) { same_sound = false; break; }
        for (size_t i = 0; i < p.music[t].size(); ++i) {
            MuRec a = p.music[t][i], b = f.music[t][i];
            b[0] &= ~kAudioLaneMask;
            if (a != b) same_sound = false;
        }
    }
    check(same_sound, "the filtered tune's records equal the plain tune's once the lane bits are masked: the sequencer is untouched");
    bool lead_ok = true, bass_ok = true;
    for (size_t t = 1; t < f.music.size(); ++t)
        for (const MuRec& r : f.music[t]) {
            const int w = r[0] & 7;
            if (w == 3 && r[4] == 7 && lane_of(r) != 1) lead_ok = false;   // saw 7: the lead
            if (w == 2 && r[4] == 12 && lane_of(r) != 0) bass_ok = false;   // the kick (triangle 12) is dry
            if (w == 2 && r[4] == 10 && lane_of(r) != 2) bass_ok = false;   // the bass (triangle 10) is lane 2
        }
    check(lead_ok && bass_ok, "the lead's records carry lane 1; the kick and the arpeggio carry none");
    const auto& row0 = f.flt[1];
    check(row0[0] == 1 && row0[1] == 1800 && row0[2] == 6 && row0[3] == 8 && row0[4] == 220 && row0[5] == 0 && row0[6] == 6,
          "ec_audio_filters row 0 = howl cut 1800 res 6 env 8 dec 220 drive 0 key 6");
    check(row0[8] == 8 && row0[9] == 300 && row0[10] == 11 && row0[11] == 10 && row0[12] == 160 && row0[13] == 4 && row0[14] == 0,
          "ec_audio_filters row 1 = squelch cut 300 res 11 env 10 dec 160 drive 4 key 0");
    bool arp_zero = true;
    for (size_t t = 1; t < f.flt.size(); ++t) for (int k = 16; k < 24; ++k) if (f.flt[t][size_t(k)] != 0) arp_zero = false;
    check(arp_zero, "no filter on the arpeggio: its row stays zero");
    // the bass wave: `bass saw 9` changes the bass records' wave and volume (the control above is triangle 10)
    const MuTape bs = run_text("tune f2 tps 5 key A mode minor lead saw 7 bass saw 9\n" + rows, 48);
    const MuTape bt = run_text("tune f2 tps 5 key A mode minor lead saw 7\n" + rows, 48);
    auto bass_rec = [&](const MuTape& tp) { for (const MuRec& r : tp.music[1]) if (r[1] < 200 && (r[0] & 7) != 4 && r[4] >= 8) return r; return MuRec{-1, 0, 0, 0, 0}; };
    check(bass_rec(bs)[0] == 3 && bass_rec(bs)[4] == 9, "bass saw 9: the bass note is wave 3 volume 9");
    check(bass_rec(bt)[0] == 2 && bass_rec(bt)[4] == 10, "no bass word: the bass note is triangle volume 10, as it always was");
    // the fallback: a filtered bass carries the sound it has while its filter is not running (field 0 bits 24-30); default triangle 10,
    // the bass before filters; only when it differs from the filtered bass's own wave and volume
    {
        using ember::console::kAudioDryMask;
        using ember::console::kAudioDryShift;
        using ember::console::kAudioDryVolShift;
        const std::string head0 = "tune f4 tps 5 key A mode minor lead saw 7";
        const MuTape old = run_text(head0 + "\n" + rows, 96);                                         // triangle 10, no filter: the old bass
        const MuTape sf = run_text(head0 + " bass saw 9\nfilter bass squelch cut 300 res 11\n" + rows, 96);
        const MuTape sq = run_text(head0 + " bass saw 9\nfallback square 6\nfilter bass squelch cut 300 res 11\n" + rows, 96);
        const MuTape tf = run_text(head0 + "\nfilter bass squelch cut 300 res 11\n" + rows, 96);      // triangle 10 filtered: nothing to fall back from
        const MuTape sn = run_text(head0 + " bass saw 9\n" + rows, 96);                                // saw 9 with no filter: plain
        auto dry_wave = [](const MuRec& r) { return ((r[0] >> kAudioDryShift) & 7) - 1; };
        auto dry_vol = [](const MuRec& r) { return (r[0] >> kAudioDryVolShift) & 15; };
        bool all = true, rest = true, any = false;
        int dw_sq = -2, dv_sq = -1;
        for (size_t t = 1; t < old.music.size() && t < sf.music.size(); ++t) {
            if (old.music[t].size() != sf.music[t].size()) { all = false; break; }
            for (size_t i = 0; i < old.music[t].size(); ++i) {
                const MuRec& o = old.music[t][i];
                const MuRec& n = sf.music[t][i];
                if (lane_of(n) == 2) {   // the bass: saw 9 with the lane bits, and the old triangle 10 as its fallback
                    any = true;
                    if ((n[0] & 7) != 3 || n[4] != 9 || dry_wave(n) != (o[0] & 7) || dry_vol(n) != o[4] || n[1] != o[1] || n[2] != o[2] || n[3] != o[3]) all = false;
                } else {
                    MuRec m = n; m[0] &= ~kAudioLaneMask;
                    if (m != o) rest = false;
                }
            }
        }
        check(any && all, "bass saw 9 + a bass filter: each bass record is saw 9 on lane 2 with the old triangle 10 as its fallback");
        check(rest, "the other records of that tune are the old tune's");
        for (size_t t = 1; t < sq.music.size(); ++t) for (const MuRec& r : sq.music[t]) if (lane_of(r) == 2) { dw_sq = dry_wave(r); dv_sq = dry_vol(r); }
        check(dw_sq == 0 && dv_sq == 6, "fallback square 6: the bass record's fallback is wave 0 volume 6 (got " + std::to_string(dw_sq) + " " + std::to_string(dv_sq) + ")");
        bool none_tf = true, none_sn = true;
        for (size_t t = 1; t < tf.music.size(); ++t) for (const MuRec& r : tf.music[t]) if (r[0] & kAudioDryMask) none_tf = false;
        for (size_t t = 1; t < sn.music.size(); ++t) for (const MuRec& r : sn.music[t]) if (r[0] & (kAudioDryMask | kAudioLaneMask)) none_sn = false;
        check(none_tf, "a filtered triangle 10 bass has no fallback bits (it is its own fallback)");
        check(none_sn, "saw 9 with no filter line: no lane and no fallback bits");
        // the scaled volume: music_volume and music_lane scale the fallback as they scale the record's own volume
        const MuTape lv = run_text(head0 + " bass saw 9\nfilter bass squelch cut 300 res 11\n" + rows, 96, {{3, "music_lane(1, 8);"}});
        const MuTape lo = run_text(head0 + "\n" + rows, 96, {{3, "music_lane(1, 8);"}});
        bool scaled = true; int checked = 0;
        for (size_t t = 4; t < lv.music.size() && t < lo.music.size(); ++t)
            for (size_t i = 0; i < lv.music[t].size() && i < lo.music[t].size(); ++i)
                if (lane_of(lv.music[t][i]) == 2) { ++checked; if (dry_vol(lv.music[t][i]) != lo.music[t][i][4]) scaled = false; }
        check(checked > 0 && scaled, "music_lane scales the fallback volume like the old bass's volume (" + std::to_string(checked) + " notes)");
        // a section may say its own
        const MuTape ss = run_text(head0 + " bass saw 9\nfilter bass squelch cut 300 res 11\n" + rows +
                                       "section b tps 5\nfallback pulse 5\n" + rows + "order main:1 b:1\n", 220);
        std::set<int> waves;
        for (size_t t = 1; t < ss.music.size(); ++t) for (const MuRec& r : ss.music[t]) if (lane_of(r) == 2) waves.insert(dry_wave(r) * 100 + dry_vol(r));
        check(waves.count(2 * 100 + 10) == 1 && waves.count(1 * 100 + 5) == 1 && waves.size() == 2, "section b: its own fallback (pulse 5), the tune's (triangle 10) in main");
    }
    // sections inherit the filter line and may override it (off included)
    const std::string sec = "tune f3 tps 5 key A mode minor lead saw 7\nfilter lead prism cut 900 res 4\n" + rows +
                            "section b tps 5\nfilter lead off\nfilter bass cascade cut 200 res 3\n" + rows + "order main:1 b:1\n";
    const MuTape sc = run_text(sec, 220);
    check(sc.flt[1][0] == 6 && sc.flt[1][1] == 900 && sc.flt[1][8] == 0, "main: the lead has prism cut 900, the bass none");
    int tb = -1;
    for (int t = 20; t < 220 && tb < 0; ++t) if (sc.flt[size_t(t)][0] == 0 && sc.flt[size_t(t)][8] == 4) tb = t;
    check(tb > 0, "section b: the lead filter is off and the bass has cascade (tick " + std::to_string(tb) + ")");
    check(tb > 0 && sc.flt[size_t(tb)][9] == 200 && sc.flt[size_t(tb)][10] == 3, "section b: cascade cut 200 res 3");
    // bad lines are rejected whole, with one log line, and the music that played goes on
    auto rejects = [&](const std::string& line, const char* what) {
        const MuTape r = run_text("tune bad tps 5 lead saw 7\n" + line + "\n" + rows, 8);
        const auto lg = mu_log();
        bool logged = false;
        for (const auto& l : lg) if (l.find("music:") != std::string::npos) logged = true;
        bool silent = true;
        for (size_t t = 1; t < r.music.size(); ++t) if (!r.music[t].empty()) silent = false;
        check(logged && silent, std::string("rejected: ") + what);
    };
    rejects("filter drums howl", "a filter on the drums");
    rejects("filter lead gizmo", "an unknown type");
    rejects("filter lead howl res 16", "res 16");
    rejects("filter lead howl cut 19", "cut 19");
    rejects("filter lead howl cut 20001", "cut 20001");
    rejects("filter lead howl dec 0", "dec 0");
    rejects("filter lead howl wobble 3", "an unknown word");
    rejects("filter lead howl cut", "a word without a value");
    rejects("filter lead howl\nfilter lead prism", "a second filter line for the lane");
    rejects("filter lead howl cut 100 res 1 env 2 dec 3 drive 4 key 5 x", "17 words");
    rejects("fallback gizmo", "fallback with an unknown wave");
    rejects("fallback saw 16", "fallback volume 16");
    rejects("fallback", "fallback without a wave");
    rejects("fallback saw 6 3", "fallback with a third word");
    rejects("fallback saw 6\nfallback saw 7", "a second fallback line");
    // music_filter: the game's hand on a lane
    const MuTape o = run_text(flt, 140, {{20, "music_filter(1, 600, 12);"}, {60, "music_filter(1, 0, 0);"}, {100, "music_filter(1, -1, 0);"}});
    check(o.flt[19][9] == 300 && o.flt[19][10] == 11, "before music_filter the bass has the tune's own cutoff and resonance");
    check(o.flt[21][8] == 8 && o.flt[21][9] == 600 && o.flt[21][10] == 12 && o.flt[21][11] == 10 && o.flt[21][13] == 4,
          "music_filter(1, 600, 12): cut 600 res 12, the tune's type, envelope and drive stay");
    bool bass_dry = true, bass_seen = false;
    for (int t = 62; t < 98; ++t) for (const MuRec& r : o.music[size_t(t)]) if ((r[0] & 7) == 2 && r[1] < 200) { bass_seen = true; if (lane_of(r) != 0) bass_dry = false; }
    check(o.flt[62][8] == 0 && bass_seen && bass_dry, "music_filter(1, 0, 0): the bass filter is off, its records carry no lane bits");
    check(o.flt[102][8] == 8 && o.flt[102][9] == 300, "music_filter(1, -1, 0) gives the lane back to the tune's own line");
    // the override is the cutoff and resonance only: a section change brings the section's own type, envelope and drive
    const std::string two = "tune f1 tps 5 key A mode minor lead saw 7\nfilter bass squelch cut 300 res 11 env 10 dec 160 drive 4\n" + rows +
                            "section b\nfilter bass cascade cut 200 res 3 env 2 dec 90\n" + rows + "order main:1 b:1\n";
    const MuTape sx = run_text(two, 200, {{20, "music_filter(1, 600, 12);"}, {120, "music_filter(1, -1, 0);"}});
    check(sx.flt[70][8] == 8 && sx.flt[70][9] == 600 && sx.flt[70][11] == 10, "music_filter before the section change: main's squelch at 600");
    check(sx.flt[90][8] == 4 && sx.flt[90][9] == 600 && sx.flt[90][10] == 12 && sx.flt[90][11] == 2 && sx.flt[90][12] == 90 && sx.flt[90][13] == 0,
          "after it: section b's cascade, envelope and drive, still at the game's 600 and 12");
    check(sx.flt[125][8] == 4 && sx.flt[125][9] == 200 && sx.flt[125][10] == 3, "given back: section b's own cutoff and resonance");
    // lane 0 (the lead) and lane -1 (all), and a plain tune given a filter by the game
    const MuTape g = run_text(plain, 40, {{5, "music_filter(0, 1200, 9);"}});
    check(g.flt[6][0] == 1 && g.flt[6][1] == 1200 && g.flt[6][2] == 9 && (lanes_seen(g, 7, 40) & (1 << 1)), "a plain tune: music_filter(0, 1200, 9) gives the lead a howl");
    // a new tune clears the game's override; stop clears the table
    const MuTape st = run_text(flt, 60, {{10, "music_filter(1, 0, 0);"}, {20, "music_stop();"}});
    check(st.flt[10][8] == 0 && st.flt[25][0] == 0 && st.flt[25][8] == 0, "music_stop(): the table is zero");
    // the cue tune's own filters
    const MuTape cu = mu_run(mu_cart("    music(" + mu_lit(plain) + ");\n", "", {{8, "music_cue(" + mu_lit(flt) + ", 0);"}}), 60);
    check(cu.flt[9][0] == 1 || cu.flt[10][0] == 1, "a cue tune with a filter line shows its filters while it plays");
}
static void sec_music_slides() {
    section(48, "music slides: ~ and glide (plan_MUSIC_SLIDE T3, T5, T12)");
    constexpr int H = kAudioHold, S = kAudioSlide;
    auto lead_recs = [](const MuTape& tp, int to) {   // (tick, record) of the lead's wave-0..3 records, all of them here
        std::vector<std::pair<int, MuRec>> v;
        for (int t = 1; t <= to && t < int(tp.music.size()); ++t)
            for (const MuRec& r : tp.music[size_t(t)]) v.push_back({t, r});
        return v;
    };
    auto run_text = [&](const std::string& text, int ticks) { return mu_run(mu_cart("    " + mu_call(text.c_str()) + "\n", "", {}), ticks); };
    // ---- T3: the hand-checked 2-bar list. tps 6, E phrygian, square 6, glide 50
    const std::string slur = "tune sl tps 6 key E mode phrygian lead square 6 glide 50\nlead   0.....~4...1.0.-|--3.5..~8.......\nchords 01\n";
    const std::string plain = "tune sl tps 6 key E mode phrygian lead square 6 glide 50\nlead   0......4...1.0.-|--3.5...8.......\nchords 01\n";
    const MuTape a = run_text(slur, 200), b = run_text(plain, 200);
    const auto ra = lead_recs(a, 200), rb = lead_recs(b, 200);
    const std::vector<std::pair<int, MuRec>> want = {
        {1, {H, 330, 330, 680, 6}},
        {43, {S | (50 << kAudioGlideShift), 330, 494, 380, 6}},
        {67, {0, 349, 349, 180, 6}},
        {79, {0, 330, 330, 180, 6}},
        {109, {0, 440, 440, 180, 6}},
        {121, {H, 524, 524, 380, 6}},
        {145, {S | (50 << kAudioGlideShift), 524, 699, 780, 6}},
        {193, {H, 330, 330, 680, 6}},
    };
    check(ra == want, "slide records: HOLD on the notes slurred onward, SLIDE with f0 = the previous pitch and glide 50 on the notes they slur into (" + std::to_string(ra.size()) + " records)");
    bool same = ra.size() == rb.size();
    for (size_t i = 0; same && i < ra.size(); ++i)
        same = ra[i].first == rb[i].first && ra[i].second[3] == rb[i].second[3] && ra[i].second[4] == rb[i].second[4] &&
               rb[i].second[0] == 0 && rb[i].second[1] == rb[i].second[2] && ra[i].second[2] == rb[i].second[2];
    check(same, "the same tune with ~ written as . has the same ticks, f1, ms and vol, with flags 0 and f0 == f1");
    // ---- a tie (~ into the same degree) is a SLIDE with f0 == f1; the loop wrap slurs the row's last step into its first
    {
        const MuTape tie = run_text("tune ti tps 6\nlead   7......~7.......\nchords 0\n", 200);
        const auto rt = lead_recs(tie, 200);
        check(rt.size() >= 3 && (rt[0].second[0] & kAudioHold) && !(rt[0].second[0] & kAudioSlide), "a tie: the first onset is HOLD only");
        check(rt.size() >= 3 && (rt[1].second[0] & kAudioSlide) && rt[1].second[1] == rt[1].second[2], "a tie: the second onset is a SLIDE with f0 == f1");
        const MuTape wrap = run_text("tune wr tps 6\nlead   0..............~\nchords 0\n", 300);
        const auto rw = lead_recs(wrap, 300);
        check(rw.size() >= 3 && rw[0].second[0] == H && rw[1].second[0] == (H | S | (60 << kAudioGlideShift)) && rw[1].second[1] == rw[1].second[2],
              "a ~ at the row's end slurs into the row's first step on the loop (a 60 ms default glide, a 16-step note at tps 6 is 1580 ms)");
    }
    // ---- the 2-second limit: 16 steps at tps 8 is 2,113 ms unclamped, so it cannot slur onward; the same at tps 6 can
    {
        const MuTape slow = run_text("tune s8 tps 8\nlead   0..............~\nchords 0\n", 500);
        const auto r8 = lead_recs(slow, 500);
        check(r8.size() >= 2 && r8[0].second[0] == 0 && r8[1].second[0] == 0 && r8[0].second[3] == 2000,
              "a 2,113 ms note gets no HOLD and no SLIDE after it: a plain note change (ms clamped to 2000)");
    }
    // ---- sections inherit glide, and may override it
    {
        const std::string t = "tune sg tps 6 glide 80\nlead   0.~4............\nchords 0\nsection b\nlead   0.~5............\nsection c glide 20\nlead   0.~6............\n";
        const MuTape m = mu_run(mu_cart("    " + mu_call(t.c_str()) + "\n    music_section(\"b\", 0);\n", "", {{100, "music_section(\"c\", 0);"}}), 200);
        std::vector<int> glides;
        for (int tk = 1; tk <= 200; ++tk)
            for (const MuRec& r : m.music[size_t(tk)])
                if (r[0] & S) glides.push_back((r[0] >> kAudioGlideShift) & 1023);
        check(!glides.empty() && glides.front() == 80 && glides.back() == 20, "a section starts from the main glide (80) and its own glide word overrides it (20)");
    }
    // ---- T5: the rejects, exact lines
    {
        struct Rej { const char* what; std::string text; const char* line; };
        const std::string head = "tune a\n";
        const std::vector<Rej> cases = {
            {"glide 1001", "tune a glide 1001\nchords 0\n", "line 1: glide must be 0..1000 (milliseconds a slide takes)"},
            {"glide of 5 digits", "tune a glide 12345\nchords 0\n", "line 1: glide must be 0..1000 (milliseconds a slide takes)"},
            {"glide with no value", "tune a glide\nchords 0\n", "line 1: a header word needs a value"},
            {"a section glide 2000", "tune a\nchords 0\nsection b glide 2000\n", "line 3: glide must be 0..1000 (milliseconds a slide takes)"},
            {"~ at the row start", head + "lead   ~...............\nchords 0\n", "lead, bar 1 step 1: '~' must follow a note or its holds (it slurs that note into the next)"},
            {"~ after a rest", head + "lead   0.-~4...........\nchords 0\n", "lead, bar 1 step 4: '~' must follow a note or its holds (it slurs that note into the next)"},
            {"~~", head + "lead   0.~~4...........\nchords 0\n", "lead, bar 1 step 3: '~' must come right before a note (the note it slides into)"},
            {"~ before a hold", head + "lead   0.~.4...........\nchords 0\n", "lead, bar 1 step 3: '~' must come right before a note (the note it slides into)"},
            {"~ before a rest", head + "lead   0.~-4...........\nchords 0\n", "lead, bar 1 step 3: '~' must come right before a note (the note it slides into)"},
            {"~ at the end before a rest first step", head + "lead   -0.............~\nchords 0\n", "lead, bar 1 step 16: '~' must come right before a note (the note it slides into)"},
            {"~ after the next bar's first hold", "tune a\nlead   0...............|.~..............\nchords 00\n", "lead, bar 2 step 2: '~' must follow a note or its holds (it slurs that note into the next)"},
            {"~ right after the bar-1 note", "tune a\nlead   0..............~|~...............\nchords 00\n", "lead, bar 1 step 16: '~' must come right before a note (the note it slides into)"},
            {"~ in the bass", head + "bass   r.~.............\nchords 0\n", "bass, bar 1 step 3: '~' is not a bass note (use r, t, f, o, . or -)"},
            {"~ in the arp", head + "arp    2.~.............\nchords 0\n", "arp, bar 1 step 3: '~' is not an arpeggio code (use 2, 3, 4, . or -)"},
            {"~ in the drums", head + "drums  1.~.............\nchords 0\n", "drums, bar 1 step 3: '~' is not a drum code (use 1-7, . or 0)"},
            {"~ in a section's lead", "tune a\nchords 0\nsection b\nlead   0.~.............\n", "section b lead, bar 1 step 3: '~' must come right before a note (the note it slides into)"},
        };
        for (const Rej& c : cases) {
            const std::string src = "@entry\nfn boot() -> i64 {\n    save(0, music(r\"\"\"" + c.text + "\"\"\"));\n    return 1;\n}\n\n@on_tick\nfn tick() { }\n";
            cold_start_defaults();
            const int rc = load(src, 1);
            std::vector<std::string> music_lines;
            for (const std::string& l : mu_log()) if (l.compare(0, 7, "music: ") == 0) music_lines.push_back(l);
            const std::string what = std::string("slide reject '") + c.what + "'";
            check(rc == 0, what + ": the cart loads");
            check(music_lines.size() == 1 && music_lines[0] == std::string("music: ") + c.line && ec_saves()[0] == 0,
                  what + ": one log line '" + c.line + "', returns 0 (got " + (music_lines.empty() ? std::string("none") : music_lines[0]) + ")");
        }
    }
    cold_start_defaults();
}

static void sec_music(const std::string& ember_src, const std::string& home_src, const std::string& warm_src) {
    section(36, "the music sequencer, natives 42-47");
    const auto mu_t0 = std::chrono::steady_clock::now();
    // ---- 1. the 22 pinned tunes, music() in @entry and every tick
    {
        std::string pinned = mu_file("pinned.txt");
        int n = 0;
        size_t i = 0;
        while (i < pinned.size()) {
            size_t e = pinned.find('\n', i);
            if (e == std::string::npos) e = pinned.size();
            const std::string line = pinned.substr(i, e - i);
            i = e + 1;
            if (line.empty() || line[0] == '#') continue;
            const size_t sp = line.find(' ');
            const std::string name = line.substr(0, sp);
            const uint32_t want = uint32_t(std::strtoul(line.c_str() + sp + 1, nullptr, 16));
            const std::string text = mu_file(name + ".tune");
            const MuTape a = mu_run(mu_cart("    " + mu_call(text.c_str()) + "\n", "", {}), 3600);
            const MuTape b = mu_run(mu_cart("", "    " + mu_call(text.c_str()) + "\n", {}), 3600);
            check(mu_hash(a) == want, "tune " + name + ": music() in @entry plays the pinned stream " + hx(want) + " (got " + hx(mu_hash(a)) + ")");
            check(mu_hash(b) == want, "tune " + name + ": music() every tick plays the pinned stream " + hx(want) + " too (got " + hx(mu_hash(b)) + ")");
            check(a.max_music <= 6 && b.max_music <= 6 && a.split_ok && b.split_ok, "tune " + name + ": at most 6 music records a tick, windows split");
            ++n;
        }
        check(n == 22, "pinned.txt lists 22 tunes (got " + std::to_string(n) + ")");
    }
    // ---- 2. the ragged texts: the exact log line, r == 0, no records; the accepted ones play
    {
        struct Ragged { const char* what; std::string text; const char* line; };   // line == nullptr: accepted
        const std::string row16 = "0...............";
        const std::string head = "tune a\n";
        auto longword = [](int n) { return std::string(size_t(n), '9'); };
        std::string words18 = "tune a";
        for (int k = 0; k < 16; ++k) words18 += " tps";
        const std::vector<Ragged> cases = {
            {"canonical", head + "lead   " + row16 + "\nchords 0\n", nullptr},
            {"CRLF, tabs, blank lines", "tune a\r\n\r\n\tlead\t" + row16 + "\r\n\r\n  chords 0\r\n", nullptr},
            {"no lane labels", head + row16 + "\nchords 0\n", "line 2: a line must start with lead, bass, arp, drums or chords"},
            {"a row one short", head + "lead   " + row16.substr(1) + "\nchords 0\n", "lead: the row has 15 characters, need 16 for 1 bar"},
            {"tps with no value", "tune a tps\nchords 0\n", "line 1: a header word needs a value"},
            {"lead with no volume", "tune a lead pulse\nchords 0\n", "line 1: lead needs a wave (square pulse triangle saw) and a volume 1..15"},
            {"lead 4 7", "tune a lead 4 7\nchords 0\n", "line 1: lead needs a wave (square pulse triangle saw) and a volume 1..15"},
            {"lead volume 20", "tune a lead pulse 20\nchords 0\n", "line 1: lead needs a wave (square pulse triangle saw) and a volume 1..15"},
            {"header only", "tune a\n", "chords is missing (one digit 0-6 per bar)"},
            {"empty", "", "empty tune"},
            {"blank lines only", "\n \t\r\n\n", "empty tune"},
            {"an extra line", "tune a\nchords 0\ntempo 5\n", "line 3: a line must start with lead, bass, arp, drums or chords"},
            {"tps 99", "tune a tps 99\nchords 0\n", "line 1: tps must be 2..30 (ticks per step; 10 = 90 bpm)"},
            {"tps 1", "tune a tps 1\nchords 0\n", "line 1: tps must be 2..30 (ticks per step; 10 = 90 bpm)"},
            {"tps of 12 digits", "tune a tps " + longword(12) + "\nchords 0\n", "line 1: tps must be 2..30 (ticks per step; 10 = 90 bpm)"},
            {"key 15", "tune a key 15\nchords 0\n", "line 1: key must be C C# D D# E F F# G G# A A# B (or 0..11)"},
            {"key of 12 digits", "tune a key " + longword(12) + "\nchords 0\n", "line 1: key must be C C# D D# E F F# G G# A A# B (or 0..11)"},
            {"mode 9", "tune a mode 9\nchords 0\n", "line 1: mode must be major dorian phrygian lydian mixolydian minor pentatonic minor_pentatonic (or 0..7)"},
            {"bass x", head + "bass   r..x............\nchords 0\n", "bass, bar 1 step 4: 'x' is not a bass note (use r, t, f, o, . or -)"},
            {"a UTF-8 letter in lead", head + "lead   0.\xc3\xa9" + "............\nchords 0\n", "lead, bar 1 step 3: byte 0xc3 is not a degree (use 0-9, a-e, ., ~ or -)"},
            {"chords 0x", "tune a\nchords 0x\n", "line 2: chords: bar 2: 'x' is not a chord (use 0-6)"},
            {"a UTF-8 letter in chords", "tune a\nchords 0\xc3\xa9\n", "line 2: chords: bar 2: byte 0xc3 is not a chord (use 0-6)"},
            {"a 240-character row", head + "lead   " + std::string(240, '.') + "\nchords 0\n", "line 2: lead: the row is longer than 8 bars"},
            {"tune Town", "tune Town\nchords 0\n", "line 1: the name must be a lowercase letter then up to 23 letters, digits or _"},
            {"a 25-character name", "tune " + std::string(25, 'a') + "\nchords 0\n", "line 1: the name must be a lowercase letter then up to 23 letters, digits or _"},
            {"song a", "song a\nchords 0\n", "line 1: the first line must start with 'tune <name>'"},
            {"speed 5", "tune a speed 5\nchords 0\n", "line 1: unknown header word (use tps, key, mode, lead, bass, glide)"},
            {"chords twice", "tune a\nchords 0\nchords 1\n", "line 3: chords is given twice"},
            {"a space in a row", head + "lead   0... ...........\nchords 0\n", "line 2: lead needs one row with no spaces"},
            {"9 chord digits", "tune a\nchords 012345601\n", "line 2: chords needs 1 to 8 digits, one per bar"},
            {"chord 7", "tune a\nchords 07\n", "line 2: chords: bar 2: '7' is not a chord (use 0-6)"},
            {"a bar separator replaced", head + "lead   0...............x0...............\nchords 00\n", "lead, bar 1: expected '|' between bars"},
            {"18 words on the header", words18 + " tps\n", "line 1: too many words on the line"},
            {"4097 bytes", "tune a\nchords 0\n" + std::string(4097 - 16, '\n'), "tune too large (max 4096 bytes)"},
            {"drums 8", head + "drums  8...............\nchords 0\n", "drums, bar 1 step 1: '8' is not a drum code (use 1-7, . or 0)"},
            {"arp 5", head + "arp    5...............\nchords 0\n", "arp, bar 1 step 1: '5' is not an arpeggio code (use 2, 3, 4, . or -)"},
            {"lead f", head + "lead   f...............\nchords 0\n", "lead, bar 1 step 1: 'f' is not a degree (use 0-9, a-e, ., ~ or -)"},
        };
        int bad_ok = 0;
        for (const Ragged& c : cases) {
            const std::string src = "@entry\nfn boot() -> i64 {\n    save(0, music(r\"\"\"" + c.text + "\"\"\"));\n    return 1;\n}\n\n@on_tick\nfn tick() { }\n";
            cold_start_defaults();
            const int rc = load(src, 1);
            const std::vector<std::string> lines = mu_log();
            std::vector<std::string> music_lines;
            for (const std::string& l : lines) if (l.compare(0, 7, "music: ") == 0) music_lines.push_back(l);
            MuTape tp;
            mu_take(tp, 0);
            for (int t = 1; t <= 60; ++t) { ec_tick(0); mu_take(tp, t); }
            const std::string what = std::string("ragged '") + c.what + "'";
            check(rc == 0, what + ": the cart loads");
            if (c.line == nullptr) {
                check(music_lines.empty() && ec_saves()[0] == 1, what + ": accepted (returns 1, no log line)");
                check(mu_count(tp, 1, 60) > 0, what + ": and plays");
            } else {
                const std::string want = std::string("music: ") + c.line;
                check(music_lines.size() == 1 && music_lines[0] == want && ec_saves()[0] == 0,
                      what + ": the one log line '" + want + "' and r == 0 (got " + (music_lines.empty() ? std::string("none") : music_lines[0]) + " / " + num(ec_saves()[0]) + ")");
                check(mu_count(tp, 0, 60) == 0, what + ": no music record");
                ++bad_ok;
            }
        }
        check(bad_ok == 35, "the ragged table has 35 rejected texts (got " + std::to_string(bad_ok) + ")");
        // a log line never holds a byte outside 0x20..0x7e
        cold_start_defaults();
        load("@entry\nfn boot() -> i64 {\n    save(0, music(r\"\"\"tune a\nlead   0.\xe2\x82\xac...........\nchords 0\n\"\"\"));\n    return 1;\n}\n", 1);
        {
            const std::vector<std::string> l = mu_log();
            bool ascii = true;
            for (const std::string& s : l) for (char c : s) if (uint8_t(c) < 0x20 || uint8_t(c) > 0x7e) ascii = false;
            check(ascii && !l.empty() && l[0] == "music: lead, bar 1 step 3: byte 0xe2 is not a degree (use 0-9, a-e, ., ~ or -)", "a high byte is echoed as byte 0xHH, so the log stays ASCII");
        }
    }
    // ---- 3. the bad-text ring (4 entries; emptied by a hot swap and a cold load)
    {
        auto bad = [](int k) { return mu_call(("tune a tps " + std::to_string(90 + k) + "\nchords 0\n").c_str()); };
        auto bad_cart = [&](int cycle) {   // calls bad text number (frame % cycle) every tick
            std::string every;
            for (int k = 0; k < cycle; ++k) every += "    if (frame() % " + std::to_string(cycle) + " == " + std::to_string(k) + ") { " + bad(k) + " }\n";
            return mu_cart("", every, {});
        };
        auto count_music_lines = [&](const std::string& src, int ticks) {
            cold_start_defaults();
            load(src, 1);
            int n = 0;
            for (int t = 1; t <= ticks; ++t) { ec_tick(0); for (const std::string& l : mu_log()) n += l.compare(0, 7, "music: ") == 0 ? 1 : 0; }
            return n;
        };
        check(count_music_lines(bad_cart(1), 20) == 1, "ring: one bad text called every tick logs once");
        check(count_music_lines(bad_cart(2), 20) == 2, "ring: two bad texts alternating log 2 lines");
        check(count_music_lines(bad_cart(4), 40) == 4, "ring: four bad texts cycling log 4 lines");
        check(count_music_lines(bad_cart(5), 20) == 20, "ring: five bad texts cycling log on every call (20 in 20 ticks)");
        const std::string once = mu_cart("", "    " + bad(0) + "\n", {});
        cold_start_defaults();
        load(once, 1);
        int n = 0;
        for (int t = 1; t <= 5; ++t) { ec_tick(0); n += int(mu_log().size()); }
        check(n == 1, "ring: the call is logged once");
        const int rcs = load(once, 0);
        for (int t = 1; t <= 5; ++t) { ec_tick(0); n += int(mu_log().size()); }
        check(rcs >= 0 && n == 2, "ring: a hot swap of the same source logs the text again once (total " + std::to_string(n) + ")");
        load(once, 1);
        for (int t = 1; t <= 5; ++t) { ec_tick(0); n += int(mu_log().size()); }
        check(n == 3, "ring: a cold load logs the text again once (total " + std::to_string(n) + ")");
    }
    // ---- 3b. the ring counter wraps harmlessly (it is unsigned: 2^32 is a multiple of 4)
    {
        auto bad = [](int k) { return mu_call(("tune a tps " + std::to_string(90 + k) + "\nchords 0\n").c_str()); };
        auto run_wrapped = [&](int cycle, int ticks, uint32_t start, int* lines) {
            std::string every = "    " + mu_call(kMuD) + "\n";
            for (int k = 0; k < cycle; ++k) every += "    if (frame() % " + std::to_string(cycle) + " == " + std::to_string(k) + ") { " + bad(k) + " }\n";
            const std::string src = mu_cart("", every, {});
            MuTape tp;
            cold_start_defaults();
            load(src, 1);
            ember::console::device().mu.ring_n = start;   // the slot counter only; the fill count stays 0
            *lines = 0;
            mu_take(tp, 0);
            for (int t = 1; t <= ticks; ++t) {
                ec_tick(0);
                mu_take(tp, t);
                for (const std::string& l : mu_log()) *lines += l.compare(0, 7, "music: ") == 0 ? 1 : 0;
            }
            return tp;
        };
        int l0 = 0, l1 = 0, l2 = 0;
        const MuTape clean = run_wrapped(4, 60, 0u, &l0);
        const MuTape wrapped = run_wrapped(4, 60, 0xFFFFFFFEu, &l1);
        const MuTape wrapped5 = run_wrapped(5, 60, 0xFFFFFFFFu, &l2);
        check(l0 == 4 && l1 == 4, "ring: four texts log 4 lines, from a fresh ring and across the counter's wrap (" + std::to_string(l0) + ", " + std::to_string(l1) + ")");
        check(l2 == 60, "ring: five texts log every call across the wrap (" + std::to_string(l2) + " in 60 ticks)");
        check(mu_hash(wrapped) == mu_hash(clean) && mu_hash(wrapped5) == mu_hash(clean), "ring: the music stream is unchanged across the counter's wrap");
    }
    // ---- 4. lifecycle (fixture carts; the hashes come from the in-cart player the sequencer replaced)
    {
        const std::string entry = mu_file("life_entry.ember"), frame_c = mu_file("life_frame.ember");
        const std::string frame_edit = mu_file("life_frame_edit.ember"), frame_cave = mu_file("life_frame_cave.ember");
        const std::string entry_reload = mu_file("life_entry_reload.ember"), broken = mu_file("life_broken.ember");
        const uint32_t base = 0x2fb99783u;
        // the same rows without the @on_reload call: the old rows keep playing
        std::string reload_tail = "\n@on_reload\nfn reloaded() {\n    tune_town();\n}\n";
        std::string edited_no_call = entry_reload;
        const size_t rt = edited_no_call.find(reload_tail);
        check(rt != std::string::npos, "life fixtures: life_entry_reload ends with its @on_reload call");
        if (rt != std::string::npos) edited_no_call.erase(rt, reload_tail.size());
        auto swap_at = [&](const std::string& a, const std::string& b, int flags, int* rc_out) {
            return mu_run(a, 3600, [&](int t, MuTape&) {
                if (t == 1800) {
                    const int rc = load(b, flags);
                    if (rc_out) *rc_out = rc;
                    check(rc != 0 || ec_audio_music() == ec_audio_count(), "a load window holds no music record (swap at 1800)");
                }
            });
        };
        check(mu_hash(mu_run(entry, 3600)) == base, "life: the town tune from @entry is the base stream 2fb99783");
        check(mu_hash(swap_at(entry, entry, 0, nullptr)) == base, "life: a hot swap of the same source (music() in @entry only) leaves the stream unchanged");
        check(mu_hash(swap_at(frame_c, frame_c, 0, nullptr)) == base, "life: a hot swap of the same source (music() every tick) leaves the stream unchanged");
        check(mu_hash(swap_at(frame_c, frame_edit, 0, nullptr)) == 0xc2e01887u, "life: edited rows, same name, called every tick: the new rows from the current step");
        check(mu_hash(swap_at(entry, entry_reload, 0, nullptr)) == 0xc2e01887u, "life: edited rows, the call in @on_reload: the new rows from the current step");
        check(mu_hash(swap_at(entry, edited_no_call, 0, nullptr)) == base, "life: edited rows and no call: the old rows keep playing");
        check(mu_hash(swap_at(frame_c, frame_cave, 0, nullptr)) == 0xa85a3b59u, "life: another name restarts at step 0");
        {
            int rc = 0;
            const uint32_t h = mu_hash(swap_at(entry, broken, 0, &rc));
            check(rc == -1 && h == base, "life: a failed compile leaves the music untouched (rc " + std::to_string(rc) + ")");
        }
        check(mu_hash(swap_at(entry, entry, 1, nullptr)) == 0xb03b8ba6u, "life: a cold load at 1800 stops the music, @entry starts it again");
        check(mu_hash(mu_run(entry, 3600, [&](int t, MuTape&) { if (t == 1800) { ec_reset(); check(ec_audio_music() == ec_audio_count(), "a reset window holds no music record"); } })) == 0xb03b8ba6u,
              "life: ec_reset at 1800 resets the music, @entry starts it again");
        {   // a hot swap whose @on_reload queues a tone: that record is the cart's, the music stream is unchanged
            const std::string rt_src = mu_file("life_reload_tone.ember");
            int swapped = -1, cart_in_window = -1;
            const MuTape tp = mu_run(entry, 3600, [&](int t, MuTape&) {
                if (t == 1800) { swapped = load(rt_src, 0); cart_in_window = ec_audio_music(); check(ec_audio_count() == 1 && ec_audio_music() == 1, "the @on_reload tone is the one cart record of its window"); }
            });
            check(swapped >= 0 && cart_in_window == 1 && mu_hash(tp) == base, "life: an @on_reload tone is a cart record and the music stream is the base stream");
        }
        {   // a trap at tick 100: no sequencer step, then ec_resume; the stream is the base stream minus that tick
            const std::string trap = mu_file("life_trap.ember");
            MuTape tp;
            cold_start_defaults();
            check(load(trap, 1) == 0, "life: the trap cart loads");
            mu_take(tp, 0);
            for (int t = 1; t <= 3600; ++t) {
                const int trc = ec_tick(0);
                mu_take(tp, t);
                if (t == 100) {
                    check(trc == 1 && ec_audio_music() == ec_audio_count() && tp.music[100].empty(), "life: the trapped tick returns 1 and runs no sequencer step");
                    ec_tick(0);
                    check(ec_audio_count() == 0, "life: ec_tick while trapped queues nothing");
                    check(ec_resume() == 0, "life: ec_resume returns 0");
                }
            }
            check(mu_hash(tp) == 0xd756425cu, "life: trap at tick 100 then resume: the step does not advance on the trap tick (stream d756425c)");
        }
        check(mu_hash(mu_run(mu_file("life_vol.ember"), 3600)) == 0x4b531766u, "life: music_volume(7) scales every music record (stream 4b531766)");
        {
            const MuTape tp = mu_run(mu_file("life_duck.ember"), 3600);
            check(mu_hash(tp) == 0xff0ab16fu, "life: music_duck(900) at tick 200: the arpeggio and drums rest 54 ticks (stream ff0ab16f)");
        }
        {
            cold_start_defaults();
            load(mu_file("life_stop.ember"), 1);
            std::vector<std::string> pos;
            MuTape tp;
            for (int t = 1; t <= 600; ++t) { ec_tick(0); mu_take(tp, t); for (const std::string& l : mu_log()) pos.push_back(l); }
            const std::vector<std::string> want = {"-1", "0", "0", "0", "1", "49", "-1"};
            check(pos == want, "life: music_pos at t1 -1, t2 0, t3 0, t11 0, t12 1, t499 49, t501 -1 (stopped)");
            check(mu_count(tp, 500, 600) == 0 && mu_count(tp, 490, 499) > 0, "life: music_stop() at 500 ends the records at once");
        }
        {   // the cart's 40 tone calls queue 32, the music's records follow
            const MuTape tp = mu_run(mu_file("life_full.ember"), 600);
            check(tp.max_cart == 32 && tp.max_music <= 6 && tp.max_all <= 40 && tp.max_all > 32 && tp.split_ok, "queue: 40 tone calls queue 32; the music's records follow at 32..37 and the window is at most 40");
            const MuTape full = mu_run(mu_file("life_full.ember"), 3600);
            check(mu_hash(full) == base, "queue: with the cart's 32 records every tick the music stream is still the base stream");
            bool all32 = true;
            for (int t = 1; t <= 600; ++t) all32 = all32 && tp.cart[size_t(t)].size() == 32;
            check(all32, "queue: every tick holds the cart's 32 records first");
        }
        {   // a cart's sticky voice is not touched, with and without a tune
            const std::string sticky = mu_file("life_sticky.ember");
            std::string bare = sticky;
            const size_t at = bare.find("    tune_town();\n");
            check(at != std::string::npos, "sticky fixture calls tune_town()");
            if (at != std::string::npos) bare.erase(at, 17);
            const MuTape a = mu_run(sticky, 600), b = mu_run(bare, 600);
            check(a.cart == b.cart && mu_count(b, 1, 600) == 0 && mu_hash(a, 1, 600) != mu_hash(b, 1, 600), "sticky voice: voice(3, 5) then tone gives identical cart records with and without a tune");
            bool sticky_ok = true;
            int seen = 0;
            for (int t = 1; t <= 600; ++t) for (const MuRec& r : a.cart[size_t(t)]) { sticky_ok = sticky_ok && r[0] == 3 && r[4] == 5; ++seen; }
            sticky_ok = sticky_ok && seen > 0;
            check(sticky_ok, "sticky voice: the cart's records keep wave 3 and volume 5");
        }
        {   // voice(wave + 8, vol) is the same wave, soft: bit 8 of field 0, up to 10 s long; every other number keeps the meaning it had
            const MuTape tp = mu_run("@on_tick\nfn tick() {\n    for (let mut w: i64 = -1; w < 17; w += 1) { voice(w, 3); tone(200, 300, 60000); }\n}\n", 2);
            using ember::console::kAudioSoft;
            const int want[18] = {0, 0, 1, 2, 3, 4, 4, 4, 4, 0 | kAudioSoft, 1 | kAudioSoft, 2 | kAudioSoft, 3 | kAudioSoft, 4 | kAudioSoft, 4 | kAudioSoft, 4 | kAudioSoft, 4 | kAudioSoft, 4};
            bool ok = tp.cart[1].size() == 18;
            for (size_t k = 0; ok && k < 18; ++k) ok = tp.cart[1][k][0] == want[k] && tp.cart[1][k][3] == ((want[k] & kAudioSoft) ? 10000 : 2000) && tp.cart[1][k][1] == 200 && tp.cart[1][k][4] == 3;
            check(ok, "soft tones: voice(8..12) marks the record and lets it last ten seconds, the other numbers are as before");
        }
        {   // an idle cart (no @on_tick) has no ticks and so no music
            const MuTape tp = mu_run(mu_file("life_idle.ember"), 300);
            check(mu_count(tp, 0, 300) == 0, "an idle cart (no @on_tick): no music record");
        }
    }
    // ---- 5. the pause and duck rules, the volume, the ghost rule (test tunes d and e: both play on every step)
    {
        const std::string entry_d = "    " + mu_call(kMuD) + "\n";
        auto rc_run = [&](const std::string& entry, const std::vector<std::pair<int, std::string>>& at, int n) { return mu_run(mu_cart(entry, "", at), n); };
        const MuTape base = rc_run(entry_d, {}, 400);
        check(mu_count(base, 1, 400) > 0 && mu_count_arpdrum(base, 1, 400) > 0 && base.max_music <= 6, "test tune d: lead, bass, arpeggio and drums all play");
        // pause
        {
            const MuTape p = rc_run(entry_d, {{50, "music_pause(1);"}, {150, "music_pause(0);"}}, 400);
            check(mu_count(p, 50, 149) == 0 && mu_count(p, 1, 49) == mu_count(base, 1, 49), "pause: no records from the pause tick to the tick before the resume");
            bool shifted = true;
            for (int j = 0; j <= 200; ++j) shifted = shifted && mu_same_window(p, 150 + j, base, 50 + j);
            check(shifted, "pause: after the resume the stream continues from where it froze (the same step, tick and arpeggio counters)");
        }
        {
            cold_start_defaults();
            load(mu_cart(entry_d, "", {{49, "tracen(music_pos());"}, {50, "music_pause(1);"}, {100, "tracen(music_pos());"}, {149, "tracen(music_pos());"}, {150, "music_pause(0); tracen(music_pos());"}}), 1);
            std::vector<std::string> pos;
            for (int t = 1; t <= 160; ++t) { ec_tick(0); for (const std::string& l : mu_log()) pos.push_back(l); }
            check(pos.size() == 4 && pos[0] == pos[1] && pos[1] == pos[2] && pos[2] == pos[3] && pos[0] == "9", "pause: music_pos is frozen at 9 for the whole pause");
        }
        {
            const MuTape p = rc_run(entry_d, {{50, "music_pause(1);"}, {60, mu_call(kMuD)}, {70, mu_call(kMuE)}}, 120);
            check(mu_count(p, 50, 69) == 0, "pause: music() of the same name keeps the pause");
            check(!p.music[70].empty() && mu_count(p, 70, 80) > 0, "pause: music() of another name clears it and plays at once from step 0");
        }
        {
            const MuTape p = rc_run("", {{5, "music_pause(1);"}, {10, mu_call(kMuD)}}, 40);
            check(mu_count(p, 1, 9) == 0 && !p.music[10].empty(), "pause: music_pause(1) with no tune does nothing (a tune started later plays)");
        }
        {
            const MuTape p = rc_run(entry_d, {{50, "music_pause(1);"}, {60, "music_stop();"}, {70, mu_call(kMuD)}}, 100);
            check(mu_count(p, 50, 69) == 0 && !p.music[70].empty(), "pause: music_stop() clears the pause; the next music() plays");
        }
        // duck
        {
            const MuTape d = rc_run(entry_d, {{200, "music_duck(900);"}}, 400);
            check(mu_count_arpdrum(d, 200, 253) == 0 && mu_first_arpdrum(d, 200) == 256, "duck: 900 ms silences the arpeggio and drums for 54 ticks counting the current one (the first step after is tick 256; got " + std::to_string(mu_first_arpdrum(d, 200)) + ")");
            check(mu_count(d, 200, 253) > 0 && mu_same_window(d, 201, base, 201) == false && mu_same_window(d, 199, base, 199), "duck: lead and bass play on");
            check(mu_same_window(d, 400, base, 400) || mu_count(d, 300, 400) == mu_count(base, 300, 400), "duck: the music is whole again after it");
        }
        {
            const MuTape d = rc_run(entry_d, {{200, "music_duck(16);"}}, 400);
            check(mu_hash(d) == mu_hash(base), "duck: music_duck(16) (under 17 ms) does nothing");
            const MuTape d2 = rc_run(entry_d, {{200, "music_duck(900);"}, {210, "music_duck(100);"}}, 400);
            const MuTape d1 = rc_run(entry_d, {{200, "music_duck(900);"}}, 400);
            check(mu_hash(d1) == mu_hash(d2), "duck: a shorter duck does not shorten a longer one already running");
        }
        {
            const MuTape p = rc_run(entry_d, {{50, "music_pause(1);"}, {60, "music_duck(900);"}, {100, "music_pause(0);"}}, 300);
            bool shifted = true;
            for (int j = 0; j <= 150; ++j) shifted = shifted && mu_same_window(p, 100 + j, base, 50 + j);
            check(shifted, "duck: music_duck(900) while paused stores nothing (the arpeggio and drums play at once after the resume)");
        }
        {
            const MuTape p = rc_run(entry_d, {{200, "music_duck(900);"}, {210, "music_pause(1);"}, {300, "music_pause(0);"}}, 400);
            check(mu_count(p, 210, 299) == 0 && mu_count_arpdrum(p, 300, 345) == 0 && mu_first_arpdrum(p, 300) == 346,
                  "duck: a duck running when the pause starts freezes and finishes after the resume (the first step after it is tick 346; got " + std::to_string(mu_first_arpdrum(p, 300)) + ")");
        }
        {
            const MuTape p = rc_run(entry_d, {{100, "music_stop();"}, {110, "music_duck(900);"}, {120, mu_call(kMuD)}}, 160);
            bool arp = false, hat = false;
            for (const MuRec& r : p.music[120]) { arp = arp || r[0] == 1; hat = hat || r[0] == 4; }
            check(mu_count(p, 100, 119) == 0 && arp && hat, "duck: music_duck(900) after music_stop() is not stored: the next tune's first step has its arpeggio and drums");
        }
        {
            const MuTape p = rc_run(entry_d, {{200, "music_duck(900);"}, {210, "music_stop();"}, {220, mu_call(kMuD)}}, 260);
            bool arp = false;
            for (const MuRec& r : p.music[220]) arp = arp || r[0] == 1;
            check(arp, "duck: music_stop() during a duck clears it (the same name started again has its arpeggio)");
        }
        {
            const MuTape p = rc_run(entry_d, {{200, "music_duck(900);"}, {210, mu_call(kMuE)}}, 300);
            check(!p.music[210].empty() && mu_count_arpdrum(p, 210, 253) == 0 && mu_first_arpdrum(p, 210) == 255,
                  "duck: music() of another name keeps the duck counting (lead and bass at once, arpeggio and drums from the step at tick 255; got " + std::to_string(mu_first_arpdrum(p, 210)) + ")");
            bool lead = false;
            for (const MuRec& r : p.music[210]) lead = lead || r[0] == 3;
            check(lead, "duck: the new tune's lead plays at step 0 during the duck");
        }
        // volume
        {
            const MuTape v = rc_run(entry_d, {{10, "music_volume(0);"}}, 100);
            check(mu_count(v, 1, 9) > 0 && mu_count(v, 10, 100) == 0, "volume: music_volume(0) queues no music record");
            const MuTape v2 = rc_run(entry_d, {{10, "music_volume(0);"}, {40, "music_stop();"}, {50, "music_volume(15); " + mu_call(kMuD)}}, 100);
            check(mu_count(v2, 50, 100) > 0, "volume: the volume is kept across music_stop() and can be raised again");
            const MuTape v3 = rc_run(entry_d, {{10, "music_volume(8);"}}, 40);
            bool scaled = true;
            for (int t = 10; t <= 40; ++t)
                for (size_t k = 0; k < v3.music[size_t(t)].size(); ++k) {
                    const MuRec& a = v3.music[size_t(t)][k];
                    const MuRec& b = base.music[size_t(t)][k];
                    scaled = scaled && a[4] == b[4] * 8 / 15 && a[0] == b[0] && a[1] == b[1];
                }
            check(scaled && !v3.music[11].empty(), "volume: every record's volume is vol * v / 15");
        }
        // the ghost rule (a hot swap whose source no longer names the playing tune)
        {
            auto ghost = [&](const std::string& next, int* rc) {
                const MuTape p = mu_run(mu_cart(entry_d, "", {{200, "music_duck(900);"}}), 300, [&](int t, MuTape&) {
                    if (t == 210) { *rc = load(next, 0); check(ec_audio_music() == ec_audio_count(), "ghost: the swap window holds no music record"); }
                });
                return p;
            };
            int rc = 0;
            const std::string tick_only = "@on_tick\nfn tick() { }\n";
            const MuTape g1 = ghost(tick_only, &rc);
            check(rc >= 0 && mu_count(g1, 200, 209) > 0 && mu_count(g1, 210, 300) == 0, "ghost: the new source holds no tune: the music stops at the swap");
            const MuTape g2 = ghost("// tune d is gone\n" + tick_only, &rc);
            check(rc >= 0 && mu_count(g2, 211, 300) > 0 && mu_count_arpdrum(g2, 210, 253) == 0, "ghost: the name left in a comment keeps the music (and the duck)");
            const MuTape g3 = ghost("// tune\td\r\n" + tick_only, &rc);
            check(rc >= 0 && mu_count(g3, 211, 300) > 0, "ghost: a tab between tune and the name still names it");
            const MuTape g4 = ghost("// tune\r d\n" + tick_only, &rc);
            check(rc >= 0 && mu_count(g4, 211, 300) > 0, "ghost: a CR and a space between tune and the name still name it");
            const MuTape g5 = ghost("// tune d2\n" + tick_only, &rc);
            check(rc >= 0 && mu_count(g5, 210, 300) == 0, "ghost: a longer name (tune d2) does not name d");
            const MuTape g6 = ghost("// xtune d\n" + tick_only, &rc);
            check(rc >= 0 && mu_count(g6, 210, 300) == 0, "ghost: xtune d does not name d");
            const MuTape g7 = ghost("// tuned\n" + tick_only, &rc);
            check(rc >= 0 && mu_count(g7, 210, 300) == 0, "ghost: tuned (no space) does not name d");
            // after the stop, @on_reload may start another tune; the duck is gone, so its arpeggio and drums play at once
            const MuTape g8 = ghost("@on_reload\nfn re() { " + mu_call(kMuE) + " }\n" + tick_only, &rc);
            bool arp = false;
            for (const MuRec& r : g8.music[210]) arp = arp || r[0] == 1;
            check(rc >= 0 && arp, "ghost: the ghost rule clears a running duck (the new tune from @on_reload has its arpeggio at once)");
        }
    }
    // ---- 6. units: the music costs nothing per tick; music() costs len >> 3, accepted or rejected
    {
        auto entry_units = [&](const std::string& text) {
            cold_start_defaults();
            load(mu_cart("    " + mu_call(text.c_str()) + "\n", "", {}), 1);
            return ec_stat(13);
        };
        // the literal is the text plus the four spaces mu_lit adds, and that is what the native receives
        const std::string t1 = kMuD;
        const std::string pad = t1 + std::string(4092 - t1.size(), ' ');
        check(pad.size() + 4 == 4096, "unit test literal is 4096 bytes");
        // building a literal costs units too, so each music() call is measured against a cart function taking the same literal
        auto sink_units = [&](const std::string& text) {
            cold_start_defaults();
            load("fn sink(t: u8[]) -> i64 { return 1; }\n@entry\nfn boot() -> i64 {\n    sink(" + mu_lit(text) + ");\n    return 1;\n}\n\n@on_tick\nfn tick() { }\n", 1);
            return ec_stat(13);
        };
        auto cost = [&](const std::string& text) { return entry_units(text) - sink_units(text); };
        check(cost(pad) - cost(t1) == (4096 >> 3) - (int(t1.size() + 4) >> 3), "units: music() charges len >> 3 (accepted: 4096 bytes cost 512; got " + std::to_string(cost(pad) - cost(t1)) + ")");
        const std::string junk1(800, 'x'), junk2(4000, 'x');
        check(cost(junk2) - cost(junk1) == (4004 >> 3) - (804 >> 3), "units: a rejected text charges the same len >> 3 (got " + std::to_string(cost(junk2) - cost(junk1)) + ")");
        // the music adds nothing per tick: a cart with a playing tune and its muted copy (tunx) use equal units on every tick
        std::string muted = mu_file("life_frame.ember");
        const size_t at = muted.find("music(r\"\"\"tune town");
        check(at != std::string::npos, "muted fixture has a tune town text");
        if (at != std::string::npos) muted.replace(at + 11, 4, "tunx");
        const std::string live = mu_file("life_frame.ember");
        cold_start_defaults();
        load(live, 1);
        const int eu_live = ec_stat(13);
        std::vector<int> u_live;
        for (int t = 1; t <= 600; ++t) { ec_tick(0); u_live.push_back(ec_stat(1)); }
        cold_start_defaults();
        load(muted, 1);
        (void)mu_log();
        const int eu_muted = ec_stat(13);
        std::vector<int> u_muted;
        MuTape mt;
        for (int t = 1; t <= 600; ++t) { ec_tick(0); u_muted.push_back(ec_stat(1)); mu_take(mt, t); if (t == 1) { const std::vector<std::string> l = mu_log(); check(l.size() == 1 && l[0] == "music: line 1: the first line must start with 'tune <name>'", "muted copy: logs the one line (tunx)"); } }
        check(u_live == u_muted && eu_live == eu_muted, "muted copy: music() every tick: identical ec_stat(1) on every tick and identical @entry units");
        check(mu_count(mt, 1, 600) == 0, "muted copy: queues no music record");
    }
    // ---- 7. the shipped carts with music: units, frames, cart records and saves equal to the muted and bare copies.
    // A cart with no tune block of its own gets preset 1 in @entry; a cart that carries its own music (LAST EMBER from G1,
    // HOMEFIRE from G2) is the live copy as shipped, its bare copy has every tune block, tune call and music call removed.
    {
        const std::string tune = mu_file("preset_1.tune");
        auto own_music = [](const std::string& src) { return src.find("// @tune ") != std::string::npos; };
        auto id_char = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
        auto mute_all = [](std::string src) {
            const std::string from = "music(r\"\"\"tune ";
            for (size_t at = src.find(from); at != std::string::npos; at = src.find(from, at + from.size())) src.replace(at + 11, 4, "tunx");
            return src;
        };
        auto strip_music = [&](std::string src) {
            for (size_t b = src.find("// @tune "); b != std::string::npos; b = src.find("// @tune ")) {   // each block, begin line to end line
                const size_t e = src.find(" end\n", b);
                if (e == std::string::npos || src.compare(b, 9, "// @tune ") != 0) { check(false, "shipped cart: a tune block has no end line"); break; }
                const size_t nl = src.find('\n', b);
                const size_t beg_end = src.find(" begin", b);
                if (beg_end == std::string::npos || beg_end > nl) { check(false, "shipped cart: a tune marker is not a begin line"); break; }
                src.erase(b, e + 5 - b);
            }
            for (size_t i = 0; i < src.size();) {                                               // each music statement, inline or on its own line
                if (i > 0 && id_char(src[i - 1])) { ++i; continue; }
                size_t open = std::string::npos;
                if (src.compare(i, 5, "tune_") == 0) { size_t j = i + 5; while (j < src.size() && id_char(src[j])) ++j; if (j < src.size() && src[j] == '(') open = j; }
                else if (src.compare(i, 6, "music_") == 0) { size_t j = i + 6; while (j < src.size() && id_char(src[j])) ++j; if (j < src.size() && src[j] == '(' && src.compare(i, 10, "music_pos(") != 0) open = j; }
                if (open == std::string::npos) { ++i; continue; }
                int depth = 0; size_t j = open;
                for (; j < src.size(); ++j) { if (src[j] == '(') ++depth; else if (src[j] == ')' && --depth == 0) break; }
                if (j + 1 < src.size() && src[j + 1] == ';') src.erase(i, j + 2 - i); else ++i;
            }
            return src;
        };
        const std::string key = "@entry\nfn boot() -> i64 {\n";
        auto with_music = [&](const std::string& src, bool mute) {
            const size_t at = src.find(key);
            if (at == std::string::npos) { check(false, "shipped cart has no @entry boot()"); return src; }
            std::string t = tune;
            if (mute) t.replace(0, 4, "tunx");
            return src.substr(0, at + key.size()) + "    music(" + mu_lit(t) + ");\n" + src.substr(at + key.size());
        };
        struct Trace { std::vector<int> units; std::vector<uint32_t> fb; std::vector<std::vector<MuRec>> cart; int entry_units = 0, peak = 0, saves0 = 0; MuTape tape; };
        auto run = [&](const std::string& src, const std::vector<int>& mask, int n) {
            Trace tr;
            cold_start_defaults();
            const int rc = load(src, 1);
            check(rc == 0, "shipped cart copy loads");
            (void)ec_saves_dirty();
            tr.entry_units = ec_stat(13);
            for (int t = 1; t <= n; ++t) {
                const int trc = ec_tick(mask[size_t(t)]);
                (void)ec_saves_dirty();
                if (trc != 0) { check(false, "shipped cart copy trapped at tick " + std::to_string(t)); break; }
                mu_take(tr.tape, t);
                tr.units.push_back(ec_stat(1));
                tr.fb.push_back(fnv_fb());
                tr.cart.push_back(tr.tape.cart[size_t(t)]);
            }
            tr.peak = ec_stat(2);
            tr.saves0 = ec_saves()[0];
            return tr;
        };
        const struct { const char* name; const std::string* src; std::vector<int> mask; } games[] = {{"last_ember", &ember_src, std_script()}, {"homefire", &home_src, home_script()}, {"warmlings", &warm_src, warm_script()}};
        for (const auto& g : games) {
            const int n = std::string(g.name) == "last_ember" ? 3600 : 1300;   // the scripted runs in full
            const std::string nm = g.name;
            const bool own = own_music(*g.src);
            const std::string bare_src = own ? strip_music(*g.src) : *g.src;
            if (own) {
                bool clean = true;
                for (const char* w : {"music(", "music_stop(", "music_pause(", "music_volume(", "music_duck(", "music_pos(",
                                      "music_lane(", "music_tempo(", "music_transpose(", "music_vary(", "music_section(",
                                      "music_queue(", "music_cue(", "tune_", "@tune"})
                    clean = clean && bare_src.find(w) == std::string::npos;
                check(clean, nm + ": the bare copy holds no tune block, tune call or music native call");
            }
            const Trace bare = run(bare_src, g.mask, n), muted = run(own ? mute_all(*g.src) : with_music(*g.src, true), g.mask, n), live = run(own ? *g.src : with_music(*g.src, false), g.mask, n);
            check(live.units == muted.units && live.entry_units == muted.entry_units, nm + ": with a tune, ec_stat(1) on every tick and the @entry units equal the muted copy's");
            check(live.fb == bare.fb && live.cart == bare.cart && live.fb == muted.fb, nm + ": the frame FNV and the cart's audio records on every tick equal the bare and muted copies'");
            check(live.peak == muted.peak && live.saves0 == bare.saves0, nm + ": peak units and saves0 equal");
            check(live.tape.split_ok && live.tape.max_cart <= 32 && live.tape.max_all <= 40 && live.tape.max_music <= 6 && mu_count(live.tape, 1, n) > 100,
                  nm + ": every tick has ec_audio_music() <= 32 and ec_audio_count() <= 40, and the tune plays (" + std::to_string(mu_count(live.tape, 1, n)) + " records)");
            check(mu_count(muted.tape, 0, n) == 0 && mu_count(bare.tape, 0, n) == 0, nm + ": the muted and bare copies queue no music record");
        }
    }
    // ---- 8. systematic variation directives (`vary <lane> every <X> [for <Y>] [mode <M>] [seed <S>]`)
    {
        const std::string vbase =
            "tune vtest tps 4 key D mode dorian lead pulse 7\n"
            "lead   0...2.4.5...4...|7...5.4.2...0...\n"
            "bass   r.......f.......|r.......o.......\n"
            "arp    3...............|2...............\n"
            "drums  5...4...3...4...|5...4...3...4...\n"
            "chords 03\n";
        // 8a. syntax acceptance and rejection
        struct VaryCase { const char* what; std::string extra; const char* err; };
        const std::vector<VaryCase> vcases = {
            {"minimal vary", "vary lead every 4\n", nullptr},
            {"vary with for/mode/seed", "vary lead every 2 for 2 mode motif seed 42\n", nullptr},
            {"vary for 0", "vary bass every 1 for 0 mode fill seed 0\n", nullptr},
            {"vary numeric mode and max seed", "vary drums every 64 for 64 mode 4 seed 9999\n", nullptr},
            {"vary arbitrary keyword order", "vary arp seed 12 mode ornament for 3 every 2\n", nullptr},
            {"all four lanes", "vary lead every 2 mode scramble\nvary bass every 2 mode fill\nvary arp every 2 mode ornament\nvary drums every 2 mode drift\n", nullptr},
            {"missing lane", "vary\n", "line 7: vary lane must be lead, bass, arp or drums"},
            {"chords not a vary lane", "vary chords every 4\n", "line 7: vary lane must be lead, bass, arp or drums"},
            {"duplicate vary lane", "vary lead every 2\nvary lead every 4\n", "line 8: vary lead is given twice"},
            {"missing every", "vary lead mode motif\n", "line 7: vary needs 'every <1..64>'"},
            {"dangling keyword", "vary lead every\n", "line 7: a vary word needs a value"},
            {"every 0", "vary lead every 0\n", "line 7: vary every must be 1..64"},
            {"every 65", "vary lead every 65\n", "line 7: vary every must be 1..64"},
            {"for 65", "vary lead every 4 for 65\n", "line 7: vary for must be 0..64"},
            {"bad mode", "vary lead every 4 mode jazz\n", "line 7: vary mode must be scramble motif ornament fill drift (or 0..4)"},
            {"mode 5", "vary lead every 4 mode 5\n", "line 7: vary mode must be scramble motif ornament fill drift (or 0..4)"},
            {"seed 10000", "vary lead every 4 seed 10000\n", "line 7: vary seed must be 0..9999"},
            {"unknown word", "vary lead every 4 rate 2\n", "line 7: unknown vary word (use every, for, mode, seed)"},
        };
        for (const VaryCase& vc : vcases) {
            const std::string text = vbase + vc.extra;
            const std::string src = "@entry\nfn boot() -> i64 {\n    save(0, music(r\"\"\"" + text + "\"\"\"));\n    return 1;\n}\n\n@on_tick\nfn tick() { }\n";
            cold_start_defaults();
            (void)mu_log();
            const int rc = load(src, 1);
            const std::vector<std::string> lines = mu_log();
            std::vector<std::string> ml;
            for (const std::string& l : lines) if (l.compare(0, 7, "music: ") == 0) ml.push_back(l);
            const std::string what = std::string("vary syntax '") + vc.what + "'";
            check(rc == 0, what + ": cart loads");
            if (vc.err == nullptr) {
                check(ml.empty() && ec_saves()[0] == 1, what + ": accepted (got " + (ml.empty() ? std::string("ok") : ml[0]) + ")");
            } else {
                const std::string want = std::string("music: ") + vc.err;
                check(ml.size() == 1 && ml[0] == want && ec_saves()[0] == 0,
                      what + ": rejected with '" + want + "' (got " + (ml.empty() ? std::string("none") : ml[0]) + " / " + num(ec_saves()[0]) + ")");
            }
        }

        // 8b. periodic return to written piano roll (`every 2 for 2`), determinism, and entry vs every-tick equivalence
        // At tps 4, 1 bar = 16 * 4 = 64 ticks; 10 bars = 640 ticks.
        const MuTape t_plain = mu_run(mu_cart("    " + mu_call(vbase.c_str()) + "\n", "", {}), 640);
        const std::string vcyc = vbase + "vary lead every 2 for 2 mode scramble seed 42\n";
        const MuTape t_cyc_a = mu_run(mu_cart("    " + mu_call(vcyc.c_str()) + "\n", "", {}), 640);
        const MuTape t_cyc_b = mu_run(mu_cart("    " + mu_call(vcyc.c_str()) + "\n", "", {}), 640);
        const MuTape t_cyc_every = mu_run(mu_cart("", "    " + mu_call(vcyc.c_str()) + "\n", {}), 640);
        const std::string vcyc_s99 = vbase + "vary lead every 2 for 2 mode scramble seed 99\n";
        const MuTape t_cyc_s99 = mu_run(mu_cart("    " + mu_call(vcyc_s99.c_str()) + "\n", "", {}), 640);
        check(mu_hash(t_cyc_a) == mu_hash(t_cyc_b), "vary: two runs with same seed are bit-identical");
        check(mu_hash(t_cyc_a) == mu_hash(t_cyc_every), "vary: music() in @entry and music() every tick produce identical streams");
        check(mu_hash(t_cyc_a) != mu_hash(t_cyc_s99), "vary: different seed produces different variation stream");
        check(mu_hash(t_cyc_a, 1, 128) == mu_hash(t_plain, 1, 128), "vary every 2 for 2: bars 0..1 match written piano roll");
        check(mu_hash(t_cyc_a, 129, 256) != mu_hash(t_plain, 129, 256), "vary every 2 for 2: bars 2..3 (gen 1) vary from piano roll");
        check(mu_hash(t_cyc_a, 257, 384) == mu_hash(t_plain, 257, 384), "vary every 2 for 2: bars 4..5 return cleanly to written piano roll");
        check(mu_hash(t_cyc_a, 385, 512) != mu_hash(t_plain, 385, 512), "vary every 2 for 2: bars 6..7 (gen 2) vary from piano roll");
        check(mu_hash(t_cyc_a, 385, 512) != mu_hash(t_cyc_a, 129, 256), "vary every 2 for 2: gen 2 differs from gen 1");
        check(mu_hash(t_cyc_a, 513, 640) == mu_hash(t_plain, 513, 640), "vary every 2 for 2: bars 8..9 return cleanly to written piano roll again");

        // 8c. perpetual evolution (`every 2` vs `every 2 for 0`)
        const std::string vperp0 = vbase + "vary lead every 2 mode drift seed 7\n";
        const std::string vperp1 = vbase + "vary lead every 2 for 0 mode drift seed 7\n";
        const MuTape t_p0 = mu_run(mu_cart("    " + mu_call(vperp0.c_str()) + "\n", "", {}), 512);
        const MuTape t_p1 = mu_run(mu_cart("    " + mu_call(vperp1.c_str()) + "\n", "", {}), 512);
        check(mu_hash(t_p0) == mu_hash(t_p1), "vary: omitted 'for' equals 'for 0'");
        check(mu_hash(t_p0, 1, 128) == mu_hash(t_plain, 1, 128), "vary perpetual: bars 0..1 match piano roll");
        check(mu_hash(t_p0, 129, 256) != mu_hash(t_plain, 129, 256), "vary perpetual: bars 2..3 (gen 1) vary");
        check(mu_hash(t_p0, 257, 384) != mu_hash(t_p0, 129, 256), "vary perpetual: bars 4..5 (gen 2) evolve from gen 1");

        // 8d. all 5 modes x all 4 lanes: bar 0 original, bar 1 varied, bar 2 returned cleanly (including arp '.' restore!)
        const char* const vmodes[5] = {"scramble", "motif", "ornament", "fill", "drift"};
        const char* const vlanes[4] = {"lead", "bass", "arp", "drums"};
        for (int mi = 0; mi < 5; ++mi) {
            for (int li = 0; li < 4; ++li) {
                const std::string vt = vbase + "vary " + vlanes[li] + " every 1 for 1 mode " + vmodes[mi] + " seed 123\n";
                const MuTape tp = mu_run(mu_cart("    " + mu_call(vt.c_str()) + "\n", "", {}), 256);
                const std::string tag = std::string("vary ") + vlanes[li] + "/" + vmodes[mi];
                check(tp.split_ok && tp.max_music <= 6, tag + ": queue split and <= 6 records/tick");
                check(mu_hash(tp, 1, 64) == mu_hash(t_plain, 1, 64), tag + ": bar 0 matches written piano roll");
                check(mu_hash(tp, 65, 128) != mu_hash(t_plain, 65, 128), tag + ": bar 1 varies from piano roll");
                check(mu_hash(tp, 129, 192) == mu_hash(t_plain, 129, 192), tag + ": bar 2 returns cleanly to written piano roll");
            }
        }
        // arp '.' sustain restore when returning from varied bar to a continuation bar
        {
            const std::string arp_hold =
                "tune ahold tps 4 key C mode major lead pulse 7\n"
                "arp    3...............|................\n"
                "chords 03\n";
            const MuTape ah_plain = mu_run(mu_cart("    " + mu_call(arp_hold.c_str()) + "\n", "", {}), 384);
            const std::string ah_vary = arp_hold + "vary arp every 2 for 1 mode scramble seed 5\n";
            const MuTape ah_v = mu_run(mu_cart("    " + mu_call(ah_vary.c_str()) + "\n", "", {}), 384);
            check(mu_hash(ah_v, 1, 128) == mu_hash(ah_plain, 1, 128), "vary arp hold: bars 0..1 match written arp");
            check(mu_hash(ah_v, 129, 192) != mu_hash(ah_plain, 129, 192), "vary arp hold: bar 2 varies");
            check(mu_hash(ah_v, 193, 256) == mu_hash(ah_plain, 193, 256), "vary arp hold: bar 3 ('.' continuation) restores written arp rate 3 cleanly");
        }

        // 8e. cart rnd() isolation: vary never touches cart RNG or cart state
        {
            const std::string rng_cart_base =
                "global acc: i64 = 0;\n"
                "@entry\nfn boot() -> i64 {\n"
                "    return 1;\n"
                "}\n"
                "@on_tick\nfn tick() {\n"
                "    acc = (acc * 31 + rnd(100000)) % 1000000007;\n"
                "    save(0, acc);\n"
                "}\n";
            const std::string rng_cart_vary =
                "global acc: i64 = 0;\n"
                "@entry\nfn boot() -> i64 {\n"
                "    " + mu_call((vbase + "vary lead every 1 mode scramble seed 5\nvary drums every 1 mode fill seed 9\n").c_str()) + "\n"
                "    return 1;\n"
                "}\n"
                "@on_tick\nfn tick() {\n"
                "    acc = (acc * 31 + rnd(100000)) % 1000000007;\n"
                "    save(0, acc);\n"
                "}\n";
            cold_start_defaults();
            load(rng_cart_base, 1);
            for (int t = 1; t <= 320; ++t) ec_tick(0);
            const int32_t s_base = ec_saves()[0];
            cold_start_defaults();
            load(rng_cart_vary, 1);
            for (int t = 1; t <= 320; ++t) ec_tick(0);
            const int32_t s_vary = ec_saves()[0];
            check(s_base == s_vary, "vary: never calls cart rnd() or mutates cart state (" + num(s_base) + " == " + num(s_vary) + ")");
        }

        // 8f. hot reload preserves bar_count phase on same name; new name or stop resets bar_count
        {
            const std::string src_a = mu_cart("    " + mu_call(vcyc.c_str()) + "\n", "", {});
            const std::string vcyc_alt = vbase + "vary lead every 2 for 2 mode motif seed 42\n";
            const std::string src_b = "@on_reload\nfn rel() {\n    " + mu_call(vcyc_alt.c_str()) + "\n}\n" + mu_cart("    " + mu_call(vcyc_alt.c_str()) + "\n", "", {});
            const MuTape t_alt_full = mu_run(mu_cart("    " + mu_call(vcyc_alt.c_str()) + "\n", "", {}), 384);
            const MuTape t_swapped = mu_run(src_a, 384, [&](int t, MuTape&) {
                if (t == 130) load(src_b, 0);   // hot swap inside bar 2 (gen 1): bar_count stays 2, picks up motif mode
            });
            check(mu_hash(t_swapped, 1, 128) == mu_hash(t_plain, 1, 128), "vary hot reload: bars 0..1 before swap are original");
            check(mu_hash(t_swapped, 130, 256) == mu_hash(t_alt_full, 130, 256), "vary hot reload: preserves bar_count phase and applies updated vary mode immediately");
            check(mu_hash(t_swapped, 257, 384) == mu_hash(t_plain, 257, 384), "vary hot reload: still returns to piano roll on bars 4..5");
            // stop then restart resets bar_count to 0
            const MuTape t_restart = mu_run(mu_cart("    " + mu_call(vcyc.c_str()) + "\n", "", {{140, "music_stop();"}, {150, mu_call(vcyc.c_str())}}), 300);
            bool restarted_clean = true;
            for (int k = 0; k < 128; ++k) restarted_clean = restarted_clean && mu_same_window(t_restart, 150 + k, t_plain, 1 + k);
            check(restarted_clean, "vary stop+restart: resets bar_count so bars 0..1 play written piano roll");
        }
    }
    // ---- 9. dynamic audio controls, multi-section tunes, order, transpose/mode, queue & stinger cues
    {
        const std::string base1 =
            "tune dyn tps 4 key C mode major lead square 8\n"
            "lead   0...2.4.7...4...\n"
            "bass   r.......f.......\n"
            "arp    4...............\n"
            "drums  1...2...1...4...\n"
            "chords 0\n";
        const std::string multi = base1 +
            "section storm tps 4 key C mode phrygian lead saw 10\n"
            "lead   7...b.9.7...5...\n"
            "chords 1\n"
            "order main:1 storm:1\n";
        const std::string storm_only =
            "tune storm_ref tps 4 key C mode phrygian lead saw 10\n"
            "lead   7...b.9.7...5...\n"
            "bass   r.......f.......\n"
            "arp    4...............\n"
            "drums  1...2...1...4...\n"
            "chords 1\n";

        // 9a. section/order parse rejections
        const struct { const char* what; std::string text; const char* err; } scases[] = {
            {"reserved main", base1 + "section main\n", "line 7: section name 'main' is reserved"},
            {"duplicate section", base1 + "section alt\nsection alt\n", "line 8: section alt is given twice"},
            {"too many sections", base1 + "section a\nsection b\nsection c\nsection d\nsection e\n", "line 11: too many sections (max 4)"},
            {"unknown order sec", base1 + "order main missing\n", "line 7: order: unknown section 'missing'"},
            {"bad order bars", base1 + "order main:0\n", "line 7: order bars must be 1..64"},
        };
        for (const auto& sc : scases) {
            cold_start_defaults();
            load("@entry\nfn boot() -> i64 {\n    save(0, music(" + mu_lit(sc.text) + "));\n    return 1;\n}\n@on_tick\nfn tick() { }\n", 1);
            const auto ml = mu_log();
            const std::string want = std::string("music: ") + sc.err;
            check(!ml.empty() && ml[0] == want && ec_saves()[0] == 0,
                  std::string("dyn parse '") + sc.what + "': rejected with '" + want + "'");
        }

        auto same_range = [&](const MuTape& a, int from_a, const MuTape& b, int from_b, int len) {
            for (int k = 0; k < len; ++k) if (!mu_same_window(a, from_a + k, b, from_b + k)) return false;
            return true;
        };

        // 9b. order cycling + inherited omitted lanes (bass/arp/drums inherited cleanly into section storm)
        const MuTape t_base = mu_run(mu_cart("    " + mu_call(base1.c_str()) + "\n", "", {}), 128);
        const MuTape t_storm_ref = mu_run(mu_cart("    " + mu_call(storm_only.c_str()) + "\n", "", {}), 64);
        const MuTape t_multi = mu_run(mu_cart("    " + mu_call(multi.c_str()) + "\n", "", {}), 192);
        check(same_range(t_multi, 1, t_base, 1, 64), "order: bar 0 plays main");
        check(same_range(t_multi, 65, t_storm_ref, 1, 64), "order: bar 1 switches cleanly to storm (inheriting bass/arp/drums)");
        check(same_range(t_multi, 129, t_base, 1, 64), "order: bar 2 loops cleanly back to main");

        // 9c. music_section quantized vs immediate, and returning to order
        const MuTape t_sec = mu_run(mu_cart("    " + mu_call(multi.c_str()) + "\n", "",
            {{10, "music_section(\"main\", 1);"}, {130, "music_section(\"storm\", 1);"}}), 256);
        check(same_range(t_sec, 1, t_base, 1, 128), "music_section('main', 1) locks main past order bar 1");
        check(!same_range(t_sec, 129, t_storm_ref, 1, 64), "music_section('storm', 1) at tick 130 waits until bar boundary");
        check(same_range(t_sec, 193, t_storm_ref, 1, 64), "music_section('storm', 1) at tick 130 switches on next bar boundary (tick 193)");
        const MuTape t_sec_imm = mu_run(mu_cart("    " + mu_call(multi.c_str()) + "\n", "",
            {{10, "music_section(\"main\", 0);"}, {17, "music_section(\"storm\", 0);"}}), 64);
        check(same_range(t_sec_imm, 17, t_storm_ref, 17, 48), "music_section('storm', 0) preserves beat phase on immediate switch");

        // 9d. music_lane mute/scale, music_tempo, music_transpose
        const MuTape t_mute_lead = mu_run(mu_cart("    " + mu_call(base1.c_str()) + "\n    music_lane(0, 0);\n", "", {}), 64);
        check(mu_count(t_mute_lead, 1, 64) < mu_count(t_base, 1, 64) && mu_count(t_mute_lead, 1, 64) > 0, "music_lane(0, 0) mutes lead while bass/arp/drums play on");
        const MuTape t_slow = mu_run(mu_cart("    " + mu_call(base1.c_str()) + "\n    music_tempo(8);\n", "", {{65, "music_tempo(0);"}}), 128);
        check(mu_count(t_slow, 1, 32) < mu_count(t_base, 1, 32), "music_tempo(8) halves step rate relative to tps 4");
        const std::string trans_ref =
            "tune dyn tps 4 key D mode dorian lead square 8\n"
            "lead   0...2.4.7...4...\n"
            "bass   r.......f.......\n"
            "arp    4...............\n"
            "drums  1...2...1...4...\n"
            "chords 0\n";
        const MuTape t_tr_ref = mu_run(mu_cart("    " + mu_call(trans_ref.c_str()) + "\n", "", {}), 64);
        const MuTape t_tr_dyn = mu_run(mu_cart("    " + mu_call(base1.c_str()) + "\n    music_transpose(2, 1);\n", "", {}), 64);
        check(mu_hash(t_tr_dyn) == mu_hash(t_tr_ref), "music_transpose(2, 1) matches C->D (+2 semi) dorian bit-for-bit");

        // 9e. music_vary runtime control (mode_seed = ((42 + 1) << 3) | 0 = 344)
        const std::string v_ref = base1 + "vary lead every 1 for 1 mode scramble seed 42\n";
        const MuTape t_dv_ref = mu_run(mu_cart("    " + mu_call(v_ref.c_str()) + "\n", "", {}), 128);
        const MuTape t_dv = mu_run(mu_cart("    " + mu_call(base1.c_str()) + "\n    music_vary(0, 1, 1, 344);\n", "", {{129, "music_vary(0, 0, 0, 0);"}}), 192);
        check(same_range(t_dv, 1, t_base, 1, 64), "music_vary: bar 0 matches plain");
        check(same_range(t_dv, 65, t_dv_ref, 65, 64) && !same_range(t_dv, 65, t_base, 1, 64), "music_vary: bar 1 matches static scramble seed 42");
        check(same_range(t_dv, 129, t_base, 1, 64), "music_vary(0, 0, ...) returns cleanly to plain on next bar");

        // 9f. music_queue bar-quantized transition & music_cue one-shot stinger resume
        const std::string cue1 =
            "tune stinger tps 4 key C mode major lead triangle 12\n"
            "lead   7.9.c.e.c.......\n"
            "chords 0\n";
        const MuTape t_q = mu_run(mu_cart("    " + mu_call(base1.c_str()) + "\n", "", {{20, "music_queue(" + mu_lit(storm_only) + ");"}}), 128);
        check(same_range(t_q, 1, t_base, 1, 64) && same_range(t_q, 65, t_storm_ref, 1, 64),
              "music_queue switches cleanly on bar boundary (tick 65)");
        const MuTape t_c = mu_run(mu_cart("    " + mu_call(base1.c_str()) + "\n", "", {{20, "music_cue(" + mu_lit(cue1) + ", 1);"}}), 192);
        check(same_range(t_c, 1, t_base, 1, 64), "music_cue quantized: waits through bar 0");
        check(!same_range(t_c, 65, t_base, 1, 64), "music_cue quantized: plays stinger during bar 1");
        check(same_range(t_c, 129, t_base, 1, 64), "music_cue quantized: resumes main cleanly on bar 2");
        const MuTape t_c_alone = mu_run(mu_cart("", "", {{10, "music_cue(" + mu_lit(cue1) + ", 0);"}}), 120);
        check(mu_count(t_c_alone, 10, 73) > 0 && mu_count(t_c_alone, 74, 120) == 0, "music_cue standalone stops after stinger completes");
    }
    std::printf("music: section 36 took %.1f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - mu_t0).count());
}

static void sec_compiled_size(const std::string& ember_src) {
    section(37, "compiled size: ec_stat(14) code ops, ec_stat(15) literal bytes");
    cold_start_defaults();
    check(load(ember_src, 1) == 0, "last_ember loads");
    const int ops = ec_stat(14), literal_bytes = ec_stat(15);
    check(ops > 0 && literal_bytes > 0, "last_ember reports ops and literal bytes");

    std::string padded;
    for (size_t at = 0, end; at < ember_src.size(); at = end) {
        end = ember_src.find('\n', at);
        end = end == std::string::npos ? ember_src.size() : end + 1;
        padded += ember_src.substr(at, end - at);
        if (ember_src.compare(at, 2, "}\n") == 0) padded += "\n// a comment line between functions\n\n   \n";
    }
    check(padded.size() > ember_src.size() + 1000, "the padded copy is larger");
    cold_start_defaults();
    check(load(padded, 1) == 0, "last_ember with comments and blank lines loads");
    check(ec_stat(14) == ops && ec_stat(15) == literal_bytes, "comments and blank lines change neither figure");

    const auto cart_with_names = [](const std::string& counter, const std::string& bump, const std::string& amount) {
        return "global " + counter + ": i64 = 0;\nfn " + bump + "(" + amount + ": i64) { " + counter + " += " + amount +
               "; }\n@on_tick\nfn tick() { " + bump + "(2); text(\"HI\"); }\n";
    };
    const std::string short_names = cart_with_names("n", "bump", "by");
    const std::string long_names = cart_with_names("a_rather_long_global_name", "increase_the_counter_by_some_amount", "the_amount_to_add");
    cold_start_defaults();
    check(load(short_names, 1) == 0, "the short-name cart loads");
    const int short_ops = ec_stat(14), short_literal = ec_stat(15);
    check(load(long_names, 1) == 0, "the long-name cart loads");
    check(ec_stat(14) == short_ops && ec_stat(15) == short_literal, "identifier length changes neither figure");

    const std::string with_unused = short_names + "fn never_called() { n += 1; }\n";
    cold_start_defaults();
    check(load(with_unused, 1) == 0, "the cart with an unused function loads");
    check(ec_stat(14) > short_ops && ec_stat(15) == short_literal, "an unused function adds ops and no literal bytes");
    const std::string with_second_text = short_names + "fn more() { text(\"HELLO\"); }\n";
    cold_start_defaults();
    check(load(with_second_text, 1) == 0, "the cart with a second literal loads");
    check(ec_stat(15) == short_literal + 5, "a string literal adds its bytes once per occurrence");

    {
        cold_start_defaults();
        check(load(ember_src, 1) == 0, "last_ember loads again");
        check(load("@on_tick\nfn tick() { backlight(; }\n", 0) == -1, "a broken hot swap fails");
        check(ec_stat(14) == ops && ec_stat(15) == literal_bytes, "a failed load keeps the running build's figures");
        check(ec_reset() == 0, "reset succeeds");
        check(ec_stat(14) == ops && ec_stat(15) == literal_bytes, "a reset keeps the figures");
        check(load(short_names, 0) >= 0, "a hot swap to the small cart installs it");
        check(ec_stat(14) == short_ops && ec_stat(15) == short_literal, "a hot swap reports the new module's figures");
    }
}


// ------------------------------------------------------------------ float parity pin (plan_CONSOLE_JIT.md 4.4, 13)
// float_parity.ember traces 60 f64/f32 values per tick (multiply-add chains, casts of NaN / infinity / huge values, lerp_f64/lerp_f32 against the script's unfused expression,
// % with negative operands, sqrt/sin/cos). Its three ticks are pinned in float_parity.golden: the interpreter, the
// JIT (x86-64 and AArch64) and the web modules must all print exactly these lines. console_abi_test.cjs pins the
// same file under node.
static void sec_float_pin() {
    section(47, "float parity pin");
    cold_start_defaults();
    std::string want;
    if (!read_file(g_repo + "/console/tests/fixtures/float_parity.golden", &want)) {
        check(false, "float_parity.golden is readable");
        return;
    }
    check(load(fixture("float_parity.ember"), 1) == 0, "float_parity loads");
    std::string got;
    for (int t = 1; t <= 3; ++t) {
        check(ec_tick(0) == 0, "float_parity tick " + std::to_string(t) + " runs");
        const std::string log(ec_log_ptr(), size_t(ec_log_len()));
        size_t i = 0;
        while (i < log.size()) {
            size_t e = log.find('\n', i);
            if (e == std::string::npos) e = log.size();
            got += "t" + std::to_string(t) + " " + log.substr(i, e - i) + "\n";
            i = e + 1;
        }
        ec_log_clear();
    }
    check(got == want, "float_parity: the 180 traced values equal float_parity.golden" +
                           (got == want ? std::string() : " (first difference near byte " + std::to_string(
                                std::mismatch(got.begin(), got.end(), want.begin(), want.end()).first - got.begin()) + ")"));
}

// ------------------------------------------------------------------ libm parity pin (GA-POCKET-08)
// libm_parity.ember folds an exact fingerprint of the result of every transcendental native (21 functions, over 100,000
// inputs each, specials included) into one integer per function and traces them on tick 302. They are pinned in
// libm_parity.golden: the interpreter, the JIT (x86-64 and AArch64, QEMU too) and both web modules must print the same
// 21 lines. They differ on glibc, macOS and MinGW libm, which is why the natives are musl's (thirdparty/musl_libm).
static void sec_libm_pin() {
    section(48, "libm parity pin");
    cold_start_defaults();
    std::string want;
    if (!read_file(g_repo + "/console/tests/fixtures/libm_parity.golden", &want)) {
        check(false, "libm_parity.golden is readable");
        return;
    }
    check(load(fixture("libm_parity.ember"), 1) == 0, "libm_parity loads");
    std::string got;
    int trapped = 0;
    for (int t = 1; t <= 302; ++t) {
        if (ec_tick(0) != 0) ++trapped;
        const std::string log(ec_log_ptr(), size_t(ec_log_len()));
        size_t i = 0;
        while (i < log.size()) {
            size_t e = log.find('\n', i);
            if (e == std::string::npos) e = log.size();
            got += "t" + std::to_string(t) + " " + log.substr(i, e - i) + "\n";
            i = e + 1;
        }
        ec_log_clear();
    }
    check(trapped == 0, "libm_parity: 302 ticks run without a trap");
    check(got == want, "libm_parity: the 21 traced hashes equal libm_parity.golden" +
                           (got == want ? std::string() : " (first difference near byte " + std::to_string(
                                std::mismatch(got.begin(), got.end(), want.begin(), want.end()).first - got.begin()) + ")"));
}

// ------------------------------------------------------------------ native shims and host exceptions (all builds)
// Every console native is registered through a noexcept NativeShim: a host exception becomes a pending trap that is
// delivered at the call site (line, column) on every backend, the web included.
static std::vector<std::string> set_minus(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    std::vector<std::string> out;
    std::set_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(out));
    return out;
}
static void sec_shims() {
    section(49, "native shims and host exceptions");
    const std::vector<std::string> unshimmed = dbg::unshimmed_native_names();
    const std::vector<std::string> console_names = dbg::console_native_names();
    const std::vector<std::string> math_names = set_minus(dbg::registered_native_names(), console_names);
    check(!unshimmed.empty() && std::find(unshimmed.begin(), unshimmed.end(), "lerp_f64") != unshimmed.end(),
          "the unshimmed natives are the ext_math names (non-empty, contains lerp_f64)");
    check(unshimmed == math_names, "unshimmed_native_names() is exactly the ext_math names (every console native has its shim)");
    check(set_minus(console_names, set_minus(console_names, unshimmed)).empty(), "no console native is unshimmed");

    dbg::set_test_natives(true);
    const std::string tmpl = fixture("native_throw.ember");
    const char* want_what[3] = {"test throw", "unknown exception", nullptr};
    int64_t units[3] = {-1, -1, -1};
    for (int mode = 0; mode < 3; ++mode) {
        const std::string tag = "debug_throw(" + std::to_string(mode) + "): ";
        std::string src = tmpl;
        src.replace(src.find("(MODE)") + 1, 4, std::to_string(mode));
        cold_start_defaults();
        check(load(src, 1) == 0, tag + "loads");
        check(ec_tick(0) == 1, tag + "the tick traps");
        const int line = line_of(src, "debug_throw(");
        const size_t ls = src.rfind('\n', src.find("debug_throw(")) + 1;
        const int col = int(src.find("debug_throw(") - ls) + 1;
        std::string want_msg = "@on_tick: budget exceeded: host exception: ";
        want_msg += want_what[mode] ? std::string(want_what[mode]) : std::string(std::bad_alloc().what());
        bool found = false;
        for (const Rec& r : diag())
            if (r.kind == "trap") {
                found = true;
                check(r.msg == want_msg, tag + "the trap message is '" + want_msg + "' (got '" + r.msg + "')");
                check(r.line == line && r.col == col, tag + "the trap is at the call's line " + std::to_string(line) + " column " + std::to_string(col) +
                                                         " (got " + std::to_string(r.line) + ":" + std::to_string(r.col) + ")");
            }
        check(found, tag + "a trap record exists");
        units[mode] = ec_stat(1);
        check(units[mode] > 0, tag + "ec_stat(1) is the units spent before the call (" + std::to_string(units[mode]) + ")");
        check(ec_stat(4) == 2 || ec_stat(11) == line, tag + "the trap line is the call's line (ec_stat(11))");
    }
    check(units[0] == units[1] && units[1] == units[2], "the three exceptions charge the same units before the call");
    {   // mode 3: the pending trap with its own reason; no exception involved
        const std::string src = fixture("jit_native_pending.ember");
        cold_start_defaults();
        check(load(src, 1) == 0 && ec_tick(0) == 1, "debug_throw(3): the tick traps");
        bool found = false;
        for (const Rec& r : diag())
            if (r.kind == "trap") {
                found = true;
                check(r.msg == "@on_tick: out of memory: test pending", "debug_throw(3): the pending reason is reported, not the budget (got '" + r.msg + "')");
                check(r.line == line_of(src, "debug_throw("), "debug_throw(3): the trap is at the call's line");
            }
        check(found, "debug_throw(3): a trap record exists");
        check(ec_stat(1) >= 5000, "debug_throw(3): the 5000 units charged before the raise are counted (" + std::to_string(ec_stat(1)) + ")");
    }
    dbg::set_test_natives(false);
    cold_start_defaults();
    check(load_raw(tmpl, 1) == -1, "with the test natives off, a cart naming debug_throw does not compile");
}

#ifndef __EMSCRIPTEN__
// ------------------------------------------------------------------ the native JIT (plan_CONSOLE_JIT.md 4.1 to 4.3, 4.6.3, 4.7)
// What one cart run looks like from outside: per tick the return code, the units, the framebuffer hash and the
// trap record (line, column, message), plus the log. Two backends must give the same string.
struct JitRun {
    std::string sig;
    int backend = 0;
    std::string reason;
    int load_rc = 0;
};
static JitRun run_signature(const std::string& src, int backend, int ticks, bool resume_traps = true) {
    JitRun r;
    ec_set_backend(backend);
    r.load_rc = load_raw(src, 1);
    r.backend = ec_stat(16);
    r.reason = ec_backend_reason();
    r.sig = "load " + std::to_string(r.load_rc) + " " + std::to_string(ec_stat(13)) + "\n" + std::string(ec_diag_ptr(), size_t(ec_diag_len()));
    r.sig += "log:" + std::string(ec_log_ptr(), size_t(ec_log_len())) + "\n";
    ec_log_clear();
    for (int t = 1; t <= ticks; ++t) {
        const int rc = ec_tick(0);
        r.sig += "tick " + std::to_string(t) + " rc=" + std::to_string(rc) + " units=" + std::to_string(ec_stat(1)) +
                 " fb=" + std::to_string(ec_stat(3)) + " status=" + std::to_string(ec_stat(4)) + " line=" + std::to_string(ec_stat(11)) + "\n";
        r.sig += std::string(ec_diag_ptr(), size_t(ec_diag_len()));
        r.sig += "log:" + std::string(ec_log_ptr(), size_t(ec_log_len())) + "\n";
        ec_log_clear();
        if (rc == 1 && resume_traps) ec_resume();
    }
    return r;
}


#if defined(HEADLESS_PRIVATE_STACK)
static ucontext_t g_uc_main, g_uc_fiber;
static const std::function<void()>* g_uc_fn = nullptr;
static void uc_fiber_entry() { (*g_uc_fn)(); }
// Runs `fn` on a private 1 MiB stack: safety::stack_headroom_bytes() is unknown (SIZE_MAX) there.
static void on_private_stack(const std::function<void()>& fn) {
    const size_t bytes = size_t(1) << 20;
    void* stk = std::malloc(bytes);
    if (!stk || getcontext(&g_uc_fiber) != 0) { check(false, "private stack: cannot set up the fiber"); std::free(stk); return; }
    g_uc_fiber.uc_stack.ss_sp = stk;
    g_uc_fiber.uc_stack.ss_size = bytes;
    g_uc_fiber.uc_link = &g_uc_main;
    g_uc_fn = &fn;
    makecontext(&g_uc_fiber, uc_fiber_entry, 0);
    swapcontext(&g_uc_main, &g_uc_fiber);
    std::free(stk);
}
#endif

// The native-stack rule (plan 4.6.3) as a pure function, the 64 KiB load-time slack, the "headroom unknown" branch and the
// per-call interpreter-fallback counter. Called from sec_jit once the build is known to have a JIT.
static void sec_stack_rule() {
    section(50, "JIT stack rule and per-call fallbacks");
    // --- the pure rule: need = depth x max + the 256 KiB host-native reserve (+ 64 KiB slack at load only) ---
    {
        const int depth = 64;
        const uint32_t max_stack = 4096;
        const size_t need0 = size_t(depth) * max_stack + (size_t(256) << 10);
        const size_t slack = size_t(64) << 10;
        std::string why;
        check(dbg::jit_stack_rule(need0 + slack, max_stack, depth, true, &why), "stack rule: at load, exactly need + 64 KiB slack fits");
        check(!dbg::jit_stack_rule(need0 + slack - 1, max_stack, depth, true, &why) && why.compare(0, 12, "stack: need ") == 0,
              "stack rule: at load, one byte less than need + 64 KiB slack does not fit (reason '" + why + "')");
        check(dbg::jit_stack_rule(need0, max_stack, depth, false, &why), "stack rule: per call there is no slack (exactly need fits)");
        check(!dbg::jit_stack_rule(need0 - 1, max_stack, depth, false, &why), "stack rule: per call, one byte less than need does not fit");
        check(!dbg::jit_stack_rule(need0, max_stack, depth, true, &why), "stack rule: a headroom that fits per call but not at load is refused at load");
        why.clear();
        check(!dbg::jit_stack_rule(SIZE_MAX, max_stack, depth, true, &why) && why == "stack: headroom unknown",
              "stack rule: unknown headroom (SIZE_MAX) fails closed with exactly 'stack: headroom unknown' (got '" + why + "')");
        check(!dbg::jit_stack_rule(SIZE_MAX, max_stack, depth, false, &why), "stack rule: unknown headroom fails closed per call too");
    }
    // --- the real load path passes the 64 KiB slack (not just the pure rule) ---
    {
        cold_start_defaults();
        ec_set_backend(0);
        check(load_raw(fixture("float_parity.ember"), 1) == 0, "load-path slack: float_parity loads");
        if (ec_stat(16) != 0)
            check(dbg::jit_last_stack_slack() == (size_t(64) << 10),
                  "load-path slack: the stack check at load used 64 KiB of slack (got " + std::to_string(dbg::jit_last_stack_slack()) + ")");
    }
#if defined(HEADLESS_PRIVATE_STACK)
    // --- a load on a private stack stays on the interpreter, says why, and ticks fine from the main stack ---
    {
        std::string hello;
        for (int i = 0; i < ec_cart_count(); ++i)
            if (std::string(ec_cart_name_ptr(i), size_t(ec_cart_name_len(i))) == "hello") hello.assign(ec_cart_src_ptr(i), size_t(ec_cart_src_len(i)));
        check(!hello.empty(), "private stack: the hello cart is embedded");
        cold_start_defaults();
        int rc = -99, backend = -1;
        std::string reason;
        on_private_stack([&] {
            ec_set_backend(0);
            rc = load_raw(hello, 1);
            backend = ec_stat(16);
            reason = ec_backend_reason();
        });
        check(rc == 0 && backend == 0 && reason == "stack: headroom unknown",
              "load on a private stack: on the interpreter with 'stack: headroom unknown' (rc " + std::to_string(rc) + ", backend " +
                  std::to_string(backend) + ", reason '" + reason + "')");
        bool ticked = true;
        for (int t = 0; t < 5; ++t) ticked = ticked && ec_tick(0) == 0;
        check(ticked, "the interpreter-loaded cart ticks from the main stack");
    }
    // --- per-call fallbacks: a JIT module called from a private stack runs those calls on the interpreter ---
    {
        const std::string src(ec_cart_src_ptr(0), size_t(ec_cart_src_len(0)));   // last_ember
        auto run3 = [&](int backend, bool private_ticks, uint32_t* fb) {
            cold_start_defaults();
            ec_set_backend(backend);
            check(load_raw(src, 1) == 0, "per-call fallback: last_ember loads");
            const int loaded_on = ec_stat(16);
            dbg::reset_jit_call_fallbacks();
            const auto ticks = [&] { for (int t = 0; t < 3; ++t) check(ec_tick(0) == 0, "per-call fallback: tick returns 0"); };
            if (private_ticks) on_private_stack(ticks); else ticks();
            *fb = fnv_fb();
            return loaded_on;
        };
        uint32_t fb_ref = 0, fb_priv = 0;
        const int ref_on = run3(1, false, &fb_ref);
        const int jit_on = run3(0, true, &fb_priv);
        check(ref_on == 0 && jit_on != 0, "per-call fallback: the reference is on the interpreter, the other load on the JIT");
        check(dbg::jit_call_fallbacks() == 3, "per-call fallback: 3 ticks from a private stack count 3 fallbacks (got " + std::to_string(dbg::jit_call_fallbacks()) + ")");
        check(std::string(dbg::jit_call_fallback_reason()) == "stack: headroom unknown", "per-call fallback: the reason is 'stack: headroom unknown'");
        check(fb_priv == fb_ref, "per-call fallback: the framebuffer after 3 interpreter-run ticks equals the interpreter-only run");
        check(ec_tick(0) == 0 && dbg::jit_call_fallbacks() == 3, "per-call fallback: a tick from the main stack runs on the JIT (the counter stays 3)");
        dbg::reset_jit_call_fallbacks();
        check(dbg::jit_call_fallbacks() == 0 && dbg::jit_call_fallback_reason()[0] == 0, "per-call fallback: reset_jit_call_fallbacks zeroes the counter and the reason");
    }
#else
    std::printf("    private-stack cases skipped (not Linux, or built under ASan, which does not follow a swapcontext fiber switch)\n");
#endif
    cold_start_defaults();
    ec_set_backend(0);
}

static void sec_jit() {
    section(48, "the native JIT");
    cold_start_defaults();
    // --- the backend switch ---
    ec_set_backend(1);
    check(load_raw(fixture("float_parity.ember"), 1) == 0 && ec_stat(16) == 0 && ec_backend_reason()[0] != 0,
          "ec_set_backend(1): the next load is on the interpreter and says why");
    ec_set_backend(0);
    check(load_raw(fixture("float_parity.ember"), 1) == 0, "ec_set_backend(0): loads");
    const bool have_jit = ec_stat(16) != 0;
    if (!have_jit) {
        check(g_backend_mode != 2, std::string("this build has no JIT but --backend jit was asked for: ") + ec_backend_reason());
        std::printf("    no JIT in this build (%s): the JIT cases are skipped\n", ec_backend_reason());
        return;
    }
    check(ec_stat(16) == 1 || ec_stat(16) == 2, "ec_stat(16) is 1 (x86-64) or 2 (AArch64) on the JIT");
    check(ec_backend_reason()[0] == 0, "no fallback reason on the JIT");
    ec_set_backend(3);   // anything else is ignored
    check(load_raw(fixture("float_parity.ember"), 1) == 0 && ec_stat(16) != 0, "ec_set_backend(3) is ignored");
    ec_set_backend(0);

    // --- an unloadable cart keeps the old module and its backend ---
    {
        const int before = ec_stat(16);
        check(load_raw("fn broken( {", 0) == -1 && ec_stat(16) == before, "a failed load leaves the old module's backend alone");
    }

    // --- interpreter vs JIT on the trap and edge carts ---
    // tick_budget / setup_budget: 0 = the defaults (cold_start_defaults).
    struct Case { const char* fixture; int ticks; int64_t tick_budget, setup_budget; };
    const Case cases[] = {{"jit_trap_bounds.ember", 6, 0, 0},  {"jit_trap_budget.ember", 8, 0, 0},
                          {"jit_trap_div.ember", 6, 0, 0},     {"jit_trap_depth.ember", 4, 0, 0},
                          {"jit_int_edges.ember", 3, 0, 0},    {"float_parity.ember", 3, 0, 0},
                          {"jit_trap_native_budget.ember", 3, 0, 0},
                          // RC58 tail position: the native that exhausts the budget is the last operation before a return.
                          {"jit_rc58_tail_tick.ember", 3, 1000, 0}, {"jit_rc58_tail_entry.ember", 3, 0, 1000},
                          {"jit_rc58_callee.ember", 3, 1000, 0}};
    for (const Case& c : cases) {
        cold_start_defaults();
        if (c.tick_budget || c.setup_budget) ec_set_limits(int(c.tick_budget ? c.tick_budget : 2000000), int(c.setup_budget ? c.setup_budget : 10000000), 256);
        const std::string src = fixture(c.fixture);
        const JitRun a = run_signature(src, 1, c.ticks);
        const JitRun b = run_signature(src, 0, c.ticks);
        check(a.backend == 0, std::string(c.fixture) + ": the reference run is on the interpreter");
        check(b.backend != 0, std::string(c.fixture) + ": the cart is on the JIT (not a silent fallback: '" + b.reason + "')");
        // RC58: a native that exhausts the budget traps right after it returns, on both backends (the JIT's
        // native_budget_recheck), including as the last operation before a return.
        check(a.sig == b.sig, std::string(c.fixture) + ": the same load result, units, framebuffer, trap records and log on both backends");
        if (a.sig != b.sig) std::printf("--- interpreter ---\n%s--- jit ---\n%s", a.sig.c_str(), b.sig.c_str());
    }

    // --- RC58 fixtures: the trap names the native at the native's own line, and the check is what delivers it ---
    {
        struct Rc { const char* fixture; const char* native; int64_t tick_budget, setup_budget; };
        const Rc rcs[] = {{"jit_rc58_tail_tick.ember", "cls(", 1000, 0}, {"jit_rc58_tail_entry.ember", "cls(", 0, 1000},
                          {"jit_rc58_callee.ember", "rect(", 1000, 0}};
        for (const Rc& rc : rcs) {
            const std::string src = fixture(rc.fixture);
            const int want_line = line_of(src, rc.native);
            std::string native_name = rc.native;
            native_name.pop_back();
            JitRun ref, jit_on, jit_off;
            int64_t units_ref = -1, units_jit = -1;
            auto go = [&](int backend, int ticks, int64_t* units) {
                cold_start_defaults();
                ec_set_limits(int(rc.tick_budget ? rc.tick_budget : 2000000), int(rc.setup_budget ? rc.setup_budget : 10000000), 256);
                JitRun r = run_signature(src, backend, ticks);
                *units = ec_stat(1);
                return r;
            };
            ref = go(1, 2, &units_ref);
            jit_on = go(0, 2, &units_jit);
            const std::string name = rc.fixture;
            check(jit_on.backend != 0, name + ": on the JIT");
            check(jit_on.sig.find("work charged by native '" + native_name + "'") != std::string::npos,
                  name + ": the JIT trap message names native '" + native_name + "'");
            check(jit_on.sig.find("trap\t" + std::to_string(want_line) + "\t") != std::string::npos,
                  name + ": the JIT trap is at the native's own line " + std::to_string(want_line));
            check(units_ref == units_jit, name + ": ec_stat(1) is equal on both backends (" + std::to_string(units_ref) + " vs " + std::to_string(units_jit) + ")");
            // Sensitivity: without the recheck the JIT differs (so the fixture exercises it).
            dbg::set_jit_native_recheck(false);
            jit_off = go(0, 2, &units_jit);
            dbg::set_jit_native_recheck(true);
            check(jit_off.sig != ref.sig, name + ": with the recheck off the JIT signature differs from the interpreter's");
        }
    }

    // --- host exceptions and pending traps: the same record on both backends; the backstop with the recheck off ---
    {
        dbg::set_test_natives(true);
        const std::string tmpl = fixture("native_throw.ember");
        std::vector<std::pair<std::string, std::string>> srcs;
        for (int mode = 0; mode < 3; ++mode) {
            std::string src = tmpl;
            src.replace(src.find("(MODE)") + 1, 4, std::to_string(mode));
            srcs.push_back({"debug_throw(" + std::to_string(mode) + ")", src});
        }
        srcs.push_back({"jit_native_pending", fixture("jit_native_pending.ember")});
        for (const auto& c : srcs) {
            cold_start_defaults();
            const JitRun a = run_signature(c.second, 1, 2);
            const int64_t ua = ec_stat(1);
            const JitRun b = run_signature(c.second, 0, 2);
            const int64_t ub = ec_stat(1);
            check(b.backend != 0, c.first + ": on the JIT (got '" + b.reason + "')");
            check(a.sig == b.sig, c.first + ": the same trap record, units and log on both backends");
            if (a.sig != b.sig) std::printf("--- interpreter ---\n%s--- jit ---\n%s", a.sig.c_str(), b.sig.c_str());
            check(ua == ub, c.first + ": ec_stat(1) is equal on both backends");
        }
        {   // the run_slot backstop: with the recheck off, the pending trap still traps (it would tick on without it)
            cold_start_defaults();
            dbg::set_jit_native_recheck(false);
            ec_set_backend(0);
            check(load_raw(srcs.back().second, 1) == 0 && ec_stat(16) != 0, "backstop: jit_native_pending loads on the JIT with the recheck off");
            check(ec_tick(0) == 1, "backstop: the pending trap still traps with the recheck off");
            std::string msg;
            for (const Rec& r : diag()) if (r.kind == "trap") msg = r.msg;
            check(msg == "@on_tick: out of memory: test pending", "backstop: the message is the pending reason (got '" + msg + "')");
            dbg::set_jit_native_recheck(true);
        }
        dbg::set_test_natives(false);
        cold_start_defaults();
        ec_set_backend(0);
    }

    // --- trap locations come from the JIT too ---
    {
        cold_start_defaults();
        const JitRun b = run_signature(fixture("jit_trap_bounds.ember"), 0, 5, false);
        check(b.sig.find("trap\t8\t18\t@on_tick: bounds check: index out of range") != std::string::npos,
              "a JIT bounds trap reports line 8, column 18 and the interpreter's message");
    }

    // --- big frames: the interim stack rule (4.6.3) ---
    {
        cold_start_defaults();
        const std::string big = fixture("jit_big_frames.ember");
        const JitRun ref = run_signature(big, 1, 2);
        const JitRun r = run_signature(big, 0, 2);
        AllowFallback fallback_ok;
        check(r.sig == ref.sig, "jit_big_frames (32 KiB frames, recursion in @entry): the same trap as the interpreter whichever backend ran it");
        // 256 levels x 32 KiB is 8 MiB: on the usual 8 MiB main stack it must not be on the JIT.
        if (r.backend != 0) std::printf("    note: jit_big_frames is on the JIT here (stack headroom is large)\n");
        else {
            check(r.reason.compare(0, 6, "stack:") == 0, "jit_big_frames falls back with a 'stack:' reason (got '" + r.reason + "')");
            // every function was emitted before the stack rule refused the module: all of it must be freed again
            check(dbg::jit_live_ranges() == 0, "a module refused after emission leaves no executable page behind");
        }
        // A shallow depth limit fits any stack: the same cart then runs on the JIT and traps identically.
        ec_set_limits(0, 0, 16);
        const JitRun s_ref = run_signature(big, 1, 2);
        const JitRun s = run_signature(big, 0, 2);
        check(s.backend != 0, "jit_big_frames at depth 16 is on the JIT (got '" + s.reason + "')");
        check(s.sig == s_ref.sig, "jit_big_frames at depth 16: the same trap record on both backends");
        // The per-call re-check: the module is on the JIT at depth 16; raising the limit to 1024 makes the next
        // @entry call run on the interpreter (no crash, the interpreter's trap).
        ec_set_backend(0);
        check(load_raw(big, 1) != -1 && ec_stat(16) != 0, "jit_big_frames at depth 16 loads on the JIT again");
        ec_set_limits(0, 0, 300);
        const int rc = ec_reset();
        ec_set_limits(0, 0, 300);
        const JitRun deep_ref = run_signature(big, 1, 0);
        check(rc == -2 && deep_ref.load_rc == -2, "a reset at depth 300 traps in @entry without a crash (rc " + std::to_string(rc) + ")");
        std::string t_jit, t_ref;
        for (const Rec& rr : diag()) if (rr.kind == "trap") t_jit += rr.msg;
        ec_set_backend(1);
        load_raw(big, 1);
        for (const Rec& rr : diag()) if (rr.kind == "trap") t_ref += rr.msg;
        check(!t_ref.empty() && t_jit == t_ref, "the re-checked call traps like the interpreter: '" + t_jit + "' vs '" + t_ref + "'");
        cold_start_defaults();
        ec_set_backend(0);
    }

    sec_stack_rule();
    section(48, "the native JIT");

    // --- pages are freed on hot swap, reload, reset and when a module is replaced by an interpreter one ---
    {
        cold_start_defaults();
        const std::string src(ec_cart_src_ptr(0), size_t(ec_cart_src_len(0)));
        ec_set_backend(0);
        check(load_raw(src, 1) == 0 && ec_stat(16) != 0, "last_ember loads on the JIT");
        const int fns = dbg::jit_module_functions();
        check(fns > 10 && dbg::jit_live_ranges() == fns, "one registered code range per JIT function of the module");
        bool no_growth = true;
        for (int i = 0; i < 25; ++i) {
            const int rc = load_raw(src + "\n// edit " + std::to_string(i) + "\n", 0);   // a hot swap
            no_growth = no_growth && rc >= 0 && dbg::jit_live_ranges() == dbg::jit_module_functions() && dbg::jit_module_functions() == fns;
            for (int t = 0; t < 3; ++t) (void)ec_tick(0);
        }
        check(no_growth, "25 hot swaps: the old module's pages are freed each time (live ranges stay at one module's worth)");
        (void)ec_reset();
        check(dbg::jit_live_ranges() == fns, "a reset keeps the module's pages and adds none");
        check(ember::console::runtime_validate_source(src.data(), src.size()) && dbg::jit_live_ranges() == fns,
              "runtime_validate_source emits no code");
        ec_set_backend(1);
        check(load_raw(src, 1) == 0 && ec_stat(16) == 0 && dbg::jit_live_ranges() == 0,
              "replacing it with an interpreter module frees every JIT page");
        ec_set_backend(0);
        check(load_raw("fn broken( {", 0) == -1 && dbg::jit_live_ranges() == 0, "a failed load emits nothing");
        check(load_raw(src, 1) == 0 && dbg::jit_live_ranges() == dbg::jit_module_functions() && dbg::jit_module_functions() > 0,
              "and a good load is back on the JIT");
    }

    // --- hot swap keeps the state exactly as the interpreter does ---
    {
        cold_start_defaults();
        const std::string a_src = "global n: i64 = 0;\nglobal keep: i64 = 7;\n@on_tick\nfn tick() { n = n + 1; tracen(n); }\n";
        const std::string b_src = "global n: i64 = 0;\nglobal keep: i64 = 7;\n@on_tick\nfn tick() { n = n + 10; tracen(n); }\n@on_reload\nfn re() { tracen(99); }\n";
        std::string logs[2];
        for (int be = 1; be >= 0; --be) {
            ec_set_backend(be);
            load_raw(a_src, 1);
            for (int t = 0; t < 3; ++t) (void)ec_tick(0);
            ec_log_clear();
            const int rc = load_raw(b_src, 0);
            (void)ec_tick(0);
            logs[be] = std::to_string(rc) + "/" + std::to_string(ec_stat(7)) + "/" + std::string(ec_log_ptr(), size_t(ec_log_len()));
            ec_log_clear();
        }
        check(logs[0] == logs[1] && logs[0].find("99") != std::string::npos, "a hot swap with @on_reload: the same state and log on both backends (" + logs[0] + ")");
    }
    cold_start_defaults();
    ec_set_backend(g_backend_mode == 1 ? 1 : 0);
}
#endif

#include "console_vox_checks.inc"
#include "console_block_checks.inc"

int main(int argc, char** argv) {
    std::string golden_path;
    bool write_golden = false;
    bool write_vox_golden = false;
    bool vox_only = false;   // only the block renderer's section (a quick loop while working on it)
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--repo" && i + 1 < argc) g_repo = argv[++i];
        else if (a == "--golden" && i + 1 < argc) golden_path = argv[++i];
        else if (a == "--write-golden") write_golden = true;
        else if (a == "--write-vox-golden") write_vox_golden = true;
        else if (a == "--vox-only") vox_only = true;
        else if (a == "--write-music-pins") g_write_music_pins = true;
        else if (a == "--music-only") g_music_only = true;
        else if (a == "--palette-only") g_palette_only = true;
        else if (a == "--sprites-only") g_sprites_only = true;
        else if (a == "--backend" && i + 1 < argc) {
            const std::string b = argv[++i];
            if (b == "interp") g_backend_mode = 1;
            else if (b == "auto") g_backend_mode = 0;
            else if (b == "jit") g_backend_mode = 2;
            else { std::fprintf(stderr, "console_headless_test: --backend wants jit, interp or auto\n"); return 2; }
        }
        else { std::fprintf(stderr, "usage: console_headless_test --repo <REPO> [--golden PATH] [--write-golden] [--write-vox-golden] [--backend jit|interp|auto]\n"); return 2; }
    }
    if (g_repo.empty()) { std::fprintf(stderr, "console_headless_test: --repo is required\n"); return 2; }
#ifdef __EMSCRIPTEN__
    if (g_backend_mode != 1) { std::fprintf(stderr, "console_headless_test: the web build has only the interpreter\n"); return 2; }
#endif
    ec_set_backend(g_backend_mode == 1 ? 1 : 0);
    std::printf("backend: %s\n", g_backend_mode == 1 ? "interp" : (g_backend_mode == 2 ? "jit (every load must end on the JIT)" : "auto"));
    if (g_sprites_only) {
        sec_sprite_rows();
        sec_sprite_fit();
        std::printf("%d checks, %d failed\nconsole_headless_test (sprites only): %s\n", g_checks, g_fail, g_fail ? "FAIL" : "PASS");
        return g_fail ? 1 : 0;
    }
    if (golden_path.empty()) golden_path = g_repo + "/console/tests/golden.txt";
    if (vox_only) {
        voxtest::sec_vox(write_vox_golden, g_repo + "/console/tests/vox_golden.txt");
        blocktest::sec_block();
        std::printf("%d checks, %d failed\n", g_checks, g_fail);
        std::printf("console_headless_test (vox only): %s\n", g_fail ? "FAIL" : "PASS");
        return g_fail ? 1 : 0;
    }

    std::vector<GoldenEntry> golden;
    bool golden_exists = false;
    const bool golden_parsed = read_golden(golden_path, &golden, &golden_exists);
    // 2.7: HOMEFIRE gates only when the golden has a homefire line or --write-golden is given.
    for (const GoldenEntry& g : golden) g_home_gates = g_home_gates || g.cart == "homefire";
    g_home_gates = g_home_gates || write_golden;
    if (!write_golden && !golden_exists) {
        std::printf("golden absent (%s): run --write-golden to create it\n", golden_path.c_str());
        return 1;
    }
    std::printf(g_home_gates ? "carts: live\n" : "carts: live (homefire: info until golden)\n");
    if (golden_exists && !golden_parsed) { std::printf("FAIL cannot parse the golden file %s\n", golden_path.c_str()); return 1; }

    const std::vector<std::string> names = {
        "last_ember", "hello", "homefire", "warmlings", "ridge_run", "mosskeep", "iron_crater",
        "ember_pong", "cinder_run", "ember_pinball", "blaze_maze", "steamworks", "tidewatch", "sunward", "updraft", "cairnlight", "glasskey_hall", "lantern_wall", "spire_flight", "romis_castle", "wyrm_grid", "lantern_cross", "kiln_stack", "drift_rock", "prism_break", "room_404", "wildfire_karts", "ember_brawl", "launcher"
    };
    sec_nomodule();
    sec_shapes();
    sec_lambda_refs();
    sec_embedded(names);
    if (g_palette_only) {
        sec_palette();
        std::printf("%d checks, %d failed\nconsole_headless_test (palette only): %s\n", g_checks, g_fail, g_fail ? "FAIL" : "PASS");
        return g_fail ? 1 : 0;
    }
    if (g_music_only) {
        const std::string e0(ec_cart_src_ptr(0), size_t(ec_cart_src_len(0))), e2(ec_cart_src_ptr(2), size_t(ec_cart_src_len(2))), e3(ec_cart_src_ptr(3), size_t(ec_cart_src_len(3)));
        sec_music(e0, e2, e3);
        sec_music_streams(names);
        sec_music_filters();
        sec_music_mix();
        sec_music_slides();
        std::printf("%d checks, %d failed\nconsole_headless_test (music only): %s\n", g_checks, g_fail, g_fail ? "FAIL" : "PASS");
        return g_fail ? 1 : 0;
    }

    const std::string live_ember(ec_cart_src_ptr(0), size_t(ec_cart_src_len(0)));
    const std::string live_hello(ec_cart_src_ptr(1), size_t(ec_cart_src_len(1)));
    const std::string live_home(ec_cart_src_ptr(2), size_t(ec_cart_src_len(2)));
    Digests dg;
    sec_gates(live_ember, live_hello, live_home, &dg);
    sec_migration();
    sec_errors();
    sec_traps();
    sec_sandbox();
    sec_device();
    sec_depth();
    sec_display();
    sec_input();
    sec_sticks();
    voxtest::sec_vox(write_vox_golden, g_repo + "/console/tests/vox_golden.txt");
    blocktest::sec_block();
    sec_palette();
    sec_lambda();
    sec_math();
    sec_abi();
    sec_consts();
    HomeRun home;
    sec_home(live_home, &home);
    sec_home_report(home);
    sec_furniture(live_home);
    sec_wave3(live_home);
    int64_t full_avg = 0, full_peak = 0;
    sec_wave4_furniture(live_home, &full_avg, &full_peak);
    sec_dream_rotation(live_home);
    sec_family_visit(live_home);
    sec_family_saves(live_home);
    const std::string f1_cart = fixture("homefire_f1.ember");
    sec_family_neighbours(live_home, f1_cart);
    sec_family_saves_f2(live_home, f1_cart);
#ifndef __EMSCRIPTEN__
    sec_wave4_life(live_home);
#endif
    sec_light(live_ember, live_hello, live_home, dg, home);
    const std::string live_warm(ec_cart_src_ptr(3), size_t(ec_cart_src_len(3)));
    sec_music(live_ember, live_home, live_warm);
    sec_music_streams(names);
    sec_music_filters();
    sec_music_mix();
    sec_music_slides();
    sec_compiled_size(live_ember);
    sec_float_pin();
    sec_libm_pin();
    sec_shims();
#ifndef __EMSCRIPTEN__
    if (g_backend_mode != 1) sec_jit();
#endif

    // ---- golden (2.21) ----
    section(5, "golden");
    if (write_golden) {
        if (g_fail != 0) {
            std::printf("--write-golden: not writing, %d check(s) failed\n", g_fail);
        } else {
            std::string out = "# Written by console_headless_test --write-golden at integration. Do not hand-edit.\n";
            out += golden_line("last_ember", "std", 600, dg.ember.fnv[0]);
            out += golden_line("last_ember", "std", 1800, dg.ember.fnv[1]);
            out += golden_line("last_ember", "std", 3600, dg.ember.fnv[2]);
            out += golden_line("hello", "hello", 120, dg.hello.fnv[0]);
            out += golden_line("homefire", "home", 600, home.fnv[0]);
            out += golden_line("homefire", "home", 1800, home.fnv[1]);
            out += golden_line("homefire", "home", 3600, home.fnv[2]);
            FILE* f = std::fopen(golden_path.c_str(), "wb");
            if (!f || std::fwrite(out.data(), 1, out.size(), f) != out.size()) {
                std::printf("FAIL cannot write the golden file %s\n", golden_path.c_str());
                ++g_fail;
            } else {
                std::printf("golden: written to %s\n", golden_path.c_str());
            }
            if (f) std::fclose(f);
        }
    } else if (golden_exists) {
        struct Want { const char* cart; const char* input; int tick; uint32_t got; };
        const Want wants[] = {{"last_ember", "std", 600, dg.ember.fnv[0]}, {"last_ember", "std", 1800, dg.ember.fnv[1]},
                              {"last_ember", "std", 3600, dg.ember.fnv[2]}, {"hello", "hello", 120, dg.hello.fnv[0]},
                              {"homefire", "home", 600, home.fnv[0]}, {"homefire", "home", 1800, home.fnv[1]},
                              {"homefire", "home", 3600, home.fnv[2]}};
        for (const Want& w : wants) {
            if (std::string(w.cart) == "homefire" && !g_home_gates) continue;
            bool found = false;
            for (const GoldenEntry& g : golden)
                if (g.cart == w.cart && g.input == w.input && g.tick == w.tick) {
                    found = true;
                    if (g.fnv != w.got) {
                        std::printf("FAIL golden mismatch: %s", golden_line(w.cart, w.input, w.tick, w.got).c_str());
                        ++g_fail;
                    }
                }
            if (!found) {
                std::printf("FAIL golden has no entry for %s tick=%d\n", w.cart, w.tick);
                ++g_fail;
            }
        }
        if (g_fail == 0) std::printf("golden: matches (%s)\n", golden_path.c_str());
    }

    // ---- 16. report ----
    section(16, "report");
    std::printf("last_ember std: %.1f us per tick, ec_stat(2) peak %d units, saves0 %d, audio events %ld\n", dg.ember.us_per_tick,
                dg.ember.max_units, dg.ember.saves0, dg.ember.audio_total);
    std::printf("last_ember fnv @600=%08x @1800=%08x @3600=%08x; hello @120=%08x\n", dg.ember.fnv[0], dg.ember.fnv[1],
                dg.ember.fnv[2], dg.hello.fnv[0]);
    std::printf("homefire (%s): @600=%08x @1800=%08x @3600=%08x entry_units=%d peak_units=%d us_per_tick=%.1f\n",
                g_home_gates ? "gated" : "information only", home.fnv[0], home.fnv[1], home.fnv[2], home.entry_units, home.peak_units,
                home.us_per_tick);
    std::printf("%d checks, %d failed\n", g_checks, g_fail);
    std::printf("console_headless_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
